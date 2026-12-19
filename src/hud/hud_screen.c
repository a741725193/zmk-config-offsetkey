/*
 * SPDX-License-Identifier: MIT
 *
 * Offsetkey 128x32 SSD1306 HUD status screen (replaces ZMK's built-in screen).
 *
 * Central half (non-dongle right half, and the central role in general):
 *   top row:    own battery icon, centered layer badge + layer name, output badge
 *   bottom row: status icon slot (gear / X / blank), BLE channels 0..4, CAPS badge
 *
 * Peripheral half (non-dongle left half; both keyboard halves on dongle branches):
 *   top row:    own battery icon, DB x ms, LINK / NO LINK badge
 *   bottom row: branch label (TRACKBALL / TRACKPAD) centered
 *
 * The HUD is composed into a 128x32 1-bit framebuffer and painted as runs of
 * lit pixels from the LVGL draw callback. HUD_LIT_COLOR is LVGL black because
 * the mono display pipeline maps LVGL black to a lit OLED pixel on this board.
 */

#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include <lvgl.h>

#include <zmk/battery.h>
#include <zmk/display.h>
#include <zmk/endpoints.h>
#include <zmk/event_manager.h>
#include <zmk/events/battery_state_changed.h>
#include <zmk/events/endpoint_changed.h>
#include <zmk/events/layer_state_changed.h>
#include <zmk/keymap.h>

#if !IS_ENABLED(CONFIG_ZMK_SPLIT) || IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
#define HUD_CENTRAL 1
#else
#define HUD_CENTRAL 0
#endif

#if HUD_CENTRAL
#include <zmk/ble.h>
#include <zmk/events/ble_active_profile_changed.h>
#if IS_ENABLED(CONFIG_ZMK_HID_INDICATORS)
#include <zmk/events/hid_indicators_changed.h>
#include <zmk/hid_indicators.h>
#endif
#else
#include <zmk/events/split_peripheral_status_changed.h>
#include <zmk/split/bluetooth/peripheral.h>
#if IS_ENABLED(CONFIG_ZMK_CUSTOM_SETTINGS)
#include <cormoran/zmk/custom_settings.h>
#endif
#if IS_ENABLED(CONFIG_EYELASH_DEBOUNCE_ADJUST)
#include "eyelash_debounce.h"
#endif
#endif /* HUD_CENTRAL */

#include "hud_font.h"

#define HUD_WIDTH 128
#define HUD_HEIGHT 32
#define HUD_BYTES_PER_ROW (HUD_WIDTH / 8)
#define HUD_CHANNELS 5
#define HUD_LAYER_NAME_MAX 10

#define HUD_LIT_COLOR lv_color_black()
#define HUD_BG_COLOR lv_color_white()

#ifdef CONFIG_EYELASH_HUD_BRANCH
#define HUD_BRANCH_LABEL CONFIG_EYELASH_HUD_BRANCH
#else
#define HUD_BRANCH_LABEL "TRACKBALL"
#endif

#if IS_ENABLED(CONFIG_EYELASH_DEBOUNCE_ADJUST)
#define HUD_DEBOUNCE_MS() ((int)eyelash_debounce_read_ms())
#else
#define HUD_DEBOUNCE_MS() ((int)CONFIG_ZMK_KSCAN_DEBOUNCE_PRESS_MS)
#endif

/* -------------------------------------------------------------------------- */
/* Framebuffer and drawing primitives                                         */
/* -------------------------------------------------------------------------- */

static uint8_t hud_fb[HUD_HEIGHT][HUD_BYTES_PER_ROW];

static void hud_fb_clear(void) { memset(hud_fb, 0, sizeof(hud_fb)); }

static void hud_fb_pixel(int x, int y, bool on) {
    if (x < 0 || x >= HUD_WIDTH || y < 0 || y >= HUD_HEIGHT) {
        return;
    }
    uint8_t mask = (uint8_t)(0x80u >> (x & 7));
    if (on) {
        hud_fb[y][x >> 3] |= mask;
    } else {
        hud_fb[y][x >> 3] &= (uint8_t)~mask;
    }
}

static bool hud_fb_get(int x, int y) {
    return (hud_fb[y][x >> 3] & (uint8_t)(0x80u >> (x & 7))) != 0;
}

static void hud_fb_rect(int x, int y, int w, int h, bool on) {
    for (int yy = y; yy < y + h; yy++) {
        for (int xx = x; xx < x + w; xx++) {
            hud_fb_pixel(xx, yy, on);
        }
    }
}

static void hud_fb_outline(int x, int y, int w, int h, bool on) {
    hud_fb_rect(x, y, w, 1, on);
    hud_fb_rect(x, y + h - 1, w, 1, on);
    hud_fb_rect(x, y, 1, h, on);
    hud_fb_rect(x + w - 1, y, 1, h, on);
}

