/*
 * Copyright The Zephyr Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT adi_max22522_spi

#include <errno.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(spi_max22522, CONFIG_SPI_LOG_LEVEL);

#include "spi_context.h"
#include "spi_rtio.h"

struct spi_max22522_regs {
	uint32_t reserved0;
	volatile uint32_t gen_config;
	volatile uint32_t sclk_config;
	uint32_t reserved1;
	volatile uint32_t transfer_config;
	uint32_t reserved2[6];
	volatile uint32_t rd_buff[4];
	volatile uint32_t wr_buff[4];
};

#define SPI_MAX22522_GEN_CONFIG_START  BIT(4)
#define SPI_MAX22522_GEN_CONFIG_ENABLE BIT(0)

#define SPI_MAX22522_TRANSFER_CONFIG_SIZE   GENMASK(14, 8)
#define SPI_MAX22522_TRANSFER_CONFIG_CS_POL BIT(2)
#define SPI_MAX22522_TRANSFER_CONFIG_CPOL   BIT(1)
#define SPI_MAX22522_TRANSFER_CONFIG_CPHA   BIT(0)

#define SPI_MAX22522_BUFF_SIZE 16U

#define SPI_MAX22522_MIN_DIVIDER      4U
/* With a smaller divider, the last bit of a block is not received */
#define SPI_MAX22522_MIN_DIVIDER_CPHA 6U
#define SPI_MAX22522_MAX_DIVIDER      254U

struct spi_max22522_config {
	struct spi_max22522_regs *regs;
	const struct device *clock_dev;
	const struct pinctrl_dev_config *pinctrl;
	void (*irq_connect)(void);
};

struct spi_max22522_data {
	struct spi_context ctx;
	uint32_t transfer_config;
	size_t block_len;
};

static int spi_max22522_configure(const struct device *dev, const struct spi_config *spi_cfg)
{
	const struct spi_max22522_config *config = dev->config;
	struct spi_max22522_data *data = dev->data;
	uint32_t clock_frequency;
	uint32_t divider;
	int ret;

	if (spi_context_configured(&data->ctx, spi_cfg)) {
		return 0;
	}

	if ((spi_cfg->operation & (SPI_OP_MODE_PERIPHERAL | SPI_TRANSFER_LSB | SPI_MODE_LOOP |
				   SPI_HALF_DUPLEX | SPI_LINES_MASK)) != 0U ||
	    SPI_WORD_SIZE_GET(spi_cfg->operation) != 8U) {
		return -ENOTSUP;
	}

	/* The polarity is the same for all chip selects, also for unused ones */
	if (!spi_cs_is_gpio(spi_cfg) && (spi_cfg->operation & SPI_CS_ACTIVE_HIGH) != 0U) {
		return -ENOTSUP;
	}

	if (spi_cfg->frequency == 0U) {
		return -EINVAL;
	}

	ret = clock_control_get_rate(config->clock_dev, NULL, &clock_frequency);
	if (ret != 0) {
		return ret;
	}

	data->transfer_config = SPI_MAX22522_TRANSFER_CONFIG_CS_POL;
	divider = SPI_MAX22522_MIN_DIVIDER;
	if ((spi_cfg->operation & SPI_MODE_CPOL) != 0U) {
		data->transfer_config |= SPI_MAX22522_TRANSFER_CONFIG_CPOL;
	}
	if ((spi_cfg->operation & SPI_MODE_CPHA) != 0U) {
		data->transfer_config |= SPI_MAX22522_TRANSFER_CONFIG_CPHA;
		divider = SPI_MAX22522_MIN_DIVIDER_CPHA;
	}

	/* The controller ignores bit 0 */
	divider = MAX(divider, ROUND_UP(DIV_ROUND_UP(clock_frequency, spi_cfg->frequency), 2U));
	if (divider > SPI_MAX22522_MAX_DIVIDER) {
		return -EINVAL;
	}

	config->regs->sclk_config = divider;
	/* The idle level of SCLK has to be set before the chip select */
	config->regs->transfer_config = data->transfer_config;
	data->ctx.config = spi_cfg;

	return 0;
}

/*
 * The controller only asserts its chip select for one block. An unused chip select has the inactive
 * level, so the polarity can assert it for longer.
 */
