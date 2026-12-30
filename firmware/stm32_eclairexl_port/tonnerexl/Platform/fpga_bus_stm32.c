/*
 * fpga_bus_stm32.c — real FSMC backend for fpga_bus.h (v0.2, on-target only).
 *
 * Native 16-bit accesses to the FSMC window. A priority-inheritance ThreadX
 * mutex serialises read-modify-write sequences. No half composition.
 */
#include "fpga_bus.h"
#include <string.h>

#if defined(FPGA_BUS_STM32)

#include "tx_api.h"

static TX_MUTEX s_bus_mutex;
static int      s_inited;
static uint16_t s_kbd_shadow[4];
static uint16_t s_control_shadow;   /* CONTROL is write-only — shadow it */

static void lock(void)   { if (s_inited) tx_mutex_get(&s_bus_mutex, TX_WAIT_FOREVER); }
static void unlock(void) { if (s_inited) tx_mutex_put(&s_bus_mutex); }

static inline uint16_t rd(enum fpga_reg_index idx) { return *FPGA_REG_ADDR(idx); }
static inline void     wr(enum fpga_reg_index idx, uint16_t v) { *FPGA_REG_ADDR(idx) = v; }
static inline uint16_t urd(enum fpga_sio_index i) { return *FPGA_SIO_ADDR(i); }
static inline void     uwr(enum fpga_sio_index i, uint16_t v) { *FPGA_SIO_ADDR(i) = v; }

fpga_status_t fpga_bus_init(void) {
    if (!s_inited) { tx_mutex_create(&s_bus_mutex, "fpga_bus", TX_INHERIT); s_inited = 1; }
    memset(s_kbd_shadow, 0, sizeof s_kbd_shadow);
    s_control_shadow = 0;
    if (fpga_iface_magic() != FPGA_IFACE_MAGIC) return FPGA_ERR_MAGIC;
    if (!fpga_iface_version_supported(fpga_iface_version())) return FPGA_ERR_VERSION;
    return FPGA_OK;
}
uint16_t fpga_iface_magic(void)   { return rd(REG_IFACE_MAGIC); }
uint16_t fpga_iface_version(void) { return rd(REG_IFACE_VERSION); }

uint16_t fpga_reg_read(enum fpga_reg_index idx) { lock(); uint16_t v = rd(idx); unlock(); return v; }
void     fpga_reg_write(enum fpga_reg_index idx, uint16_t value) { lock(); wr(idx, value); unlock(); }
void     fpga_reg_rmw(enum fpga_reg_index idx, uint16_t mask, uint16_t value) {
    lock(); uint16_t cur = rd(idx); wr(idx, (uint16_t)((cur & ~mask) | (value & mask))); unlock();
}

/* CONTROL (reg 2) is WRITE-ONLY: reading it returns undefined bus data, so a
 * read-modify-write corrupts the other bits. Shadow it and write the whole
 * register from the shadow. Same pattern as the keyboard matrix shadow. */
