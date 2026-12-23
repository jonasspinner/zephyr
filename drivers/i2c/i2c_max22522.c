/*
 * Copyright The Zephyr Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(i2c_max22522, CONFIG_I2C_LOG_LEVEL);

#include "i2c-priv.h"

#define DT_DRV_COMPAT adi_max22522_i2c

struct i2c_max22522_regs {
	volatile uint32_t clk_prescale;
	volatile uint32_t ctrl;
	volatile uint32_t rx_fifo;
	volatile uint32_t status;
	volatile uint32_t tx_fifo;
	volatile uint32_t cmd;
	volatile uint32_t rx_num_bytes;
	volatile uint32_t clr_rx_fifo;
	volatile uint32_t read_add_bytes;
};

#define I2C_MAX22522_CTRL_EN     BIT(7)
#define I2C_MAX22522_CTRL_IRQ_EN BIT(6)
#define I2C_MAX22522_CTRL_RESET  BIT(0)

#define I2C_MAX22522_STATUS_NACK BIT(7)
#define I2C_MAX22522_STATUS_BUSY BIT(6)
#define I2C_MAX22522_STATUS_ARBL BIT(5)

#define I2C_MAX22522_CMD_START   BIT(7)
#define I2C_MAX22522_CMD_STOP    BIT(6)
#define I2C_MAX22522_CMD_READ    BIT(5)
#define I2C_MAX22522_CMD_WRITE   BIT(4)
#define I2C_MAX22522_CMD_INT_ACK BIT(0)

#define I2C_MAX22522_FIFO_SIZE 32U

/*
 * A period of SCL takes 5 prescaled cycles and a delay, which depends on the prescaler and on the
 * rise time. This is about the smallest delay that was measured.
 */
#define I2C_MAX22522_SCL_DELAY_NS 190U

/* Longer than a full FIFO at 100 kHz and the clock stretching that SMBus allows */
#define I2C_MAX22522_TRANSFER_TIMEOUT K_MSEC(100)
#define I2C_MAX22522_STOP_TIMEOUT_US  1000U

struct i2c_max22522_config {
	struct i2c_max22522_regs *regs;
	const struct device *clock_dev;
	uint32_t bitrate;
	const struct pinctrl_dev_config *pinctrl;
	void (*irq_connect)(void);
};

struct i2c_max22522_data {
	struct k_mutex lock;
	struct k_sem done;
	uint32_t dev_config;
};

struct i2c_max22522_transfer_info {
	uint8_t num_msgs;
	uint32_t write_len;
	uint32_t read_len;
};

/*
 * The controller runs a transfer from START to STOP with a single command. Its FIFOs have to hold
 * the whole transfer, because they do not report their level, and a read has to begin with a write.
 *
 * Get the length of the next transfer in the messages, or an error if the controller cannot do it.
 */
static int i2c_max22522_get_transfer(const struct i2c_msg *msgs, uint8_t num_msgs,
				     struct i2c_max22522_transfer_info *transfer)
{
	bool read = false;

	*transfer = (struct i2c_max22522_transfer_info){0U};

	for (uint8_t i = 0U; i < num_msgs; i++) {
		bool restart = i > 0U && (msgs[i].flags & I2C_MSG_RESTART) != 0U;

		if ((msgs[i].flags & I2C_MSG_ADDR_10_BITS) != 0U) {
			return -ENOTSUP;
		}

		if (i2c_is_read_op(&msgs[i])) {
			if (i > 0U && !read && !restart) {
				return -EINVAL;
			}
			if (read && restart) {
				return -ENOTSUP;
			}
			read = true;
			transfer->read_len += msgs[i].len;
		} else {
			if (read && !restart) {
				return -EINVAL;
			}
			if (restart) {
				return -ENOTSUP;
			}
			transfer->write_len += msgs[i].len;
		}

		transfer->num_msgs++;
		if (i2c_is_stop_op(&msgs[i])) {
			break;
		}
	}

	if (read) {
		if (transfer->write_len == 0U ||
		    transfer->write_len > I2C_MAX22522_FIFO_SIZE - 2U || transfer->read_len == 0U ||
		    transfer->read_len > I2C_MAX22522_FIFO_SIZE) {
			return -ENOTSUP;
		}
	} else if (transfer->write_len > I2C_MAX22522_FIFO_SIZE - 1U) {
		return -ENOTSUP;
	}

	return 0;
}

static int i2c_max22522_check_transfers(const struct i2c_msg *msgs, uint8_t num_msgs)
{
	struct i2c_max22522_transfer_info transfer;

	for (uint8_t i = 0U; i < num_msgs; i += transfer.num_msgs) {
		int ret = i2c_max22522_get_transfer(&msgs[i], num_msgs - i, &transfer);

		if (ret != 0) {
			return ret;
		}
	}

	return 0;
}