static void spi_max22522_set_cs(const struct device *dev, bool active)
{
	const struct spi_max22522_config *config = dev->config;
	struct spi_max22522_data *data = dev->data;
	const struct spi_config *spi_cfg = data->ctx.config;

	if (spi_cs_is_gpio(spi_cfg)) {
		spi_context_cs_control(&data->ctx, active);
	} else if (active) {
		data->transfer_config &= ~SPI_MAX22522_TRANSFER_CONFIG_CS_POL;
		config->regs->transfer_config = data->transfer_config;
		k_busy_wait(DIV_ROUND_UP(spi_cfg->cs.setup_ns, NSEC_PER_USEC));
	} else if ((spi_cfg->operation & SPI_HOLD_ON_CS) == 0U) {
		k_busy_wait(DIV_ROUND_UP(spi_cfg->cs.hold_ns, NSEC_PER_USEC));
		data->transfer_config |= SPI_MAX22522_TRANSFER_CONFIG_CS_POL;
		config->regs->transfer_config = data->transfer_config;
	} else {
		/* The chip select stays active until spi_release() or the next transfer */
	}
}

static size_t spi_max22522_get_remaining(struct spi_context *ctx)
{
	return MAX(spi_context_tx_len_left(ctx, 1U), spi_context_rx_len_left(ctx, 1U));
}

static void spi_max22522_start_block(const struct device *dev)
{
	const struct spi_max22522_config *config = dev->config;
	struct spi_max22522_data *data = dev->data;
	struct spi_context *ctx = &data->ctx;
	uint32_t words[SPI_MAX22522_BUFF_SIZE / 4U] = {0U};
	size_t pos = 0U;

	data->block_len = MIN(spi_max22522_get_remaining(ctx), SPI_MAX22522_BUFF_SIZE);

	while (pos < data->block_len && spi_context_tx_on(ctx)) {
		size_t len = MIN(ctx->tx_len, data->block_len - pos);

		if (spi_context_tx_buf_on(ctx)) {
			memcpy((uint8_t *)words + pos, ctx->tx_buf, len);
		}
		spi_context_update_tx(ctx, 1U, len);
		pos += len;
	}

	for (size_t i = 0U; i < DIV_ROUND_UP(data->block_len, 4U); i++) {
		config->regs->wr_buff[i] = words[i];
	}

	config->regs->transfer_config =
		data->transfer_config |
		FIELD_PREP(SPI_MAX22522_TRANSFER_CONFIG_SIZE, data->block_len * 8U - 1U);
	config->regs->gen_config = SPI_MAX22522_GEN_CONFIG_ENABLE | SPI_MAX22522_GEN_CONFIG_START;
}

static void spi_max22522_finish_block(const struct device *dev)
{
	const struct spi_max22522_config *config = dev->config;
	struct spi_max22522_data *data = dev->data;
	struct spi_context *ctx = &data->ctx;
	uint32_t words[SPI_MAX22522_BUFF_SIZE / 4U];
	size_t pos = 0U;

	if (!spi_context_rx_on(ctx)) {
		return;
	}

	for (size_t i = 0U; i < DIV_ROUND_UP(data->block_len, 4U); i++) {
		words[i] = config->regs->rd_buff[i];
	}

	while (pos < data->block_len && spi_context_rx_on(ctx)) {
		size_t len = MIN(ctx->rx_len, data->block_len - pos);

		if (spi_context_rx_buf_on(ctx)) {
			memcpy(ctx->rx_buf, (uint8_t *)words + pos, len);
		}
		spi_context_update_rx(ctx, 1U, len);
		pos += len;
	}
}

static void spi_max22522_isr(const struct device *dev)
{
	struct spi_max22522_data *data = dev->data;

	spi_max22522_finish_block(dev);

	if (spi_max22522_get_remaining(&data->ctx) > 0U) {
		spi_max22522_start_block(dev);
	} else {
		spi_max22522_set_cs(dev, false);
		spi_context_complete(&data->ctx, dev, 0);
	}
}

static int spi_max22522_transceive_common(const struct device *dev,
					  const struct spi_config *spi_cfg,
					  const struct spi_buf_set *tx_bufs,
					  const struct spi_buf_set *rx_bufs, bool asynchronous,
					  spi_callback_t callback, void *userdata)
{
	const struct spi_max22522_config *config = dev->config;
	struct spi_max22522_data *data = dev->data;
	struct spi_context *ctx = &data->ctx;
	int ret;

	spi_context_lock(ctx, asynchronous, callback, userdata, spi_cfg);

	ret = spi_max22522_configure(dev, spi_cfg);
	if (ret != 0) {
		goto out;
	}

	spi_context_buffers_setup(ctx, tx_bufs, rx_bufs, 1U);

	if (spi_max22522_get_remaining(ctx) > 0U) {
		spi_max22522_set_cs(dev, true);
		spi_max22522_start_block(dev);
	} else {
		spi_context_complete(ctx, dev, 0);
	}

	ret = spi_context_wait_for_completion(ctx);
	if (ret == -ETIMEDOUT) {
		config->regs->gen_config = 0U;
		config->regs->gen_config = SPI_MAX22522_GEN_CONFIG_ENABLE;
		spi_max22522_set_cs(dev, false);
	}

out:
	spi_context_release(ctx, ret);

	return ret;
}