static void control_set_bit(int bit, int on) {
    /* Shadow update and register write under one lock, so two threads setting
     * different CONTROL bits cannot lose each other's change. */
    lock();
    if (on) s_control_shadow |=  (uint16_t)(1u<<bit);
    else    s_control_shadow &= ~(uint16_t)(1u<<bit);
    wr(REG_CONTROL, s_control_shadow);
    unlock();
}
void fpga_core_set_reset(int on)            { control_set_bit(CTRL_RESET_BIT, on); }
void fpga_core_set_cold_reset(int on)       { control_set_bit(CTRL_COLD_RESET_BIT, on); }
void fpga_core_set_pause(int on)            { control_set_bit(CTRL_PAUSE_BIT, on); }
void fpga_core_set_freezer(int on)          { control_set_bit(CTRL_FREEZER_EN_BIT, on); }
void fpga_core_set_freezer_activate(int on) { control_set_bit(CTRL_FREEZER_ACT_BIT, on); }
void fpga_core_set_atari800(int on)         { control_set_bit(CTRL_ATARI800_BIT, on); }
void fpga_set_ramconfig(uint16_t sel)  { fpga_reg_write(REG_RAMCONFIG, (uint16_t)(sel & RAMCFG_SEL_MASK)); }
void fpga_set_performance(uint16_t speed, int vbl) {
    uint16_t v = (uint16_t)(speed & PERF_SPEED_MASK);
    if (vbl) v |= (uint16_t)(1u<<PERF_VBL_RESTRICT_BIT);
    fpga_reg_write(REG_PERFORMANCE, v);
}
void fpga_set_cart(uint16_t c)         { fpga_reg_write(REG_CART, (uint16_t)(c & CART_SEL_MASK)); }
void fpga_set_video(uint16_t mode, int pal, int scan, int csync) {
    uint16_t v = (uint16_t)(mode & VIDEO_MODE_MASK);
    if (pal)   v |= (uint16_t)(1u<<VIDEO_PAL_BIT);
    if (scan)  v |= (uint16_t)(1u<<VIDEO_SCANLINES_BIT);
    if (csync) v |= (uint16_t)(1u<<VIDEO_CSYNC_BIT);
    fpga_reg_write(REG_VIDEO, v);
}
void fpga_set_core_options(uint16_t sound, int vbxe_off, int sio_fifo_off) {
    uint16_t v = (uint16_t)((sound & CORE_OPT_SOUND_MASK) << CORE_OPT_SOUND_SHIFT);
    if (vbxe_off)     v |= (uint16_t)(1u<<CORE_OPT_VBXE_OFF_BIT);
    if (sio_fifo_off) v |= (uint16_t)(1u<<CORE_OPT_FIFO_OFF_BIT);
    fpga_reg_write(REG_CORE_OPTIONS, v);
}
uint16_t fpga_core_features(void) { return fpga_reg_read(REG_CORE_FEATURES); }
void fpga_set_pokeymax_settings(const uint32_t words[2]) {
    fpga_reg_write(REG_POKEYMAX_SET0, (uint16_t)words[0]);
    fpga_reg_write(REG_POKEYMAX_SET1, (uint16_t)(words[0] >> 16));
    fpga_reg_write(REG_POKEYMAX_SET2, (uint16_t)words[1]);
    fpga_reg_write(REG_POKEYMAX_SET3, (uint16_t)(words[1] >> 16));
}
void fpga_get_pokeymax_settings(uint32_t words[2]) {
    words[0] = fpga_reg_read(REG_POKEYMAX_SET0) | ((uint32_t)fpga_reg_read(REG_POKEYMAX_SET1) << 16);
    words[1] = fpga_reg_read(REG_POKEYMAX_SET2) | ((uint32_t)fpga_reg_read(REG_POKEYMAX_SET3) << 16);
}

void fpga_kbd_matrix_write(uint16_t k0, uint16_t k1, uint16_t k2, uint16_t k3) {
    lock(); wr(REG_KBD0,k0); wr(REG_KBD1,k1); wr(REG_KBD2,k2); wr(REG_KBD3,k3); unlock();
    s_kbd_shadow[0]=k0; s_kbd_shadow[1]=k1; s_kbd_shadow[2]=k2; s_kbd_shadow[3]=k3;
}
void fpga_kbd_set(uint8_t kbcode, int pressed) {
    if (kbcode > 63) return;
    uint16_t *w = &s_kbd_shadow[kbcode >> 4];
    uint16_t m = (uint16_t)(1u << (kbcode & 15));
    if (pressed) *w |= m; else *w &= (uint16_t)~m;
}
void fpga_kbd_clear_all(void) { memset(s_kbd_shadow, 0, sizeof s_kbd_shadow); }
void fpga_kbd_flush(void) {
    fpga_kbd_matrix_write(s_kbd_shadow[0], s_kbd_shadow[1], s_kbd_shadow[2], s_kbd_shadow[3]);
}
void fpga_kbd_special(int shift, int ctrl, int brk) {
    uint16_t v = 0;
    if (shift) v |= (uint16_t)(1u<<KBD_SPECIAL_SHIFT_BIT);
    if (ctrl)  v |= (uint16_t)(1u<<KBD_SPECIAL_CTRL_BIT);
    if (brk)   v |= (uint16_t)(1u<<KBD_SPECIAL_BREAK_BIT);
    fpga_reg_write(REG_KBD_SPECIAL, v);
}

