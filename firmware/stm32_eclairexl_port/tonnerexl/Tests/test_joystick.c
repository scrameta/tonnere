/*
 * test_joystick.c — unit tests for usb_joystick:
 *   - HID report descriptor parser (8-bit unsigned, 12-bit/16-bit signed
 *     2600-daptor style, Report ID + 4-bit Hat Switch + padding, explicit D-pad,
 *     non-joystick rejection)
 *   - Generic HID joystick & gamepad report decoding -> active-low FPGA JOY01/23
 *   - 2600-daptor report decoding
 *   - Xbox 360 wired 20-byte XInput decoding (D-pad, left stick, A/LB/RB Fire,
 *     Start/Back/X -> F6/F7/F8 console keys, B -> F11/Escape, detach cleanup)
 *   - Rotate USB joysticks (1 stick P1<->P2, 2 sticks swap, 3 sticks P1->P2->P3)
 *   - Physical DB9 + USB joystick menu navigation, initial-hold latch,
 *     0x0000 uninitialized-port guard, and auto-repeat.
 */
#include "usb_joystick.h"
#include "usb_keyboard.h"
#include "app_threads.h"
#include "fpga_bus.h"
#include "fpga_bus_fake.h"
#include "menu_input.h"
#include "test_harness.h"

#include <string.h>

static uint8_t reg_joy_a(enum fpga_reg_index idx)
{
    return (uint8_t)((fake_fpga_get_reg(idx) >> JOY_A_SHIFT) & JOY_FIELD_MASK);
}

static uint8_t reg_joy_b(enum fpga_reg_index idx)
{
    return (uint8_t)((fake_fpga_get_reg(idx) >> JOY_B_SHIFT) & JOY_FIELD_MASK);
}

/* 1. Simple 8-bit unsigned X/Y (0..255) + 4 buttons joystick descriptor. */
static const uint8_t k_desc_simple_joy[] = {
    0x05, 0x01,       /* Usage Page (Generic Desktop) */
    0x09, 0x04,       /* Usage (Joystick) */
    0xA1, 0x01,       /* Collection (Application) */
    0x09, 0x30,       /*   Usage (X) */
    0x09, 0x31,       /*   Usage (Y) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x26, 0xFF, 0x00, /*   Logical Maximum (255) */
    0x75, 0x08,       /*   Report Size (8) */
    0x95, 0x02,       /*   Report Count (2) */
    0x81, 0x02,       /*   Input (Data, Var, Abs) */
    0x05, 0x09,       /*   Usage Page (Button) */
    0x19, 0x01,       /*   Usage Minimum (1) */
    0x29, 0x04,       /*   Usage Maximum (4) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x25, 0x01,       /*   Logical Maximum (1) */
    0x75, 0x01,       /*   Report Size (1) */
    0x95, 0x04,       /*   Report Count (4) */
    0x81, 0x02,       /*   Input (Data, Var, Abs) */
    0x75, 0x04,       /*   Report Size (4) */
    0x95, 0x01,       /*   Report Count (1) */
    0x81, 0x03,       /*   Input (Const, Var, Abs) — padding */
    0xC0              /* End Collection */
};

/* 2. Modern gamepad with Report ID 1, 4-bit Hat Switch (0..7), 4-bit padding,
 *    8-bit signed X/Y (-127..127), and 8 buttons. */