#if HUD_CENTRAL
static void hud_fb_bitmap(const char *const *rows, int count, int x, int y, bool on) {
    for (int yy = 0; yy < count; yy++) {
        const char *row = rows[yy];
        for (int xx = 0; row[xx] != '\0'; xx++) {
            if (row[xx] == '#') {
                hud_fb_pixel(x + xx, y + yy, on);
            }
        }
    }
}
#endif

static const struct hud_glyph *hud_find_glyph(char ch) {
    for (size_t i = 0; i < HUD_FONT_GLYPH_COUNT; i++) {
        if (hud_font_glyphs[i].ch == ch) {
            return &hud_font_glyphs[i];
        }
    }
    return NULL;
}

static int hud_text_width(const char *text) {
    size_t len = text ? strlen(text) : 0;
    return len > 0 ? (int)len * 6 - 1 : 0;
}

static int hud_draw_text(int x, int y, const char *text, bool on) {
    if (!text) {
        return x;
    }
    for (size_t i = 0; text[i] != '\0'; i++) {
        const struct hud_glyph *glyph = hud_find_glyph(text[i]);
        if (glyph) {
            for (int yy = 0; yy < 7; yy++) {
                for (int xx = 0; xx < 5; xx++) {
                    if (glyph->rows[yy] & BIT(4 - xx)) {
                        hud_fb_pixel(x + xx, y + yy, on);
                    }
                }
            }
        }
        x += 6;
    }
    return x;
}

/* on = true: filled (lit) badge with dark text; false: outlined badge with lit text */
static int hud_badge(int x, int y, const char *text, bool on, int pad_x, int h, int ty) {
    int w = hud_text_width(text) + pad_x * 2;
    if (on) {
        hud_fb_rect(x, y, w, h, true);
        hud_draw_text(x + pad_x, y + ty, text, false);
    } else {
        hud_fb_outline(x, y, w, h, true);
        hud_draw_text(x + pad_x, y + ty, text, true);
    }
    return w;
}

static void hud_battery_icon(int x, int y, uint8_t level) {
    const int w = 15;
    const int h = 9;
    hud_fb_outline(x, y, w, h, true);
    /* terminal nub */
    hud_fb_rect(x + w, y + 2, 2, 4, true);

    if (level > 100) {
        level = 100;
    }
    int inner_max = w - 2;
    int fill = (inner_max * (int)level + 50) / 100;
    if (level > 0 && fill == 0) {
        fill = 1;
    }
    if (fill > inner_max) {
        fill = inner_max;
    }
    if (fill > 0) {
        hud_fb_rect(x + 1, y + 1, fill, h - 2, true);
    }
}

#if HUD_CENTRAL
static const char *const hud_gear_rows[] = {
    "....###....", ".##.###.##.", ".#########.", "..#######..", "####...####", "####...####",
    "####...####", "..#######..", ".#########.", ".##.###.##.", "....###....",
};

static const char *const hud_x_rows[] = {
    "##.......##", "###.....###", ".###...###.", "..###.###..", "...#####...",
    "....###....", "...#####...", "..###.###..", ".###...###.", "###.....###",
    "##.......##",
};

static void hud_upper_copy(char *dst, size_t dst_size, const char *src, size_t max_chars) {
    size_t i = 0;
    if (src) {
        for (; src[i] != '\0' && i < max_chars && i + 1 < dst_size; i++) {
            char c = src[i];
            dst[i] = (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
        }
    }
    dst[i] = '\0';
    while (i > 0 && dst[i - 1] == ' ') {
        dst[--i] = '\0';
    }
}
#endif /* HUD_CENTRAL */

/* -------------------------------------------------------------------------- */
/* Central HUD                                                                */
/* -------------------------------------------------------------------------- */

static lv_obj_t *hud_obj;

static void hud_fill_rect(lv_layer_t *layer, int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) {
        return;
    }
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = HUD_LIT_COLOR;
    dsc.bg_opa = LV_OPA_COVER;
    lv_area_t area = {.x1 = x, .y1 = y, .x2 = x + w - 1, .y2 = y + h - 1};
    lv_draw_rect(layer, &dsc, &area);
}

static void hud_draw_cb(lv_event_t *e) {
    lv_layer_t *layer = lv_event_get_layer(e);

    for (int y = 0; y < HUD_HEIGHT; y++) {
        int x = 0;
        while (x < HUD_WIDTH) {
            if (!hud_fb_get(x, y)) {
                x++;
                continue;
            }
            int start = x;
            while (x < HUD_WIDTH && hud_fb_get(x, y)) {
                x++;
            }
            hud_fill_rect(layer, start, y, x - start, 1);
        }
    }
}

