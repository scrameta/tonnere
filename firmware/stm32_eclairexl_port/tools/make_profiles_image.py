#!/usr/bin/env python3
"""
make_profiles_image.py — Build flashable MegaXE / TonnereXL profile & ROM packs.

Produces a 256 KB binary (and optional Intel HEX / merged 512 KB full-flash
image) matching STM32F407ZET6 (512 KB) Sectors 6..7 (0x08040000..0x0807FFFF)
and profiles.c:

  Sector 6 (0x08040000, 128 KB): Profiles 1..4 (4 x 32 KB sub-slots)
    Offset 0x00000 (0x08040000): Profile 1 (settings + 8K BASIC + 16K OS)
    Offset 0x08000 (0x08048000): Profile 2 (settings + 8K BASIC + 16K OS)
    Offset 0x10000 (0x08050000): Profile 3 (settings + 8K BASIC + 16K OS)
    Offset 0x18000 (0x08058000): Profile 4 (settings + 8K BASIC + 16K OS)
  Sector 7 (0x08060000, 128 KB): Shared 64 KB Turbo Freezer ROM
    Offset 0x20000 (0x08060000): Freezer ROM (256 B header + 64 KB ROM)

The same 256 KB output file can be:
  1. Dropped onto the SD card (e.g. PROFILES.BIN) and flashed in-menu via
     F11 -> Flash Pack (CRC32-verified per slot; blank slots preserve flash).
  2. Flashed directly to STM32 0x08040000 via ./flash_profiles (DFU) or ST-Link.
  3. Merged with firmware.bin (--merge-firmware) into a single 512 KB image.
"""
import argparse
import json
import struct
import sys
import zlib
from pathlib import Path

SECTOR_SIZE       = 128 * 1024
PROFILE_SUBSLOT   = 32 * 1024
PACK_SIZE         = 2 * SECTOR_SIZE             # 256 KB (Sectors 6..7)
FLASH_BASE        = 0x08000000
PROFILES_BASE     = 0x08040000
FREEZER_BASE      = 0x08060000
FW_MAX_SIZE       = PROFILES_BASE - FLASH_BASE  # 256 KB (Sectors 0..5)

HDR_SIZE          = 256
PROFILE_MAGIC     = 0x314F5250  # "PRO1"
PROFILE_VERSION   = 1
FREEZER_MAGIC     = 0x315A5246  # "FRZ1"
FREEZER_VERSION   = 1

PROF_FLAG_HAS_BASIC = 1 << 0
PROF_FLAG_HAS_OS    = 1 << 1

ROM_BASIC_BYTES   = 0x2000
ROM_OS_BYTES      = 0x4000
ROM_OS800_BYTES   = 0x2800
ROM_FREEZER_BYTES = 0x10000

VIDEO_MODES = {
    "rgb": 0, "scandouble": 1, "svideo": 2, "hdmi": 3,
    "dvi": 4, "vga": 5, "composite": 6,
}
VIDEO_NAMES = {v: k.upper() for k, v in VIDEO_MODES.items()}

KEY_TYPES = {"iso": 0, "ansi": 1}
FUJINET_MODES = {"on": 0, "nodisk": 1, "off": 2}
SOUND_MODES = {"pokeymax": 0, "stereo": 1, "mono": 2}
SYSTEM_MODES = {"xl": 0, "xl/xe": 0, "xe": 0, "800": 1, "400/800": 1}
RAM_XL_NAMES = {
    "64k": 0, "128k": 1, "320k_compy": 2, "320k(compy)": 2,
    "320k_rambo": 3, "320k(rambo)": 3, "576k_compy": 4, "576k(compy)": 4,
    "576k_rambo": 5, "576k(rambo)": 5, "1mb": 6, "4mb": 7,
}
RAM_800_NAMES = {"8k": 0, "16k": 1, "32k": 2, "48k": 3, "52k": 4,
                 "4mb_axlon": 5, "4mb(axlon)": 5}


