/*
 * Copyright The Zephyr Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/arch/cpu.h>
#include <zephyr/platform/hooks.h>
#include <zephyr/sys/util.h>

#define CLK_CTRL_SOURCE  0x40030004
#define CLK_CTRL_PLL_CFG 0x40030008
#define CLK_CTRL_OPT     0x4003000C

#define CLK_CTRL_PLL_CFG_COMMIT BIT(7)
#define CLK_CTRL_OPT_EN         BIT(6)

void soc_early_init_hook(void)
{
	/*
	 * Only a power-up resets the clock configuration. After a system reset, for example
	 * by a debugger, the previous application's configuration is still active. Select the
	 * undivided raw oscillator, as after power-up.
	 */
	if ((sys_read32(CLK_CTRL_OPT) & CLK_CTRL_OPT_EN) != 0U) {
		sys_write32(0, CLK_CTRL_SOURCE);
		sys_write32(CLK_CTRL_PLL_CFG_COMMIT, CLK_CTRL_PLL_CFG);
		while ((sys_read32(CLK_CTRL_PLL_CFG) & CLK_CTRL_PLL_CFG_COMMIT) != 0U) {
		}
		sys_clear_bits(CLK_CTRL_OPT, CLK_CTRL_OPT_EN);
	}
}