static void hud_request_redraw(void) {
    if (hud_obj) {
        lv_obj_invalidate(hud_obj);
    }
}

static void hud_recompose(void);

#if HUD_CENTRAL

struct hud_central_state {
    uint8_t battery;
    int8_t active;
    bool bonded[HUD_CHANNELS];
    bool connected[HUD_CHANNELS];
    uint8_t layer_index;
    char layer_name[HUD_LAYER_NAME_MAX + 1];
    bool caps;
    enum zmk_transport transport;
};

static struct hud_central_state hud_ui;

static struct hud_central_state hud_central_get_state(const zmk_event_t *eh) {
    ARG_UNUSED(eh);
    struct hud_central_state state = {0};

#if IS_ENABLED(CONFIG_ZMK_BATTERY_REPORTING)
    state.battery = zmk_battery_state_of_charge();
#endif

#if IS_ENABLED(CONFIG_ZMK_BLE)
    state.active = (int8_t)zmk_ble_active_profile_index();
    for (int i = 0; i < HUD_CHANNELS; i++) {
        if (i < ZMK_BLE_PROFILE_COUNT) {
            state.bonded[i] = !zmk_ble_profile_is_open((uint8_t)i);
            state.connected[i] = zmk_ble_profile_is_connected((uint8_t)i);
        }
    }
#else
    state.active = -1;
#endif

    zmk_keymap_layer_index_t index = zmk_keymap_highest_layer_active();
    state.layer_index = (uint8_t)index;
    const char *name = zmk_keymap_layer_name(zmk_keymap_layer_index_to_id(index));
    hud_upper_copy(state.layer_name, sizeof(state.layer_name), name, HUD_LAYER_NAME_MAX);

#if IS_ENABLED(CONFIG_ZMK_HID_INDICATORS)
    state.caps = (zmk_hid_indicators_get_current_profile() & BIT(1)) != 0;
#endif

    state.transport = zmk_endpoint_get_selected().transport;
    return state;
}

static void hud_central_update_cb(struct hud_central_state state) {
    hud_ui = state;
    hud_recompose();
}

ZMK_DISPLAY_WIDGET_LISTENER(hud_central_listener, struct hud_central_state, hud_central_update_cb,
                            hud_central_get_state)
#if IS_ENABLED(CONFIG_ZMK_BATTERY_REPORTING)
ZMK_SUBSCRIPTION(hud_central_listener, zmk_battery_state_changed);
#endif
#if IS_ENABLED(CONFIG_ZMK_BLE)
ZMK_SUBSCRIPTION(hud_central_listener, zmk_ble_active_profile_changed);
#endif
ZMK_SUBSCRIPTION(hud_central_listener, zmk_endpoint_changed);
ZMK_SUBSCRIPTION(hud_central_listener, zmk_layer_state_changed);
#if IS_ENABLED(CONFIG_ZMK_HID_INDICATORS)
ZMK_SUBSCRIPTION(hud_central_listener, zmk_hid_indicators_changed);
#endif

static void hud_render_central(const struct hud_central_state *state) {
    char layer_badge[4];
    snprintf(layer_badge, sizeof(layer_badge), "L%u", (unsigned)state->layer_index);

    /* Top row: battery icon, centered layer badge + name, output badge. */
    hud_battery_icon(4, 1, state->battery);

    const char *output_text = "--";
    bool output_on = false;
    if (state->transport == ZMK_TRANSPORT_USB) {
        output_text = "USB";
        output_on = true;
    } else if (state->transport == ZMK_TRANSPORT_BLE) {
        output_text = "BT";
        output_on = true;
    }

    int output_w = hud_text_width(output_text) + 2 * 3;
    int output_x = 127 - output_w;
    hud_badge(output_x, 0, output_text, output_on, 3, 11, 2);

    int layer_w = 16 + 4 + hud_text_width(state->layer_name);
    int lx = 21 + (output_x - 21 - layer_w) / 2;
    hud_fb_rect(lx, 0, 16, 11, true);
    hud_draw_text(lx + 2, 2, layer_badge, false);
    hud_draw_text(lx + 20, 2, state->layer_name, true);

    /* HUD divider */
    hud_fb_rect(0, 15, HUD_WIDTH, 1, true);

    /* Bottom row: leftmost status icon slot (x=4..14, y=18..28). */
    int active = state->active;
    if (active >= 0 && active < HUD_CHANNELS) {
        if (!state->bonded[active]) {
            hud_fb_bitmap(hud_gear_rows, ARRAY_SIZE(hud_gear_rows), 4, 18, true);
        } else if (!state->connected[active]) {
            hud_fb_bitmap(hud_x_rows, ARRAY_SIZE(hud_x_rows), 4, 18, true);
        }
    }

    /* Bottom row: fixed BLE channels 0..4 (centers spaced 13px, block x=27..87). */
    static const int centers[HUD_CHANNELS] = {31, 44, 57, 70, 83};
    for (int i = 0; i < HUD_CHANNELS; i++) {
        int cx = centers[i];
        char digit[2] = {(char)('0' + i), '\0'};
        if (i == active) {
            hud_fb_rect(cx - 4, 18, 9, 11, true);
            hud_draw_text(cx - 2, 20, digit, false);
        } else {
            hud_draw_text(cx - 2, 20, digit, true);
        }
        if (state->bonded[i]) {
            hud_fb_rect(cx - 4, 30, 9, 2, true);
        }
    }

    hud_badge(100, 19, "CAPS", state->caps, 2, 11, 2);
}

