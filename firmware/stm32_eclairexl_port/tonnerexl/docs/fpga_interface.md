# TonnereXL — STM32 ↔ FPGA interface contract

**Version:** 2 (`IFACE_VERSION = 2`) · **STM32 side:** firmware `fpga_bus` HAL
(`Platform/fpga_bus_map.h`) · **FPGA side:** `rtl/eclairexl_port/fsmc_adaptor.vhdl`

Contract between the STM32F407 firmware and the FPGA FSMC adaptor, describing
what the RTL implements. To change the interface: update this document, bump the
`version` generic of `fsmc_adaptor`, and adjust the firmware's supported range
(`FPGA_IFACE_VERSION_MIN/MAX`, §9).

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
`A18..A16` (§2.3).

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

**What is behind each block.** The adaptor only takes out the SIO handler and the
registers. All other addresses go to the core as they are, and the core looks for
the memory there (`firmware_address_pkg` in the common repository). On Tonnere:

| Block | Aperture EXT | Backed by | Size |
| --- | --- | --- | --- |
| `000000` | `0x00` | SDRAM | the first 8 MB |
| `001000` | `0x20` | nothing: SRAM1 is VBXE's and is not connected to this bus | - |
| `001001` | `0x24` | SRAM2 chip, the Atari's RAM | 2 MB |
| `001010` | `0x28` | block RAM with the OS and BASIC, a byte at a time | 64 KB, repeated in the first 4 MB |
| `111111` | n/a (fixed) | Atari window / SIO / registers | §2.3 |

Any other address has nothing behind it, and so has the rest of each block. Such an
access completes at once: writes are ignored and reads are undefined.

Version 1 had SRAM2 in SRAM1's block (EXT `0x20`) and the ROM in the blocks of both
SRAM2 and the ROM, so the FPGA core and the firmware must be updated together.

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
| `111` | Register file (§3–§6) | `0x3F07_0000` | A5:A0 | 52 words |
| others | nothing there | | — | — |

The device selects (`DMA_SELECT` / `SIO_SELECT` / `REG_SELECT`) are driven from
this decode: SIO and Registers go to their handlers, and all the rest to the core,
where any `A18:A16` other than the Atari window's has nothing behind it.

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
| 18 | W | POT_TRIGGER_SET (bits 7:0 OR into the POT trigger latches, §3) |
| 19 | W | CORE_OPTIONS (what the user turned off, §3) |
| 20 | W | FREEZE_ADDR |
| 21 | W | FREEZE_DATA_CTRL |
| 22 | RW | IRQ_ENABLE |
| 23 | R | IRQ_PENDING |
| 24 | W1C | IRQ_CLEAR |
| 25 | R | DEBUG0 (core debug input; writes not stored) |
| 26 | R | DEBUG1 (core debug input; writes not stored) |
| 27 | R | DEBUG2 (core debug input; writes not stored) |
| 28 | R | DEBUG3 (core debug input; writes not stored) |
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
| 51 | R | CORE_FEATURES (what this build has, §3) |
| 52 | RW | POKEYMAX_SET0 (PokeyMAX settings word 0, bits 15:0, §3) |
| 53 | RW | POKEYMAX_SET1 (word 0, bits 31:16) |
| 54 | RW | POKEYMAX_SET2 (word 1, bits 15:0) |
| 55 | RW | POKEYMAX_SET3 (word 1, bits 31:16) |

Write-only registers read back as 0, so firmware must shadow any value it
needs to modify (CONTROL, the aperture extensions, the keyboard matrix).
Firmware: `fpga_aperture_set_ext(aperture, ext)` / `fpga_aperture_get_ext`.

SIO handler (word offsets 0–5 within its part of the fixed region) — matches
`sio_handler.vhdl`:

| off | acc | register |
| ---:| --- | --- |
| 0 | W | SIO_TX (transmit byte) |
| 1 | R | SIO_TX_FIFO (full@9 empty@8 count7:0) |
| 2 | R | SIO_RX (cmd-count 14:8, data 7:0; read advances; 0 if empty) |
| 3 | R | SIO_RX_FIFO (full@9 empty@8 count7:0) |
| 4 | RW | SIO_DIVISOR (W: tx divisor 7:0, applied after tx done; R: measured rx divisor) |
| 5 | R | SIO_FRAMING_ERR (serial@0 command@1, auto-clear) |

