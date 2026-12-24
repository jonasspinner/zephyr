/*
 * Copyright The Zephyr Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT adi_max22522_adc

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/dt-bindings/adc/max22522-adc.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#define ADC_CONTEXT_USES_KERNEL_TIMER
#include "adc_context.h"

struct adc_max22522_regs {
	volatile uint32_t conv;
	volatile uint32_t data;
	volatile uint32_t ctrl;
	uint32_t reserved0[2];
	volatile uint32_t interrupt;
	uint32_t reserved1[2];
	volatile uint32_t average;
};

#define ADC_MAX22522_CONV_EN_TSENSE     BIT(24)
#define ADC_MAX22522_CONV_START         BIT(15)
#define ADC_MAX22522_CONV_MODE_SOFTWARE BIT(9)
#define ADC_MAX22522_CONV_ADP_SEL       GENMASK(7, 6)
#define ADC_MAX22522_CONV_ADN_SEL       GENMASK(5, 4)
#define ADC_MAX22522_CONV_BUF_SEL       GENMASK(3, 0)

#define ADC_MAX22522_ADP_SEL_BUFFER 2U

/* Two's complement value, consisting of the sign and 13 data bits */
#define ADC_MAX22522_DATA_SIGN_BIT 13U
#define ADC_MAX22522_DATA_VALUE    GENMASK(13, 0)

#define ADC_MAX22522_CTRL_READY BIT(15)
#define ADC_MAX22522_CTRL_INIT  GENMASK(13, 12)

#define ADC_MAX22522_INT_CONV_EN BIT(10)
#define ADC_MAX22522_INT_CONV    BIT(2)
#define ADC_MAX22522_INT_READY   BIT(0)

#define ADC_MAX22522_AVERAGE_DELAY GENMASK(18, 3)
#define ADC_MAX22522_AVERAGE_NUM   GENMASK(2, 0)

/* Set in input_positive for the inputs without buffer, together with the value of ADP_SEL */
#define ADC_MAX22522_INPUT_UNBUFFERED BIT(4)

#define ADC_MAX22522_CHANNEL_COUNT    8U
#define ADC_MAX22522_MAX_OVERSAMPLING 5U
#define ADC_MAX22522_MAX_DELAY        UINT16_MAX
#define ADC_MAX22522_VREF_MV          1250U

/* The startup takes about 1.1 ms at 36.864 MHz and 2.2 ms at 18.432 MHz */
#define ADC_MAX22522_READY_TIMEOUT_US 100000U

/* Value of a conversion at 1.25 V */
#define ADC_MAX22522_FULL_SCALE              4096
#define ADC_MAX22522_SINGLE_ENDED_RESOLUTION 12U
#define ADC_MAX22522_DIFFERENTIAL_RESOLUTION 13U

/* The internal sources need about 5 us to settle */
#define ADC_MAX22522_DEFAULT_ACQUISITION_TIME_NS 10000U

struct adc_max22522_config {
	struct adc_max22522_regs *regs;
	const struct device *clock_dev;
	const struct pinctrl_dev_config *pinctrl;
	void (*irq_config)(void);
};

struct adc_max22522_channel {
	/* Register value that starts a conversion, 0 if the channel is not configured */
	uint32_t conv;
	/* Acquisition time in cycles */
	uint16_t delay;
	bool differential;
};

struct adc_max22522_data {
	struct adc_context ctx;
	const struct device *dev;
	struct adc_max22522_channel channels[ADC_MAX22522_CHANNEL_COUNT];
	/* Channels that are not converted yet in this sampling */
	uint32_t pending;
	int16_t *buffer;
	int16_t *repeat_buffer;
};

