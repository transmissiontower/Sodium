#!/usr/bin/env python3
"""Format a disk for U-Boot or an unpartitioned data volume."""

import argparse
from pathlib import Path
import struct
import subprocess
import uuid
import zlib

SECTOR_SIZE = 512
GPT_ENTRY_SIZE = 128
GPT_ENTRY_COUNT = 128
GPT_ENTRY_SECTORS = GPT_ENTRY_SIZE * GPT_ENTRY_COUNT // SECTOR_SIZE
BASIC_DATA = uuid.UUID("ebd0a0a2-b9e5-4433-87c0-68b6b72699c7")


def write_gpt(image, disk_sectors, start, end):
    protective_mbr = bytearray(SECTOR_SIZE)
    # GPT requires a protective partition entry. The boot code area stays zero.
    struct.pack_into("<B3sB3sII", protective_mbr, 446, 0, b"\0\x02\0",
                     0xEE, b"\xff\xff\xff", 1, min(disk_sectors - 1, 0xFFFFFFFF))
    protective_mbr[510:] = b"\x55\xaa"
    image.seek(0)
    image.write(protective_mbr)

    entries = bytearray(GPT_ENTRY_COUNT * GPT_ENTRY_SIZE)
    struct.pack_into("<16s16sQQQ72s", entries, 0, BASIC_DATA.bytes_le,
                     uuid.uuid4().bytes_le, start, end, 0, "Sodium".encode("utf-16-le"))
    entries_crc = zlib.crc32(entries)
    disk_guid = uuid.uuid4().bytes_le
    backup = disk_sectors - 1
    first_usable = 2 + GPT_ENTRY_SECTORS
    last_usable = backup - GPT_ENTRY_SECTORS - 1

    for current, alternate, entries_lba in ((1, backup, 2),
                                            (backup, 1, backup - GPT_ENTRY_SECTORS)):
        header = bytearray(SECTOR_SIZE)
        struct.pack_into("<8sIIIIQQQQ16sQIII", header, 0, b"EFI PART", 0x10000, 92, 0, 0,
                         current, alternate, first_usable, last_usable, disk_guid, entries_lba,
                         GPT_ENTRY_COUNT, GPT_ENTRY_SIZE, entries_crc)
        struct.pack_into("<I", header, 16, zlib.crc32(header[:92]))
        image.seek(entries_lba * SECTOR_SIZE)
        image.write(entries)
        image.seek(current * SECTOR_SIZE)
        image.write(header)


def clear_boot_code(image, start, fat_bits, max_sectors):
    base = start * SECTOR_SIZE
    image.seek(base)
    sector = image.read(SECTOR_SIZE)
    if len(sector) != SECTOR_SIZE or sector[510:] != b"\x55\xaa":
        raise ValueError("mkfs.fat did not write a valid FAT boot sector")

    short_count, = struct.unpack_from("<H", sector, 19)
    long_count, = struct.unpack_from("<I", sector, 32)
    volume_sectors = short_count or long_count
    if not 0 < volume_sectors <= max_sectors:
        raise ValueError("FAT volume extends beyond the space reserved for it")

    # The first three bytes of the BPB retain the jump pattern required by FAT.
    # Do not install any executable payload at its target.
    code_start = 90 if fat_bits == 32 else 62
    offsets = [0]
    if fat_bits == 32:
        backup, = struct.unpack_from("<H", sector, 50)
        if backup not in (0, 0xFFFF):
            reserved, = struct.unpack_from("<H", sector, 14)
            if backup >= min(reserved, volume_sectors):
                raise ValueError("FAT backup boot sector lies outside the reserved area")
            offsets.append(backup)

    for offset in offsets:
        image.seek(base + offset * SECTOR_SIZE + code_start)
        image.write(bytes(510 - code_start))
    return volume_sectors


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mkfs")
    parser.add_argument("image", type=Path)
    parser.add_argument("fat_bits", type=int, choices=(16, 32))
    parser.add_argument("size_mib", type=int)
    parser.add_argument("--partition-start", type=int, default=0)
    args = parser.parse_args()

    disk_sectors = args.size_mib * (1024 * 1024 // SECTOR_SIZE)
    start = args.partition_start
    end = disk_sectors - 1
    if start:
        end -= 1 + GPT_ENTRY_SECTORS
        if start < 2 + GPT_ENTRY_SECTORS or start >= end:
            parser.error("partition start is outside the GPT usable area")
    if disk_sectors <= 0:
        parser.error("image size must be positive")
    # mkfs.fat sizes the filesystem in 1024-byte blocks.
    volume_sectors = ((end - start + 1) // 2) * 2

    with args.image.open("wb") as image:
        image.truncate((start + volume_sectors) * SECTOR_SIZE)
    subprocess.run([args.mkfs, "-F", str(args.fat_bits), "--mbr=n", f"--offset={start}",
                    str(args.image)], check=True)
    with args.image.open("r+b") as image:
        volume_sectors = clear_boot_code(image, start, args.fat_bits, volume_sectors)
        if start:
            image.truncate(disk_sectors * SECTOR_SIZE)
            write_gpt(image, disk_sectors, start, start + volume_sectors - 1)


if __name__ == "__main__":
    main()