static const uint8_t k_desc_gamepad_rid_hat[] = {
    0x05, 0x01,       /* Usage Page (Generic Desktop) */
    0x09, 0x05,       /* Usage (Gamepad) */
    0xA1, 0x01,       /* Collection (Application) */
    0x85, 0x01,       /*   Report ID (1) */
    0x09, 0x39,       /*   Usage (Hat Switch) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x25, 0x07,       /*   Logical Maximum (7) */
    0x75, 0x04,       /*   Report Size (4) */
    0x95, 0x01,       /*   Report Count (1) */
    0x81, 0x42,       /*   Input (Data, Var, Abs, Null) */
    0x75, 0x04,       /*   Report Size (4) */
    0x95, 0x01,       /*   Report Count (1) */
    0x81, 0x01,       /*   Input (Const) — 4-bit pad */
    0x09, 0x30,       /*   Usage (X) */
    0x09, 0x31,       /*   Usage (Y) */
    0x15, 0x81,       /*   Logical Minimum (-127) */
    0x25, 0x7F,       /*   Logical Maximum (127) */
    0x75, 0x08,       /*   Report Size (8) */
    0x95, 0x02,       /*   Report Count (2) */
    0x81, 0x02,       /*   Input (Data, Var, Abs) */
    0x05, 0x09,       /*   Usage Page (Button) */
    0x19, 0x01,       /*   Usage Minimum (1) */
    0x29, 0x08,       /*   Usage Maximum (8) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x25, 0x01,       /*   Logical Maximum (1) */
    0x75, 0x01,       /*   Report Size (1) */
    0x95, 0x08,       /*   Report Count (8) */
    0x81, 0x02,       /*   Input (Data, Var, Abs) */
    0xC0              /* End Collection */
};

/* 3. 2600-daptor-style descriptor: 12-bit packed unsigned axes (0..4095) + 4 buttons. */
static const uint8_t k_desc_2600daptor[] = {
    0x05, 0x01,       /* Usage Page (Generic Desktop) */
    0x09, 0x04,       /* Usage (Joystick) */
    0xA1, 0x01,       /* Collection (Application) */
    0x09, 0x30,       /*   Usage (X) */
    0x09, 0x31,       /*   Usage (Y) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x26, 0xFF, 0x0F, /*   Logical Maximum (4095) */
    0x75, 0x0C,       /*   Report Size (12) */
    0x95, 0x02,       /*   Report Count (2) — 24 bits total */
    0x81, 0x02,       /*   Input (Data, Var, Abs) */
    0x05, 0x09,       /*   Usage Page (Button) */
    0x19, 0x01,       /*   Usage Minimum (1) */
    0x29, 0x04,       /*   Usage Maximum (4) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x25, 0x01,       /*   Logical Maximum (1) */
    0x75, 0x01,       /*   Report Size (1) */
    0x95, 0x04,       /*   Report Count (4) */
    0x81, 0x02,       /*   Input (Data, Var, Abs) */
    0xC0
};

/* 4. Mouse descriptor (must NOT parse as joystick). */
static const uint8_t k_desc_mouse[] = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01,
    0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01,
    0x95, 0x03, 0x75, 0x01, 0x81, 0x02,
    0xC0, 0xC0
};

static void test_hid_descriptor_parser(void)
{
    struct usb_joy_layout lay;

    CHECK(usb_joy_parse_hid_descriptor(k_desc_simple_joy, sizeof(k_desc_simple_joy), &lay) == 1);
    CHECK_EQ_U32(lay.report_id, 0);
    CHECK(lay.x_axis.present == 1);
    CHECK_EQ_U32(lay.x_axis.bit_offset, 0);
    CHECK_EQ_U32(lay.x_axis.bit_size, 8);
    CHECK(lay.x_axis.logical_min == 0 && lay.x_axis.logical_max == 255);
    CHECK(lay.y_axis.present == 1);
    CHECK_EQ_U32(lay.y_axis.bit_offset, 8);
    CHECK_EQ_U32(lay.button_count, 4);
    CHECK_EQ_U32(lay.buttons[0].bit_offset, 16);
    CHECK_EQ_U32(lay.buttons[3].bit_offset, 19);

    CHECK(usb_joy_parse_hid_descriptor(k_desc_gamepad_rid_hat, sizeof(k_desc_gamepad_rid_hat), &lay) == 1);
    CHECK_EQ_U32(lay.report_id, 1);
    CHECK(lay.hat.present == 1);
    CHECK_EQ_U32(lay.hat.bit_offset, 0);
    CHECK_EQ_U32(lay.hat.bit_size, 4);
    CHECK(lay.x_axis.present == 1 && lay.x_axis.bit_offset == 8);
    CHECK(lay.x_axis.logical_min == -127 && lay.x_axis.logical_max == 127);
    CHECK(lay.y_axis.present == 1 && lay.y_axis.bit_offset == 16);
    CHECK_EQ_U32(lay.button_count, 8);
    CHECK_EQ_U32(lay.buttons[0].bit_offset, 24);

    CHECK(usb_joy_parse_hid_descriptor(k_desc_2600daptor, sizeof(k_desc_2600daptor), &lay) == 1);
    CHECK_EQ_U32(lay.x_axis.bit_offset, 0);
    CHECK_EQ_U32(lay.x_axis.bit_size, 12);
    CHECK_EQ_U32(lay.y_axis.bit_offset, 12);
    CHECK_EQ_U32(lay.y_axis.bit_size, 12);
    CHECK_EQ_U32(lay.buttons[0].bit_offset, 24);

    CHECK(usb_joy_parse_hid_descriptor(k_desc_mouse, sizeof(k_desc_mouse), &lay) == 0);
}

