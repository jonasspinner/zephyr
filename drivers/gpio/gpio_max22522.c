/*
 * Copyright The Zephyr Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/gpio/gpio_utils.h>
#include <zephyr/irq.h>
#include <zephyr/sys/util.h>

#define DT_DRV_COMPAT adi_max22522_gpio

struct gpio_max22522_regs {
	volatile uint32_t out;
	volatile uint32_t in;
	volatile uint32_t pud_dis;
	volatile uint32_t pud_sel;
	volatile uint32_t alt_func;
	volatile uint32_t en;
};

#define GPIO_MAX22522_ALT_FUNC_IRQ_EN  BIT(6)
#define GPIO_MAX22522_ALT_FUNC_IRQ_POL BIT(15)

/* The only pin of a bank with an interrupt */
#define GPIO_MAX22522_IRQ_PIN 0U

struct gpio_max22522_config {
	struct gpio_driver_config common;
	struct gpio_max22522_regs *regs;
	uint32_t irq;
	void (*irq_connect)(void);
};

struct gpio_max22522_data {
	struct gpio_driver_data common;
	sys_slist_t callbacks;
	/* Output values, and the outputs that only drive one of the two levels */
	uint8_t out;
	uint8_t open_drain;
	uint8_t open_source;
	uint8_t outputs;
	/* Emulated edges */
	bool edge;
	bool rising;
	bool falling;
};

static void gpio_max22522_update_field(volatile uint32_t *reg, uint32_t mask, uint32_t value)
{
	*reg = (*reg & ~mask) | (value & mask);
}

/* Has to be called with interrupts locked, which also protects against the pinctrl driver */
static void gpio_max22522_write_outputs(const struct device *dev)
{
	const struct gpio_max22522_config *config = dev->config;
	struct gpio_max22522_data *data = dev->data;
	uint32_t out = (data->out & ~data->open_drain) | data->open_source;
	uint32_t off = (data->open_drain & data->out) | (data->open_source & ~data->out);
	uint32_t enable = data->outputs & ~off;

	/* Release pins first, so that no pin drives the wrong level in between */
	config->regs->en &= enable;
	config->regs->out = out;
	config->regs->en = enable;
}

static int gpio_max22522_pin_configure(const struct device *dev, gpio_pin_t pin, gpio_flags_t flags)
{
	const struct gpio_max22522_config *config = dev->config;
	struct gpio_max22522_data *data = dev->data;
	uint32_t mask = BIT(pin);
	unsigned int key;

	key = irq_lock();

	if ((flags & GPIO_OUTPUT) != 0U && pin == GPIO_MAX22522_IRQ_PIN &&
	    (config->regs->alt_func & GPIO_MAX22522_ALT_FUNC_IRQ_EN) != 0U) {
		irq_unlock(key);
		return -EBUSY;
	}

	if ((flags & (GPIO_PULL_UP | GPIO_PULL_DOWN)) != 0U) {
		gpio_max22522_update_field(&config->regs->pud_sel, mask,
					   (flags & GPIO_PULL_UP) != 0U ? mask : 0U);
		gpio_max22522_update_field(&config->regs->pud_dis, mask, 0U);
	} else {
		gpio_max22522_update_field(&config->regs->pud_dis, mask, mask);
	}

	if ((flags & GPIO_OUTPUT_INIT_HIGH) != 0U) {
		data->out |= mask;
	} else if ((flags & GPIO_OUTPUT_INIT_LOW) != 0U) {
		data->out &= ~mask;
	}
	WRITE_BIT(data->open_drain, pin, (flags & GPIO_OPEN_DRAIN) == GPIO_OPEN_DRAIN);
	WRITE_BIT(data->open_source, pin, (flags & GPIO_OPEN_DRAIN) == GPIO_OPEN_SOURCE);
	WRITE_BIT(data->outputs, pin, (flags & GPIO_OUTPUT) != 0U);
	gpio_max22522_write_outputs(dev);

	irq_unlock(key);

	return 0;
}

static int gpio_max22522_port_get_raw(const struct device *dev, gpio_port_value_t *value)
{
	const struct gpio_max22522_config *config = dev->config;

	*value = config->regs->in & config->common.port_pin_mask;

	return 0;
}

static int gpio_max22522_port_set_masked_raw(const struct device *dev, gpio_port_pins_t mask,
					     gpio_port_value_t value)
{
	struct gpio_max22522_data *data = dev->data;
	unsigned int key = irq_lock();

	data->out = (data->out & ~mask) | (value & mask);
	gpio_max22522_write_outputs(dev);
	irq_unlock(key);

	return 0;
}

static int gpio_max22522_port_set_bits_raw(const struct device *dev, gpio_port_pins_t pins)
{
	return gpio_max22522_port_set_masked_raw(dev, pins, pins);
}

static int gpio_max22522_port_clear_bits_raw(const struct device *dev, gpio_port_pins_t pins)
{
	return gpio_max22522_port_set_masked_raw(dev, pins, 0U);
}

static int gpio_max22522_port_toggle_bits(const struct device *dev, gpio_port_pins_t pins)
{
	struct gpio_max22522_data *data = dev->data;
	unsigned int key = irq_lock();

	data->out ^= pins;
	gpio_max22522_write_outputs(dev);
	irq_unlock(key);

	return 0;
}

