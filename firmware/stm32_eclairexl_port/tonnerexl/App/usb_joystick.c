/*
 * usb_joystick.c — portable USB joystick / gamepad / Xbox 360 decoder,
 * Atari port mapper, and physical/USB menu navigation poller.
 */
#include "usb_joystick.h"

#include "app_threads.h"   /* menu_is_active, menu_hotkey */
#include "fpga_bus.h"
#include "logger.h"
#include "menu_input.h"
#include "usb_keyboard.h"  /* usb_keyboard_key_event for Xbox 360 console keys */

#include <string.h>

/* =========================================================================
 * HID Usage Page / Usage constants
 * ========================================================================= */
#define HID_PAGE_GENERIC_DESKTOP  0x01u
#define HID_PAGE_BUTTON           0x09u

#define HID_USAGE_JOYSTICK        0x04u
#define HID_USAGE_GAMEPAD         0x05u
#define HID_USAGE_MULTIAXIS       0x08u
#define HID_USAGE_X               0x30u
#define HID_USAGE_Y               0x31u
#define HID_USAGE_HAT_SWITCH      0x39u
#define HID_USAGE_DPAD_UP         0x90u
#define HID_USAGE_DPAD_DOWN       0x91u
#define HID_USAGE_DPAD_RIGHT      0x92u
#define HID_USAGE_DPAD_LEFT       0x93u

/* Internal active-HIGH direction/button bits per USB controller slot. */
#define SLOT_UP      (1u << 0)
#define SLOT_DOWN    (1u << 1)
#define SLOT_LEFT    (1u << 2)
#define SLOT_RIGHT   (1u << 3)
#define SLOT_FIRE    (1u << 4)
#define SLOT_ESCAPE  (1u << 5)

/* Xbox 360 virtual hotkey edge bits (dispatched via usb_keyboard_key_event),
 * matching EclaireXL handle_MCC():
 *   Start -> F6 (START), Back -> F7 (SELECT), X / LT / RT -> F8 (OPTION;
 *   LT/RT not while part of a reset combo),
 *   LB+RT / RB+R3 -> F9 (Warm Reset), LT+RT / LT+R3 -> F10 (Cold Boot),
 *   B (outside menu) -> F11 (Devices), Y / Guide -> F12 (Settings),
 *   L3+R3 -> Esc. */
#define XBOX_HK_START   (1u << 0)  /* -> F6  (0x3F) Atari START   */
#define XBOX_HK_BACK    (1u << 1)  /* -> F7  (0x40) Atari SELECT  */
#define XBOX_HK_OPTION  (1u << 2)  /* -> F8  (0x41) Atari OPTION  */
#define XBOX_HK_F9      (1u << 3)  /* -> F9  (0x42) Warm reset    */
#define XBOX_HK_F10     (1u << 4)  /* -> F10 (0x43) Cold boot     */
#define XBOX_HK_F11     (1u << 5)  /* -> F11 (0x44) Devices menu  */
#define XBOX_HK_F12     (1u << 6)  /* -> F12 (0x45) Settings menu */
#define XBOX_HK_ESC     (1u << 7)  /* -> Esc (0x29) Escape        */

#define HID_KEY_ESC     0x29u
#define HID_KEY_F6      0x3Fu
#define HID_KEY_F7      0x40u
#define HID_KEY_F8      0x41u
#define HID_KEY_F9      0x42u
#define HID_KEY_F10     0x43u
#define HID_KEY_F11     0x44u
#define HID_KEY_F12     0x45u

/* =========================================================================
 * Slot table
 * ========================================================================= */
struct joy_slot {
    volatile uint8_t active;
    uint16_t vid;
    uint16_t pid;
    struct usb_joy_layout layout;
    volatile uint8_t state;         /* SLOT_* active-HIGH bits (written from ISR) */
    volatile uint8_t xbox_hk_live;  /* XBOX_HK_* live bits (written from ISR)     */
    uint8_t          xbox_hk_prev;  /* XBOX_HK_* last dispatched in thread ctx    */
    uint8_t          xbox_trig_latch; /* reset combo seen; LT/RT not Option until both released */
};

static struct joy_slot s_slots[USB_JOY_MAX_SLOTS];
static uint8_t         s_port_state[USB_JOY_MAX_SLOTS]; /* active-LOW 5-bit */
static volatile unsigned s_rotation;
static volatile uint8_t  s_dirty;

static unsigned count_active_slots(void)
{
    unsigned n = 0;
    for (unsigned i = 0; i < USB_JOY_MAX_SLOTS; i++) {
        if (s_slots[i].active) n++;
    }
    return n;
}

static unsigned rotation_modulus(unsigned active_count)
{
    /* Match EclaireXL rotate_usb_sticks(): with 1 USB stick connected, allow
     * toggling between Atari Port 1 (0) and Port 2 (1). With 2..4 sticks,
     * rotate across that many ports. */
    if (active_count <= 2u) return 2u;
    if (active_count > USB_JOY_MAX_SLOTS) return USB_JOY_MAX_SLOTS;
    return active_count;
}

