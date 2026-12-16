/*
 * fileutils.h — the two string helpers the reference menu and file selector
 * depend on (fileutils.c). Ported as-is so `compare_ext(f,"ATR")` behaves the
 * way the drive emulator and selector already expect.
 */
#ifndef TONNEREXL_FILEUTILS_H
#define TONNEREXL_FILEUTILS_H

/* Case-insensitive "does this filename end in .ext" (the reference compared from
 * the last dot and used stricmp, so "atr", "ATR" and "AtR" all match). */
int compare_ext(const char *filename, const char *ext);

/* Case-insensitive compare, 0 when equal (reference stricmp). */
int stricmp(const char *a, const char *b);

/* Directory part of a path without the trailing separator; "" when there is no
 * separator. Caller supplies the buffer (reference dir_of, fat/pff_file.c). */
void dir_of(char *dir, const char *path);

#endif /* TONNEREXL_FILEUTILS_H */
