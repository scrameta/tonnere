/*
 * host_interactive.c — interactive host runner for the TonnereXL port.
 *
 * Unlike test_main.c (which runs unit suites and exits), this boots the real
 * app_main() and gives you a REPL to DRIVE it: keypresses are injected into the
 * same input queue the USB thread feeds, so they flow through the genuine port
 * path (usbin_service_step -> fpga_kbd_set -> fake backend). A display command
 * shows current port/FPGA state.
 *
 * Runs on the host only (fake fpga backend, fake SD card in Platform/
 * sd_media_hw_host.c). One seam is still marked TODO for the things Mark flagged
 * as coming next:
 *   (ii) menu display   -> render the Atari memory window instead of state dump
 * (Seam (i), the SD-card image, is done: it is the shared sd_media lifecycle
 * service over a RAM image, so the REPL drives the same code the board runs.)
 */
#include "tx_api.h"
#include "fx_api.h"
#include "app_main.h"
#include "app_threads.h"
#include "fpga_bus.h"
#include "platform.h"
#include "simplefile_filex.h"
#include "simplefile.h"
#include "simpledir.h"
#include "sd_media.h"
#include "sd_media_hw_host.h"
#include "app_threads.h"   /* menu_freezer_toggle */
#include "freeze.h"
#include "console_text.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <pthread.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>

/* ---- fake-backend introspection (host build) ---- */
uint16_t fake_fpga_get_reg(enum fpga_reg_index idx);
const uint8_t* fake_fpga_atari_ptr(void);
void fake_fpga_set_console_phys(uint16_t bits);
void fake_fpga_raise_irq(uint16_t bits);

/* ---- app pool ---- */
static TX_BYTE_POOL app_pool;
static UCHAR        app_pool_mem[64*1024];

/* ---- SD card: the shared lifecycle service + the host fake-card adapter ----
 * The REPL only fakes the SOCKET (image file, presence, write-protect tab). The
 * mount itself is done by sd_media_poll() on the real sdlife thread, exactly as
 * on the board, so 'm' here means "put a card in the slot", not "call
 * fx_media_open" — which is what makes this a test of the port rather than of
 * FileX. The card's contents are a RAM image in Platform/sd_media_hw_host.c.
 */
static void sd_settle(void) {
    /* Let the sdlife thread run the debounce window and finish the transition
     * (SD_MEDIA_POLL_TICKS per poll, SD_MEDIA_DEBOUNCE_POLLS of them, plus slack
     * for the mount itself). */
    tx_thread_sleep(SD_MEDIA_POLL_TICKS * (SD_MEDIA_DEBOUNCE_POLLS + 3));
}

static int sd_mount(const char *path) {
    if (sd_media_is_mounted()) { printf("  already mounted; 'u' first\n"); return -1; }
    host_sd_set_image(path);
    host_sd_set_present(1);
    sd_settle();
    if (!sd_media_is_mounted()) {
        printf("  mount failed: %s (state %d)\n", sd_media_last_error(), (int)sd_media_state());
        return -1;
    }
    FX_MEDIA *m = sd_media_media();
    printf("  mounted %s: %lu sectors x %lu bytes, hidden %lu, %s\n",
           host_sd_image() ? host_sd_image() : "(blank card)",
           (unsigned long)m->fx_media_total_sectors,
           (unsigned long)m->fx_media_bytes_per_sector,
           (unsigned long)m->fx_media_hidden_sectors,
           sd_media_read_only() ? "read-only" : "read-write");
    return 0;
}

static void sd_unmount(void) {
    if (!sd_media_is_mounted()) { printf("  no card mounted\n"); return; }
    /* Flush first: leaving is fx_media_abort (a yank), which drops FileX's dirty
     * cache. Flushing is what turns 'u' into a clean eject that reaches the file. */
    if (sd_media_flush() != 0) printf("  warning: flush failed\n");
    host_sd_set_present(0);
    sd_settle();
    printf("  card removed; image written back to %s\n",
           host_sd_image() ? host_sd_image() : "(none)");
}

/* ---- REPL state ---- */
static volatile int g_quit = 0;

