/*
 * simplefile_filex.c — SimpleFile / SimpleDir implemented on FileX.
 *
 * Design notes:
 *  - Each SimpleFile owns an FX_FILE plus its path, name, size, RO flag, and the
 *    media generation it was opened against. If the card is swapped (generation
 *    bumped), operations on a stale handle fail cleanly rather than touching a
 *    closed media.
 *  - All FileX calls happen under the priority-inheritance filesystem mutex, so
 *    a file op cannot race the media service's media open/close.
 *  - A media-suspension flag is checked INSIDE that mutex, so suspend() returning
 *    means no FileX call is in flight (see simplefile_filex.h). Refused ops fail
 *    with SimpleFile_FAIL rather than blocking, so a menu or drive command sees a
 *    plain "no card" result while the card is being torn down.
 *  - Directory listing reads the whole directory into caller-provided memory
 *    (dir_init gives us the arena), matching the reference contract.
 *  - FileX uses backslash path separators and 8.3-ish semantics via LFN; the
 *    adapter accepts the reference's '/'-style paths and translates.
 *
 * This file is pure FileX API — identical on the on-target ST 6.1.10 build and
 * the host upstream 6.5.1 build, so the host tests exercise the real port.
 */
#include "simplefile.h"
#include "simpledir.h"
#include "simplefile_filex.h"
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

/* ------------------------------------------------------------------ */
/* Media binding + generation                                          */
/* ------------------------------------------------------------------ */
static FX_MEDIA *s_media;
static unsigned  s_generation;
static volatile int s_suspended;   /* media lifecycle barrier engaged */
static int          s_read_only;   /* volume policy: no writes at all  */

/* Lock: real ThreadX mutex on both target and host (linux port). */
#include "tx_api.h"
static TX_MUTEX s_fs_mutex;
static int      s_lock_inited;

void simplefile_init_lock(void) {
    if (!s_lock_inited) { tx_mutex_create(&s_fs_mutex, "simplefile", TX_INHERIT); s_lock_inited = 1; }
}

/* One-time FileX system initialisation. fx_system_initialize() has NO re-entry
 * guard: a second call re-creates the FileX timer while it is still linked in
 * ThreadX's timer list (list corruption, seen as a crash on the next card
 * insert) and resets the opened-media list. So anything that needs FileX calls
 * THIS rather than the raw API; it is safe to call more than once. */
static int s_filex_inited;
void simplefile_init_filex(void) {
    if (!s_filex_inited) { fx_system_initialize(); s_filex_inited = 1; }
}
void simplefile_lock(void)   { if (s_lock_inited) tx_mutex_get(&s_fs_mutex, TX_WAIT_FOREVER); }
void simplefile_unlock(void) { if (s_lock_inited) tx_mutex_put(&s_fs_mutex); }

void simplefile_bind_media(FX_MEDIA *media) {
    simplefile_lock();
    s_media = media;
    s_generation++;
    simplefile_unlock();
}
void simplefile_unbind_media(void) {
    simplefile_lock();
    s_media = NULL;
    s_generation++;
    simplefile_unlock();
}
unsigned simplefile_generation(void) { return s_generation; }

void simplefile_media_suspend(void) {
    simplefile_lock();
    s_suspended = 1;
    simplefile_unlock();
    /* Past this point every op that acquires the lock sees the flag and refuses,
     * and any op that already held it finished before we got it. Drain complete. */
}
void simplefile_media_resume(void) {
    simplefile_lock();
    s_suspended = 0;
    simplefile_unlock();
}
int simplefile_media_suspended(void) { return s_suspended; }

void simplefile_set_read_only(int read_only) {
    simplefile_lock();
    s_read_only = read_only ? 1 : 0;
    simplefile_unlock();
}
int simplefile_read_only(void) { return s_read_only; }

/* Enter the FileX region for one operation: take the mutex, then refuse the
 * operation if the media is suspended (or gone). Returns 1 with the lock held
 * and the caller must call simplefile_unlock(); returns 0 with no lock held and
 * the caller must fail cleanly. Checking the flag under the lock is what makes
 * suspend() a drain rather than a race. */
static int op_acquire(void) {
    simplefile_lock();
    if (s_suspended || !s_media) { simplefile_unlock(); return 0; }
    return 1;
}

/* ------------------------------------------------------------------ */
/* SimpleFile concrete layout                                          */
/* ------------------------------------------------------------------ */
#define SF_PATH_MAX 256

