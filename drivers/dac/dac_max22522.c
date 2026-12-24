/*
 * Copyright The Zephyr Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT adi_max22522_dac

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/drivers/dac.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#define DAC_MAX22522_EN BIT(15)

#define DAC_MAX22522_RESOLUTION 6U

struct dac_max22522_regs {
	volatile uint32_t dac;
};

struct dac_max22522_config {
	struct dac_max22522_regs *regs;
};

static int dac_max22522_channel_setup(const struct device *dev,
				      const struct dac_channel_cfg *channel_cfg)
{
	const struct dac_max22522_config *config = dev->config;

	if (channel_cfg->channel_id != 0U) {
		return -EINVAL;
	}

	/* The output always goes to the pin, without buffer */
	if (channel_cfg->resolution != DAC_MAX22522_RESOLUTION || channel_cfg->buffered ||
	    channel_cfg->internal) {
		return -ENOTSUP;
	}

	/* Keep the value if the channel is already enabled */
	config->regs->dac |= DAC_MAX22522_EN;

	return 0;
}

static int dac_max22522_write_value(const struct device *dev, uint8_t channel, uint32_t value)
{
	const struct dac_max22522_config *config = dev->config;

	if (channel != 0U || value > BIT_MASK(DAC_MAX22522_RESOLUTION)) {
		return -EINVAL;
	}

	config->regs->dac = DAC_MAX22522_EN | value;

	return 0;
}

static int dac_max22522_init(const struct device *dev)
{
	const struct dac_max22522_config *config = dev->config;

	/* The output may still be enabled after a system reset */
	config->regs->dac = 0U;

	return 0;
}

static DEVICE_API(dac, dac_max22522_api) = {
	.channel_setup = dac_max22522_channel_setup,
	.write_value = dac_max22522_write_value,
};

#define DAC_MAX22522_DEFINE(inst)                                                                  \
	static const struct dac_max22522_config dac_max22522_config_##inst = {                     \
		.regs = (struct dac_max22522_regs *)DT_INST_REG_ADDR(inst),                        \
	};                                                                                         \
                                                                                                   \
	DEVICE_DT_INST_DEFINE(inst, dac_max22522_init, NULL, NULL, &dac_max22522_config_##inst,    \
			      POST_KERNEL, CONFIG_DAC_INIT_PRIORITY, &dac_max22522_api);

DT_INST_FOREACH_STATUS_OKAY(DAC_MAX22522_DEFINE)