Atari window: 64K halfwords, one per Atari byte address, within the fixed region (§8).

## 3. Register map

### Identity (R)
`IFACE_MAGIC` (`0x584C`, final value open, §10), `IFACE_VERSION` (`0x0002`, see §9).

### Machine control (W)

| Reg | Bits |
| --- | --- |
| `CONTROL` | reset@0 (**level**, 1 = asserted), pause@1, freezer-enable@2, atari800-mode@3, freezer-activate@4, cold-reset@5 |
| `RAMCONFIG` | RAM config (bits 2:0) |
| `PERFORMANCE` | 6502 speed/turbo (bits 5:0), VBL-restrict-turbo@8 |
| `CART` | cartridge type (bits 5:0) |
| `VIDEO` | mode (2:0), PAL@4, scanlines@5, composite-sync@6 |
| `CORE_OPTIONS` | sound (1:0): 0 PokeyMAX, 1 stereo POKEY, 2 mono POKEY; VBXE-off@2, SIO-FIFO-off@3 |

`CORE_OPTIONS` is 0 (all on) after an FPGA reset. A change needs a cold start:
the sound chips take their mode at the 6502 reset. `CORE_FEATURES` (R) says what
the build has, so what can be switched: PokeyMAX@0, VBXE@1, SIO FIFO@2, PokeyMAX settings store@3.

`POKEYMAX_SET0`–`POKEYMAX_SET3` are the two words that a real PokeyMAX keeps in
its flash. pokeycfg on the Atari writes the same registers when it stores, so
read them again rather than trust a copy. All 0 means the core's defaults, and
is what an FPGA reset leaves. The core takes them when the Atari is reset (in
Atari 800 mode, at a cold reset). The firmware keeps them in the profile.

