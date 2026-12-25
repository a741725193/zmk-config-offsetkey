/*
 * Copyright (c) 2025 Mariano Uvalle
 * SPDX-License-Identifier: MIT
 *
 * Azoteq IQS5xx trackpad driver, extended to route its runtime state through
 * the tps43_state layer (see include/zmk/tps43_state.h) so the custom Studio
 * RPC / custom-settings / split-relay subsystems can read and write it.
 */

#define DT_DRV_COMPAT azoteq_iqs5xx

#include <stdlib.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/dt-bindings/input/input-event-codes.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/led.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/pm/device.h>
#include <zmk/activity.h>
#include <zephyr/logging/log.h>

#include <zmk/tps43_state.h>

#include "iqs5xx.h"

LOG_MODULE_REGISTER(iqs5xx, CONFIG_INPUT_LOG_LEVEL);

struct tps43_stats tps43_stats;
static struct k_work_q motion_q;
static K_THREAD_STACK_DEFINE(motion_stack, 2048);
BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) == 1);

#define FRAME_BYTES (IQS5XX_REL_Y + 2 - IQS5XX_GESTURE_EVENTS_0)
#define FRAME_FAILURE_LIMIT 3

/* TWIM1 is dedicated to the trackpad. Keep standard mode until reboot
 * if the board's pull-ups or wiring cannot sustain fast mode. */
static void iqs5xx_fallback_bus(const struct device *dev)
{
	const struct iqs5xx_config *cfg = dev->config;

	if (!atomic_get(&tps43_stats.slow_bus) &&
	    !i2c_configure(cfg->i2c.bus, I2C_MODE_CONTROLLER | I2C_SPEED_SET(I2C_SPEED_STANDARD))) {
		atomic_set(&tps43_stats.slow_bus, 1);
		LOG_WRN("TPS43 falling back to 100 kHz");
	}
}

static void track_report(int status)
{
	if (status < 0) {
		atomic_inc(&tps43_stats.dropped);
	}
}

/*
 * The IQS5xx only talks to the host while its communication window is open.
 * Outside the window (e.g. between events, or while the device is idle) the
 * first I2C addressing attempt fails with a NACK; the device then clock-
 * stretches and opens its window, after which a retry succeeds. Without these
 * retries a runtime configuration write (from the Studio RPC, when the window
 * is closed) would fail on the first byte and never reach the device.
 *
 * Mirrors the Linux iqs5xx driver's IQS5XX_NUM_RETRIES retry loop.
 */
#define IQS5XX_NUM_RETRIES 10
#define IQS5XX_RETRY_DELAY_US 250
/*
 * Cap the total time spent retrying a single register access. A NACK usually
 * comes back immediately, so the 10 quick retries still happen, while an I2C
 * timeout (e.g. the trackpad clock-stretching while it is still booting) can
 * no longer turn one access into several seconds of blocking.
 */
#define IQS5XX_RETRY_BUDGET_MS 100

/* IQS5xx startup / ATI time after NRST is released (datasheet/field reports). */
#define IQS5XX_RESET_HOLD_MS 10
#define IQS5XX_BOOT_DELAY_MS 600
#define IQS5XX_SETUP_RETRY_MS 500
#define IQS5XX_SETUP_MAX_ATTEMPTS 3

static inline bool iqs5xx_retry_allowed(int64_t start, int attempt)
{
	return attempt < (IQS5XX_NUM_RETRIES - 1) &&
	       (k_uptime_get() - start) < IQS5XX_RETRY_BUDGET_MS;
}

static int iqs5xx_read_frame(const struct device *dev, uint8_t *buf)
{
	const struct iqs5xx_config *config = dev->config;
	const uint16_t reg = IQS5XX_GESTURE_EVENTS_0;
	uint8_t reg_buf[2] = {reg >> 8, reg & 0xFF};
	int64_t start = k_uptime_get();
	int ret;
	int i;

	for (i = 0; i < IQS5XX_NUM_RETRIES; i++) {
		ret = i2c_write_read_dt(&config->i2c, reg_buf, sizeof(reg_buf), buf, FRAME_BYTES);
		if (ret == 0) {
			return 0;
		}
		if (!iqs5xx_retry_allowed(start, i)) {
			break;
		}
		k_busy_wait(IQS5XX_RETRY_DELAY_US);
	}

	return ret;
}

static int iqs5xx_write_reg16(const struct device *dev, uint16_t reg, uint16_t val)
{
	const struct iqs5xx_config *config = dev->config;
	uint8_t buf[4] = {reg >> 8, reg & 0xFF, val >> 8, val & 0xFF};
	int64_t start = k_uptime_get();
	int ret;
	int i;

	for (i = 0; i < IQS5XX_NUM_RETRIES; i++) {
		ret = i2c_write_dt(&config->i2c, buf, sizeof(buf));
		if (ret == 0) {
			return 0;
		}
		if (!iqs5xx_retry_allowed(start, i)) {
			break;
		}
		k_busy_wait(IQS5XX_RETRY_DELAY_US);
	}

	return ret;
}

