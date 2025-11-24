/*
 * Copyright (c) Maksim Masalski me@maksimmasalski.com
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file main.c
 * @brief BBC micro:bit v2 Sound Level Meter (VU Meter)
 *
 * This application utilizes the onboard MEMS microphone and 5x5 LED matrix
 * to visualize ambient sound levels in real-time using Zephyr RTOS.
 *
 * HARDWARE CONNECTIONS:
 * - Microphone Audio: P0.05 (AIN3) -> Connected to nRF52 SAADC
 * - Microphone Power: P0.20 (RUN_MIC) -> Driven HIGH to activate
 * - Display: Internal 5x5 LED Matrix (via Zephyr Display Driver)
 *
 * THEORY OF OPERATION:
 * 1. Initialization: The app powers up the microphone circuit by driving P0.20 High
 *    and waits for the analog signal to stabilize.
 * 2. Sampling: It continuously samples the ADC (12-bit resolution) into a 
 *    circular buffer.
 * 3. Signal Processing: Instead of RMS (which can be sluggish), it calculates
 *    Peak-to-Peak Amplitude (Max - Min) to capture fast transients like claps.
 * 4. Calibration: The thresholds are tuned for "Hyper-Sensitivity":
 *    - Noise Floor: ~96-98 raw units
 *    - Peak Signals: ~100-110 raw units
 * 5. Visualization: The calculated level is mapped to the 5 LED rows.
 *    - Features "Peak Hold" logic: Fast Rise, Slow Decay for better visibility.
 *    - Uses direct bitmap buffer manipulation (5 bytes) to drive the display.
 *
 * CONFIGURATION:
 * - Thresholds can be adjusted via the THRESH_LEVEL_* macros.
 * - ADC settings are defined in the accompanying app.overlay file.
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/drivers/display.h>
#include <math.h>

/* Hardware Handles */
static const struct gpio_dt_spec mic_power = 
	GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), mic_power_gpios);

static const struct adc_dt_spec adc_chan = 
	ADC_DT_SPEC_GET_BY_IDX(DT_PATH(zephyr_user), 0);

static const struct device *display_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));

/* Signal Processing Constants */
#define BUFFER_SIZE       512
#define NOISE_FLOOR       94  /* Raw ADC value of silence */
#define DIGITAL_GAIN      3   /* Multiplier to stretch speech signals */

/* Display Thresholds (Post-Gain) */
#define LEVEL_1_THRESH    4   /* Just above noise */
#define LEVEL_2_THRESH    10
#define LEVEL_3_THRESH    20
#define LEVEL_4_THRESH    30
#define LEVEL_5_THRESH    40

static int16_t sample_buffer[BUFFER_SIZE];

/**
 * @brief Calculate Peak-to-Peak Amplitude
 * RMS is too slow for transient sounds (claps).
 * Peak-to-Peak captures the full dynamic range of the frame.
 */
static int32_t calculate_amplitude(int16_t *buf, size_t len)
{
	int16_t min_val = 4095;
	int16_t max_val = 0;

	for (size_t i = 0; i < len; i++) {
		if (buf[i] < min_val) min_val = buf[i];
		if (buf[i] > max_val) max_val = buf[i];
	}
	return (int32_t)(max_val - min_val);
}

/**
 * @brief Update 5x5 LED Matrix
 * Maps the scalar level (0-5) to a bitmap buffer.
 */
static void update_display(int level)
{
	struct display_buffer_descriptor desc;
	uint8_t buf[5]; /* 5 bytes = 5 rows */
	memset(buf, 0, sizeof(buf));

	/* Fill rows from bottom (Index 4) to top (Index 0) */
	for (int i = 0; i < 5; i++) {
		int row_index = 4 - i;
		if (i < level) {
			buf[row_index] = 0x1F; /* Binary 11111 (All LEDs ON) */
		}
	}

	desc.buf_size = sizeof(buf);
	desc.width = 5;
	desc.height = 5;
	desc.pitch = 8;
	
	display_write(display_dev, 0, 0, &desc, buf);
}

int main(void)
{
	printk("Micro:bit v2 Sound Meter Sample\n");

	if (!device_is_ready(mic_power.port) || 
	    !adc_is_ready_dt(&adc_chan) || 
	    !device_is_ready(display_dev)) {
		printk("Hardware initialization failed\n");
		return 0;
	}

	/* 1. Power up the Microphone Circuit */
	gpio_pin_configure_dt(&mic_power, GPIO_OUTPUT_ACTIVE);
	gpio_pin_set_dt(&mic_power, 1);
	display_blanking_off(display_dev);
	
	/* Allow analog circuitry to stabilize */
	k_sleep(K_MSEC(100));

	/* 2. Configure ADC */
	adc_channel_setup_dt(&adc_chan);
	struct adc_sequence sequence = {
		.buffer = sample_buffer,
		.buffer_size = sizeof(sample_buffer),
	};
	adc_sequence_init_dt(&adc_chan, &sequence);

	int current_level = 0;

	while (1) {
		int ret = adc_read_dt(&adc_chan, &sequence);
		if (ret == 0) {
			/* 3. Signal Processing */
			int32_t raw_amp = calculate_amplitude(sample_buffer, BUFFER_SIZE);
			
			/* Subtract Noise Floor */
			int32_t signal = raw_amp - NOISE_FLOOR;
			if (signal < 0) signal = 0;

			/* Apply Digital Gain for Speech Visibility */
			int32_t boosted = signal * DIGITAL_GAIN;

			/* 4. Map to Visual Levels */
			int target_level = 0;
			if (boosted > LEVEL_5_THRESH) target_level = 5;
			else if (boosted > LEVEL_4_THRESH) target_level = 4;
			else if (boosted > LEVEL_3_THRESH) target_level = 3;
			else if (boosted > LEVEL_2_THRESH) target_level = 2;
			else if (boosted > LEVEL_1_THRESH) target_level = 1;

			/* 5. Peak Hold / Decay Logic */
			if (target_level > current_level) {
				current_level = target_level; /* Fast Rise */
			} else if (target_level < current_level) {
				if (current_level > 0) current_level--; /* Slow Fall */
			}

			update_display(current_level);
		}
		k_sleep(K_MSEC(50)); /* ~20 FPS Refresh */
	}
	return 0;
}