`CONTROL.reset` is ORed with the physical console RESET key. In XL/XE mode it
drives the 6502 reset line. In Atari 800 mode (`atari800-mode=1`) it drives
ANTIC RNMI instead (the 800's RESET key), unless `cold-reset=1`, which forces a
real 6502 reset. A cold start is "clear RAM via DMA, then pulse reset with
cold-reset set"; a warm start is "pulse reset".

### Keyboard (W)

| Reg | Meaning |
| --- | --- |
| `KBD0`–`KBD3` | 64-key matrix, bit *n* = POKEY KBCODE *n* (KBD0 = bits 15:0 … KBD3 = bits 63:48); 1 = pressed |
| `KBD_SPECIAL` | shift@0, ctrl@1, break@2 — the KR2 non-matrix keys |

Shift/Ctrl/Break drive the RTL's `KEYBOARD_SHIFT/CONTROL/BREAK` signals, which
the keyboard-response logic asserts on scan columns `00`(break)/`10`(shift)/
`11`(ctrl). Matrix lookup is `KEYBOARD_MATRIX(not KEYBOARD_SCAN)`, i.e. by KBCODE. They are NOT matrix positions.

### Console keys — inject/phys (Start/Select/Option)

| Reg | Acc | Meaning |
| --- | --- | --- |
| `CONSOLE_INJECT` | W | inject Start@0/Select@1/Option@2, **active-low** (0 = pressed, idle `0b111`) |
| `CONSOLE_PHYS` | R | physical console switch state (same layout, 0 = pressed) |

The FPGA ANDs the active-low injected and physical lines, so a press from
either source is seen by GTIA. (Reset is NOT a console key — see CONTROL.)

### Joysticks — inject/phys (digital)

| Reg | Acc | Meaning |
| --- | --- | --- |
| `JOY01` | W | inject joystick 0 (bits 4:0) + joystick 1 (bits 12:8); each dir 3:0 + trigger@4, **active-low** (idle `0x1F`) |
| `JOY23` | W | inject joystick 2 + joystick 3 |
| `JOY01_PHYS` | R | physical joystick ports 0 + 1 (same layout) |
| `JOY23_PHYS` | R | physical joystick ports 2 + 3 |

Physical joystick ports are wired to the FPGA (`inout`). The FPGA ANDs the
active-low injected and physical lines into PORTA/PORTB → GTIA (mirroring the console inject/phys model), and
firmware can read the raw physical port state — so USB joysticks (injected from
the STM32) and real Atari joysticks coexist.

### Paddles

`POT_TRIGGER_SET` (index 18) ORs bits 7:0 into the eight POT trigger latches
(bit *r* = paddle *r*), for manual/test use. The normal
path is the ADC stream below, which sets the same latches.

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
No channel number is carried in the data. Firmware uses ADC2 for this stream.

**Scan period:** the interleaved dummy doubles the full-sequence scan period
versus an eight-rank scan without dummies (~24 us with 3-cycle sample times at the
current ADC clock). POT threshold timing resolution doubles accordingly; this
is accepted against the ~14.5 ms paddle window.

**FPGA threshold handling:** on every **odd-slot** write (`PADDLE_ADC1`, `3`,
…, `15` = paddles 0…7), compare `data[11:0]` against one common paddle threshold.
A sample **above** the threshold (`data[11:0] > 2700`) sets that paddle's POT
trigger latch; the latch stays set for the rest of the cycle. All eight latches
clear while `POT_RESET` is high (the next POT cycle). Even (dummy) writes are
accepted and ignored. No per-sample STM32 interrupt or software comparison is
required.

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
the four analogue audio inputs, sampled by **ADC1** (the paddle stream uses
ADC2).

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

The trigger is TIM2 TRGO (update event). If the timer clock does not divide exactly to 44.1 kHz, firmware may use the
nearest practical rate unless exact audio-clock locking is required.

#### Audio ADC DMA contract

Configure the audio ADC/DMA stream as follows:

- ADC instance: ADC1.
- Regular scan enabled; exactly 4 ranks in a fixed order.
- 12-bit, right-aligned results.
- External hardware timer trigger on the selected edge.
- `CONT=0` — one four-rank sequence per timer trigger.
- ADC DMA enabled; continuous DMA requests (`DDS=1`).
- DMA2 peripheral→memory, source = selected `ADCx->DR`.
- Destination = `AUDIO_ADC0` (`0x60FE_005E`).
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

The FPGA accepts `AUDIO_ADC0`–`AUDIO_ADC3` as normal no-wait write targets. Each
write latches `data[11:0]`, converted from the ADC's offset binary to signed by
inverting bit 11, and presents it on the adaptor's 16-bit signed `AUDIO_ADCn`
output (sample in bits 15:4). `tonnere.vhdl` does not consume these outputs yet.

No FPGA→STM32 IRQ is required for the normal audio stream. The DMA write itself
is the transport and pacing mechanism.

### Freezer debug (W)
`FREEZE_ADDR` (16-bit), `FREEZE_DATA_CTRL` (data 7:0, read@8, write@9, match@10).

### Debug (R)
`DEBUG0`–`DEBUG3` read the adaptor's `DEBUG0`–`DEBUG3` inputs (tied to 0 in
`tonnere.vhdl`). Writes are decoded but not stored; they exist only to be seen
on a logic analyser.

## 5. Inject vs physical (console + joysticks)

Console keys and joysticks each have two sources: the FPGA's physical inputs and
firmware injection. Both are active-low (0 = pressed). Firmware clears a bit in
the `CONSOLE_INJECT`/`JOYxx` register to press, and reads the `*_PHYS` register
for real input state.

The RTL ANDs each injected bit with the physical line into GTIA/PORTA/PORTB, so
either source can press, and exposes the raw physical state at `*_PHYS`.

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
rising edge; `POT_RESET` deliberately uses a falling edge. Pending is cleared by
reset, but the edge detector also resets to 0, so a source whose signal is
already in its asserted state (e.g. TX FIFO empty, `POT_RESET` low) latches on
the first clock after reset. Clear `IRQ_PENDING` before enabling.

