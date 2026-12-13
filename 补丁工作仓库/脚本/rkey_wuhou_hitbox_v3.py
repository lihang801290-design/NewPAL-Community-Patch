"""Clean Wuhou R-key crash fix, Water Demon (0x270) and 3P turtle (0x2d1) hitbox parity on v0.3.4-beta.4."""
import argparse
import hashlib
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import flash_v4 as pe
import gu_batch_v6 as compiler


BASE_SHA256 = "2d2208e09a481889a82893aed0f13acf6eb19c20cfc7b56febb93487b0ee108d"
DAMAGE_SKILLS = [
    0x2A7, 0x2A8, 0x2A9, 0x2AA, 0x2AC, 0x2AD, 0x2AE, 0x2AF,
    0x2B0, 0x2B1, 0x2B2, 0x2B3, 0x2B6, 0x2B7, 0x2B8,
    0x1807, 0x1936, 0x1969, 0x199B, 0x19CD, 0x19FE,
]


def jmp32(src_va: int, dst_va: int) -> bytes:
    return b"\xe9" + struct.pack("<i", dst_va - (src_va + 5))


def call32(src_va: int, dst_va: int) -> bytes:
    return b"\xe8" + struct.pack("<i", dst_va - (src_va + 5))


def jcc32(opcode2: bytes, src_va: int, dst_va: int) -> bytes:
    return opcode2 + struct.pack("<i", dst_va - (src_va + 6))


