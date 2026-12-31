/*
 * Custom ZMK behavior for Afterburner layout (Theory-Max v2):
 *   &ab 0  -> Magic Key (#) + Safe multi-char KSR macros
 *   &ab 1  -> Skip Magic Key ($)
 */

#define DT_DRV_COMPAT zmk_behavior_afterburner

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <drivers/behavior.h>
#include <dt-bindings/zmk/hid_usage.h>
#include <dt-bindings/zmk/hid_usage_pages.h>
#include <dt-bindings/zmk/keys.h>

#include <zmk/behavior.h>
#include <zmk/event_manager.h>
#include <zmk/events/keycode_state_changed.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

#define AB_HIST_LEN      3
#define AB_SLOTS         4
#define AB_QUEUE_SIZE    32
#define AB_SEQ_STEP_MS   3

#define AB_MODE_MAGIC 0
#define AB_MODE_SKIP  1

enum ab_src_kind {
    AB_SRC_NORMAL = 0,
    AB_SRC_MAGIC  = 1,
    AB_SRC_SKIP   = 2,
};

struct ab_hist_entry {
    uint8_t usage_id;
    enum ab_src_kind src;
};

struct ab_slot {
    bool active;
    uint32_t position;
    uint8_t usage_id;
};

struct ab_rule {
    uint8_t in_id;
    uint8_t out_id;
};

struct ab_seq_rule {
    uint8_t in_id;
    uint8_t len;
    uint8_t out[4];
};

struct ab_seq_item {
    uint8_t usage_id;
    bool pressed;
};

/* Magic (#) single-char rules (0ms, hold-repeat compatible); fallback is repeat last key */
static const struct ab_rule magic_rules[] = {
    /* Core Afterburner (6) */
    { HID_USAGE_KEY_KEYBOARD_A, HID_USAGE_KEY_KEYBOARD_O },
    { HID_USAGE_KEY_KEYBOARD_G, HID_USAGE_KEY_KEYBOARD_S },
    { HID_USAGE_KEY_KEYBOARD_H, HID_USAGE_KEY_KEYBOARD_Y },
    { HID_USAGE_KEY_KEYBOARD_U, HID_USAGE_KEY_KEYBOARD_E },
    { HID_USAGE_KEY_KEYBOARD_X, HID_USAGE_KEY_KEYBOARD_T },
    { HID_USAGE_KEY_KEYBOARD_Y, HID_USAGE_KEY_KEYBOARD_H },

    /* Theory-Max v2 safe additions (4; zero-loss repeat slots) */
    { HID_USAGE_KEY_KEYBOARD_Q, HID_USAGE_KEY_KEYBOARD_U },                             /* qu (q## -> que) */
    { HID_USAGE_KEY_KEYBOARD_J, HID_USAGE_KEY_KEYBOARD_S },                             /* js (j#on -> json) */
    { HID_USAGE_KEY_KEYBOARD_COMMA_AND_LESS_THAN, HID_USAGE_KEY_KEYBOARD_SPACEBAR },    /* ", " */
    { HID_USAGE_KEY_KEYBOARD_PERIOD_AND_GREATER_THAN, HID_USAGE_KEY_KEYBOARD_SLASH_AND_QUESTION_MARK }, /* "./" */
};

/* Magic (#) multi-char KSR rules (zero-loss repeat slots; sent via delayable queue) */
static const struct ab_seq_rule magic_seq_rules[] = {
    {
        .in_id = HID_USAGE_KEY_KEYBOARD_I,
        .len = 2,
        .out = { HID_USAGE_KEY_KEYBOARD_O, HID_USAGE_KEY_KEYBOARD_N }, /* i# -> ion */
    },
    {
        .in_id = HID_USAGE_KEY_KEYBOARD_V,
        .len = 2,
        .out = { HID_USAGE_KEY_KEYBOARD_E, HID_USAGE_KEY_KEYBOARD_R }, /* v# -> ver */
    },
    {
        .in_id = HID_USAGE_KEY_KEYBOARD_W,
        .len = 3,
        .out = { HID_USAGE_KEY_KEYBOARD_I, HID_USAGE_KEY_KEYBOARD_T, HID_USAGE_KEY_KEYBOARD_H }, /* w# -> with */
    },
    {
        .in_id = HID_USAGE_KEY_KEYBOARD_K,
        .len = 2,
        .out = { HID_USAGE_KEY_KEYBOARD_E, HID_USAGE_KEY_KEYBOARD_Y }, /* k# -> key */
    },
    {
        .in_id = HID_USAGE_KEY_KEYBOARD_SPACEBAR,
        .len = 4,
        .out = {
            HID_USAGE_KEY_KEYBOARD_T,
            HID_USAGE_KEY_KEYBOARD_H,
            HID_USAGE_KEY_KEYBOARD_E,
            HID_USAGE_KEY_KEYBOARD_SPACEBAR,
        }, /* Space# -> "the " */
    },
};

