/*
 * usb_joystick.h — portable USB joystick / gamepad / 2600-daptor / Xbox 360
 * decoding, Atari port mapping + rotation, and physical/USB joystick menu
 * input polling.
 *
 * Zero USBX dependency: unit-tested directly on Linux against the fake FPGA
 * bus, and fed by the STM32 USBX HID joystick client and Xbox 360 host class
 * on hardware.
 */
#ifndef TONNEREXL_USB_JOYSTICK_H
#define TONNEREXL_USB_JOYSTICK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define USB_JOY_MAX_SLOTS    4u
#define USB_JOY_MAX_BUTTONS 16u

/* Atari 5-bit joystick register bit layout (active LOW in REG_JOY01 / REG_JOY23
 * and REG_JOY01_PHYS / REG_JOY23_PHYS: 0 = pressed, 1 = released, idle = 0x1F). */
#define USB_JOY_BIT_UP       0u
#define USB_JOY_BIT_DOWN     1u
#define USB_JOY_BIT_LEFT     2u
#define USB_JOY_BIT_RIGHT    3u
#define USB_JOY_BIT_FIRE     4u
#define USB_JOY_IDLE_FIELD   0x1Fu

/* Known USB VID/PIDs for special handling. */
#define USB_VID_MICROCHIP    0x04D8u
#define USB_PID_2600DAPTOR   0xF947u
#define USB_PID_2600DAPTOR2  0xFA1Eu
#define USB_PID_2600DAPTORD9 0xFA4Cu
#define USB_PID_5200DAPTOR   0xF6ECu

#define USB_VID_MICROSOFT    0x045Eu
#define USB_PID_XBOX360      0x028Eu

/* Decoded axis or hat field within a raw HID Input report payload
 * (bit offsets are relative to the start of the payload AFTER any Report ID byte). */
struct usb_joy_axis {
    uint8_t  present;
    uint16_t bit_offset;
    uint8_t  bit_size;       /* 1..16 bits */
    int32_t  logical_min;
    int32_t  logical_max;
};

struct usb_joy_btn {
    uint8_t  present;
    uint16_t bit_offset;
};

/* Layout describing how to decode a HID joystick/gamepad input report. */
struct usb_joy_layout {
    uint8_t report_id;       /* 0 = no report ID byte; non-zero = match buf[0] */
    uint8_t is_xbox360;      /* 1 = wired Xbox 360 20-byte XInput packet       */
    uint8_t is_daptor;       /* 1 = 2600-daptor / 5200-daptor                  */
    struct usb_joy_axis x_axis;
    struct usb_joy_axis y_axis;
    struct usb_joy_axis hat;
    struct usb_joy_btn  dpad[4]; /* 0=Up, 1=Down, 2=Left, 3=Right (usages 0x90..0x93) */
    struct usb_joy_btn  buttons[USB_JOY_MAX_BUTTONS];
    uint8_t button_count;
};

/* Lifecycle. */
void usb_joystick_init(void);

/* Parse a raw USB HID report descriptor into `out`.
 * Returns 1 if a usable Joystick/Gamepad/Multi-axis input layout was found, 0 otherwise. */
int usb_joy_parse_hid_descriptor(const uint8_t *desc, size_t len,
                                 struct usb_joy_layout *out);

/* Attach/detach controllers. Attach returns slot index 0..3, or -1 if full. */
int  usb_joystick_attach(uint16_t vid, uint16_t pid,
                         const struct usb_joy_layout *layout);
int  usb_joystick_attach_xbox360(uint16_t vid, uint16_t pid);
void usb_joystick_detach(int slot);

/* Feed an incoming raw report for a connected slot.
 * 100% ISR-safe (no RTOS mutexes, no FSMC/FPGA writes, no logging): updates
 * internal slot state and marks dirty for usb_joystick_service(). */
void usb_joystick_hid_report(int slot, const uint8_t *buf, size_t len);
void usb_joystick_xbox360_report(int slot, const uint8_t *buf, size_t len);

/* Thread-context service step (call from usbin_service_step()): flushes any
 * dirty USB joystick port state to REG_JOY01/REG_JOY23, dispatches edge-
 * triggered Xbox 360 console/menu hotkeys, and runs joystick_menu_poll(). */
void usb_joystick_service(void);

/* Rotation & inspection (for F11 "Rotate USB joysticks"). */
void     usb_joystick_rotate(void);
unsigned usb_joystick_count(void);
unsigned usb_joystick_rotation(void);
/* Effective Atari port (0..3) that the first connected USB stick maps to, or 0. */
unsigned usb_joystick_primary_port(void);
/* Active-low 5-bit injected state currently sent to Atari port 0..3. */
uint8_t  usb_joystick_port_state(unsigned port);

/* Combined USB joystick snapshot for menu navigation (active HIGH: x/y in -1..+1,
 * fire/escape in 0..1). */
void usb_joystick_menu_state(int *x, int *y, int *fire, int *escape);

/* Periodic menu-input poller combining physical DB9 ports 0+1 (REG_JOY01_PHYS)
 * and connected USB joysticks/gamepads. Call at ~10 ms cadence (e.g. from
 * usbin_service_step()); posts debounced + auto-repeating struct menu_input
 * events only while menu_is_active(). */
void joystick_menu_poll(void);
void joystick_menu_reset(void);

#ifdef __cplusplus
}
#endif
#endif /* TONNEREXL_USB_JOYSTICK_H */
