/*
 * Copyright (c) 2025 Mariano Uvalle
 * SPDX-License-Identifier: MIT
 */

#ifndef ZMK_IQS5XX_H
#define ZMK_IQS5XX_H

#include <zephyr/device.h>
#include <zmk/tps43_state.h>

#define IQS5XX_NUM_FINGERS 0x0011
#define IQS5XX_REL_X 0x0012 // 2 bytes.
#define IQS5XX_REL_Y 0x0014 // 2 bytes.
#define IQS5XX_ABS_X 0x0016 // 2 bytes.
#define IQS5XX_ABS_Y 0x0018 // 2 bytes.
#define IQS5XX_TOUCH_STRENGTH 0x001A // 2 bytes.
#define IQS5XX_TOUCH_AREA 0x001C

#define IQS5XX_BOTTOM_BETA 0x0637
#define IQS5XX_STATIONARY_THRESH 0x0672

#define IQS5XX_END_COMM_WINDOW 0xEEEE

#define IQS5XX_SYSTEM_CONTROL_0 0x0431
#define IQS5XX_ACK_RESET BIT(7)
#define IQS5XX_AUTO_ATI BIT(5)
#define IQS5XX_ALP_RESEED BIT(4)
#define IQS5XX_RESEED BIT(3)

#define IQS5XX_SYSTEM_CONTROL_1 0x0432
#define IQS5XX_SUSPEND BIT(0)

/* IQS5xx built-in low-power scanning profile (datasheet section 4). */
#define IQS5XX_REPORT_RATE_ACTIVE 0x057A
#define IQS5XX_REPORT_RATE_IDLE_TOUCH 0x057C
#define IQS5XX_REPORT_RATE_IDLE 0x057E
#define IQS5XX_REPORT_RATE_LP1 0x0580
#define IQS5XX_REPORT_RATE_LP2 0x0582
#define IQS5XX_TIMEOUT_ACTIVE 0x0584
#define IQS5XX_TIMEOUT_IDLE_TOUCH 0x0585
#define IQS5XX_TIMEOUT_IDLE 0x0586
#define IQS5XX_TIMEOUT_LP1 0x0587

#define IQS5XX_SYSTEM_CONFIG_0 0x058E
#define IQS5XX_MANUAL_CONTROL BIT(7)
#define IQS5XX_SETUP_COMPLETE BIT(6)
#define IQS5XX_WDT BIT(5)
#define IQS5XX_SW_INPUT_EVENT BIT(4)
#define IQS5XX_ALP_REATI BIT(3)
#define IQS5XX_REATI BIT(2)
#define IQS5XX_SW_INPUT_SELECT BIT(1)
#define IQS5XX_SW_INPUT BIT(0)

#define IQS5XX_SYSTEM_CONFIG_1 0x058F
#define IQS5XX_EVENT_MODE BIT(0)
#define IQS5XX_GESTURE_EVENT BIT(1)
#define IQS5XX_TP_EVENT BIT(2)
#define IQS5XX_REATI_EVENT BIT(3)
#define IQS5XX_ALP_PROX_EVENT BIT(4)
#define IQS5XX_SNAP_EVENT BIT(5)
#define IQS5XX_TOUCH_EVENT BIT(6)
#define IQS5XX_PROX_EVENT BIT(7)

#define IQS5XX_FILTER_SETTINGS 0x0632
#define IQS5XX_IIR_FILTER BIT(0)
#define IQS5XX_MAV_FILTER BIT(1)
#define IQS5XX_IIR_SELECT BIT(2)
#define IQS5XX_ALP_COUNT_FILTER BIT(3)

#define IQS5XX_SYSTEM_INFO_0 0x000F
#define IQS5XX_SHOW_RESET BIT(7)
#define IQS5XX_ALP_REATI_OCCURRED BIT(6)
#define IQS5XX_ALP_ATI_ERROR BIT(5)
#define IQS5XX_REATI_OCCURRED BIT(4)
#define IQS5XX_ATI_ERROR BIT(3)

#define IQS5XX_SYSTEM_INFO_1 0x0010
#define IQS5XX_SWITCH_STATE BIT(5)
#define IQS5XX_SNAP_TOGGLE BIT(4)
#define IQS5XX_RR_MISSED BIT(3)
#define IQS5XX_TOO_MANY_FINGERS BIT(2)
#define IQS5XX_PALM_DETECT BIT(1)
#define IQS5XX_TP_MOVEMENT BIT(0)