static int adc_max22522_get_inputs(const struct adc_channel_cfg *channel_cfg, uint32_t *conv)
{
	uint8_t negative =
		channel_cfg->differential != 0U ? channel_cfg->input_negative : MAX22522_ADC_AGND;

	switch (channel_cfg->input_positive) {
	case MAX22522_ADC_BUF_TEMP:
		*conv = ADC_MAX22522_CONV_EN_TSENSE;
		break;
	case MAX22522_ADC_BUF_AGND:
	case MAX22522_ADC_BUF_ADP:
	case MAX22522_ADC_BUF_GPIO1_3:
	case MAX22522_ADC_BUF_GPIO1_4:
	case MAX22522_ADC_BUF_GPIO1_5:
	case MAX22522_ADC_BUF_GPIO1_6:
	case MAX22522_ADC_BUF_REF:
	case MAX22522_ADC_ADP:
	case MAX22522_ADC_REF:
		*conv = 0U;
		break;
	default:
		return -EINVAL;
	}

	if ((channel_cfg->input_positive & ADC_MAX22522_INPUT_UNBUFFERED) != 0U) {
		*conv |= FIELD_PREP(ADC_MAX22522_CONV_ADP_SEL,
				    channel_cfg->input_positive & ~ADC_MAX22522_INPUT_UNBUFFERED);
	} else {
		*conv |= FIELD_PREP(ADC_MAX22522_CONV_ADP_SEL, ADC_MAX22522_ADP_SEL_BUFFER) |
			 FIELD_PREP(ADC_MAX22522_CONV_BUF_SEL, channel_cfg->input_positive);
	}

	switch (negative) {
	case MAX22522_ADC_ADN:
	case MAX22522_ADC_AGND:
	case MAX22522_ADC_GND:
		*conv |= FIELD_PREP(ADC_MAX22522_CONV_ADN_SEL, negative);
		return 0;
	default:
		return -EINVAL;
	}
}

static int adc_max22522_get_acquisition_delay(const struct device *dev, uint16_t acquisition_time,
					      uint16_t *delay)
{
	const struct adc_max22522_config *config = dev->config;
	uint16_t value = ADC_ACQ_TIME_VALUE(acquisition_time);
	uint32_t cycles;
	uint32_t rate;
	uint32_t ns;
	int ret;

	if (acquisition_time == ADC_ACQ_TIME_DEFAULT) {
		ns = ADC_MAX22522_DEFAULT_ACQUISITION_TIME_NS;
	} else {
		switch (ADC_ACQ_TIME_UNIT(acquisition_time)) {
		case ADC_ACQ_TIME_TICKS:
			*delay = value;
			return 0;
		case ADC_ACQ_TIME_MICROSECONDS:
			ns = value * NSEC_PER_USEC;
			break;
		case ADC_ACQ_TIME_NANOSECONDS:
			ns = value;
			break;
		default:
			return -EINVAL;
		}
	}

	ret = clock_control_get_rate(config->clock_dev, NULL, &rate);
	if (ret != 0) {
		return ret;
	}

	cycles = DIV_ROUND_UP((uint64_t)ns * rate, NSEC_PER_SEC);
	if (cycles > ADC_MAX22522_MAX_DELAY) {
		return -EINVAL;
	}

	*delay = cycles;

	return 0;
}

static int adc_max22522_channel_setup(const struct device *dev,
				      const struct adc_channel_cfg *channel_cfg)
{
	struct adc_max22522_data *data = dev->data;
	struct adc_max22522_channel channel = {
		.differential = channel_cfg->differential != 0U,
	};
	int ret;

	if (channel_cfg->channel_id >= ADC_MAX22522_CHANNEL_COUNT ||
	    channel_cfg->gain != ADC_GAIN_1 || channel_cfg->reference != ADC_REF_INTERNAL) {
		return -EINVAL;
	}

	ret = adc_max22522_get_inputs(channel_cfg, &channel.conv);
	if (ret != 0) {
		return ret;
	}

	ret = adc_max22522_get_acquisition_delay(dev, channel_cfg->acquisition_time,
						 &channel.delay);
	if (ret != 0) {
		return ret;
	}

	channel.conv |= ADC_MAX22522_CONV_START | ADC_MAX22522_CONV_MODE_SOFTWARE;

	adc_context_lock(&data->ctx, false, NULL);
	data->channels[channel_cfg->channel_id] = channel;
	adc_context_release(&data->ctx, 0);

	return 0;
}

