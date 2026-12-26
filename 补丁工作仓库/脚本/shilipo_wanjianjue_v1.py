"""Build and offline-verify the shilipo-wanjianjue-v1 patch for NewPAL_Release.exe.

Retained unapplied reference script (2026-12-26): not executed or installed yet.
Changes the ACH_Shilipo_SwordGod trigger skill check in FUN_004ea450 from
0x1907 (6407, 剑神, Lv.34) to 0x1902 (6402, 万剑诀, Lv.7) while keeping the
Shilipo scene range check (0x11..0x17, i.e., 17..23) intact.
"""
import argparse
import hashlib
import json
from pathlib import Path

import pefile

EXPECTED_IMAGE_BASE = 0x400000
WINDOW_VA = 0x004EA55E
WINDOW_RVA = 0x0EA55E
WINDOW_FILE_OFFSET = 0x0E995E
EXPECTED_WINDOW_HEX = (
    "81 7d 0c 07 19 00 00 "
    "75 2d "
    "83 3d 64 d0 53 00 11 "
    "72 24 "
    "83 3d 64 d0 53 00 17 "
    "77 1b "
    "68 f4 02 51 00 "
    "8b 0d 54 24 5b 00 "
    "e8 a7 75 01 00 "
    "8b 0d 54 24 5b 00 "
    "e8 0c 53 00 00"
)
EXPECTED_WINDOW = bytes.fromhex(EXPECTED_WINDOW_HEX)
SKILL_IMM_OFFSET = 0x0E9961
OLD_SKILL_BYTES = bytes.fromhex("07 19 00 00")  # 0x1907 (6407 剑神)
NEW_SKILL_BYTES = bytes.fromhex("02 19 00 00")  # 0x1902 (6402 万剑诀)
CHECK_RELOC_START_RVA = 0x0EA55E
CHECK_RELOC_END_RVA = 0x0EA565  # exclusive


def sha1_sha256(data: bytes) -> dict:
    return {
        "sha1": hashlib.sha1(data).hexdigest(),
        "sha256": hashlib.sha256(data).hexdigest(),
        "size": len(data),
    }


def find_overlapping_relocs(pe: pefile.PE, start_rva: int, end_rva: int) -> list:
    hits = []
    if not hasattr(pe, "DIRECTORY_ENTRY_BASERELOC"):
        return hits
    for block in pe.DIRECTORY_ENTRY_BASERELOC:
        for entry in block.entries:
            # IMAGE_REL_BASED_ABSOLUTE (0) is padding
            if entry.type == 0:
                continue
            # 32-bit HIGHLOW reloc spans 4 bytes
            entry_start = entry.rva
            entry_end = entry.rva + 4
            if entry_start < end_rva and entry_end > start_rva:
                hits.append({"rva": hex(entry.rva), "type": entry.type})
    return hits


def build_patch(input_path: Path, output_path: Path, report_path: Path) -> dict:
    raw = input_path.read_bytes()
    in_info = sha1_sha256(raw)

    pe = pefile.PE(data=raw, fast_load=False)
    try:
        image_base = pe.OPTIONAL_HEADER.ImageBase
        if image_base != EXPECTED_IMAGE_BASE:
            raise ValueError(f"Unexpected ImageBase: {hex(image_base)}")

        rva = WINDOW_VA - image_base
        if rva != WINDOW_RVA:
            raise ValueError(f"Unexpected RVA: {hex(rva)}")

        sec = pe.get_section_by_rva(rva)
        if sec is None or sec.Name.rstrip(b"\x00") != b".text":
            raise ValueError("Target VA is not in .text section")

        file_off = pe.get_offset_from_rva(rva)
        if file_off != WINDOW_FILE_OFFSET:
            raise ValueError(f"Unexpected file offset: {hex(file_off)}")

        reloc_hits = find_overlapping_relocs(
            pe, CHECK_RELOC_START_RVA, CHECK_RELOC_END_RVA
        )
        if reloc_hits:
            raise ValueError(f"Relocation overlap detected: {reloc_hits}")
    finally:
        pe.close()

    actual_window = raw[file_off : file_off + len(EXPECTED_WINDOW)]
    if actual_window != EXPECTED_WINDOW:
        raise ValueError(
            "Original 54-byte window mismatch:\n"
            f"  expected: {EXPECTED_WINDOW.hex(' ')}\n"
            f"  actual:   {actual_window.hex(' ')}"
        )

    if raw[SKILL_IMM_OFFSET : SKILL_IMM_OFFSET + 4] != OLD_SKILL_BYTES:
        raise ValueError("Skill ID immediate bytes do not match 0x1907")

    patched = bytearray(raw)
    patched[SKILL_IMM_OFFSET : SKILL_IMM_OFFSET + 4] = NEW_SKILL_BYTES
    patched_bytes = bytes(patched)

    if len(patched_bytes) != len(raw):
        raise ValueError("Output size changed unexpectedly")

    diffs = [
        {"file_offset": hex(i), "va": hex(WINDOW_VA + (i - file_off)), "old": hex(raw[i]), "new": hex(patched_bytes[i])}
        for i in range(len(raw))
        if raw[i] != patched_bytes[i]
    ]
    if diffs != [
        {
            "file_offset": hex(SKILL_IMM_OFFSET),
            "va": hex(WINDOW_VA + (SKILL_IMM_OFFSET - file_off)),
            "old": "0x7",
            "new": "0x2",
        }
    ]:
        raise ValueError(f"Unexpected diff set: {diffs}")

    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_bytes(patched_bytes)
    out_info = sha1_sha256(patched_bytes)

    report = {
        "patch_id": "shilipo-wanjianjue-v1",
        "description": "Change ACH_Shilipo_SwordGod trigger skill from 0x1907 (6407 剑神) to 0x1902 (6402 万剑诀) while keeping Shilipo scene range 17..23 (0x11..0x17).",
        "input": {"path": str(input_path), **in_info},
        "output": {"path": str(output_path), **out_info},
        "mapping": {
            "image_base": hex(EXPECTED_IMAGE_BASE),
            "section": ".text",
            "window_va": hex(WINDOW_VA),
            "window_rva": hex(WINDOW_RVA),
            "window_file_offset": hex(WINDOW_FILE_OFFSET),
            "window_length": len(EXPECTED_WINDOW),
        },
        "checks": {
            "image_base_ok": True,
            "section_is_text": True,
            "window_bytes_match_expected": True,
            "reloc_overlaps_checked_range": reloc_hits,
            "reloc_clean": len(reloc_hits) == 0,
            "size_unchanged": len(patched_bytes) == len(raw),
            "exact_single_byte_diff": True,
        },
        "diffs": diffs,
        "old_window_hex": actual_window.hex(" "),
        "new_window_hex": patched_bytes[file_off : file_off + len(EXPECTED_WINDOW)].hex(" "),
        "caveats": [
            "Only triggers when newly learning skill 0x1902 (local_14 == 0); saves that already learned 万剑诀 will not retroactively trigger.",
            "Static/offline verification only; live Steam achievement popup test is pending.",
        ],
    }
    report_path.parent.mkdir(parents=True, exist_ok=True)
    report_path.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return report


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--input", type=Path, required=True)
    ap.add_argument("--output", type=Path, required=True)
    ap.add_argument("--report", type=Path, required=True)
    args = ap.parse_args()
    report = build_patch(args.input, args.output, args.report)
    print(json.dumps(report, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
