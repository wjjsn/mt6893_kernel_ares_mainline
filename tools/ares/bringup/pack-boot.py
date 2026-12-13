#!/usr/bin/env python3
"""Build an ares boot image using the current device's Android v2 layout."""

import argparse
import gzip
import hashlib
from pathlib import Path
import struct
import subprocess
import zlib


PAGE = 2048
HEADER_SIZE = 1660
KERNEL_ADDR = 0x40080000
RAMDISK_ADDR = 0x51100000
TAGS_ADDR = 0x47C80000
ARM64_MAGIC = b"ARM\x64"
DT_MAGIC = b"\xd0\x0d\xfe\xed"


def align(size):
    return (size + PAGE - 1) & -PAGE


def parse_boot(data):
    if len(data) < PAGE or data[:8] != b"ANDROID!":
        raise ValueError("not an Android boot image")
    kernel_size, kernel_addr, ramdisk_size, ramdisk_addr, second_size, _, tags, page, version = (
        struct.unpack_from("<9I", data, 8)
    )
    recovery_size, recovery_offset, header_size, dtb_size, dtb_addr = (
        struct.unpack_from("<IQIIQ", data, 1632)
    )
    if (version, page, header_size) != (2, PAGE, HEADER_SIZE):
        raise ValueError("expected Android boot header v2 and 2048-byte pages")
    if (kernel_addr, ramdisk_addr, tags) != (KERNEL_ADDR, RAMDISK_ADDR, TAGS_ADDR):
        raise ValueError("unexpected ares load addresses")
    if second_size or recovery_size or recovery_offset:
        raise ValueError("unsupported second-stage or recovery DTBO data")
    ramdisk_offset = PAGE + align(kernel_size)
    dtb_offset = ramdisk_offset + align(ramdisk_size)
    if not all((kernel_size, ramdisk_size, dtb_size)) or dtb_offset + dtb_size > len(data):
        raise ValueError("truncated or empty boot payload")
    return (
        data[:PAGE], data[PAGE:PAGE + kernel_size],
        data[ramdisk_offset:ramdisk_offset + ramdisk_size],
        data[dtb_offset:dtb_offset + dtb_size], dtb_addr,
    )


def split_kernel(payload):
    decoder = zlib.decompressobj(wbits=31)
    kernel = decoder.decompress(payload)
    if not decoder.eof or kernel[56:60] != ARM64_MAGIC:
        raise ValueError("invalid gzip-compressed ARM64 Image")
    return kernel, decoder.unused_data


def complete_fdt(data):
    return len(data) >= 40 and data[:4] == DT_MAGIC and struct.unpack_from(">I", data, 4)[0] == len(data)


def boot_id(kernel, ramdisk, dtb):
    digest = hashlib.sha1()
    for part in (kernel, ramdisk, b"", b"", dtb):
        digest.update(part)
        digest.update(struct.pack("<I", len(part)))
    return digest.digest()


def pack_boot(header, kernel, ramdisk, dtb, dtb_addr):
    result = bytearray(header)
    struct.pack_into("<I", result, 8, len(kernel))
    struct.pack_into("<I", result, 16, len(ramdisk))
    struct.pack_into("<IQ", result, 1648, len(dtb), dtb_addr)
    result[576:608] = boot_id(kernel, ramdisk, dtb).ljust(32, b"\0")
    for part in (kernel, ramdisk, dtb):
        result.extend(part.ljust(align(len(part)), b"\0"))
    return bytes(result)


def read_reg(dtb, node):
    cells = subprocess.check_output(["fdtget", "-t", "x", dtb, node, "reg"], text=True)
    return [int(cell, 16) for cell in cells.split()]


def address_ranges(cells):
    if len(cells) % 4:
        raise ValueError("expected two address cells and two size cells")
    for hi, lo, size_hi, size_lo in zip(*[iter(cells)] * 4, strict=True):
        address = (hi << 32) | lo
        size = (size_hi << 32) | size_lo
        if size:
            yield address, address + size