static void test_generic_and_hat_reports(void)
{
    fpga_bus_init();
    menu_set_active_for_test(0);
    usb_joystick_init();
    CHECK_EQ_U32(reg_joy_a(REG_JOY01), USB_JOY_IDLE_FIELD);
    CHECK_EQ_U32(reg_joy_b(REG_JOY01), USB_JOY_IDLE_FIELD);

    struct usb_joy_layout lay;
    CHECK(usb_joy_parse_hid_descriptor(k_desc_gamepad_rid_hat, sizeof(k_desc_gamepad_rid_hat), &lay) == 1);
    int slot = usb_joystick_attach(0x1234, 0x5678, &lay);
    CHECK(slot == 0);
    CHECK_EQ_U32(usb_joystick_count(), 1);

    /* Centered report (Report ID 1, hat=8 null, X=0, Y=0, buttons=0). */
    uint8_t r[5] = { 0x01, 0x08, 0x00, 0x00, 0x00 };
    usb_joystick_hid_report(slot, r, sizeof(r));
    usb_joystick_service();
    CHECK_EQ_U32(reg_joy_a(REG_JOY01), USB_JOY_IDLE_FIELD);

    /* Wrong Report ID (0x02) must be ignored. */
    uint8_t wrong_rid[5] = { 0x02, 0x00, 0x81, 0x81, 0x01 };
    usb_joystick_hid_report(slot, wrong_rid, sizeof(wrong_rid));
    usb_joystick_service();
    CHECK_EQ_U32(reg_joy_a(REG_JOY01), USB_JOY_IDLE_FIELD);

    /* Hat NE (1) + Button 1 (fire) -> UP + RIGHT + FIRE active LOW. */
    r[1] = 0x01; r[4] = 0x01;
    usb_joystick_hid_report(slot, r, sizeof(r));
    usb_joystick_service();
    uint8_t expected = USB_JOY_IDLE_FIELD &
                       (uint8_t)~((1u << USB_JOY_BIT_UP) |
                                  (1u << USB_JOY_BIT_RIGHT) |
                                  (1u << USB_JOY_BIT_FIRE));
    CHECK_EQ_U32(reg_joy_a(REG_JOY01), expected);

    /* Signed axes: X = -100 (0x9C -> Left), Y = +100 (0x64 -> Down), hat centered. */
    r[1] = 0x08; r[2] = (uint8_t)(int8_t)-100; r[3] = 100; r[4] = 0x00;
    usb_joystick_hid_report(slot, r, sizeof(r));
    usb_joystick_service();
    expected = USB_JOY_IDLE_FIELD &
               (uint8_t)~((1u << USB_JOY_BIT_LEFT) | (1u << USB_JOY_BIT_DOWN));
    CHECK_EQ_U32(reg_joy_a(REG_JOY01), expected);

    /* Detach must immediately release all directions/buttons back to 0x1F. */
    usb_joystick_detach(slot);
    CHECK_EQ_U32(reg_joy_a(REG_JOY01), USB_JOY_IDLE_FIELD);
    CHECK_EQ_U32(usb_joystick_count(), 0);
}

