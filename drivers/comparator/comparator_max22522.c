/*
 * Copyright The Zephyr Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT adi_max22522_comparator

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/drivers/comparator.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

struct comparator_max22522_regs {
	volatile uint32_t cmp;
};

struct comparator_max22522_int_regs {
	volatile uint32_t int_set;
	volatile uint32_t interrupt;
};

#define COMPARATOR_MAX22522_EN      BIT(15)
#define COMPARATOR_MAX22522_OUT     BIT(14)
#define COMPARATOR_MAX22522_FILT_EN BIT(4)
#define COMPARATOR_MAX22522_SLOW_EN BIT(3)
#define COMPARATOR_MAX22522_IN      GENMASK(2, 1)
#define COMPARATOR_MAX22522_HYST    BIT(0)

#define COMPARATOR_MAX22522_INT_SET_DEB_EN   BIT(2)
#define COMPARATOR_MAX22522_INT_SET_EDGE_SEL GENMASK(1, 0)

#define COMPARATOR_MAX22522_EDGE_SEL_RISING  0U
#define COMPARATOR_MAX22522_EDGE_SEL_FALLING 1U
#define COMPARATOR_MAX22522_EDGE_SEL_BOTH    2U

/* The flag is also set while the interrupt is disabled, and cleared by writing 1 */
#define COMPARATOR_MAX22522_INT_EN   BIT(8)
#define COMPARATOR_MAX22522_INT_FLAG BIT(0)

struct comparator_max22522_config {
	struct comparator_max22522_regs *regs;
	struct comparator_max22522_int_regs *int_regs;
	uint32_t cmp_value;
	uint32_t int_set_value;
	void (*irq_config)(void);
};

struct comparator_max22522_data {
	enum comparator_trigger trigger;
	comparator_callback_t callback;
	void *user_data;
};

static bool comparator_max22522_clear_flag(const struct device *dev, uint32_t enable)
{
	const struct comparator_max22522_config *config = dev->config;

	if ((config->int_regs->interrupt & COMPARATOR_MAX22522_INT_FLAG) == 0U) {
		return false;
	}

	config->int_regs->interrupt = enable | COMPARATOR_MAX22522_INT_FLAG;

	return true;
}

static void comparator_max22522_disable_interrupt(const struct device *dev)
{
	const struct comparator_max22522_config *config = dev->config;

	config->int_regs->interrupt = 0U;
}

static void comparator_max22522_enable_interrupt(const struct device *dev)
{
	const struct comparator_max22522_config *config = dev->config;
	const struct comparator_max22522_data *data = dev->data;

	if (data->callback != NULL && data->trigger != COMPARATOR_TRIGGER_NONE) {
		config->int_regs->interrupt = COMPARATOR_MAX22522_INT_EN;
	}
}

static int comparator_max22522_get_output(const struct device *dev)
{
	const struct comparator_max22522_config *config = dev->config;

	return (config->regs->cmp & COMPARATOR_MAX22522_OUT) != 0U ? 1 : 0;
}

static int comparator_max22522_set_trigger(const struct device *dev,
					   enum comparator_trigger trigger)
{
	const struct comparator_max22522_config *config = dev->config;
	struct comparator_max22522_data *data = dev->data;
	uint32_t edge = COMPARATOR_MAX22522_EDGE_SEL_RISING;

	switch (trigger) {
	case COMPARATOR_TRIGGER_NONE:
	case COMPARATOR_TRIGGER_RISING_EDGE:
		break;
	case COMPARATOR_TRIGGER_FALLING_EDGE:
		edge = COMPARATOR_MAX22522_EDGE_SEL_FALLING;
		break;
	case COMPARATOR_TRIGGER_BOTH_EDGES:
		edge = COMPARATOR_MAX22522_EDGE_SEL_BOTH;
		break;
	default:
		return -EINVAL;
	}

	comparator_max22522_disable_interrupt(dev);

	data->trigger = trigger;
	config->int_regs->int_set =
		config->int_set_value | FIELD_PREP(COMPARATOR_MAX22522_INT_SET_EDGE_SEL, edge);
	comparator_max22522_clear_flag(dev, 0U);

	comparator_max22522_enable_interrupt(dev);

	return 0;
}

static int comparator_max22522_trigger_is_pending(const struct device *dev)
{
	const struct comparator_max22522_config *config = dev->config;
	const struct comparator_max22522_data *data = dev->data;
	uint32_t enable = config->int_regs->interrupt & COMPARATOR_MAX22522_INT_EN;

	if (data->trigger == COMPARATOR_TRIGGER_NONE) {
		return 0;
	}

	return comparator_max22522_clear_flag(dev, enable) ? 1 : 0;
}

