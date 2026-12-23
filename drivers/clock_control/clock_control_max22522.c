/*
 * Copyright The Zephyr Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT adi_max22522_clock

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(clock_control_max22522, CONFIG_CLOCK_CONTROL_LOG_LEVEL);

struct clock_control_max22522_regs {
	uint32_t reserved0;
	volatile uint32_t source;
	volatile uint32_t pll_cfg;
	volatile uint32_t opt;
	uint32_t reserved1[8];
	volatile uint32_t status;
};

#define CLOCK_CONTROL_MAX22522_SOURCE_EXT_NOT_INT BIT(5)
#define CLOCK_CONTROL_MAX22522_SOURCE_MCU_CLK_DIV GENMASK(3, 0)

#define CLOCK_CONTROL_MAX22522_PLL_CFG_COMMIT  BIT(7)
#define CLOCK_CONTROL_MAX22522_PLL_CFG_OUT_SEL BIT(0)

#define CLOCK_CONTROL_MAX22522_OPT_CLK_CTRL_EN BIT(6)

#define CLOCK_CONTROL_MAX22522_STATUS_PLL_LOCK BIT(2)

#define CLOCK_CONTROL_MAX22522_DIV    DT_INST_PROP(0, clock_div)
#define CLOCK_CONTROL_MAX22522_PARENT DT_INST_CLOCKS_CTLR(0)
#define CLOCK_CONTROL_MAX22522_USE_PLL                                                             \
	(DT_SAME_NODE(CLOCK_CONTROL_MAX22522_PARENT, DT_NODELABEL(clk_posc)) != 0)

/* The PLL multiplies its input by 80, and its output is divided by 2 */
#define CLOCK_CONTROL_MAX22522_OSC_FREQUENCY DT_PROP(DT_NODELABEL(clk_osc), clock_frequency)
#define CLOCK_CONTROL_MAX22522_PLL_FREQUENCY                                                       \
	(DT_PROP(DT_NODELABEL(clk_posc), clock_frequency) * 40U)

BUILD_ASSERT(CLOCK_CONTROL_MAX22522_USE_PLL ||
		     DT_SAME_NODE(CLOCK_CONTROL_MAX22522_PARENT, DT_NODELABEL(clk_osc)) != 0,
	     "The clock source has to be clk_osc or clk_posc");
BUILD_ASSERT(DT_PROP(DT_NODELABEL(cpu0), clock_frequency) ==
		     (CLOCK_CONTROL_MAX22522_USE_PLL ? CLOCK_CONTROL_MAX22522_PLL_FREQUENCY
						     : CLOCK_CONTROL_MAX22522_OSC_FREQUENCY) /
			     CLOCK_CONTROL_MAX22522_DIV,
	     "clock-frequency of cpu0 does not match the clock source and divider");

/*
 * The precision oscillator has to be ready within 8 ms, and the PLL locks in less than 1 ms. The
 * system timer does not run yet, so this counts register accesses, of which each takes several
 * cycles.
 */
#define CLOCK_CONTROL_MAX22522_COMMIT_POLLS 200000U

struct clock_control_max22522_config {
	struct clock_control_max22522_regs *regs;
};

static int clock_control_max22522_on(const struct device *dev, clock_control_subsys_t sys)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(sys);

	return 0;
}

static int clock_control_max22522_off(const struct device *dev, clock_control_subsys_t sys)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(sys);

	return -ENOTSUP;
}

static enum clock_control_status clock_control_max22522_get_status(const struct device *dev,
								   clock_control_subsys_t sys)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(sys);

	return CLOCK_CONTROL_STATUS_ON;
}

static int clock_control_max22522_get_rate(const struct device *dev, clock_control_subsys_t sys,
					   uint32_t *rate)
{
	const struct clock_control_max22522_config *config = dev->config;

	ARG_UNUSED(sys);

	if ((config->regs->opt & CLOCK_CONTROL_MAX22522_OPT_CLK_CTRL_EN) != 0U &&
	    (config->regs->pll_cfg & CLOCK_CONTROL_MAX22522_PLL_CFG_OUT_SEL) != 0U) {
		*rate = CLOCK_CONTROL_MAX22522_PLL_FREQUENCY;
	} else {
		*rate = CLOCK_CONTROL_MAX22522_OSC_FREQUENCY;
	}
	/* The divider also works without clock control */
	*rate /= FIELD_GET(CLOCK_CONTROL_MAX22522_SOURCE_MCU_CLK_DIV, config->regs->source) + 1U;

	return 0;
}

static int clock_control_max22522_init(const struct device *dev)
{
	const struct clock_control_max22522_config *config = dev->config;
	uint32_t polls = CLOCK_CONTROL_MAX22522_COMMIT_POLLS;

	/*
	 * Only a power-up resets the clock configuration. After a system reset, for example by a
	 * debugger, that of the previous application is still active. Without clock control, the
	 * raw oscillator is the source. This also ends a commit that failed before. The divider
	 * works in any case.
	 */
	config->regs->opt = 0U;
	config->regs->source = 0U;

	if (!CLOCK_CONTROL_MAX22522_USE_PLL && CLOCK_CONTROL_MAX22522_DIV == 1U) {
		return 0;
	}

	config->regs->opt = CLOCK_CONTROL_MAX22522_OPT_CLK_CTRL_EN;
	config->regs->source =
		(CLOCK_CONTROL_MAX22522_USE_PLL ? CLOCK_CONTROL_MAX22522_SOURCE_EXT_NOT_INT : 0U) |
		FIELD_PREP(CLOCK_CONTROL_MAX22522_SOURCE_MCU_CLK_DIV,
			   CLOCK_CONTROL_MAX22522_DIV - 1U);
	config->regs->pll_cfg =
		CLOCK_CONTROL_MAX22522_PLL_CFG_COMMIT |
		(CLOCK_CONTROL_MAX22522_USE_PLL ? CLOCK_CONTROL_MAX22522_PLL_CFG_OUT_SEL : 0U);

	/* The bit stays set if the PLL cannot lock */
	while ((config->regs->pll_cfg & CLOCK_CONTROL_MAX22522_PLL_CFG_COMMIT) != 0U &&
	       polls > 0U) {
		polls--;
	}

	if (polls == 0U ||
	    (CLOCK_CONTROL_MAX22522_USE_PLL &&
	     (config->regs->status & CLOCK_CONTROL_MAX22522_STATUS_PLL_LOCK) == 0U)) {
		LOG_ERR("clock setup failed, status 0x%02x", config->regs->status);
		config->regs->opt = 0U;
		config->regs->source = 0U;
		return -EIO;
	}

	return 0;
}

static DEVICE_API(clock_control, clock_control_max22522_api) = {
	.on = clock_control_max22522_on,
	.off = clock_control_max22522_off,
	.get_status = clock_control_max22522_get_status,
	.get_rate = clock_control_max22522_get_rate,
};

static const struct clock_control_max22522_config clock_control_max22522_config_0 = {
	.regs = (struct clock_control_max22522_regs *)DT_INST_REG_ADDR(0),
};

DEVICE_DT_INST_DEFINE(0, clock_control_max22522_init, NULL, NULL, &clock_control_max22522_config_0,
		      PRE_KERNEL_1, CONFIG_CLOCK_CONTROL_INIT_PRIORITY,
		      &clock_control_max22522_api);