struct SimpleFile {
    FX_FILE  fx;
    unsigned generation;   /* media generation at open time      */
    int      is_open;
    int      readonly;
    int      size;
    ULONG    pos;
    char     path[SF_PATH_MAX];
    char     name[64];
};

int  file_struct_size(void) { return (int)sizeof(struct SimpleFile); }

/* Close the underlying FX_FILE if open and still valid for the current media.
 * Safe to call on a zeroed or stale handle. Exposed for the port to call, and
 * used internally before re-open/re-init so a reused slot never leaves an
 * FX_FILE linked in the media's open-file list. */
void file_close(struct SimpleFile *file) {
    if (!file || !file->is_open) return;
    simplefile_lock();
    /* Only touch FileX if the media generation still matches AND we are not
     * mid-teardown: a stale handle's FX_FILE belongs to a closed media, and
     * during suspension the media may already be aborted. Either way the handle
     * itself is still cleared, so the caller never sees a half-open slot. */
    if (!s_suspended && s_media && file->generation == s_generation) {
        fx_file_close(&file->fx);
    }
    file->is_open = 0;
    simplefile_unlock();
}

void file_init(struct SimpleFile *file) {
    if (!file) return;
    file_close(file);                 /* close a reused slot before clearing */
    memset(file, 0, sizeof(*file));
}

char const *file_path(struct SimpleFile *file) { return file ? file->path : ""; }
char const *file_name(struct SimpleFile *file) { return file ? file->name : ""; }
int file_size(struct SimpleFile *file) { return file ? file->size : 0; }
int file_readonly(struct SimpleFile *file) { return file ? file->readonly : 1; }

/* '/'-style (reference) -> '\'-style (FileX). Copies into out. */
static void to_filex_path(const char *in, char *out, size_t cap) {
    size_t i = 0;
    for (; in[i] && i + 1 < cap; i++) out[i] = (in[i] == '/') ? '\\' : in[i];
    out[i] = '\0';
    /* Root ("/" -> "\" here, or already empty): leave as EMPTY string. Callers
     * pass NULL to fx_directory_default_set for empty, and FX_NULL is FileX's
     * canonical "root directory" argument. Passing a literal "\" instead asks
     * FileX to navigate into a path, which some FileX versions (notably the ST
     * 6.1.10 fork) enumerate as empty. So collapse a bare "\" to "". */
    if ((out[0] == '\\' && out[1] == '\0') || out[0] == '\0') { out[0] = '\0'; }
}
/* Extract the basename (after last '/'). */
static void basename_of(const char *path, char *out, size_t cap) {
    const char *slash = strrchr(path, '/');
    const char *base = slash ? slash + 1 : path;
    size_t i = 0; for (; base[i] && i + 1 < cap; i++) out[i] = base[i]; out[i] = '\0';
}

/* Join dir + "/" + name into out[cap]. Returns 1 on success, 0 if it would
 * overflow (out is left empty). No silent truncation. */
static int join_path(char *out, size_t cap, const char *dir, const char *name) {
    size_t dl = strlen(dir);
    int need_sep = (dl == 0 || dir[dl-1] != '/');
    size_t total = dl + (need_sep ? 1u : 0u) + strlen(name) + 1u;  /* +1 NUL */
    if (total > cap) { if (cap) out[0] = '\0'; return 0; }
    memcpy(out, dir, dl);
    size_t o = dl;
    if (need_sep) out[o++] = '/';
    size_t nl = strlen(name);
    memcpy(out + o, name, nl);
    out[o + nl] = '\0';
    return 1;
}

static int handle_valid(struct SimpleFile *f) {
    return f && f->is_open && s_media && f->generation == s_generation;
}

/* ------------------------------------------------------------------ */
/* Open / read / seek / write                                          */
/* ------------------------------------------------------------------ */
static enum SimpleFileStatus open_common(const char *unixpath, struct SimpleFile *file) {
    if (!file) return SimpleFile_FAIL;
    file_init(file);
    char fxpath[SF_PATH_MAX];
    to_filex_path(unixpath, fxpath, sizeof fxpath);

