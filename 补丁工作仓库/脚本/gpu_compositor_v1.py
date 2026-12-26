# -*- coding: utf-8 -*-
"""Compile gpu_compositor_v1.c onto clean rkey-wuhou-clean-v3 backup -> offline candidate only."""
import hashlib
import json
import struct
from pathlib import Path
import flash_v4 as pe
import gu_batch_v6 as compiler

ROOT = pe.ROOT
OUT = ROOT / "补丁工作仓库/候选版本/gpu-compositor-v1"
EXPECTED_BASE_SHA256 = "a51269c11451e6a7f1f1053a2edaed8d2a836fdbe5a83223d6baca882c39b847"
SOURCE = ROOT / "修改exe备份" / f"NewPAL_Release.exe.before-super-xbr-menu-v1-{EXPECTED_BASE_SHA256}"

HOOKS = [
    (0x4a9f1f, pe.branch(0xe8, 0x4a9f1f, 0x4aab30), lambda s, va: pe.branch(0xe8, va, s["HookGetDesktopSize"])),
    (0x4ad42c, pe.branch(0xe8, 0x4ad42c, 0x509d19), lambda s, va: pe.branch(0xe8, va, s["HookCreateWindow"])),
    (0x4ac5d7, pe.branch(0xe8, 0x4ac5d7, 0x509c5f), lambda s, va: pe.branch(0xe8, va, s["HookRenderCopy"])),
    (0x4bb6d0, pe.branch(0xe9, 0x4bb6d0, 0x5e72c3) + b"\x90" * 5, lambda s, va: pe.branch(0xe9, va, s["Opt5Draw"]) + b"\x90" * 5),
    (0x4b9550, pe.branch(0xe9, 0x4b9550, 0x5e7465) + b"\x90" * 6, lambda s, va: pe.branch(0xe9, va, s["Opt5Input"]) + b"\x90" * 6),
    (0x4b8258, pe.u32(3), lambda s, va: pe.u32(4)),
    (0x4ba703, pe.u32(3), lambda s, va: pe.u32(4)),
    (0x5e3000, pe.branch(0xe9, 0x5e3000, 0x5e716e), lambda s, va: pe.branch(0xe9, va, s["Opt5Disabled"])),
    (0x492879, pe.branch(0xe8, 0x492879, 0x466da0), lambda s, va: pe.branch(0xe8, va, s["HookMapObjectInsert"])),
    (0x48c396, pe.u32(0x0048ba20), lambda s, va: pe.u32(s["HookScaledRleBlit"])),
    (0x5de11c, pe.branch(0xe8, 0x5de11c, 0x48ba20), lambda s, va: pe.branch(0xe8, va, s["HookScaledRleBlit"])),
    (0x474bdc, pe.branch(0xe8, 0x474bdc, 0x471b60), lambda s, va: pe.branch(0xe8, va, s["HookRenderMapObjects"])),
    (0x476540, bytes.fromhex("558bec83ec10"), lambda s, va: pe.branch(0xe9, va, s["HookDrawSprite"]) + b"\x90"),
    (0x47012f, bytes.fromhex("8b4d088b510c81e200010000"), lambda s, va: bytes.fromhex("8b4d08") + pe.branch(0xe8, va + 3, s["@HookShouldDrawActorShadow@4"]) + bytes.fromhex("85c09090")),
    (0x47017b, pe.branch(0xe8, 0x47017b, 0x4707f0), lambda s, va: pe.branch(0xe8, va, s["HookDrawActorShadow"])),
    (0x4aa190, bytes.fromhex("558bec83ec14"), lambda s, va: pe.branch(0xe9, va, s["@HookDrawSurface@20"]) + b"\x90"),
    (0x474be6, pe.branch(0xe8, 0x474be6, 0x4740d0), lambda s, va: pe.branch(0xe8, va, s["HookPostMapEffect"])),
    (0x474bee, pe.branch(0xe8, 0x474bee, 0x470b30), lambda s, va: pe.branch(0xe8, va, s["HookPostMapParticles"])),
    (0x474c12, pe.branch(0xe8, 0x474c12, 0x46e770), lambda s, va: pe.branch(0xe8, va, s["HookPostMapBirds"])),
    (0x474c24, pe.branch(0xe8, 0x474c24, 0x46eb50), lambda s, va: pe.branch(0xe8, va, s["HookPostMapClouds"])),
    (0x474c29, pe.branch(0xe8, 0x474c29, 0x4710e0), lambda s, va: pe.branch(0xe8, va, s["HookPostMapRipple"])),
    (0x474c41, pe.branch(0xe8, 0x474c41, 0x470900), lambda s, va: pe.branch(0xe8, va, s["HookPostMapLantern"])),
    (0x474c63, pe.branch(0xe8, 0x474c63, 0x4740d0), lambda s, va: pe.branch(0xe8, va, s["HookPostMapEffect"])),
    (0x474c8a, pe.branch(0xe8, 0x474c8a, 0x470fc0), lambda s, va: pe.branch(0xe8, va, s["HookApplyScreenTint"])),
    (0x473cc6, pe.branch(0xe8, 0x473cc6, 0x467930), lambda s, va: pe.branch(0xe8, va, s["HookMainLoopOverlay"])),
    (0x4af27c, pe.branch(0xe8, 0x4af27c, 0x5e4000), lambda s, va: pe.branch(0xe8, va, s["HookInputFrame"])),
    (0x49dd52, pe.branch(0xe9, 0x49dd52, 0x5e38fe) + b"\x90\x90", lambda s, va: pe.branch(0xe9, va, s["HookMapTransitionExit"]) + b"\x90\x90"),
]


