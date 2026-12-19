/*
 * ux_host_hid_joystick.c — USBX HID client for joysticks, gamepads, and
 * 2600-daptor / 5200-daptor adapters.
 *
 * Uses USBX's parsed UX_HOST_CLASS_HID_REPORT / UX_HOST_CLASS_HID_FIELD list
 * on activation to populate a portable struct usb_joy_layout, then registers
 * a zero-allocation UX_HOST_CLASS_HID_REPORT_RAW callback.
 *
 * Supports up to USB_JOY_MAX_SLOTS simultaneous HID joysticks on a USB hub:
 * each instance is matched by its unique interrupt-IN report buffer pointer
 * rather than relying on the shared hid_client->local_instance field.
 */
#define UX_SOURCE_CODE

#include "ux_host_hid_joystick.h"
#include "ux_host_stack.h"
#include "usb_joystick.h"
#include "logger.h"

#include <string.h>

/* Generic Desktop usages (USBX header has a space typo in GAME PAD, so define locally). */
#define HID_GD_PAGE        0x01u
#define HID_BTN_PAGE       0x09u
#define HID_GD_JOYSTICK    0x04u
#define HID_GD_GAMEPAD     0x05u
#define HID_GD_MULTIAXIS   0x08u
#define HID_GD_X           0x30u
#define HID_GD_Y           0x31u
#define HID_GD_HAT_SWITCH  0x39u
#define HID_GD_DPAD_UP     0x90u
#define HID_GD_DPAD_DOWN   0x91u
#define HID_GD_DPAD_RIGHT  0x92u
#define HID_GD_DPAD_LEFT   0x93u

UCHAR ux_host_class_hid_client_joystick_name[] = "ux_host_class_hid_client_joystick";

struct ux_hid_joy_inst {
    uint8_t            used;
    int                slot;
    UX_HOST_CLASS_HID *hid;
    VOID              *report_buf;
};

static struct ux_hid_joy_inst s_inst[USB_JOY_MAX_SLOTS];

/* Extract portable usb_joy_layout from a USBX parsed input report. */
static int build_layout_from_report(UX_HOST_CLASS_HID_REPORT *rep,
                                    struct usb_joy_layout *out)
{
    memset(out, 0, sizeof(*out));
    if (!rep) return 0;

    out->report_id = (uint8_t)(rep->ux_host_class_hid_report_id & 0xFFu);

    for (UX_HOST_CLASS_HID_FIELD *f = rep->ux_host_class_hid_report_field;
         f != UX_NULL;
         f = f->ux_host_class_hid_field_next_field) {

        /* Skip constant / padding / non-variable array fields. */
        if (f->ux_host_class_hid_field_value & UX_HOST_CLASS_HID_ITEM_CONSTANT) continue;
        if (!(f->ux_host_class_hid_field_value & UX_HOST_CLASS_HID_ITEM_VARIABLE)) continue;
        if (f->ux_host_class_hid_field_report_size == 0 ||
            f->ux_host_class_hid_field_report_size > 16u) continue;
        if (f->ux_host_class_hid_field_usages == UX_NULL ||
            f->ux_host_class_hid_field_number_usage == 0) continue;

        ULONG count = f->ux_host_class_hid_field_report_count;
        ULONG nusage = f->ux_host_class_hid_field_number_usage;
        ULONG bit_size = f->ux_host_class_hid_field_report_size;
        ULONG base_bit = f->ux_host_class_hid_field_report_offset;

        for (ULONG i = 0; i < count; i++) {
            ULONG full = (i < nusage)
                         ? f->ux_host_class_hid_field_usages[i]
                         : f->ux_host_class_hid_field_usages[nusage - 1u];
            ULONG page  = (full >> 16) & 0xFFFFu;
            ULONG usage = full & 0xFFFFu;
            uint16_t bit_pos = (uint16_t)(base_bit + i * bit_size);

            if (page == HID_GD_PAGE) {
                if (usage == HID_GD_X && !out->x_axis.present) {
                    out->x_axis.present     = 1;
                    out->x_axis.bit_offset  = bit_pos;
                    out->x_axis.bit_size    = (uint8_t)bit_size;
                    out->x_axis.logical_min = (int32_t)f->ux_host_class_hid_field_logical_min;
                    out->x_axis.logical_max = (int32_t)f->ux_host_class_hid_field_logical_max;
                } else if (usage == HID_GD_Y && !out->y_axis.present) {
                    out->y_axis.present     = 1;
                    out->y_axis.bit_offset  = bit_pos;
                    out->y_axis.bit_size    = (uint8_t)bit_size;
                    out->y_axis.logical_min = (int32_t)f->ux_host_class_hid_field_logical_min;
                    out->y_axis.logical_max = (int32_t)f->ux_host_class_hid_field_logical_max;
                } else if (usage == HID_GD_HAT_SWITCH && !out->hat.present) {
                    out->hat.present     = 1;
                    out->hat.bit_offset  = bit_pos;
                    out->hat.bit_size    = (uint8_t)bit_size;
                    out->hat.logical_min = (int32_t)f->ux_host_class_hid_field_logical_min;
                    out->hat.logical_max = (int32_t)f->ux_host_class_hid_field_logical_max;
                } else if (usage == HID_GD_DPAD_UP && !out->dpad[0].present) {
                    out->dpad[0].present    = 1;
                    out->dpad[0].bit_offset = bit_pos;
                } else if (usage == HID_GD_DPAD_DOWN && !out->dpad[1].present) {
                    out->dpad[1].present    = 1;
                    out->dpad[1].bit_offset = bit_pos;
                } else if (usage == HID_GD_DPAD_LEFT && !out->dpad[2].present) {
                    out->dpad[2].present    = 1;
                    out->dpad[2].bit_offset = bit_pos;
                } else if (usage == HID_GD_DPAD_RIGHT && !out->dpad[3].present) {
                    out->dpad[3].present    = 1;
                    out->dpad[3].bit_offset = bit_pos;
                }
            } else if (page == HID_BTN_PAGE) {
                if (usage >= 1u && usage <= USB_JOY_MAX_BUTTONS) {
                    unsigned idx = (unsigned)(usage - 1u);
                    if (!out->buttons[idx].present) {
                        out->buttons[idx].present    = 1;
                        out->buttons[idx].bit_offset = bit_pos;
                        if ((uint8_t)usage > out->button_count) {
                            out->button_count = (uint8_t)usage;
                        }
                    }
                }
            }
        }
    }