static int i2c_max22522_run_transfer(const struct device *dev, const struct i2c_msg *msgs,
				     const struct i2c_max22522_transfer_info *transfer,
				     uint16_t addr)
{
	const struct i2c_max22522_config *config = dev->config;
	struct i2c_max22522_data *data = dev->data;
	uint32_t command = I2C_MAX22522_CMD_START | I2C_MAX22522_CMD_STOP;
	uint32_t status;

	/* The FIFOs may contain data from a failed transfer */
	config->regs->ctrl = I2C_MAX22522_CTRL_EN | I2C_MAX22522_CTRL_RESET;
	config->regs->ctrl = I2C_MAX22522_CTRL_EN;
	config->regs->clr_rx_fifo = 1U;
	config->regs->clr_rx_fifo = 0U;

	config->regs->tx_fifo = addr << 1U;
	for (uint8_t i = 0U; i < transfer->num_msgs; i++) {
		if (i2c_is_read_op(&msgs[i])) {
			break;
		}
		for (uint32_t j = 0U; j < msgs[i].len; j++) {
			config->regs->tx_fifo = msgs[i].buf[j];
		}
	}

	if (transfer->read_len > 0U) {
		config->regs->tx_fifo = (addr << 1U) | 1U;
		config->regs->read_add_bytes = transfer->write_len;
		config->regs->rx_num_bytes = transfer->read_len;
		command |= I2C_MAX22522_CMD_READ;
	} else {
		command |= I2C_MAX22522_CMD_WRITE;
	}

	k_sem_reset(&data->done);
	config->regs->ctrl = I2C_MAX22522_CTRL_EN | I2C_MAX22522_CTRL_IRQ_EN;
	config->regs->cmd = command;

	if (k_sem_take(&data->done, I2C_MAX22522_TRANSFER_TIMEOUT) != 0 ||
	    !WAIT_FOR((config->regs->status & I2C_MAX22522_STATUS_BUSY) == 0U,
		      I2C_MAX22522_STOP_TIMEOUT_US, k_busy_wait(1U))) {
		config->regs->ctrl = I2C_MAX22522_CTRL_EN | I2C_MAX22522_CTRL_RESET;
		config->regs->ctrl = I2C_MAX22522_CTRL_EN;
		LOG_DBG("timeout at address 0x%02x", addr);
		return -ETIMEDOUT;
	}

	status = config->regs->status;

	/* Together with the command of the transfer, this bit would suppress its interrupt */
	config->regs->cmd = I2C_MAX22522_CMD_INT_ACK;

	if ((status & (I2C_MAX22522_STATUS_NACK | I2C_MAX22522_STATUS_ARBL)) != 0U) {
		LOG_DBG("status 0x%02x at address 0x%02x", status, addr);
		return -EIO;
	}

	for (uint8_t i = 0U; i < transfer->num_msgs; i++) {
		if (!i2c_is_read_op(&msgs[i])) {
			continue;
		}
		for (uint32_t j = 0U; j < msgs[i].len; j++) {
			msgs[i].buf[j] = config->regs->rx_fifo;
		}
	}

	return 0;
}

static int i2c_max22522_transfer(const struct device *dev, struct i2c_msg *msgs, uint8_t num_msgs,
				 uint16_t addr)
{
	struct i2c_max22522_data *data = dev->data;
	struct i2c_max22522_transfer_info transfer;
	int ret;

	/* Reject everything that is not supported before the first transfer changes a target */
	ret = i2c_max22522_check_transfers(msgs, num_msgs);
	if (ret != 0) {
		return ret;
	}

	k_mutex_lock(&data->lock, K_FOREVER);

	for (uint8_t i = 0U; i < num_msgs && ret == 0; i += transfer.num_msgs) {
		(void)i2c_max22522_get_transfer(&msgs[i], num_msgs - i, &transfer);
		ret = i2c_max22522_run_transfer(dev, &msgs[i], &transfer, addr);
	}

	k_mutex_unlock(&data->lock);

	return ret;
}