def build(source: bytes, build_dir: Path) -> bytes:
    digest = hashlib.sha256(source).hexdigest()
    if digest != BASE_SHA256:
        raise ValueError(f"Expected v0.3.4-beta.4 base ({BASE_SHA256}), got {digest}")

    header, opt, sections = pe.pe_info(source)
    name, size, rva, disk_size, raw = sections[-1]
    assert name == b".palhov" and size == disk_size and raw + disk_size == len(source)
    origin = 0x400000 + rva + size
    helper_origin = (origin + 0xFFF) & ~0xFFF

    compiler.OUT = build_dir
    compiler.__file__ = str(HERE / "coop_repeat_clean.c")
    blob, meta = compiler.helper(helper_origin)
    symbols = meta["symbols"]
    new_prep = symbols["PrepareRepeatTargets"]

    payload_helper = bytearray(blob)
    struct.pack_into("<I", payload_helper, symbols["DamageCoopCount"] - helper_origin, len(DAMAGE_SKILLS))
    for i, sk in enumerate(DAMAGE_SKILLS):
        struct.pack_into("<I", payload_helper, symbols["DamageCoops"] - helper_origin + i * 4, sk)

    def pad16() -> None:
        while (helper_origin + len(payload_helper)) & 0xF:
            payload_helper.append(0)

    # 1. Preserve Wuhou (0x5a) in FUN_004cad90's 0..19 loop
    pad16()
    stub1_va = helper_origin + len(payload_helper)
    stub1 = bytearray()
    stub1 += b"\x81\x7c\x24\x04\xd4\x07\x00\x00"
    stub1 += b"\x74\x05"
    stub1 += jmp32(stub1_va + len(stub1), 0x004EB050)
    stub1 += b"\xc3"
    payload_helper.extend(stub1)

    # 2. NULL guard on FUN_004ddd60(role, 0xb8) @ 0x004D6791
    pad16()
    stub2_va = helper_origin + len(payload_helper)
    stub2 = bytearray()
    stub2 += b"\x8b\x55\x9c\x85\xd2"
    je_null_pos = len(stub2)
    stub2 += b"\x0f\x84\x00\x00\x00\x00"
    stub2 += b"\x83\x3a\xfe"
    stub2 += jcc32(b"\x0f\x84", stub2_va + len(stub2), 0x004D679F)
    stub2 += jmp32(stub2_va + len(stub2), 0x004D6799)
    null_path_va = stub2_va + len(stub2)
    struct.pack_into("<i", stub2, je_null_pos + 2, null_path_va - (stub2_va + je_null_pos + 6))
    stub2 += b"\xc7\x45\xe8\x01\x00\x00\x00"
    stub2 += jmp32(stub2_va + len(stub2), 0x004D6824)
    payload_helper.extend(stub2)

    # 3. Water Demon (0x270) click hitbox recomputation around screen foot coords
    pad16()
    stub3_va = helper_origin + len(payload_helper)
    stub3 = bytearray()
    stub3 += b"\x8b\x4d\xfc\x0f\xb7\x51\x04\x2b\x55\xec\x89\x55\xe4"
    stub3 += b"\x0f\xb7\x41\x06\x2b\x45\xe8\x89\x45\xe0"
    stub3 += b"\x8d\x4a\xb0\x89\x4d\xc4"
    stub3 += b"\x8d\x8a\x90\x00\x00\x00\x89\x4d\xcc"
    stub3 += b"\x8d\x88\x50\xff\xff\xff\x89\x4d\xc0"
    stub3 += b"\x8d\x48\x20\x89\x4d\xc8"
    stub3 += jmp32(stub3_va + len(stub3), 0x00493425)
    payload_helper.extend(stub3)

    # 4-6. 3-person shrine turtle (0x2d1) parity with 0x2cf
    pad16()
    stub4_va = helper_origin + len(payload_helper)
    stub4 = bytearray(b"\x81\x39\xcf\x02\x00\x00")
    stub4 += jcc32(b"\x0f\x84", stub4_va + len(stub4), 0x0045D3AB)
    stub4 += b"\x81\x39\xd1\x02\x00\x00"
    stub4 += jcc32(b"\x0f\x84", stub4_va + len(stub4), 0x0045D3AB)
    stub4 += jmp32(stub4_va + len(stub4), 0x0045D3B1)
    payload_helper.extend(stub4)

    pad16()
    stub5_va = helper_origin + len(payload_helper)
    stub5 = bytearray(b"\x81\x3a\xcf\x02\x00\x00")
    stub5 += jcc32(b"\x0f\x84", stub5_va + len(stub5), 0x0045E329)
    stub5 += b"\x81\x3a\xd1\x02\x00\x00"
    stub5 += jcc32(b"\x0f\x84", stub5_va + len(stub5), 0x0045E329)
    stub5 += jmp32(stub5_va + len(stub5), 0x0045E354)
    payload_helper.extend(stub5)

    pad16()
    stub6_va = helper_origin + len(payload_helper)
    stub6 = bytearray(b"\x81\x38\xcf\x02\x00\x00")
    stub6 += jcc32(b"\x0f\x84", stub6_va + len(stub6), 0x004933C5)
    stub6 += b"\x81\x38\xd1\x02\x00\x00"
    stub6 += jcc32(b"\x0f\x84", stub6_va + len(stub6), 0x004933C5)
    stub6 += jmp32(stub6_va + len(stub6), 0x00493405)
    payload_helper.extend(stub6)

    while ((helper_origin - origin) + len(payload_helper)) & 0xFFF:
        payload_helper.append(0)

    payload = bytes(helper_origin - origin) + bytes(payload_helper)
    result = bytearray(source + payload)

    def patch(va: int, expected: bytes, after: bytes) -> None:
        at = pe.rva_offset(source, va - 0x400000)
        actual = source[at:at + len(expected)]
        if actual != expected:
            raise ValueError(f"Unexpected bytes at {hex(va)}: {actual.hex()}")
        assert len(expected) == len(after)
        result[at:at + len(after)] = after

    patch(0x004CAE2E, bytes.fromhex("e81d020200"), call32(0x004CAE2E, stub1_va))
    patch(0x004D6791, bytes.fromhex("8b559c833afe7406"), jmp32(0x004D6791, stub2_va) + b"\x90\x90\x90")
    patch(0x0142F002, bytes.fromhex("e8edf0ffff"), call32(0x0142F002, new_prep))
    patch(0x00493413, bytes.fromhex("8b55e483c2328955cc8b45e083c0328945c8"), jmp32(0x00493413, stub3_va) + b"\x90" * 13)
    patch(0x0045D3A3, bytes.fromhex("8139cf0200007506"), jmp32(0x0045D3A3, stub4_va) + b"\x90\x90\x90")
    patch(0x0045E321, bytes.fromhex("813acf020000752b"), jmp32(0x0045E321, stub5_va) + b"\x90\x90\x90")
    patch(0x004933BD, bytes.fromhex("8138cf0200007540"), jmp32(0x004933BD, stub6_va) + b"\x90\x90\x90")

    section = opt + struct.unpack_from("<H", source, header + 20)[0] + (len(sections) - 1) * 40
    for at, value in (
        (section + 8, size + len(payload)),
        (section + 16, disk_size + len(payload)),
        (opt + 4, struct.unpack_from("<I", source, opt + 4)[0] + len(payload)),
        (opt + 56, rva + size + len(payload)),
        (opt + 64, 0),
    ):
        struct.pack_into("<I", result, at, value)

    return bytes(result)


def main() -> None:
    parser = argparse.ArgumentParser(description="Build clean Wuhou/R-key/hitbox candidate from beta.4.")
    parser.add_argument("--base", type=Path, required=True, help="Path to clean v0.3.4-beta.4 EXE")
    parser.add_argument("--out", type=Path, required=True, help="Output EXE path")
    parser.add_argument("--build-dir", type=Path, default=Path(".build-rkey"), help="Scratch dir for helper obj/dll")
    args = parser.parse_args()
    built = build(args.base.read_bytes(), args.build_dir)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(built)
    print(f"wrote {args.out} ({len(built)} bytes, sha256={hashlib.sha256(built).hexdigest()})")


if __name__ == "__main__":
    main()