static int comparator_max22522_set_trigger_callback(const struct device *dev,
						    comparator_callback_t callback, void *user_data)
{
	struct comparator_max22522_data *data = dev->data;

	comparator_max22522_disable_interrupt(dev);

	data->callback = callback;
	data->user_data = user_data;

	if (callback != NULL && comparator_max22522_trigger_is_pending(dev) == 1) {
		callback(dev, user_data);
	}

	comparator_max22522_enable_interrupt(dev);

	return 0;
}

static void comparator_max22522_isr(const struct device *dev)
{
	const struct comparator_max22522_config *config = dev->config;
	const struct comparator_max22522_data *data = dev->data;

	/* The interrupt can still be pending in the NVIC after it was disabled */
	if ((config->int_regs->interrupt & COMPARATOR_MAX22522_INT_EN) == 0U) {
		return;
	}

	if (comparator_max22522_clear_flag(dev, COMPARATOR_MAX22522_INT_EN)) {
		data->callback(dev, data->user_data);
	}
}

static int comparator_max22522_init(const struct device *dev)
{
	const struct comparator_max22522_config *config = dev->config;

	comparator_max22522_disable_interrupt(dev);
	config->regs->cmp = config->cmp_value;
	config->irq_config();

	return comparator_max22522_set_trigger(dev, COMPARATOR_TRIGGER_NONE);
}

static DEVICE_API(comparator, comparator_max22522_api) = {
	.get_output = comparator_max22522_get_output,
	.set_trigger = comparator_max22522_set_trigger,
	.set_trigger_callback = comparator_max22522_set_trigger_callback,
	.trigger_is_pending = comparator_max22522_trigger_is_pending,
};

/* The values of the enum start with 1, as in the register */
#define COMPARATOR_MAX22522_CMP(inst)                                                              \
	(COMPARATOR_MAX22522_EN |                                                                  \
	 FIELD_PREP(COMPARATOR_MAX22522_IN, DT_INST_ENUM_IDX(inst, adi_input_range) + 1U) |        \
	 FIELD_PREP(COMPARATOR_MAX22522_FILT_EN, DT_INST_PROP(inst, adi_filter)) |                 \
	 FIELD_PREP(COMPARATOR_MAX22522_SLOW_EN, DT_INST_PROP(inst, adi_slow)) |                   \
	 FIELD_PREP(COMPARATOR_MAX22522_HYST, DT_INST_PROP(inst, adi_hysteresis)))

#define COMPARATOR_MAX22522_DEFINE(inst)                                                           \
	static void comparator_max22522_irq_config_##inst(void)                                    \
	{                                                                                          \
		IRQ_CONNECT(DT_INST_IRQN(inst), DT_INST_IRQ(inst, priority),                       \
			    comparator_max22522_isr, DEVICE_DT_INST_GET(inst), 0U);                \
		irq_enable(DT_INST_IRQN(inst));                                                    \
	}                                                                                          \
                                                                                                   \
	static const struct comparator_max22522_config comparator_max22522_config_##inst = {       \
		.regs = (struct comparator_max22522_regs *)DT_INST_REG_ADDR_BY_NAME(inst,          \
										    control),      \
		.int_regs = (struct comparator_max22522_int_regs *)DT_INST_REG_ADDR_BY_NAME(       \
			inst, interrupt),                                                          \
		.cmp_value = COMPARATOR_MAX22522_CMP(inst),                                        \
		.int_set_value = FIELD_PREP(COMPARATOR_MAX22522_INT_SET_DEB_EN,                    \
					    DT_INST_PROP(inst, adi_debounce)),                     \
		.irq_config = comparator_max22522_irq_config_##inst,                               \
	};                                                                                         \
                                                                                                   \
	static struct comparator_max22522_data comparator_max22522_data_##inst;                    \
                                                                                                   \
	DEVICE_DT_INST_DEFINE(inst, comparator_max22522_init, NULL,                                \
			      &comparator_max22522_data_##inst,                                    \
			      &comparator_max22522_config_##inst, POST_KERNEL,                     \
			      CONFIG_COMPARATOR_INIT_PRIORITY, &comparator_max22522_api);

DT_INST_FOREACH_STATUS_OKAY(COMPARATOR_MAX22522_DEFINE)