/*
 * Map a typed ASCII character to an Atari KBCODE bit (0..63). This is a
 * PLACEHOLDER map good enough to drive the port interactively — the real
 * USB-HID -> KBCODE table (Phase 2) will replace it. Returns -1 if unmapped.
 * Only a handful are filled in; extend as needed for interactive testing.
 */
static int ascii_to_kbcode(int c) {
    /* TODO(port): replace with the real 800XL KBCODE table. These are
     * illustrative slots, not the true matrix positions. */
    if (c >= 'a' && c <= 'z') return (c - 'a');        /* 0..25  */
    if (c >= '0' && c <= '9') return 26 + (c - '0');   /* 26..35 */
    switch (c) {
        case ' ':  return 36;  /* space  */
        case '\n': return 37;  /* return */
        default:   return -1;
    }
}

/* Inject a keypress+release into the input queue, as the USB thread would. */
static void inject_key(int kbcode) {
    ULONG down = (1u << 31) | (uint32_t)(kbcode & 0x3f);
    ULONG up   = (uint32_t)(kbcode & 0x3f);
    tx_queue_send(&g_input_queue, &down, TX_NO_WAIT);
    tx_thread_sleep(1);
    tx_queue_send(&g_input_queue, &up, TX_NO_WAIT);
}

/* ---- display: dump current port/FPGA state (menu-display seam) ---- */
static void show_state(void) {
    printf("\n---- TonnereXL state ----\n");
    printf("CONTROL      = 0x%04X\n", fake_fpga_get_reg(REG_CONTROL));
    printf("VIDEO        = 0x%04X\n", fake_fpga_get_reg(REG_VIDEO));
    printf("KBD matrix   = %04X %04X %04X %04X\n",
           fake_fpga_get_reg(REG_KBD0), fake_fpga_get_reg(REG_KBD1),
           fake_fpga_get_reg(REG_KBD2), fake_fpga_get_reg(REG_KBD3));
    printf("CONSOLE inj  = 0x%04X   phys = 0x%04X\n",
           fake_fpga_get_reg(REG_CONSOLE_INJECT), fpga_console_phys_read());
    printf("IRQ enable   = 0x%04X   pending = 0x%04X\n",
           fpga_irq_enabled(), fpga_irq_pending());
    /*
     * The menu display seam is now real: the port draws ATASCII into the Atari
     * window, and 'v' (show_screen) renders it. 'i' stays as the register view.
     */
    printf("  type v to see what the Atari is showing\n");
    printf("-------------------------\n\n");
}

/* ---- display: render the 40x24 Atari text screen the port is drawing ---- */

/* ATASCII screen code -> printable ASCII, the inverse of console_text.c's
 * toatarichar() plus the ranges a real Atari screen can hold. */
static char atari_glyph(uint8_t c)
{
    if (c == 0)   return ' ';
    if (c <= 15)  return (char)(c + 32);              /* set-2 punctuation */
    if (c <= 25)  return (char)('0' + (c - 16));
    if (c == 26)  return ':';
    if (c <= 32)  return ' ';
    if (c <= 58)  return (char)('A' + (c - 33));      /* alternate set A-Z */
    if (c <= 63)  return ' ';
    if (c < 91)   return (char)c;                     /* ATASCII @ A-Z */
    if (c < 97)   return ' ';
    if (c < 123)  return (char)c;                     /* a-z */
    return ' ';
}

static void show_screen(void)
{
    const uint8_t *atari = fake_fpga_atari_ptr();
    uint32_t base = console_screen();

    printf("\n\033[0m+");
    for (int c = 0; c < CONSOLE_COLS; c++) putchar('-');
    printf("+\n");
    for (int r = 0; r < CONSOLE_ROWS; r++) {
        int inv = 0;
        putchar('|');
        for (int c = 0; c < CONSOLE_COLS; c++) {
            uint8_t v = atari[base + (uint32_t)(r * CONSOLE_COLS + c)];
            if ((v & 0x80u) && !inv)      { fputs("\033[7m", stdout); inv = 1; }
            else if (!(v & 0x80u) && inv) { fputs("\033[27m", stdout); inv = 0; }
            putchar(atari_glyph((uint8_t)(v & 0x7fu)));
        }
        if (inv) fputs("\033[27m", stdout);
        printf("|\n");
    }
    printf("\033[0m+");
    for (int c = 0; c < CONSOLE_COLS; c++) putchar('-');
    printf("+  Atari 0x%04X\n\n", base);
}

