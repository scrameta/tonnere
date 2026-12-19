/*
 * ux_host_hid_joystick.h — USBX HID client for USB joysticks, gamepads, and
 * 2600-daptor / 5200-daptor adapters.
 *
 * STM32 target only (depends on ST USBX). Feeds decoded raw HID input reports
 * into the portable usb_joystick module.
 */
#ifndef TONNEREXL_UX_HOST_HID_JOYSTICK_H
#define TONNEREXL_UX_HOST_HID_JOYSTICK_H

#include "ux_api.h"
#include "ux_host_class_hid.h"

#ifdef __cplusplus
extern "C" {
#endif

extern UCHAR ux_host_class_hid_client_joystick_name[];

UINT ux_host_hid_joystick_entry(UX_HOST_CLASS_HID_CLIENT_COMMAND *command);

#ifdef __cplusplus
}
#endif
#endif /* TONNEREXL_UX_HOST_HID_JOYSTICK_H */
