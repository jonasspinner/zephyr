/*
 * Copyright The Zephyr Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT adi_max22522_temp

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/dt-bindings/adc/max22522-adc.h>
#include <zephyr/sys/util.h>

#define MAX22522_TEMP_RESOLUTION   12U
/* Average of 16 samples */
#define MAX22522_TEMP_OVERSAMPLING 4U

#define MAX22522_TEMP_REFERENCE_MICROCELSIUS 25000000
#define MAX22522_TEMP_REFERENCE_MICROVOLTS   590000
#define MAX22522_TEMP_MICROVOLTS_PER_CELSIUS 2000

struct max22522_temp_config {
	const struct device *adc;
	uint8_t channel;
};

struct max22522_temp_data {
	int16_t sample;
};

static int max22522_temp_sample_fetch(const struct device *dev, enum sensor_channel chan)
{
	const struct max22522_temp_config *config = dev->config;
	struct max22522_temp_data *data = dev->data;
	const struct adc_sequence sequence = {
		.channels = BIT(config->channel),
		.buffer = &data->sample,
		.buffer_size = sizeof(data->sample),
		.resolution = MAX22522_TEMP_RESOLUTION,
		.oversampling = MAX22522_TEMP_OVERSAMPLING,
	};

	if (chan != SENSOR_CHAN_ALL && chan != SENSOR_CHAN_DIE_TEMP) {
		return -ENOTSUP;
	}

	return adc_read(config->adc, &sequence);
}

static int max22522_temp_channel_get(const struct device *dev, enum sensor_channel chan,
				     struct sensor_value *val)
{
	const struct max22522_temp_config *config = dev->config;
	const struct max22522_temp_data *data = dev->data;
	int32_t value = data->sample;
	int ret;

	if (chan != SENSOR_CHAN_DIE_TEMP) {
		return -ENOTSUP;
	}

	ret = adc_raw_to_microvolts(adc_ref_internal(config->adc), ADC_GAIN_1,
				    MAX22522_TEMP_RESOLUTION, &value);
	if (ret != 0) {
		return ret;
	}

	value = MAX22522_TEMP_REFERENCE_MICROCELSIUS +
		(value - MAX22522_TEMP_REFERENCE_MICROVOLTS) *
			(1000000 / MAX22522_TEMP_MICROVOLTS_PER_CELSIUS);

	return sensor_value_from_micro(val, value);
}

static int max22522_temp_init(const struct device *dev)
{
	const struct max22522_temp_config *config = dev->config;
	const struct adc_channel_cfg channel = {
		.gain = ADC_GAIN_1,
		.reference = ADC_REF_INTERNAL,
		.acquisition_time = ADC_ACQ_TIME_DEFAULT,
		.channel_id = config->channel,
		.input_positive = MAX22522_ADC_BUF_TEMP,
	};

	if (!device_is_ready(config->adc)) {
		return -ENODEV;
	}

	return adc_channel_setup(config->adc, &channel);
}

static DEVICE_API(sensor, max22522_temp_api) = {
	.sample_fetch = max22522_temp_sample_fetch,
	.channel_get = max22522_temp_channel_get,
};

#define MAX22522_TEMP_DEFINE(inst)                                                                 \
	static const struct max22522_temp_config max22522_temp_config_##inst = {                   \
		.adc = DEVICE_DT_GET(DT_INST_IO_CHANNELS_CTLR(inst)),                              \
		.channel = DT_INST_IO_CHANNELS_INPUT(inst),                                        \
	};                                                                                         \
                                                                                                   \
	static struct max22522_temp_data max22522_temp_data_##inst;                                \
                                                                                                   \
	SENSOR_DEVICE_DT_INST_DEFINE(inst, max22522_temp_init, NULL, &max22522_temp_data_##inst,   \
				     &max22522_temp_config_##inst, POST_KERNEL,                    \
				     CONFIG_SENSOR_INIT_PRIORITY, &max22522_temp_api);

DT_INST_FOREACH_STATUS_OKAY(MAX22522_TEMP_DEFINE)