/* List a directory through the SimpleDir layer — the same API the menu's file
 * selector uses, so this exercises the real port path over the mounted card.
 * No dir_init() here: the arena belongs to the media service, which arms it on
 * every mount. */
static void cmd_ls(const char *path) {
    if (!sd_media_is_mounted()) { printf("  no card mounted\n"); return; }
    struct SimpleDirEntry *e = dir_entries(path);
    if (!e) { printf("  (empty or unreadable)\n"); return; }
    printf("  %s:\n", path);
    for (; e; e = dir_next(e)) {
        printf("    %-20s %s %d\n", dir_filename(e),
               dir_is_subdir(e) ? "<dir>" : "     ", dir_filesize(e));
    }
}

static void show_help(void) {
    printf(
      "\nCommands:\n"
      "  k <text>   inject keypresses (each char -> KBCODE, press+release)\n"
      "  s <b>      inject console key: start|select|option (physical)\n"
      "  i          show state (registers, matrix, console, irq)\n"
      "  v          show the Atari text screen as the 6502 would see it\n"
      "  m <path>   insert a card backed by <path> (blank + formatted if missing)\n"
      "  u          remove the card (flushes, then writes the image back)\n"
      "  r <0|1>    write-protect tab: 1 = locked, card mounts read-only\n"
      "  l [path]   list a directory on the mounted card (default /)\n"
      "  t <name>   create an empty file on the card (to test the selector)\n"
      "  d <name>   create a directory on the card\n"
      "  h          help\n"
      "  q          quit\n\n");
}

/* ---- the REPL runs in its own ThreadX thread so the port threads schedule ---- */
static TX_THREAD repl_thread;
static UCHAR     repl_stack[32*1024];

static void handle_line(char *line) {
    /* strip newline */
    size_t n = strlen(line);
    while (n && (line[n-1]=='\n' || line[n-1]=='\r')) line[--n] = 0;
    if (n == 0) return;

    char cmd = line[0];
    char *arg = line + 1;
    while (*arg == ' ') arg++;

    switch (cmd) {
    case 'k':
        for (char *p = arg; *p; p++) {
            int kb = ascii_to_kbcode(tolower((unsigned char)*p));
            if (kb >= 0) { inject_key(kb); printf("  key '%c' -> kbcode %d\n", *p, kb); }
            else printf("  key '%c' unmapped\n", *p);
        }
        break;
    case 's': {
        uint16_t bit = 0;
        if      (!strncmp(arg,"start",5))  bit = 1u<<CONSOLE_START_BIT;
        else if (!strncmp(arg,"select",6)) bit = 1u<<CONSOLE_SELECT_BIT;
        else if (!strncmp(arg,"option",6)) bit = 1u<<CONSOLE_OPTION_BIT;
        else { printf("  unknown console key\n"); break; }
        /* simulate a physical press the menu can observe, then release */
        fake_fpga_set_console_phys(bit);
        printf("  console phys asserted 0x%04X (press enter to release)\n", bit);
        break;
    }
    case 'i': show_state(); break;
    case 'm':
        if (*arg) sd_mount(arg);
        else printf("  usage: m <path-to-disk-image>  (created blank if missing)\n");
        break;
    case 'u': sd_unmount(); break;
    case 'r':
        /* The tab is only read at mount time, like the real thing. */
        host_sd_set_wp(*arg == '1');
        printf("  write-protect tab %s (takes effect on the next insert)\n",
               *arg == '1' ? "ON" : "OFF");
        break;
    case 'l': cmd_ls(*arg ? arg : "/"); break;
    case 't':   /* touch: create an empty file on the mounted card */
        if (!sd_media_is_mounted()) { printf("  mount an image first\n"); break; }
        else {
            char fx[256]; size_t j=0;
            for (const char *p=arg; *p && j<sizeof fx-1; p++) fx[j++] = (*p=='/')?'\\':*p;
            fx[j]=0;
            UINT s = fx_file_create(sd_media_media(), fx);
            printf("  create %s: 0x%02X\n", arg, s);
            sd_media_flush();
        }
        break;
    case 'd':   /* mkdir on the mounted card */
        if (!sd_media_is_mounted()) { printf("  mount an image first\n"); break; }
        else {
            char fx[256]; size_t j=0;
            for (const char *p=arg; *p && j<sizeof fx-1; p++) fx[j++] = (*p=='/')?'\\':*p;
            fx[j]=0;
            UINT s = fx_directory_create(sd_media_media(), fx);
            printf("  mkdir %s: 0x%02X\n", arg, s);
            sd_media_flush();
        }
        break;
    case 'v': show_screen(); break;
    case 'h': show_help(); break;
    case 'q': g_quit = 1; break;
    default:  printf("  ? '%c' - type h for help\n", cmd); break;
    }
}