static void test_packed_12bit_axes(void)
{
    fpga_bus_init();
    menu_set_active_for_test(0);
    usb_joystick_init();

    struct usb_joy_layout lay;
    CHECK(usb_joy_parse_hid_descriptor(k_desc_2600daptor, sizeof(k_desc_2600daptor), &lay) == 1);
    int slot = usb_joystick_attach(0x1234, 0x0012, &lay);
    CHECK(slot == 0);

    /* Pack X=0 (Left), Y=4095 (Down), Button 1=1 (Fire) into 4 bytes:
     * bits 0..11 = 0x000, bits 12..23 = 0xFFF, bit 24 = 1. */
    uint8_t rep[4] = { 0x00, 0xF0, 0xFF, 0x01 };
    usb_joystick_hid_report(slot, rep, sizeof(rep));
    usb_joystick_service();
    uint8_t expected = USB_JOY_IDLE_FIELD &
                       (uint8_t)~((1u << USB_JOY_BIT_LEFT) |
                                  (1u << USB_JOY_BIT_DOWN) |
                                  (1u << USB_JOY_BIT_FIRE));
    CHECK_EQ_U32(reg_joy_a(REG_JOY01), expected);

    /* Center: X=2048 (0x800), Y=2048 (0x800), buttons=0 -> idle 0x1F. */
    uint8_t center[4] = { 0x00, 0x08, 0x80, 0x00 };
    usb_joystick_hid_report(slot, center, sizeof(center));
    usb_joystick_service();
    CHECK_EQ_U32(reg_joy_a(REG_JOY01), USB_JOY_IDLE_FIELD);

    usb_joystick_detach(slot);
}

