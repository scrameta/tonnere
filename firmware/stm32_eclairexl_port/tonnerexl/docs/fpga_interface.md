# TonnereXL — STM32 ↔ FPGA interface contract

**Status:** DRAFT v0.9 · **Owner:** firmware (STM32 side) · **Consumer:** FSMC adaptor RTL (FPGA side)

Authoritative contract between the STM32F407 firmware and the FPGA FSMC adaptor.
The firmware `fpga_bus` HAL implements exactly what is written here; the RTL must
match it. To change a field, change *this document first*, bump the version, then
both sides. **TODO(mark)** marks values the RTL/board decides.

## Changes v0.8 → v0.9 (Atari window mapped 1 byte per 16-bit FSMC halfword)

- On STM32F407 16-bit FSMC (RM0090 §36.5.2), `FSMC_NBL[1:0]` is **always driven
  `"00"` on reads** and CPU `HADDR[0]` is not wired to the FPGA (`FSMC_A[0]` =
  `HADDR[1]`), so byte-packed addressing cannot distinguish odd vs even Atari
  read addresses or select a byte read cycle.
- Fixed-region slot `000` (`0x60F0_0000 .. 0x60F1_FFFF`, 64K words = 128 KB) now
  maps **one Atari byte address per 16-bit FSMC halfword** (`0x60F0_0000 + 2*a`),
  putting all 16 Atari address bits directly on `FSMC_A[15:0]`:
  - **Write** `*FPGA_ATARI_BYTE_W(a) = val` (8-bit `STRB` to even byte `2*a`):
    drives `FSMC_NBL = "10"` so the RTL executes a single 8-bit Atari write of
    `val` at `a` (even or odd) without touching `a + 1`.
  - **Read** `w = FPGA_ATARI_WORD[a]` (16-bit `LDRH`): returns the live Atari
    byte in `w[7:0]` and the cached write-only custom-chip register (`CACHE_GTIA`
    / `CACHE_POKEY` / `CACHE_ANTIC`, or `0xFF` elsewhere) in `w[15:8]`.
- Fixed-region slot `001` (`FPGA_WIN_ATARI_MIRROR`) is removed and returned to
  the spare pool; `fpga_atari_mirror_read*()` reads the high byte of
  `FPGA_ATARI_WORD[addr]` from slot `000`.

## Changes v0.7 → v0.8 (Atari window is byte-access only, both directions)

- The Atari memory window has **no 16-bit cycle in either direction**. It always
  had none for writes in spirit; now reads are defined the same way. Reason is
  the core: every read is answered in `MEMORY_DATA(7 downto 0)`, so a halfword
  read had no defined high half (§8).
- The RTL answers an 8-bit read by **repeating the byte onto both byte lanes**,
  so a byte read is valid at any address parity. Before this, an odd-parity byte
  read sampled lane `D[15:8]` and got the write cache.
- 8-bit writes keep taking their lane from `ACTION_ADDR_L`; the capture stage now
  duplicates the driven lane so the write side no longer assumes the payload sits
  in `D(7 downto 0)`.
