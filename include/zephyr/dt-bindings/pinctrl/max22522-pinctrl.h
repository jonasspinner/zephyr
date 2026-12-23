/*
 * Copyright The Zephyr Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZEPHYR_INCLUDE_DT_BINDINGS_PINCTRL_MAX22522_PINCTRL_H_
#define ZEPHYR_INCLUDE_DT_BINDINGS_PINCTRL_MAX22522_PINCTRL_H_

/**
 * @file
 * @brief Pin functions of the MAX22522
 */

/** @cond INTERNAL_HIDDEN */

#define MAX22522_PINMUX_FUNC_POS  0
#define MAX22522_PINMUX_FUNC_MASK 0xf
#define MAX22522_PINMUX_PIN_POS   4
#define MAX22522_PINMUX_PIN_MASK  0x7
#define MAX22522_PINMUX_BANK_POS  7
#define MAX22522_PINMUX_BANK_MASK 0x1

#define MAX22522_PINMUX(bank, pin, func)                                                           \
	((((bank) - 1) << MAX22522_PINMUX_BANK_POS) | ((pin) << MAX22522_PINMUX_PIN_POS) |         \
	 ((func) << MAX22522_PINMUX_FUNC_POS))

/** @endcond */

/**
 * @brief Pin without alternate function
 *
 * @param bank Bank of the pin, 1 or 2
 * @param pin Number of the pin in the bank
 */
#define MAX22522_GPIO(bank, pin) MAX22522_PINMUX(bank, pin, 0xf)

/**
 * @name Alternate functions
 *
 * The number is the position of the enable bit in GPIOx_ALT_FUNC. Pins with the same bit can only
 * be switched together.
 * @{
 */
#define MAX22522_GPIO1_1_I2C_SCL  MAX22522_PINMUX(1, 1, 4) /**< I2C clock */
#define MAX22522_GPIO1_2_I2C_SDA  MAX22522_PINMUX(1, 2, 4) /**< I2C data */
#define MAX22522_GPIO1_3_PWM      MAX22522_PINMUX(1, 3, 5) /**< Enhanced timer output */
#define MAX22522_GPIO2_0_MCLK     MAX22522_PINMUX(2, 0, 7) /**< External clock input */
#define MAX22522_GPIO2_0_SPI_CS1  MAX22522_PINMUX(2, 0, 0) /**< SPI chip select 1 */
#define MAX22522_GPIO2_1_SPI_CS0  MAX22522_PINMUX(2, 1, 4) /**< SPI chip select 0 */
#define MAX22522_GPIO2_2_SPI_SCLK MAX22522_PINMUX(2, 2, 4) /**< SPI clock */
#define MAX22522_GPIO2_3_SPI_MISO MAX22522_PINMUX(2, 3, 4) /**< SPI data input */
#define MAX22522_GPIO2_4_SPI_MOSI MAX22522_PINMUX(2, 4, 4) /**< SPI data output */
/** @} */

#endif /* ZEPHYR_INCLUDE_DT_BINDINGS_PINCTRL_MAX22522_PINCTRL_H_ */
