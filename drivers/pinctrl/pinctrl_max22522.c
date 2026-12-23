/*
 * Copyright The Zephyr Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/arch/cpu.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/dt-bindings/pinctrl/max22522-pinctrl.h>
#include <zephyr/irq.h>
#include <zephyr/sys/util.h>

#define DT_DRV_COMPAT adi_max22522_pinctrl

/* Registers of a GPIO bank */
struct pinctrl_max22522_bank_regs {
	volatile uint32_t out;
	volatile uint32_t in;
	volatile uint32_t pud_dis;
	volatile uint32_t pud_sel;
	volatile uint32_t alt_func;
	volatile uint32_t en;
};

#define PINCTRL_MAX22522_BANKS ((struct pinctrl_max22522_bank_regs *)DT_INST_REG_ADDR(0))

#define PINCTRL_MAX22522_NO_FUNCTION 0xfU

/* Bits in alt_func that take over a pin */
static const uint8_t pinctrl_max22522_pin_functions[2][7] = {
	{BIT(6), BIT(4), BIT(4), BIT(5) | BIT(3), BIT(1), BIT(0), BIT(2)},
	{BIT(7) | BIT(6) | BIT(0), BIT(4), BIT(4), BIT(4), BIT(4)},
};

static void pinctrl_max22522_configure_pin(const pinctrl_soc_pin_t *soc_pin)
{
	uint32_t func =
		FIELD_GET(MAX22522_PINMUX_FUNC_MASK << MAX22522_PINMUX_FUNC_POS, soc_pin->pinmux);
	uint32_t pin =
		FIELD_GET(MAX22522_PINMUX_PIN_MASK << MAX22522_PINMUX_PIN_POS, soc_pin->pinmux);
	uint32_t bank =
		FIELD_GET(MAX22522_PINMUX_BANK_MASK << MAX22522_PINMUX_BANK_POS, soc_pin->pinmux);
	struct pinctrl_max22522_bank_regs *regs = &PINCTRL_MAX22522_BANKS[bank];
	uint32_t alt_func;
	unsigned int key;

	/* The GPIO driver changes the same registers */
	key = irq_lock();

	if (soc_pin->pull_up || soc_pin->pull_down) {
		regs->pud_sel = (regs->pud_sel & ~BIT(pin)) | (soc_pin->pull_up ? BIT(pin) : 0U);
		regs->pud_dis &= ~BIT(pin);
	} else {
		regs->pud_dis |= BIT(pin);
	}

	alt_func = regs->alt_func & ~pinctrl_max22522_pin_functions[bank][pin];
	if (func != PINCTRL_MAX22522_NO_FUNCTION) {
		alt_func |= BIT(func);
	}
	regs->alt_func = alt_func;

	irq_unlock(key);
}

int pinctrl_configure_pins(const pinctrl_soc_pin_t *pins, uint8_t pin_cnt, uintptr_t reg)
{
	ARG_UNUSED(reg);

	for (uint8_t i = 0U; i < pin_cnt; i++) {
		pinctrl_max22522_configure_pin(&pins[i]);
	}

	return 0;
}
