/*
 * Copyright The Zephyr Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT adi_max22522_counter

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/counter.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

struct counter_max22522_regs {
	volatile uint32_t counter;
	volatile uint32_t limit;
	volatile uint32_t compare;
	volatile uint32_t config;
	volatile uint32_t irq_ctrl;
	volatile uint32_t status;
};

#define COUNTER_MAX22522_CONFIG_ENABLE_CYCLE BIT(0)

/* Bits of irq_ctrl and status */
#define COUNTER_MAX22522_INT_COMPARE  BIT(1)
#define COUNTER_MAX22522_INT_OVERFLOW BIT(0)

struct counter_max22522_config {
	struct counter_config_info info;
	struct counter_max22522_regs *regs;
	const struct device *clock_dev;
	unsigned int irq;
	void (*irq_config)(void);
};

struct counter_max22522_data {
	struct k_spinlock lock;
	counter_alarm_callback_t alarm_callback;
	void *alarm_user_data;
	counter_top_callback_t top_callback;
	void *top_user_data;
	uint32_t guard_period;
	/* The alarm was set too late and expires immediately */
	bool alarm_late;
};

static void counter_max22522_irq_enable(const struct device *dev, uint32_t interrupt)
{
	const struct counter_max22522_config *config = dev->config;

	config->regs->irq_ctrl |= interrupt;
}

static void counter_max22522_irq_disable(const struct device *dev, uint32_t interrupt)
{
	const struct counter_max22522_config *config = dev->config;

	config->regs->irq_ctrl &= ~interrupt;
}

/* Both operands are at most top */
static uint32_t counter_max22522_add(uint32_t a, uint32_t b, uint32_t top)
{
	return b <= top - a ? a + b : b - (top - a) - 1U;
}

static uint32_t counter_max22522_sub(uint32_t a, uint32_t b, uint32_t top)
{
	return a >= b ? a - b : top - b + a + 1U;
}

static int counter_max22522_start(const struct device *dev)
{
	const struct counter_max22522_config *config = dev->config;

	config->regs->config = COUNTER_MAX22522_CONFIG_ENABLE_CYCLE;

	return 0;
}

/* This also resets the counter */
static int counter_max22522_stop(const struct device *dev)
{
	const struct counter_max22522_config *config = dev->config;

	config->regs->config = 0U;

	return 0;
}

static int counter_max22522_reset(const struct device *dev)
{
	const struct counter_max22522_config *config = dev->config;
	struct counter_max22522_data *data = dev->data;
	k_spinlock_key_t key = k_spin_lock(&data->lock);
	uint32_t timer_config = config->regs->config;

	config->regs->config = 0U;
	config->regs->config = timer_config;
	k_spin_unlock(&data->lock, key);

	return 0;
}

static int counter_max22522_get_value(const struct device *dev, uint32_t *ticks)
{
	const struct counter_max22522_config *config = dev->config;

	*ticks = config->regs->counter;

	return 0;
}

static uint32_t counter_max22522_get_top_value(const struct device *dev)
{
	const struct counter_max22522_config *config = dev->config;

	return config->regs->limit;
}

static int counter_max22522_set_alarm(const struct device *dev, uint8_t chan_id,
				      const struct counter_alarm_cfg *cfg)
{
	const struct counter_max22522_config *config = dev->config;
	struct counter_max22522_data *data = dev->data;
	uint32_t top = counter_max22522_get_top_value(dev);
	bool absolute = (cfg->flags & COUNTER_ALARM_CFG_ABSOLUTE) != 0U;
	uint32_t ticks = cfg->ticks;
	uint32_t max_distance;
	uint32_t distance;
	uint32_t now;
	bool expire_when_late;
	k_spinlock_key_t key;
	int ret = 0;

	if (ticks > top) {
		return -EINVAL;
	}

	key = k_spin_lock(&data->lock);

	if (data->alarm_callback != NULL) {
		k_spin_unlock(&data->lock, key);
		return -EBUSY;
	}

	if (absolute) {
		max_distance = top - data->guard_period;
		expire_when_late = (cfg->flags & COUNTER_ALARM_CFG_EXPIRE_WHEN_LATE) != 0U;
	} else {
		/* The counter can only pass short relative alarms before they are set */
		expire_when_late = ticks < top / 2U;
		max_distance = expire_when_late ? top / 2U : top;
		ticks = counter_max22522_add(config->regs->counter, ticks, top);
	}

	data->alarm_callback = cfg->callback;
	data->alarm_user_data = cfg->user_data;
	config->regs->compare = ticks;
	config->regs->status = COUNTER_MAX22522_INT_COMPARE;

	/* The distance is at its maximum if the counter has just reached the alarm */
	now = config->regs->counter;
	distance = counter_max22522_sub(counter_max22522_sub(ticks, 1U, top), now, top);
	if (distance <= max_distance) {
		counter_max22522_irq_enable(dev, COUNTER_MAX22522_INT_COMPARE);
	} else {
		if (absolute) {
			ret = -ETIME;
		}
		if (expire_when_late) {
			data->alarm_late = true;
			NVIC_SetPendingIRQ(config->irq);
		} else {
			data->alarm_callback = NULL;
		}
	}

	k_spin_unlock(&data->lock, key);

	return ret;
}