void     fpga_console_inject(uint16_t bits) { fpga_reg_write(REG_CONSOLE_INJECT, bits); }
uint16_t fpga_console_phys_read(void)       { return fpga_reg_read(REG_CONSOLE_PHYS); }

void fpga_joy_write(int pair, uint16_t a, uint16_t b) {
    uint16_t v = (uint16_t)(((a & JOY_FIELD_MASK) << JOY_A_SHIFT) |
                            ((b & JOY_FIELD_MASK) << JOY_B_SHIFT));
    fpga_reg_write(pair ? REG_JOY23 : REG_JOY01, v);
}
uint16_t fpga_joy_phys_read(int pair) {
    return fpga_reg_read(pair ? REG_JOY23_PHYS : REG_JOY01_PHYS);
}

/* Manual single-channel writes to the DMA target registers — test only.
 * Not used in the normal path (DMA owns these). Masked to the FPGA's 12 bits. */
void fpga_paddle_adc_write(unsigned chan, uint16_t value12) {
    if (chan >= FPGA_PADDLE_ADC_COUNT) return;
    fpga_reg_write((enum fpga_reg_index)(REG_PADDLE_ADC0 + chan), (uint16_t)(value12 & 0x0fffu));
}
void fpga_audio_adc_write(unsigned chan, uint16_t value12) {
    if (chan >= FPGA_AUDIO_ADC_COUNT) return;
    fpga_reg_write((enum fpga_reg_index)(REG_AUDIO_ADC0 + chan), (uint16_t)(value12 & 0x0fffu));
}

void fpga_freeze_addr(uint16_t addr) { fpga_reg_write(REG_FREEZE_ADDR, addr); }
void fpga_freeze_data_ctrl(uint8_t data, int rd_, int wr_, int match) {
    uint16_t v = data;
    if (rd_)   v |= (uint16_t)(1u<<FREEZE_READ_BIT);
    if (wr_)   v |= (uint16_t)(1u<<FREEZE_WRITE_BIT);
    if (match) v |= (uint16_t)(1u<<FREEZE_MATCH_BIT);
    fpga_reg_write(REG_FREEZE_DATA_CTRL, v);
}

/* ---- Atari window block copy ------------------------------------------
 * One 16-bit FSMC slot per Atari address (contract v0.9, §8).
 *
 * Each Atari byte address 0x0000..0xFFFF maps to halfword offset `addr` in
 * fixed-region slot 000 so FSMC_A[15:0] carries all 16 Atari address bits
 * without relying on FSMC_NBL (which STM32F407 always drives 00 on reads).
 *
 * Writes: 8-bit byte write (STRB) to the even byte of word `addr`
 * (FPGA_ATARI_BYTE_W(addr)), driving FSMC_NBL="10" so the RTL issues a single
 * 8-bit Atari write at `addr` without touching `addr + 1`.
 *
 * Reads: 16-bit halfword read (LDRH) of FPGA_ATARI_WORD[addr] returns the live
 * Atari byte in bits [7:0] and the cached write-only custom-chip register
 * (CACHE_GTIA/POKEY/ANTIC) in bits [15:8]. */
static void atari_copy_to(uint32_t off, const uint8_t *buf, size_t len) {
    volatile uint8_t *b = FPGA_ATARI_BYTE_W(off);
    for (size_t i = 0; i < len; i++) b[i << 1] = buf[i];
}
static void atari_copy_from(uint32_t off, uint8_t *buf, size_t len) {
    volatile const uint16_t *w = FPGA_ATARI_WORD + off;
    for (size_t i = 0; i < len; i++) buf[i] = (uint8_t)w[i];
}

