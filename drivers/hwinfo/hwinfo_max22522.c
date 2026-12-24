/*
 * Copyright The Zephyr Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT adi_max22522_watchdog

#include <zephyr/drivers/hwinfo.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

struct hwinfo_max22522_wdt_regs {
	uint32_t reserved[5];
	volatile uint32_t status;
};

#define HWINFO_MAX22522_WDT ((struct hwinfo_max22522_wdt_regs *)DT_INST_REG_ADDR(0))

#define HWINFO_MAX22522_WDT_STATUS_RESET BIT(0)

static uint32_t hwinfo_max22522_reset_cause;

int z_impl_hwinfo_get_reset_cause(uint32_t *cause)
{
	*cause = hwinfo_max22522_reset_cause;

	return 0;
}

int z_impl_hwinfo_clear_reset_cause(void)
{
	HWINFO_MAX22522_WDT->status = HWINFO_MAX22522_WDT_STATUS_RESET;
	hwinfo_max22522_reset_cause = 0U;

	return 0;
}

int z_impl_hwinfo_get_supported_reset_cause(uint32_t *supported)
{
	*supported = RESET_WATCHDOG;

	return 0;
}

/* The watchdog driver clears the status when it starts the watchdog */
static int hwinfo_max22522_init(void)
{
	if ((HWINFO_MAX22522_WDT->status & HWINFO_MAX22522_WDT_STATUS_RESET) != 0U) {
		hwinfo_max22522_reset_cause = RESET_WATCHDOG;
	}

	return 0;
}

SYS_INIT(hwinfo_max22522_init, PRE_KERNEL_1, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT);
