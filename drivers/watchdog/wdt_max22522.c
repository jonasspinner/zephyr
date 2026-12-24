/*
 * Copyright The Zephyr Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT adi_max22522_watchdog

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

struct wdt_max22522_regs {
	volatile uint32_t max;
	volatile uint32_t enable;
	uint32_t reserved;
	volatile uint32_t clear;
	volatile uint32_t min;
	volatile uint32_t status;
};

#define WDT_MAX22522_ENABLE_EN    BIT(0)
#define WDT_MAX22522_CLEAR_CLR    BIT(0)
#define WDT_MAX22522_MIN_MIN_EN   BIT(31)
#define WDT_MAX22522_STATUS_RESET BIT(0)

/* The counter runs from the raw oscillator, with a nominal period of 30.52 us */
#define WDT_MAX22522_TICK_NS   30520U
#define WDT_MAX22522_MAX_TICKS UINT16_MAX
#define WDT_MAX22522_MAX_MS                                                                        \
	((uint32_t)((uint64_t)WDT_MAX22522_MAX_TICKS * WDT_MAX22522_TICK_NS / NSEC_PER_MSEC))

struct wdt_max22522_config {
	struct wdt_max22522_regs *regs;
};

struct wdt_max22522_data {
	bool installed;
};

static bool wdt_max22522_is_enabled(const struct device *dev)
{
	const struct wdt_max22522_config *config = dev->config;

	return (config->regs->enable & WDT_MAX22522_ENABLE_EN) != 0U;
}

static uint32_t wdt_max22522_ticks(uint32_t ms)
{
	return DIV_ROUND_UP((uint64_t)ms * NSEC_PER_MSEC, WDT_MAX22522_TICK_NS);
}

static int wdt_max22522_setup(const struct device *dev, uint8_t options)
{
	const struct wdt_max22522_config *config = dev->config;
	const struct wdt_max22522_data *data = dev->data;

	/* The counter also runs during sleep and while the debugger halts the core */
	if (options != 0U) {
		return -ENOTSUP;
	}

	if (wdt_max22522_is_enabled(dev)) {
		return -EBUSY;
	}

	if (!data->installed) {
		return -EINVAL;
	}

	/* There is no further reset while the status of a previous one is set */
	config->regs->status = WDT_MAX22522_STATUS_RESET;
	config->regs->enable = WDT_MAX22522_ENABLE_EN;

	return 0;
}

static int wdt_max22522_disable(const struct device *dev)
{
	const struct wdt_max22522_config *config = dev->config;
	struct wdt_max22522_data *data = dev->data;
	bool enabled = wdt_max22522_is_enabled(dev);

	config->regs->enable = 0U;
	data->installed = false;

	return enabled ? 0 : -EFAULT;
}

static int wdt_max22522_install_timeout(const struct device *dev, const struct wdt_timeout_cfg *cfg)
{
	const struct wdt_max22522_config *config = dev->config;
	struct wdt_max22522_data *data = dev->data;
	uint32_t min = 0U;

	if (wdt_max22522_is_enabled(dev)) {
		return -EBUSY;
	}

	/* The reset follows immediately, without an interrupt before */
	if (cfg->flags != WDT_FLAG_RESET_SOC || cfg->callback != NULL) {
		return -ENOTSUP;
	}

	if (cfg->window.max > WDT_MAX22522_MAX_MS || cfg->window.min >= cfg->window.max) {
		return -EINVAL;
	}

	if (data->installed) {
		return -ENOMEM;
	}

	if (cfg->window.min != 0U) {
		min = WDT_MAX22522_MIN_MIN_EN | wdt_max22522_ticks(cfg->window.min);
	}

	config->regs->max = wdt_max22522_ticks(cfg->window.max);
	config->regs->min = min;
	data->installed = true;

	return 0;
}

static int wdt_max22522_feed(const struct device *dev, int channel_id)
{
	const struct wdt_max22522_config *config = dev->config;

	if (channel_id != 0 || !wdt_max22522_is_enabled(dev)) {
		return -EINVAL;
	}

	config->regs->clear = WDT_MAX22522_CLEAR_CLR;

	return 0;
}

static DEVICE_API(wdt, wdt_max22522_api) = {
	.setup = wdt_max22522_setup,
	.disable = wdt_max22522_disable,
	.install_timeout = wdt_max22522_install_timeout,
	.feed = wdt_max22522_feed,
};

#define WDT_MAX22522_DEFINE(inst)                                                                  \
	static const struct wdt_max22522_config wdt_max22522_config_##inst = {                     \
		.regs = (struct wdt_max22522_regs *)DT_INST_REG_ADDR(inst),                        \
	};                                                                                         \
                                                                                                   \
	static struct wdt_max22522_data wdt_max22522_data_##inst;                                  \
                                                                                                   \
	DEVICE_DT_INST_DEFINE(inst, NULL, NULL, &wdt_max22522_data_##inst,                         \
			      &wdt_max22522_config_##inst, POST_KERNEL,                            \
			      CONFIG_KERNEL_INIT_PRIORITY_DEVICE, &wdt_max22522_api);

DT_INST_FOREACH_STATUS_OKAY(WDT_MAX22522_DEFINE)