static void flush_fpga_ports(void)
{
    uint8_t ports[USB_JOY_MAX_SLOTS];
    unsigned active = count_active_slots();
    unsigned mod = rotation_modulus(active);
    unsigned rank = 0;

    for (unsigned p = 0; p < USB_JOY_MAX_SLOTS; p++) {
        ports[p] = USB_JOY_IDLE_FIELD;
    }

    for (unsigned i = 0; i < USB_JOY_MAX_SLOTS; i++) {
        if (!s_slots[i].active) continue;
        unsigned target_port = (rank + (s_rotation % mod)) % mod;
        uint8_t st = s_slots[i].state;
        uint8_t field = USB_JOY_IDLE_FIELD;

        /* Active-LOW Atari bits: 0 = pressed, 1 = released. */
        if (st & SLOT_UP)    field &= (uint8_t)~(1u << USB_JOY_BIT_UP);
        if (st & SLOT_DOWN)  field &= (uint8_t)~(1u << USB_JOY_BIT_DOWN);
        if (st & SLOT_LEFT)  field &= (uint8_t)~(1u << USB_JOY_BIT_LEFT);
        if (st & SLOT_RIGHT) field &= (uint8_t)~(1u << USB_JOY_BIT_RIGHT);
        if (st & SLOT_FIRE)  field &= (uint8_t)~(1u << USB_JOY_BIT_FIRE);

        ports[target_port] &= field;
        rank++;
    }

    /* Only touch FPGA registers when values change (or on init). */
    int dirty01 = (ports[0] != s_port_state[0] || ports[1] != s_port_state[1]);
    int dirty23 = (ports[2] != s_port_state[2] || ports[3] != s_port_state[3]);

    for (unsigned p = 0; p < USB_JOY_MAX_SLOTS; p++) {
        s_port_state[p] = ports[p];
    }

    if (dirty01) {
        fpga_joy_write(0, s_port_state[0], s_port_state[1]);
    }
    if (dirty23) {
        fpga_joy_write(1, s_port_state[2], s_port_state[3]);
    }
}

void usb_joystick_init(void)
{
    memset(s_slots, 0, sizeof(s_slots));
    s_rotation = 0;
    s_dirty = 0;
    for (unsigned p = 0; p < USB_JOY_MAX_SLOTS; p++) {
        s_port_state[p] = USB_JOY_IDLE_FIELD;
    }
    fpga_joy_write(0, USB_JOY_IDLE_FIELD, USB_JOY_IDLE_FIELD);
    fpga_joy_write(1, USB_JOY_IDLE_FIELD, USB_JOY_IDLE_FIELD);
    joystick_menu_reset();
}

/* =========================================================================
 * Portable HID Report Descriptor Parser
 * ========================================================================= */
#define PARSER_GLOBAL_STACK 4u
#define PARSER_MAX_USAGES   32u
#define PARSER_MAX_RIDS     8u

struct hid_global_state {
    uint16_t usage_page;
    int32_t  logical_min;
    int32_t  logical_max;
    uint16_t report_size;
    uint16_t report_count;
    uint8_t  report_id;
};

struct hid_rid_cursor {
    uint8_t  used;
    uint8_t  report_id;
    uint16_t bit_offset;
};

static int32_t hid_sign_extend(uint32_t val, uint8_t size_bytes)
{
    if (size_bytes == 1u) return (int32_t)(int8_t)(val & 0xFFu);
    if (size_bytes == 2u) return (int32_t)(int16_t)(val & 0xFFFFu);
    return (int32_t)val;
}

static uint16_t *rid_bit_offset(struct hid_rid_cursor *tbl, uint8_t rid)
{
    for (unsigned i = 0; i < PARSER_MAX_RIDS; i++) {
        if (tbl[i].used && tbl[i].report_id == rid) {
            return &tbl[i].bit_offset;
        }
    }
    for (unsigned i = 0; i < PARSER_MAX_RIDS; i++) {
        if (!tbl[i].used) {
            tbl[i].used = 1;
            tbl[i].report_id = rid;
            tbl[i].bit_offset = 0;
            return &tbl[i].bit_offset;
        }
    }
    return &tbl[0].bit_offset;
}

