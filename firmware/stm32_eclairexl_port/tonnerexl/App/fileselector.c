/*
 * fileselector.c — reference firmware_eclairexl/fileselector.c, ported.
 *
 * Layout, filtering and navigation are the original's, including two of its
 * habits worth writing down:
 *   - the window is 22 rows starting ten entries above the selection, and the
 *     screen is only cleared when that window actually moves, so scrolling does
 *     not flicker;
 *   - the typed prefix lives in a static buffer that survives descending into a
 *     directory, while the prefix *length* is a local that resets — so after a
 *     directory change the old prefix still filters until the next keystroke.
 *     Reproduced rather than "fixed": this is the behaviour the menus were
 *     tuned against.
 *
 * Plumbing swaps are the same as menu.c's (console_text, menu_input,
 * sd_media_is_mounted()); see fileselector.h.
 */
#include "fileselector.h"

#include "console_text.h"
#include "fileutils.h"
#include "menu_input.h"
#include "sd_media.h"
#include "simpledir.h"
#include "simplefile.h"

#include <string.h>

/* Reference: (9*5 + 8+3+1 + 1) — five 9-char path segments plus an 8+3 name. */
#define MAX_PATH_LENGTH (9 * 5 + 8 + 3 + 1 + 1)

#define SELECTOR_ROWS 22          /* rows of the list, between header and status */
#define SELECTOR_PAGE 10          /* left/right pages by this many entries       */

int (*file_selector_filter)(struct SimpleDirEntry *entry);

static unsigned char filter_keys[6];
static char s_user_dir[MAX_PATH_LENGTH] = "/";
static const char *s_fil_type = "";

/* The prefix filter: match the typed characters against the filename, and when
 * the prefix runs out chain into `filter`. A name that runs out first fails. */
int filter_ascii(struct SimpleDirEntry *entry)
{
    int keynum = 0;
    const char *f = dir_filename(entry);

    for (; *f != 0; ++f) {
        unsigned char key = (unsigned char)*f;

        if (filter_keys[keynum] == 0) {
            return file_selector_filter ? file_selector_filter(entry) : 1;
        }
        if (key >= 'a' && key <= 'z') key = (unsigned char)(key - 'a' + 'A');
        if (filter_keys[keynum] == key) keynum++;
    }
    return 0;
}

int filter_disks(struct SimpleDirEntry *entry)
{
    const char *f;
    if (dir_is_subdir(entry)) return 1;
    f = dir_filename(entry);
    return compare_ext(f, "ATR") || compare_ext(f, "XFD") ||
           compare_ext(f, "XEX") || compare_ext(f, "ATX");
}

int filter_specified(struct SimpleDirEntry *entry)
{
    const char *f;
    if (dir_is_subdir(entry)) return 1;
    f = dir_filename(entry);
    return compare_ext(f, s_fil_type);
}

void file_selector_set_type(const char *ext)
{
    s_fil_type = ext ? ext : "";
}

void file_selector_set_dir(const char *dir)
{
    if (!dir) dir = "/";
    strncpy(s_user_dir, dir, MAX_PATH_LENGTH - 1);
    s_user_dir[MAX_PATH_LENGTH - 1] = '\0';
}

const char *file_selector_dir(void)
{
    return s_user_dir;
}

static void selector_text(const char *s)
{
    console_puts(s);
}

static void selector_row(int row)
{
    console_goto(0, row);
}