static void adc_max22522_start_conversion(const struct device *dev)
{
	const struct adc_max22522_config *config = dev->config;
	struct adc_max22522_data *data = dev->data;
	const struct adc_max22522_channel *channel =
		&data->channels[find_lsb_set(data->pending) - 1U];

	/* The delay may only change while the ADC is off. It applies before each sample. */
	config->regs->conv = 0U;
	config->regs->average =
		FIELD_PREP(ADC_MAX22522_AVERAGE_DELAY, channel->delay) |
		FIELD_PREP(ADC_MAX22522_AVERAGE_NUM, data->ctx.sequence.oversampling);
	config->regs->conv = channel->conv;
}

static void adc_context_start_sampling(struct adc_context *ctx)
{
	struct adc_max22522_data *data = CONTAINER_OF(ctx, struct adc_max22522_data, ctx);

	data->pending = ctx->sequence.channels;
	data->repeat_buffer = data->buffer;
	adc_max22522_start_conversion(data->dev);
}

static void adc_context_update_buffer_pointer(struct adc_context *ctx, bool repeat_sampling)
{
	struct adc_max22522_data *data = CONTAINER_OF(ctx, struct adc_max22522_data, ctx);

	if (repeat_sampling) {
		data->buffer = data->repeat_buffer;
	}
}

static void adc_max22522_isr(const struct device *dev)
{
	const struct adc_max22522_config *config = dev->config;
	struct adc_max22522_data *data = dev->data;
	const struct adc_max22522_channel *channel;
	int32_t value;

	config->regs->interrupt = ADC_MAX22522_INT_CONV_EN | ADC_MAX22522_INT_CONV;

	if (data->pending == 0U) {
		return;
	}

	channel = &data->channels[find_lsb_set(data->pending) - 1U];
	value = sign_extend(config->regs->data & ADC_MAX22522_DATA_VALUE,
			    ADC_MAX22522_DATA_SIGN_BIT);

	/* The ADC also converts voltages slightly above the full scale */
	*data->buffer++ = CLAMP(value, channel->differential ? -ADC_MAX22522_FULL_SCALE : 0,
				ADC_MAX22522_FULL_SCALE - 1);

	data->pending &= data->pending - 1U;
	if (data->pending != 0U) {
		adc_max22522_start_conversion(dev);
		return;
	}

	config->regs->conv = 0U;
	adc_context_on_sampling_done(&data->ctx, dev);
}

static int adc_max22522_check_sequence(const struct device *dev,
				       const struct adc_sequence *sequence)
{
	struct adc_max22522_data *data = dev->data;
	size_t samples = POPCOUNT(sequence->channels);

	if (sequence->channels == 0U ||
	    (sequence->channels & ~BIT_MASK(ADC_MAX22522_CHANNEL_COUNT)) != 0U ||
	    sequence->oversampling > ADC_MAX22522_MAX_OVERSAMPLING) {
		return -EINVAL;
	}

	for (uint32_t pending = sequence->channels; pending != 0U; pending &= pending - 1U) {
		const struct adc_max22522_channel *channel =
			&data->channels[find_lsb_set(pending) - 1U];

		if (channel->conv == 0U ||
		    sequence->resolution != (channel->differential
						     ? ADC_MAX22522_DIFFERENTIAL_RESOLUTION
						     : ADC_MAX22522_SINGLE_ENDED_RESOLUTION)) {
			return -EINVAL;
		}
	}

	if (sequence->options != NULL) {
		samples *= 1U + sequence->options->extra_samplings;
	}

	return sequence->buffer_size < samples * sizeof(int16_t) ? -ENOMEM : 0;
}

static int adc_max22522_read_sequence(const struct device *dev, const struct adc_sequence *sequence,
				      bool asynchronous, struct k_poll_signal *async)
{
	struct adc_max22522_data *data = dev->data;
	int ret;

	adc_context_lock(&data->ctx, asynchronous, async);

	ret = adc_max22522_check_sequence(dev, sequence);
	if (ret == 0) {
		data->buffer = sequence->buffer;
		adc_context_start_read(&data->ctx, sequence);
		ret = adc_context_wait_for_completion(&data->ctx);
	}

	adc_context_release(&data->ctx, ret);

	return ret;
}