static int iqs5xx_read_reg8(const struct device *dev, uint16_t reg, uint8_t *val)
{
	const struct iqs5xx_config *config = dev->config;
	uint8_t reg_buf[2] = {reg >> 8, reg & 0xFF};
	int64_t start = k_uptime_get();
	int ret;
	int i;

	for (i = 0; i < IQS5XX_NUM_RETRIES; i++) {
		ret = i2c_write_read_dt(&config->i2c, reg_buf, sizeof(reg_buf), val, 1);
		if (ret == 0) {
			return 0;
		}
		if (!iqs5xx_retry_allowed(start, i)) {
			break;
		}
		k_busy_wait(IQS5XX_RETRY_DELAY_US);
	}

	return ret;
}

static int iqs5xx_write_reg8(const struct device *dev, uint16_t reg, uint8_t val)
{
	const struct iqs5xx_config *config = dev->config;
	uint8_t buf[3] = {reg >> 8, reg & 0xFF, val};
	int64_t start = k_uptime_get();
	int ret;
	int i;

	for (i = 0; i < IQS5XX_NUM_RETRIES; i++) {
		ret = i2c_write_dt(&config->i2c, buf, sizeof(buf));
		if (ret == 0) {
			return 0;
		}
		if (!iqs5xx_retry_allowed(start, i)) {
			break;
		}
		k_busy_wait(IQS5XX_RETRY_DELAY_US);
	}

	return ret;
}

static int iqs5xx_end_comm_window(const struct device *dev)
{
	const struct iqs5xx_config *config = dev->config;
	uint8_t buf[3] = {IQS5XX_END_COMM_WINDOW >> 8, IQS5XX_END_COMM_WINDOW & 0xFF, 0x00};
	int64_t start = k_uptime_get();
	int ret;
	int i;

	for (i = 0; i < IQS5XX_NUM_RETRIES; i++) {
		ret = i2c_write_dt(&config->i2c, buf, sizeof(buf));
		if (ret == 0) {
			return 0;
		}
		if (!iqs5xx_retry_allowed(start, i)) {
			break;
		}
		k_busy_wait(IQS5XX_RETRY_DELAY_US);
	}

	return ret;
}

static void iqs5xx_button_release_work_handler(struct k_work *work)
{
	struct k_work_delayable *dwork = k_work_delayable_from_work(work);
	struct iqs5xx_data *data = CONTAINER_OF(dwork, struct iqs5xx_data, button_release_work);

	k_mutex_lock(&data->lock, K_FOREVER);
	for (int i = 0; i < 3; i++) {
		if (data->buttons_pressed & BIT(i)) {
			track_report(input_report_key(data->dev, INPUT_BTN_0 + i, 0, true, K_FOREVER));
			data->buttons_pressed &= ~BIT(i);
		}
	}
	k_mutex_unlock(&data->lock);
}

static void iqs5xx_release_buttons_locked(struct iqs5xx_data *data);

/* Also used after an aborted power-off. Preserve Studio overrides in rt. */
static void iqs5xx_restart_locked(struct iqs5xx_data *data,
				  enum iqs5xx_setup_step step)
{
	const struct iqs5xx_config *config = data->dev->config;

	data->initialized = false;
	data->wake_ready = false;
	(void)gpio_pin_interrupt_configure_dt(&config->rdy_gpio, GPIO_INT_DISABLE);
	iqs5xx_release_buttons_locked(data);
	data->setup_step = step;
	data->setup_attempts = 0;
	k_work_reschedule(&data->setup_work, K_MSEC(50));
}

/* CD-test V2. Raw counts in, scaled HID counts out. Do not apply an
 * additional XY multiplier in the listener. Only single-finger motion
 * reaches this filter. The chip still handles taps and double-finger scroll. */
#define MOTION_GAP_MS 60U
#define MOTION_START 2
#define MOTION_Q 256

static void iqs5xx_reset_motion(struct iqs5xx_data *data)
{
	data->motion = (struct iqs5xx_motion){0};
}

/* Approximate Euclidean length without floating point. */
static int32_t motion_length(int32_t x, int32_t y)
{
	int32_t a = abs(x), b = abs(y);
	return MAX(a, b) + (3 * MIN(a, b) + 4) / 8;
}

/* Interpolate a continuous gain curve in Q8. Speed is in raw counts per
 * 8 ms, normalized for slower reports. Nominal gain is 1.5 at 14 counts. */
static int32_t motion_gain(int32_t speed)
{
	static const struct { int32_t speed, gain; } curve[] = {
		{2, 256}, {6, 307}, {14, 384}, {28, 512}, {50, 717}, {80, 896},
	};

	if (speed <= curve[0].speed) {
		return curve[0].gain;
	}
	for (size_t i = 1; i < ARRAY_SIZE(curve); i++) {
		if (speed <= curve[i].speed) {
			return curve[i - 1].gain +
			       (speed - curve[i - 1].speed) * (curve[i].gain - curve[i - 1].gain) /
			       (curve[i].speed - curve[i - 1].speed);
		}
	}
	return curve[ARRAY_SIZE(curve) - 1].gain;
}

/* Follow the accumulated target position with the same coefficient for
 * both axes. Preserve the fractional distance instead of rounding each
 * small movement away. No timed flush, hence no drift after release. */