static void record_usage(struct usb_joy_layout *out,
                         uint32_t full_usage,
                         uint16_t bit_pos,
                         uint16_t bit_size,
                         int32_t lmin,
                         int32_t lmax,
                         uint8_t report_id)
{
    uint16_t page = (uint16_t)(full_usage >> 16);
    uint16_t usage = (uint16_t)(full_usage & 0xFFFFu);

    if (bit_size == 0 || bit_size > 16u) return;

    if (page == HID_PAGE_GENERIC_DESKTOP) {
        if (usage == HID_USAGE_X && !out->x_axis.present) {
            out->x_axis.present     = 1;
            out->x_axis.bit_offset  = bit_pos;
            out->x_axis.bit_size    = (uint8_t)bit_size;
            out->x_axis.logical_min = lmin;
            out->x_axis.logical_max = lmax;
            if (out->report_id == 0) out->report_id = report_id;
        } else if (usage == HID_USAGE_Y && !out->y_axis.present) {
            out->y_axis.present     = 1;
            out->y_axis.bit_offset  = bit_pos;
            out->y_axis.bit_size    = (uint8_t)bit_size;
            out->y_axis.logical_min = lmin;
            out->y_axis.logical_max = lmax;
            if (out->report_id == 0) out->report_id = report_id;
        } else if (usage == HID_USAGE_HAT_SWITCH && !out->hat.present) {
            out->hat.present     = 1;
            out->hat.bit_offset  = bit_pos;
            out->hat.bit_size    = (uint8_t)bit_size;
            out->hat.logical_min = lmin;
            out->hat.logical_max = lmax;
            if (out->report_id == 0) out->report_id = report_id;
        } else if (usage == HID_USAGE_DPAD_UP && !out->dpad[0].present) {
            out->dpad[0].present    = 1;
            out->dpad[0].bit_offset = bit_pos;
            if (out->report_id == 0) out->report_id = report_id;
        } else if (usage == HID_USAGE_DPAD_DOWN && !out->dpad[1].present) {
            out->dpad[1].present    = 1;
            out->dpad[1].bit_offset = bit_pos;
            if (out->report_id == 0) out->report_id = report_id;
        } else if (usage == HID_USAGE_DPAD_LEFT && !out->dpad[2].present) {
            out->dpad[2].present    = 1;
            out->dpad[2].bit_offset = bit_pos;
            if (out->report_id == 0) out->report_id = report_id;
        } else if (usage == HID_USAGE_DPAD_RIGHT && !out->dpad[3].present) {
            out->dpad[3].present    = 1;
            out->dpad[3].bit_offset = bit_pos;
            if (out->report_id == 0) out->report_id = report_id;
        }
    } else if (page == HID_PAGE_BUTTON) {
        if (usage >= 1u && usage <= USB_JOY_MAX_BUTTONS) {
            unsigned idx = (unsigned)(usage - 1u);
            if (!out->buttons[idx].present) {
                out->buttons[idx].present    = 1;
                out->buttons[idx].bit_offset = bit_pos;
                if ((uint8_t)usage > out->button_count) {
                    out->button_count = (uint8_t)usage;
                }
                if (out->report_id == 0) out->report_id = report_id;
            }
        }
    }
}

int usb_joy_parse_hid_descriptor(const uint8_t *desc, size_t len,
                                 struct usb_joy_layout *out)
{
    struct hid_global_state g;
    struct hid_global_state gstack[PARSER_GLOBAL_STACK];
    unsigned gdepth = 0;

    uint32_t local_usages[PARSER_MAX_USAGES];
    unsigned local_count = 0;
    uint32_t usage_min = 0, usage_max = 0;
    int has_usage_min = 0, has_usage_max = 0;

    struct hid_rid_cursor rids[PARSER_MAX_RIDS];
    int collection_depth = 0;
    int joy_app_depth = -1;
    int saw_joy_app = 0;

    if (!desc || !out || len == 0) return 0;
    memset(out, 0, sizeof(*out));
    memset(&g, 0, sizeof(g));
    memset(rids, 0, sizeof(rids));

