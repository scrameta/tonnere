/*
 * fileselector.h — the reference file selector (firmware_eclairexl/fileselector.c),
 * ported.
 *
 * Same behaviour as the original: a 22-line window of the current directory,
 * typing filters by prefix (backspace deletes one character, and the filter
 * chains into whatever `filter` allows), up/down moves one entry, left/right
 * pages ten, fire opens a file into the caller's SimpleFile or descends into a
 * directory, escape leaves. Directories are always shown; the filter decides
 * about files.
 *
 * The selector only ever talks SimpleFile, so it inherits the media service's
 * guarantees: if the card is pulled, dir_entries_filtered() returns NULL and the
 * loop exits with the caller's file untouched rather than reading stale memory.
 */
#ifndef TONNEREXL_FILESELECTOR_H
#define TONNEREXL_FILESELECTOR_H

struct SimpleDirEntry;
struct SimpleFile;

/* Extension filter the prefix filter chains into. filter_disks() (ATR/XFD/XEX/ATX
 * + directories) is the drive-selection one; filter_specified() matches whatever
 * file_selector_set_type() last named. Defaults to "accept nothing but dirs". */
/* Renamed from the reference's `filter`: glibc exports a legacy `filter()`
 * symbol, so the bare name links against libc on the Linux build instead of our
 * variable. Same role, same default (NULL = only directories are shown). */
extern int (*file_selector_filter)(struct SimpleDirEntry *entry);

int filter_ascii(struct SimpleDirEntry *entry);
int filter_disks(struct SimpleDirEntry *entry);
int filter_specified(struct SimpleDirEntry *entry);

/* Set the extension used by filter_specified() (".ROM", "CAR", ...). The
 * reference kept these as loose globals (fil_type, fil_type_rom, ...); they are
 * one setter here because nothing else reads them. */
void file_selector_set_type(const char *ext);

/* Browse until the user picks a file (returns with it opened into `file`) or
 * escapes (file left as it was). Does nothing with no card mounted. */
void file_selector(struct SimpleFile *file);

/* Directory a fresh selector starts in. Reference: USER_DIR, set by the boot
 * code. */
void file_selector_set_dir(const char *dir);
const char *file_selector_dir(void);

#endif /* TONNEREXL_FILESELECTOR_H */