static int i2c_max22522_set_speed(const struct device *dev, uint32_t dev_config)
{
	const struct i2c_max22522_config *config = dev->config;
	uint32_t clock_frequency;
	uint32_t frequency;
	uint32_t period_ns;
	int ret;

	if ((dev_config & I2C_MODE_CONTROLLER) == 0U || (dev_config & I2C_ADDR_10_BITS) != 0U) {
		return -ENOTSUP;
	}

	switch (I2C_SPEED_GET(dev_config)) {
	case I2C_SPEED_STANDARD:
		frequency = I2C_BITRATE_STANDARD;
		break;
	case I2C_SPEED_FAST:
		frequency = I2C_BITRATE_FAST;
		break;
	case I2C_SPEED_FAST_PLUS:
		frequency = I2C_BITRATE_FAST_PLUS;
		break;
	default:
		return -ENOTSUP;
	}

	ret = clock_control_get_rate(config->clock_dev, NULL, &clock_frequency);
	if (ret != 0) {
		return ret;
	}

	period_ns = NSEC_PER_SEC / frequency - I2C_MAX22522_SCL_DELAY_NS;
	config->regs->clk_prescale =
		DIV_ROUND_UP((uint64_t)clock_frequency * period_ns, 5ULL * NSEC_PER_SEC) - 1U;

	return 0;
}

static int i2c_max22522_configure(const struct device *dev, uint32_t dev_config)
{
	struct i2c_max22522_data *data = dev->data;
	int ret;

	k_mutex_lock(&data->lock, K_FOREVER);

	ret = i2c_max22522_set_speed(dev, dev_config);
	if (ret == 0) {
		data->dev_config = dev_config;
	}

	k_mutex_unlock(&data->lock);

	return ret;
}

static int i2c_max22522_get_config(const struct device *dev, uint32_t *dev_config)
{
	struct i2c_max22522_data *data = dev->data;

	*dev_config = data->dev_config;

	return 0;
}

static void i2c_max22522_isr(const struct device *dev)
{
	const struct i2c_max22522_config *config = dev->config;
	struct i2c_max22522_data *data = dev->data;

	/* The flag is cleared after the STOP */
	config->regs->ctrl = I2C_MAX22522_CTRL_EN;
	k_sem_give(&data->done);
}

static int i2c_max22522_init(const struct device *dev)
{
	const struct i2c_max22522_config *config = dev->config;
	struct i2c_max22522_data *data = dev->data;
	int ret;

	k_mutex_init(&data->lock);
	k_sem_init(&data->done, 0U, 1U);

	if (!device_is_ready(config->clock_dev)) {
		return -ENODEV;
	}

	ret = pinctrl_apply_state(config->pinctrl, PINCTRL_STATE_DEFAULT);
	if (ret != 0) {
		return ret;
	}

	ret = i2c_max22522_configure(dev,
				     I2C_MODE_CONTROLLER | i2c_map_dt_bitrate(config->bitrate));
	if (ret != 0) {
		return ret;
	}

	config->regs->ctrl = I2C_MAX22522_CTRL_EN;
	config->irq_connect();

	return 0;
}

static DEVICE_API(i2c, i2c_max22522_api) = {
	.configure = i2c_max22522_configure,
	.get_config = i2c_max22522_get_config,
	.transfer = i2c_max22522_transfer,
#ifdef CONFIG_I2C_RTIO
	.iodev_submit = i2c_iodev_submit_fallback,
#endif
};

#define I2C_MAX22522_DEFINE(inst)                                                                  \
	PINCTRL_DT_INST_DEFINE(inst);                                                              \
                                                                                                   \
	static void i2c_max22522_irq_connect_##inst(void)                                          \
	{                                                                                          \
		IRQ_CONNECT(DT_INST_IRQN(inst), DT_INST_IRQ(inst, priority), i2c_max22522_isr,     \
			    DEVICE_DT_INST_GET(inst), 0U);                                         \
		irq_enable(DT_INST_IRQN(inst));                                                    \
	}                                                                                          \
                                                                                                   \
	static const struct i2c_max22522_config i2c_max22522_config_##inst = {                     \
		.regs = (struct i2c_max22522_regs *)DT_INST_REG_ADDR(inst),                        \
		.clock_dev = DEVICE_DT_GET(DT_INST_CLOCKS_CTLR(inst)),                             \
		.bitrate = DT_INST_PROP(inst, clock_frequency),                                    \
		.pinctrl = PINCTRL_DT_INST_DEV_CONFIG_GET(inst),                                   \
		.irq_connect = i2c_max22522_irq_connect_##inst,                                    \
	};                                                                                         \
	static struct i2c_max22522_data i2c_max22522_data_##inst;                                  \
                                                                                                   \
	I2C_DEVICE_DT_INST_DEFINE(inst, i2c_max22522_init, NULL, &i2c_max22522_data_##inst,        \
				  &i2c_max22522_config_##inst, POST_KERNEL,                        \
				  CONFIG_I2C_INIT_PRIORITY, &i2c_max22522_api);

DT_INST_FOREACH_STATUS_OKAY(I2C_MAX22522_DEFINE)