    size_t pos = 0;
    while (pos < len) {
        uint8_t hdr = desc[pos++];
        if (hdr == 0xFEu) {
            /* Long item: next byte is data size, skip tag + data. */
            if (pos + 1u >= len) break;
            uint8_t dsz = desc[pos];
            pos += 2u + (size_t)dsz;
            continue;
        }

        uint8_t size_code = hdr & 0x03u;
        uint8_t size_bytes = (size_code == 3u) ? 4u : size_code;
        uint8_t type = (hdr >> 2) & 0x03u;
        uint8_t tag  = (hdr >> 4) & 0x0Fu;

        if (pos + size_bytes > len) break;
        uint32_t uval = 0;
        for (uint8_t b = 0; b < size_bytes; b++) {
            uval |= ((uint32_t)desc[pos + b]) << (b * 8u);
        }
        pos += size_bytes;

        if (type == 1u) {
            /* Global item */
            switch (tag) {
            case 0x0u: g.usage_page   = (uint16_t)(uval & 0xFFFFu); break;
            case 0x1u: g.logical_min  = hid_sign_extend(uval, size_bytes); break;
            case 0x2u: g.logical_max  = hid_sign_extend(uval, size_bytes); break;
            case 0x7u: g.report_size  = (uint16_t)(uval & 0xFFFFu); break;
            case 0x8u: g.report_id    = (uint8_t)(uval & 0xFFu); break;
            case 0x9u: g.report_count = (uint16_t)(uval & 0xFFFFu); break;
            case 0xAu: /* PUSH */
                if (gdepth < PARSER_GLOBAL_STACK) gstack[gdepth++] = g;
                break;
            case 0xBu: /* POP */
                if (gdepth > 0) g = gstack[--gdepth];
                break;
            default: break;
            }
        } else if (type == 2u) {
            /* Local item */
            uint32_t full = (size_bytes > 2u) ? uval : (((uint32_t)g.usage_page << 16) | (uval & 0xFFFFu));
            switch (tag) {
            case 0x0u: /* USAGE */
                if (local_count < PARSER_MAX_USAGES) {
                    local_usages[local_count++] = full;
                }
                break;
            case 0x1u: /* USAGE_MINIMUM */
                usage_min = full;
                has_usage_min = 1;
                break;
            case 0x2u: /* USAGE_MAXIMUM */
                usage_max = full;
                has_usage_max = 1;
                break;
            default: break;
            }
        } else if (type == 0u) {
            /* Main item */
            if (tag == 0xAu) {
                /* COLLECTION */
                if (collection_depth == 0 && (uval == 0x01u) && !saw_joy_app) {
                    /* Application collection: check if Joystick/Gamepad/Multi-axis. */
                    uint32_t app_u = (local_count > 0) ? local_usages[0] : 0u;
                    uint16_t pg = (uint16_t)(app_u >> 16);
                    uint16_t us = (uint16_t)(app_u & 0xFFFFu);
                    if (pg == HID_PAGE_GENERIC_DESKTOP &&
                        (us == HID_USAGE_JOYSTICK ||
                         us == HID_USAGE_GAMEPAD ||
                         us == HID_USAGE_MULTIAXIS)) {
                        joy_app_depth = collection_depth;
                        saw_joy_app = 1;
                    }
                }
                collection_depth++;
            } else if (tag == 0xCu) {
                /* END_COLLECTION */
                if (collection_depth > 0) collection_depth--;
                if (joy_app_depth >= 0 && collection_depth <= joy_app_depth) {
                    joy_app_depth = -1;
                }
            } else if (tag == 0x8u) {
                /* INPUT */
                uint16_t *bit_cur = rid_bit_offset(rids, g.report_id);
                uint16_t start_bit = *bit_cur;
                int is_const = (uval & 0x01u) != 0u;
                int is_var   = (uval & 0x02u) != 0u;

                /* Only harvest fields inside our target Joystick/Gamepad app
                 * collection (and matching its report_id once chosen). */
                if (joy_app_depth >= 0 && !is_const && is_var &&
                    (out->report_id == 0 || g.report_id == out->report_id)) {
                    for (uint16_t i = 0; i < g.report_count; i++) {
                        uint32_t fu = 0;
                        int have = 0;
                        if (has_usage_min && has_usage_max && usage_max >= usage_min) {
                            uint32_t candidate = usage_min + i;
                            if (candidate > usage_max) candidate = usage_max;
                            fu = candidate;
                            have = 1;
                        } else if (local_count > 0) {
                            fu = (i < local_count) ? local_usages[i] : local_usages[local_count - 1u];
                            have = 1;
                        }
                        if (have) {
                            record_usage(out, fu,
                                         (uint16_t)(start_bit + i * g.report_size),
                                         g.report_size,
                                         g.logical_min, g.logical_max,
                                         g.report_id);
                        }
                    }
                }
                *bit_cur = (uint16_t)(start_bit + g.report_count * g.report_size);
            }
            /* Every Main item clears Local state per HID 1.11 §6.2.2.8. */
            local_count = 0;
            has_usage_min = 0;
            has_usage_max = 0;
        }
    }

    int usable = (out->x_axis.present && out->y_axis.present) ||
                 out->hat.present ||
                 out->dpad[0].present ||
                 (out->button_count > 0);
    return usable ? 1 : 0;
}

/* =========================================================================
 * Bit extraction & report decoders
 * ========================================================================= */
static int32_t extract_bits(const uint8_t *buf, size_t len,
                            uint16_t bit_offset, uint8_t bit_size,
                            int is_signed)
{
    if (!buf || bit_size == 0 || bit_size > 16u) return 0;
    if ((size_t)bit_offset + (size_t)bit_size > len * 8u) return 0;

    uint32_t raw = 0;
    for (uint8_t b = 0; b < bit_size; b++) {
        uint16_t pos = (uint16_t)(bit_offset + b);
        if (buf[pos >> 3] & (uint8_t)(1u << (pos & 7u))) {
            raw |= (1u << b);
        }
    }

    if (is_signed && bit_size < 32u) {
        uint32_t sign_bit = 1u << (bit_size - 1u);
        if (raw & sign_bit) {
            raw |= ~(sign_bit - 1u);
        }
    }
    return (int32_t)raw;
}

