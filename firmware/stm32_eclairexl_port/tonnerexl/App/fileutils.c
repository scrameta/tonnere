/*
 * fileutils.c — reference firmware_eclairexl/fileutils.c plus the dir_of() the
 * file selector forward-declared with a "TODO - into simpledir" note (it lived
 * in fat/pff_file.c). Kept behaviour-for-behaviour, quirks included, because
 * fileselector.c and atari_drive_emulator.c are being ported against these.
 */
#include "fileutils.h"

#include <stddef.h>
#include <string.h>

static int lower_c(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A' + 'a';
    return c;
}

int stricmp(const char *a, const char *b)
{
    for (;;) {
        int ca = lower_c((unsigned char)*a);
        int cb = lower_c((unsigned char)*b);
        if (ca != cb) return ca - cb;
        if (ca == 0) return 0;
        a++;
        b++;
    }
}

/*
 * The reference walked back from the end of the name to the last '.' and
 * stricmp'd what followed it. Two consequences are reproduced rather than
 * "fixed", because the selector's filters depend on them:
 *   - a name with no dot compares from the SECOND character (the walk stops at
 *     the start, then skips one), so a file called "ATR" does not match "ATR";
 *   - the compare is against everything after the dot, so "my.ATR.old" does not
 *     match "ATR".
 * FAT names as the selector sees them have neither shape.
 */
int compare_ext(const char *filename, const char *ext)
{
    const char *end = filename + strlen(filename);
    while (end != filename) {
        --end;
        if (*end == '.') break;
    }
    return stricmp(end + 1, ext) == 0;
}

/*
 * Directory part of a path, without the trailing separator: "/sd/DISKS/A.ATR" ->
 * "/sd/DISKS", "A.ATR" -> "". Matches the reference (pff_file.c), which copied
 * up to the separator and then stepped back one character.
 */
void dir_of(char *dir, const char *path)
{
    const char *slash = strrchr(path, '/');
    if (!slash) {
        *dir = '\0';
        return;
    }
    memcpy(dir, path, (size_t)(slash - path));
    dir[slash - path] = '\0';
}
