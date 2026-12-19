/*
 * ux_host_xbox360.c — lightweight USBX host class for wired Xbox 360 / XInput
 * gamepads (bInterfaceClass=0xFF, bInterfaceSubClass=0x5D, bInterfaceProtocol=0x01).
 *
 * Opens the gamepad's Interrupt IN endpoint, starts continuous polling, sets
 * the player ring LED via Interrupt OUT (if present, best-effort), and forwards
 * incoming 20-byte input packets to usb_joystick_xbox360_report().
 */
#define UX_SOURCE_CODE

#include "ux_host_xbox360.h"
#include "ux_host_stack.h"
#include "usb_joystick.h"
#include "logger.h"

#include <string.h>

#define XBOX360_IFACE_CLASS     0xFFu
#define XBOX360_IFACE_SUBCLASS  0x5Du
#define XBOX360_IFACE_PROTOCOL  0x01u

UCHAR ux_host_class_xbox360_name[] = "ux_host_class_xbox360";

typedef struct UX_HOST_CLASS_XBOX360_STRUCT {
    struct UX_HOST_CLASS_XBOX360_STRUCT *next_instance;
    UX_HOST_CLASS  *host_class;
    UX_DEVICE      *device;
    UX_INTERFACE   *interface;
    UX_ENDPOINT    *ep_in;
    UX_ENDPOINT    *ep_out;
    ULONG           state;
    int             slot;
} UX_HOST_CLASS_XBOX360;

/* Interrupt IN transfer completion — runs in USBX HCD ISR context!
 * Must stay strictly ISR-safe: decode into usb_joystick and resubmit transfer. */
static VOID xbox360_in_completed(UX_TRANSFER *transfer_request)
{
    UX_HOST_CLASS_XBOX360 *x = (UX_HOST_CLASS_XBOX360 *)transfer_request->ux_transfer_request_class_instance;
    if (!x) return;

    if (x->state == UX_HOST_CLASS_INSTANCE_SHUTDOWN ||
        transfer_request->ux_transfer_request_completion_code == UX_TRANSFER_STATUS_ABORT) {
        return;
    }

    if (transfer_request->ux_transfer_request_completion_code == UX_SUCCESS &&
        transfer_request->ux_transfer_request_data_pointer != UX_NULL &&
        transfer_request->ux_transfer_request_actual_length > 0) {
        usb_joystick_xbox360_report(
            x->slot,
            (const uint8_t *)transfer_request->ux_transfer_request_data_pointer,
            (size_t)transfer_request->ux_transfer_request_actual_length);
    }

    /* Resubmit interrupt IN transfer for continuous polling. */
    _ux_host_stack_transfer_request(transfer_request);
}

static UINT xbox360_configure(UX_HOST_CLASS_XBOX360 *x)
{
    if (x->device->ux_device_state == UX_DEVICE_CONFIGURED) {
        return UX_SUCCESS;
    }

    UINT iface_num = x->interface->ux_interface_descriptor.bInterfaceNumber;
    UX_CONFIGURATION *configuration = UX_NULL;
    UINT status = _ux_host_stack_device_configuration_get(x->device, 0, &configuration);
    if (status != UX_SUCCESS) return status;

    status = _ux_host_stack_device_configuration_select(configuration);
    if (status != UX_SUCCESS) return status;

    status = _ux_host_stack_configuration_interface_get(configuration, iface_num, 0, &x->interface);
    return status;
}

static void xbox360_set_led(UX_HOST_CLASS_XBOX360 *x)
{
    if (!x->ep_out) return;

    UCHAR *buf = _ux_utility_memory_allocate(UX_SAFE_ALIGN, UX_CACHE_SAFE_MEMORY, 4);
    if (!buf) return;

    /* 0x06..0x09 = solid LED 1..4 on Xbox 360 ring. */
    buf[0] = 0x01u;
    buf[1] = 0x03u;
    buf[2] = (UCHAR)(0x06u + ((unsigned)x->slot & 3u));

    UX_TRANSFER *tr = &x->ep_out->ux_endpoint_transfer_request;
    tr->ux_transfer_request_data_pointer        = buf;
    tr->ux_transfer_request_requested_length    = 3;
    tr->ux_transfer_request_actual_length       = 0;
    tr->ux_transfer_request_type                = UX_REQUEST_OUT;
    tr->ux_transfer_request_completion_function = UX_NULL;
    tr->ux_transfer_request_timeout_value       = UX_MS_TO_TICK(200);

    (void)_ux_host_stack_transfer_request(tr);
    _ux_utility_memory_free(buf);
}

