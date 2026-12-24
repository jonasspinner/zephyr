/*
 * Copyright The Zephyr Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZEPHYR_INCLUDE_DT_BINDINGS_ADC_MAX22522_ADC_H_
#define ZEPHYR_INCLUDE_DT_BINDINGS_ADC_MAX22522_ADC_H_

/**
 * @file
 * @brief ADC inputs of the MAX22522
 */

/**
 * @name Positive inputs through the buffer
 *
 * The buffer accepts up to 5 V at its input, but the ADC only converts up to 1.25 V.
 * @{
 */
#define MAX22522_ADC_BUF_AGND    0x00 /**< Analog ground */
#define MAX22522_ADC_BUF_ADP     0x01 /**< ADP pin */
#define MAX22522_ADC_BUF_GPIO1_3 0x04 /**< GPIO1_3 pin */
#define MAX22522_ADC_BUF_GPIO1_4 0x05 /**< GPIO1_4 pin */
#define MAX22522_ADC_BUF_GPIO1_5 0x06 /**< GPIO1_5 pin */
#define MAX22522_ADC_BUF_GPIO1_6 0x07 /**< GPIO1_6 pin */
#define MAX22522_ADC_BUF_TEMP    0x0e /**< Temperature sensor, 590 mV at 25 °C and 2 mV/°C */
#define MAX22522_ADC_BUF_REF     0x0f /**< Internal voltage of 720 mV */
/** @} */

/**
 * @name Positive inputs without buffer
 * @{
 */
#define MAX22522_ADC_ADP 0x10 /**< ADP pin */
#define MAX22522_ADC_REF 0x13 /**< Internal voltage of 720 mV */
/** @} */

/**
 * @name Negative inputs
 * @{
 */
#define MAX22522_ADC_ADN  0x0 /**< ADN pin */
#define MAX22522_ADC_AGND 0x2 /**< Analog ground, used by single-ended channels */
#define MAX22522_ADC_GND  0x3 /**< Ground */
/** @} */

#endif /* ZEPHYR_INCLUDE_DT_BINDINGS_ADC_MAX22522_ADC_H_ */