fpga_status_t fpga_atari_write(uint32_t off, const void *src, size_t len) {
    if (off > FPGA_WIN_ATARI_BYTES || len > FPGA_WIN_ATARI_BYTES - off) return FPGA_ERR_RANGE;
    const uint8_t *s = (const uint8_t *)src;
    lock();
    atari_copy_to(off, s, len);
    unlock();
    return FPGA_OK;
}
fpga_status_t fpga_atari_read(uint32_t off, void *dst, size_t len) {
    if (off > FPGA_WIN_ATARI_BYTES || len > FPGA_WIN_ATARI_BYTES - off) return FPGA_ERR_RANGE;
    uint8_t *d = (uint8_t *)dst;
    lock();
    atari_copy_from(off, d, len);
    unlock();
    return FPGA_OK;
}

fpga_status_t fpga_atari_write8(uint32_t addr, uint8_t value) {
    if (addr >= FPGA_WIN_ATARI_BYTES) return FPGA_ERR_RANGE;
    *FPGA_ATARI_BYTE_W(addr) = value;
    return FPGA_OK;
}
fpga_status_t fpga_atari_read8(uint32_t addr, uint8_t *out) {
    if (addr >= FPGA_WIN_ATARI_BYTES || !out) return FPGA_ERR_RANGE;
    *out = (uint8_t)FPGA_ATARI_WORD[addr];
    return FPGA_OK;
}
fpga_status_t fpga_atari_fill8(uint32_t addr, uint8_t value, size_t len) {
    if (addr > FPGA_WIN_ATARI_BYTES || len > FPGA_WIN_ATARI_BYTES - addr) return FPGA_ERR_RANGE;
    lock();
    volatile uint8_t *b = FPGA_ATARI_BYTE_W(addr);
    for (size_t i = 0; i < len; i++) b[i << 1] = value;
    unlock();
    return FPGA_OK;
}

/* Custom-chip write mirror: returned in bits [15:8] of FPGA_ATARI_WORD[addr].
 * Single halfword read is atomic and needs no lock. */
fpga_status_t fpga_atari_mirror_read8(uint32_t addr, uint8_t *out) {
    if (addr >= FPGA_WIN_ATARI_BYTES || !out) return FPGA_ERR_RANGE;
    *out = (uint8_t)(FPGA_ATARI_WORD[addr] >> 8);
    return FPGA_OK;
}
fpga_status_t fpga_atari_mirror_read(uint32_t addr, void *dst, size_t len) {
    if (addr > FPGA_WIN_ATARI_BYTES || len > FPGA_WIN_ATARI_BYTES - addr) return FPGA_ERR_RANGE;
    uint8_t *d = (uint8_t *)dst;
    volatile const uint16_t *w = FPGA_ATARI_WORD + addr;
    for (size_t i = 0; i < len; i++) d[i] = (uint8_t)(w[i] >> 8);
    return FPGA_OK;
}

/* IRQ accessors are deliberately lock-free: they are called from the EXTI ISR
 * and ThreadX cannot detect ISR context. tx_mutex_get() there would suspend
 * the preempted thread on a mutex it may already hold -> deadlock. These four
 * registers need no read-modify-write, so a single halfword access is atomic. */
void     fpga_irq_enable(uint16_t mask) { wr(REG_IRQ_ENABLE, mask); }
uint16_t fpga_irq_enabled(void)         { return rd(REG_IRQ_ENABLE); }
uint16_t fpga_irq_pending(void)         { return rd(REG_IRQ_PENDING); }
void     fpga_irq_clear(uint16_t bits)  { wr(REG_IRQ_CLEAR, (uint16_t)(~bits & 0x1F)); } /* W0C keep-mask */