static int axis_to_dir(const struct usb_joy_axis *ax, const uint8_t *buf, size_t len)
{
    if (!ax->present) return 0;
    int is_signed = (ax->logical_min < 0);
    int32_t val = extract_bits(buf, len, ax->bit_offset, ax->bit_size, is_signed);
    int32_t lmin = ax->logical_min;
    int32_t lmax = ax->logical_max;
    if (lmax <= lmin) {
        /* Fallback if descriptor omitted logical range: assume 0..255 (or -128..127). */
        lmin = 0;
        lmax = (ax->bit_size <= 8u) ? ((1 << ax->bit_size) - 1) : 255;
    }
    int32_t mid = (lmin + lmax) / 2;
    int32_t span = lmax - lmin;
    int32_t dz = span / 4;
    if (dz < 1) dz = 1;

    if (val < mid - dz) return -1;
    if (val > mid + dz) return +1;
    return 0;
}

static uint8_t hat_to_dirs(const struct usb_joy_axis *hat, const uint8_t *buf, size_t len)
{
    if (!hat->present) return 0;
    int32_t val = extract_bits(buf, len, hat->bit_offset, hat->bit_size, 0);
    int32_t h = val - hat->logical_min;
    switch (h) {
    case 0: return SLOT_UP;
    case 1: return SLOT_UP | SLOT_RIGHT;
    case 2: return SLOT_RIGHT;
    case 3: return SLOT_DOWN | SLOT_RIGHT;
    case 4: return SLOT_DOWN;
    case 5: return SLOT_DOWN | SLOT_LEFT;
    case 6: return SLOT_LEFT;
    case 7: return SLOT_UP | SLOT_LEFT;
    default: return 0; /* centered / null state */
    }
}

static void release_xbox_hotkeys(struct joy_slot *sl)
{
    uint8_t held = sl->xbox_hk_prev;
    sl->xbox_hk_prev = 0;
    if (held & XBOX_HK_START)  usb_keyboard_key_event(HID_KEY_F6,  0);
    if (held & XBOX_HK_BACK)   usb_keyboard_key_event(HID_KEY_F7,  0);
    if (held & XBOX_HK_OPTION) usb_keyboard_key_event(HID_KEY_F8,  0);
    if (held & XBOX_HK_F9)     usb_keyboard_key_event(HID_KEY_F9,  0);
    if (held & XBOX_HK_F10)    usb_keyboard_key_event(HID_KEY_F10, 0);
    if (held & XBOX_HK_F11)    usb_keyboard_key_event(HID_KEY_F11, 0);
    if (held & XBOX_HK_F12)    usb_keyboard_key_event(HID_KEY_F12, 0);
    if (held & XBOX_HK_ESC)    usb_keyboard_key_event(HID_KEY_ESC, 0);
}

int usb_joystick_attach(uint16_t vid, uint16_t pid,
                        const struct usb_joy_layout *layout)
{
    if (!layout) return -1;
    for (unsigned i = 0; i < USB_JOY_MAX_SLOTS; i++) {
        if (!s_slots[i].active) {
            memset(&s_slots[i], 0, sizeof(s_slots[i]));
            s_slots[i].active = 1;
            s_slots[i].vid    = vid;
            s_slots[i].pid    = pid;
            s_slots[i].layout = *layout;
            log_printf("USB joy #%u attached (vid=%04X pid=%04X%s rid=%u btns=%u)\r\n",
                       i, (unsigned)vid, (unsigned)pid,
                       s_slots[i].layout.is_xbox360 ? " xbox360" : "",
                       (unsigned)s_slots[i].layout.report_id,
                       (unsigned)s_slots[i].layout.button_count);
            flush_fpga_ports();
            return (int)i;
        }
    }
    return -1;
}

int usb_joystick_attach_xbox360(uint16_t vid, uint16_t pid)
{
    struct usb_joy_layout lay;
    memset(&lay, 0, sizeof(lay));
    lay.is_xbox360 = 1;
    lay.button_count = 11;
    return usb_joystick_attach(vid, pid, &lay);
}

void usb_joystick_detach(int slot)
{
    if (slot < 0 || (unsigned)slot >= USB_JOY_MAX_SLOTS) return;
    if (!s_slots[slot].active) return;

    s_slots[slot].active = 0;
    s_slots[slot].state  = 0;
    s_slots[slot].xbox_hk_live = 0;
    release_xbox_hotkeys(&s_slots[slot]);
    log_printf("USB joy #%d detached\r\n", slot);
    flush_fpga_ports();
}