    if (!op_acquire()) return SimpleFile_FAIL;
    /* Try read/write first; fall back to read-only (media WP or file RO). A
     * volume-level write-protect skips the write attempt entirely. */
    UINT st = FX_IO_ERROR;
    int  ro = 1;
    if (!s_read_only) {
        st = fx_file_open(s_media, &file->fx, fxpath, FX_OPEN_FOR_WRITE);
        ro = 0;
    }
    if (st != FX_SUCCESS) {
        st = fx_file_open(s_media, &file->fx, fxpath, FX_OPEN_FOR_READ);
        ro = 1;
    }
    if (st != FX_SUCCESS) { simplefile_unlock(); return SimpleFile_FAIL; }

    file->is_open   = 1;
    file->readonly  = ro;
    file->generation= s_generation;
    file->size      = (int)file->fx.fx_file_current_file_size;
    file->pos       = 0;
    /* FX_OPEN_FOR_WRITE positions at EOF; reference callers expect to start at
     * the beginning. Seek to 0 so read/write are deterministic post-open. */
    fx_file_seek(&file->fx, 0);
    strncpy(file->path, unixpath, sizeof(file->path)-1);
    basename_of(unixpath, file->name, sizeof file->name);
    simplefile_unlock();
    return SimpleFile_OK;
}

enum SimpleFileStatus file_open_name(char const *path, struct SimpleFile *file) {
    return open_common(path, file);
}

/* Create-or-reopen for writing. See simplefile.h: no truncation, and a
 * write-protected volume fails here rather than silently opening read-only — a
 * caller saving a snapshot must not believe it succeeded. */
enum SimpleFileStatus file_create(char const *path, struct SimpleFile *file) {
    if (!file || !path) return SimpleFile_FAIL;
    file_init(file);
    if (s_read_only) return SimpleFile_FAIL;
    if (!op_acquire()) return SimpleFile_FAIL;

    char fxpath[SF_PATH_MAX];
    to_filex_path(path, fxpath, sizeof fxpath);
    UINT st = fx_file_create(s_media, fxpath);
    if (st != FX_SUCCESS && st != FX_ALREADY_CREATED) { simplefile_unlock(); return SimpleFile_FAIL; }
    st = fx_file_open(s_media, &file->fx, fxpath, FX_OPEN_FOR_WRITE);
    if (st != FX_SUCCESS) { simplefile_unlock(); return SimpleFile_FAIL; }
    fx_file_seek(&file->fx, 0);

    file->is_open    = 1;
    file->readonly   = 0;
    file->generation = s_generation;
    file->size       = (int)file->fx.fx_file_current_file_size;  /* 0 if new */
    file->pos        = 0;
    strncpy(file->path, path, sizeof(file->path)-1);
    basename_of(path, file->name, sizeof file->name);
    simplefile_unlock();
    return SimpleFile_OK;
}

enum SimpleFileStatus file_read(struct SimpleFile *file, void *buffer, int bytes, int *bytesread) {
    if (bytesread) *bytesread = 0;
    if (!handle_valid(file) || bytes < 0) return SimpleFile_FAIL;
    if (!op_acquire()) return SimpleFile_FAIL;   /* re-checks media under the lock */
    if (!handle_valid(file)) { simplefile_unlock(); return SimpleFile_FAIL; }
    ULONG got = 0;
    UINT st = fx_file_read(&file->fx, buffer, (ULONG)bytes, &got);
    if (st == FX_SUCCESS || st == FX_END_OF_FILE) {
        file->pos += got;
        if (bytesread) *bytesread = (int)got;
        simplefile_unlock();
        return SimpleFile_OK;
    }
    simplefile_unlock();
    return SimpleFile_FAIL;
}

enum SimpleFileStatus file_seek(struct SimpleFile *file, int offsetFromStart) {
    if (!handle_valid(file) || offsetFromStart < 0) return SimpleFile_FAIL;
    if (!op_acquire()) return SimpleFile_FAIL;
    if (!handle_valid(file)) { simplefile_unlock(); return SimpleFile_FAIL; }
    UINT st = fx_file_seek(&file->fx, (ULONG)offsetFromStart);
    if (st == FX_SUCCESS) file->pos = (ULONG)offsetFromStart;
    simplefile_unlock();
    return st == FX_SUCCESS ? SimpleFile_OK : SimpleFile_FAIL;
}