static int gpio_max22522_pin_interrupt_configure(const struct device *dev, gpio_pin_t pin,
						 enum gpio_int_mode mode, enum gpio_int_trig trig)
{
	const struct gpio_max22522_config *config = dev->config;
	struct gpio_max22522_data *data = dev->data;
	uint32_t alt_func = GPIO_MAX22522_ALT_FUNC_IRQ_EN;
	unsigned int key;

	if (pin != GPIO_MAX22522_IRQ_PIN) {
		return mode == GPIO_INT_MODE_DISABLED ? 0 : -ENOTSUP;
	}

	key = irq_lock();

	gpio_max22522_update_field(&config->regs->alt_func,
				   GPIO_MAX22522_ALT_FUNC_IRQ_EN | GPIO_MAX22522_ALT_FUNC_IRQ_POL,
				   0U);
	irq_disable(config->irq);

	if (mode == GPIO_INT_MODE_DISABLED) {
		NVIC_ClearPendingIRQ(config->irq);
		irq_unlock(key);
		return 0;
	}

	if ((data->outputs & BIT(pin)) != 0U) {
		irq_unlock(key);
		return -ENOTSUP;
	}

	/*
	 * The interrupt is active as long as the pin has the selected level. Wait for the level
	 * that the pin does not have to detect edges.
	 */
	data->edge = mode == GPIO_INT_MODE_EDGE;
	data->rising = (trig & GPIO_INT_TRIG_HIGH) != 0U;
	data->falling = (trig & GPIO_INT_TRIG_LOW) != 0U;
	if (data->edge ? (config->regs->in & BIT(pin)) == 0U : data->rising) {
		alt_func |= GPIO_MAX22522_ALT_FUNC_IRQ_POL;
	}
	gpio_max22522_update_field(&config->regs->alt_func,
				   GPIO_MAX22522_ALT_FUNC_IRQ_EN | GPIO_MAX22522_ALT_FUNC_IRQ_POL,
				   alt_func);
	NVIC_ClearPendingIRQ(config->irq);
	irq_enable(config->irq);

	irq_unlock(key);

	return 0;
}

static int gpio_max22522_manage_callback(const struct device *dev, struct gpio_callback *callback,
					 bool set)
{
	struct gpio_max22522_data *data = dev->data;

	return gpio_manage_callback(&data->callbacks, callback, set);
}

static void gpio_max22522_isr(const struct device *dev)
{
	const struct gpio_max22522_config *config = dev->config;
	struct gpio_max22522_data *data = dev->data;

	if (data->edge) {
		bool high = (config->regs->alt_func & GPIO_MAX22522_ALT_FUNC_IRQ_POL) != 0U;

		/* Wait for the opposite level, which also ends the current interrupt */
		gpio_max22522_update_field(&config->regs->alt_func, GPIO_MAX22522_ALT_FUNC_IRQ_POL,
					   high ? 0U : GPIO_MAX22522_ALT_FUNC_IRQ_POL);
		if (!(high ? data->rising : data->falling)) {
			return;
		}
	}

	gpio_fire_callbacks(&data->callbacks, dev, BIT(GPIO_MAX22522_IRQ_PIN));
}

static int gpio_max22522_init(const struct device *dev)
{
	const struct gpio_max22522_config *config = dev->config;

	config->irq_connect();

	return 0;
}

static DEVICE_API(gpio, gpio_max22522_api) = {
	.pin_configure = gpio_max22522_pin_configure,
	.port_get_raw = gpio_max22522_port_get_raw,
	.port_set_masked_raw = gpio_max22522_port_set_masked_raw,
	.port_set_bits_raw = gpio_max22522_port_set_bits_raw,
	.port_clear_bits_raw = gpio_max22522_port_clear_bits_raw,
	.port_toggle_bits = gpio_max22522_port_toggle_bits,
	.pin_interrupt_configure = gpio_max22522_pin_interrupt_configure,
	.manage_callback = gpio_max22522_manage_callback,
};

#define GPIO_MAX22522_DEFINE(inst)                                                                 \
	static void gpio_max22522_irq_connect_##inst(void)                                         \
	{                                                                                          \
		IRQ_CONNECT(DT_INST_IRQN(inst), DT_INST_IRQ(inst, priority), gpio_max22522_isr,    \
			    DEVICE_DT_INST_GET(inst), 0U);                                         \
	}                                                                                          \
                                                                                                   \
	static const struct gpio_max22522_config gpio_max22522_config_##inst = {                   \
		.common = GPIO_COMMON_CONFIG_FROM_DT_INST(inst),                                   \
		.regs = (struct gpio_max22522_regs *)DT_INST_REG_ADDR(inst),                       \
		.irq = DT_INST_IRQN(inst),                                                         \
		.irq_connect = gpio_max22522_irq_connect_##inst,                                   \
	};                                                                                         \
	static struct gpio_max22522_data gpio_max22522_data_##inst;                                \
                                                                                                   \
	DEVICE_DT_INST_DEFINE(inst, gpio_max22522_init, NULL, &gpio_max22522_data_##inst,          \
			      &gpio_max22522_config_##inst, PRE_KERNEL_1,                          \
			      CONFIG_GPIO_INIT_PRIORITY, &gpio_max22522_api);

DT_INST_FOREACH_STATUS_OKAY(GPIO_MAX22522_DEFINE)