static int16_t motion_step(int32_t delta, int32_t gain, int32_t alpha, int32_t *residual)
{
	int32_t target = delta * gain + *residual;
	int32_t step = (int64_t)target * alpha / (MOTION_Q * MOTION_Q);
	*residual = target - step * MOTION_Q;
	return CLAMP(step, -INT16_MAX, INT16_MAX);
}

static void iqs5xx_filter_motion(struct iqs5xx_data *data, int16_t *dx, int16_t *dy, uint32_t now)
{
	struct iqs5xx_motion *m = &data->motion;
	uint32_t elapsed = now - m->last_ms;
	if (elapsed > MOTION_GAP_MS) {
		iqs5xx_reset_motion(data);
	}
	m->last_ms = now;
	int32_t x = *dx, y = *dy;
	int32_t length = motion_length(x, y);
	/* Re-arm on a small reversal to avoid passing back-and-forth jitter.
	 * Large direction changes and fast starts take effect immediately. */
	if (m->moving && MAX(abs(x), abs(y)) <= MOTION_START &&
	    x * m->prev_x + y * m->prev_y < 0) {
		m->moving = false;
		m->rem_x = m->rem_y = 0;
	}
	if (!m->moving) {
		bool first = !m->pending_x && !m->pending_y;
		m->pending_x += x;
		m->pending_y += y;
		int32_t net = motion_length(m->pending_x, m->pending_y);
		/* Confirm an isolated two-count twitch with the next sample. */
		if (net < MOTION_START || (first && MAX(abs(x), abs(y)) <= MOTION_START)) {
			*dx = *dy = 0;
			return;
		}
		x = m->pending_x;
		y = m->pending_y;
		m->pending_x = m->pending_y = 0;
		m->speed = 0;
		elapsed = 8;
		m->moving = true;
	}

	int32_t speed = length * 8 / (int32_t)MAX(elapsed, 6U);
	/* Smooth timing variation but shed acceleration promptly on braking. */
	if (m->speed && speed > 2) {
		speed = MIN((3 * speed + m->speed + 2) / 4, speed + 3);
	}
	m->speed = speed;
	m->prev_x = x;
	m->prev_y = y;
	int32_t gain = motion_gain(speed);
	int32_t alpha = MIN(MOTION_Q, 144 + 8 * speed);
	*dx = motion_step(x, gain, alpha, &m->rem_x);
	*dy = motion_step(y, gain, alpha, &m->rem_y);
}