    return ((out->x_axis.present && out->y_axis.present) ||
            out->hat.present ||
            out->dpad[0].present ||
            out->button_count > 0) ? 1 : 0;
}

/* Raw HID report callback — runs in USBX HCD completion (ISR) context.
 * Must remain strictly ISR-safe (no mutexes, no logging, no FSMC writes). */
static VOID hid_joystick_report_cb(UX_HOST_CLASS_HID_REPORT_CALLBACK *cb)
{
    if (!cb || cb->ux_host_class_hid_report_callback_status != UX_SUCCESS) return;
    if (!cb->ux_host_class_hid_report_callback_buffer ||
        cb->ux_host_class_hid_report_callback_actual_length == 0) return;

    VOID *buf = cb->ux_host_class_hid_report_callback_buffer;
    for (unsigned i = 0; i < USB_JOY_MAX_SLOTS; i++) {
        if (s_inst[i].used && s_inst[i].report_buf == buf) {
            usb_joystick_hid_report(
                s_inst[i].slot,
                (const uint8_t *)buf,
                (size_t)cb->ux_host_class_hid_report_callback_actual_length);
            return;
        }
    }
}

static UINT hid_joystick_activate(UX_HOST_CLASS_HID_CLIENT_COMMAND *command)
{
    UX_HOST_CLASS_HID        *hid = command->ux_host_class_hid_client_command_instance;
    UX_HOST_CLASS_HID_CLIENT *hid_client = hid->ux_host_class_hid_client;
    UX_HOST_CLASS_HID_REPORT *head_rep = hid->ux_host_class_hid_parser.ux_host_class_hid_parser_input_report;
    struct usb_joy_layout     layout;
    int                       found_layout = 0;

    if (!head_rep || !hid->ux_host_class_hid_interrupt_endpoint) {
        return UX_HOST_CLASS_HID_REPORT_ERROR;
    }

    /* Walk parsed input reports to pick the first usable joystick layout. */
    for (UX_HOST_CLASS_HID_REPORT *r = head_rep;
         r != UX_NULL;
         r = r->ux_host_class_hid_report_next_report) {
        if (build_layout_from_report(r, &layout)) {
            found_layout = 1;
            break;
        }
    }
    if (!found_layout) {
        log_printf("USB HID joy: no usable axes/hat/buttons in descriptor\r\n");
        return UX_NO_CLASS_MATCH;
    }

    /* Find a free instance slot. */
    struct ux_hid_joy_inst *inst = UX_NULL;
    for (unsigned i = 0; i < USB_JOY_MAX_SLOTS; i++) {
        if (!s_inst[i].used) {
            inst = &s_inst[i];
            break;
        }
    }
    if (inst == UX_NULL) {
        return UX_MEMORY_INSUFFICIENT;
    }

    uint16_t vid = (uint16_t)hid->ux_host_class_hid_device->ux_device_descriptor.idVendor;
    uint16_t pid = (uint16_t)hid->ux_host_class_hid_device->ux_device_descriptor.idProduct;
    int slot = usb_joystick_attach(vid, pid, &layout);
    if (slot < 0) {
        return UX_MEMORY_INSUFFICIENT;
    }

    /* Set idle rate to 0 (report on change). Ignore STALL — optional per HID spec. */
    UINT status = _ux_host_class_hid_idle_set(hid, 0, (USHORT)head_rep->ux_host_class_hid_report_id);
    if (status == UX_TRANSFER_STALLED) {
        status = UX_SUCCESS;
    }

    if (status == UX_SUCCESS) {
        UX_HOST_CLASS_HID_REPORT_CALLBACK cb;
        memset(&cb, 0, sizeof(cb));
        /* USBX always dispatches incoming interrupt packets via the head input report. */
        cb.ux_host_class_hid_report_callback_id       = head_rep->ux_host_class_hid_report_id;
        cb.ux_host_class_hid_report_callback_function = hid_joystick_report_cb;
        cb.ux_host_class_hid_report_callback_buffer   = UX_NULL;
        cb.ux_host_class_hid_report_callback_flags    = UX_HOST_CLASS_HID_REPORT_RAW;
        cb.ux_host_class_hid_report_callback_length   = 0;

        status = _ux_host_class_hid_report_callback_register(hid, &cb);
    }

    if (status == UX_SUCCESS) {
        inst->hid        = hid;
        inst->slot       = slot;
        inst->report_buf = hid->ux_host_class_hid_interrupt_endpoint->ux_endpoint_transfer_request.ux_transfer_request_data_pointer;
        inst->used       = 1;

        status = _ux_host_class_hid_periodic_report_start(hid);
        if (status == UX_SUCCESS) {
            if (_ux_system_host->ux_system_host_change_function != UX_NULL) {
                _ux_system_host->ux_system_host_change_function(
                    UX_HID_CLIENT_INSERTION,
                    hid->ux_host_class_hid_class,
                    (VOID *)hid_client);
            }
            return UX_SUCCESS;
        }
        inst->used       = 0;
        inst->hid        = UX_NULL;
        inst->report_buf = UX_NULL;
    }

    usb_joystick_detach(slot);
    return status;
}

