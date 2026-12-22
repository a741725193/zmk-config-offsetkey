/*
 * SPDX-License-Identifier: MIT
 *
 * Runtime-adjustable key debounce for Eyelash keyboards.
 */

#pragma once

#include <stdint.h>

#define EYELASH_DEBOUNCE_MIN_MS 1
#define EYELASH_DEBOUNCE_MAX_MS 20
#define EYELASH_DEBOUNCE_DEFAULT_MS 3

/* Effective debounce in milliseconds currently used by the kscan drivers. */
int32_t eyelash_debounce_get_ms(void);

/*
 * Read the debounce value directly from the registered custom setting.
 * Unlike eyelash_debounce_get_ms(), this already reflects a new value while
 * zmk_custom_setting_changed is being dispatched (the atomic cache is
 * updated after zmk_custom_setting_set_int32() returns). Used by the OLED HUD
 * so the displayed value never lags behind by one change.
 */
int32_t eyelash_debounce_read_ms(void);

/*
 * Add delta milliseconds to the effective debounce value, clamp it to the
 * supported range, persist it to the "debounce"/"ms" custom setting and sync
 * the other split half. Returns 0 on success or a negative errno.
 */
int eyelash_debounce_adjust(int32_t delta);