def validate_load_ranges(runtime, image_size, ramdisk_size, dtb_addr, dtb_size):
    ram = list(address_ranges(read_reg(runtime, "/memory")))
    if read_reg(runtime, "/reserved-memory/mblock-17-pstore") != [0, 0x48090000, 0, 0xE0000]:
        raise ValueError("runtime FDT does not match the ares early boot log carveout")
    children = subprocess.check_output(["fdtget", "-l", runtime, "/reserved-memory"], text=True)
    reserved = []
    for name in children.splitlines():
        if name.startswith("mblock-"):
            reserved.extend((name, lo, hi) for lo, hi in address_ranges(
                read_reg(runtime, f"/reserved-memory/{name}")
            ))
    if not reserved:
        raise ValueError("the supplied runtime FDT has no LK mblocks")
    ranges = [
        ("kernel", KERNEL_ADDR, KERNEL_ADDR + image_size),
        ("ramdisk", RAMDISK_ADDR, RAMDISK_ADDR + ramdisk_size),
        ("boot DTB", dtb_addr, dtb_addr + dtb_size),
    ]
    for index, (name, lo, hi) in enumerate(ranges):
        if not any(lo >= start and hi <= end for start, end in ram):
            raise ValueError(f"{name} lies outside runtime DRAM: {lo:#x}..{hi:#x}")
        for other, start, end in reserved + ranges[:index]:
            if lo < end and start < hi:
                raise ValueError(f"{name} overlaps {other}: {lo:#x}..{hi:#x} vs {start:#x}..{end:#x}")
        print(f"{name}: {lo:#010x}..{hi:#010x} (end exclusive)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stock", required=True, type=Path)
    parser.add_argument("--runtime-fdt", required=True, type=Path)
    parser.add_argument("--image", required=True, type=Path)
    parser.add_argument("--ramdisk", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()

    stock = args.stock.read_bytes()
    header, stock_kernel, stock_ramdisk, dtb, dtb_addr = parse_boot(stock)
    stock_image, tail = split_kernel(stock_kernel)
    if not complete_fdt(dtb) or not complete_fdt(tail):
        raise ValueError("expected the current firmware's raw DTB and appended FDT")
    stock_control = pack_boot(header, stock_kernel, stock_ramdisk, dtb, dtb_addr)
    if stock_control != stock[:len(stock_control)]:
        raise ValueError("stock Android header or populated pages differ after repacking")

    image = bytearray(args.image.read_bytes())
    if image[56:60] != ARM64_MAGIC:
        raise ValueError("kernel is not an uncompressed ARM64 Image")
    stock_offset = struct.unpack_from("<Q", stock_image, 8)[0]
    struct.pack_into("<Q", image, 8, stock_offset)
    image_size = max(len(image), struct.unpack_from("<Q", image, 16)[0])
    ramdisk = args.ramdisk.read_bytes()
    if not gzip.decompress(ramdisk).startswith(b"070701"):
        raise ValueError("ramdisk is not a gzip-compressed newc archive")
    validate_load_ranges(args.runtime_fdt, image_size, len(ramdisk), dtb_addr, len(dtb))

    compressed = bytearray(gzip.compress(image, compresslevel=9, mtime=0))
    compressed[9] = stock_kernel[9]
    kernel_payload = compressed + tail
    result = pack_boot(header, kernel_payload, ramdisk, dtb, dtb_addr)
    if len(result) > len(stock):
        raise ValueError("candidate boot image exceeds the measured partition size")
    _, packed_kernel, packed_ramdisk, packed_dtb, packed_addr = parse_boot(result)
    if split_kernel(packed_kernel) != (image, tail) or (packed_ramdisk, packed_dtb, packed_addr) != (
        ramdisk, dtb, dtb_addr
    ):
        raise ValueError("candidate payload round trip failed")

    args.output.write_bytes(result)
    print(f"{args.output}: {len(result)} bytes; SHA-256 {hashlib.sha256(result).hexdigest()}")


if __name__ == "__main__":
    main()