/* Skip Magic ($) rules: 23 morphs + 9 skip-repeats (no else-repeat) */
static const struct ab_rule skip_rules[] = {
    /* Skip magic rules (23) */
    { HID_USAGE_KEY_KEYBOARD_A, HID_USAGE_KEY_KEYBOARD_O },
    { HID_USAGE_KEY_KEYBOARD_B, HID_USAGE_KEY_KEYBOARD_N },
    { HID_USAGE_KEY_KEYBOARD_D, HID_USAGE_KEY_KEYBOARD_T },
    { HID_USAGE_KEY_KEYBOARD_F, HID_USAGE_KEY_KEYBOARD_S },
    { HID_USAGE_KEY_KEYBOARD_G, HID_USAGE_KEY_KEYBOARD_S },
    { HID_USAGE_KEY_KEYBOARD_H, HID_USAGE_KEY_KEYBOARD_Y },
    { HID_USAGE_KEY_KEYBOARD_J, HID_USAGE_KEY_KEYBOARD_Y },
    { HID_USAGE_KEY_KEYBOARD_K, HID_USAGE_KEY_KEYBOARD_T },
    { HID_USAGE_KEY_KEYBOARD_L, HID_USAGE_KEY_KEYBOARD_R },
    { HID_USAGE_KEY_KEYBOARD_M, HID_USAGE_KEY_KEYBOARD_K },
    { HID_USAGE_KEY_KEYBOARD_O, HID_USAGE_KEY_KEYBOARD_A },
    { HID_USAGE_KEY_KEYBOARD_P, HID_USAGE_KEY_KEYBOARD_N },
    { HID_USAGE_KEY_KEYBOARD_Q, HID_USAGE_KEY_KEYBOARD_E },
    { HID_USAGE_KEY_KEYBOARD_R, HID_USAGE_KEY_KEYBOARD_L },
    { HID_USAGE_KEY_KEYBOARD_U, HID_USAGE_KEY_KEYBOARD_E },
    { HID_USAGE_KEY_KEYBOARD_V, HID_USAGE_KEY_KEYBOARD_T },
    { HID_USAGE_KEY_KEYBOARD_X, HID_USAGE_KEY_KEYBOARD_T },
    { HID_USAGE_KEY_KEYBOARD_Y, HID_USAGE_KEY_KEYBOARD_H },
    { HID_USAGE_KEY_KEYBOARD_COMMA_AND_LESS_THAN, HID_USAGE_KEY_KEYBOARD_I },
    { HID_USAGE_KEY_KEYBOARD_PERIOD_AND_GREATER_THAN, HID_USAGE_KEY_KEYBOARD_I },
    { HID_USAGE_KEY_KEYBOARD_MINUS_AND_UNDERSCORE, HID_USAGE_KEY_KEYBOARD_I },
    { HID_USAGE_KEY_KEYBOARD_SLASH_AND_QUESTION_MARK, HID_USAGE_KEY_KEYBOARD_A },
    { HID_USAGE_KEY_KEYBOARD_SEMICOLON_AND_COLON, HID_USAGE_KEY_KEYBOARD_E },

    /* Skip repeat rules (9) */
    { HID_USAGE_KEY_KEYBOARD_C, HID_USAGE_KEY_KEYBOARD_C },
    { HID_USAGE_KEY_KEYBOARD_E, HID_USAGE_KEY_KEYBOARD_E },
    { HID_USAGE_KEY_KEYBOARD_I, HID_USAGE_KEY_KEYBOARD_I },
    { HID_USAGE_KEY_KEYBOARD_N, HID_USAGE_KEY_KEYBOARD_N },
    { HID_USAGE_KEY_KEYBOARD_S, HID_USAGE_KEY_KEYBOARD_S },
    { HID_USAGE_KEY_KEYBOARD_T, HID_USAGE_KEY_KEYBOARD_T },
    { HID_USAGE_KEY_KEYBOARD_W, HID_USAGE_KEY_KEYBOARD_W },
    { HID_USAGE_KEY_KEYBOARD_Z, HID_USAGE_KEY_KEYBOARD_Z },
    { HID_USAGE_KEY_KEYBOARD_APOSTROPHE_AND_QUOTE, HID_USAGE_KEY_KEYBOARD_APOSTROPHE_AND_QUOTE },
};