static void test_xbox360_controller(void)
{
    fpga_bus_init();
    menu_set_active_for_test(0);
    usb_keyboard_reset();
    usb_joystick_init();

    int slot = usb_joystick_attach_xbox360(USB_VID_MICROSOFT, USB_PID_XBOX360);
    CHECK(slot == 0);

    uint8_t pkt[20];
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00; pkt[1] = 0x14;

    /* Non-input packet (LED echo: pkt[0]=0x01) must be ignored. */
    pkt[0] = 0x01; pkt[2] = 0x01; pkt[3] = 0x10;
    usb_joystick_xbox360_report(slot, pkt, sizeof(pkt));
    usb_joystick_service();
    CHECK_EQ_U32(reg_joy_a(REG_JOY01), USB_JOY_IDLE_FIELD);

    /* Analog left stick UP (+100 in buf[9]) + RIGHT (+100 in buf[7]) + A Fire (buf[3]=0x10). */
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00; pkt[1] = 0x14;
    pkt[3] = 0x10; /* A */
    pkt[7] = (uint8_t)(int8_t)100;  /* LX right */
    pkt[9] = (uint8_t)(int8_t)100;  /* LY up (+ve on Xbox 360) */
    usb_joystick_xbox360_report(slot, pkt, sizeof(pkt));
    usb_joystick_service();
    uint8_t expected = USB_JOY_IDLE_FIELD &
                       (uint8_t)~((1u << USB_JOY_BIT_UP) |
                                  (1u << USB_JOY_BIT_RIGHT) |
                                  (1u << USB_JOY_BIT_FIRE));
    CHECK_EQ_U32(reg_joy_a(REG_JOY01), expected);

    /* D-pad Down + Left + Start (F6 -> CONSOLE_START_BIT active low in REG_CONSOLE_INJECT). */
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00; pkt[1] = 0x14;
    pkt[2] = 0x02 | 0x04 | 0x10; /* Down + Left + Start */
    usb_joystick_xbox360_report(slot, pkt, sizeof(pkt));
    usb_joystick_service();
    expected = USB_JOY_IDLE_FIELD &
               (uint8_t)~((1u << USB_JOY_BIT_DOWN) | (1u << USB_JOY_BIT_LEFT));
    CHECK_EQ_U32(reg_joy_a(REG_JOY01), expected);
    /* Start pressed -> bit 0 cleared in REG_CONSOLE_INJECT (active low: 0x6). */
    CHECK_EQ_U32(fake_fpga_get_reg(REG_CONSOLE_INJECT), 0x6u);

    /* RT alone -> Option (F8, bit 2 active low). */
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00; pkt[1] = 0x14;
    pkt[5] = 0xFF; /* RT */
    usb_joystick_xbox360_report(slot, pkt, sizeof(pkt));
    usb_joystick_service();
    CHECK_EQ_U32(fake_fpga_get_reg(REG_CONSOLE_INJECT), 0x3u);

    /* Add LB -> Warm Reset (F9 -> CTRL_RESET_BIT). A trigger in a reset combo
     * must not hold Option across the reset, so Option is released. */
    pkt[3] = 0x01; /* LB */
    usb_joystick_xbox360_report(slot, pkt, sizeof(pkt));
    usb_joystick_service();
    CHECK((fake_fpga_get_reg(REG_CONTROL) & (1u << CTRL_RESET_BIT)) != 0u);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_CONSOLE_INJECT), 0x7u);

    /* X still gives Option while the reset combo is held. */
    pkt[3] = 0x01 | 0x40; /* LB + X */
    usb_joystick_xbox360_report(slot, pkt, sizeof(pkt));
    usb_joystick_service();
    CHECK_EQ_U32(fake_fpga_get_reg(REG_CONSOLE_INJECT), 0x3u);
    pkt[3] = 0x01;
    usb_joystick_xbox360_report(slot, pkt, sizeof(pkt));
    usb_joystick_service();
    CHECK_EQ_U32(fake_fpga_get_reg(REG_CONSOLE_INJECT), 0x7u);

    /* Release LB but keep RT held: reset released, the remaining trigger is
     * Option again (reboot, then hold one trigger to boot with Option). */
    pkt[3] = 0x00;
    usb_joystick_xbox360_report(slot, pkt, sizeof(pkt));
    usb_joystick_service();
    CHECK((fake_fpga_get_reg(REG_CONTROL) & (1u << CTRL_RESET_BIT)) == 0u);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_CONSOLE_INJECT), 0x3u);

    /* Release everything -> console back to 0x7; RT alone is Option again. */
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00; pkt[1] = 0x14;
    usb_joystick_xbox360_report(slot, pkt, sizeof(pkt));
    usb_joystick_service();
    CHECK_EQ_U32(fake_fpga_get_reg(REG_CONSOLE_INJECT), 0x7u);
    pkt[5] = 0xFF;
    usb_joystick_xbox360_report(slot, pkt, sizeof(pkt));
    usb_joystick_service();
    CHECK_EQ_U32(fake_fpga_get_reg(REG_CONSOLE_INJECT), 0x3u);
    pkt[5] = 0x00;
    usb_joystick_xbox360_report(slot, pkt, sizeof(pkt));
    usb_joystick_service();
    CHECK((fake_fpga_get_reg(REG_CONTROL) & (1u << CTRL_RESET_BIT)) == 0u);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_CONSOLE_INJECT), 0x7u);

    /* L3 + R3 (both stick clicks) -> Esc key (KBCODE 0x1C in KBD1). */
    pkt[2] = 0x40 | 0x80;
    usb_joystick_xbox360_report(slot, pkt, sizeof(pkt));
    usb_joystick_service();
    CHECK((fake_fpga_get_reg(REG_KBD1) & (1u << (0x1Cu - 16u))) != 0u);

    /* Release L3+R3, open menu, press B -> posts Escape once; keeping B held
     * after menu closes must NOT re-trigger F11. */
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00; pkt[1] = 0x14;
    usb_joystick_xbox360_report(slot, pkt, sizeof(pkt));
    usb_joystick_service();

    menu_input_init();
    menu_input_quiet();
    menu_set_active_for_test(1);
    usb_joystick_service(); /* latch menu active */

    pkt[3] = 0x20; /* B pressed while menu is open */
    usb_joystick_xbox360_report(slot, pkt, sizeof(pkt));
    usb_joystick_service();
    CHECK_EQ_U32((uint32_t)menu_input_pending(), 1u);
    {
        struct menu_input ev;
        menu_input_wait(&ev);
        CHECK(ev.escape == 1);
    }

    /* Menu closes while B is STILL held on the next USB packet: no F11 re-open. */
    menu_set_active_for_test(0);
    usb_joystick_xbox360_report(slot, pkt, sizeof(pkt));
    usb_joystick_service();
    CHECK_EQ_U32((uint32_t)menu_input_pending(), 0u);

    /* Detach while L3+R3 + Start held must release all injected keys cleanly. */
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00; pkt[1] = 0x14;
    pkt[2] = 0x10 | 0x40 | 0x80;
    usb_joystick_xbox360_report(slot, pkt, sizeof(pkt));
    usb_joystick_service();
    usb_joystick_detach(slot);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_CONSOLE_INJECT), 0x7u);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_KBD1), 0u);
    CHECK_EQ_U32(reg_joy_a(REG_JOY01), USB_JOY_IDLE_FIELD);
}