void usb_joystick_hid_report(int slot, const uint8_t *buf, size_t len)
{
    if (slot < 0 || (unsigned)slot >= USB_JOY_MAX_SLOTS) return;
    struct joy_slot *sl = &s_slots[slot];
    if (!sl->active || !buf || len == 0) return;

    if (sl->layout.is_xbox360) {
        usb_joystick_xbox360_report(slot, buf, len);
        return;
    }

    const uint8_t *payload = buf;
    size_t plen = len;
    if (sl->layout.report_id != 0) {
        if (buf[0] != sl->layout.report_id || len < 2u) return;
        payload = buf + 1u;
        plen    = len - 1u;
    }

    uint8_t st = 0;

    int dx = axis_to_dir(&sl->layout.x_axis, payload, plen);
    int dy = axis_to_dir(&sl->layout.y_axis, payload, plen);
    if (dx < 0) st |= SLOT_LEFT;
    if (dx > 0) st |= SLOT_RIGHT;
    if (dy < 0) st |= SLOT_UP;
    if (dy > 0) st |= SLOT_DOWN;

    st |= hat_to_dirs(&sl->layout.hat, payload, plen);

    if (sl->layout.dpad[0].present && extract_bits(payload, plen, sl->layout.dpad[0].bit_offset, 1, 0)) st |= SLOT_UP;
    if (sl->layout.dpad[1].present && extract_bits(payload, plen, sl->layout.dpad[1].bit_offset, 1, 0)) st |= SLOT_DOWN;
    if (sl->layout.dpad[2].present && extract_bits(payload, plen, sl->layout.dpad[2].bit_offset, 1, 0)) st |= SLOT_LEFT;
    if (sl->layout.dpad[3].present && extract_bits(payload, plen, sl->layout.dpad[3].bit_offset, 1, 0)) st |= SLOT_RIGHT;

    uint16_t btns = 0;
    for (unsigned b = 0; b < USB_JOY_MAX_BUTTONS; b++) {
        if (!sl->layout.buttons[b].present) continue;
        if (extract_bits(payload, plen, sl->layout.buttons[b].bit_offset, 1, 0)) {
            btns |= (uint16_t)(1u << b);
        }
    }

    /* Button 0 = primary Fire (and menu select). Button 1 = secondary Fire in
     * Atari games, and Escape/Back while a menu is open. */
    if (btns & 0x0001u) st |= SLOT_FIRE;
    if (btns & 0x0002u) {
        st |= SLOT_ESCAPE;
        if (!menu_is_active()) st |= SLOT_FIRE;
    }

    if (st != sl->state) {
        sl->state = st;
        s_dirty = 1;
    }
}

void usb_joystick_xbox360_report(int slot, const uint8_t *buf, size_t len)
{
    if (slot < 0 || (unsigned)slot >= USB_JOY_MAX_SLOTS) return;
    struct joy_slot *sl = &s_slots[slot];
    if (!sl->active || !buf) return;

    /* Standard wired Xbox 360 / XInput input report: msg type 0x00, len 0x14 (20).
     * Ignore LED/status/rumble echo packets (buf[0] != 0x00). */
    if (len < 14u || buf[0] != 0x00u || buf[1] != 0x14u) return;

    uint8_t d0 = buf[2];
    uint8_t d1 = buf[3];
    int     lt = (buf[4] & 0x80u) != 0u; /* analog left trigger  (L2) */
    int     rt = (buf[5] & 0x80u) != 0u; /* analog right trigger (R2) */
    int     lb = (d1 & 0x01u) != 0u;     /* left bumper          (L1) */
    int     rb = (d1 & 0x02u) != 0u;     /* right bumper         (R1) */
    int     l3 = (d0 & 0x40u) != 0u;     /* left stick click          */
    int     r3 = (d0 & 0x80u) != 0u;     /* right stick click         */
    int8_t  lx = (int8_t)buf[7];         /* high byte of int16 LE: left < 0, right > 0 */
    int8_t  ly = (int8_t)buf[9];         /* high byte of int16 LE: up > 0, down < 0    */

    uint8_t st = 0;
    if ((d0 & 0x01u) || ly >  64) st |= SLOT_UP;
    if ((d0 & 0x02u) || ly < -64) st |= SLOT_DOWN;
    if ((d0 & 0x04u) || lx < -64) st |= SLOT_LEFT;
    if ((d0 & 0x08u) || lx >  64) st |= SLOT_RIGHT;

    /* Fire: A (0x10), LB (0x01), RB (0x02) — matching EclaireXL handle_MCC. */
    if ((d1 & 0x10u) || lb || rb) st |= SLOT_FIRE;

    /* Edge-triggered console & menu hotkeys matching EclaireXL handle_MCC():
     *   Start -> F6, Back -> F7, X / LT / RT -> F8 (Option, except LT/RT in a reset combo),
     *   LB+RT / RB+R3 -> F9 (Warm reset), LT+RT / LT+R3 -> F10 (Cold boot),
     *   B -> F11 (opens Devices menu; inside any menu menu_hotkey() turns a
     *   rising edge into Escape without re-entering when held past close),
     *   Y / Guide -> F12, L3+R3 -> Esc. */
    uint8_t hk = 0;
    if (d0 & 0x10u)                hk |= XBOX_HK_START;
    if (d0 & 0x20u)                hk |= XBOX_HK_BACK;
    if ((lb && rt) || (rb && r3))  hk |= XBOX_HK_F9;
    if ((lt && rt) || (lt && r3))  hk |= XBOX_HK_F10;

    /* A trigger on its own is Option, but a trigger that is part of a reset
     * combo must not be: otherwise Option is held across the reboot (OS cold
     * start sees it and disables BASIC). Once a combo is seen, LT/RT stop
     * meaning Option until both are released, so letting go of the triggers
     * one at a time after the reboot does not press Option either. If one
     * trigger already pressed Option before the combo completed, dropping the
     * bit here releases F8 in the same service pass, before F9/F10 is posted.
     * X still gives Option. */
    if (hk & (XBOX_HK_F9 | XBOX_HK_F10)) sl->xbox_trig_latch = 1;
    else if (!lt && !rt)                 sl->xbox_trig_latch = 0;
    if ((d1 & 0x40u) || (!sl->xbox_trig_latch && (lt || rt)))
                                   hk |= XBOX_HK_OPTION;
    if (d1 & 0x20u)                hk |= XBOX_HK_F11;
    if (d1 & (0x80u | 0x04u))      hk |= XBOX_HK_F12;
    if (l3 && r3)                  hk |= XBOX_HK_ESC;

    if (st != sl->state || hk != sl->xbox_hk_live) {
        sl->state        = st;
        sl->xbox_hk_live = hk;
        s_dirty = 1;
    }
}