static void iqs5xx_work_handler(struct k_work *work)
{
	struct iqs5xx_data *data = CONTAINER_OF(work, struct iqs5xx_data, work);
	const struct device *dev = data->dev;
	uint8_t frame[FRAME_BYTES];

	if (!data->initialized || data->suspended) {
		return;
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	if (!data->initialized || data->suspended) {
		k_mutex_unlock(&data->lock);
		return;
	}

	/* A single coherent snapshot, 0x000D..0x0015. Release the IQS572
	 * before waiting for any consumer of the input queue. */
	int ret = iqs5xx_read_frame(dev, frame);
	int end_ret = iqs5xx_end_comm_window(dev);

	if (ret < 0 || end_ret < 0) {
		iqs5xx_reset_motion(data);
		atomic_inc(&tps43_stats.io_errors);
		if (++data->frame_failures >= FRAME_FAILURE_LIMIT) {
			atomic_inc(&tps43_stats.resets);
			iqs5xx_fallback_bus(dev);
			iqs5xx_restart_locked(data, IQS5XX_SETUP_RESET_LOW);
		} else {
			/* A failed end-window write may leave RDY high with no
			 * new edge. Retry only if it is still asserted. */
			const struct iqs5xx_config *cfg = dev->config;

			if (gpio_pin_get_dt(&cfg->rdy_gpio) > 0) {
				k_work_submit_to_queue(&motion_q, &data->work);
			}
		}
		goto out;
	}
	data->frame_failures = 0;
	atomic_inc(&tps43_stats.frames);
	const uint8_t gesture_events_0 = frame[0], gesture_events_1 = frame[1];
	const uint8_t sys_info_0 = frame[2], sys_info_1 = frame[3];
	const uint8_t num_fingers = frame[4];
	int16_t rel_x = (int16_t)sys_get_be16(&frame[5]);
	int16_t rel_y = (int16_t)sys_get_be16(&frame[7]);

	atomic_set(&tps43_stats.fingers, num_fingers);
	if (sys_info_1 & IQS5XX_RR_MISSED) {
		atomic_inc(&tps43_stats.missed);
	}
	if (sys_info_0 & IQS5XX_SHOW_RESET) {
		atomic_inc(&tps43_stats.resets);
		iqs5xx_restart_locked(data, IQS5XX_SETUP_CONFIGURE);
		goto out;
	}

	bool scroll = (gesture_events_1 & IQS5XX_SCROLL) != 0;
	if (!scroll) {
		data->scroll_x_acc = 0;
		data->scroll_y_acc = 0;
	}

	uint16_t button_code;
	bool button_pressed = false;
	if (gesture_events_0 & IQS5XX_SINGLE_TAP) {
		button_pressed = true;
		button_code = INPUT_BTN_0;
	} else if (gesture_events_1 & IQS5XX_TWO_FINGER_TAP) {
		button_pressed = true;
		button_code = INPUT_BTN_1;
	}

	bool hold_became_active = (gesture_events_0 & IQS5XX_PRESS_AND_HOLD) && !data->active_hold;
	bool hold_released = !(gesture_events_0 & IQS5XX_PRESS_AND_HOLD) && data->active_hold;

	/* Never carry residual motion across contacts or gesture changes. */
	if (num_fingers != 1 || scroll || button_pressed || hold_became_active || hold_released) {
		iqs5xx_reset_motion(data);
	}

	if (hold_became_active) {
		LOG_INF("Hold became active");
		track_report(input_report_key(dev, LEFT_BUTTON_CODE, 1, true, K_FOREVER));
		data->active_hold = true;
	} else if (hold_released) {
		LOG_INF("Hold became inactive");
		track_report(input_report_key(dev, LEFT_BUTTON_CODE, 0, true, K_FOREVER));
		data->active_hold = false;
	} else if (button_pressed) {
		track_report(input_report_key(dev, button_code, 1, true, K_FOREVER));
		data->buttons_pressed |= BIT(button_code - INPUT_BTN_0);
		k_work_reschedule_for_queue(&motion_q, &data->button_release_work, K_MSEC(100));
	}

	/* Button transitions can coincide with a real delta. Scroll and
	 * multi-touch instead reuse the XY registers for gesture data. */
	if (scroll) {
		int16_t scroll_div = 32;
		if (rel_x != 0) {
			if (!data->rt.natural_scroll_x) {
				rel_x *= -1;
			}
			data->scroll_x_acc += rel_x;
			if (abs(data->scroll_x_acc) >= scroll_div) {
				track_report(input_report_rel(dev, INPUT_REL_HWHEEL, data->scroll_x_acc / scroll_div, true,
						K_FOREVER));
				data->scroll_x_acc %= scroll_div;
			}
		}
		if (rel_y != 0) {
			if (data->rt.natural_scroll_y) {
				rel_y *= -1;
			}
			data->scroll_y_acc += rel_y;
			if (abs(data->scroll_y_acc) >= scroll_div) {
				track_report(input_report_rel(dev, INPUT_REL_WHEEL, data->scroll_y_acc / scroll_div, true,
						K_FOREVER));
				data->scroll_y_acc %= scroll_div;
			}
		}
	} else if (rel_x || rel_y) {
		if (num_fingers == 1 && !button_pressed) {
			iqs5xx_filter_motion(data, &rel_x, &rel_y, k_uptime_get_32());
			if (!rel_x && !rel_y) {
				goto out;
			}
			int x_rc = input_report_rel(dev, INPUT_REL_X, rel_x, false, K_FOREVER);
			int y_rc = input_report_rel(dev, INPUT_REL_Y, rel_y, true, K_FOREVER);
			track_report(x_rc);
			track_report(y_rc);
			if (!x_rc && !y_rc) {
				atomic_inc(&tps43_stats.motions);
			} else {
				atomic_inc(&tps43_stats.suppressed);
			}
		} else {
			atomic_inc(&tps43_stats.suppressed);
		}
	}

out:
	k_mutex_unlock(&data->lock);
}

static void iqs5xx_rdy_handler(const struct device *port, struct gpio_callback *cb,
			       gpio_port_pins_t pins)
{
	struct iqs5xx_data *data = CONTAINER_OF(cb, struct iqs5xx_data, rdy_cb);

	if (!data->initialized || data->suspended) {
		return;
	}

	atomic_inc(&tps43_stats.rdy);
	k_work_submit_to_queue(&motion_q, &data->work);
}

static int iqs5xx_setup_device_locked(const struct device *dev)
{
	const struct iqs5xx_config *config = dev->config;
	const struct iqs5xx_data *data = dev->data;
	const struct tps43_runtime_state *rt = &data->rt;
	uint8_t sys_info_0;
	int ret;

	/* The device sets SHOW_RESET after every reset; acknowledge it before
	 * applying the configuration (datasheet startup sequence). */
	ret = iqs5xx_read_reg8(dev, IQS5XX_SYSTEM_INFO_0, &sys_info_0);
	if (ret < 0) {
		return ret;
	} else if (sys_info_0 & IQS5XX_SHOW_RESET) {
		ret = iqs5xx_write_reg8(dev, IQS5XX_SYSTEM_CONTROL_0, IQS5XX_ACK_RESET);
		if (ret < 0) {
			return ret;
		}
	}

	ret = iqs5xx_write_reg8(dev, IQS5XX_SYSTEM_CONFIG_1,
				IQS5XX_EVENT_MODE | IQS5XX_TP_EVENT | IQS5XX_GESTURE_EVENT);
	if (ret < 0) {
		LOG_ERR("Failed to configure event mode: %d", ret);
		return ret;
	}

	ret = iqs5xx_write_reg8(dev, IQS5XX_BOTTOM_BETA, rt->bottom_beta);
	if (ret < 0) {
		LOG_ERR("Failed to set bottom beta: %d", ret);
		return ret;
	}

	ret = iqs5xx_write_reg8(dev, IQS5XX_STATIONARY_THRESH, rt->stationary_threshold);
	if (ret < 0) {
		LOG_ERR("Failed to set stationary threshold: %d", ret);
		return ret;
	}

	ret = iqs5xx_write_reg8(dev, IQS5XX_FILTER_SETTINGS,
				IQS5XX_IIR_FILTER | IQS5XX_ALP_COUNT_FILTER);
	if (ret < 0) {
		LOG_ERR("Failed to configure filter settings: %d", ret);
		return ret;
	}

	uint8_t single_finger_gestures = 0;
	single_finger_gestures |= rt->one_finger_tap ? IQS5XX_SINGLE_TAP : 0;
	single_finger_gestures |= rt->press_and_hold ? IQS5XX_PRESS_AND_HOLD : 0;
	ret = iqs5xx_write_reg8(dev, IQS5XX_SINGLE_FINGER_GESTURES_CONF, single_finger_gestures);
	if (ret < 0) {
		LOG_ERR("Failed to configure single finger gestures: %d", ret);
		return ret;
	}

	ret = iqs5xx_write_reg16(dev, IQS5XX_HOLD_TIME, rt->press_and_hold_time);
	if (ret < 0) {
		LOG_ERR("Failed to configure the hold time: %d", ret);
		return ret;
	}

	uint8_t two_finger_gestures = 0;
	two_finger_gestures |= rt->two_finger_tap ? IQS5XX_TWO_FINGER_TAP : 0;
	two_finger_gestures |= rt->scroll ? IQS5XX_SCROLL : 0;
	ret = iqs5xx_write_reg8(dev, IQS5XX_MULTI_FINGER_GESTURES_CONF, two_finger_gestures);
	if (ret < 0) {
		LOG_ERR("Failed to configure multi finger gestures: %d", ret);
		return ret;
	}

	uint8_t xy_config = 0;
	xy_config |= rt->flip_x ? IQS5XX_FLIP_X : 0;
	xy_config |= rt->flip_y ? IQS5XX_FLIP_Y : 0;
	xy_config |= rt->switch_xy ? IQS5XX_SWITCH_XY_AXIS : 0;
	ret = iqs5xx_write_reg8(dev, IQS5XX_XY_CONFIG_0, xy_config);
	if (ret < 0) {
		LOG_ERR("Failed to configure axes: %d", ret);
		return ret;
	}

	/* Built-in low-power scanning: keep touch wake-up working while
	 * stepping down report rates after inactivity. */
	ret = iqs5xx_write_reg16(dev, IQS5XX_REPORT_RATE_ACTIVE, config->report_rate_active_ms);
	if (ret < 0) {
		LOG_ERR("Failed to set active report rate: %d", ret);
		return ret;
	}
	ret = iqs5xx_write_reg16(dev, IQS5XX_REPORT_RATE_IDLE_TOUCH,
				config->report_rate_idle_touch_ms);
	if (ret < 0) {
		LOG_ERR("Failed to set idle-touch report rate: %d", ret);
		return ret;
	}
	ret = iqs5xx_write_reg16(dev, IQS5XX_REPORT_RATE_IDLE, config->report_rate_idle_ms);
	if (ret < 0) {
		LOG_ERR("Failed to set idle report rate: %d", ret);
		return ret;
	}
	ret = iqs5xx_write_reg16(dev, IQS5XX_REPORT_RATE_LP1, config->report_rate_lp1_ms);
	if (ret < 0) {
		LOG_ERR("Failed to set LP1 report rate: %d", ret);
		return ret;
	}
	ret = iqs5xx_write_reg16(dev, IQS5XX_REPORT_RATE_LP2, config->report_rate_lp2_ms);
	if (ret < 0) {
		LOG_ERR("Failed to set LP2 report rate: %d", ret);
		return ret;
	}
	ret = iqs5xx_write_reg8(dev, IQS5XX_TIMEOUT_ACTIVE, config->timeout_active_s);
	if (ret < 0) {
		LOG_ERR("Failed to set active timeout: %d", ret);
		return ret;
	}
	ret = iqs5xx_write_reg8(dev, IQS5XX_TIMEOUT_IDLE_TOUCH, config->timeout_idle_touch_s);
	if (ret < 0) {
		LOG_ERR("Failed to set idle-touch timeout: %d", ret);
		return ret;
	}
	ret = iqs5xx_write_reg8(dev, IQS5XX_TIMEOUT_IDLE, config->timeout_idle_s);
	if (ret < 0) {
		LOG_ERR("Failed to set idle timeout: %d", ret);
		return ret;
	}
	ret = iqs5xx_write_reg8(dev, IQS5XX_TIMEOUT_LP1, config->timeout_lp1_20s);
	if (ret < 0) {
		LOG_ERR("Failed to set LP1 timeout: %d", ret);
		return ret;
	}

	ret = iqs5xx_write_reg8(dev, IQS5XX_SYSTEM_CONFIG_0, IQS5XX_SETUP_COMPLETE | IQS5XX_WDT |
				IQS5XX_REATI | IQS5XX_ALP_REATI);
	if (ret < 0) {
		LOG_ERR("Failed to configure system: %d", ret);
		return ret;
	}

	ret = iqs5xx_end_comm_window(dev);
	if (ret < 0) {
		LOG_ERR("Failed to end comm window during initialization: %d", ret);
		return ret;
	}

	return 0;
}

/* Populate the runtime state from the devicetree config. */
static void iqs5xx_load_runtime_state(const struct device *dev)
{
	const struct iqs5xx_config *config = dev->config;
	struct iqs5xx_data *data = dev->data;
	struct tps43_runtime_state *rt = &data->rt;

	tps43_state_load_defaults(dev);

	rt->one_finger_tap = config->one_finger_tap;
	rt->press_and_hold = config->press_and_hold;
	rt->two_finger_tap = config->two_finger_tap;
	rt->press_and_hold_time = config->press_and_hold_time;
	rt->scroll = config->scroll;
	rt->natural_scroll_x = config->natural_scroll_x;
	rt->natural_scroll_y = config->natural_scroll_y;
	rt->switch_xy = config->switch_xy;
	rt->flip_x = config->flip_x;
	rt->flip_y = config->flip_y;
	rt->bottom_beta = config->bottom_beta;
	rt->stationary_threshold = config->stationary_threshold;
}

/*
 * Reset and configuration are sequenced from delayed work instead of running
 * inside the POST_KERNEL init call. The keyboard can therefore boot, bring up
 * Bluetooth/USB/keys immediately, and a missing or still-calibrating trackpad
 * can no longer stall the whole firmware.
 */
static void iqs5xx_setup_work_handler(struct k_work *work)
{
	struct k_work_delayable *dwork = k_work_delayable_from_work(work);
	struct iqs5xx_data *data = CONTAINER_OF(dwork, struct iqs5xx_data, setup_work);
	const struct device *dev = data->dev;
	const struct iqs5xx_config *config = dev->config;
	int ret;

	if (data->initialized || data->suspended) {
		return;
	}

	switch (data->setup_step) {
	case IQS5XX_SETUP_RESTORE_RAIL:
		/* The PM rollback has now finished. Restore CE through its owner
		 * without persisting a new ZMK setting. Allow the full settling
		 * interval before asserting NRST, just like cold startup. */
		ret = led_on(DEVICE_DT_GET(DT_CHOSEN(zmk_backlight)), 0);
		if (ret < 0) {
			LOG_ERR("Cannot restore trackpad supply: %d", ret);
			if (++data->setup_attempts < IQS5XX_SETUP_MAX_ATTEMPTS) {
				k_work_reschedule(&data->setup_work, K_MSEC(IQS5XX_SETUP_RETRY_MS));
			}
			return;
		}
		data->setup_attempts = 0;
		data->setup_step = IQS5XX_SETUP_RESET_LOW;
		k_work_reschedule(&data->setup_work, K_MSEC(50));
		return;

	case IQS5XX_SETUP_RESET_LOW:
		if (config->reset_gpio.port) {
			ret = gpio_pin_set_dt(&config->reset_gpio, 1);
			if (ret < 0) {
				LOG_WRN("Failed to assert reset: %d", ret);
			}
			data->setup_step = IQS5XX_SETUP_WAIT_READY;
			k_work_reschedule(&data->setup_work, K_MSEC(IQS5XX_RESET_HOLD_MS));
		} else {
			data->setup_step = IQS5XX_SETUP_CONFIGURE;
			k_work_reschedule(&data->setup_work, K_MSEC(IQS5XX_BOOT_DELAY_MS));
		}
		return;

	case IQS5XX_SETUP_WAIT_READY:
		if (config->reset_gpio.port) {
			ret = gpio_pin_set_dt(&config->reset_gpio, 0);
			if (ret < 0) {
				LOG_WRN("Failed to release reset: %d", ret);
			}
		}
		data->setup_step = IQS5XX_SETUP_CONFIGURE;
		/* Give the IQS5xx time to boot and finish its initial ATI. */
		k_work_reschedule(&data->setup_work, K_MSEC(IQS5XX_BOOT_DELAY_MS));
		return;

	case IQS5XX_SETUP_CONFIGURE:
		k_mutex_lock(&data->lock, K_FOREVER);
		if (data->suspended) {
			k_mutex_unlock(&data->lock);
			return;
		}
		ret = iqs5xx_setup_device_locked(dev);
		if (ret < 0) {
			(void)iqs5xx_end_comm_window(dev);
			atomic_inc(&tps43_stats.io_errors);
			iqs5xx_fallback_bus(dev);
		} else {
			data->frame_failures = 0;
			data->initialized = true;
			ret = gpio_pin_interrupt_configure_dt(&config->rdy_gpio, GPIO_INT_EDGE_RISING);
			if (ret < 0) {
				data->initialized = false;
			}
		}
		if (ret < 0) {
			k_mutex_unlock(&data->lock);
			data->setup_attempts++;
			if (data->setup_attempts < IQS5XX_SETUP_MAX_ATTEMPTS) {
				LOG_WRN("IQS5xx setup failed (%d), retrying (%d/%d)", ret,
					data->setup_attempts + 1, IQS5XX_SETUP_MAX_ATTEMPTS);
				data->setup_step = IQS5XX_SETUP_RESET_LOW;
				k_work_reschedule(&data->setup_work, K_MSEC(IQS5XX_SETUP_RETRY_MS));
			} else {
				LOG_ERR("IQS5xx setup failed after %d attempts (%d); trackpad disabled",
					IQS5XX_SETUP_MAX_ATTEMPTS, ret);
			}
			return;
		}

		data->setup_attempts = 0;
		k_mutex_unlock(&data->lock);
		if (gpio_pin_get_dt(&config->rdy_gpio) > 0) {
			k_work_submit_to_queue(&motion_q, &data->work);
		}

		LOG_INF("IQS5xx trackpad initialized");
		return;

	default:
		LOG_ERR("Invalid IQS5xx setup step: %d", data->setup_step);
		return;
	}
}

static int iqs5xx_init(const struct device *dev)
{
	const struct iqs5xx_config *config = dev->config;
	struct iqs5xx_data *data = dev->data;
	int ret;

	if (!i2c_is_ready_dt(&config->i2c)) {
		LOG_ERR("I2C device not ready");
		return -ENODEV;
	}

	data->dev = dev;
	k_mutex_init(&data->lock);
	k_work_init(&data->work, iqs5xx_work_handler);
	k_work_init_delayable(&data->button_release_work, iqs5xx_button_release_work_handler);
	k_work_init_delayable(&data->setup_work, iqs5xx_setup_work_handler);

	if (config->reset_gpio.port) {
		if (!gpio_is_ready_dt(&config->reset_gpio)) {
			LOG_ERR("Reset GPIO not ready");
			return -ENODEV;
		}

		/* Start with reset released; the setup work drives the pulse. */
		ret = gpio_pin_configure_dt(&config->reset_gpio, GPIO_OUTPUT_INACTIVE);
		if (ret < 0) {
			LOG_ERR("Failed to configure reset GPIO: %d", ret);
			return ret;
		}
	}

	if (!gpio_is_ready_dt(&config->rdy_gpio)) {
		LOG_ERR("RDY GPIO not ready");
		return -ENODEV;
	}

	ret = gpio_pin_configure_dt(&config->rdy_gpio, GPIO_INPUT);
	if (ret < 0) {
		LOG_ERR("Failed to configure RDY GPIO: %d", ret);
		return ret;
	}

	gpio_init_callback(&data->rdy_cb, iqs5xx_rdy_handler, BIT(config->rdy_gpio.pin));
	ret = gpio_add_callback(config->rdy_gpio.port, &data->rdy_cb);
	if (ret < 0) {
		LOG_ERR("Failed to add RDY callback: %d", ret);
		return ret;
	}

	/* Load the runtime state from DT synchronously so later settings can
	 * override it before the hardware is configured. */
	k_work_queue_start(&motion_q, motion_stack, K_THREAD_STACK_SIZEOF(motion_stack),
			   K_PRIO_PREEMPT(1), NULL);
	iqs5xx_load_runtime_state(dev);

	data->initialized = false;
	data->suspended = false;
	data->setup_attempts = 0;
	data->setup_step = IQS5XX_SETUP_RESET_LOW;
	/* Small initial delay: let the system work queue and any external
	 * power rail settle before touching the trackpad. */
	k_work_reschedule(&data->setup_work, K_MSEC(50));

	return 0;
}

/* Driver-side hooks consumed by src/studio/tps43_state.c. */
struct tps43_runtime_state *tps43_driver_get_state(const struct device *dev)
{
	struct iqs5xx_data *data = dev->data;

	return &data->rt;
}

void tps43_driver_apply_all(const struct device *dev)
{
	struct iqs5xx_data *data = dev->data;

	/* The pending setup work will pick up the latest runtime state. */
	if (!data->initialized) {
		return;
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	if (data->initialized && !data->suspended) {
		if (iqs5xx_setup_device_locked(dev) < 0) {
			(void)iqs5xx_end_comm_window(dev);
			iqs5xx_restart_locked(data, IQS5XX_SETUP_RESET_LOW);
		}
	}
	k_mutex_unlock(&data->lock);
}

static void iqs5xx_release_buttons_locked(struct iqs5xx_data *data)
{
	const struct device *dev = data->dev;

	if (data->active_hold) {
		track_report(input_report_key(dev, LEFT_BUTTON_CODE, 0, true, K_FOREVER));
		data->active_hold = false;
	}

	for (int i = 0; i < 3; i++) {
		if (data->buttons_pressed & BIT(i)) {
			track_report(input_report_key(dev, INPUT_BTN_0 + i, 0, true, K_FOREVER));
			data->buttons_pressed &= ~BIT(i);
		}
	}

	k_work_cancel_delayable(&data->button_release_work);
	iqs5xx_reset_motion(data);
	data->scroll_x_acc = 0;
	data->scroll_y_acc = 0;
}

/* ZMK automatically suspends devices in reverse initialization order.
 * Run before TWIM1 stops. On explicit soft-off the bus may already be
 * suspended, so that path deliberately does not issue I2C transfers. */
static int iqs5xx_prepare_wake(const struct device *dev)
{
	const struct iqs5xx_config *config = dev->config;
	uint8_t info;
	int ret = iqs5xx_read_reg8(dev, IQS5XX_SYSTEM_INFO_0, &info);

	if (!ret && (info & IQS5XX_SHOW_RESET)) {
		ret = -EIO;
	}
	if (!ret) {
		/* Stay in automatic sensing mode. Never set SUSPEND here:
		 * it stops the very scans needed to generate the wake event. */
		ret = iqs5xx_write_reg16(dev, IQS5XX_REPORT_RATE_LP2,
					 config->sleep_report_rate_lp2_ms);
	}
	int end_ret = iqs5xx_end_comm_window(dev);

	return ret ? ret : end_ret;
}

static int iqs5xx_pm_action(const struct device *dev, enum pm_device_action action)
{
	struct iqs5xx_data *data = dev->data;
	const struct iqs5xx_config *config = dev->config;

	if (action != PM_DEVICE_ACTION_SUSPEND && action != PM_DEVICE_ACTION_RESUME) {
		return -ENOTSUP;
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	data->wake_ready = false;
	if (action == PM_DEVICE_ACTION_SUSPEND) {
		data->suspended = true;
		int ret = gpio_pin_interrupt_configure_dt(&config->rdy_gpio, GPIO_INT_DISABLE);

		k_work_cancel(&data->work);
		k_work_cancel_delayable(&data->setup_work);
		iqs5xx_release_buttons_locked(data);
		if (zmk_activity_get_state() == ZMK_ACTIVITY_SLEEP && data->initialized &&
		    !ret && !iqs5xx_prepare_wake(dev)) {
			data->wake_ready = true;
		}
		/* Failure only removes touch wake. Keyboard wake still works. */
	} else {
		/* A later device rejected suspend. PWM may have cycled the rail. */
		data->suspended = false;
		iqs5xx_restart_locked(data, IQS5XX_SETUP_RESTORE_RAIL);
	}
	k_mutex_unlock(&data->lock);
	return 0;
}

#define IQS5XX_INIT(n)                                                                             \
	static struct iqs5xx_data iqs5xx_data_##n;                                                     \
	static const struct iqs5xx_config iqs5xx_config_##n = {                                        \
		.i2c = I2C_DT_SPEC_INST_GET(n),                                                       \
		.rdy_gpio = GPIO_DT_SPEC_INST_GET(n, rdy_gpios),                                     \
		.reset_gpio = GPIO_DT_SPEC_INST_GET_OR(n, reset_gpios, {0}),                          \
		.one_finger_tap = DT_INST_PROP(n, one_finger_tap),                                    \
		.press_and_hold = DT_INST_PROP(n, press_and_hold),                                    \
		.two_finger_tap = DT_INST_PROP(n, two_finger_tap),                                    \
		.scroll = DT_INST_PROP(n, scroll),                                                    \
		.natural_scroll_x = DT_INST_PROP(n, natural_scroll_x),                                \
		.natural_scroll_y = DT_INST_PROP(n, natural_scroll_y),                                \
		.press_and_hold_time = DT_INST_PROP_OR(n, press_and_hold_time, 250),                  \
		.switch_xy = DT_INST_PROP(n, switch_xy),                                              \
		.flip_x = DT_INST_PROP(n, flip_x),                                                    \
		.flip_y = DT_INST_PROP(n, flip_y),                                                    \
		.bottom_beta = DT_INST_PROP_OR(n, bottom_beta, 8),                                    \
		.stationary_threshold = DT_INST_PROP_OR(n, stationary_threshold, 6),                  \
		.report_rate_active_ms = DT_INST_PROP_OR(n, report_rate_active_ms, 12),               \
		.report_rate_idle_touch_ms = DT_INST_PROP_OR(n, report_rate_idle_touch_ms, 50),       \
		.report_rate_idle_ms = DT_INST_PROP_OR(n, report_rate_idle_ms, 75),                   \
		.report_rate_lp1_ms = DT_INST_PROP_OR(n, report_rate_lp1_ms, 100),                    \
		.report_rate_lp2_ms = DT_INST_PROP_OR(n, report_rate_lp2_ms, 200),                    \
		.sleep_report_rate_lp2_ms = DT_INST_PROP(n, sleep_report_rate_lp2_ms),                 \
		.timeout_active_s = DT_INST_PROP_OR(n, timeout_active_s, 5),                          \
		.timeout_idle_touch_s = DT_INST_PROP_OR(n, timeout_idle_touch_s, 10),                 \
		.timeout_idle_s = DT_INST_PROP_OR(n, timeout_idle_s, 10),                             \
		.timeout_lp1_20s = DT_INST_PROP_OR(n, timeout_lp1_20s, 3),                            \
	};                                                                                             \
	PM_DEVICE_DT_INST_DEFINE(n, iqs5xx_pm_action);                                                \
	DEVICE_DT_INST_DEFINE(n, iqs5xx_init, PM_DEVICE_DT_INST_GET(n), &iqs5xx_data_##n,             \
			      &iqs5xx_config_##n,                                                        \
			      POST_KERNEL, CONFIG_INPUT_INIT_PRIORITY, NULL);

DT_INST_FOREACH_STATUS_OKAY(IQS5XX_INIT)
