/*
 * Copyright The Zephyr Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT adi_max22522_led

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/drivers/led.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

/* The registers of an LED contain 8 steps each, and start with the most significant bit */
struct led_max22522_regs {
	volatile uint32_t ctrl_msb;
	volatile uint32_t ctrl_lsb;
};

#define LED_MAX22522_STEP_MS 63U
#define LED_MAX22522_STEPS   16U

/* Index of the values of default-state in the devicetree */
#define LED_MAX22522_DEFAULT_STATE_ON  0U
#define LED_MAX22522_DEFAULT_STATE_OFF 1U

struct led_max22522_config {
	/* One element for each LED */
	struct led_max22522_regs *regs;
	const struct led_info *leds;
	const uint8_t *default_states;
	uint32_t num_leds;
};

static int led_max22522_set_pattern(const struct device *dev, uint32_t led, uint16_t pattern)
{
	const struct led_max22522_config *config = dev->config;
	uint32_t index;

	if (led >= config->num_leds) {
		return -EINVAL;
	}

	index = config->leds[led].index;
	config->regs[index].ctrl_msb = pattern >> 8U;
	config->regs[index].ctrl_lsb = pattern & 0xffU;

	return 0;
}

static int led_max22522_on(const struct device *dev, uint32_t led)
{
	return led_max22522_set_pattern(dev, led, UINT16_MAX);
}

static int led_max22522_off(const struct device *dev, uint32_t led)
{
	return led_max22522_set_pattern(dev, led, 0U);
}

static int led_max22522_blink(const struct device *dev, uint32_t led, uint32_t delay_on,
			      uint32_t delay_off)
{
	uint32_t period;
	uint32_t steps_on;
	uint16_t pattern = 0U;

	if (delay_on == 0U || delay_off == 0U) {
		return -EINVAL;
	}

	if (delay_on > LED_MAX22522_STEPS * LED_MAX22522_STEP_MS ||
	    delay_off > LED_MAX22522_STEPS * LED_MAX22522_STEP_MS) {
		return -ENOTSUP;
	}

	steps_on = MAX(DIV_ROUND_CLOSEST(delay_on, LED_MAX22522_STEP_MS), 1U);
	period = steps_on + MAX(DIV_ROUND_CLOSEST(delay_off, LED_MAX22522_STEP_MS), 1U);
	if (period > LED_MAX22522_STEPS || !is_power_of_two(period)) {
		return -ENOTSUP;
	}

	for (uint32_t step = 0U; step < LED_MAX22522_STEPS; step++) {
		if (step % period < steps_on) {
			pattern |= BIT(LED_MAX22522_STEPS - 1U - step);
		}
	}

	return led_max22522_set_pattern(dev, led, pattern);
}

static int led_max22522_get_info(const struct device *dev, uint32_t led,
				 const struct led_info **info)
{
	const struct led_max22522_config *config = dev->config;

	if (led >= config->num_leds) {
		return -EINVAL;
	}

	*info = &config->leds[led];

	return 0;
}

static int led_max22522_init(const struct device *dev)
{
	const struct led_max22522_config *config = dev->config;

	for (uint32_t led = 0U; led < config->num_leds; led++) {
		if (config->default_states[led] == LED_MAX22522_DEFAULT_STATE_ON) {
			(void)led_max22522_on(dev, led);
		} else if (config->default_states[led] == LED_MAX22522_DEFAULT_STATE_OFF) {
			(void)led_max22522_off(dev, led);
		} else {
			/* Keep the state */
		}
	}

	return 0;
}

static DEVICE_API(led, led_max22522_api) = {
	.on = led_max22522_on,
	.off = led_max22522_off,
	.blink = led_max22522_blink,
	.get_info = led_max22522_get_info,
};

#define LED_MAX22522_INFO(node)                                                                    \
	{                                                                                          \
		.label = DT_PROP_OR(node, label, NULL),                                            \
		.index = DT_PROP(node, index),                                                     \
	},

#define LED_MAX22522_DEFAULT_STATE(node) DT_ENUM_IDX(node, default_state),

#define LED_MAX22522_DEFINE(inst)                                                                  \
	static const struct led_info led_max22522_leds_##inst[] = {                                \
		DT_INST_FOREACH_CHILD(inst, LED_MAX22522_INFO)};                                   \
                                                                                                   \
	static const uint8_t led_max22522_default_states_##inst[] = {                              \
		DT_INST_FOREACH_CHILD(inst, LED_MAX22522_DEFAULT_STATE)};                          \
                                                                                                   \
	static const struct led_max22522_config led_max22522_config_##inst = {                     \
		.regs = (struct led_max22522_regs *)DT_INST_REG_ADDR(inst),                        \
		.leds = led_max22522_leds_##inst,                                                  \
		.default_states = led_max22522_default_states_##inst,                              \
		.num_leds = ARRAY_SIZE(led_max22522_leds_##inst),                                  \
	};                                                                                         \
                                                                                                   \
	DEVICE_DT_INST_DEFINE(inst, led_max22522_init, NULL, NULL, &led_max22522_config_##inst,    \
			      POST_KERNEL, CONFIG_LED_INIT_PRIORITY, &led_max22522_api);

DT_INST_FOREACH_STATUS_OKAY(LED_MAX22522_DEFINE)
