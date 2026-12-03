#!/usr/bin/env python3
"""Build the dongle's read-only USB drive: a small FAT12 image as a C array.

usage: make_disk_image.py OUTPUT.c SOURCE=NAME_ON_DRIVE [SOURCE=NAME ...]

Long file names (VFAT) are supported. Only the used part of the image is stored;
the firmware returns zeros for the (empty) rest of the volume.
"""
import os
import re
import sys
import time

SECTOR = 512
TOTAL_SECTORS = 256           # 128 KiB volume
RESERVED = 1
NUM_FATS = 2
ROOT_ENTRIES = 64             # 4 sectors
LABEL = "AKB DONGLE"
VOLUME_ID = 0x4B42444E


def dos_datetime(t):
    lt = time.localtime(t)
    date = ((lt.tm_year - 1980) << 9) | (lt.tm_mon << 5) | lt.tm_mday
    tim = (lt.tm_hour << 11) | (lt.tm_min << 5) | (lt.tm_sec // 2)
    return date, tim


def is_short_name(name):
    m = re.fullmatch(r"([A-Z0-9_\-]{1,8})(?:\.([A-Z0-9_\-]{1,3}))?", name)
    return m is not None


def short_name(name, used):
    """8.3 name (11 bytes) for a file; ~N alias if a long name is needed."""
    if is_short_name(name):
        base, _, ext = name.partition(".")
        return (base.ljust(8) + ext.ljust(3)).encode("ascii"), False
    stem, _, ext = name.rpartition(".") if "." in name else (name, "", "")
    clean = lambda s: re.sub(r"[^A-Z0-9_\-]", "", s.upper())
    base, ext = clean(stem)[:6] or "FILE", clean(ext)[:3]
    for n in range(1, 10):
        sn = (f"{base}~{n}".ljust(8) + ext.ljust(3)).encode("ascii")
        if sn not in used:
            return sn, True
    raise ValueError(f"too many similar names: {name}")


def lfn_checksum(sn):
    s = 0
    for b in sn:
        s = (((s & 1) << 7) + (s >> 1) + b) & 0xFF
    return s


def lfn_entries(name, sn):
    chars = [ord(c) for c in name]
    if len(chars) % 13:
        chars += [0x0000] + [0xFFFF] * (12 - len(chars) % 13)
    parts = [chars[i:i + 13] for i in range(0, len(chars), 13)]
    csum = lfn_checksum(sn)
    out = []
    for seq, part in enumerate(parts, 1):
        e = bytearray(32)
        e[0] = seq | (0x40 if seq == len(parts) else 0)
        for i, c in enumerate(part[:5]):
            e[1 + 2 * i:3 + 2 * i] = c.to_bytes(2, "little")
        e[11] = 0x0F
        e[13] = csum
        for i, c in enumerate(part[5:11]):
            e[14 + 2 * i:16 + 2 * i] = c.to_bytes(2, "little")
        for i, c in enumerate(part[11:13]):
            e[28 + 2 * i:30 + 2 * i] = c.to_bytes(2, "little")
        out.append(bytes(e))
    return list(reversed(out))  # last part first on disk


def dir_entry(sn, attr, cluster, size, mtime):
    e = bytearray(32)
    e[0:11] = sn
    e[11] = attr
    date, tim = dos_datetime(mtime)
    for off in (14, 22):          # creation and write time
        e[off:off + 2] = tim.to_bytes(2, "little")
    for off in (16, 18, 24):      # creation, access, write date
        e[off:off + 2] = date.to_bytes(2, "little")
    e[26:28] = cluster.to_bytes(2, "little")
    e[28:32] = size.to_bytes(4, "little")
    return bytes(e)


def build(files):
    root_sectors = ROOT_ENTRIES * 32 // SECTOR
    fat_sectors = 1
    while True:
        clusters = TOTAL_SECTORS - RESERVED - NUM_FATS * fat_sectors - root_sectors
        need = ((clusters + 2) * 3 + 1) // 2
        if need <= fat_sectors * SECTOR:
            break
        fat_sectors += 1
    data_start = RESERVED + NUM_FATS * fat_sectors + root_sectors

    # Boot sector / BPB
    boot = bytearray(SECTOR)
    boot[0:3] = b"\xEB\x3C\x90"
    boot[3:11] = b"MSWIN4.1"
    boot[11:13] = SECTOR.to_bytes(2, "little")
    boot[13] = 1                                   # sectors per cluster
    boot[14:16] = RESERVED.to_bytes(2, "little")
    boot[16] = NUM_FATS
    boot[17:19] = ROOT_ENTRIES.to_bytes(2, "little")
    boot[19:21] = TOTAL_SECTORS.to_bytes(2, "little")
    boot[21] = 0xF8                                # media: fixed disk
    boot[22:24] = fat_sectors.to_bytes(2, "little")
    boot[24:26] = (1).to_bytes(2, "little")        # sectors per track
    boot[26:28] = (1).to_bytes(2, "little")        # heads
    boot[36] = 0x80                                # drive number
    boot[38] = 0x29                                # extended boot signature
    boot[39:43] = VOLUME_ID.to_bytes(4, "little")
    boot[43:54] = LABEL.ljust(11).encode("ascii")
    boot[54:62] = b"FAT12   "
    boot[510:512] = b"\x55\xAA"

    fat = [0] * (clusters + 2)
    fat[0], fat[1] = 0xFF8, 0xFFF
    root = [dir_entry(LABEL.ljust(11).encode("ascii"), 0x08, 0, 0, time.time())]
    data = bytearray()
    used = set()
    next_cluster = 2

    for src, name in files:
        with open(src, "rb") as f:
            content = f.read()
        mtime = os.path.getmtime(src)
        sn, needs_lfn = short_name(name, used)
        used.add(sn)
        n_clusters = max(1, (len(content) + SECTOR - 1) // SECTOR)
        if next_cluster + n_clusters > clusters + 2:
            raise ValueError("files do not fit on the volume; raise TOTAL_SECTORS")
        first = next_cluster
        for c in range(first, first + n_clusters):
            fat[c] = c + 1
        fat[first + n_clusters - 1] = 0xFFF
        next_cluster += n_clusters
        if needs_lfn:
            root += lfn_entries(name, sn)
        root.append(dir_entry(sn, 0x20, first if content else 0, len(content), mtime))
        data += content + bytes(n_clusters * SECTOR - len(content))

    if len(root) > ROOT_ENTRIES:
        raise ValueError("too many directory entries")

    fat_bytes = bytearray(fat_sectors * SECTOR)
    for i in range(0, len(fat), 2):
        a = fat[i]
        b = fat[i + 1] if i + 1 < len(fat) else 0
        off = i * 3 // 2
        fat_bytes[off] = a & 0xFF
        fat_bytes[off + 1] = ((a >> 8) & 0x0F) | ((b & 0x0F) << 4)
        if off + 2 < len(fat_bytes):
            fat_bytes[off + 2] = (b >> 4) & 0xFF

    root_bytes = b"".join(root).ljust(root_sectors * SECTOR, b"\0")
    image = bytes(boot) + bytes(fat_bytes) * NUM_FATS + root_bytes + bytes(data)
    assert len(image) == (data_start + next_cluster - 2) * SECTOR
    return image


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    out = sys.argv[1]
    files = []
    for arg in sys.argv[2:]:
        src, _, name = arg.rpartition("=")
        files.append((src, name))
    image = build(files)

    if out.endswith(".img"):       # raw image, for checking with fsck/mtools
        with open(out, "wb") as f:
            f.write(image + bytes(TOTAL_SECTORS * SECTOR - len(image)))
        return

    lines = [
        "// Generated by scripts/make_disk_image.py - do not edit.",
        "#include <stdint.h>",
        f"const uint32_t disk_total_sectors = {TOTAL_SECTORS};",
        f"const uint32_t disk_image_size = {len(image)};",
        "const uint8_t disk_image[] = {",
    ]
    for i in range(0, len(image), 16):
        lines.append("    " + ", ".join(f"0x{b:02x}" for b in image[i:i + 16]) + ",")
    lines.append("};")
    tmp = out + ".tmp"
    with open(tmp, "w") as f:
        f.write("\n".join(lines) + "\n")
    os.replace(tmp, out)
    print(f"disk image: {len(image)} bytes used of {TOTAL_SECTORS * SECTOR}, "
          f"files: {', '.join(n for _, n in files)}")


if __name__ == "__main__":
    main()