static int spi_max22522_transceive(const struct device *dev, const struct spi_config *spi_cfg,
				   const struct spi_buf_set *tx_bufs,
				   const struct spi_buf_set *rx_bufs)
{
	return spi_max22522_transceive_common(dev, spi_cfg, tx_bufs, rx_bufs, false, NULL, NULL);
}

#ifdef CONFIG_SPI_ASYNC
static int spi_max22522_transceive_async(const struct device *dev, const struct spi_config *spi_cfg,
					 const struct spi_buf_set *tx_bufs,
					 const struct spi_buf_set *rx_bufs, spi_callback_t callback,
					 void *userdata)
{
	return spi_max22522_transceive_common(dev, spi_cfg, tx_bufs, rx_bufs, true, callback,
					      userdata);
}
#endif

static int spi_max22522_release(const struct device *dev, const struct spi_config *spi_cfg)
{
	const struct spi_max22522_config *config = dev->config;
	struct spi_max22522_data *data = dev->data;

	ARG_UNUSED(spi_cfg);

	data->transfer_config |= SPI_MAX22522_TRANSFER_CONFIG_CS_POL;
	config->regs->transfer_config = data->transfer_config;
	spi_context_unlock_unconditionally(&data->ctx);

	return 0;
}

static int spi_max22522_init(const struct device *dev)
{
	const struct spi_max22522_config *config = dev->config;
	struct spi_max22522_data *data = dev->data;
	int ret;

	if (!device_is_ready(config->clock_dev)) {
		return -ENODEV;
	}

	/* Chip select has to be inactive before the pins are connected */
	data->transfer_config = SPI_MAX22522_TRANSFER_CONFIG_CS_POL;
	config->regs->transfer_config = data->transfer_config;
	config->regs->gen_config = SPI_MAX22522_GEN_CONFIG_ENABLE;

	ret = pinctrl_apply_state(config->pinctrl, PINCTRL_STATE_DEFAULT);
	if (ret != 0) {
		return ret;
	}

	ret = spi_context_cs_configure_all(&data->ctx);
	if (ret != 0) {
		return ret;
	}

	config->irq_connect();
	spi_context_unlock_unconditionally(&data->ctx);

	return 0;
}

static DEVICE_API(spi, spi_max22522_api) = {
	.transceive = spi_max22522_transceive,
#ifdef CONFIG_SPI_ASYNC
	.transceive_async = spi_max22522_transceive_async,
#endif
#ifdef CONFIG_SPI_RTIO
	.iodev_submit = spi_rtio_iodev_default_submit,
#endif
	.release = spi_max22522_release,
};

#define SPI_MAX22522_DEFINE(inst)                                                                  \
	PINCTRL_DT_INST_DEFINE(inst);                                                              \
                                                                                                   \
	static void spi_max22522_irq_connect_##inst(void)                                          \
	{                                                                                          \
		IRQ_CONNECT(DT_INST_IRQN(inst), DT_INST_IRQ(inst, priority), spi_max22522_isr,     \
			    DEVICE_DT_INST_GET(inst), 0U);                                         \
		irq_enable(DT_INST_IRQN(inst));                                                    \
	}                                                                                          \
                                                                                                   \
	static const struct spi_max22522_config spi_max22522_config_##inst = {                     \
		.regs = (struct spi_max22522_regs *)DT_INST_REG_ADDR(inst),                        \
		.clock_dev = DEVICE_DT_GET(DT_INST_CLOCKS_CTLR(inst)),                             \
		.pinctrl = PINCTRL_DT_INST_DEV_CONFIG_GET(inst),                                   \
		.irq_connect = spi_max22522_irq_connect_##inst,                                    \
	};                                                                                         \
	static struct spi_max22522_data spi_max22522_data_##inst = {                               \
		SPI_CONTEXT_INIT_LOCK(spi_max22522_data_##inst, ctx),                              \
		SPI_CONTEXT_INIT_SYNC(spi_max22522_data_##inst, ctx),                              \
		SPI_CONTEXT_CS_GPIOS_INITIALIZE(DT_DRV_INST(inst), ctx)};                          \
                                                                                                   \
	SPI_DEVICE_DT_INST_DEFINE(inst, spi_max22522_init, NULL, &spi_max22522_data_##inst,        \
				  &spi_max22522_config_##inst, POST_KERNEL,                        \
				  CONFIG_SPI_INIT_PRIORITY, &spi_max22522_api);

DT_INST_FOREACH_STATUS_OKAY(SPI_MAX22522_DEFINE)