#define IQS5XX_SINGLE_FINGER_GESTURES_CONF 0x06B7
#define IQS5XX_GESTURE_EVENTS_0 0x000D
#define IQS5XX_SINGLE_TAP BIT(0)
#define IQS5XX_PRESS_AND_HOLD BIT(1)
#define IQS5XX_SWIPE_LEFT BIT(2)
#define IQS5XX_SWIPE_RIGHT BIT(3)
#define IQS5XX_SWIPE_UP BIT(4)
#define IQS5XX_SWIPE_DOWN BIT(5)

#define IQS5XX_HOLD_TIME 0x06BD

#define LEFT_BUTTON_BIT BIT(0)
#define RIGHT_BUTTON_BIT BIT(1)
#define MIDDLE_BUTTON_BIT BIT(2)
#define LEFT_BUTTON_CODE INPUT_BTN_0
#define RIGHT_BUTTON_CODE INPUT_BTN_0 + 1
#define MIDDLE_BUTTON_CODE INPUT_BTN_0 + 2

#define IQS5XX_MULTI_FINGER_GESTURES_CONF 0x06B8
#define IQS5XX_GESTURE_EVENTS_1 0x000E
#define IQS5XX_TWO_FINGER_TAP BIT(0)
#define IQS5XX_SCROLL BIT(1)
#define IQS5XX_ZOOM BIT(2)

#define IQS5XX_XY_CONFIG_0 0x0669
#define IQS5XX_FLIP_X BIT(0)
#define IQS5XX_FLIP_Y BIT(1)
#define IQS5XX_SWITCH_XY_AXIS BIT(2)

struct iqs5xx_config {
	struct i2c_dt_spec i2c;
	struct gpio_dt_spec rdy_gpio;
	struct gpio_dt_spec reset_gpio;

	/* Gesture configuration. */
	bool one_finger_tap;
	bool press_and_hold;
	bool two_finger_tap;
	uint16_t press_and_hold_time;

	/* Scrolling configuration. */
	bool scroll;
	bool natural_scroll_x;
	bool natural_scroll_y;

	/* Axes configuration. */
	bool switch_xy;
	bool flip_x;
	bool flip_y;

	/* Sensitivity configuration. */
	uint8_t bottom_beta;
	uint8_t stationary_threshold;

	/* Built-in low-power scanning profile. */
	uint16_t report_rate_active_ms;
	uint16_t report_rate_idle_touch_ms;
	uint16_t report_rate_idle_ms;
	uint16_t report_rate_lp1_ms;
	uint16_t report_rate_lp2_ms;
	uint16_t sleep_report_rate_lp2_ms;
	uint8_t timeout_active_s;
	uint8_t timeout_idle_touch_s;
	uint8_t timeout_idle_s;
	uint8_t timeout_lp1_20s;
};

enum iqs5xx_setup_step {
	IQS5XX_SETUP_RESET_LOW,
	IQS5XX_SETUP_WAIT_READY,
	IQS5XX_SETUP_CONFIGURE,
	IQS5XX_SETUP_RESTORE_RAIL,
};

struct iqs5xx_motion {
	uint32_t last_ms;
	int32_t pending_x, pending_y;
	int32_t prev_x, prev_y;
	int32_t rem_x, rem_y;
	int32_t speed;
	bool moving;
};

struct iqs5xx_data {
	const struct device *dev;
	struct k_mutex lock;
	struct gpio_callback rdy_cb;
	struct k_work work;
	struct k_work_delayable button_release_work;
	struct k_work_delayable setup_work;
	bool initialized;
	bool suspended;
	bool wake_ready;
	uint8_t setup_step;
	uint8_t setup_attempts;
	uint8_t frame_failures;
	uint8_t buttons_pressed;
	bool active_hold;
	struct iqs5xx_motion motion;
	int16_t scroll_x_acc;
	int16_t scroll_y_acc;

	/* Runtime state (routed through the tps43_state layer). */
	struct tps43_runtime_state rt;
};

#endif /* ZMK_IQS5XX_H */