static void hud_recompose(void) {
    hud_fb_clear();
    hud_render_central(&hud_ui);
    hud_request_redraw();
}

#else /* !HUD_CENTRAL */

struct hud_peripheral_state {
    uint8_t battery;
    bool linked;
    int debounce_ms;
};

static struct hud_peripheral_state hud_ui;

static struct hud_peripheral_state hud_peripheral_get_state(const zmk_event_t *eh) {
    ARG_UNUSED(eh);
    struct hud_peripheral_state state = {0};

#if IS_ENABLED(CONFIG_ZMK_BATTERY_REPORTING)
    state.battery = zmk_battery_state_of_charge();
#endif
    state.linked = zmk_split_bt_peripheral_is_connected();
    state.debounce_ms = HUD_DEBOUNCE_MS();
    return state;
}

static void hud_peripheral_update_cb(struct hud_peripheral_state state) {
    hud_ui = state;
    hud_recompose();
}

ZMK_DISPLAY_WIDGET_LISTENER(hud_peripheral_listener, struct hud_peripheral_state,
                            hud_peripheral_update_cb, hud_peripheral_get_state)
#if IS_ENABLED(CONFIG_ZMK_BATTERY_REPORTING)
ZMK_SUBSCRIPTION(hud_peripheral_listener, zmk_battery_state_changed);
#endif
ZMK_SUBSCRIPTION(hud_peripheral_listener, zmk_split_peripheral_status_changed);
#if IS_ENABLED(CONFIG_ZMK_CUSTOM_SETTINGS)
ZMK_SUBSCRIPTION(hud_peripheral_listener, zmk_custom_setting_changed);
ZMK_SUBSCRIPTION(hud_peripheral_listener, zmk_custom_settings_initialized);
#endif

static void hud_render_peripheral(const struct hud_peripheral_state *state) {
    hud_battery_icon(4, 1, state->battery);

    const char *link_text = state->linked ? "LINK" : "NO LINK";
    int badge_w = hud_text_width(link_text) + 2 * 2;
    int badge_x = 127 - badge_w;
    hud_badge(badge_x, 0, link_text, state->linked, 2, 11, 2);

    /* Debounce text centered between battery icon (x>=21) and LINK badge. */
    char debounce_text[16];
    snprintf(debounce_text, sizeof(debounce_text), "DB %dms", state->debounce_ms);
    int text_w = hud_text_width(debounce_text);
    int gap_l = 21;
    int gap_r = badge_x - 1;
    int tx = gap_l + (gap_r - gap_l + 1 - text_w) / 2;
    hud_draw_text(tx, 2, debounce_text, true);

    hud_fb_rect(0, 15, HUD_WIDTH, 1, true);

    /* Branch label centered on the bottom row. */
    int variant_w = hud_text_width(HUD_BRANCH_LABEL);
    hud_draw_text((HUD_WIDTH - variant_w) / 2, 22, HUD_BRANCH_LABEL, true);
}

static void hud_recompose(void) {
    hud_fb_clear();
    hud_render_peripheral(&hud_ui);
    hud_request_redraw();
}

#endif /* HUD_CENTRAL */

/* -------------------------------------------------------------------------- */
/* Entry point                                                                */
/* -------------------------------------------------------------------------- */

lv_obj_t *zmk_display_status_screen(void) {
    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_remove_style_all(screen);
    lv_obj_set_style_bg_color(screen, HUD_BG_COLOR, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(screen, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(screen, 0, LV_PART_MAIN);

    hud_obj = lv_obj_create(screen);
    lv_obj_remove_style_all(hud_obj);
    lv_obj_set_pos(hud_obj, 0, 0);
    lv_obj_set_size(hud_obj, HUD_WIDTH, HUD_HEIGHT);
    lv_obj_remove_flag(hud_obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(hud_obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(hud_obj, hud_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    hud_fb_clear();

#if HUD_CENTRAL
    hud_central_listener_init();
#else
    hud_peripheral_listener_init();
#endif

    return screen;
}