def crc32_ieee(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def encode_name(name: str, max_len: int = 32) -> bytes:
    raw = name.encode("ascii", errors="replace")[: max_len - 1]
    return raw + b"\x00" * (max_len - len(raw))


def parse_enum(val, mapping, default, label):
    if val is None:
        return default
    if isinstance(val, int):
        return val
    s = str(val).strip().lower()
    if s in mapping:
        return mapping[s]
    try:
        return int(s, 0)
    except ValueError:
        raise SystemExit(f"Invalid {label}: {val!r} (expected one of {list(mapping)})")


def clamp_cpu_turbo(v: int) -> int:
    for step in (1, 2, 4, 8, 16, 32):
        if v <= step:
            return step
    return 32


def load_os_rom(path: Path) -> bytes:
    data = path.read_bytes()
    if len(data) == ROM_OS_BYTES:
        return data
    if len(data) == ROM_OS800_BYTES:
        return (b"\xFF" * 0x1800) + data
    raise SystemExit(
        f"OS ROM {path} has invalid size {len(data)} (expected {ROM_OS_BYTES} or {ROM_OS800_BYTES})"
    )


def load_basic_rom(path: Path) -> bytes:
    data = path.read_bytes()
    if len(data) != ROM_BASIC_BYTES:
        raise SystemExit(f"BASIC ROM {path} has invalid size {len(data)} (expected {ROM_BASIC_BYTES})")
    return data


def load_freezer_rom(path: Path) -> bytes:
    data = path.read_bytes()
    if len(data) != ROM_FREEZER_BYTES:
        raise SystemExit(f"Freezer ROM {path} has invalid size {len(data)} (expected {ROM_FREEZER_BYTES})")
    return data


def build_freezer_slot(path: Path) -> bytes:
    rom = load_freezer_rom(path)
    name_bytes = encode_name(path.name, 32)
    body = name_bytes + (b"\x00" * (HDR_SIZE - 16 - 32))
    assert len(body) == HDR_SIZE - 16
    crc = crc32_ieee(body + rom)
    hdr = struct.pack("<IIII", FREEZER_MAGIC, FREEZER_VERSION, ROM_FREEZER_BYTES, crc) + body
    slot = hdr + rom
    return slot + (b"\xFF" * (SECTOR_SIZE - len(slot)))


def resolve_rom_path(rel_or_abs: str, search_dirs: list[Path]) -> Path:
    p = Path(rel_or_abs)
    if p.is_absolute():
        return p
    for base in search_dirs:
        cand = (base / p).resolve()
        if cand.is_file():
            return cand
    searched = ", ".join(str(d) for d in search_dirs)
    raise SystemExit(f"ROM file not found: {rel_or_abs!r} (searched: {searched})")


def build_profile_slot(cfg: dict, search_dirs: list[Path]) -> bytes:
    cpu_turbo = clamp_cpu_turbo(int(cfg.get("cpu_turbo", 1)))
    cpu_vblank = 1 if cfg.get("cpu_vblank", False) else 0
    drive_turbo = max(0, min(7, int(cfg.get("drive_turbo", 0))))
    a800 = parse_enum(cfg.get("system"), SYSTEM_MODES, 0, "system")
    ram_map = RAM_800_NAMES if a800 else RAM_XL_NAMES
    ram_max = 5 if a800 else 7
    ram_sel = max(0, min(ram_max, parse_enum(cfg.get("ram"), ram_map, 0, "ram")))
    key_type = parse_enum(cfg.get("keyboard"), KEY_TYPES, 0, "keyboard")
    video_mode = max(0, min(6, parse_enum(cfg.get("video"), VIDEO_MODES, 3, "video")))
    tv_raw = cfg.get("tv", "pal")
    if isinstance(tv_raw, str):
        tv_pal = 0 if tv_raw.strip().lower() == "ntsc" else 1
    else:
        tv_pal = 1 if tv_raw else 0
    scanlines = 1 if cfg.get("scanlines", False) else 0
    csync = 1 if cfg.get("csync", False) else 0
    fujinet = max(0, min(2, parse_enum(cfg.get("fujinet"), FUJINET_MODES, 0, "fujinet")))
    sound = max(0, min(2, parse_enum(cfg.get("sound"), SOUND_MODES, 0, "sound")))
    vbxe_off = 0 if cfg.get("vbxe", True) else 1
    sio_fifo_off = 0 if cfg.get("sio_fifo", True) else 1
    freezer_off = 0 if cfg.get("freezer", True) else 1

    flags = 0
    basic_rom = b""
    basic_name = ""
    if cfg.get("basic_rom"):
        p = resolve_rom_path(cfg["basic_rom"], search_dirs)
        basic_rom = load_basic_rom(p)
        basic_name = p.name
        flags |= PROF_FLAG_HAS_BASIC

    os_rom = b""
    os_name = ""
    if cfg.get("os_rom"):
        p = resolve_rom_path(cfg["os_rom"], search_dirs)
        os_rom = load_os_rom(p)
        os_name = p.name
        flags |= PROF_FLAG_HAS_OS

    settings = struct.pack(
        "<15Bs",
        cpu_turbo, cpu_vblank, drive_turbo, a800, ram_sel, key_type,
        video_mode, tv_pal, scanlines, csync, fujinet,
        sound, vbxe_off, sio_fifo_off, freezer_off, b"\x00",
    )
    os_nm = encode_name(os_name, 32)
    bas_nm = encode_name(basic_name, 32)
    pad = b"\x00" * (HDR_SIZE - 16 - len(settings) - 64)
    body = settings + os_nm + bas_nm + pad
    assert len(body) == HDR_SIZE - 16

    crc_payload = body + (basic_rom if flags & PROF_FLAG_HAS_BASIC else b"") + (
        os_rom if flags & PROF_FLAG_HAS_OS else b""
    )
    crc = crc32_ieee(crc_payload)
    hdr = struct.pack("<IIII", PROFILE_MAGIC, PROFILE_VERSION, flags, crc) + body

    slot = bytearray(b"\xFF" * PROFILE_SUBSLOT)
    slot[0:HDR_SIZE] = hdr
    if flags & PROF_FLAG_HAS_BASIC:
        slot[HDR_SIZE : HDR_SIZE + ROM_BASIC_BYTES] = basic_rom
    if flags & PROF_FLAG_HAS_OS:
        off = HDR_SIZE + ROM_BASIC_BYTES
        slot[off : off + ROM_OS_BYTES] = os_rom
    return bytes(slot)


def write_ihex(path: Path, base_addr: int, data: bytes) -> None:
    lines = []
    cur_upper = None
    off = 0
    n = len(data)
    while off < n:
        chunk = data[off : off + 16]
        # Skip all-0xFF rows for compact HEX files
        if all(b == 0xFF for b in chunk):
            off += 16
            continue
        addr = base_addr + off
        upper = (addr >> 16) & 0xFFFF
        if upper != cur_upper:
            cur_upper = upper
            # Standard type-04 record: ll=02, aaaa=0000, tt=04, dd=upper
            raw = bytes([2, 0, 0, 4, (upper >> 8) & 0xFF, upper & 0xFF])
            chk = (-sum(raw)) & 0xFF
            lines.append(":" + (raw + bytes([chk])).hex().upper())
        low = addr & 0xFFFF
        raw = bytes([len(chunk), (low >> 8) & 0xFF, low & 0xFF, 0]) + chunk
        chk = (-sum(raw)) & 0xFF
        lines.append(":" + (raw + bytes([chk])).hex().upper())
        off += 16
    lines.append(":00000001FF")
    path.write_text("\n".join(lines) + "\n", encoding="ascii")


def verify_pack(path: Path) -> int:
    data = path.read_bytes()
    if len(data) != PACK_SIZE:
        print(f"ERROR: {path} is {len(data)} bytes (expected {PACK_SIZE})")
        return 1

    ok = True
    # Sector 6 (0x08040000): Profiles 1..4 (4 x 32 KB sub-slots)
    for p in range(1, 5):
        off0 = (p - 1) * PROFILE_SUBSLOT
        s = data[off0 : off0 + PROFILE_SUBSLOT]
        addr = PROFILES_BASE + off0
        magic, ver, flags, crc = struct.unpack_from("<IIII", s, 0)
        if magic == 0xFFFFFFFF:
            print(f"Profile {p} (Sector 6, {addr:#010x}): [empty]")
            continue
        if magic != PROFILE_MAGIC or ver != PROFILE_VERSION:
            print(f"Profile {p} (Sector 6, {addr:#010x}): INVALID header magic={magic:#x}")
            ok = False
            continue
        payload = s[16:HDR_SIZE]
        if flags & PROF_FLAG_HAS_BASIC:
            payload += s[HDR_SIZE : HDR_SIZE + ROM_BASIC_BYTES]
        if flags & PROF_FLAG_HAS_OS:
            off = HDR_SIZE + ROM_BASIC_BYTES
            payload += s[off : off + ROM_OS_BYTES]
        calc = crc32_ieee(payload)
        status = "OK" if calc == crc else f"BAD CRC (got {calc:#x} want {crc:#x})"
        if calc != crc:
            ok = False
        vals = struct.unpack_from("<15B", s, 16)
        os_nm = s[32:64].split(b"\x00", 1)[0].decode("ascii", errors="replace")
        bas_nm = s[64:96].split(b"\x00", 1)[0].decode("ascii", errors="replace")
        print(
            f"Profile {p} (Sector 6, {addr:#010x}): "
            f"cpu={vals[0]}x{'(VB)' if vals[1] else ''} sys={'800' if vals[3] else 'XL'} "
            f"ram={vals[4]} kbd={'ANSI' if vals[5] else 'ISO'} "
            f"vid={VIDEO_NAMES.get(vals[6], vals[6])}/{'PAL' if vals[7] else 'NTSC'} "
            f"fn={vals[10]} snd={vals[11]} vbxe={1 - vals[12]} fifo={1 - vals[13]} frz={1 - vals[14]} "
            f"os={os_nm or '-'} basic={bas_nm or '-'} [{status}]"
        )

    # Sector 7 (0x08060000): Shared Freezer ROM
    sf = data[SECTOR_SIZE : 2 * SECTOR_SIZE]
    magic, ver, rlen, crc = struct.unpack_from("<IIII", sf, 0)
    if magic == 0xFFFFFFFF:
        print(f"Freezer   (Sector 7, {FREEZER_BASE:#010x}): [empty]")
    elif magic == FREEZER_MAGIC and ver == FREEZER_VERSION and rlen == ROM_FREEZER_BYTES:
        calc = crc32_ieee(sf[16:HDR_SIZE] + sf[HDR_SIZE : HDR_SIZE + ROM_FREEZER_BYTES])
        name = sf[16:48].split(b"\x00", 1)[0].decode("ascii", errors="replace")
        status = "OK" if calc == crc else f"BAD CRC (got {calc:#x} want {crc:#x})"
        if calc != crc:
            ok = False
        print(f"Freezer   (Sector 7, {FREEZER_BASE:#010x}): Freezer ROM {name!r} (64K) [{status}]")
    else:
        print(f"Freezer   (Sector 7, {FREEZER_BASE:#010x}): INVALID header magic={magic:#x}")
        ok = False

    return 0 if ok else 1


def main() -> int:
    ap = argparse.ArgumentParser(description="Build MegaXE / TonnereXL flashable ROM & profile pack")
    ap.add_argument("--config", type=Path, help="JSON config describing freezer & profiles 1..4")
    ap.add_argument("--roms-dir", type=Path,
                    help="Base directory for relative ROM paths (default: JSON dir, then CWD)")
    ap.add_argument("--freezer", type=Path, help="64 KB Turbo Freezer ROM (overrides config)")
    ap.add_argument("--out", "-o", type=Path, default=Path("PROFILES.BIN"),
                    help="Output 256 KB pack binary (default: PROFILES.BIN)")
    ap.add_argument("--hex", type=Path, help="Also write Intel HEX at 0x08040000")
    ap.add_argument("--merge-firmware", type=Path,
                    help="Merge with STM32 firmware.bin (<=256 KB) into a 512 KB full flash image")
    ap.add_argument("--full-out", type=Path, default=Path("megaxe_full.bin"),
                    help="Output path for merged 512 KB image (default: megaxe_full.bin)")
    ap.add_argument("--full-hex", type=Path, help="Also write Intel HEX for merged 512 KB image")
    ap.add_argument("--verify", type=Path, help="Verify an existing 256 KB pack binary and exit")
    args = ap.parse_args()

    if args.verify:
        return verify_pack(args.verify)

    cfg = {}
    search_dirs: list[Path] = []
    if args.roms_dir:
        search_dirs.append(args.roms_dir.resolve())
    if args.config:
        cfg = json.loads(args.config.read_text(encoding="utf-8"))
        search_dirs.append(args.config.resolve().parent)
    if Path.cwd().resolve() not in search_dirs:
        search_dirs.append(Path.cwd().resolve())

    prof_slots = [b"\xFF" * PROFILE_SUBSLOT for _ in range(4)]
    profiles = cfg.get("profiles", {})
    for p in range(1, 5):
        pcfg = profiles.get(str(p)) or profiles.get(p)
        if pcfg is not None:
            prof_slots[p - 1] = build_profile_slot(pcfg, search_dirs)

    freezer_sector = b"\xFF" * SECTOR_SIZE
    freezer_path = args.freezer or (
        resolve_rom_path(cfg["freezer_rom"], search_dirs) if cfg.get("freezer_rom") else None
    )
    if freezer_path:
        freezer_sector = build_freezer_slot(freezer_path)

    pack = b"".join(prof_slots) + freezer_sector
    assert len(pack) == PACK_SIZE

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(pack)
    print(f"Wrote {args.out} ({len(pack)} bytes, base {PROFILES_BASE:#010x})")

    if args.hex:
        args.hex.parent.mkdir(parents=True, exist_ok=True)
        write_ihex(args.hex, PROFILES_BASE, pack)
        print(f"Wrote {args.hex} (Intel HEX, base {PROFILES_BASE:#010x})")

    if args.merge_firmware:
        fw = args.merge_firmware.read_bytes()
        if len(fw) > FW_MAX_SIZE:
            raise SystemExit(f"Firmware {args.merge_firmware} is {len(fw)} B > {FW_MAX_SIZE} B limit")
        full = fw + (b"\xFF" * (FW_MAX_SIZE - len(fw))) + pack
        args.full_out.parent.mkdir(parents=True, exist_ok=True)
        args.full_out.write_bytes(full)
        print(f"Wrote {args.full_out} ({len(full)} bytes, base {FLASH_BASE:#010x})")
        if args.full_hex:
            args.full_hex.parent.mkdir(parents=True, exist_ok=True)
            write_ihex(args.full_hex, FLASH_BASE, full)
            print(f"Wrote {args.full_hex} (Intel HEX, base {FLASH_BASE:#010x})")

    return verify_pack(args.out)


if __name__ == "__main__":
    sys.exit(main())