static int counter_max22522_cancel_alarm(const struct device *dev, uint8_t chan_id)
{
	struct counter_max22522_data *data = dev->data;
	k_spinlock_key_t key = k_spin_lock(&data->lock);

	counter_max22522_irq_disable(dev, COUNTER_MAX22522_INT_COMPARE);
	data->alarm_callback = NULL;
	data->alarm_late = false;
	k_spin_unlock(&data->lock, key);

	return 0;
}

static int counter_max22522_set_top_value(const struct device *dev,
					  const struct counter_top_cfg *cfg)
{
	const struct counter_max22522_config *config = dev->config;
	struct counter_max22522_data *data = dev->data;
	uint32_t timer_config;
	k_spinlock_key_t key;
	bool late;
	int ret = 0;

	if (cfg->ticks == 0U) {
		return -EINVAL;
	}

	key = k_spin_lock(&data->lock);

	if (data->alarm_callback != NULL) {
		k_spin_unlock(&data->lock, key);
		return -EBUSY;
	}

	counter_max22522_irq_disable(dev, COUNTER_MAX22522_INT_OVERFLOW);
	data->top_callback = cfg->callback;
	data->top_user_data = cfg->user_data;

	timer_config = config->regs->config;
	late = config->regs->counter >= cfg->ticks;
	if ((cfg->flags & COUNTER_TOP_CFG_DONT_RESET) == 0U) {
		config->regs->config = 0U;
	} else if (late) {
		/* The hardware also resets a counter that is above the new limit */
		config->regs->config = 0U;
		ret = -ETIME;
	} else {
		/* The counter continues */
	}

	config->regs->limit = cfg->ticks;
	config->regs->status = COUNTER_MAX22522_INT_OVERFLOW;
	config->regs->config = timer_config;
	if (cfg->callback != NULL) {
		counter_max22522_irq_enable(dev, COUNTER_MAX22522_INT_OVERFLOW);
	}

	k_spin_unlock(&data->lock, key);

	return ret;
}

static uint32_t counter_max22522_get_pending_int(const struct device *dev)
{
	const struct counter_max22522_config *config = dev->config;
	uint32_t pending = config->regs->status & config->regs->irq_ctrl;

	return pending != 0U ? 1U : 0U;
}

static uint32_t counter_max22522_get_guard_period(const struct device *dev, uint32_t flags)
{
	const struct counter_max22522_data *data = dev->data;

	return data->guard_period;
}

static int counter_max22522_set_guard_period(const struct device *dev, uint32_t ticks,
					     uint32_t flags)
{
	struct counter_max22522_data *data = dev->data;

	if (ticks >= counter_max22522_get_top_value(dev)) {
		return -EINVAL;
	}

	data->guard_period = ticks;

	return 0;
}

static uint32_t counter_max22522_get_freq(const struct device *dev)
{
	const struct counter_max22522_config *config = dev->config;
	uint32_t rate;

	if (clock_control_get_rate(config->clock_dev, NULL, &rate) != 0) {
		return 0U;
	}

	return rate;
}