enum SimpleFileStatus file_write(struct SimpleFile *file, void *buffer, int bytes, int *byteswritten) {
    if (byteswritten) *byteswritten = 0;
    if (!handle_valid(file) || file->readonly || bytes < 0) return SimpleFile_FAIL;
    if (!op_acquire()) return SimpleFile_FAIL;
    if (!handle_valid(file) || s_read_only) { simplefile_unlock(); return SimpleFile_FAIL; }
    UINT st = fx_file_write(&file->fx, buffer, (ULONG)bytes);
    if (st == FX_SUCCESS) {
        file->pos += (ULONG)bytes;
        if ((int)file->pos > file->size) file->size = (int)file->pos;
        if (byteswritten) *byteswritten = bytes;
    }
    simplefile_unlock();
    return st == FX_SUCCESS ? SimpleFile_OK : SimpleFile_FAIL;
}

enum SimpleFileStatus file_write_flush(void) {
    if (!s_media) return SimpleFile_FAIL;
    if (!op_acquire()) return SimpleFile_FAIL;
    UINT st = fx_media_flush(s_media);
    simplefile_unlock();
    return st == FX_SUCCESS ? SimpleFile_OK : SimpleFile_FAIL;
}

/* ------------------------------------------------------------------ */
/* Directory listing into caller-provided arena                        */
/* ------------------------------------------------------------------ */
/* Entries are variable-length packed inside the caller's arena (header +
 * NUL-terminated filename, ~24-32 B for typical Atari names instead of a fixed
 * 336 B struct). All entries in one listing share s_dir_path, so the directory
 * prefix is stored once instead of repeated 256 B per entry. Filtered-out
 * entries are tested on a stack scratch struct before allocating from the
 * arena, so non-matching files consume zero arena space. */
struct SimpleDirEntry {
    struct SimpleDirEntry *next;
    int     filesize;
    uint8_t is_subdir;
    char    filename[];   /* flexible array: strlen(name) + 1 bytes */
};

#define SF_DIR_NAME_MAX 128u

static char  *s_dir_arena;
static size_t s_dir_arena_cap;
static size_t s_dir_arena_used;
static char   s_dir_path[SF_PATH_MAX];
static char   s_dir_path_tmp[SF_PATH_MAX];

enum SimpleFileStatus dir_init(void *mem, int space) {
    if (!mem || space <= 0) return SimpleFile_FAIL;
    s_dir_arena = (char *)mem;
    s_dir_arena_cap = (size_t)space;
    s_dir_arena_used = 0;
    s_dir_path[0] = '\0';
    return SimpleFile_OK;
}
static void *arena_alloc(size_t n) {
    /* align to pointer size */
    size_t a = (n + sizeof(void*) - 1) & ~(sizeof(void*) - 1);
    if (s_dir_arena_used + a > s_dir_arena_cap) return NULL;
    void *p = s_dir_arena + s_dir_arena_used;
    s_dir_arena_used += a;
    return p;
}

static int dir_strcasecmp(const char *a, const char *b) {
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'a' && ca <= 'z') ca = (unsigned char)(ca - ('a' - 'A'));
        if (cb >= 'a' && cb <= 'z') cb = (unsigned char)(cb - ('a' - 'A'));
        if (ca != cb) return (int)ca - (int)cb;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

/* Order: ".." first, then other subdirectories (A-Z), then files (A-Z). */
static int dir_entry_cmp(const struct SimpleDirEntry *a, const struct SimpleDirEntry *b) {
    int a_dotdot = a->is_subdir && strcmp(a->filename, "..") == 0;
    int b_dotdot = b->is_subdir && strcmp(b->filename, "..") == 0;
    if (a_dotdot != b_dotdot) return b_dotdot - a_dotdot;
    if (a->is_subdir != b->is_subdir) return (int)b->is_subdir - (int)a->is_subdir;
    return dir_strcasecmp(a->filename, b->filename);
}

static void dir_insert_sorted(struct SimpleDirEntry **head, struct SimpleDirEntry *e) {
    struct SimpleDirEntry **pp = head;
    while (*pp && dir_entry_cmp(*pp, e) <= 0) {
        pp = &(*pp)->next;
    }
    e->next = *pp;
    *pp = e;
}