/*
 * Non-blocking stdin, read one byte at a time into a line accumulator.
 *
 * A ThreadX Linux thread must never sit in a blocking syscall. The port
 * suspends and resumes kernel threads with signals, and a thread parked inside
 * read() stops the tick from advancing: every tx_thread_sleep in the system
 * then hangs and the port's threads freeze (observed: the menu thread drew one
 * frame and never woke, and an injected keypress never reached the matrix).
 * So stdin is O_NONBLOCK and the REPL waits with tx_thread_sleep — the only
 * wait the kernel understands. (The old fgets + EINTR retry looked like a fix
 * for the "quits straight away" bug but starved the kernel the same way.)
 */
static void repl_stdin_nonblock(void)
{
    int fl = fcntl(0, F_GETFL, 0);
    if (fl >= 0) fcntl(0, F_SETFL, fl | O_NONBLOCK);
}

/* 1 = a line is in buf, 0 = nothing yet, -1 = EOF/error. */
static int repl_tryline(char *buf, int cap)
{
    static char   acc[256];
    static size_t n;

    for (;;) {
        char c;
        ssize_t r = read(0, &c, 1);
        if (r == 1) {
            if (c == '\n') {
                size_t l = (n < (size_t)cap - 1) ? n : (size_t)cap - 1;
                memcpy(buf, acc, l);
                buf[l] = 0;
                n = 0;
                return 1;
            }
            if (n < sizeof acc - 1) acc[n++] = c;
            continue;
        }
        if (r == 0)  return -1;                                  /* EOF */
        if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
        if (errno == EINTR) continue;
        return -1;
    }
}

static void repl_entry(ULONG arg) {
    (void)arg;
    /* start the real port */
    app_config_t cfg = { .thread_pool = &app_pool };
    if (app_main(&cfg) != TX_SUCCESS) {
        printf("app_main failed\n");
        exit(1);
    }
    tx_thread_sleep(4);   /* let threads reach their first wait */

    printf("\n=== TonnereXL interactive host ===\n");
    show_help();

    repl_stdin_nonblock();
    char line[256];
    printf("txl> "); fflush(stdout);
    while (!g_quit) {
        int r = repl_tryline(line, sizeof line);
        if (r == 1)      { handle_line(line); printf("txl> "); fflush(stdout); }
        else if (r < 0)  break;                     /* real EOF only */
        else             tx_thread_sleep(5);        /* idle: yield, do not spin */
    }
    printf("bye\n");
    exit(0);
}

void tx_application_define(void *first_unused) {
    (void)first_unused;
    tx_byte_pool_create(&app_pool, "app", app_pool_mem, sizeof app_pool_mem);
    tx_thread_create(&repl_thread, "repl", repl_entry, 0,
                     repl_stack, sizeof repl_stack,
                     16, 16, TX_NO_TIME_SLICE, TX_AUTO_START);
}

int main(void) { tx_kernel_enter(); return 0; }
