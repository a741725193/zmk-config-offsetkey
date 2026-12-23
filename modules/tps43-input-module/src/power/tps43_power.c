/*
 * ZMK activity-state integration for the TPS43 / IQS5xx trackpad.
 *
 * The IQS5xx handles idle power reduction by itself (report-rate/timeout
 * profile configured by the driver). On ZMK SLEEP we additionally set the
 * chip's SUSPEND bit, and clear it again when the keyboard becomes ACTIVE.
 *
 * The activity event is relayed central -> peripherals so a trackpad on a
 * split peripheral follows the whole keyboard's activity state (important for
 * dongle builds).
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zmk/event_manager.h>
#include <zmk/events/activity_state_changed.h>
#include <zmk/events/position_state_changed.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

/* Implemented by drivers/input/iqs5xx.c when a trackpad device exists. */
extern int tps43_driver_set_suspend(const struct device *dev, bool suspend)
	__attribute__((weak));

struct tps43_activity_state {
	uint8_t source;
	uint8_t state;
} __packed;

ZMK_EVENT_DECLARE(tps43_activity_state);
ZMK_EVENT_IMPL(tps43_activity_state);

#if IS_ENABLED(CONFIG_ZMK_SPLIT_RELAY_EVENT)
ZMK_RELAY_EVENT_HANDLE(tps43_activity_state, T4A, source)
ZMK_RELAY_EVENT_CENTRAL_TO_PERIPHERAL(tps43_activity_state, T4A, source)
#endif

/* Local belief about the trackpad suspend state, used to avoid pointless
 * I2C/resume traffic on every key press while still guaranteeing wake-up. */
static bool tps43_power_suspended;

static void tps43_power_apply_suspend(bool suspend)
{
	const struct device *dev;

	if (tps43_driver_set_suspend == NULL) {
		return;
	}

	dev = DEVICE_DT_GET_ANY(azoteq_iqs5xx);
	if (dev == NULL) {
		return;
	}

	int ret = tps43_driver_set_suspend(dev, suspend);

	if (ret < 0 && ret != -EBUSY) {
		LOG_WRN("TPS43 %s failed: %d", suspend ? "suspend" : "resume", ret);
	}
}

static int tps43_activity_state_handler(const zmk_event_t *eh)
{
	const struct tps43_activity_state *ev = as_tps43_activity_state(eh);

	if (ev == NULL) {
		return ZMK_EV_EVENT_BUBBLE;
	}

	if (ev->state == ZMK_ACTIVITY_SLEEP) {
		tps43_power_suspended = true;
		tps43_power_apply_suspend(true);
	} else if (ev->state == ZMK_ACTIVITY_ACTIVE) {
		tps43_power_suspended = false;
		tps43_power_apply_suspend(false);
	}
	/* IDLE: the IQS5xx low-power timeout profile handles reduced scanning
	 * while still allowing touch wake-up. */

	return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(tps43_power, tps43_activity_state_handler);
ZMK_SUBSCRIPTION(tps43_power, tps43_activity_state);

static void tps43_relay_state(enum zmk_activity_state state)
{
	struct tps43_activity_state relay_ev = {
		.source = ZMK_RELAY_EVENT_SOURCE_SELF,
		.state = (uint8_t)state,
	};
	raise_tps43_activity_state(relay_ev);
}

static int tps43_activity_handler(const zmk_event_t *eh)
{
	const struct zmk_activity_state_changed *ev = as_zmk_activity_state_changed(eh);

	if (ev == NULL) {
		return ZMK_EV_EVENT_BUBBLE;
	}

	if (ev->state == ZMK_ACTIVITY_SLEEP || ev->state == ZMK_ACTIVITY_ACTIVE) {
		tps43_relay_state(ev->state);
	}

	return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(tps43_power_activity, tps43_activity_handler);
ZMK_SUBSCRIPTION(tps43_power_activity, zmk_activity_state_changed);

static int tps43_position_handler(const zmk_event_t *eh)
{
	const struct zmk_position_state_changed *ev =
		as_zmk_position_state_changed(eh);

	if (ev == NULL || !ev->state) {
		return ZMK_EV_EVENT_BUBBLE;
	}

#if !IS_ENABLED(CONFIG_ZMK_SPLIT) || IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
	/* On the central, send one ACTIVE notification after boot/after sleep so
	 * a peripheral trackpad that was suspended is resumed even if the
	 * central activity state was already ACTIVE before the key press. */
	static bool sent_initial_wakeup;

	if (tps43_power_suspended || !sent_initial_wakeup) {
		sent_initial_wakeup = true;
		tps43_relay_state(ZMK_ACTIVITY_ACTIVE);
	}
#else
	/* On a peripheral, a local key press can wake the local trackpad even
	 * if the relayed state is not available yet. */
	if (tps43_power_suspended) {
		tps43_relay_state(ZMK_ACTIVITY_ACTIVE);
	}
#endif

	return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(tps43_power_position, tps43_position_handler);
ZMK_SUBSCRIPTION(tps43_power_position, zmk_position_state_changed);