static void test_joystick_rotation(void)
{
    fpga_bus_init();
    menu_set_active_for_test(0);
    usb_joystick_init();

    struct usb_joy_layout lay;
    CHECK(usb_joy_parse_hid_descriptor(k_desc_simple_joy, sizeof(k_desc_simple_joy), &lay) == 1);

    /* Single stick: rotate toggles Port 0 <-> Port 1. */
    int s0 = usb_joystick_attach(0x1111, 0x0001, &lay);
    uint8_t fire_rep[3] = { 128, 128, 0x01 }; /* Fire only */
    usb_joystick_hid_report(s0, fire_rep, sizeof(fire_rep));
    usb_joystick_service();
    CHECK_EQ_U32(usb_joystick_primary_port(), 0);
    CHECK_EQ_U32(reg_joy_a(REG_JOY01), USB_JOY_IDLE_FIELD & ~(1u << USB_JOY_BIT_FIRE));
    CHECK_EQ_U32(reg_joy_b(REG_JOY01), USB_JOY_IDLE_FIELD);

    usb_joystick_rotate();
    CHECK_EQ_U32(usb_joystick_primary_port(), 1);
    CHECK_EQ_U32(reg_joy_a(REG_JOY01), USB_JOY_IDLE_FIELD);
    CHECK_EQ_U32(reg_joy_b(REG_JOY01), USB_JOY_IDLE_FIELD & ~(1u << USB_JOY_BIT_FIRE));

    /* Second stick attached (Up only): rotation=1 means s0->Port1, s1->Port0. */
    int s1 = usb_joystick_attach(0x1111, 0x0002, &lay);
    uint8_t up_rep[3] = { 128, 0, 0x00 };
    usb_joystick_hid_report(s1, up_rep, sizeof(up_rep));
    usb_joystick_service();
    CHECK_EQ_U32(reg_joy_a(REG_JOY01), USB_JOY_IDLE_FIELD & ~(1u << USB_JOY_BIT_UP));
    CHECK_EQ_U32(reg_joy_b(REG_JOY01), USB_JOY_IDLE_FIELD & ~(1u << USB_JOY_BIT_FIRE));

    /* Rotate back to 0: s0->Port0 (Fire), s1->Port1 (Up). */
    usb_joystick_rotate();
    CHECK_EQ_U32(reg_joy_a(REG_JOY01), USB_JOY_IDLE_FIELD & ~(1u << USB_JOY_BIT_FIRE));
    CHECK_EQ_U32(reg_joy_b(REG_JOY01), USB_JOY_IDLE_FIELD & ~(1u << USB_JOY_BIT_UP));

    /* Third stick attached (Right only) -> lands on Port 2 (JOY23 low field). */
    int s2 = usb_joystick_attach(0x1111, 0x0003, &lay);
    uint8_t right_rep[3] = { 255, 128, 0x00 };
    usb_joystick_hid_report(s2, right_rep, sizeof(right_rep));
    usb_joystick_service();
    CHECK_EQ_U32(reg_joy_a(REG_JOY23), USB_JOY_IDLE_FIELD & ~(1u << USB_JOY_BIT_RIGHT));

    usb_joystick_detach(s0);
    usb_joystick_detach(s1);
    usb_joystick_detach(s2);
}