void file_selector(struct SimpleFile *file)
{
    char dir[MAX_PATH_LENGTH];
    struct menu_input in;
    int escape = 0;

    if (!sd_media_is_mounted()) return;

    menu_input_quiet();
    memset(&filter_keys[0], 0, sizeof(filter_keys));

    if (file_name(file)[0] == '\0') {
        strncpy(dir, s_user_dir, MAX_PATH_LENGTH - 1);
        dir[MAX_PATH_LENGTH - 1] = '\0';
    } else {
        dir_of(dir, file_path(file));
    }

    while (!escape) {
        struct SimpleDirEntry *entry;
        struct SimpleDirEntry *scan;
        int entries = 0;
        int pos = 0;
        int prev_start = -1;

        entry = dir_entries_filtered(dir, filter_ascii);
        for (scan = entry; scan != 0; scan = dir_next(scan)) entries++;

        for (;;) {
            struct SimpleDirEntry *render_entry;
            struct SimpleDirEntry *sel_entry;
            int start, skip, row, filter_key;

            if (entries <= 0) {
                pos = 0;
            } else {
                if (pos < 0) pos = 0;
                if (pos >= entries) pos = entries - 1;
            }

            /* ---- render the 22-row window ---- */
            start = pos - 10;
            if (start < 0) start = 0;

            sel_entry = entry;
            for (skip = pos; skip > 0 && sel_entry; skip--) sel_entry = dir_next(sel_entry);

            if (start != prev_start) {
                console_clear();
                prev_start = start;
            }

            selector_row(0);
            console_set_inverse(1);
            selector_text("choose ");
            console_set_inverse(0);
            selector_text("file  ");
            selector_text((const char *)filter_keys);

            row = 1;
            render_entry = entry;
            for (skip = start; skip > 0 && render_entry; skip--) {
                render_entry = dir_next(render_entry);
            }
            console_set_inverse(0);
            while (render_entry && row <= SELECTOR_ROWS) {
                selector_row(row);
                console_set_inverse(render_entry == sel_entry);
                if (dir_is_subdir(render_entry)) selector_text("DIR:");
                selector_text(dir_filename(render_entry));
                console_set_inverse(0);
                render_entry = dir_next(render_entry);
                row++;
            }

            selector_row(SELECTOR_ROWS + 1);
            if (sel_entry) {
                selector_text(dir_is_subdir(sel_entry) ? "DIR " : "");
                selector_text(dir_filename(sel_entry));
            }
            console_flush();

            /* ---- input ---- */
            menu_input_wait(&in);
            if (!sd_media_is_mounted()) { escape = 1; break; }

            if (in.key == -1) {                    /* backspace: one less filter char */
                filter_key = (int)strlen((const char *)filter_keys) - 1;
                if (filter_key < 0) filter_key = 0;
                filter_keys[filter_key] = 0;
                break;                              /* re-list */
            }
            if (in.key > 0) {
                unsigned char c = (unsigned char)in.key;
                int n = (int)strlen((const char *)filter_keys);
                if (c >= 'a' && c <= 'z') c = (unsigned char)(c - 'a' + 'A');
                if (n >= (int)sizeof(filter_keys) - 1) {
                    memset(&filter_keys[0], 0, sizeof(filter_keys));
                    n = 0;
                }
                filter_keys[n] = c;
                filter_keys[n + 1] = 0;
                break;                              /* re-list */
            }
            if (in.escape) { escape = 1; break; }

            if (in.fire) {
                struct SimpleDirEntry *sel = entry;
                int i = pos;
                while (i--) {
                    if (!sel) break;
                    sel = dir_next(sel);
                }
                if (!sel) return;

                if (!dir_is_subdir(sel)) {
                    file_open_dir(sel, file);
                    return;
                }
                if (strcmp("..", dir_filename(sel)) == 0) {
                    int x = (int)strlen(dir);
                    while (x-- > 0) {
                        if (dir[x] == '/') { dir[x] = '\0'; break; }
                    }
                    if (dir[0] == '\0') { dir[0] = '/'; dir[1] = '\0'; }
                } else {
                    strncpy(dir, dir_path(sel), MAX_PATH_LENGTH - 1);
                    dir[MAX_PATH_LENGTH - 1] = '\0';
                }
                break;                              /* re-list */
            }

            pos += in.x * SELECTOR_PAGE;
            pos += in.y;
        }
    }

    menu_input_quiet();
}