def u16(b, p):
    return struct.unpack_from("<H", b, p)[0]


def u32(b, p):
    return struct.unpack_from("<I", b, p)[0]


def candidate(source: bytes):
    sha = hashlib.sha256(source).hexdigest()
    if sha != EXPECTED_BASE_SHA256:
        raise ValueError(f"Expected baseline {EXPECTED_BASE_SHA256}, got {sha}")

    header, opt, sections = pe.pe_info(source)
    name, vs, rva, rs, rp = sections[-1]
    assert name == b".palhov" and vs == rs and rp + rs == len(source)
    origin = pe.IMAGE_BASE + rva + rs

    old_out, old_file = compiler.OUT, compiler.__file__
    try:
        compiler.OUT = OUT
        compiler.__file__ = __file__
        blob, plan = compiler.helper(origin)
    finally:
        compiler.OUT = old_out
        compiler.__file__ = old_file

    data = bytearray(source + blob)
    syms = plan["symbols"]
    changed = []
    for va, expected, make_after in HOOKS:
        off = pe.rva_offset(source, va - pe.IMAGE_BASE)
        actual = bytes(source[off : off + len(expected)])
        if actual != expected:
            raise ValueError(f"Unexpected bytes @ {hex(va)}: got {actual.hex(' ')}, expected {expected.hex(' ')}")
        after = make_after(syms, va)
        assert len(after) == len(expected)
        data[off : off + len(after)] = after
        changed.append(dict(va=hex(va), offset=hex(off), before=expected.hex(), after=after.hex()))

    sh = opt + u16(source, header + 20) + (len(sections) - 1) * 40
    for off, value in (
        (sh + 8, vs + len(blob)),
        (sh + 16, rs + len(blob)),
        (opt + 4, u32(source, opt + 4) + len(blob)),
        (opt + 56, rva + rs + len(blob)),
        (opt + 64, 0),
    ):
        data[off : off + 4] = pe.u32(value)

    plan.update(
        baseline_sha256=sha,
        candidate_sha256=hashlib.sha256(data).hexdigest(),
        origin=hex(origin),
        appended_size=len(blob),
        bytes=len(data),
        changed_regions=changed,
        status="candidate built; pending offline verification",
    )
    return bytes(data), plan


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    data, plan = candidate(SOURCE.read_bytes())
    exe_out = OUT / "NewPAL_Release.exe"
    exe_out.write_bytes(data)
    (OUT / "plan.json").write_text(json.dumps(plan, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(dict(
        candidate_sha256=plan["candidate_sha256"],
        origin=plan["origin"],
        appended_size=plan["appended_size"],
        symbols={k: hex(v) for k, v in plan["symbols"].items()},
    ), ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