static void counter_max22522_isr(const struct device *dev)
{
	const struct counter_max22522_config *config = dev->config;
	struct counter_max22522_data *data = dev->data;
	counter_alarm_callback_t alarm_callback = NULL;
	counter_top_callback_t top_callback = NULL;
	void *alarm_user_data = data->alarm_user_data;
	void *top_user_data = data->top_user_data;
	k_spinlock_key_t key = k_spin_lock(&data->lock);
	uint32_t pending = config->regs->status & config->regs->irq_ctrl;
	uint32_t now;

	config->regs->status = pending;

	if ((pending & COUNTER_MAX22522_INT_COMPARE) != 0U || data->alarm_late) {
		counter_max22522_irq_disable(dev, COUNTER_MAX22522_INT_COMPARE);
		alarm_callback = data->alarm_callback;
		data->alarm_callback = NULL;
		data->alarm_late = false;
	}

	if ((pending & COUNTER_MAX22522_INT_OVERFLOW) != 0U) {
		top_callback = data->top_callback;
	}

	now = config->regs->counter;
	k_spin_unlock(&data->lock, key);

	if (alarm_callback != NULL) {
		alarm_callback(dev, 0U, now, alarm_user_data);
	}

	if (top_callback != NULL) {
		top_callback(dev, top_user_data);
	}
}

static int counter_max22522_init(const struct device *dev)
{
	const struct counter_max22522_config *config = dev->config;

	if (!device_is_ready(config->clock_dev)) {
		return -ENODEV;
	}

	/* The timer may still run after a system reset */
	config->regs->config = 0U;
	config->regs->irq_ctrl = 0U;
	config->regs->limit = config->info.max_top_value;
	config->regs->status = COUNTER_MAX22522_INT_COMPARE | COUNTER_MAX22522_INT_OVERFLOW;
	config->irq_config();

	return 0;
}

static DEVICE_API(counter, counter_max22522_api) = {
	.start = counter_max22522_start,
	.stop = counter_max22522_stop,
	.reset = counter_max22522_reset,
	.get_value = counter_max22522_get_value,
	.set_alarm = counter_max22522_set_alarm,
	.cancel_alarm = counter_max22522_cancel_alarm,
	.set_top_value = counter_max22522_set_top_value,
	.get_pending_int = counter_max22522_get_pending_int,
	.get_top_value = counter_max22522_get_top_value,
	.get_guard_period = counter_max22522_get_guard_period,
	.set_guard_period = counter_max22522_set_guard_period,
	.get_freq = counter_max22522_get_freq,
};

#define COUNTER_MAX22522_DEFINE(inst)                                                              \
	static void counter_max22522_irq_config_##inst(void)                                       \
	{                                                                                          \
		IRQ_CONNECT(DT_IRQN(DT_INST_PARENT(inst)), DT_IRQ(DT_INST_PARENT(inst), priority), \
			    counter_max22522_isr, DEVICE_DT_INST_GET(inst), 0U);                   \
		irq_enable(DT_IRQN(DT_INST_PARENT(inst)));                                         \
	}                                                                                          \
                                                                                                   \
	static const struct counter_max22522_config counter_max22522_config_##inst = {             \
		.info =                                                                            \
			{                                                                          \
				.max_top_value = UINT32_MAX,                                       \
				.flags = COUNTER_CONFIG_INFO_COUNT_UP,                             \
				.channels = 1U,                                                    \
			},                                                                         \
		.regs = (struct counter_max22522_regs *)DT_REG_ADDR(DT_INST_PARENT(inst)),         \
		.clock_dev = DEVICE_DT_GET(DT_CLOCKS_CTLR(DT_INST_PARENT(inst))),                  \
		.irq = DT_IRQN(DT_INST_PARENT(inst)),                                              \
		.irq_config = counter_max22522_irq_config_##inst,                                  \
	};                                                                                         \
                                                                                                   \
	static struct counter_max22522_data counter_max22522_data_##inst;                          \
                                                                                                   \
	DEVICE_DT_INST_DEFINE(inst, counter_max22522_init, NULL, &counter_max22522_data_##inst,    \
			      &counter_max22522_config_##inst, POST_KERNEL,                        \
			      CONFIG_COUNTER_INIT_PRIORITY, &counter_max22522_api);

DT_INST_FOREACH_STATUS_OKAY(COUNTER_MAX22522_DEFINE)

BUILD_ASSERT(DT_HAS_COMPAT_STATUS_OKAY(adi_max22522_pwm) == 0,
	     "The counter and the PWM output use the same timer");