int fpga_sio_rx_empty(void) {
    uint16_t st = urd(SIO_RX_FIFO);
    /* Hardware invariant: a valid RX FIFO status always has at least one of
     * EMPTY (bit 8), FULL (bit 9), or COUNT (bits 7:0) non-zero. Reading
     * 0x0000 indicates a bus/pipeline fault (e.g. 0-cycle SIO read in
     * fsmc_adaptor); treat as empty so the high-priority drive thread never
     * spins forever starving boot/menu threads. */
    if ((st & (SIO_FIFO_EMPTY | SIO_FIFO_FULL | SIO_FIFO_COUNT_M)) == 0u) return 1;
    return (st & SIO_FIFO_EMPTY) != 0;
}
uint16_t fpga_sio_rx_count(void) { return urd(SIO_RX_FIFO) & SIO_FIFO_COUNT_M; }
int fpga_sio_tx_empty(void) { return (urd(SIO_TX_FIFO) & SIO_FIFO_EMPTY) != 0; }
int fpga_sio_tx_full(void)  { return (urd(SIO_TX_FIFO) & SIO_FIFO_FULL) != 0; }
uint16_t fpga_sio_tx_count(void) { return urd(SIO_TX_FIFO) & SIO_FIFO_COUNT_M; }
int fpga_sio_getw(uint16_t *out) {
    if (fpga_sio_rx_empty()) return 0;
    *out = (uint16_t)(urd(SIO_RX) & 0x7fffu);
    return 1;
}
int fpga_sio_getc(uint8_t *out) {
    uint16_t w;
    if (!fpga_sio_getw(&w)) return 0;
    *out = (uint8_t)(w & 0xffu);
    return 1;
}
int fpga_sio_putc(uint8_t c) {
    if (fpga_sio_tx_full()) return 0;
    uwr(SIO_TX, c);
    return 1;
}
void fpga_sio_set_divisor(uint8_t d) { uwr(SIO_DIVISOR, d); }
uint8_t fpga_sio_get_rx_divisor(void) { return (uint8_t)(urd(SIO_DIVISOR) & 0xffu); }
uint16_t fpga_sio_framing_errors(void) { return urd(SIO_FRAMING_ERR) & 0x3u; }

/* ---- RAM apertures ---- */
/* Extension registers are write-only on the FPGA, so shadow them here to answer
 * the get/phys_base queries without reading back bus floats. */
static uint8_t s_aperture_ext[2];   /* [0]=aperture 1, [1]=aperture 2 */
void fpga_aperture_set_ext(int aperture, uint8_t ext) {
    int i = (aperture == 2) ? 1 : 0;
    s_aperture_ext[i] = ext;
    fpga_reg_write(i ? REG_APERTURE2_EXT : REG_APERTURE1_EXT, ext);
}
uint8_t fpga_aperture_get_ext(int aperture) {
    return s_aperture_ext[(aperture == 2) ? 1 : 0];
}
uint32_t fpga_aperture_phys_base(int aperture) {
    return ((uint32_t)fpga_aperture_get_ext(aperture)) << 22;
}

/* Bank the window so offset 0 sits on phys_word, and return the window byte
 * offset of phys_word. The low 22 bits of the physical word address are the
 * window word offset (contract §2.2: phys = EXT[7:0] & FSMC_A21..A0). */
uint32_t fpga_aperture_seek(int aperture, uint32_t phys_word) {
    int i = (aperture == 2) ? 1 : 0;
    uint32_t limit_words = (i ? FPGA_WIN_APERTURE2_BYTES : FPGA_WIN_APERTURE1_BYTES) / 2u;
    uint32_t off_word = phys_word & 0x3FFFFFu;
    fpga_aperture_set_ext(aperture, (uint8_t)(phys_word >> 22));
    if (off_word >= limit_words) return 0xFFFFFFFFu;
    return off_word * 2u;
}

/* Re-assert the extension inside the lock, then stream. The re-assert costs one
 * halfword write per call and buys two things: a data call is correct on its
 * own, and a set_ext()+data pair cannot be re-banked by another thread in
 * between. */