- Fixed-region slot `001` is decoded as the **read-only custom-chip write mirror**
  (upper half of the core's answer); §2.3 and §8.
- The RTL does **not** reject a halfword access to this window. Enforcement is
  firmware-side: `fpga_bus_map.h` provides no `uint16_t` view of the window and
  `fpga_bus_stm32.c` copies byte-by-byte.

## Changes v0.6 → v0.7 (paddle ADC stream: interleaved dummy rank, 16 registers)

- IRQ line electricals pinned down (previously unspecified; firmware had guessed
  active-high): `FPGA_IRQ` is **open-drain, active-low** — `'0'` when asserted,
  `'Z'` otherwise, external pull-up — so the STM32 must arm EXTI on the
  **falling** edge. §6 updated.

- The paddle ADC DMA stream now writes **sixteen** consecutive registers,
  `PADDLE_ADC0`–`PADDLE_ADC15` (indices 31–46). The STM32 scan sequence is 16
  ranks with a dummy rank before every paddle, so slots alternate dummy (even)
  / paddle (odd); **paddle r = `PADDLE_ADC(2r+1)`**. Reason is measured on
  hardware: back-to-back paddle conversions bleed - the ADC sample-and-hold
  cap carries the previous channel's charge onto the next, high-impedance pot
  node - and the interleaved dummy resets it. Full-sequence scan period
  doubles (~24 us at current settings); accepted.
- Slot order is defined by **Atari paddle input number** (0…3 = the four
  POTI lines of front ports 1/2, 4…7 = console pots). Which STM32 ADC, channel
  and scan rank carries each input is firmware's choice - the FPGA only sees
  slot writes in this order.
- `AUDIO_ADC0`–`AUDIO_ADC3` therefore **move from indices 39–42 to 47–50**
  (byte base `0x60FE_004E` → `0x60FE_005E`). Audio semantics are unchanged.

## Changes v0.5 → v0.6 (audio ADC DMA stream)

- Added four consecutive write-only registers, `AUDIO_ADC0`–`AUDIO_ADC3`, for
  a second STM32 ADC regular sequence streamed directly to the FPGA by DMA.
- Audio sampling is timer-triggered at nominal **44.1 kHz per channel**. One
  timer trigger starts one four-rank ADC scan; the four conversions then produce
  four DMA/FSMC writes to `AUDIO_ADC0`…`AUDIO_ADC3`.
- The audio ADC must use **single-sequence / external-triggered operation**
  (`CONT=0`), not continuous conversion mode. Otherwise the first timer trigger
  would start an uncontrolled free-running scan.
- Added the DMA contract for the audio stream: four 16-bit writes, `MINC=1`,
  `NDTR=4`, circular mode, continuous ADC DMA requests (`DDS=1`), no normal
  half/full-transfer interrupts, and FIFO explicitly enabled at 1/4-full.
- ADC instance is board-pin dependent (**TODO(mark)**: confirm ADC2 or ADC3).
  Firmware must choose a non-conflicting DMA2 stream/channel supported by RM0090.

## Changes v0.4 → v0.5 (paddle ADC DMA + POT_RESET IRQ)

- Added eight consecutive write-only registers, `PADDLE_ADC0`–`PADDLE_ADC7`,
  as the destination of the STM32 ADC1→DMA2→FSMC circular stream. Each write
  carries one right-aligned 12-bit raw ADC sample; the register address identifies
  the ADC rank/channel.
- Physical paddle threshold detection moves into the FPGA. The FPGA compares each
  raw ADC write against one common threshold and updates the corresponding internal
  POT channel state; there is no per-sample CPU processing.
- `PADDLE01`/`PADDLE23` are retained as the legacy packed 8-bit paddle-value path;
  the new physical 8-channel ADC stream does not use them.
- Added IRQ source bit 4 for the **falling edge of `POT_RESET`**. `POTGO` rising
  starts the drive-low/discharge phase; `POT_RESET` falling ends it and tells
  firmware to return the eight paddle GPIOs to analogue mode.

## Changes v0.3 → v0.4 (addressing)

Replaced the flat three-region byte-offset map with an **aperture-banked**
scheme (§2), because the physical space (2 GiB) far exceeds the STM32's 16 MB
FSMC reach. FSMC A22..A19 select between two banked RAM apertures (8 MB + 7 MB,
each with an 8-bit extension register giving physical A29..A22) and a fixed
1 MB region (`A22..A19 = 1111`) that is never banked and holds the registers,
SIO handler, and Atari window — so the aperture extension registers can never be
banked out of reach. Added `APERTURE1_EXT`/`APERTURE2_EXT`. Addresses are now
quoted in word units; memory sizes in bytes.

## Changes v0.2 → v0.3 (from RTL-implementation review)

- **Joysticks now inject/phys** like console: added `JOY01_PHYS`/`JOY23_PHYS`
  read registers. Physical joystick ports are wired to the FPGA (`inout`); the
  FPGA ORs injected + physical into PORTA/PORTB → GTIA, and firmware can read the
  raw physical state.
- **Resets collapsed.** The only real difference between warm and cold start is
  RAM contents, and CONSOLE-reset duplicated CONTROL-reset. Now a **single reset
  level bit** in CONTROL (firmware toggles low/high). RAM clear is done by
  FSMC→RAM DMA writes, not a reset variant. Dropped: warm/cold distinction,
  cold-reset strobe, CONSOLE reset key.
- **TURBO_DRIVE dropped.** The SIO handler lives *in* the FSMC adaptor RTL and
  negotiates turbo in-protocol; no register needed.
- **Shift/Ctrl/Break** are NOT in the 64-key matrix (they're the KR2 column,
  handled separately in the RTL keyboard-response logic). New `KBD_SPECIAL`
  register holds these 3 bits, kept separate from console keys (console keys and
  physical keyboard keys are distinct on the Atari).
- **SIO region** renamed from "UART" to "SIO handler" — it *is* the in-RTL SIO
  handler (`sio_handler.vhdl`), a 6-register byte-FIFO block. Interface unchanged.

## 1. Physical bus

| Property | Value | Notes |
| --- | --- | --- |
| Interface | FSMC/FMC Bank1, NE1 | Base `0x6000_0000`. |
| Data width | 16-bit | Native; no register exceeds 16 bits. |
| Access type | Async SRAM, NWAIT-capable | |
| IRQ | one FPGA→STM32 line | PG12, EXTI15_10. Open-drain, active-low (external pull-up); assert edge = falling. |

`FPGA_BUS_BASE` is a single compile-time constant in `Platform/fpga_bus_map.h`.

## 2. Address model

Addresses in this document are **word addresses** (what the FPGA decodes on its
23 FSMC address lines). Memory *sizes* are given in bytes (what people expect);
the bus is 16-bit, so 1 word = 2 bytes.

### 2.0 Two views of the bus

- **STM32 side:** FSMC Bank1 NE1 at CPU base `0x6000_0000`. Firmware pointers are
  `0x6000_0000 + byte offset`.
- **FPGA side:** when NE1 is asserted the FPGA sees only the offset within the
  bank, on 23 word-address lines **FSMC A22..A0** (8M words = 16 MB byte reach).
  The `0x6000_0000` base never reaches the FPGA. On a 16-bit bus the STM32 does
  not drive external A0; FSMC A0 already means "word 1", so decode in word units.

### 2.1 The aperture-banked physical map

The FPGA has a flat physical space of **word addresses A0–A29** (1 Giword =
2 GiB byte) holding all RAM and the registers, split into **64 blocks** of
2^24 words (32 MB byte) each, selected by physical `A29..A24`. The top block
(block 63, `A29..A24 = 111111`) is the **fixed region**, further split 8 ways by
`A21..A19`.

The STM→FPGA conversion is: `phys(21:0) = FSMC(21:0)`; `phys(29:22) =
APERTURE1_EXT` if FSMC A22=0, else `APERTURE2_EXT` — **except** when FSMC A22=1
and FSMC(21:19)=`111`, where `phys(29:24)` is forced all-ones and `phys(23:19)`
to `00000`, deterministically landing the access at the base of block 63
regardless of `APERTURE2_EXT`. That determinism is what makes the fixed region
unbankable: the override ignores the extension register, so the registers can
never be banked out of reach. Note the override also clears `phys(21:19)` to 0,
freeing `phys(18:16)` (a straight passthrough of FSMC A18:A16) to select the
slot within the fixed region — the trigger bits and the slot-select bits are
deliberately different, so they don't collide.

| Physical word | Size (byte) | Block(s) `A29:A24` | Contents |
| --- | --- | --- | --- |
| `0x0000_0000 … 0x07FF_FFFF` | 256 MiB | `000000`–`000111` (8) | SDRAM |
| `0x0800_0000 …` | 32 MiB | `001000` | SRAM1 |
| `0x0900_0000 …` | 32 MiB | `001001` | SRAM2 |
| `0x0A00_0000 …` | 32 MiB | `001010` | ROM |
| … | | | (room to grow) |
| `0x3F00_0000 … 0x3FFF_FFFF` | 32 MiB | `111111` (block 63) | **Fixed region**: Atari / SIO / registers (§2.3) |

The STM32's 23 FSMC lines (16 MB reach) can't see 2 GiB directly, so the big RAM
is reached through **banked apertures**. FSMC A22..A19 select the aperture; each
aperture supplies the high physical bits (A29..A22) from an 8-bit **extension
register**, and FSMC A21..A0 give the offset within it:

| FSMC A22..A19 | Aperture | Intra-window (FSMC) | Window size | High phys bits |
| --- | --- | --- | --- | --- |
| `0xxx` | **Aperture 1** | A21..A0 | 4M word / 8 MB | `EXT1[7:0]` → phys A29..A22 |
| `1000`–`1110` | **Aperture 2** | A21..A0 (top 1/8 removed) | 3.5M word / 7 MB | `EXT2[7:0]` → phys A29..A22 |
| `1111` | **Fixed region** | A18..A0 | 512K word / 1 MB | fixed at top of map — NOT banked |

Physical word address formed for a RAM access:

```
Aperture 1 (A22=0):        phys = EXT1[7:0] & FSMC_A21..A0
Aperture 2 (A22=1,≠1111):  phys = EXT2[7:0] & FSMC_A21..A0
Fixed     (A22..A19=1111): phys = (top-of-map) & FSMC_A18..A0
```

**Two apertures** let the STM32 keep two windows open at once (e.g. source and
destination of a copy) without re-banking between accesses. The STM32 working
set is ≤ 2 MB (usually < 256 KB), so a single aperture position covers any one
chunk and re-banking is infrequent.

**Why a fixed region (the lockout fix).** If the registers lived only inside a
banked aperture, banking that aperture away would make the extension registers
themselves unreachable — with no way back except reset. So the top 1/8 of the
FSMC map (`A22..A19 = 1111`) is a **fixed, unbanked** window onto the top 1 MB of
the physical map, where the registers, SIO handler, and Atari window live. That
window is always reachable, so the aperture extension registers can never lock
themselves out. This is why the registers + Atari window sit together at the top
of the physical map — one fixed 1 MB window must cover them all.

### 2.2 Aperture extension registers

Each aperture's 8 high physical bits come from an extension register in the
fixed region:

| Register | Meaning |
| --- | --- |
| `APERTURE1_EXT` | phys A29..A22 for Aperture 1 (8 bits) |
| `APERTURE2_EXT` | phys A29..A22 for Aperture 2 (8 bits) |

Set the extension, then stream the aperture window. The fixed region needs no
extension register (its target is hardwired).

### 2.3 Fixed-region layout (block 63, always reachable)

Block 63 (`A29..A24 = 111111`) is the fixed region. The conversion clears
`A23..A19` to 0, so the slot is selected by `A18..A16` (a passthrough of FSMC
A18:A16 — free bits, distinct from the `(21:19)` trigger). Each slot is 64K
words wide (`A15..A0`). Physical addresses in the linear FPGA space:

| A18:A16 | Slot | Phys word | Within-slot | Size |
| --- | --- | --- | --- | --- |
| `000` | Atari 64 KB window (16-bit word/byte, §8) | `0x3F00_0000` | A15:A0 | 64K words / 128 KB |
| `110` | SIO handler (§7) | `0x3F06_0000` | A2:A0 | 6 words |
| `111` | Register file (§3–§6) | `0x3F07_0000` | A5:A0 | 51 words |
| others | reserved (NO_SELECT) | | — | — |

The device selects (`DMA_SELECT` / `SIO_SELECT` / `REG_SELECT` / `NO_SELECT`)
are driven from this decode: the Atari-window slot goes to the RAM/DMA path,
SIO and Registers to their handlers, and any other `A18:A16` in block 63 is
`NO_SELECT`.

Slots are generously sized (64K words each) — the Atari window fills its slot
(one 16-bit word per Atari byte address), while the SIO handler and register
file use a handful of words at the base of theirs. Five slots are spare for
future growth.

### 2.4 Register indices

Registers are addressed by their index within the register file (word offset
inside the fixed region). Index *n* below:

| idx | acc | register |
| ---:| --- | --- |
| 0 | R | IFACE_MAGIC |
| 1 | R | IFACE_VERSION |
| 2 | W | CONTROL |
| 3 | W | RAMCONFIG |
| 4 | W | PERFORMANCE |
| 5 | W | CART |
| 6 | W | VIDEO |
| 7 | W | KBD0 |
| 8 | W | KBD1 |
| 9 | W | KBD2 |
| 10 | W | KBD3 |
| 11 | W | KBD_SPECIAL |
| 12 | W | CONSOLE_INJECT |
| 13 | R | CONSOLE_PHYS |
| 14 | W | JOY01 |
| 15 | W | JOY23 |
| 16 | R | JOY01_PHYS |
| 17 | R | JOY23_PHYS |
| 18 | W | PADDLE01 |
| 19 | W | PADDLE23 |
| 20 | W | FREEZE_ADDR |
| 21 | W | FREEZE_DATA_CTRL |
| 22 | RW | IRQ_ENABLE |
| 23 | R | IRQ_PENDING |
| 24 | W1C | IRQ_CLEAR |
| 25 | RW | DEBUG0 |
| 26 | RW | DEBUG1 |
| 27 | RW | DEBUG2 |
| 28 | RW | DEBUG3 |
| 29 | W | APERTURE1_EXT (phys A29..A22 for aperture 1) |
| 30 | W | APERTURE2_EXT (phys A29..A22 for aperture 2) |
| 31 | W | PADDLE_ADC0 (slot 0: dummy, value unused) |
| 32 | W | PADDLE_ADC1 (slot 1: paddle 0, bits 11:0) |
| 33 | W | PADDLE_ADC2 (slot 2: dummy, value unused) |
| 34 | W | PADDLE_ADC3 (slot 3: paddle 1, bits 11:0) |
| 35 | W | PADDLE_ADC4 (slot 4: dummy, value unused) |
| 36 | W | PADDLE_ADC5 (slot 5: paddle 2, bits 11:0) |
| 37 | W | PADDLE_ADC6 (slot 6: dummy, value unused) |
| 38 | W | PADDLE_ADC7 (slot 7: paddle 3, bits 11:0) |
| 39 | W | PADDLE_ADC8 (slot 8: dummy, value unused) |
| 40 | W | PADDLE_ADC9 (slot 9: paddle 4, bits 11:0) |
| 41 | W | PADDLE_ADC10 (slot 10: dummy, value unused) |
| 42 | W | PADDLE_ADC11 (slot 11: paddle 5, bits 11:0) |
| 43 | W | PADDLE_ADC12 (slot 12: dummy, value unused) |
| 44 | W | PADDLE_ADC13 (slot 13: paddle 6, bits 11:0) |
| 45 | W | PADDLE_ADC14 (slot 14: dummy, value unused) |
| 46 | W | PADDLE_ADC15 (slot 15: paddle 7, bits 11:0) |
| 47 | W | AUDIO_ADC0 (raw audio ADC rank/channel 0, bits 11:0) |
| 48 | W | AUDIO_ADC1 (raw audio ADC rank/channel 1, bits 11:0) |
| 49 | W | AUDIO_ADC2 (raw audio ADC rank/channel 2, bits 11:0) |
| 50 | W | AUDIO_ADC3 (raw audio ADC rank/channel 3, bits 11:0) |

The extension registers are write-only; firmware shadows their values.
Firmware: `fpga_aperture_set_ext(aperture, ext)` / `fpga_aperture_get_ext`.

SIO handler (word offsets 0–5 within its part of the fixed region) — matches
`sio_handler.vhdl`:

| off | acc | register |
| ---:| --- | --- |
| 0 | W | SIO_TX (transmit byte) |
| 1 | R | SIO_TX_FIFO (full@9 empty@8 count7:0) |
| 2 | R | SIO_RX (data14:0; read advances) |
| 3 | R | SIO_RX_FIFO (full@9 empty@8 count7:0) |
| 4 | W | SIO_DIVISOR (applied after tx done) |
| 5 | R | SIO_FRAMING_ERR (serial@0 command@1, auto-clear) |

Atari window: 32K words / 64 KB, 16-bit cells, within the fixed region.

## 3. Register map

### Identity (R)
`IFACE_MAGIC` (strawman `0x584C`, **TODO(mark)**), `IFACE_VERSION` (`0x0001`, see §9).

### Machine control (W)

| Reg | Bits |
| --- | --- |
| `CONTROL` | reset@0 (**level** — SW toggles low/high), pause@1, freezer-enable@2, atari800-mode@3 |
| `RAMCONFIG` | RAM config (bits 2:0) |
| `PERFORMANCE` | 6502 speed/turbo (bits 5:0), VBL-restrict-turbo@8 |
| `CART` | cartridge type (bits 5:0) |
| `VIDEO` | mode (2:0), PAL@4, scanlines@5, composite-sync@6 |

`CONTROL.reset` drives the 6502 reset line directly (this is the RESET key /
system reset). There is no separate cold/warm bit — a cold start is
"clear RAM via DMA, then pulse reset"; a warm start is "pulse reset".

### Keyboard (W)

| Reg | Meaning |
| --- | --- |
| `KBD0`–`KBD3` | 64-key matrix, bit *n* = KBCODE *n* (**TODO(mark): confirm scan order**) |
| `KBD_SPECIAL` | shift@0, ctrl@1, break@2 — the KR2 non-matrix keys |

Shift/Ctrl/Break drive the RTL's `KEYBOARD_SHIFT/CONTROL/BREAK` signals, which
the keyboard-response logic asserts on scan columns `00`(break)/`10`(shift)/
`11`(ctrl). They are NOT matrix positions.

### Console keys — inject/phys (Start/Select/Option)

| Reg | Acc | Meaning |
| --- | --- | --- |
| `CONSOLE_INJECT` | W | inject Start@0/Select@1/Option@2 |
| `CONSOLE_PHYS` | R | physical console switch state (same layout) |

FPGA ORs injected + physical into GTIA. (Reset is NOT a console key — see CONTROL.)

### Joysticks — inject/phys (digital)

| Reg | Acc | Meaning |
| --- | --- | --- |
| `JOY01` | W | inject joystick 0 (bits 4:0) + joystick 1 (bits 12:8); each 4 dir + 1 trigger |
| `JOY23` | W | inject joystick 2 + joystick 3 |
| `JOY01_PHYS` | R | physical joystick ports 0 + 1 (same layout) |
| `JOY23_PHYS` | R | physical joystick ports 2 + 3 |

Physical joystick ports are wired to the FPGA (`inout`). The FPGA ORs injected +
physical into PORTA/PORTB → GTIA (mirroring the console inject/phys model), and
firmware can read the raw physical port state — so USB joysticks (injected from
the STM32) and real Atari joysticks coexist.

### Paddles

`PADDLE01`, `PADDLE23` are retained as the legacy packed 8-bit paddle-value
write path (two 8-bit axes per register). They are **not** used for the new
physical 8-channel ADC path below.

#### Physical paddle ADC stream (W; DMA target)

`PADDLE_ADC0`–`PADDLE_ADC15` are sixteen consecutive 16-bit write-only
registers. They are deliberately contiguous so the STM32 DMA can stream its
ADC scan directly into the FPGA with `MINC=1`, `NDTR=16`, and circular mode.
The scan interleaves one **dummy conversion** before every paddle, so slots
alternate dummy/paddle:

```text
scan rank 1  (dummy)  -> PADDLE_ADC0   (slot 0)
scan rank 2  (paddle 0)  -> PADDLE_ADC1   (slot 1)
scan rank 3  (dummy)  -> PADDLE_ADC2   (slot 2)
scan rank 4  (paddle 1)  -> PADDLE_ADC3   (slot 3)
...
scan rank 15 (dummy)  -> PADDLE_ADC14  (slot 14)
scan rank 16 (paddle 7)  -> PADDLE_ADC15  (slot 15)
                              |
                              +-- circular DMA wraps back to PADDLE_ADC0
```

The dummy rank is a hardware requirement measured on real boards: back-to-back
paddle conversions bleed - the ADC sample-and-hold cap carries the previous
channel's charge onto the next, high-impedance pot node - and sampling a dummy
channel before every paddle resets it. The dummy slot value is undefined as
far as this interface is concerned; the FPGA must accept the write but must
not use the value for paddle state.

Each transfer is a 16-bit FSMC write. Bits `11:0` contain the right-aligned
12-bit ADC result; bits `15:12` are ignored by the FPGA. With the current fixed
region map, the STM32 register-file byte base is `0x60FE_0000`, so DMA starts at
`PADDLE_ADC0 = 0x60FE_003E` (index 31 × 2 bytes) and increments by one 16-bit
word per conversion through `PADDLE_ADC15 = 0x60FE_005C` (index 46).

**Ordering is load-bearing:** the scan must always contain exactly sixteen
ranks in this dummy/paddle order, and **odd slot 2r+1 carries Atari paddle
input r** (0…3 = POTI lines of front ports 1/2, 4…7 = console pots). Which
STM32 ADC channel and scan rank carries paddle r is firmware's choice, set to
match the board wiring; the FPGA identifies channels purely by write position.
No channel number is carried in the data.

**Scan period:** the interleaved dummy doubles the full-sequence scan period
versus the v0.6 eight-rank scan (~24 us with 3-cycle sample times at the
current ADC clock). POT threshold timing resolution doubles accordingly; this
is accepted against the ~14.5 ms paddle window.

**FPGA threshold handling:** on every **odd-slot** write (`PADDLE_ADC1`, `3`,
…, `15` = paddles 0…7), compare `data[11:0]` against one common paddle threshold.
A sample at or above the threshold updates the corresponding internal POT
channel state for the current paddle cycle. Even (dummy) writes must be
accepted and may be captured for debug, but must not affect POT state.
Threshold state/re-arm is local RTL state associated with the POT cycle; no
per-sample STM32 interrupt or software comparison is required.

The common threshold is the same for all eight channels. Its value is
**`2700`** (12-bit, ≈ 2.2 V on a 3.3 V scale); there are no per-channel
threshold registers in this interface.

**FSMC write requirement:** these sixteen registers are normal, no-wait write
targets. The FPGA must accept them at the configured FSMC write timing and must
not intentionally assert `NWAIT` for these writes. Occasional `NWAIT` on an
unrelated CPU read can temporarily delay the DMA at the shared FSMC bus, so the
firmware should use the DMA FIFO as short-term elasticity.

**Write cadence (firmware side, informative):** the STM32 streams this as one
circular DMA run - ADC continuous conversion, DMA requests continuous (`DDS`),
peripheral→FSMC, 16-bit both sides, `PINC=0`, `MINC=1`, `CIRC=1`, `NDTR=16`,
DMA normal half/full-transfer interrupts disabled, DMA priority very high, DMA
FIFO explicitly enabled with **1/4-full threshold** (do not rely on reset
defaults: DMA resets in Direct Mode, while the `FTH` field itself resets to
1/2-full and is ignored until FIFO mode is enabled). ADC overrun and DMA
transfer/FIFO errors are fault conditions and should be instrumented during
bring-up.

See §6 for the `POTGO` / `POT_RESET` GPIO-drive pacing.

### Audio ADC inputs (W; DMA target)

`AUDIO_ADC0`–`AUDIO_ADC3` are four consecutive 16-bit write-only registers for
the four analogue audio inputs connected to a **different STM32 ADC from the
paddle ADC**.

The interface is deliberately the same pattern as the paddle stream: the STM32
ADC regular sequence and DMA destination order define the channel identity.

```text
audio ADC rank/channel 0  -> AUDIO_ADC0
audio ADC rank/channel 1  -> AUDIO_ADC1
audio ADC rank/channel 2  -> AUDIO_ADC2
audio ADC rank/channel 3  -> AUDIO_ADC3
                              |
                              +-- circular DMA wraps back to AUDIO_ADC0
```

Each transfer is a 16-bit FSMC write. Bits `11:0` contain the right-aligned
12-bit ADC result; bits `15:12` are ignored by the FPGA.

With the current fixed-region map:

```text
AUDIO_ADC0 = 0x60FE_005E   (register index 47)
AUDIO_ADC1 = 0x60FE_0060
AUDIO_ADC2 = 0x60FE_0062
AUDIO_ADC3 = 0x60FE_0064
```

#### Sampling cadence

The target rate is nominally **44.1 kHz per audio channel**.

A hardware timer generates one regular-group trigger at 44.1 kHz. Each trigger
starts exactly one four-rank scan:

```text
timer trigger
    |
    +--> rank 0 --> DMA write AUDIO_ADC0
         rank 1 --> DMA write AUDIO_ADC1
         rank 2 --> DMA write AUDIO_ADC2
         rank 3 --> DMA write AUDIO_ADC3
    |
next 44.1 kHz timer trigger
```

The four channels are therefore sampled sequentially within each audio frame,
not simultaneously. The inter-channel skew is the ADC conversion spacing and is
small compared with the ~22.7 us audio-frame period.

**Important:** configure this ADC with `CONT=0`. The timer trigger is intended
to start one complete four-rank sequence. With `CONT=1`, the first trigger would
start continuous free-running conversion and the sample rate would no longer be
44.1 kHz/channel.

The timer instance/trigger source is a firmware implementation choice
(**TODO(mark): select a free ADC regular-trigger timer, e.g. TIM2/TIM3 TRGO**).
If the timer clock does not divide exactly to 44.1 kHz, firmware may use the
nearest practical rate unless exact audio-clock locking is required.

#### Audio ADC DMA contract

Configure the audio ADC/DMA stream as follows:

- ADC instance: **TODO(mark): confirm ADC2 or ADC3 from the board pinout**.
- Regular scan enabled; exactly 4 ranks in a fixed order.
- 12-bit, right-aligned results.
- External hardware timer trigger on the selected edge.
- `CONT=0` — one four-rank sequence per timer trigger.
- ADC DMA enabled; continuous DMA requests (`DDS=1`).
- DMA2 peripheral→memory, source = selected `ADCx->DR`.
- Destination = `AUDIO_ADC0` (`0x60FE_004E`).
- Peripheral width = 16 bit; memory width = 16 bit.
- `PINC=0`, `MINC=1`, `CIRC=1`, `NDTR=4`.
- Normal half-transfer / transfer-complete DMA interrupts disabled.
- DMA priority = **high** (paddle ADC DMA remains very-high priority).
- DMA FIFO explicitly enabled with **1/4-full threshold**.
- Peripheral and memory bursts = single.
- ADC overrun and DMA transfer/FIFO errors are fault conditions.

The STM32F407 DMA2 mappings provide independent DMA request routes for the
secondary ADCs; select the route that does not conflict with the paddle stream
or other DMA users. The exact stream/channel selection belongs in the firmware
pin/DMA configuration once the audio ADC instance is confirmed.

At 44.1 kHz/channel the interface traffic is:

```text
44,100 frames/s × 4 channels × 2 bytes = 352,800 bytes/s
```

This is negligible relative to the FSMC bandwidth and small compared with the
high-rate paddle ADC stream.

#### FPGA handling

The FPGA must accept `AUDIO_ADC0`–`AUDIO_ADC3` as normal no-wait write targets.
On each write it may simply latch `data[11:0]` into the corresponding latest
audio-sample register.

No FPGA→STM32 IRQ is required for the normal audio stream. The DMA write itself
is the transport and pacing mechanism.

### Freezer debug (W)
`FREEZE_ADDR` (16-bit), `FREEZE_DATA_CTRL` (data 7:0, read@8, write@9, match@10).

### Debug scratch (RW)
`DEBUG0`–`DEBUG3` — no hardware meaning, for bring-up.

## 5. Inject vs physical (console + joysticks)

Console keys and joysticks each have two sources: the FPGA's physical inputs and
firmware injection. Firmware writes the `*_INJECT`/`JOYxx` register to assert;
reads the `*_PHYS` register for real input state. The FPGA ORs them before GTIA.

**RTL must:** OR the injected registers with the debounced physical inputs into
GTIA/PORTA/PORTB; expose raw physical state at the `*_PHYS` registers.

## 6. Interrupt controller

Single FPGA→STM32 line (PG12, EXTI15_10). Electrical: **open-drain, active-low**
(`FPGA_IRQ <= '0' when asserted else 'Z'`, pull-up required — rev 0.51 has no
external one, firmware enables the STM32 internal `PULLUP`); the STM32 arms
EXTI on the **falling** edge. Three registers:

| Reg | Acc | Meaning |
| --- | --- | --- |
| `IRQ_ENABLE` | RW | mask: a source asserts the line only if its bit is set |
| `IRQ_PENDING` | R | which enabled sources fired (ISR reads to demux) |
| `IRQ_CLEAR` | W1C | write 1 to clear that pending source |

**Write-1-to-clear.** ISR reads `IRQ_PENDING`, handles, writes bits to
`IRQ_CLEAR`. Line deasserts when no enabled+pending bit remains.

**Edge-triggered.** Every source latches into `IRQ_PENDING` on the **specific
edge listed below** — one edge, not both edges, not a level. Most sources use a
rising edge; `POT_RESET` deliberately uses a falling edge. After reset, pending
is clear and each source needs a fresh qualifying edge to fire.

| Bit | Edge / source | Meaning |
| --- | --- | --- |
| 0 | **falling: SIO command line (1→0, active-low)** | new SIO command frame beginning |
| 1 | rising: SIO RX not-empty (empty→non-empty) | a byte arrived in the RX FIFO |
| 2 | rising: SIO TX empty (drain→empty) | transmit finished (FIFO drained) |
| 3 | rising: POT_RESET | Atari started a POT cycle; enter paddle drive-low/discharge phase |
| 4 | **falling: POT_RESET (1→0)** | end paddle drive-low/discharge phase; return STM32 paddle pins to analogue mode |
| 15:6 | — | reserved (read 0) |

**RX read-until-empty rule (load-bearing).** Because bit 1 is a *single* rising
edge on empty→non-empty, multiple bytes arriving close together may produce only
one edge (the FIFO went non-empty once and stayed non-empty). So on each RX wake
the firmware MUST drain the FIFO until `SIO_RX_FIFO` reports empty — it cannot
assume one IRQ equals one byte. (`drive_service_step` does `while
(fpga_sio_getc())`, satisfying this.)

The IRQ says *when* to look; the FIFO status registers (`SIO_TX_FIFO`,
`SIO_RX_FIFO`) say *what state* — poll them for counts/full/empty detail. If the
opposite transition is ever needed (e.g. TX empty→non-empty, or RX
non-empty→empty), add it as a separate IRQ bit (6–15 are free).

**Paddle GPIO pacing.** `POTGO` rising (IRQ bit 3) starts a new POT cycle and
tells firmware to enter the discharge phase: preload the eight paddle GPIO output
latches low, then switch those pins from analogue mode to push-pull output-low.
`POT_RESET` is active during that drive-low/reset interval. Its falling edge
(IRQ bit 5, `1→0`) ends the interval; firmware switches the eight pins back to
analogue mode so ADC2 can observe the released paddle voltages.

The raw ADC conversions are then streamed continuously by DMA to
`PADDLE_ADC0`–`PADDLE_ADC7`; the FPGA performs the common-threshold comparison
locally. ThreadX is not part of the time-critical GPIO path: the FPGA IRQ ISR
handles the `MODER`/`BSRR` changes directly and may notify a thread afterward.

## 7. SIO handler

The SIO handler lives in the FSMC adaptor RTL (`sio_handler.vhdl`) — a byte-FIFO
block, addressed at word offsets 0–5 in the SIO region (§2.1). It handles the
SIO serial line to POKEY directly; firmware drive-emulation exchanges SIO frames
through these FIFOs. Turbo/high-speed SIO is negotiated in-protocol by the
handler, so there is no turbo register.

| off | acc | function |
| --- | --- | --- |
| 0 | W | transmit byte (bits 7:0) |
| 1 | R | tx FIFO status: full@9, empty@8, count 7:0 |
| 2 | R | receive: data 14:0; reading advances the RX FIFO |
| 3 | R | rx FIFO status: full@9, empty@8, count 7:0 |
| 4 | W | divisor (applied after transmit completes) |
| 5 | R | framing error: serial@0, command@1 (auto-clears on read) |

The raw SIO command line is surfaced as IRQ source 0 (SIO command), so firmware
is notified of a new SIO command frame rather than polling.

## 8. Atari memory window

64 KB live Atari address space mapped into fixed-region slot `000`
(`0x60F0_0000 .. 0x60F1_FFFF`, 64K × 16-bit halfwords = 128 KB), accessed via
`fpga_atari_read/write/fill8` and `fpga_atari_mirror_read*` (bounds-checked).
Used for display lists, freeze capture/restore, and RAM clear for cold start.

### 8.1 Word-per-byte mapping (16-bit halfword cycles)

On STM32F407 16-bit FSMC, `FSMC_NBL[1:0]` is always `"00"` on reads and CPU
`HADDR[0]` is not brought out to the FPGA. To address all 65,536 Atari bytes
without relying on `FSMC_NBL`, each Atari address `a` (`0x0000..0xFFFF`) is
mapped to halfword `FPGA_ATARI_WORD[a]` (`0x60F0_0000 + 2*a`), putting the full
16-bit Atari address on `FSMC_A[15:0]`.

**Writes.** `*FPGA_ATARI_BYTE_W(a) = byte` issues an 8-bit `STRB` to even byte
`0x60F0_0000 + 2*a`, driving `FSMC_NBL = "10"` (`ACTION_8BIT = 1`,
`ACTION_16BIT = 0`). The RTL passes `DMA_ADDR = 0x00 & FSMC_A[15:0]` unshifted
(`ADDRESS_SHIFT = 1`), executing a single 8-bit Atari write to `a` with no
read-modify-write and no spill into `a + 1`.

**Reads.** `w = FPGA_ATARI_WORD[a]` issues a 16-bit `LDRH` at `0x60F0_0000 + 2*a`
(`FSMC_NBL = "00"`, `DMA_8BIT_WIDTH = 0`, `DMA_16BIT_WIDTH = 1`) with
`DMA_ADDR = 0x00 & FSMC_A[15:0]` and returns the core's full 16-bit
`MEMORY_DATA(15:0)`:
- `w[7:0]` — live Atari read byte (`RAM`, `ROM`, `PIA`, `GTIA`, `POKEY`, `ANTIC`).
- `w[15:8]` — cached write-only custom-chip register (`CACHE_GTIA_DATA`,
  `CACHE_POKEY_DATA`, `CACHE_ANTIC_DATA`; `0xFF` elsewhere).

### 8.2 Custom-chip write mirror

Because every read of `FPGA_ATARI_WORD[a]` returns the cached register write in
bits `[15:8]`, no separate mirror slot is required: `fpga_atari_mirror_read8(a)`
and `fpga_atari_mirror_read()` simply return `(uint8_t)(FPGA_ATARI_WORD[a] >> 8)`.
Fixed-region slot `001` is unallocated (`NO_SELECT`).

## 9. Identity / version

`IFACE_MAGIC` / `IFACE_VERSION` read at startup.

- Magic mismatch: the FPGA is treated as not yet configured. Firmware keeps
  polling (100 ms) and logs to the serial console every ~2 s.
- Magic OK but version outside `[FPGA_IFACE_VERSION_MIN, FPGA_IFACE_VERSION_MAX]`:
  firmware halts before starting any threads and repeats a FATAL line on the
  serial console every 5 s.

```
FPGA_IFACE_MAGIC       = 0x584C   /* TODO(mark): finalise */
FPGA_IFACE_VERSION     = 0x0001   /* 1 = first complete interface */
FPGA_IFACE_VERSION_MIN = 0x0001
FPGA_IFACE_VERSION_MAX = 0x0001
```

The RTL reports the `version` generic of `fsmc_adaptor` (default 1). On any
register-layout change: bump the generic, then adjust the firmware range.

## 10. TODO(mark) the RTL pins down

1. Region offsets of REGS / Atari / SIO (§2).
2. IRQ pin — PG12/EXTI15_10 (firmware default set).
3. `IFACE_MAGIC` value (§9).
4. KBCODE→bit assignment for the 64-key matrix (§3).
5. Reset polarity (does `CONTROL.reset=1` assert or deassert the 6502 reset line).