static struct ab_hist_entry hist[AB_HIST_LEN];
static uint8_t hist_count = 0;
static struct ab_slot slots[AB_SLOTS];
static bool emitting_synthetic = false;

static struct ab_seq_item seq_q[AB_QUEUE_SIZE];
static uint8_t seq_q_head = 0;
static uint8_t seq_q_tail = 0;
static struct k_work_delayable ab_seq_work;

static void ab_hist_push(uint8_t usage_id, enum ab_src_kind src) {
    for (int i = AB_HIST_LEN - 1; i > 0; i--) {
        hist[i] = hist[i - 1];
    }
    hist[0].usage_id = usage_id;
    hist[0].src = src;
    if (hist_count < AB_HIST_LEN) {
        hist_count++;
    }
}

static uint8_t ab_lookup_magic(void) {
    if (hist_count < 1 || hist[0].usage_id == 0) {
        return 0;
    }
    uint8_t prev = hist[0].usage_id;
    for (size_t i = 0; i < ARRAY_SIZE(magic_rules); i++) {
        if (magic_rules[i].in_id == prev) {
            return magic_rules[i].out_id;
        }
    }
    return prev; /* fallback: repeat */
}

static const struct ab_seq_rule *ab_lookup_magic_seq(void) {
    if (hist_count < 1 || hist[0].usage_id == 0) {
        return NULL;
    }
    uint8_t prev = hist[0].usage_id;
    for (size_t i = 0; i < ARRAY_SIZE(magic_seq_rules); i++) {
        if (magic_seq_rules[i].in_id == prev) {
            return &magic_seq_rules[i];
        }
    }
    return NULL;
}

static uint8_t ab_lookup_skip(void) {
    if (hist_count < 2 || hist[1].usage_id == 0) {
        return 0;
    }
    uint8_t prev2 = hist[1].usage_id;
    for (size_t i = 0; i < ARRAY_SIZE(skip_rules); i++) {
        if (skip_rules[i].in_id == prev2) {
            return skip_rules[i].out_id;
        }
    }
    return 0; /* no else skip-repeat */
}

static int ab_emit(uint8_t usage_id, bool pressed, int64_t timestamp) {
    emitting_synthetic = true;
    int ret = raise_zmk_keycode_state_changed_from_encoded(
        ZMK_HID_USAGE(HID_USAGE_KEY, usage_id), pressed, timestamp);
    emitting_synthetic = false;
    return ret;
}

static bool ab_seq_q_empty(void) {
    return seq_q_head == seq_q_tail;
}

static bool ab_seq_q_push(uint8_t usage_id, bool pressed) {
    uint8_t next = (uint8_t)((seq_q_head + 1) % AB_QUEUE_SIZE);
    if (next == seq_q_tail) {
        return false;
    }
    seq_q[seq_q_head].usage_id = usage_id;
    seq_q[seq_q_head].pressed = pressed;
    seq_q_head = next;
    return true;
}

static bool ab_seq_q_pop(struct ab_seq_item *out) {
    if (ab_seq_q_empty()) {
        return false;
    }
    *out = seq_q[seq_q_tail];
    seq_q_tail = (uint8_t)((seq_q_tail + 1) % AB_QUEUE_SIZE);
    return true;
}

static void ab_seq_work_handler(struct k_work *work) {
    ARG_UNUSED(work);

    struct ab_seq_item item;
    if (ab_seq_q_pop(&item)) {
        ab_emit(item.usage_id, item.pressed, k_uptime_get());
    }

    if (!ab_seq_q_empty()) {
        k_work_schedule(&ab_seq_work, K_MSEC(AB_SEQ_STEP_MS));
    }
}

static void ab_emit_seq(const struct ab_seq_rule *rule, enum ab_src_kind src, int64_t timestamp) {
    bool was_idle = ab_seq_q_empty();

    /* Push history immediately so rapid chained #/$ stays accurate */
    for (uint8_t i = 0; i < rule->len; i++) {
        ab_hist_push(rule->out[i], src);
    }

    for (uint8_t i = 0; i < rule->len; i++) {
        if (was_idle && i == 0) {
            /* First key-down fires immediately (0ms perceived latency) */
            ab_emit(rule->out[0], true, timestamp);
            ab_seq_q_push(rule->out[0], false);
        } else {
            ab_seq_q_push(rule->out[i], true);
            ab_seq_q_push(rule->out[i], false);
        }
    }

    if (was_idle && !ab_seq_q_empty()) {
        k_work_schedule(&ab_seq_work, K_MSEC(AB_SEQ_STEP_MS));
    }
}