static void test_menu_navigation_phys_and_usb(void)
{
    fpga_bus_init();
    menu_input_init();
    menu_input_quiet();
    usb_joystick_init();

    /* Physical DB9 ports idle = 0x1F1F. */
    fake_fpga_set_reg(REG_JOY01_PHYS, 0x1F1Fu);

    /* Menu inactive: pressing physical Down must NOT post anything. */
    menu_set_active_for_test(0);
    fake_fpga_set_reg(REG_JOY01_PHYS, (uint16_t)(0x1F00u | (USB_JOY_IDLE_FIELD & ~(1u << USB_JOY_BIT_DOWN))));
    usb_joystick_service();
    CHECK_EQ_U32((uint32_t)menu_input_pending(), 0u);

    /* Opening menu while Down is ALREADY held: initial poll latches it (no spurious jump). */
    menu_set_active_for_test(1);
    usb_joystick_service();
    CHECK_EQ_U32((uint32_t)menu_input_pending(), 0u);

    /* Release Down, then press Fire on physical Port 1 (high field). */
    fake_fpga_set_reg(REG_JOY01_PHYS, 0x1F1Fu);
    usb_joystick_service();
    CHECK_EQ_U32((uint32_t)menu_input_pending(), 0u);

    uint16_t p1_fire = (uint16_t)(((USB_JOY_IDLE_FIELD & ~(1u << USB_JOY_BIT_FIRE)) << 8) | USB_JOY_IDLE_FIELD);
    fake_fpga_set_reg(REG_JOY01_PHYS, p1_fire);
    usb_joystick_service();
    CHECK_EQ_U32((uint32_t)menu_input_pending(), 1u);

    struct menu_input ev;
    menu_input_wait(&ev);
    CHECK(ev.fire == 1 && ev.x == 0 && ev.y == 0 && ev.escape == 0);

    /* Holding Fire for 50 ticks must NEVER auto-repeat Fire. */
    for (int i = 0; i < 50; i++) usb_joystick_service();
    CHECK_EQ_U32((uint32_t)menu_input_pending(), 0u);

    /* Release Fire, press Down -> immediate edge + auto-repeat after 35 ticks. */
    fake_fpga_set_reg(REG_JOY01_PHYS, 0x1F1Fu);
    usb_joystick_service();
    fake_fpga_set_reg(REG_JOY01_PHYS, (uint16_t)(0x1F00u | (USB_JOY_IDLE_FIELD & ~(1u << USB_JOY_BIT_DOWN))));
    usb_joystick_service();
    CHECK_EQ_U32((uint32_t)menu_input_pending(), 1u);
    menu_input_wait(&ev);
    CHECK(ev.y == 1);

    for (int i = 0; i < 34; i++) usb_joystick_service();
    CHECK_EQ_U32((uint32_t)menu_input_pending(), 0u);
    usb_joystick_service(); /* tick 35 -> first repeat */
    CHECK_EQ_U32((uint32_t)menu_input_pending(), 1u);
    menu_input_wait(&ev);
    CHECK(ev.y == 1);

    /* Uninitialized 0x0000 physical register must be safely ignored (not stuck fire). */
    fake_fpga_set_reg(REG_JOY01_PHYS, 0x0000u);
    usb_joystick_service();
    CHECK_EQ_U32((uint32_t)menu_input_pending(), 0u);
    fake_fpga_set_reg(REG_JOY01_PHYS, 0x1F1Fu);
    usb_joystick_service();

    /* USB gamepad Button 2 posts Escape while menu is open. */
    struct usb_joy_layout lay;
    CHECK(usb_joy_parse_hid_descriptor(k_desc_simple_joy, sizeof(k_desc_simple_joy), &lay) == 1);
    int slot = usb_joystick_attach(0x2222, 0x0001, &lay);
    uint8_t btn2_rep[3] = { 128, 128, 0x02 };
    usb_joystick_hid_report(slot, btn2_rep, sizeof(btn2_rep));
    usb_joystick_service();
    CHECK_EQ_U32((uint32_t)menu_input_pending(), 1u);
    menu_input_wait(&ev);
    CHECK(ev.escape == 1 && ev.fire == 0);

    usb_joystick_detach(slot);
    menu_set_active_for_test(0);
    menu_input_quiet();
}

void run_joystick_tests(void)
{
    test_hid_descriptor_parser();
    test_generic_and_hat_reports();
    test_packed_12bit_axes();
    test_xbox360_controller();
    test_joystick_rotation();
    test_menu_navigation_phys_and_usb();
}
