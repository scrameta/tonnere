/*
 * mainmenu.h — EclaireXL Devices (F11), Debug, and Settings (F12) menus.
 *
 * Ported from firmware_eclairexl/a800/mainmenu.c onto console_text, menu.c,
 * fileselector.c, machine_config.c, and cartridge.c.
 */
#ifndef TONNEREXL_MAINMENU_H
#define TONNEREXL_MAINMENU_H

#ifdef __cplusplus
extern "C" {
#endif

#define MAINMENU_DRIVE_COUNT 4

/* Return values from mainmenu_devices() / mainmenu_settings(). */
enum mainmenu_result {
    MAINMENU_RES_RESUME      = 0,  /* restore freeze and resume 6502         */
    MAINMENU_RES_COLD_REBOOT = 1,  /* cold reboot (e.g. cart loaded / Cold)  */
    MAINMENU_RES_WARM_REBOOT = 2   /* warm reboot                            */
};

/* Run the F11 Devices menu (D1-D4, Cart .CAR, Debug, Cold Reboot). */
int mainmenu_devices(void);

/* Run the F12 Settings menu (CPU turbo, Drive turbo, System/RAM, Video, Reboot). */
int mainmenu_settings(void);

/* Run the Debug breakpoint submenu (also reachable from Devices -> Debug). */
int mainmenu_debug(void);

/* Drive slot accessors (0..3 = D1..D4). Step (iii) SIO drive emulation plugs
 * into these slots. */
const char *mainmenu_drive_name(int drive);
const char *mainmenu_drive_path(int drive);
void        mainmenu_clear_drives(void);

#ifdef __cplusplus
}
#endif
#endif /* TONNEREXL_MAINMENU_H */
