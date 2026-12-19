#!/usr/bin/env python3
"""Build the radio package delta from the supported stock ARM ELF."""

import argparse
import hashlib
from pathlib import Path
import struct
import subprocess
import tempfile

STOCK_SHA256 = "32431c6b74c8ba531fcc10c50748075416e0f7dc1a3f903f182d816a0f3f5fc2"
REGION_LIMITS = {
    0x16828: 0x1682C,
    0x16898: 0x168F4,
    0x3A398: 0x3A39C,
    0x3A3BC: 0x3A3C0,
    0x3A3D8: 0x3A3DC,
    0x3B3DC: 0x3B3E0,
    0x3B3F8: 0x3B3FC,
    0x3B498: 0x3B4E8,
    0x3BD94: 0x3BDE4,
    0x3DD18: 0x3DD1C,
}


def patch_sections(obj):
    ident = obj[:16]
    if ident[:7] != b"\x7fELF\x01\x01\x01" or struct.unpack_from("<HH", obj, 16) != (1, 40):
        raise ValueError("expected a little-endian ARM ELF32 object")
    table_offset = struct.unpack_from("<I", obj, 32)[0]
    entry_size, count, names_index = struct.unpack_from("<HHH", obj, 46)
    if entry_size != 40:
        raise ValueError("unexpected ELF32 section entry size")
    sections = [struct.unpack_from("<10I", obj, table_offset + i * entry_size) for i in range(count)]
    names_start, names_size = sections[names_index][4:6]
    names = obj[names_start:names_start + names_size]

    patches = {}
    for name_index, kind, flags, _, offset, size, *_ in sections:
        if kind in (4, 9) and size:
            raise ValueError("patch code contains unresolved relocations")
        name = names[name_index:names.index(b"\0", name_index)].decode("ascii")
        if not name.startswith(".patch_"):
            continue
        address = int(name.removeprefix(".patch_"), 16)
        if (kind, flags) != (1, 6) or address in patches:
            raise ValueError(f"invalid patch section {name}")
        if not size or size % 4 or address + size > REGION_LIMITS[address]:
            raise ValueError(f"patch section {name} exceeds its reserved instructions")
        patches[address] = obj[offset:offset + size]
    if patches.keys() != REGION_LIMITS.keys():
        raise ValueError("patch does not cover the expected set of regions")
    return patches


def write_header(output, image, patches):
    def as_bytes(data):
        return "".join(f"\\x{byte:02x}" for byte in data)

    lines = ["/* Generated from the supported stock ELF and radio.s by build.py. */",
             "static const struct patch_region patch_regions[] = {"]
    for offset, data in sorted(patches.items()):
        original = image[offset:offset + len(data)]
        lines.extend((f"    {{0x{offset:x}, {len(data)},",
                      f'     "{as_bytes(original)}",',
                      f'     "{as_bytes(data)}"}},'))
    lines.append("};")
    output.write_text("\n".join(lines) + "\n", encoding="ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stock", type=Path)
    parser.add_argument("--clang", default="clang")
    parser.add_argument("--payload", type=Path)
    parser.add_argument("--patched", type=Path)
    parser.add_argument("--header", type=Path)
    args = parser.parse_args()

    image = bytearray(args.stock.read_bytes())
    stock_hash = hashlib.sha256(image).hexdigest()
    if stock_hash != STOCK_SHA256:
        raise ValueError(f"unsupported stock ELF SHA-256 {stock_hash}")

    source = Path(__file__).with_name("radio.s")
    with tempfile.TemporaryDirectory() as folder:
        obj = Path(folder) / "radio.o"
        subprocess.run([args.clang, "--target=armv7-linux-gnueabi", "-c", source, "-o", obj], check=True)
        patches = patch_sections(obj.read_bytes())

    if args.header:
        write_header(args.header, image, patches)

    records = []
    for offset, data in sorted(patches.items()):
        image[offset:offset + len(data)] = data
        filename = f"{offset:05x}.bin"
        records.append(f"{offset} ./payload/{filename}\n")
        if args.payload:
            args.payload.mkdir(parents=True, exist_ok=True)
            (args.payload / filename).write_bytes(data)
    if args.payload:
        (args.payload / "patch.txt").write_text("".join(records), encoding="ascii")
    if args.patched:
        with args.patched.open("xb") as output:
            output.write(image)
    print(hashlib.sha256(image).hexdigest())


if __name__ == "__main__":
    main()