void usb_joystick_service(void)
{
    if (s_dirty) {
        s_dirty = 0;
        flush_fpga_ports();

        for (unsigned i = 0; i < USB_JOY_MAX_SLOTS; i++) {
            if (!s_slots[i].active) continue;
            uint8_t hk = s_slots[i].xbox_hk_live;
            uint8_t changed = (uint8_t)(hk ^ s_slots[i].xbox_hk_prev);
            if (!changed) continue;
            s_slots[i].xbox_hk_prev = hk;

            if (changed & XBOX_HK_START)  usb_keyboard_key_event(HID_KEY_F6,  (hk & XBOX_HK_START)  ? 1 : 0);
            if (changed & XBOX_HK_BACK)   usb_keyboard_key_event(HID_KEY_F7,  (hk & XBOX_HK_BACK)   ? 1 : 0);
            if (changed & XBOX_HK_OPTION) usb_keyboard_key_event(HID_KEY_F8,  (hk & XBOX_HK_OPTION) ? 1 : 0);
            if (changed & XBOX_HK_F9)     usb_keyboard_key_event(HID_KEY_F9,  (hk & XBOX_HK_F9)     ? 1 : 0);
            if (changed & XBOX_HK_F10)    usb_keyboard_key_event(HID_KEY_F10, (hk & XBOX_HK_F10)    ? 1 : 0);
            if (changed & XBOX_HK_F11)    usb_keyboard_key_event(HID_KEY_F11, (hk & XBOX_HK_F11)    ? 1 : 0);
            if (changed & XBOX_HK_F12)    usb_keyboard_key_event(HID_KEY_F12, (hk & XBOX_HK_F12)    ? 1 : 0);
            if (changed & XBOX_HK_ESC)    usb_keyboard_key_event(HID_KEY_ESC, (hk & XBOX_HK_ESC)    ? 1 : 0);
        }
    }

    joystick_menu_poll();
}

/* =========================================================================
 * Rotation & queries
 * ========================================================================= */
void usb_joystick_rotate(void)
{
    unsigned mod = rotation_modulus(count_active_slots());
    s_rotation = (s_rotation + 1u) % mod;
    flush_fpga_ports();
}

unsigned usb_joystick_count(void)
{
    return count_active_slots();
}

unsigned usb_joystick_rotation(void)
{
    return s_rotation;
}

unsigned usb_joystick_primary_port(void)
{
    unsigned active = count_active_slots();
    unsigned mod = rotation_modulus(active);
    return s_rotation % mod;
}

uint8_t usb_joystick_port_state(unsigned port)
{
    if (port >= USB_JOY_MAX_SLOTS) return USB_JOY_IDLE_FIELD;
    return s_port_state[port];
}

void usb_joystick_menu_state(int *x, int *y, int *fire, int *escape)
{
    int mx = 0, my = 0, mf = 0, me = 0;
    for (unsigned i = 0; i < USB_JOY_MAX_SLOTS; i++) {
        if (!s_slots[i].active) continue;
        uint8_t st = s_slots[i].state;
        if (st & SLOT_LEFT)   mx -= 1;
        if (st & SLOT_RIGHT)  mx += 1;
        if (st & SLOT_UP)     my -= 1;
        if (st & SLOT_DOWN)   my += 1;
        if (st & SLOT_FIRE)   mf = 1;
        if (st & SLOT_ESCAPE) me = 1;
    }
    if (mx < -1) mx = -1;
    if (mx >  1) mx =  1;
    if (my < -1) my = -1;
    if (my >  1) my =  1;
    if (x)      *x = mx;
    if (y)      *y = my;
    if (fire)   *fire = mf;
    if (escape) *escape = me;
}

