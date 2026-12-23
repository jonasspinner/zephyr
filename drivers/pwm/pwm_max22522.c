/*
 * Copyright The Zephyr Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT adi_max22522_pwm

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/drivers/pwm.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

struct pwm_max22522_regs {
	volatile uint32_t counter;
	volatile uint32_t limit;
	volatile uint32_t compare;
	volatile uint32_t config;
};

#define PWM_MAX22522_CONFIG_PWM_EN       BIT(1)
#define PWM_MAX22522_CONFIG_ENABLE_CYCLE BIT(0)

struct pwm_max22522_config {
	struct pwm_max22522_regs *regs;
	const struct device *clock_dev;
	const struct pinctrl_dev_config *pinctrl;
};

static int pwm_max22522_set_cycles(const struct device *dev, uint32_t channel,
				   uint32_t period_cycles, uint32_t pulse_cycles, pwm_flags_t flags)
{
	const struct pwm_max22522_config *config = dev->config;

	if (channel != 0U || period_cycles == 0U) {
		return -EINVAL;
	}

	/* The output is always high at the start of a period */
	if ((flags & PWM_POLARITY_MASK) == PWM_POLARITY_INVERTED) {
		pulse_cycles = period_cycles - pulse_cycles;
	}

	/* The shortest pulse of the timer is one cycle, but its disabled output is low */
	if (pulse_cycles == 0U) {
		config->regs->config = 0U;
		return 0;
	}

	/*
	 * Changes apply immediately, also if the counter is already above the new limit. The output
	 * is constantly high if the compare value is above the limit.
	 */
	config->regs->compare = pulse_cycles;
	config->regs->limit = period_cycles - 1U;
	config->regs->config = PWM_MAX22522_CONFIG_PWM_EN | PWM_MAX22522_CONFIG_ENABLE_CYCLE;

	return 0;
}

static int pwm_max22522_get_cycles_per_sec(const struct device *dev, uint32_t channel,
					   uint64_t *cycles)
{
	const struct pwm_max22522_config *config = dev->config;
	uint32_t rate;
	int ret;

	if (channel != 0U) {
		return -EINVAL;
	}

	ret = clock_control_get_rate(config->clock_dev, NULL, &rate);
	if (ret != 0) {
		return ret;
	}

	*cycles = rate;

	return 0;
}

static int pwm_max22522_init(const struct device *dev)
{
	const struct pwm_max22522_config *config = dev->config;

	if (!device_is_ready(config->clock_dev)) {
		return -ENODEV;
	}

	/* The timer may still run after a system reset */
	config->regs->config = 0U;

	return pinctrl_apply_state(config->pinctrl, PINCTRL_STATE_DEFAULT);
}

static DEVICE_API(pwm, pwm_max22522_api) = {
	.set_cycles = pwm_max22522_set_cycles,
	.get_cycles_per_sec = pwm_max22522_get_cycles_per_sec,
};

#define PWM_MAX22522_DEFINE(inst)                                                                  \
	PINCTRL_DT_INST_DEFINE(inst);                                                              \
                                                                                                   \
	static const struct pwm_max22522_config pwm_max22522_config_##inst = {                     \
		.regs = (struct pwm_max22522_regs *)DT_REG_ADDR(DT_INST_PARENT(inst)),             \
		.clock_dev = DEVICE_DT_GET(DT_CLOCKS_CTLR(DT_INST_PARENT(inst))),                  \
		.pinctrl = PINCTRL_DT_INST_DEV_CONFIG_GET(inst),                                   \
	};                                                                                         \
                                                                                                   \
	DEVICE_DT_INST_DEFINE(inst, pwm_max22522_init, NULL, NULL, &pwm_max22522_config_##inst,    \
			      POST_KERNEL, CONFIG_PWM_INIT_PRIORITY, &pwm_max22522_api);

DT_INST_FOREACH_STATUS_OKAY(PWM_MAX22522_DEFINE)
