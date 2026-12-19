/*
 * ux_host_xbox360.h — USBX host class driver for wired Xbox 360 / XInput
 * controllers (USB interface class 0xFF, subclass 0x5D, protocol 0x01).
 *
 * STM32 target only (depends on ST USBX). Feeds 20-byte XInput reports into
 * usb_joystick_xbox360_report().
 */
#ifndef TONNEREXL_UX_HOST_XBOX360_H
#define TONNEREXL_UX_HOST_XBOX360_H

#include "ux_api.h"

#ifdef __cplusplus
extern "C" {
#endif

extern UCHAR ux_host_class_xbox360_name[];

UINT ux_host_xbox360_entry(UX_HOST_CLASS_COMMAND *command);

#ifdef __cplusplus
}
#endif
#endif /* TONNEREXL_UX_HOST_XBOX360_H */