static void ab_slot_set(uint32_t position, uint8_t usage_id) {
    for (int i = 0; i < AB_SLOTS; i++) {
        if (!slots[i].active || slots[i].position == position) {
            slots[i].active = true;
            slots[i].position = position;
            slots[i].usage_id = usage_id;
            return;
        }
    }
}

static uint8_t ab_slot_take(uint32_t position) {
    for (int i = 0; i < AB_SLOTS; i++) {
        if (slots[i].active && slots[i].position == position) {
            uint8_t id = slots[i].usage_id;
            slots[i].active = false;
            return id;
        }
    }
    return 0;
}

static int on_keymap_binding_pressed(struct zmk_behavior_binding *binding,
                                     struct zmk_behavior_binding_event event) {
    uint8_t out_id = 0;
    enum ab_src_kind src = AB_SRC_NORMAL;

    if (binding->param1 == AB_MODE_MAGIC) {
        src = AB_SRC_MAGIC;
        /* If previous key pressed was Skip Magic ($), repeat Skip Magic */
        if (hist_count >= 1 && hist[0].src == AB_SRC_SKIP) {
            out_id = ab_lookup_skip();
        } else {
            const struct ab_seq_rule *seq = ab_lookup_magic_seq();
            if (seq != NULL) {
                ab_emit_seq(seq, src, event.timestamp);
                return ZMK_BEHAVIOR_OPAQUE;
            }
            out_id = ab_lookup_magic();
        }
    } else if (binding->param1 == AB_MODE_SKIP) {
        src = AB_SRC_SKIP;
        /* If 2nd-to-last key pressed was Magic (#), skip-repeat Magic */
        if (hist_count >= 2 && hist[1].src == AB_SRC_MAGIC) {
            out_id = ab_lookup_magic();
        } else {
            out_id = ab_lookup_skip();
        }
    } else {
        return -EINVAL;
    }

    if (out_id == 0) {
        return ZMK_BEHAVIOR_OPAQUE;
    }

    /* Release first so rolling over an already-held key still registers */
    ab_emit(out_id, false, event.timestamp);
    ab_emit(out_id, true, event.timestamp);
    ab_slot_set(event.position, out_id);
    ab_hist_push(out_id, src);

    return ZMK_BEHAVIOR_OPAQUE;
}

static int on_keymap_binding_released(struct zmk_behavior_binding *binding,
                                      struct zmk_behavior_binding_event event) {
    ARG_UNUSED(binding);
    uint8_t out_id = ab_slot_take(event.position);
    if (out_id != 0) {
        ab_emit(out_id, false, event.timestamp);
    }
    return ZMK_BEHAVIOR_OPAQUE;
}

static int ab_keycode_listener(const zmk_event_t *eh) {
    if (emitting_synthetic) {
        return ZMK_EV_EVENT_BUBBLE;
    }

    struct zmk_keycode_state_changed *ev = as_zmk_keycode_state_changed(eh);
    if (ev == NULL || !ev->state) {
        return ZMK_EV_EVENT_BUBBLE;
    }

    if (ev->usage_page == HID_USAGE_KEY && !is_mod(ev->usage_page, ev->keycode)) {
        ab_hist_push((uint8_t)ev->keycode, AB_SRC_NORMAL);
    }

    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(behavior_afterburner, ab_keycode_listener);
ZMK_SUBSCRIPTION(behavior_afterburner, zmk_keycode_state_changed);

static int behavior_afterburner_init(const struct device *dev) {
    ARG_UNUSED(dev);
    k_work_init_delayable(&ab_seq_work, ab_seq_work_handler);
    return 0;
}

static const struct behavior_driver_api behavior_afterburner_driver_api = {
    .binding_pressed = on_keymap_binding_pressed,
    .binding_released = on_keymap_binding_released,
};

#ifdef BEHAVIOR_DT_INST_DEFINE
BEHAVIOR_DT_INST_DEFINE(0, behavior_afterburner_init, NULL, NULL, NULL, POST_KERNEL,
                        CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &behavior_afterburner_driver_api);
#else
DEVICE_DT_INST_DEFINE(0, behavior_afterburner_init, NULL, NULL, NULL, POST_KERNEL,
                      CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &behavior_afterburner_driver_api);
#endif

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */
