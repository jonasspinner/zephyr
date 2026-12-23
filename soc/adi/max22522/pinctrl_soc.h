/*
 * Copyright The Zephyr Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZEPHYR_SOC_ADI_MAX22522_PINCTRL_SOC_H_
#define ZEPHYR_SOC_ADI_MAX22522_PINCTRL_SOC_H_

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/devicetree.h>

typedef struct pinctrl_soc_pin {
	uint8_t pinmux;
	bool pull_up: 1;
	bool pull_down: 1;
} pinctrl_soc_pin_t;

#define Z_PINCTRL_STATE_PIN_INIT(node_id, prop, idx)                                               \
	{                                                                                          \
		.pinmux = DT_PROP(DT_PROP_BY_IDX(node_id, prop, idx), pinmux),                     \
		.pull_up = DT_PROP(DT_PROP_BY_IDX(node_id, prop, idx), bias_pull_up),              \
		.pull_down = DT_PROP(DT_PROP_BY_IDX(node_id, prop, idx), bias_pull_down),          \
	},

#define Z_PINCTRL_STATE_PINS_INIT(node_id, prop)                                                   \
	{DT_FOREACH_PROP_ELEM(node_id, prop, Z_PINCTRL_STATE_PIN_INIT)}

#endif /* ZEPHYR_SOC_ADI_MAX22522_PINCTRL_SOC_H_ */