static UINT xbox360_activate(UX_HOST_CLASS_COMMAND *command)
{
    UX_INTERFACE *interface = (UX_INTERFACE *)command->ux_host_class_command_container;
    UX_HOST_CLASS_XBOX360 *x = _ux_utility_memory_allocate(
        UX_NO_ALIGN, UX_REGULAR_MEMORY, sizeof(UX_HOST_CLASS_XBOX360));
    if (x == UX_NULL) return UX_MEMORY_INSUFFICIENT;

    x->host_class = command->ux_host_class_command_class_ptr;
    x->interface  = interface;
    x->device     = interface->ux_interface_configuration->ux_configuration_device;
    x->slot       = -1;
    x->state      = UX_HOST_CLASS_INSTANCE_MOUNTING;

    interface->ux_interface_class_instance = (VOID *)x;
    _ux_host_stack_class_instance_create(x->host_class, (VOID *)x);

    UINT status = xbox360_configure(x);
    if (status == UX_SUCCESS) {
        /* Locate Interrupt IN (required) and Interrupt OUT (optional, for LED). */
        UX_ENDPOINT *ep = x->interface->ux_interface_first_endpoint;
        while (ep != UX_NULL) {
            ULONG type = ep->ux_endpoint_descriptor.bmAttributes & UX_MASK_ENDPOINT_TYPE;
            ULONG dir  = ep->ux_endpoint_descriptor.bEndpointAddress & UX_ENDPOINT_DIRECTION;
            if (type == UX_INTERRUPT_ENDPOINT) {
                if (dir == UX_ENDPOINT_IN && x->ep_in == UX_NULL) {
                    x->ep_in = ep;
                } else if (dir == UX_ENDPOINT_OUT && x->ep_out == UX_NULL) {
                    x->ep_out = ep;
                }
            }
            ep = ep->ux_endpoint_next_endpoint;
        }
        if (x->ep_in == UX_NULL) {
            status = UX_ENDPOINT_HANDLE_UNKNOWN;
        }
    }

    if (status == UX_SUCCESS) {
        uint16_t vid = (uint16_t)x->device->ux_device_descriptor.idVendor;
        uint16_t pid = (uint16_t)x->device->ux_device_descriptor.idProduct;
        x->slot = usb_joystick_attach_xbox360(vid, pid);
        if (x->slot < 0) {
            status = UX_MEMORY_INSUFFICIENT;
        }
    }

    if (status == UX_SUCCESS) {
        UX_TRANSFER *tr = &x->ep_in->ux_endpoint_transfer_request;
        ULONG pkt_len = x->ep_in->ux_endpoint_descriptor.wMaxPacketSize;
        if (pkt_len < 20u) pkt_len = 20u;
        if (pkt_len > 64u) pkt_len = 64u;

        tr->ux_transfer_request_data_pointer =
            _ux_utility_memory_allocate(UX_SAFE_ALIGN, UX_CACHE_SAFE_MEMORY, pkt_len);
        if (tr->ux_transfer_request_data_pointer == UX_NULL) {
            status = UX_MEMORY_INSUFFICIENT;
        } else {
            tr->ux_transfer_request_requested_length    = pkt_len;
            tr->ux_transfer_request_actual_length       = 0;
            tr->ux_transfer_request_type                = UX_REQUEST_IN;
            tr->ux_transfer_request_class_instance      = (VOID *)x;
            tr->ux_transfer_request_completion_function = xbox360_in_completed;
            tr->ux_transfer_request_timeout_value       = UX_WAIT_FOREVER;

            x->state = UX_HOST_CLASS_INSTANCE_LIVE;
            xbox360_set_led(x);
            status = _ux_host_stack_transfer_request(tr);
            if (status == UX_SUCCESS) {
                if (_ux_system_host->ux_system_host_change_function != UX_NULL) {
                    _ux_system_host->ux_system_host_change_function(
                        UX_DEVICE_INSERTION, x->host_class, (VOID *)x);
                }
                return UX_SUCCESS;
            }
            _ux_utility_memory_free(tr->ux_transfer_request_data_pointer);
            tr->ux_transfer_request_data_pointer = UX_NULL;
        }
    }

    if (x->slot >= 0) {
        usb_joystick_detach(x->slot);
    }
    _ux_host_stack_class_instance_destroy(x->host_class, (VOID *)x);
    interface->ux_interface_class_instance = UX_NULL;
    _ux_utility_memory_free(x);
    return status;
}

static UINT xbox360_deactivate(UX_HOST_CLASS_COMMAND *command)
{
    UX_HOST_CLASS_XBOX360 *x = (UX_HOST_CLASS_XBOX360 *)command->ux_host_class_command_instance;
    if (!x) return UX_SUCCESS;

    x->state = UX_HOST_CLASS_INSTANCE_SHUTDOWN;

    if (x->ep_in != UX_NULL) {
        _ux_host_stack_endpoint_transfer_abort(x->ep_in);
        UX_TRANSFER *tr = &x->ep_in->ux_endpoint_transfer_request;
        if (tr->ux_transfer_request_data_pointer != UX_NULL) {
            _ux_utility_memory_free(tr->ux_transfer_request_data_pointer);
            tr->ux_transfer_request_data_pointer = UX_NULL;
        }
    }

    if (x->slot >= 0) {
        usb_joystick_detach(x->slot);
        x->slot = -1;
    }

    _ux_host_thread_schedule_other(UX_THREAD_PRIORITY_ENUM);
    _ux_host_stack_class_instance_destroy(x->host_class, (VOID *)x);

    if (_ux_system_host->ux_system_host_change_function != UX_NULL) {
        _ux_system_host->ux_system_host_change_function(
            UX_DEVICE_REMOVAL, x->host_class, (VOID *)x);
    }

    _ux_utility_memory_free(x);
    return UX_SUCCESS;
}

UINT ux_host_xbox360_entry(UX_HOST_CLASS_COMMAND *command)
{
    switch (command->ux_host_class_command_request) {
    case UX_HOST_CLASS_COMMAND_QUERY:
        if (command->ux_host_class_command_usage    == UX_HOST_CLASS_COMMAND_USAGE_CSP &&
            command->ux_host_class_command_class    == XBOX360_IFACE_CLASS &&
            command->ux_host_class_command_subclass == XBOX360_IFACE_SUBCLASS &&
            command->ux_host_class_command_protocol == XBOX360_IFACE_PROTOCOL) {
            return UX_SUCCESS;
        }
        return UX_NO_CLASS_MATCH;

    case UX_HOST_CLASS_COMMAND_ACTIVATE:
        return xbox360_activate(command);

    case UX_HOST_CLASS_COMMAND_DEACTIVATE:
        return xbox360_deactivate(command);

    case UX_HOST_CLASS_COMMAND_DESTROY:
        return UX_SUCCESS;

    default:
        return UX_FUNCTION_NOT_SUPPORTED;
    }
}