| Bit | Edge / source | Meaning |
| --- | --- | --- |
| 0 | **falling: SIO command line (1→0, active-low)** | new SIO command frame beginning |
| 1 | rising: SIO RX not-empty (empty→non-empty) | a byte arrived in the RX FIFO |
| 2 | rising: SIO TX empty (drain→empty) | transmit finished (FIFO drained) |
| 3 | rising: POT_RESET | Atari started a POT cycle; enter paddle drive-low/discharge phase |
| 4 | **falling: POT_RESET (1→0)** | end paddle drive-low/discharge phase; return STM32 paddle pins to analogue mode |
| 15:5 | — | reserved (read 0) |

**RX read-until-empty rule (load-bearing).** Because bit 1 is a *single* rising
edge on empty→non-empty, multiple bytes arriving close together may produce only
one edge (the FIFO went non-empty once and stayed non-empty). So on each RX wake
the firmware MUST drain the FIFO until `SIO_RX_FIFO` reports empty — it cannot
assume one IRQ equals one byte. (`drive_service_step` does `while
(fpga_sio_getc())`, satisfying this.)

The IRQ says *when* to look; the FIFO status registers (`SIO_TX_FIFO`,
`SIO_RX_FIFO`) say *what state* — poll them for counts/full/empty detail. If the
opposite transition is ever needed (e.g. TX empty→non-empty, or RX
non-empty→empty), add it as a separate IRQ bit (5–15 are free).

**Paddle GPIO pacing.** `POTGO` rising (IRQ bit 3) starts a new POT cycle and
tells firmware to enter the discharge phase: preload the eight paddle GPIO output
latches low, then switch those pins from analogue mode to push-pull output-low.
`POT_RESET` is active during that drive-low/reset interval. Its falling edge
(IRQ bit 4, `1→0`) ends the interval; firmware switches the eight pins back to
analogue mode so ADC2 can observe the released paddle voltages.

The raw ADC conversions are then streamed continuously by DMA to
`PADDLE_ADC0`–`PADDLE_ADC15`; the FPGA performs the common-threshold comparison
locally. ThreadX is not part of the time-critical GPIO path: the FPGA IRQ ISR
handles the `MODER`/`BSRR` changes directly and may notify a thread afterward.

## 7. SIO handler

The SIO handler lives in the FSMC adaptor RTL (`sio_handler.vhdl`) — a byte-FIFO
block (from the common core, `rtl/zpu/sio_handler.vhdl`), addressed at word
offsets 0–5 in the SIO slot (§2.3, STM32 byte base `0x60FC_0000`). It handles the
SIO serial line to POKEY directly; firmware drive-emulation exchanges SIO frames
through these FIFOs. Turbo/high-speed SIO is negotiated in-protocol by the
handler, so there is no turbo register.

| off | acc | function |
| --- | --- | --- |
| 0 | W | transmit byte (bits 7:0) |
| 1 | R | tx FIFO status: full@9, empty@8, count 7:0 |
| 2 | R | receive: command-byte count 14:8, data 7:0; reading advances the RX FIFO (returns 0 when empty) |
| 3 | R | rx FIFO status: full@9, empty@8, count 7:0 |
| 4 | RW | W: transmit divisor 7:0 (applied after transmit completes); R: measured receive divisor |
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
Fixed-region slot `001` is unallocated.

## 9. Identity / version

`IFACE_MAGIC` / `IFACE_VERSION` read at startup.

- Magic mismatch: the FPGA is treated as not yet configured. Firmware keeps
  polling (100 ms) and logs to the serial console every ~2 s.
- Magic OK but version outside `[FPGA_IFACE_VERSION_MIN, FPGA_IFACE_VERSION_MAX]`:
  firmware halts before starting any threads and repeats a FATAL line on the
  serial console every 5 s.

```
FPGA_IFACE_MAGIC       = 0x584C   /* final value open, §10 */
FPGA_IFACE_VERSION     = 0x0002   /* 2 = SRAM2 and ROM in their own blocks */
FPGA_IFACE_VERSION_MIN = 0x0002
FPGA_IFACE_VERSION_MAX = 0x0002
```

The RTL reports the `version` generic of `fsmc_adaptor` (default 2). On any
register-layout or address map change: bump the generic, then adjust the firmware range.

## 10. Open items

1. `IFACE_MAGIC` final value (currently `0x584C`, §9).