static fpga_status_t ap_access(int aperture, uint32_t off, uint8_t *buf,
                               size_t len, int to_fpga) {
    int i = (aperture == 2) ? 1 : 0;
    uint32_t limit = i ? FPGA_WIN_APERTURE2_BYTES : FPGA_WIN_APERTURE1_BYTES;
    if (off > limit || len > limit - off) return FPGA_ERR_RANGE;
    volatile uint8_t  *b = i ? FPGA_APERTURE2_ADDR8  : FPGA_APERTURE1_ADDR8;
    volatile uint16_t *w = i ? FPGA_APERTURE2_ADDR   : FPGA_APERTURE1_ADDR;
    lock();
    wr(i ? REG_APERTURE2_EXT : REG_APERTURE1_EXT, s_aperture_ext[i]);
    while (len && (off & 1u)) {
        if (to_fpga) b[off] = *buf; else *buf = b[off];
        off++; buf++; len--;
    }
    while (len >= 2) {
        if (to_fpga) w[off >> 1] = (uint16_t)(buf[0] | ((uint16_t)buf[1] << 8));
        else { uint16_t v = w[off >> 1]; buf[0] = (uint8_t)v; buf[1] = (uint8_t)(v >> 8); }
        off += 2; buf += 2; len -= 2;
    }
    if (len) { if (to_fpga) b[off] = *buf; else *buf = b[off]; }
    unlock();
    return FPGA_OK;
}

fpga_status_t fpga_aperture_write(int aperture, uint32_t off, const void *src, size_t len) {
    return ap_access(aperture, off, (uint8_t *)src, len, 1);
}
fpga_status_t fpga_aperture_read(int aperture, uint32_t off, void *dst, size_t len) {
    return ap_access(aperture, off, (uint8_t *)dst, len, 0);
}
fpga_status_t fpga_aperture_write8(int aperture, uint32_t off, uint8_t value) {
    return ap_access(aperture, off, &value, 1, 1);
}
fpga_status_t fpga_aperture_read8(int aperture, uint32_t off, uint8_t *out) {
    if (!out) return FPGA_ERR_RANGE;
    return ap_access(aperture, off, out, 1, 0);
}
fpga_status_t fpga_aperture_fill8(int aperture, uint32_t off, uint8_t value, size_t len) {
    int i = (aperture == 2) ? 1 : 0;
    uint32_t limit = i ? FPGA_WIN_APERTURE2_BYTES : FPGA_WIN_APERTURE1_BYTES;
    if (off > limit || len > limit - off) return FPGA_ERR_RANGE;
    volatile uint8_t *b = i ? FPGA_APERTURE2_ADDR8 : FPGA_APERTURE1_ADDR8;
    lock();
    wr(i ? REG_APERTURE2_EXT : REG_APERTURE1_EXT, s_aperture_ext[i]);
    for (size_t n = 0; n < len; n++) b[off + n] = value;
    unlock();
    return FPGA_OK;
}
fpga_status_t fpga_aperture_write_bytes(int aperture, uint32_t off, const void *src, size_t len) {
    int i = (aperture == 2) ? 1 : 0;
    uint32_t limit = i ? FPGA_WIN_APERTURE2_BYTES : FPGA_WIN_APERTURE1_BYTES;
    if (off > limit || len > limit - off || (!src && len > 0)) return FPGA_ERR_RANGE;
    volatile uint8_t *b = i ? FPGA_APERTURE2_ADDR8 : FPGA_APERTURE1_ADDR8;
    const uint8_t *s = (const uint8_t *)src;
    lock();
    wr(i ? REG_APERTURE2_EXT : REG_APERTURE1_EXT, s_aperture_ext[i]);
    for (size_t n = 0; n < len; n++) b[off + n] = s[n];
    unlock();
    return FPGA_OK;
}

#endif /* FPGA_BUS_STM32 */