struct SimpleDirEntry *dir_entries_filtered(char const *dirPath,
                                            int (*filter)(struct SimpleDirEntry *)) {
    if (!s_media || !s_dir_arena || !dirPath) return NULL;
    char fxpath[SF_PATH_MAX];
    to_filex_path(dirPath, fxpath, sizeof fxpath);

    if (!op_acquire()) return NULL;
    s_dir_arena_used = 0;
    strncpy(s_dir_path, dirPath, sizeof(s_dir_path) - 1);
    s_dir_path[sizeof(s_dir_path) - 1] = '\0';
    struct SimpleDirEntry *head = NULL;

    UINT st = fx_directory_default_set(s_media, fxpath[0] ? fxpath : NULL);
    if (st != FX_SUCCESS) { simplefile_unlock(); return NULL; }

    CHAR   name[FX_MAX_LONG_NAME_LEN];
    UINT   attr; ULONG sz;
    UINT   year, month, day, hour, minute, second;

    /* Stack scratch entry for running filter() before committing arena space. */
    union {
        struct SimpleDirEntry entry;
        uint8_t raw[sizeof(struct SimpleDirEntry) + SF_DIR_NAME_MAX];
    } scratch;

    st = fx_directory_first_full_entry_find(s_media, name, &attr, &sz,
                                            &year,&month,&day,&hour,&minute,&second);
    while (st == FX_SUCCESS) {
        int is_vol = (attr & FX_VOLUME) ? 1 : 0;
        int is_sub = (attr & FX_DIRECTORY) ? 1 : 0;
        size_t nlen = strlen(name);

        if (!is_vol &&
            !(is_sub && strcmp(name, ".") == 0) &&
            nlen > 0 && nlen < SF_DIR_NAME_MAX) {
            /* Verify joined path fits SF_PATH_MAX without truncation. */
            size_t dlen = strlen(s_dir_path);
            int need_sep = (dlen == 0 || s_dir_path[dlen - 1] != '/');
            if (dlen + (need_sep ? 1u : 0u) + nlen + 1u <= SF_PATH_MAX) {
                scratch.entry.next      = NULL;
                scratch.entry.filesize  = (int)sz;
                scratch.entry.is_subdir = (uint8_t)is_sub;
                memcpy(scratch.entry.filename, name, nlen + 1u);

                int keep = filter ? filter(&scratch.entry) : 1;
                if (keep) {
                    struct SimpleDirEntry *e = (struct SimpleDirEntry *)arena_alloc(
                        sizeof(struct SimpleDirEntry) + nlen + 1u);
                    if (!e) break;           /* arena full: stop gracefully */
                    e->next      = NULL;
                    e->filesize  = (int)sz;
                    e->is_subdir = (uint8_t)is_sub;
                    memcpy(e->filename, name, nlen + 1u);
                    dir_insert_sorted(&head, e);
                }
            }
        }
        st = fx_directory_next_full_entry_find(s_media, name, &attr, &sz,
                                               &year,&month,&day,&hour,&minute,&second);
    }
    fx_directory_default_set(s_media, NULL);
    simplefile_unlock();
    return head;
}

struct SimpleDirEntry *dir_entries(char const *dirPath) {
    return dir_entries_filtered(dirPath, NULL);
}

char const *dir_filename(struct SimpleDirEntry *e) { return e ? e->filename : ""; }
char const *dir_path(struct SimpleDirEntry *e) {
    if (!e) return "";
    if (!join_path(s_dir_path_tmp, sizeof s_dir_path_tmp, s_dir_path, e->filename)) {
        return "";
    }
    return s_dir_path_tmp;
}
int  dir_filesize(struct SimpleDirEntry *e)        { return e ? e->filesize : 0; }
struct SimpleDirEntry *dir_next(struct SimpleDirEntry *e) { return e ? e->next : NULL; }
int  dir_is_subdir(struct SimpleDirEntry *e)       { return e ? (int)e->is_subdir : 0; }

enum SimpleFileStatus file_open_dir(struct SimpleDirEntry *entry, struct SimpleFile *file) {
    char fullpath[SF_PATH_MAX];
    if (!entry) return SimpleFile_FAIL;
    if (!join_path(fullpath, sizeof fullpath, s_dir_path, entry->filename)) {
        return SimpleFile_FAIL;
    }
    return open_common(fullpath, file);
}
enum SimpleFileStatus file_open_name_in_dir(struct SimpleDirEntry *entries,
                                            char const *filename, struct SimpleFile *file) {
    for (struct SimpleDirEntry *e = entries; e; e = e->next) {
        if (strcmp(e->filename, filename) == 0) return file_open_dir(e, file);
    }
    return SimpleFile_FAIL;
}