/* =========================================================================
 * Physical DB9 + USB joystick menu navigation poller
 *
 * Called at ~10 ms cadence from usbin_service_step() so it keeps running
 * while menu_thread is blocked inside menu_input_wait().
 * ========================================================================= */
#define JOY_REPEAT_INITIAL_TICKS  35u  /* ~350 ms initial hold before repeat */
#define JOY_REPEAT_PERIOD_TICKS   10u  /* ~100 ms repeat rate                */

static int      s_menu_was_active;
static int      s_prev_x, s_prev_y, s_prev_fire, s_prev_escape;
static unsigned s_hold_ticks;

void joystick_menu_reset(void)
{
    s_menu_was_active = 0;
    s_prev_x = s_prev_y = s_prev_fire = s_prev_escape = 0;
    s_hold_ticks = 0;
}

static void sample_phys_port(uint8_t field, int *x, int *y, int *fire)
{
    field &= JOY_FIELD_MASK;
    /* Guard against an uninitialized 0x00 fake register or shorted port:
     * all four directions cannot physically be closed simultaneously. */
    if ((field & JOY_DIR_MASK) == 0u) return;

    int up    = !(field & (1u << USB_JOY_BIT_UP));
    int down  = !(field & (1u << USB_JOY_BIT_DOWN));
    int left  = !(field & (1u << USB_JOY_BIT_LEFT));
    int right = !(field & (1u << USB_JOY_BIT_RIGHT));
    int trig  = !(field & (1u << USB_JOY_BIT_FIRE));

    *x += right - left;
    *y += down - up;
    if (trig) *fire = 1;
}

static void sample_combined_menu(int *x, int *y, int *fire, int *escape)
{
    int cx = 0, cy = 0, cf = 0, ce = 0;

    usb_joystick_menu_state(&cx, &cy, &cf, &ce);

    /* Physical Atari joystick ports 0 and 1 (matches EclaireXL a800/joystick.c). */
    uint16_t p01 = fpga_joy_phys_read(0);
    sample_phys_port((uint8_t)((p01 >> JOY_A_SHIFT) & JOY_FIELD_MASK), &cx, &cy, &cf);
    sample_phys_port((uint8_t)((p01 >> JOY_B_SHIFT) & JOY_FIELD_MASK), &cx, &cy, &cf);

    if (cx < -1) cx = -1;
    if (cx >  1) cx =  1;
    if (cy < -1) cy = -1;
    if (cy >  1) cy =  1;

    *x = cx;
    *y = cy;
    *fire = cf;
    *escape = ce;
}

void joystick_menu_poll(void)
{
    if (!menu_is_active()) {
        s_menu_was_active = 0;
        s_hold_ticks = 0;
        return;
    }

    int x = 0, y = 0, fire = 0, esc = 0;
    sample_combined_menu(&x, &y, &fire, &esc);

    if (!s_menu_was_active) {
        /* Latch whatever was already held when the menu opened so entering
         * a menu with Fire/B held does not immediately trigger item 0. */
        s_menu_was_active = 1;
        s_prev_x = x;
        s_prev_y = y;
        s_prev_fire = fire;
        s_prev_escape = esc;
        s_hold_ticks = 0;
        return;
    }

    struct menu_input ev;
    ev.x = ev.y = ev.fire = ev.escape = ev.key = 0;

    /* Fire and Escape are strictly edge-triggered (never auto-repeat). */
    if (fire && !s_prev_fire) ev.fire = 1;
    if (esc  && !s_prev_escape) ev.escape = 1;

    /* Directions trigger immediately on edge and auto-repeat while held. */
    if (x != s_prev_x || y != s_prev_y) {
        if (x != 0 && x != s_prev_x) ev.x = x;
        if (y != 0 && y != s_prev_y) ev.y = y;
        s_hold_ticks = 0;
    } else if (x != 0 || y != 0) {
        s_hold_ticks++;
        if (s_hold_ticks >= JOY_REPEAT_INITIAL_TICKS) {
            unsigned over = s_hold_ticks - JOY_REPEAT_INITIAL_TICKS;
            if ((over % JOY_REPEAT_PERIOD_TICKS) == 0u) {
                ev.x = x;
                ev.y = y;
            }
        }
    } else {
        s_hold_ticks = 0;
    }

    s_prev_x = x;
    s_prev_y = y;
    s_prev_fire = fire;
    s_prev_escape = esc;

    if (ev.x || ev.y || ev.fire || ev.escape) {
        menu_input_post(&ev);
    }
}