static UINT hid_joystick_deactivate(UX_HOST_CLASS_HID_CLIENT_COMMAND *command)
{
    UX_HOST_CLASS_HID        *hid = command->ux_host_class_hid_client_command_instance;
    UX_HOST_CLASS_HID_CLIENT *hid_client = hid->ux_host_class_hid_client;

    UINT status = _ux_host_class_hid_periodic_report_stop(hid);

    for (unsigned i = 0; i < USB_JOY_MAX_SLOTS; i++) {
        if (s_inst[i].used && s_inst[i].hid == hid) {
            int slot = s_inst[i].slot;
            s_inst[i].used       = 0;
            s_inst[i].hid        = UX_NULL;
            s_inst[i].report_buf = UX_NULL;
            usb_joystick_detach(slot);
            break;
        }
    }

    if (_ux_system_host->ux_system_host_change_function != UX_NULL) {
        _ux_system_host->ux_system_host_change_function(
            UX_HID_CLIENT_REMOVAL,
            hid->ux_host_class_hid_class,
            (VOID *)hid_client);
    }

    return status;
}

UINT ux_host_hid_joystick_entry(UX_HOST_CLASS_HID_CLIENT_COMMAND *command)
{
    switch (command->ux_host_class_hid_client_command_request) {
    case UX_HOST_CLASS_COMMAND_QUERY:
        if (command->ux_host_class_hid_client_command_page == HID_GD_PAGE &&
            (command->ux_host_class_hid_client_command_usage == HID_GD_JOYSTICK ||
             command->ux_host_class_hid_client_command_usage == HID_GD_GAMEPAD ||
             command->ux_host_class_hid_client_command_usage == HID_GD_MULTIAXIS)) {
            return UX_SUCCESS;
        }
        return UX_NO_CLASS_MATCH;

    case UX_HOST_CLASS_COMMAND_ACTIVATE:
        return hid_joystick_activate(command);

    case UX_HOST_CLASS_COMMAND_DEACTIVATE:
        return hid_joystick_deactivate(command);

    case UX_HOST_CLASS_COMMAND_DESTROY:
        return UX_SUCCESS;

    default:
        return UX_ERROR;
    }
}