static int adc_max22522_read(const struct device *dev, const struct adc_sequence *sequence)
{
	return adc_max22522_read_sequence(dev, sequence, false, NULL);
}

#ifdef CONFIG_ADC_ASYNC
static int adc_max22522_read_async(const struct device *dev, const struct adc_sequence *sequence,
				   struct k_poll_signal *async)
{
	return adc_max22522_read_sequence(dev, sequence, true, async);
}
#endif

static int adc_max22522_init(const struct device *dev)
{
	const struct adc_max22522_config *config = dev->config;
	struct adc_max22522_data *data = dev->data;
	int ret;

	if (!device_is_ready(config->clock_dev)) {
		return -ENODEV;
	}

	/* ADP, ADN and the internal sources do not need a pin configuration */
	ret = pinctrl_apply_state(config->pinctrl, PINCTRL_STATE_DEFAULT);
	if (ret != 0 && ret != -ENOENT) {
		return ret;
	}

	config->regs->conv = 0U;
	config->regs->ctrl = ADC_MAX22522_CTRL_INIT;
	if (!WAIT_FOR((config->regs->ctrl & ADC_MAX22522_CTRL_READY) != 0U,
		      ADC_MAX22522_READY_TIMEOUT_US, k_msleep(1))) {
		return -ETIMEDOUT;
	}

	config->regs->interrupt =
		ADC_MAX22522_INT_CONV_EN | ADC_MAX22522_INT_CONV | ADC_MAX22522_INT_READY;
	config->irq_config();

	adc_context_unlock_unconditionally(&data->ctx);

	return 0;
}

static DEVICE_API(adc, adc_max22522_api) = {
	.channel_setup = adc_max22522_channel_setup,
	.read = adc_max22522_read,
#ifdef CONFIG_ADC_ASYNC
	.read_async = adc_max22522_read_async,
#endif
	.ref_internal = ADC_MAX22522_VREF_MV,
};

#define ADC_MAX22522_DEFINE(inst)                                                                  \
	PINCTRL_DT_INST_DEFINE(inst);                                                              \
                                                                                                   \
	static void adc_max22522_irq_config_##inst(void)                                           \
	{                                                                                          \
		IRQ_CONNECT(DT_INST_IRQN(inst), DT_INST_IRQ(inst, priority), adc_max22522_isr,     \
			    DEVICE_DT_INST_GET(inst), 0U);                                         \
		irq_enable(DT_INST_IRQN(inst));                                                    \
	}                                                                                          \
                                                                                                   \
	static const struct adc_max22522_config adc_max22522_config_##inst = {                     \
		.regs = (struct adc_max22522_regs *)DT_INST_REG_ADDR(inst),                        \
		.clock_dev = DEVICE_DT_GET(DT_INST_CLOCKS_CTLR(inst)),                             \
		.pinctrl = PINCTRL_DT_INST_DEV_CONFIG_GET(inst),                                   \
		.irq_config = adc_max22522_irq_config_##inst,                                      \
	};                                                                                         \
                                                                                                   \
	static struct adc_max22522_data adc_max22522_data_##inst = {                               \
		ADC_CONTEXT_INIT_TIMER(adc_max22522_data_##inst, ctx),                             \
		ADC_CONTEXT_INIT_LOCK(adc_max22522_data_##inst, ctx),                              \
		ADC_CONTEXT_INIT_SYNC(adc_max22522_data_##inst, ctx),                              \
		.dev = DEVICE_DT_INST_GET(inst),                                                   \
	};                                                                                         \
                                                                                                   \
	DEVICE_DT_INST_DEFINE(inst, adc_max22522_init, NULL, &adc_max22522_data_##inst,            \
			      &adc_max22522_config_##inst, POST_KERNEL, CONFIG_ADC_INIT_PRIORITY,  \
			      &adc_max22522_api);

DT_INST_FOREACH_STATUS_OKAY(ADC_MAX22522_DEFINE)
