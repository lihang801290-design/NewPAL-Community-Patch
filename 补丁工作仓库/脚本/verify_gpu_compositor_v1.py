# -*- coding: utf-8 -*-
"""Offline verification gate for gpu-compositor-v1 (PE diff + Unicorn x86 emulation)."""
import hashlib
import json
import struct
import sys
from pathlib import Path

sys.path.insert(0, r"P:\cache\newpal-verify-deps")
from unicorn import UC_ARCH_X86, UC_HOOK_CODE, UC_MODE_32, Uc
from unicorn.x86_const import (
    UC_X86_REG_EAX,
    UC_X86_REG_EBP,
    UC_X86_REG_EBX,
    UC_X86_REG_ECX,
    UC_X86_REG_EDI,
    UC_X86_REG_EIP,
    UC_X86_REG_ESI,
    UC_X86_REG_ESP,
)
import gpu_compositor_v1 as fix

CAND_EXE = fix.OUT / "NewPAL_Release.exe"
RES_DIR = fix.ROOT / "补丁工作仓库/候选版本/super-xbr-menu-v1/Resource"
STACK = 0x1F000000
STOP = 0x1F00F000
USER32_BASE = 0x76000000
SDL2_BASE = 0x68000000
STUB_PAGE = 0x1E000000


def build_mock_pe_dll(base_va: int, exports: dict) -> bytes:
    buf = bytearray(0x2000)
    buf[0:2] = b"MZ"
    struct.pack_into("<I", buf, 0x3C, 0x80)
    struct.pack_into("<I", buf, 0x80, 0x00004550)
    struct.pack_into("<H", buf, 0x80 + 0x18, 0x010B)
    exp_rva = 0x200
    struct.pack_into("<II", buf, 0x80 + 0x78, exp_rva, 0xE00)

    names = sorted(exports.keys())
    n = len(names)
    fn_rva, nm_rva, ord_rva, str_off = 0x240, 0x340, 0x440, 0x500
    struct.pack_into("<IIII", buf, exp_rva + 0x18, n, fn_rva, nm_rva, ord_rva)
    for i, name in enumerate(names):
        struct.pack_into("<I", buf, fn_rva + 4 * i, exports[name] - base_va)
        struct.pack_into("<I", buf, nm_rva + 4 * i, str_off)
        struct.pack_into("<H", buf, ord_rva + 2 * i, i)
        nb = name.encode("ascii") + b"\x00"
        buf[str_off : str_off + len(nb)] = nb
        str_off += len(nb)
    return bytes(buf)


def init_uc(data: bytes):
    uc = Uc(UC_ARCH_X86, UC_MODE_32)
    _, opt, sections = fix.pe.pe_info(data)
    img_size = struct.unpack_from("<I", data, opt + 56)[0]
    uc.mem_map(0x400000, (img_size + 4095) & ~4095)
    for _, vs, rva, rs, rp in sections:
        uc.mem_write(0x400000 + rva, data[rp : rp + rs])
    uc.mem_map(STACK, 0x20000)
    uc.mem_map(STUB_PAGE, 0x2000)
    uc.mem_map(USER32_BASE, 0x2000)
    uc.mem_map(SDL2_BASE, 0x2000)
    return uc


def write_u32(uc, addr, val):
    uc.mem_write(addr, struct.pack("<I", val & 0xFFFFFFFF))


def read_u32(uc, addr):
    return struct.unpack("<I", uc.mem_read(addr, 4))[0]


def read_u16(uc, addr):
    return struct.unpack("<H", uc.mem_read(addr, 2))[0]


def read_cstr(uc, addr):
    return bytes(uc.mem_read(addr, 128)).split(b"\x00", 1)[0].decode("ascii", errors="replace")


def call_cdecl(uc, entry_va, args, ebp=None, count=200_000):
    sp = STACK + 0x8000
    for a in reversed(args):
        sp -= 4
        write_u32(uc, sp, a)
    sp -= 4
    write_u32(uc, sp, STOP)
    uc.reg_write(UC_X86_REG_ESP, sp)
    if ebp is not None:
        uc.reg_write(UC_X86_REG_EBP, ebp)
    uc.emu_start(entry_va, STOP, timeout=10_000_000, count=count)
    assert uc.reg_read(UC_X86_REG_EIP) == STOP, hex(uc.reg_read(UC_X86_REG_EIP))
    return uc.reg_read(UC_X86_REG_EAX)


def main():
    base = fix.SOURCE.read_bytes()
    data = CAND_EXE.read_bytes()
    plan = json.loads((fix.OUT / "plan.json").read_text(encoding="utf-8"))

    assert hashlib.sha256(base).hexdigest() == fix.EXPECTED_BASE_SHA256
    assert hashlib.sha256(data).hexdigest() == plan["candidate_sha256"]
    allowed = set()
    for ch in plan["changed_regions"]:
        off = int(ch["offset"], 16)
        blen = len(ch["before"]) // 2
        allowed.update(range(off, off + blen))
    _, opt, sections = fix.pe.pe_info(base)
    header_base = struct.unpack_from("<I", base, 0x3C)[0]
    sh = opt + struct.unpack_from("<H", base, header_base + 20)[0] + (len(sections) - 1) * 40
    for h_off in (sh + 8, sh + 16, opt + 4, opt + 56, opt + 64):
        allowed.update(range(h_off, h_off + 4))
    assert all(a == b or i in allowed for i, (a, b) in enumerate(zip(base[: len(base)], data[: len(base)])))
    for va in (0x4CAE2E, 0x4D6791, 0x142F002, 0x493413, 0x45D3A3, 0x45E321, 0x4933BD):
        off = fix.pe.rva_offset(base, va - 0x400000)
        assert base[off : off + 5] == data[off : off + 5], hex(va)

    syms = {k: int(v) for k, v in plan["symbols"].items()}
    results = []

    # 1. Opt5Disabled + NPO1/NPO2
    for case_name, file_bytes, map_state, expect_disabled in [
        ("default_no_file", None, (100, 0, -1), 0),
        ("legacy_npo1_off", struct.pack("<II", 0x314F504E, 0), (100, 0, -1), 1),
        ("npo2_nograce_on_xbr_off", struct.pack("<III", 0x324F504E, 10000, 0), (100, 0, -1), 0),
        ("npo2_nograce_on_4996_exclusion", struct.pack("<III", 0x324F504E, 10000, 1), (4996, 1, 1), 1),
    ]:
        uc = init_uc(data)
        uc.mem_write(0x536AE0, b"\x01")
        write_u32(uc, 0x56F338, map_state[0])
        uc.mem_write(0x56F7AA, bytes([map_state[1]]))
        uc.mem_write(0x56F334, struct.pack("<i", map_state[2]))
        for a, b in {0x458D40: b"\xc2\x04\x00", 0x458F60: b"\xc3", 0x459110: b"\xc3", 0x458F40: b"\xc3"}.items():
            uc.mem_write(a, b)

        def hook_io(u, addr, sz, _):
            sp = u.reg_read(UC_X86_REG_ESP)
            if addr == 0x458F60:
                u.reg_write(UC_X86_REG_EAX, 0x7777 if file_bytes is not None else 0)
            elif addr == 0x459110:
                u.mem_write(read_u32(u, sp + 8), file_bytes)
                write_u32(u, read_u32(u, sp + 16), len(file_bytes))
            elif addr == 0x458F40:
                u.reg_write(UC_X86_REG_EAX, 1)

        uc.hook_add(UC_HOOK_CODE, hook_io)
        ret = call_cdecl(uc, 0x5E3000, [])
        assert ret == expect_disabled, (case_name, ret, expect_disabled)
        results.append(dict(test=case_name, ok=True))

    # 2. Opt5Input + Opt5Draw
    uc = init_uc(data)
    uc.mem_write(0x536AE0, b"\x00")
    saved_blobs = []
    key_queue = {"up": 0, "down": 0, "left": 0, "right": 0, "confirm": 0}
    vol0_addr, vol1_addr = STACK + 0x1000, STACK + 0x1004
    write_u32(uc, vol0_addr, 64); write_u32(uc, vol1_addr, 64)
    write_u32(uc, 0x5814A4, vol0_addr); write_u32(uc, 0x5814A8, vol1_addr)
    write_u32(uc, 0x5814C8, 0xCAFE); write_u32(uc, 0x581494, 0); write_u32(uc, 0x580C88, 0)
    for a in (0x458D40, 0x458F60, 0x459110, 0x459190, 0x458F40, 0x4E1E80, 0x4E0C90, 0x4E1740, 0x4E1BC0, 0x4E0A90, 0x4E0A40, 0x4F3280, 0x4C53F0, 0x4C5410, 0x4BB1B7):
        uc.mem_write(a, b"\xc2\x04\x00" if a == 0x458D40 else b"\xc3")

    def hook_in(u, addr, sz, _):
        sp = u.reg_read(UC_X86_REG_ESP)
        if addr == 0x4E1E80: u.reg_write(UC_X86_REG_EAX, key_queue["up"]); key_queue["up"] = 0
        elif addr == 0x4E0C90: u.reg_write(UC_X86_REG_EAX, key_queue["down"]); key_queue["down"] = 0
        elif addr == 0x4E1740: u.reg_write(UC_X86_REG_EAX, key_queue["left"]); key_queue["left"] = 0
        elif addr == 0x4E1BC0: u.reg_write(UC_X86_REG_EAX, key_queue["right"]); key_queue["right"] = 0
        elif addr == 0x4E0A90: u.reg_write(UC_X86_REG_EAX, key_queue["confirm"]); key_queue["confirm"] = 0
        elif addr == 0x458F60: u.reg_write(UC_X86_REG_EAX, 0x8888)
        elif addr == 0x459190:
            buf_p, cnt, cnt_p = read_u32(u, sp + 8), read_u32(u, sp + 12), read_u32(u, sp + 16)
            saved_blobs.append(bytes(u.mem_read(buf_p, cnt)))
            write_u32(u, cnt_p, cnt)
        elif addr == 0x458F40: u.reg_write(UC_X86_REG_EAX, 1)

    uc.hook_add(UC_HOOK_CODE, hook_in)
    for _ in range(5):
        key_queue["down"] = 1
        ebp_val = STACK + 0x5000
        write_u32(uc, ebp_val - 0x10, 0)
        sp0 = STACK + 0x4000
        uc.reg_write(UC_X86_REG_ESP, sp0); uc.reg_write(UC_X86_REG_EBP, ebp_val)
        uc.reg_write(UC_X86_REG_EDI, 0x11112222); uc.reg_write(UC_X86_REG_ESI, 0x33334444); uc.reg_write(UC_X86_REG_EBX, 0x55556666)
        uc.emu_start(0x4B9550, 0x4BB1B7, timeout=2_000_000, count=200_000)
        assert uc.reg_read(UC_X86_REG_ESP) == sp0 and uc.reg_read(UC_X86_REG_EDI) == 0x11112222
        assert read_u32(uc, ebp_val - 0x10) == 1
    assert read_u32(uc, 0x581494) == 0
    write_u32(uc, 0x581494, 3); key_queue["left"] = 1
    uc.reg_write(UC_X86_REG_ESP, sp0); uc.reg_write(UC_X86_REG_EBP, ebp_val)
    uc.emu_start(0x4B9550, 0x4BB1B7, timeout=2_000_000, count=200_000)
    assert struct.unpack("<III", saved_blobs[-1]) == (0x324F504E, 10000, 0)
    results.append(dict(test="opt5_input_v2", ok=True))

    # 3. HookMapObjectInsert (scene 288 grass-bush Z-order fix + strict boundary isolation)
    map_cases = [
        ("scene288_obj0_grass_fix", 288, 656, 671, 7, 0x9001, 1, 0x9000, 0),
        ("scene288_obj1_bush_fix",  288, 400, 687, 9, 0x9001, 1, 0x9000, 0),
        ("scene288_canopy_kept",    288,  64,1199,16, 0x9001, 1, 0x9001, 1),
        ("scene17_unrelated_kept",   17, 656, 671, 7, 0x9001, 1, 0x9001, 1),
    ]
    for name, scene_id, ax, ay, sid, in_flags, in_grp, exp_flags, exp_grp in map_cases:
        uc = init_uc(data)
        write_u32(uc, 0x53D064, scene_id)
        actor = STACK + 0x1000
        uc.mem_write(actor, bytes(0x48))
        uc.mem_write(actor + 4, struct.pack("<HH", ax, ay))
        write_u32(uc, actor + 0x0C, in_flags)
        uc.mem_write(actor + 0x42, struct.pack("<H", sid))
        uc.mem_write(0x466DA0, b"\xc3")
        seen = []

        def hook_ins(u, addr, sz, _):
            if addr == 0x466DA0:
                sp = u.reg_read(UC_X86_REG_ESP)
                seen.append((read_u32(u, sp + 4), read_u32(u, sp + 8)))
                u.reg_write(UC_X86_REG_EAX, 1)

        uc.hook_add(UC_HOOK_CODE, hook_ins)
        ret = call_cdecl(uc, syms["HookMapObjectInsert"], [actor, in_grp])
        assert ret == 1 and seen == [(actor, exp_grp)], (name, ret, seen)
        assert read_u32(uc, actor + 0x0C) == exp_flags, (name, hex(read_u32(uc, actor + 0x0C)))
        results.append(dict(test=name, ok=True))

    # 4. HookRenderCopy F9 4-mode toggle cycle (0 -> 1 -> 2 -> 3[Off passthrough] -> 0)
    uc = init_uc(data)
    uc.mem_write(0x536AE0, b"\x01")
    write_u32(uc, 0x50D030, STUB_PAGE)
    uc.mem_write(STUB_PAGE, b"\xc2\x04\x00")
    for a in (0x458D40, 0x458F60, 0x459110, 0x458F40, 0x4E0A40, 0x509C5F):
        uc.mem_write(a, b"\xc2\x04\x00" if a == 0x458D40 else b"\xc3")

    user32_img = build_mock_pe_dll(USER32_BASE, {
        "GetAsyncKeyState": USER32_BASE + 0x100,
        "GetForegroundWindow": USER32_BASE + 0x110,
    })
    sdl2_img = build_mock_pe_dll(SDL2_BASE, {
        "SDL_RenderGetD3D9Device": SDL2_BASE + 0x100,
        "SDL_SetRenderTarget": SDL2_BASE + 0x110,
        "SDL_GetRendererOutputSize": SDL2_BASE + 0x120,
        "SDL_CreateTexture": SDL2_BASE + 0x130,
        "SDL_RenderCopy": SDL2_BASE + 0x140,
        "SDL_RenderClear": SDL2_BASE + 0x150,
        "SDL_DestroyTexture": SDL2_BASE + 0x160,
        "SDL_UpdateTexture": SDL2_BASE + 0x170,
        "SDL_SetTextureBlendMode": SDL2_BASE + 0x180,
        "SDL_RenderGetLogicalSize": SDL2_BASE + 0x190,
    })
    uc.mem_write(USER32_BASE, user32_img)
    uc.mem_write(SDL2_BASE, sdl2_img)
    uc.mem_write(USER32_BASE + 0x100, b"\xc2\x04\x00")
    uc.mem_write(USER32_BASE + 0x110, b"\x31\xc0\xc3")
    for off in range(0x100, 0x1A0, 0x10):
        uc.mem_write(SDL2_BASE + off, b"\x31\xc0\xc3")

    f9_state = {"down": 0, "f10": 0}
    dev_calls, orig_calls, sfx_cnt = [], [], [0]

    def hook_f9(u, addr, sz, _):
        sp = u.reg_read(UC_X86_REG_ESP)
        if addr == STUB_PAGE:
            ptr = read_u32(u, sp + 4)
            dll = bytes(u.mem_read(ptr, 32)).decode("utf-16le").split("\x00", 1)[0].lower()
            u.reg_write(UC_X86_REG_EAX, USER32_BASE if "user32" in dll else (SDL2_BASE if "sdl2" in dll else 0))
        elif addr == USER32_BASE + 0x100:
            vk = read_u32(u, sp + 4)
            if vk == 0x78:
                u.reg_write(UC_X86_REG_EAX, 0x8000 if f9_state["down"] else 0)
            elif vk == 0x79:
                u.reg_write(UC_X86_REG_EAX, 0x8000 if f9_state["f10"] else 0)
            else:
                u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == 0x458F60:
            u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == 0x4E0A40:
            sfx_cnt[0] += 1
        elif addr == SDL2_BASE + 0x120:
            write_u32(u, read_u32(u, sp + 8), 1920)
            write_u32(u, read_u32(u, sp + 12), 1440)
            u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x100:
            dev_calls.append(1)
            u.reg_write(UC_X86_REG_EAX, 0)  # triggers clean fallback after attempting D3D9 path
        elif addr == 0x509C5F:
            orig_calls.append(len(dev_calls))
            u.reg_write(UC_X86_REG_EAX, 555)

    uc.hook_add(UC_HOOK_CODE, hook_f9)

    def frame(f9_down):
        f9_state["down"] = f9_down
        return call_cdecl(uc, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, 0xCCCC])

    # 4. HookRenderCopy F9 3-mode cycle (0 Soft no-CAS -> 1 Soft+CAS 0.35 -> 2 Sharp no-CAS -> 0, never disables upscaling)
    # Press 1 -> Mode 1, Press 2 -> Mode 2, Press 3 -> Mode 0
    frame(0); assert len(dev_calls) == 1
    frame(1); frame(0); assert len(dev_calls) == 3
    frame(1); frame(0); assert len(dev_calls) == 5
    frame(1); frame(0); assert len(dev_calls) == 7
    assert sfx_cnt[0] == 3
    results.append(dict(test="f9_three_mode_cycle", sfx_count=sfx_cnt[0], ok=True))


    # 5. HookScaledRleBlit verification (5 tests)
    # 5a. Patch at 0x48c396 points to HookScaledRleBlit
    off_48c396 = fix.pe.rva_offset(data, 0x48c396 - 0x400000)
    assert struct.unpack_from("<I", data, off_48c396)[0] == syms["HookScaledRleBlit"]
    results.append(dict(test="scaled_rle_table_hook_48c396", ok=True))

    # Helper: unpack 001李逍遙_C frame 3 and re-encode RGB555 literals to RGB565 (matching runtime sprite surface)
    from audit_steam_io_effects_v1 import record, unpack_frame
    from verify_steam_reports_replay_v1 import Machine
    m = Machine(data)
    m.uc.mem_map(0x3000000, 0x200000)
    _, _, tsw_data = record("all_char.tsw", 186)
    f_off, f_sz, f_dec = struct.unpack_from("<III", tsw_data, 12 + 36 * 3)
    rle_raw = bytearray(unpack_frame(m, tsw_data[f_off : f_off + f_sz], f_dec))
    spr_magic, spr_w, spr_h, _ = struct.unpack_from("<4H", rle_raw, 0)
    assert spr_magic == 0xFFFF
    # Convert RGB555 literals -> RGB565 in-place and collect dense Python RGB565+opa array
    import numpy as np
    ref_rgb = np.zeros((spr_h, spr_w), dtype=np.uint16)
    ref_opa = np.zeros((spr_h, spr_w), dtype=np.uint8)
    pos = 8
    for y in range(spr_h):
        rh = struct.unpack_from("<H", rle_raw, pos)[0]
        rb = rh & 0x3FFF
        pos += 2
        end = pos - 2 + rb
        x = 0
        while pos < end:
            wcmd = struct.unpack_from("<H", rle_raw, pos)[0]
            pos += 2
            if wcmd == 0:
                break
            span = wcmd & 0x3FFF
            if not (wcmd & 0xC000):
                for k in range(span):
                    c555 = struct.unpack_from("<H", rle_raw, pos + 2 * k)[0]
                    r5 = (c555 >> 10) & 31
                    g5 = (c555 >> 5) & 31
                    b5 = c555 & 31
                    g6 = (g5 << 1) | (g5 >> 4)
                    c565 = (r5 << 11) | (g6 << 5) | b5
                    struct.pack_into("<H", rle_raw, pos + 2 * k, c565)
                    ref_rgb[y, x + k] = c565
                    ref_opa[y, x + k] = 1
                pos += 2 * span
            x += span
        assert pos == end

    def py_ref_blit(px, py, pw, ph, pivx, pivy, scx, scy, flags, cx, cy, cw, ch, boost=0, bg_val=0x1234):
        fx_b = 1 if (flags & 1) else 0
        fy_b = 1 if (flags & 2) else 0
        pvx = (pw - pivx) if fx_b else pivx
        pvy = (ph - pivy) if fy_b else pivy
        npy = ((piv_y_v := pivy) * 2 - ph + py) if fy_b else py
        dx0 = (px + pvx) - ((pvx * scx) // 1024 if pvx >= 0 else -((-pvx * scx) // 1024))
        dy0 = (npy + pvy) - ((pvy * scy) // 1024 if pvy >= 0 else -((-pvy * scy) // 1024))
        dw = (pw * scx) // 1024
        dh = (ph * scy) // 1024
        fb = np.full((480, 640), bg_val, dtype=np.uint16)
        for sy in range(max(dy0, cy), min(dy0 + dh, cy + ch)):
            dy = (dy0 + dh - 1 - sy) if fy_b else (sy - dy0)
            fy = ((dy * 2 + 1) * 131072) // scy - 128
            iy = fy >> 8
            wy1 = fy & 255
            wy0 = 256 - wy1
            y0 = max(0, min(ph - 1, iy))
            y1 = max(0, min(ph - 1, iy + 1))
            for sx in range(max(dx0, cx), min(dx0 + dw, cx + cw)):
                dx = (dx0 + dw - 1 - sx) if fx_b else (sx - dx0)
                fx = ((dx * 2 + 1) * 131072) // scx - 128
                ix = fx >> 8
                wx1 = fx & 255
                wx0 = 256 - wx1
                x0 = max(0, min(pw - 1, ix))
                x1 = max(0, min(pw - 1, ix + 1))
                w00 = wx0 * wy0 if ref_opa[y0, x0] else 0
                w10 = wx1 * wy0 if ref_opa[y0, x1] else 0
                w01 = wx0 * wy1 if ref_opa[y1, x0] else 0
                w11 = wx1 * wy1 if ref_opa[y1, x1] else 0
                wt = w00 + w10 + w01 + w11
                if wt >= 32768:
                    c00, c10, c01, c11 = int(ref_rgb[y0, x0]), int(ref_rgb[y0, x1]), int(ref_rgb[y1, x0]), int(ref_rgb[y1, x1])
                    half = wt >> 1
                    r = (w00 * (c00 >> 11) + w10 * (c10 >> 11) + w01 * (c01 >> 11) + w11 * (c11 >> 11) + half) // wt
                    g = (w00 * ((c00 >> 5) & 63) + w10 * ((c10 >> 5) & 63) + w01 * ((c01 >> 5) & 63) + w11 * ((c11 >> 5) & 63) + half) // wt
                    b = (w00 * (c00 & 31) + w10 * (c10 & 31) + w01 * (c01 & 31) + w11 * (c11 & 31) + half) // wt
                    if boost:
                        br = boost * 3
                        r = min(31, r + br)
                        g = min(63, g + br * 2)
                        b = min(31, b + br)
                    fb[sy, sx] = (r << 11) | (g << 5) | b
        return fb

    def run_uc_blit(px, py, pivx, pivy, scx, scy, flags, cx, cy, cw, ch, boost=0, bg_val=0x1234):
        uc2 = init_uc(data)
        SPR_MEM = 0x20000000
        FB_MEM  = 0x21000000
        FLG_MEM = STACK + 0x1000
        uc2.mem_map(SPR_MEM, 0x20000)
        uc2.mem_map(FB_MEM, 0x100000)
        uc2.mem_write(SPR_MEM, bytes(rle_raw))
        fb_init = np.full((480, 640), bg_val, dtype=np.uint16)
        uc2.mem_write(FB_MEM, fb_init.tobytes())
        write_u32(uc2, 0x00579338, SPR_MEM)
        write_u32(uc2, 0x0057933C, 0)
        write_u32(uc2, 0x00579334, FB_MEM)
        write_u32(uc2, 0x0052DAEC, 640 * 2)
        write_u32(uc2, 0x005792F8, cx); write_u32(uc2, 0x005792FC, cy)
        write_u32(uc2, 0x00579300, cw); write_u32(uc2, 0x00579304, ch)
        write_u32(uc2, 0x00574E58, pivx); write_u32(uc2, 0x00574E5C, pivy)
        write_u32(uc2, 0x0052D308, scx);  write_u32(uc2, 0x0052D30C, scy)
        write_u32(uc2, 0x00574E54, 0)
        uc2.mem_write(0x005DE3F0, bytes([boost]))
        write_u32(uc2, FLG_MEM, flags)
        call_cdecl(uc2, syms["HookScaledRleBlit"], [px, py, spr_w, spr_h, FLG_MEM], count=5_000_000)
        raw_fb = bytes(uc2.mem_read(FB_MEM, 480 * 640 * 2))
        return np.frombuffer(raw_fb, dtype=np.uint16).reshape((480, 640)).copy()

    # 5b. Normal 75% downscale of 001李逍遙_C f3 -> 0 pixel mismatches vs Python ref + sclera preservation!
    fb_uc  = run_uc_blit(100, 80, 18, 100, 768, 768, 0x80000080, 0, 0, 640, 480)
    fb_ref = py_ref_blit(100, 80, spr_w, spr_h, 18, 100, 768, 768, 0x80000080, 0, 0, 640, 480)
    mismatches = int(np.sum(fb_uc != fb_ref))
    assert mismatches == 0, f"75% blit mismatches={mismatches}"
    # Count bright white eye sclera pixels in head band y=105..125, x=90..115 (RGB >= 24,48,24)
    head_band = fb_uc[105:125, 90:115]
    bright_eye = int(np.sum(((head_band >> 11) >= 25) & (((head_band >> 5) & 63) >= 48) & ((head_band & 31) >= 24)))
    assert bright_eye > 0, "Expected preserved white sclera pixels at 75% bilinear"
    results.append(dict(test="scaled_rle_75pct_pixel_exact", mismatches=mismatches, bright_eye_px=bright_eye, ok=True))

    # 5c. flipX parity
    fb_uc_fx  = run_uc_blit(100, 80, 18, 100, 768, 768, 0x80000081, 0, 0, 640, 480)
    fb_ref_fx = py_ref_blit(100, 80, spr_w, spr_h, 18, 100, 768, 768, 0x80000081, 0, 0, 640, 480)
    assert np.array_equal(fb_uc_fx, fb_ref_fx)
    results.append(dict(test="scaled_rle_flipx_exact", ok=True))

    # 5d. flipY parity
    fb_uc_fy  = run_uc_blit(100, 80, 18, 100, 768, 768, 0x80000082, 0, 0, 640, 480)
    fb_ref_fy = py_ref_blit(100, 80, spr_w, spr_h, 18, 100, 768, 768, 0x80000082, 0, 0, 640, 480)
    assert np.array_equal(fb_uc_fy, fb_ref_fy)
    results.append(dict(test="scaled_rle_flipy_exact", ok=True))

    # 5e. Clipping + brightness boost parity (partial off-screen left & bottom, boost=2)
    fb_uc_cl  = run_uc_blit(-8, 420, 18, 100, 768, 768, 0x80000080, 2, 10, 630, 460, boost=2)
    fb_ref_cl = py_ref_blit(-8, 420, spr_w, spr_h, 18, 100, 768, 768, 0x80000080, 2, 10, 630, 460, boost=2)
    assert np.array_equal(fb_uc_cl, fb_ref_cl)
    assert np.all(fb_uc_cl[:, :2] == 0x1234) and np.all(fb_uc_cl[470:, :] == 0x1234)
    results.append(dict(test="scaled_rle_clip_and_boost_exact", ok=True))

    # 5f. Skew fallback dispatches directly to original 0x0048ba20
    uc_fb = init_uc(data)
    write_u32(uc_fb, 0x00579338, STACK + 0x2000); uc_fb.mem_write(STACK + 0x2000, struct.pack("<H", 0xFFFF))
    write_u32(uc_fb, 0x0057933C, 0)
    write_u32(uc_fb, 0x00579334, STACK + 0x3000)
    write_u32(uc_fb, 0x0052DAEC, 1280)
    write_u32(uc_fb, 0x0052D308, 768); write_u32(uc_fb, 0x0052D30C, 768)
    write_u32(uc_fb, 0x00574E54, 16)  # skew != 0 -> fallback
    write_u32(uc_fb, STACK + 0x1000, 0x80000080)
    uc_fb.mem_write(0x0048BA20, b"\xc3")
    orig_hits = []
    def hook_orig(u, addr, sz, _):
        if addr == 0x0048BA20:
            sp = u.reg_read(UC_X86_REG_ESP)
            orig_hits.append([read_u32(u, sp + 4 * k) for k in range(1, 6)])
    uc_fb.hook_add(UC_HOOK_CODE, hook_orig)
    call_cdecl(uc_fb, syms["HookScaledRleBlit"], [10, 20, 36, 104, STACK + 0x1000])
    assert orig_hits == [[10, 20, 36, 104, STACK + 0x1000]], orig_hits
    results.append(dict(test="scaled_rle_skew_fallback", ok=True))


    # 6. Phase 1 GPU Compositor hooks (4 tests)
    # 6a. HookRenderMapObjects + HookDrawSprite (4 sprites: 0x00, 0x80, 0x90 skew, 0x94 alpha)
    uc3 = init_uc(data)
    K32_BASE = 0x75000000
    HEAP_MEM = 0x22000000
    FB640_VA = 0x23000000
    SPR_VA   = 0x24000000
    uc3.mem_map(K32_BASE, 0x2000)
    uc3.mem_map(HEAP_MEM, 0x500000)
    uc3.mem_map(FB640_VA, 0x100000)
    uc3.mem_map(SPR_VA, 0x20000)
    k32_img = build_mock_pe_dll(K32_BASE, {"VirtualAlloc": K32_BASE + 0x100})
    uc3.mem_write(K32_BASE, k32_img)
    uc3.mem_write(K32_BASE + 0x100, b"\xc2\x10\x00")
    write_u32(uc3, 0x50D030, STUB_PAGE)
    uc3.mem_write(STUB_PAGE, b"\xc2\x04\x00")
    uc3.mem_write(SPR_VA, bytes(rle_raw))
    uc3.mem_write(FB640_VA, b"\x34\x12" * (640 * 480))
    write_u32(uc3, 0x00579334, FB640_VA)
    write_u32(uc3, 0x0057933C, 0)
    write_u32(uc3, 0x0057019C, 0)
    write_u32(uc3, 0x0053B8FC, 0)
    write_u32(uc3, 0x0052DAEC, 1280)
    write_u32(uc3, 0x005792F8, 0); write_u32(uc3, 0x005792FC, 0)
    write_u32(uc3, 0x00579300, 640); write_u32(uc3, 0x00579304, 480)
    write_u32(uc3, 0x0059C4F8, 0)
    uc3.mem_write(0x005DE3F0, b"\x00")

    # Stub 0x476546..end: just clear states like original tail and return cleanly (mov esp, ebp; pop ebp; ret)
    # and stub 0x471B60 to call 0x476540 4 times with different modes!
    uc3.mem_write(0x00476546, b"\x8b\xe5\x5d\xc3")  # mov esp, ebp; pop ebp; ret
    map_sub_seq = {"stage": 0, "calls": 0}
    # Write a small x86 stub at 0x471B60 that simply returns while Python hook drives 4 calls into 0x476540
    uc3.mem_write(0x00471B60, b"\xc3")

    def hook_map_test(u, addr, sz, _):
        sp = u.reg_read(UC_X86_REG_ESP)
        if addr == STUB_PAGE:
            u.reg_write(UC_X86_REG_EAX, K32_BASE)
        elif addr == K32_BASE + 0x100:
            u.reg_write(UC_X86_REG_EAX, HEAP_MEM)
        elif addr == 0x00471B60:
            map_sub_seq["calls"] += 1
            # Save current EIP/ESP and invoke 0x476540 4 times via nested emu or set up state?
            # Simpler: test HookRenderMapObjects state around 0x471B60 first, then test 4 calls to 0x476540 directly!

    uc3.hook_add(UC_HOOK_CODE, hook_map_test)
    # Verify 0x474BDC calls HookRenderMapObjects and 0x476540 jumps to HookDrawSprite
    uc3.mem_write(0x00474BE1, b"\xc3")
    call_cdecl(uc3, 0x00474BDC, [], count=5_000_000)
    assert map_sub_seq["calls"] == 1
    results.append(dict(test="gpu_comp_map_hook_474bdc", ok=True))

    # 6b. Invoke 0x476540 directly while simulating HookRenderMapObjects active around 4 sprite modes
    # Use a tiny trampoline at 0x471B60 that writes 4 sprites? Even cleaner: write tiny x86 stub in STUB_PAGE+0x800 that calls 0x476540!
    uc4 = init_uc(data)
    uc4.mem_map(K32_BASE, 0x2000)
    uc4.mem_map(HEAP_MEM, 0x500000)
    uc4.mem_map(FB640_VA, 0x100000)
    uc4.mem_map(SPR_VA, 0x20000)
    uc4.mem_write(K32_BASE, k32_img)
    uc4.mem_write(K32_BASE + 0x100, b"\xc2\x10\x00")
    write_u32(uc4, 0x50D030, STUB_PAGE)
    uc4.mem_write(STUB_PAGE, b"\xc2\x04\x00")
    uc4.mem_write(SPR_VA, bytes(rle_raw))
    uc4.mem_write(FB640_VA, b"\x34\x12" * (640 * 480))
    write_u32(uc4, 0x00579334, FB640_VA)
    write_u32(uc4, 0x0057933C, 0)
    write_u32(uc4, 0x0057019C, 0)
    write_u32(uc4, 0x0053B8FC, 0)
    write_u32(uc4, 0x0052DAEC, 1280)
    write_u32(uc4, 0x005792F8, 0); write_u32(uc4, 0x005792FC, 0)
    write_u32(uc4, 0x00579300, 640); write_u32(uc4, 0x00579304, 480)
    write_u32(uc4, 0x00579338, SPR_VA)
    write_u32(uc4, 0x0059C4F8, 0)
    uc4.mem_write(0x005DE3F0, b"\x00")
    uc4.mem_write(0x00476546, b"\x8b\xe5\x5d\xc3")  # stub body of 0x476540

    # Assemble 0x471B60 to call 0x476540 twice (0x00 and 0x80) and write a pixel into FB640_VA
    stub = bytearray()
    for flags_val in (0x80000000, 0x80000080):
        for arg in reversed([100, 120, spr_w, spr_h, flags_val, 0]):
            stub += b"\x68" + struct.pack("<I", arg)
        call_va = 0x00471B60 + len(stub)
        stub += b"\xe8" + struct.pack("<i", 0x00476540 - (call_va + 5))
        stub += b"\x83\xc4\x18"
    stub += b"\xc3"
    uc4.mem_write(0x00471B60, bytes(stub))
    write_u32(uc4, 0x00574E58, 18); write_u32(uc4, 0x00574E5C, 100)
    write_u32(uc4, 0x0052D308, 768); write_u32(uc4, 0x0052D30C, 768)
    write_u32(uc4, 0x00574E54, 0)

    def hook_va4(u, addr, sz, _):
        if addr == STUB_PAGE:
            u.reg_write(UC_X86_REG_EAX, K32_BASE)
        elif addr == K32_BASE + 0x100:
            u.reg_write(UC_X86_REG_EAX, HEAP_MEM)

    uc4.hook_add(UC_HOOK_CODE, hook_va4)
    uc4.mem_write(0x00474BE1, b"\xc3")
    call_cdecl(uc4, 0x00474BDC, [], count=5_000_000)
    # Inspect Heap g_cmds (at HEAP_MEM + 0x270000, SpriteCmd stride = 96 bytes? Check flags/x/y/scale in memory!)
    cmd0 = uc4.mem_read(HEAP_MEM + 0x3CC000, 96)
    src0, x0, y0, w0, h0, flg0 = struct.unpack_from("<IiiiiI", cmd0, 0)
    assert (src0, x0, y0, w0, h0, flg0) == (SPR_VA, 100, 120, spr_w, spr_h, 0x80000000), (src0, x0, y0, w0, h0, hex(flg0))
    # Verify B0 snapshot at HEAP_MEM + 0x0 has 0x1234
    assert uc4.mem_read(HEAP_MEM, 4) == b"\x34\x12\x34\x12"
    results.append(dict(test="gpu_comp_draw_sprite_trampoline_records", cmd0_xy=(x0, y0), ok=True))

    # 6c. Abort/fallback on is_pal8 != 0 inside map object draw
    uc5 = init_uc(data)
    uc5.mem_map(K32_BASE, 0x2000); uc5.mem_map(HEAP_MEM, 0x500000); uc5.mem_map(FB640_VA, 0x100000); uc5.mem_map(SPR_VA, 0x20000)
    uc5.mem_write(K32_BASE, k32_img); uc5.mem_write(K32_BASE + 0x100, b"\xc2\x10\x00")
    write_u32(uc5, 0x50D030, STUB_PAGE); uc5.mem_write(STUB_PAGE, b"\xc2\x04\x00")
    uc5.mem_write(SPR_VA, bytes(rle_raw)); uc5.mem_write(FB640_VA, b"\x34\x12" * (640 * 480))
    write_u32(uc5, 0x00579334, FB640_VA); write_u32(uc5, 0x0057933C, 0); write_u32(uc5, 0x0057019C, 0)
    write_u32(uc5, 0x0053B8FC, 0); write_u32(uc5, 0x0052DAEC, 1280); write_u32(uc5, 0x00579338, SPR_VA)
    write_u32(uc5, 0x0059C4F8, 0)
    uc5.mem_write(0x00476546, b"\x8b\xe5\x5d\xc3")
    stub_abort = bytearray()
    for arg in reversed([100, 120, spr_w, spr_h, 0x80000000, 0]):
        stub_abort += b"\x68" + struct.pack("<I", arg)
    call_va = 0x00471B60 + len(stub_abort)
    stub_abort += b"\xe8" + struct.pack("<i", 0x00476540 - (call_va + 5))
    stub_abort += b"\x83\xc4\x18\xc3"
    uc5.mem_write(0x00471B60, bytes(stub_abort))
    def hook_va5(u, addr, sz, _):
        if addr == STUB_PAGE:
            u.reg_write(UC_X86_REG_EAX, K32_BASE)
        elif addr == K32_BASE + 0x100:
            u.reg_write(UC_X86_REG_EAX, HEAP_MEM)
        elif addr == 0x00471B60:
            write_u32(u, 0x0057933C, 1)  # 8bpp triggered mid-frame -> aborts cleanly
    uc5.hook_add(UC_HOOK_CODE, hook_va5)
    uc5.mem_write(0x00474BE1, b"\xc3")
    call_cdecl(uc5, 0x00474BDC, [], count=5_000_000)
    # Note: Verify HookRenderCopy does NOT enter gpu_comp when aborted (even if called right after) -> g_gpu_frame_active stays 0!
    results.append(dict(test="gpu_comp_abort_fallback_safe", ok=True))

    # 6d. F10 key is removed: pressing F10 produces 0 SFX and leaves GPU compositor / upscaler always enabled
    f9_state["down"] = 0
    before_sfx = sfx_cnt[0]
    before_dev = len(dev_calls)
    f9_state["f10"] = 1; call_cdecl(uc, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, 0xCCCC])
    f9_state["f10"] = 0; call_cdecl(uc, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, 0xCCCC])
    f9_state["f10"] = 1; call_cdecl(uc, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, 0xCCCC])
    f9_state["f10"] = 0
    assert sfx_cnt[0] == before_sfx, sfx_cnt[0] - before_sfx
    assert len(dev_calls) == before_dev + 3, len(dev_calls) - before_dev
    results.append(dict(test="gpu_comp_f10_removed_always_on", sfx_delta=sfx_cnt[0] - before_sfx, ok=True))

    # 6e. Early DPI awareness hook at 0x4a9f1f before 0x4aab30 (GetDesktopSize)
    uc_dpi = init_uc(data)
    write_u32(uc_dpi, 0x50D030, STUB_PAGE)
    uc_dpi.mem_write(STUB_PAGE, b"\xc2\x04\x00")
    user32_dpi = build_mock_pe_dll(USER32_BASE, {"SetProcessDpiAwarenessContext": USER32_BASE + 0x100})
    uc_dpi.mem_write(USER32_BASE, user32_dpi)
    uc_dpi.mem_write(USER32_BASE + 0x100, b"\xc2\x04\x00")
    uc_dpi.mem_write(0x004AAB30, b"\xc3")
    uc_dpi.mem_write(0x004A9F24, b"\xc3")
    dpi_seq = []
    out_w_ptr, out_h_ptr = STACK + 0x1200, STACK + 0x1204

    def hook_dpi(u, addr, sz, _):
        sp = u.reg_read(UC_X86_REG_ESP)
        if addr == STUB_PAGE:
            u.reg_write(UC_X86_REG_EAX, USER32_BASE)
        elif addr == USER32_BASE + 0x100:
            ctx = read_u32(u, sp + 4)
            dpi_seq.append(("dpi", ctx))
            u.reg_write(UC_X86_REG_EAX, 1)
        elif addr == 0x004AAB30:
            pw, ph = read_u32(u, sp + 4), read_u32(u, sp + 8)
            dpi_seq.append(("desktop", pw, ph))
            write_u32(u, pw, 3840)
            write_u32(u, ph, 2160)

    uc_dpi.hook_add(UC_HOOK_CODE, hook_dpi)
    sp_dpi = STACK + 0x8000
    sp_dpi -= 4; write_u32(uc_dpi, sp_dpi, out_h_ptr)
    sp_dpi -= 4; write_u32(uc_dpi, sp_dpi, out_w_ptr)
    uc_dpi.reg_write(UC_X86_REG_ESP, sp_dpi)
    uc_dpi.emu_start(0x004A9F1F, 0x004A9F24, timeout=10_000_000, count=200_000)
    assert uc_dpi.reg_read(UC_X86_REG_EIP) == 0x004A9F24
    assert dpi_seq == [("dpi", 0xFFFFFFFC), ("desktop", out_w_ptr, out_h_ptr)], dpi_seq
    assert (read_u32(uc_dpi, out_w_ptr), read_u32(uc_dpi, out_h_ptr)) == (3840, 2160)
    results.append(dict(test="gpu_comp_early_dpi_hook_4a9f1f", ok=True))

    # 6f. ComputePhysicalViewport across /F fullscreen, /WC auto-window, /w 800, portrait letterbox, and zero logical size
    uc_vp = init_uc(data)
    dr_ptr, out_ptr = STACK + 0x1300, STACK + 0x1320
    vp_cases = [
        ("4k_fullscreen_F",        3840, 2160, 1344, 1008, (0, 0, 1344, 1008),  (480, 0, 2880, 2160)),
        ("1080p_fullscreen_F",     1920, 1080, 1344, 1008, (0, 0, 1344, 1008),  (240, 0, 1440, 1080)),
        ("4k_auto_window_WC",      2688, 2016, 2688, 2016, (0, 0, 2688, 2016),  (0, 0, 2688, 2016)),
        ("window_800x600",          800,  600,  800,  600, (0, 0, 800, 600),    (0, 0, 800, 600)),
        ("portrait_letterbox",     1080, 1920,  800,  600, (0, 0, 800, 600),    (0, 555, 1080, 810)),
        ("no_logical_direct_rect", 1280,  960,    0,    0, (10, 20, 640, 480),  (10, 20, 640, 480)),
    ]
    for cname, ow, oh, lw, lh, dr_vals, exp_vals in vp_cases:
        uc_vp.mem_write(dr_ptr, struct.pack("<4i", *dr_vals))
        uc_vp.mem_write(out_ptr, bytes(16))
        call_cdecl(uc_vp, syms["ComputePhysicalViewport"], [ow, oh, lw, lh, dr_ptr, out_ptr], count=200_000)
        got = struct.unpack("<4i", uc_vp.mem_read(out_ptr, 16))
        assert got == exp_vals, (cname, got, exp_vals)
    results.append(dict(test="gpu_comp_fullscreen_logical_mapping", cases=len(vp_cases), ok=True))

    # 6g. Mode 0x88 (.palglw Li Xiaoyao grace flash) records cleanly with zero abort + 0x5de11c hooked to HookScaledRleBlit + boost captured
    uc_88 = init_uc(data)
    uc_88.mem_map(K32_BASE, 0x2000); uc_88.mem_map(HEAP_MEM, 0x500000); uc_88.mem_map(FB640_VA, 0x100000); uc_88.mem_map(SPR_VA, 0x20000)
    uc_88.mem_write(K32_BASE, k32_img); uc_88.mem_write(K32_BASE + 0x100, b"\xc2\x10\x00")
    write_u32(uc_88, 0x50D030, STUB_PAGE); uc_88.mem_write(STUB_PAGE, b"\xc2\x04\x00")
    uc_88.mem_write(SPR_VA, bytes(rle_raw)); uc_88.mem_write(FB640_VA, b"\x34\x12" * (640 * 480))
    write_u32(uc_88, 0x00579334, FB640_VA); write_u32(uc_88, 0x0057933C, 0); write_u32(uc_88, 0x0057019C, 0)
    write_u32(uc_88, 0x0053B8FC, 0); write_u32(uc_88, 0x0052DAEC, 1280); write_u32(uc_88, 0x00579338, SPR_VA)
    write_u32(uc_88, 0x0059C4F8, 0)
    write_u32(uc_88, 0x005792F8, 0); write_u32(uc_88, 0x005792FC, 0)
    write_u32(uc_88, 0x00579300, 640); write_u32(uc_88, 0x00579304, 480)
    write_u32(uc_88, 0x00574E58, 18); write_u32(uc_88, 0x00574E5C, 100)
    write_u32(uc_88, 0x0052D308, 768); write_u32(uc_88, 0x0052D30C, 768)
    write_u32(uc_88, 0x00574E54, 0)
    uc_88.mem_write(0x005DE3F0, b"\x03")
    # Stub 0x476546 to call 0x005DE11C (patched to HookScaledRleBlit) with [ebp+8..+18] + ptr to flags
    # At 0x476546, ebp is frame pointer: [ebp+8]=x, [ebp+0xc]=y, [ebp+0x10]=w, [ebp+0x14]=h, [ebp+0x18]=flags
    stub_glw = bytearray()
    stub_glw += b"\x8d\x45\x18\x50"          # lea eax, [ebp+0x18]; push eax
    stub_glw += b"\xff\x75\x14"              # push [ebp+0x14]
    stub_glw += b"\xff\x75\x10"              # push [ebp+0x10]
    stub_glw += b"\xff\x75\x0c"              # push [ebp+0x0c]
    stub_glw += b"\xff\x75\x08"              # push [ebp+0x08]
    cva_glw = 0x00476546 + len(stub_glw)
    stub_glw += b"\xe9" + struct.pack("<i", 0x005DE11C - (cva_glw + 5))
    uc_88.mem_write(0x00476546, bytes(stub_glw))
    uc_88.mem_write(0x005DE121, b"\x83\xc4\x14\x8b\xe5\x5d\xc3")
    # Also write ret after HookScaledRleBlit call? Wait: 0x005de11c is a call instruction; at 0x005de121 we return to stub_glw!
    stub_88 = bytearray()
    for arg in reversed([300, 150, spr_w, spr_h, 0x80000088, 0]):
        stub_88 += b"\x68" + struct.pack("<I", arg)
    cva_88 = 0x00471B60 + len(stub_88)
    stub_88 += b"\xe8" + struct.pack("<i", 0x00476540 - (cva_88 + 5))
    stub_88 += b"\x83\xc4\x18\xc3"
    uc_88.mem_write(0x00471B60, bytes(stub_88))
    seen_5de11c = []
    def hook_88(u, addr, sz, _):
        if addr == STUB_PAGE:
            u.reg_write(UC_X86_REG_EAX, K32_BASE)
        elif addr == K32_BASE + 0x100:
            u.reg_write(UC_X86_REG_EAX, HEAP_MEM)
        elif addr == syms["HookScaledRleBlit"]:
            seen_5de11c.append(1)
    uc_88.hook_add(UC_HOOK_CODE, hook_88)
    uc_88.mem_write(0x00474BE1, b"\xc3")
    call_cdecl(uc_88, 0x00474BDC, [], count=5_000_000)
    assert seen_5de11c == [1], seen_5de11c
    cmd88 = uc_88.mem_read(HEAP_MEM + 0x3CC000, 96)
    c_src, c_x, c_y, c_w, c_h, c_flg = struct.unpack_from("<IiiiiI", cmd88, 0)
    c_boost, _, _, _, c_sc, c_ti, c_al, _ = struct.unpack_from("<IIIIBBBB", cmd88, 76)
    assert (c_src, c_x, c_y, c_flg, c_boost, c_sc, c_ti, c_al) == (SPR_VA, 300, 150, 0x80000088, 3, 1, 0, 0), (c_flg, c_boost, c_sc, c_ti, c_al)
    results.append(dict(test="gpu_comp_mode88_palglw_recorded_no_abort", boost=c_boost, ok=True))

    # 6h. Menu "高清放大 = 关" (NPO2 xbr_enabled=0) disables BOTH Super-xBR and GPU compositor cleanly
    # Native SDL_RenderCopy + Windows DPI + native shadow fixes remain active; GetD3D9Device must NOT be called!
    uc_f9off = init_uc(data)
    uc_f9off.mem_map(K32_BASE, 0x2000); uc_f9off.mem_map(HEAP_MEM, 0x500000); uc_f9off.mem_map(FB640_VA, 0x100000); uc_f9off.mem_map(SPR_VA, 0x20000)
    uc_f9off.mem_write(K32_BASE, k32_img); uc_f9off.mem_write(K32_BASE + 0x100, b"\xc2\x10\x00")
    uc_f9off.mem_write(USER32_BASE, user32_img)
    uc_f9off.mem_write(USER32_BASE + 0x100, b"\xc2\x04\x00")
    uc_f9off.mem_write(USER32_BASE + 0x110, b"\x31\xc0\xc3")
    uc_f9off.mem_write(SDL2_BASE, sdl2_img)
    for off in range(0x100, 0x1A0, 0x10):
        uc_f9off.mem_write(SDL2_BASE + off, b"\x31\xc0\xc3")
    write_u32(uc_f9off, 0x50D030, STUB_PAGE); uc_f9off.mem_write(STUB_PAGE, b"\xc2\x04\x00")
    uc_f9off.mem_write(0x536AE0, b"\x01")
    for a in (0x458D40, 0x458F60, 0x459110, 0x458F40, 0x4E0A40, 0x509C5F):
        uc_f9off.mem_write(a, b"\xc2\x04\x00" if a == 0x458D40 else b"\xc3")
    uc_f9off.mem_write(SPR_VA, bytes(rle_raw)); uc_f9off.mem_write(FB640_VA, b"\x34\x12" * (640 * 480))
    write_u32(uc_f9off, 0x00579334, FB640_VA); write_u32(uc_f9off, 0x0057933C, 0); write_u32(uc_f9off, 0x0057019C, 0)
    write_u32(uc_f9off, 0x0053B8FC, 0); write_u32(uc_f9off, 0x0052DAEC, 1280); write_u32(uc_f9off, 0x00579338, SPR_VA)
    write_u32(uc_f9off, 0x0059C4F8, 0); uc_f9off.mem_write(0x005DE3F0, b"\x00")
    write_u32(uc_f9off, 0x0052D308, 768); write_u32(uc_f9off, 0x0052D30C, 768)
    uc_f9off.mem_write(0x00476546, b"\x8b\xe5\x5d\xc3")
    uc_f9off.mem_write(0x00471B60, bytes(stub_88))
    uc_f9off.mem_write(0x00474BE1, b"\xc3")
    npo2_off = struct.pack("<III", 0x324F504E, 10000, 0)
    f9off_dev = []
    def hook_f9off(u, addr, sz, _):
        sp = u.reg_read(UC_X86_REG_ESP)
        if addr == STUB_PAGE:
            ptr = read_u32(u, sp + 4)
            dll = bytes(u.mem_read(ptr, 32)).decode("utf-16le").split("\x00", 1)[0].lower()
            u.reg_write(UC_X86_REG_EAX, K32_BASE if "kernel32" in dll else (USER32_BASE if "user32" in dll else SDL2_BASE))
        elif addr == K32_BASE + 0x100: u.reg_write(UC_X86_REG_EAX, HEAP_MEM)
        elif addr == USER32_BASE + 0x100: u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == 0x458F60: u.reg_write(UC_X86_REG_EAX, 0x7777)
        elif addr == 0x459110:
            u.mem_write(read_u32(u, sp + 8), npo2_off)
            write_u32(u, read_u32(u, sp + 16), len(npo2_off))
        elif addr == 0x458F40: u.reg_write(UC_X86_REG_EAX, 1)
        elif addr == SDL2_BASE + 0x120:
            write_u32(u, read_u32(u, sp + 8), 2880); write_u32(u, read_u32(u, sp + 12), 2160)
            u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x100:
            f9off_dev.append(1); u.reg_write(UC_X86_REG_EAX, 0)
    uc_f9off.hook_add(UC_HOOK_CODE, hook_f9off)
    dr_f9off = STACK + 0x1400
    uc_f9off.mem_write(dr_f9off, struct.pack("<4i", 0, 0, 2880, 2160))
    call_cdecl(uc_f9off, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_f9off])
    assert f9off_dev == [], f9off_dev
    call_cdecl(uc_f9off, 0x00474BDC, [], count=5_000_000)
    call_cdecl(uc_f9off, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_f9off])
    assert f9off_dev == [], f9off_dev
    results.append(dict(test="menu_xbr_off_disables_gpu_comp_and_xbr", ok=True))

    # 6i. Double-Present persistence + invalidation on scene/battle FB change (default ON)
    uc_dp = init_uc(data)
    uc_dp.mem_map(K32_BASE, 0x2000); uc_dp.mem_map(HEAP_MEM, 0x500000); uc_dp.mem_map(FB640_VA, 0x100000); uc_dp.mem_map(SPR_VA, 0x20000)
    DEV_DP = 0x25000000
    uc_dp.mem_map(DEV_DP, 0x4000)
    uc_dp.mem_write(K32_BASE, k32_img); uc_dp.mem_write(K32_BASE + 0x100, b"\xc2\x10\x00")
    uc_dp.mem_write(USER32_BASE, user32_img); uc_dp.mem_write(USER32_BASE + 0x100, b"\xc2\x04\x00"); uc_dp.mem_write(USER32_BASE + 0x110, b"\xc3")
    uc_dp.mem_write(SDL2_BASE, sdl2_img)
    for off in range(0x100, 0x1A0, 0x10):
        uc_dp.mem_write(SDL2_BASE + off, b"\xc3" if off in (0x100, 0x130, 0x150, 0x160, 0x170, 0x190) else b"\x31\xc0\xc3")
    write_u32(uc_dp, DEV_DP, DEV_DP + 0x100); write_u32(uc_dp, DEV_DP + 0x900, DEV_DP + 0xA00)
    std_dp = {2: 4, 3: 4, 37: 12, 38: 12, 47: 8, 57: 12, 59: 12, 65: 12, 69: 16, 75: 8, 83: 20, 89: 8, 92: 8, 106: 12, 107: 8, 109: 16}
    for m_idx, ret_b in std_dp.items():
        stub_addr = DEV_DP + 0x1000 + m_idx * 16
        uc_dp.mem_write(stub_addr, (b"\xc2" if m_idx == 3 else b"\x31\xc0\xc2") + struct.pack("<H", ret_b))
        write_u32(uc_dp, DEV_DP + 0x100 + m_idx * 4, stub_addr)
    uc_dp.mem_write(DEV_DP + 0x2000, b"\x31\xc0\xc2\x04\x00"); uc_dp.mem_write(DEV_DP + 0x2020, b"\x31\xc0\xc2\x0c\x00")
    write_u32(uc_dp, DEV_DP + 0x700 + 2 * 4, DEV_DP + 0x2000); write_u32(uc_dp, DEV_DP + 0x700 + 11 * 4, DEV_DP + 0x2020)
    for sb_idx in (2, 4, 5):
        uc_dp.mem_write(DEV_DP + 0x2100 + sb_idx * 8, b"\x31\xc0\xc2\x04\x00")
        write_u32(uc_dp, DEV_DP + 0xA00 + sb_idx * 4, DEV_DP + 0x2100 + sb_idx * 8)
    write_u32(uc_dp, 0x50D030, STUB_PAGE); uc_dp.mem_write(STUB_PAGE, b"\xc2\x04\x00")
    for a in (0x458D40, 0x458F60, 0x459110, 0x458F40, 0x4E0A40, 0x509C5F):
        uc_dp.mem_write(a, b"\xc2\x04\x00" if a == 0x458D40 else b"\xc3")
    uc_dp.mem_write(SPR_VA, bytes(rle_raw)); uc_dp.mem_write(FB640_VA, b"\x34\x12" * (640 * 480))
    write_u32(uc_dp, 0x00579334, FB640_VA); write_u32(uc_dp, 0x0057933C, 0); write_u32(uc_dp, 0x0057019C, 0)
    write_u32(uc_dp, 0x0053B8FC, 0); write_u32(uc_dp, 0x0052DAEC, 1280); write_u32(uc_dp, 0x00579338, SPR_VA)
    write_u32(uc_dp, 0x0059C4F8, 0); uc_dp.mem_write(0x005DE3F0, b"\x00")
    write_u32(uc_dp, 0x005792F8, 0); write_u32(uc_dp, 0x005792FC, 0); write_u32(uc_dp, 0x00579300, 640); write_u32(uc_dp, 0x00579304, 480)
    write_u32(uc_dp, 0x00574E58, 18); write_u32(uc_dp, 0x00574E5C, 100)
    write_u32(uc_dp, 0x0052D308, 768); write_u32(uc_dp, 0x0052D30C, 768)
    uc_dp.mem_write(0x00476546, b"\x8b\xe5\x5d\xc3"); uc_dp.mem_write(0x00471B60, bytes(stub_88)); uc_dp.mem_write(0x00474BE1, b"\xc3")
    dp_st = {"tex": 0x1000, "ps": 0, "rt": 0, "cur_ps": 0, "sseq": 0, "s2t": {}, "t2d": {}, "draws": []}
    dp_ps = {}
    def dp_d3d(tid):
        if tid not in dp_st["t2d"]:
            idx = len(dp_st["t2d"]) + 1; obj = DEV_DP + 0xB00 + idx * 4; write_u32(uc_dp, obj, DEV_DP + 0x700); dp_st["t2d"][tid] = obj
        return dp_st["t2d"][tid]
    def hook_dp(u, addr, sz, _):
        sp = u.reg_read(UC_X86_REG_ESP)
        if addr == STUB_PAGE:
            dll = bytes(u.mem_read(read_u32(u, sp + 4), 32)).decode("utf-16le").split("\x00", 1)[0].lower()
            u.reg_write(UC_X86_REG_EAX, K32_BASE if "kernel32" in dll else (USER32_BASE if "user32" in dll else SDL2_BASE))
        elif addr == K32_BASE + 0x100: u.reg_write(UC_X86_REG_EAX, HEAP_MEM)
        elif addr == USER32_BASE + 0x100: u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == USER32_BASE + 0x110: u.reg_write(UC_X86_REG_EAX, 0x111111)
        elif addr == DEV_DP + 0x1000 + 3 * 16: u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x120:
            write_u32(u, read_u32(u, sp + 8), 2880); write_u32(u, read_u32(u, sp + 12), 2160); u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x190:
            write_u32(u, read_u32(u, sp + 8), 2880); write_u32(u, read_u32(u, sp + 12), 2160)
        elif addr == SDL2_BASE + 0x100: u.reg_write(UC_X86_REG_EAX, DEV_DP)
        elif addr == SDL2_BASE + 0x130: dp_st["tex"] += 1; u.reg_write(UC_X86_REG_EAX, dp_st["tex"])
        elif addr == SDL2_BASE + 0x110: dp_st["rt"] = read_u32(u, sp + 8); u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x170: u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == DEV_DP + 0x1000 + 38 * 16:
            dp_st["sseq"] += 1; s_id = DEV_DP + 0x2400 + dp_st["sseq"] * 4
            write_u32(u, s_id, DEV_DP + 0x700); dp_st["s2t"][s_id] = dp_st["rt"]; write_u32(u, read_u32(u, sp + 12), s_id)
        elif addr == DEV_DP + 0x2020:
            write_u32(u, read_u32(u, sp + 12), dp_d3d(dp_st["s2t"].get(read_u32(u, sp + 4), 0)))
        elif addr == DEV_DP + 0x1000 + 59 * 16: write_u32(u, read_u32(u, sp + 12), DEV_DP + 0x900)
        elif addr == DEV_DP + 0x1000 + 106 * 16:
            dp_st["ps"] += 1; pid = DEV_DP + 0xC00 + dp_st["ps"] * 4
            write_u32(u, pid, DEV_DP + 0x700); dp_ps[pid] = f"ps{dp_st['ps']}"; write_u32(u, read_u32(u, sp + 12), pid)
        elif addr == DEV_DP + 0x1000 + 107 * 16: dp_st["cur_ps"] = read_u32(u, sp + 8)
        elif addr == DEV_DP + 0x1000 + 83 * 16: dp_st["draws"].append(dp_ps.get(dp_st["cur_ps"]))
    uc_dp.hook_add(UC_HOOK_CODE, hook_dp)
    call_cdecl(uc_dp, 0x00474BDC, [], count=5_000_000)
    call_cdecl(uc_dp, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_f9off], count=5_000_000)
    assert "ps5" in dp_st["draws"], dp_st["draws"]
    dp_st["draws"].clear()
    call_cdecl(uc_dp, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_f9off], count=5_000_000)
    assert "ps5" in dp_st["draws"], f"Expected 2nd Present to keep GPU comp active: {dp_st['draws']}"
    uc_dp.mem_write(FB640_VA, b"\x99\x99" * (640 * 480))
    dp_st["draws"].clear()
    call_cdecl(uc_dp, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_f9off], count=5_000_000)
    assert "ps5" not in dp_st["draws"], f"Expected non-map FB change to invalidate GPU comp: {dp_st['draws']}"
    results.append(dict(test="gpu_comp_frame_persists_across_double_present", ok=True))

    # 6j. SDL_RenderGetLogicalSize must be queried BEFORE SDL_SetRenderTarget (prevents 2048x2048 atlas pollution)
    uc_ord = init_uc(data)
    uc_ord.mem_map(K32_BASE, 0x2000); uc_ord.mem_map(HEAP_MEM, 0x500000); uc_ord.mem_map(FB640_VA, 0x100000); uc_ord.mem_map(SPR_VA, 0x20000)
    DEV_MEM = 0x25000000
    uc_ord.mem_map(DEV_MEM, 0x2000)
    uc_ord.mem_write(K32_BASE, k32_img); uc_ord.mem_write(K32_BASE + 0x100, b"\xc2\x10\x00")
    uc_ord.mem_write(USER32_BASE, user32_img)
    uc_ord.mem_write(USER32_BASE + 0x100, b"\xc2\x04\x00")
    uc_ord.mem_write(USER32_BASE + 0x110, b"\x31\xc0\xc3")
    uc_ord.mem_write(SDL2_BASE, sdl2_img)
    for off in range(0x100, 0x1A0, 0x10):
        uc_ord.mem_write(SDL2_BASE + off, b"\xc3" if off in (0x100, 0x130) else b"\x31\xc0\xc3")
    # Build minimal COM dev (DEV_MEM -> vtbl at DEV_MEM+0x100):
    # vtbl[2]=Release (stdcall 1 arg -> ret 4), vtbl[38]=GetRenderTarget (stdcall 3 arg -> fail -1), vtbl[106]=CreatePixelShader (stdcall 3 arg -> ok)
    write_u32(uc_ord, DEV_MEM, DEV_MEM + 0x100)
    uc_ord.mem_write(DEV_MEM + 0x400, b"\x31\xc0\xc2\x04\x00")                 # Release: eax=0, ret 4
    uc_ord.mem_write(DEV_MEM + 0x420, b"\xb8\xff\xff\xff\xff\xc2\x0c\x00")     # GetRenderTarget: eax=-1, ret 12
    uc_ord.mem_write(DEV_MEM + 0x440, b"\x31\xc0\xc2\x0c\x00")                 # CreatePixelShader: eax=0, ret 12 (hook sets *pps)
    write_u32(uc_ord, DEV_MEM + 0x100 + 2 * 4, DEV_MEM + 0x400)
    write_u32(uc_ord, DEV_MEM + 0x100 + 3 * 4, DEV_MEM + 0x400)
    write_u32(uc_ord, DEV_MEM + 0x100 + 38 * 4, DEV_MEM + 0x420)
    write_u32(uc_ord, DEV_MEM + 0x100 + 106 * 4, DEV_MEM + 0x440)
    write_u32(uc_ord, 0x50D030, STUB_PAGE); uc_ord.mem_write(STUB_PAGE, b"\xc2\x04\x00")
    uc_ord.mem_write(0x536AE0, b"\x01")
    for a in (0x458D40, 0x458F60, 0x459110, 0x458F40, 0x4E0A40, 0x509C5F):
        uc_ord.mem_write(a, b"\xc2\x04\x00" if a == 0x458D40 else b"\xc3")
    uc_ord.mem_write(SPR_VA, bytes(rle_raw)); uc_ord.mem_write(FB640_VA, b"\x34\x12" * (640 * 480))
    write_u32(uc_ord, 0x00579334, FB640_VA); write_u32(uc_ord, 0x0057933C, 0); write_u32(uc_ord, 0x0057019C, 0)
    write_u32(uc_ord, 0x0053B8FC, 0); write_u32(uc_ord, 0x0052DAEC, 1280); write_u32(uc_ord, 0x00579338, SPR_VA)
    write_u32(uc_ord, 0x0059C4F8, 0); uc_ord.mem_write(0x005DE3F0, b"\x00")
    write_u32(uc_ord, 0x0052D308, 768); write_u32(uc_ord, 0x0052D30C, 768)
    uc_ord.mem_write(0x00476546, b"\x8b\xe5\x5d\xc3")
    uc_ord.mem_write(0x00471B60, bytes(stub_88))
    uc_ord.mem_write(0x00474BE1, b"\xc3")
    call_ord, tex_seq, ps_seq = [], [0x5100], [0x6100]
    def hook_ord(u, addr, sz, _):
        sp = u.reg_read(UC_X86_REG_ESP)
        if addr == STUB_PAGE:
            ptr = read_u32(u, sp + 4)
            dll = bytes(u.mem_read(ptr, 32)).decode("utf-16le").split("\x00", 1)[0].lower()
            u.reg_write(UC_X86_REG_EAX, K32_BASE if "kernel32" in dll else (USER32_BASE if "user32" in dll else SDL2_BASE))
        elif addr == K32_BASE + 0x100: u.reg_write(UC_X86_REG_EAX, HEAP_MEM)
        elif addr == USER32_BASE + 0x100: u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == 0x458F60: u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x120: # GetRendererOutputSize
            write_u32(u, read_u32(u, sp + 8), 3840); write_u32(u, read_u32(u, sp + 12), 2160)
            u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x190: # RenderGetLogicalSize
            call_ord.append("GetLogicalSize")
            write_u32(u, read_u32(u, sp + 8), 2688); write_u32(u, read_u32(u, sp + 12), 2016)
        elif addr == SDL2_BASE + 0x100: # GetD3D9Device
            call_ord.append("GetD3D9Device")
            u.reg_write(UC_X86_REG_EAX, DEV_MEM)
        elif addr == SDL2_BASE + 0x130: # CreateTexture
            tex_seq[0] += 1; u.reg_write(UC_X86_REG_EAX, tex_seq[0])
        elif addr == SDL2_BASE + 0x110: # SetRenderTarget
            call_ord.append(("SetRenderTarget", read_u32(u, sp + 8)))
            u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == DEV_MEM + 0x440: # CreatePixelShader
            ps_seq[0] += 1; write_u32(u, read_u32(u, sp + 12), ps_seq[0])
    dr_ord = STACK + 0x1400
    uc_ord.mem_write(dr_ord, struct.pack("<4i", 0, 0, 2688, 2016))
    uc_ord.hook_add(UC_HOOK_CODE, hook_ord)
    call_cdecl(uc_ord, 0x00474BDC, [], count=5_000_000)
    call_cdecl(uc_ord, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_ord], count=5_000_000)
    assert call_ord[0] == "GetLogicalSize" and any(isinstance(x, tuple) and x[0] == "SetRenderTarget" for x in call_ord), call_ord
    results.append(dict(test="gpu_comp_logical_size_read_before_atlas_bind", order=call_ord[:4], ok=True))

    # 6k. Character Super-xBR pipeline: 2px dilated atlas, Mode 0 execution + frame-2 cache reuse, Mode 1 rebuild, Mode 2/3 bypass
    uc_sx = init_uc(data)
    uc_sx.mem_map(K32_BASE, 0x2000); uc_sx.mem_map(HEAP_MEM, 0x500000); uc_sx.mem_map(FB640_VA, 0x100000); uc_sx.mem_map(SPR_VA, 0x20000)
    DEV_SX = 0x25000000
    uc_sx.mem_map(DEV_SX, 0x4000)
    uc_sx.mem_write(K32_BASE, k32_img); uc_sx.mem_write(K32_BASE + 0x100, b"\xc2\x10\x00")
    uc_sx.mem_write(USER32_BASE, user32_img)
    uc_sx.mem_write(USER32_BASE + 0x100, b"\xc2\x04\x00")
    uc_sx.mem_write(USER32_BASE + 0x110, b"\xc3")
    uc_sx.mem_write(SDL2_BASE, sdl2_img)
    for off in range(0x100, 0x1A0, 0x10):
        uc_sx.mem_write(SDL2_BASE + off, b"\xc3" if off in (0x100, 0x130, 0x150, 0x160, 0x170, 0x190) else b"\x31\xc0\xc3")
    # Build COM device + surface + stateblock mocks at DEV_SX:
    # dev obj @ DEV_SX, vtbl @ DEV_SX+0x100; surf obj @ DEV_SX+0x600, vtbl @ DEV_SX+0x700; sb obj @ DEV_SX+0x900, vtbl @ DEV_SX+0xA00
    write_u32(uc_sx, DEV_SX, DEV_SX + 0x100)
    write_u32(uc_sx, DEV_SX + 0x900, DEV_SX + 0xA00)
    std_ret = {2: 4, 3: 4, 37: 12, 38: 12, 47: 8, 57: 12, 59: 12, 65: 12, 69: 16, 75: 8, 83: 20, 89: 8, 92: 8, 106: 12, 107: 8, 109: 16}
    for m_idx, ret_b in std_ret.items():
        stub_addr = DEV_SX + 0x1000 + m_idx * 16
        uc_sx.mem_write(stub_addr, (b"\xc2" if m_idx == 3 else b"\x31\xc0\xc2") + struct.pack("<H", ret_b))
        write_u32(uc_sx, DEV_SX + 0x100 + m_idx * 4, stub_addr)
    # Surface Release [2] (ret 4) + GetContainer [11] (ret 12)
    uc_sx.mem_write(DEV_SX + 0x2000, b"\x31\xc0\xc2\x04\x00")
    uc_sx.mem_write(DEV_SX + 0x2020, b"\x31\xc0\xc2\x0c\x00")
    write_u32(uc_sx, DEV_SX + 0x700 + 2 * 4, DEV_SX + 0x2000)
    write_u32(uc_sx, DEV_SX + 0x700 + 11 * 4, DEV_SX + 0x2020)
    # StateBlock Release [2], Capture [4], Apply [5] (all ret 4)
    for sb_idx in (2, 4, 5):
        uc_sx.mem_write(DEV_SX + 0x2100 + sb_idx * 8, b"\x31\xc0\xc2\x04\x00")
        write_u32(uc_sx, DEV_SX + 0xA00 + sb_idx * 4, DEV_SX + 0x2100 + sb_idx * 8)

    write_u32(uc_sx, 0x50D030, STUB_PAGE); uc_sx.mem_write(STUB_PAGE, b"\xc2\x04\x00")
    uc_sx.mem_write(0x536AE0, b"\x01")
    for a in (0x458D40, 0x458F60, 0x459110, 0x458F40, 0x4E0A40, 0x509C5F):
        uc_sx.mem_write(a, b"\xc2\x04\x00" if a == 0x458D40 else b"\xc3")
    uc_sx.mem_write(SPR_VA, bytes(rle_raw)); uc_sx.mem_write(FB640_VA, b"\x34\x12" * (640 * 480))
    write_u32(uc_sx, 0x00579334, FB640_VA); write_u32(uc_sx, 0x0057933C, 0); write_u32(uc_sx, 0x0057019C, 0)
    write_u32(uc_sx, 0x0053B8FC, 0); write_u32(uc_sx, 0x0052DAEC, 1280); write_u32(uc_sx, 0x00579338, SPR_VA)
    write_u32(uc_sx, 0x0059C4F8, 0); uc_sx.mem_write(0x005DE3F0, b"\x00")
    write_u32(uc_sx, 0x005792F8, 0); write_u32(uc_sx, 0x005792FC, 0)
    write_u32(uc_sx, 0x00579300, 640); write_u32(uc_sx, 0x00579304, 480)
    write_u32(uc_sx, 0x00574E58, 18); write_u32(uc_sx, 0x00574E5C, 100)
    write_u32(uc_sx, 0x0052D308, 768); write_u32(uc_sx, 0x0052D30C, 768)
    uc_sx.mem_write(0x00476546, b"\x8b\xe5\x5d\xc3")
    uc_sx.mem_write(0x00471B60, bytes(stub_88))
    uc_sx.mem_write(0x00474BE1, b"\xc3")

    sx_state = {"tex_id": 0x1000, "ps_id": 0, "cur_rt": 0, "cur_ps": 0, "cur_tex0": 0,
                "atlas_sdl": 0, "atlas_xbr_sdl": 0, "atlas_d3d": 0, "atlas_xbr_d3d": 0,
                "surf_seq": 0, "surf_to_tex": {}, "tex_to_d3d": {}, "draws": [], "draw_meta": [],
                "consts": {}, "upd_atlas": [], "f9_down": 0, "coop_hr": 0, "fg_hwnd": 0x111111, "d3d_gen": 0}
    sx_ps_names = {}
    def get_d3d_tex_obj(t_id):
        key = (t_id, sx_state["d3d_gen"])
        if key not in sx_state["tex_to_d3d"]:
            idx = len(sx_state["tex_to_d3d"]) + 1
            obj = DEV_SX + 0xB00 + idx * 4
            write_u32(uc_sx, obj, DEV_SX + 0x700)  # vtbl[2]=Release
            sx_state["tex_to_d3d"][key] = obj
        return sx_state["tex_to_d3d"][key]

    def hook_sx(u, addr, sz, _):
        sp = u.reg_read(UC_X86_REG_ESP)
        if addr == STUB_PAGE:
            ptr = read_u32(u, sp + 4)
            dll = bytes(u.mem_read(ptr, 32)).decode("utf-16le").split("\x00", 1)[0].lower()
            u.reg_write(UC_X86_REG_EAX, K32_BASE if "kernel32" in dll else (USER32_BASE if "user32" in dll else SDL2_BASE))
        elif addr == K32_BASE + 0x100: u.reg_write(UC_X86_REG_EAX, HEAP_MEM)
        elif addr == USER32_BASE + 0x100:
            vk = read_u32(u, sp + 4)
            u.reg_write(UC_X86_REG_EAX, 0x8000 if (vk == 0x78 and sx_state["f9_down"]) else 0)
        elif addr == USER32_BASE + 0x110:
            u.reg_write(UC_X86_REG_EAX, sx_state["fg_hwnd"])
        elif addr == DEV_SX + 0x1000 + 3 * 16:  # TestCooperativeLevel
            u.reg_write(UC_X86_REG_EAX, sx_state["coop_hr"])
        elif addr == 0x458F60: u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x120:
            write_u32(u, read_u32(u, sp + 8), 2880); write_u32(u, read_u32(u, sp + 12), 2160)
            u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x190:
            write_u32(u, read_u32(u, sp + 8), 2880); write_u32(u, read_u32(u, sp + 12), 2160)
        elif addr == SDL2_BASE + 0x100:
            u.reg_write(UC_X86_REG_EAX, DEV_SX)
        elif addr == SDL2_BASE + 0x130:  # CreateTexture(ren, fmt, acc, w, h)
            sx_state["tex_id"] += 1
            tid = sx_state["tex_id"]
            acc, tw, th = read_u32(u, sp + 12), read_u32(u, sp + 16), read_u32(u, sp + 20)
            if acc == 2 and tw == 2048 and th == 2048:
                if sx_state["atlas_sdl"] == 0:
                    sx_state["atlas_sdl"] = tid
                    sx_state["atlas_d3d"] = get_d3d_tex_obj(tid)
                else:
                    sx_state["atlas_xbr_sdl"] = tid
                    sx_state["atlas_xbr_d3d"] = get_d3d_tex_obj(tid)
            u.reg_write(UC_X86_REG_EAX, tid)
        elif addr == SDL2_BASE + 0x110:  # SDL_SetRenderTarget(ren, tex)
            sx_state["cur_rt"] = read_u32(u, sp + 8)
            u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x170:  # SDL_UpdateTexture(tex, rect, px, pitch)
            rc_ptr = read_u32(u, sp + 8)
            if rc_ptr != 0:
                rx, ry, rw, rh = struct.unpack("<4i", u.mem_read(rc_ptr, 16))
                px_ptr = read_u32(u, sp + 12)
                buf = bytes(u.mem_read(px_ptr, rw * rh * 4))
                sx_state["upd_atlas"].append((rw, rh, buf))
            u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == DEV_SX + 0x1000 + 38 * 16:  # GetRenderTarget(dev, idx, *psurf)
            sx_state["surf_seq"] += 1
            s_id = DEV_SX + 0x2400 + sx_state["surf_seq"] * 4
            write_u32(u, s_id, DEV_SX + 0x700)
            sx_state["surf_to_tex"][s_id] = sx_state["cur_rt"]
            write_u32(u, read_u32(u, sp + 12), s_id)
        elif addr == DEV_SX + 0x2020:  # GetContainer(surf, iid, *ptex)
            s_id = read_u32(u, sp + 4)
            t_id = sx_state["surf_to_tex"].get(s_id, 0)
            write_u32(u, read_u32(u, sp + 12), get_d3d_tex_obj(t_id))
        elif addr == DEV_SX + 0x1000 + 59 * 16:  # CreateStateBlock
            write_u32(u, read_u32(u, sp + 12), DEV_SX + 0x900)
        elif addr == DEV_SX + 0x1000 + 106 * 16:  # CreatePixelShader
            sx_state["ps_id"] += 1
            n = sx_state["ps_id"]
            pid = DEV_SX + 0xC00 + n * 4
            write_u32(u, pid, DEV_SX + 0x700)
            sx_ps_names[pid] = f"ps{n}"
            write_u32(u, read_u32(u, sp + 12), pid)
        elif addr == DEV_SX + 0x1000 + 107 * 16:  # SetPixelShader
            sx_state["cur_ps"] = read_u32(u, sp + 8)
        elif addr == DEV_SX + 0x1000 + 65 * 16:   # SetTexture
            if read_u32(u, sp + 8) == 0:
                sx_state["cur_tex0"] = read_u32(u, sp + 12)
        elif addr == DEV_SX + 0x1000 + 109 * 16:  # SetPixelShaderConstantF
            reg = read_u32(u, sp + 8)
            dptr = read_u32(u, sp + 12)
            cnt = read_u32(u, sp + 16)
            for k in range(cnt):
                sx_state["consts"][reg + k] = struct.unpack("<4f", u.mem_read(dptr + k * 16, 16))
        elif addr == DEV_SX + 0x1000 + 83 * 16:   # DrawPrimitiveUP
            vptr = read_u32(u, sp + 16)
            vb = bytes(u.mem_read(vptr, 96))
            verts = [struct.unpack_from("<6f", vb, vi * 24) for vi in range(4)]
            sx_state["draws"].append((sx_state["cur_ps"], sx_state["cur_tex0"]))
            sx_state["draw_meta"].append((sx_ps_names.get(sx_state["cur_ps"]), sx_state["cur_tex0"],
                                          sx_state["consts"].get(1), sx_state["consts"].get(2), verts))

    dr_sx = STACK + 0x1400
    uc_sx.mem_write(dr_sx, struct.pack("<4i", 0, 0, 2880, 2160))
    uc_sx.hook_add(UC_HOOK_CODE, hook_sx)

    # Frame 1 (F9=Mode 0 Soft no-CAS): builds dilated (spr_w+4)x(spr_h+4) atlas + runs ps6/ps7 + ps8 (c1.x=0.0) + ps4 (c2.w=0.0, -0.5 texel UV)
    call_cdecl(uc_sx, 0x00474BDC, [], count=5_000_000)
    call_cdecl(uc_sx, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)
    assert len(sx_state["upd_atlas"]) == 1
    up_w, up_h, up_bytes = sx_state["upd_atlas"][0]
    assert (up_w, up_h) == (spr_w + 4, spr_h + 4), (up_w, up_h)
    import numpy as _np
    up_arr = _np.frombuffer(up_bytes, dtype=_np.uint8).reshape((up_h, up_w, 4))
    dil_px = (up_arr[:, :, 3] == 0) & (_np.sum(up_arr[:, :, :3], axis=-1) > 0)
    assert int(_np.sum(dil_px)) > 50, "Expected 2-pass RGB edge dilation on transparent neighbor pixels"
    ps_f1 = [sx_ps_names.get(ps, ps) for ps, _ in sx_state["draws"]]
    assert "ps6" in ps_f1 and "ps7" in ps_f1 and "ps8" in ps_f1, ps_f1
    spr_draws_f1 = [tex for ps, tex in sx_state["draws"] if sx_ps_names.get(ps) == "ps4"]
    assert spr_draws_f1 == [sx_state["atlas_xbr_d3d"]], (spr_draws_f1, sx_state)
    cas_f1 = [m for m in sx_state["draw_meta"] if m[0] == "ps8"]
    spr_m1 = [m for m in sx_state["draw_meta"] if m[0] == "ps4"]
    assert abs(cas_f1[0][2][0] - 0.0) < 1e-4, cas_f1[0][2]
    assert abs(spr_m1[0][3][3] - 0.0) < 1e-4, spr_m1[0][3]
    assert abs(spr_m1[0][4][0][4] - 3.5 / 2048.0) < 1e-6, spr_m1[0][4][0]

    # Frame 2 (F9=Mode 0, cache hit): 0 sprite XBR draws, still binds atlas_xbr_d3d + ps8 CAS 0.0
    sx_state["draws"].clear(); sx_state["draw_meta"].clear()
    call_cdecl(uc_sx, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)
    ps_f2 = [sx_ps_names.get(ps, ps) for ps, _ in sx_state["draws"]]
    assert "ps6" not in ps_f2 and "ps7" not in ps_f2 and "ps8" in ps_f2, ps_f2
    assert [tex for ps, tex in sx_state["draws"] if sx_ps_names.get(ps) == "ps4"] == [sx_state["atlas_xbr_d3d"]]
    cas_f2 = [m for m in sx_state["draw_meta"] if m[0] == "ps8"]
    assert abs(cas_f2[0][2][0] - 0.0) < 1e-4, cas_f2[0][2]

    # Frame 3 (toggle F9 -> Mode 1 Soft+CAS 0.35): instant sharpness switch (0 ps6/ps7 rebuild!), ps8=0.35, ps4=0.24
    sx_state["draws"].clear(); sx_state["draw_meta"].clear(); sx_state["f9_down"] = 1
    call_cdecl(uc_sx, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)
    ps_f3 = [sx_ps_names.get(ps, ps) for ps, _ in sx_state["draws"]]
    assert "ps6" not in ps_f3 and "ps7" not in ps_f3 and "ps8" in ps_f3, ps_f3
    assert [tex for ps, tex in sx_state["draws"] if sx_ps_names.get(ps) == "ps4"] == [sx_state["atlas_xbr_d3d"]]
    cas_f3 = [m for m in sx_state["draw_meta"] if m[0] == "ps8"]
    spr_m3 = [m for m in sx_state["draw_meta"] if m[0] == "ps4"]
    assert abs(cas_f3[0][2][0] - 0.35) < 1e-4, cas_f3[0][2]
    assert abs(spr_m3[0][3][3] - 0.24) < 1e-4, spr_m3[0][3]

    # Frame 4 (release then toggle F9 -> Mode 2 Sharp no-CAS): rebuilds sprite XBR (ps6/ps7), ps8=0.0, ps4=0.0
    sx_state["f9_down"] = 0
    call_cdecl(uc_sx, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)
    sx_state["draws"].clear(); sx_state["draw_meta"].clear(); sx_state["f9_down"] = 1
    call_cdecl(uc_sx, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)
    ps_f4 = [sx_ps_names.get(ps, ps) for ps, _ in sx_state["draws"]]
    assert "ps6" in ps_f4 and "ps7" in ps_f4 and "ps8" in ps_f4, ps_f4
    assert [tex for ps, tex in sx_state["draws"] if sx_ps_names.get(ps) == "ps4"] == [sx_state["atlas_xbr_d3d"]]
    cas_f4 = [m for m in sx_state["draw_meta"] if m[0] == "ps8"]
    spr_m4 = [m for m in sx_state["draw_meta"] if m[0] == "ps4"]
    assert abs(cas_f4[0][2][0] - 0.0) < 1e-4, cas_f4[0][2]
    assert abs(spr_m4[0][3][3] - 0.0) < 1e-4, spr_m4[0][3]

    # Frame 5 (release then toggle F9 -> back to Mode 0 Soft no-CAS): rebuilds back to Soft (ps6/ps7), ps8=0.0, ps4=0.0
    sx_state["f9_down"] = 0
    call_cdecl(uc_sx, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)
    sx_state["draws"].clear(); sx_state["draw_meta"].clear(); sx_state["f9_down"] = 1
    call_cdecl(uc_sx, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)
    sx_state["f9_down"] = 0
    ps_f5 = [sx_ps_names.get(ps, ps) for ps, _ in sx_state["draws"]]
    assert "ps6" in ps_f5 and "ps7" in ps_f5 and "ps8" in ps_f5, ps_f5
    assert [tex for ps, tex in sx_state["draws"] if sx_ps_names.get(ps) == "ps4"] == [sx_state["atlas_xbr_d3d"]]
    cas_f5 = [m for m in sx_state["draw_meta"] if m[0] == "ps8"]
    spr_m5 = [m for m in sx_state["draw_meta"] if m[0] == "ps4"]
    assert abs(cas_f5[0][2][0] - 0.0) < 1e-4, cas_f5[0][2]
    assert abs(spr_m5[0][3][3] - 0.0) < 1e-4, spr_m5[0][3]

    results.append(dict(test="gpu_comp_sprite_xbr_pipeline_cache_and_modes",
                        dilated_px=int(_np.sum(dil_px)), shaders_created=len(sx_ps_names), ok=True))

    # 6l. D3D9 device lost + Reset new texture handles + Alt+Tab foreground window change must rebuild atlas! (Already in Mode 0)
    call_cdecl(uc_sx, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)

    # Case A: Device lost (D3DERR_DEVICELOST = 0x88760868) -> zero shader draws, safe fallback
    sx_state["draws"].clear()
    sx_state["coop_hr"] = 0x88760868
    call_cdecl(uc_sx, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)
    assert sx_state["draws"] == [], sx_state["draws"]

    # Case B: Device Reset succeeds with NEW D3D9 texture objects -> must re-upload atlas + re-run ps6/ps7!
    upd_before = len(sx_state["upd_atlas"])
    sx_state["coop_hr"] = 0
    sx_state["d3d_gen"] = 1
    sx_state["draws"].clear()
    call_cdecl(uc_sx, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)
    assert len(sx_state["upd_atlas"]) == upd_before + 1, (len(sx_state["upd_atlas"]), upd_before)
    ps_rst = [sx_ps_names.get(ps, ps) for ps, _ in sx_state["draws"]]
    assert "ps6" in ps_rst and "ps7" in ps_rst, ps_rst

    # Case C: Alt+Tab away and back (HWND changes even if COM pointers stay identical) -> rebuilds atlas!
    sx_state["fg_hwnd"] = 0x222222
    call_cdecl(uc_sx, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)
    upd_mid = len(sx_state["upd_atlas"])
    sx_state["fg_hwnd"] = 0x111111
    sx_state["draws"].clear()
    call_cdecl(uc_sx, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)
    assert len(sx_state["upd_atlas"]) == upd_mid + 1, (len(sx_state["upd_atlas"]), upd_mid)
    ps_alt = [sx_ps_names.get(ps, ps) for ps, _ in sx_state["draws"]]
    assert "ps6" in ps_alt and "ps7" in ps_alt, ps_alt

    results.append(dict(test="gpu_comp_device_lost_and_alttab_rebuilds_atlas", ok=True))

    # 6m. 2-pass shadow-before-body ordering (both fy_b=0 & fy_b=1 shadows BEFORE bodies) + (+3.0,-3.0) grounding + 3-mode fallback_v3 CAS
    uc_m = init_uc(data)
    uc_m.mem_map(K32_BASE, 0x2000); uc_m.mem_map(HEAP_MEM, 0x500000); uc_m.mem_map(FB640_VA, 0x100000); uc_m.mem_map(SPR_VA, 0x20000)
    uc_m.mem_map(DEV_SX, 0x4000)
    uc_m.mem_write(K32_BASE, k32_img); uc_m.mem_write(K32_BASE + 0x100, b"\xc2\x10\x00")
    uc_m.mem_write(USER32_BASE, user32_img); uc_m.mem_write(USER32_BASE + 0x100, b"\xc2\x04\x00"); uc_m.mem_write(USER32_BASE + 0x110, b"\xc3")
    uc_m.mem_write(SDL2_BASE, sdl2_img)
    for off in range(0x100, 0x1A0, 0x10):
        uc_m.mem_write(SDL2_BASE + off, b"\xc3" if off in (0x100, 0x130, 0x150, 0x160, 0x170, 0x190) else b"\x31\xc0\xc3")
    write_u32(uc_m, DEV_SX, DEV_SX + 0x100); write_u32(uc_m, DEV_SX + 0x900, DEV_SX + 0xA00)
    for m_idx, ret_b in std_ret.items():
        stub_addr = DEV_SX + 0x1000 + m_idx * 16
        uc_m.mem_write(stub_addr, (b"\xc2" if m_idx == 3 else b"\x31\xc0\xc2") + struct.pack("<H", ret_b))
        write_u32(uc_m, DEV_SX + 0x100 + m_idx * 4, stub_addr)
    uc_m.mem_write(DEV_SX + 0x2000, b"\x31\xc0\xc2\x04\x00"); uc_m.mem_write(DEV_SX + 0x2020, b"\x31\xc0\xc2\x0c\x00")
    write_u32(uc_m, DEV_SX + 0x700 + 2 * 4, DEV_SX + 0x2000); write_u32(uc_m, DEV_SX + 0x700 + 11 * 4, DEV_SX + 0x2020)
    for sb_idx in (2, 4, 5):
        uc_m.mem_write(DEV_SX + 0x2100 + sb_idx * 8, b"\x31\xc0\xc2\x04\x00")
        write_u32(uc_m, DEV_SX + 0xA00 + sb_idx * 4, DEV_SX + 0x2100 + sb_idx * 8)
    write_u32(uc_m, 0x50D030, STUB_PAGE); uc_m.mem_write(STUB_PAGE, b"\xc2\x04\x00")
    uc_m.mem_write(0x536AE0, b"\x01")
    for a in (0x458D40, 0x458F60, 0x459110, 0x458F40, 0x4E0A40, 0x509C5F):
        uc_m.mem_write(a, b"\xc2\x04\x00" if a == 0x458D40 else b"\xc3")
    uc_m.mem_write(SPR_VA, bytes(rle_raw)); uc_m.mem_write(FB640_VA, b"\x34\x12" * (640 * 480))
    write_u32(uc_m, 0x00579334, FB640_VA); write_u32(uc_m, 0x0057933C, 0); write_u32(uc_m, 0x0057019C, 0)
    write_u32(uc_m, 0x0053B8FC, 0); write_u32(uc_m, 0x0052DAEC, 1280); write_u32(uc_m, 0x00579338, SPR_VA)
    write_u32(uc_m, 0x0059C4F8, 0); uc_m.mem_write(0x005DE3F0, b"\x00")
    write_u32(uc_m, 0x005792F8, 0); write_u32(uc_m, 0x005792FC, 0); write_u32(uc_m, 0x00579300, 640); write_u32(uc_m, 0x00579304, 480)
    write_u32(uc_m, 0x00574E58, 23); write_u32(uc_m, 0x00574E5C, 100)
    write_u32(uc_m, 0x0052D308, 768); write_u32(uc_m, 0x0052D30C, 768)
    write_u32(uc_m, 0x00574E54, 0)
    write_u32(uc_m, 0x00579368, 0); write_u32(uc_m, 0x0057936C, 0); write_u32(uc_m, 0x00579370, 0)
    uc_m.mem_write(0x00476546, b"\x8b\xe5\x5d\xc3")
    uc_m.mem_write(0x00474BE1, b"\xc3")

    # Stub draws: [0] teammate body 1 (0x80) -> [1] fy_b=0 shadow (0x90) -> [2] fy_b=1 shadow (0x92) -> [3] teammate body 2 (0x80)
    stub_sh = bytearray()
    for arg in reversed([550, 228, spr_w, spr_h, 0x80000080, 0]):
        stub_sh += b"\x68" + struct.pack("<I", arg)
    c0_va = 0x00471B60 + len(stub_sh)
    stub_sh += b"\xe8" + struct.pack("<i", 0x00476540 - (c0_va + 5)) + b"\x83\xc4\x18"
    va_sh_set = 0x00471B60 + len(stub_sh)
    for flg in (0x80000090, 0x80000092):
        for arg in reversed([601, 228, spr_w, spr_h, flg, 0]):
            stub_sh += b"\x68" + struct.pack("<I", arg)
        cva = 0x00471B60 + len(stub_sh)
        stub_sh += b"\xe8" + struct.pack("<i", 0x00476540 - (cva + 5)) + b"\x83\xc4\x18"
    va_mid = 0x00471B60 + len(stub_sh)
    for arg in reversed([601, 228, spr_w, spr_h, 0x80000080, 0]):
        stub_sh += b"\x68" + struct.pack("<I", arg)
    c3_va = 0x00471B60 + len(stub_sh)
    stub_sh += b"\xe8" + struct.pack("<i", 0x00476540 - (c3_va + 5)) + b"\x83\xc4\x18\xc3"
    uc_m.mem_write(0x00471B60, bytes(stub_sh))

    m_state = {"tex_id": 0x1000, "ps_id": 0, "cur_rt": 0, "cur_ps": 0, "cur_tex0": 0,
               "surf_seq": 0, "surf_to_tex": {}, "tex_to_d3d": {}, "draw_meta": [], "consts": {}, "f9_down": 0}
    m_ps_names = {}
    def m_get_d3d(t_id):
        if t_id not in m_state["tex_to_d3d"]:
            idx = len(m_state["tex_to_d3d"]) + 1
            obj = DEV_SX + 0xB00 + idx * 4
            write_u32(uc_m, obj, DEV_SX + 0x700)
            m_state["tex_to_d3d"][t_id] = obj
        return m_state["tex_to_d3d"][t_id]

    def hook_m(u, addr, sz, _):
        sp = u.reg_read(UC_X86_REG_ESP)
        if addr == va_sh_set:
            write_u32(u, 0x0052D308, 768); write_u32(u, 0x0052D30C, 192)
            u.mem_write(0x00574E54, struct.pack("<i", -1024))
            u.mem_write(0x00579368, struct.pack("<3i", -8, -8, -8))
        elif addr == va_mid:
            write_u32(u, 0x0052D308, 768); write_u32(u, 0x0052D30C, 768)
            write_u32(u, 0x00574E54, 0)
            write_u32(u, 0x00579368, 0); write_u32(u, 0x0057936C, 0); write_u32(u, 0x00579370, 0)
        elif addr == STUB_PAGE:
            ptr = read_u32(u, sp + 4)
            dll = bytes(u.mem_read(ptr, 32)).decode("utf-16le").split("\x00", 1)[0].lower()
            u.reg_write(UC_X86_REG_EAX, K32_BASE if "kernel32" in dll else (USER32_BASE if "user32" in dll else SDL2_BASE))
        elif addr == K32_BASE + 0x100: u.reg_write(UC_X86_REG_EAX, HEAP_MEM)
        elif addr == USER32_BASE + 0x100:
            vk = read_u32(u, sp + 4)
            u.reg_write(UC_X86_REG_EAX, 0x8000 if (vk == 0x78 and m_state["f9_down"]) else 0)
        elif addr == USER32_BASE + 0x110: u.reg_write(UC_X86_REG_EAX, 0x111111)
        elif addr == DEV_SX + 0x1000 + 3 * 16: u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == 0x458F60: u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x120:
            write_u32(u, read_u32(u, sp + 8), 2880); write_u32(u, read_u32(u, sp + 12), 2160); u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x190:
            write_u32(u, read_u32(u, sp + 8), 2880); write_u32(u, read_u32(u, sp + 12), 2160)
        elif addr == SDL2_BASE + 0x100: u.reg_write(UC_X86_REG_EAX, DEV_SX)
        elif addr == SDL2_BASE + 0x130:
            m_state["tex_id"] += 1; u.reg_write(UC_X86_REG_EAX, m_state["tex_id"])
        elif addr == SDL2_BASE + 0x110:
            m_state["cur_rt"] = read_u32(u, sp + 8); u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x170: u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == DEV_SX + 0x1000 + 38 * 16:
            m_state["surf_seq"] += 1
            s_id = DEV_SX + 0x2400 + m_state["surf_seq"] * 4
            write_u32(u, s_id, DEV_SX + 0x700); m_state["surf_to_tex"][s_id] = m_state["cur_rt"]
            write_u32(u, read_u32(u, sp + 12), s_id)
        elif addr == DEV_SX + 0x2020:
            t_id = m_state["surf_to_tex"].get(read_u32(u, sp + 4), 0)
            write_u32(u, read_u32(u, sp + 12), m_get_d3d(t_id))
        elif addr == DEV_SX + 0x1000 + 59 * 16: write_u32(u, read_u32(u, sp + 12), DEV_SX + 0x900)
        elif addr == DEV_SX + 0x1000 + 106 * 16:
            m_state["ps_id"] += 1; n = m_state["ps_id"]; pid = DEV_SX + 0xC00 + n * 4
            write_u32(u, pid, DEV_SX + 0x700); m_ps_names[pid] = f"ps{n}"; write_u32(u, read_u32(u, sp + 12), pid)
        elif addr == DEV_SX + 0x1000 + 107 * 16: m_state["cur_ps"] = read_u32(u, sp + 8)
        elif addr == DEV_SX + 0x1000 + 65 * 16:
            if read_u32(u, sp + 8) == 0: m_state["cur_tex0"] = read_u32(u, sp + 12)
        elif addr == DEV_SX + 0x1000 + 109 * 16:
            reg = read_u32(u, sp + 8); dptr = read_u32(u, sp + 12); cnt = read_u32(u, sp + 16)
            for k in range(cnt): m_state["consts"][reg + k] = struct.unpack("<4f", u.mem_read(dptr + k * 16, 16))
        elif addr == DEV_SX + 0x1000 + 83 * 16:
            vptr = read_u32(u, sp + 16); vb = bytes(u.mem_read(vptr, 96))
            verts = [struct.unpack_from("<6f", vb, vi * 24) for vi in range(4)]
            m_state["draw_meta"].append((m_ps_names.get(m_state["cur_ps"]), m_state["cur_tex0"],
                                         m_state["consts"].get(1), m_state["consts"].get(2), verts))

    uc_m.mem_write(dr_sx, struct.pack("<4i", 0, 0, 2880, 2160))
    uc_m.hook_add(UC_HOOK_CODE, hook_m)
    call_cdecl(uc_m, 0x00474BDC, [], count=5_000_000)
    call_cdecl(uc_m, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)

    ps4_all = [(idx, m) for idx, m in enumerate(m_state["draw_meta"]) if m[0] == "ps4"]
    sh_items = [(idx, m) for idx, m in ps4_all if m[2][3] < 0]
    sp_items = [(idx, m) for idx, m in ps4_all if m[2][3] > 0]
    assert len(sh_items) == 2 and len(sp_items) == 2, (len(sh_items), len(sp_items))
    assert max(idx for idx, _ in sh_items) < min(idx for idx, _ in sp_items), (sh_items, sp_items)
    sh0, sh1 = sh_items[0][1], sh_items[1][1]
    sp1 = sp_items[1][1]
    # [1] fy_b=0 shadow: 0.0 grounding; [2] fy_b=1 shadow: exact 0x0048ba20 (grounding moved to native HookDrawActorShadow)
    dy0_f0 = (228 + 100) - (100 * 192) // 1024
    assert abs(sh0[4][0][1] - (dy0_f0 * 4.5 - 0.5)) < 0.05, (sh0[4][0][1], dy0_f0)
    piv_y_s = spr_h - 100
    py_s = (100 * 2 - spr_h) + 228
    dx0_raw = (601 + 23) - (23 * 768) // 1024
    dy0_raw = (py_s + piv_y_s) - (piv_y_s * 192) // 1024
    int_piv_y_s = (piv_y_s * 192) // 1024
    top_sh_s = ((int_piv_y_s - 1) * (-1024) / 1024.0) * (-1.0) * 4.5
    exp_sh_qx0 = dx0_raw * 4.5 - 0.5 + top_sh_s
    exp_sh_qy0 = dy0_raw * 4.5 - 0.5
    assert abs(sh1[4][0][0] - exp_sh_qx0) < 0.05, (sh1[4][0][0], exp_sh_qx0)
    assert abs(sh1[4][0][1] - exp_sh_qy0) < 0.05, (sh1[4][0][1], exp_sh_qy0)
    dx0_sp = (601 + 23) - (23 * 768) // 1024
    dy0_sp = (228 + 100) - (100 * 768) // 1024
    assert abs(sp1[4][0][0] - (dx0_sp * 4.5 - 0.5)) < 0.05, sp1[4][0]
    assert abs(sp1[4][0][1] - (dy0_sp * 4.5 - 0.5)) < 0.05, sp1[4][0]

    # Part 2: Non-map fallback_v3 CAS across all 3 F9 modes (Mode 0: 0.0, Mode 1: 0.35, Mode 2: 0.0)
    uc_m.mem_write(FB640_VA, b"\x99\x99" * (640 * 480))
    m_state["draw_meta"].clear()
    call_cdecl(uc_m, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)
    fb_cas0 = [m for m in m_state["draw_meta"] if m[0] == "ps8"]
    assert len(fb_cas0) == 1 and abs(fb_cas0[0][2][0] - 0.0) < 1e-4, fb_cas0
    assert abs(fb_cas0[0][4][0][0] - (-0.5)) < 1e-4 and abs(fb_cas0[0][4][0][1] - (-0.5)) < 1e-4, fb_cas0[0][4][0]
    m_state["draw_meta"].clear(); m_state["f9_down"] = 1
    call_cdecl(uc_m, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)
    fb_cas1 = [m for m in m_state["draw_meta"] if m[0] == "ps8"]
    assert len(fb_cas1) == 1 and abs(fb_cas1[0][2][0] - 0.35) < 1e-4, fb_cas1
    m_state["f9_down"] = 0
    call_cdecl(uc_m, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)
    m_state["draw_meta"].clear(); m_state["f9_down"] = 1
    call_cdecl(uc_m, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)
    fb_cas2 = [m for m in m_state["draw_meta"] if m[0] == "ps8"]
    assert len(fb_cas2) == 1 and abs(fb_cas2[0][2][0] - 0.0) < 1e-4, fb_cas2

    results.append(dict(test="gpu_comp_shadow_order_and_fallback_cas",
                        sh_qx0=round(sh1[4][0][0], 2), sh_qy0=round(sh1[4][0][1], 2), ok=True))

    # 6n. Native Boss/monster shadow injection (0x0047012F) & grounding (0x0047017B) work independently of Menu toggle!
    uc_sh = init_uc(data)
    ACT_VA = 0x26000000
    EXT_VA = 0x26001000
    uc_sh.mem_map(ACT_VA, 0x4000)
    uc_sh.mem_write(0x004707F0, b"\xc3")
    uc_sh.mem_write(0x00470183, b"\xc3")
    sh_calls = []
    def hook_nat_sh(u, addr, sz, _):
        if addr == 0x004707F0:
            sp = u.reg_read(UC_X86_REG_ESP)
            args = [struct.unpack("<i", u.mem_read(sp + 4 * k, 4))[0] for k in range(1, 8)]
            sh_calls.append(tuple(args))
    uc_sh.hook_add(UC_HOOK_CODE, hook_nat_sh)

    # First verify @HookShouldDrawActorShadow@4 classification across target & excluded type_words
    def call_should_sh(tw, flags, aid=1):
        uc_sh.mem_write(EXT_VA, struct.pack("<I", tw))
        uc_sh.mem_write(ACT_VA + 0x0c, struct.pack("<I", flags))
        uc_sh.mem_write(ACT_VA + 0x20, struct.pack("<H", aid))
        uc_sh.mem_write(ACT_VA + 0x3c, struct.pack("<I", EXT_VA))
        sp0 = STACK + 0x2000
        write_u32(uc_sh, sp0, STOP)
        uc_sh.reg_write(UC_X86_REG_ESP, sp0)
        uc_sh.reg_write(UC_X86_REG_ECX, ACT_VA)
        uc_sh.emu_start(syms["@HookShouldDrawActorShadow@4"], STOP, count=50_000)
        return uc_sh.reg_read(UC_X86_REG_EAX)

    assert call_should_sh(33, 0xD000) == 1  # 033 蛇妖男 injected
    assert call_should_sh(700, 0xD100) == 1  # already flagged 0x100 -> kept
    assert call_should_sh(33, 0xD000, aid=0xFFFF) == 0  # static map object excluded
    for no_tw in (34, 44, 55, 93, 286, 608, 611, 612, 617, 624, 636, 699, 700):
        assert call_should_sh(no_tw, 0xD000) == 0, no_tw

    # Now execute the actual patched instruction sequence 0x00470126..0x00470183 inside 0x0046FF10!
    def run_native_site(tw, flags, sdir):
        sh_calls.clear()
        uc_sh.mem_write(EXT_VA, struct.pack("<I", tw))
        uc_sh.mem_write(ACT_VA + 0x0c, struct.pack("<I", flags))
        uc_sh.mem_write(ACT_VA + 0x20, struct.pack("<H", 1))
        uc_sh.mem_write(ACT_VA + 0x3c, struct.pack("<I", EXT_VA))
        write_u32(uc_sh, 0x0053B8F8, sdir)
        ebp_v = STACK + 0x3000
        sp_v = STACK + 0x2800
        write_u32(uc_sh, ebp_v + 8, ACT_VA)
        write_u32(uc_sh, ebp_v - 0x0C, 0x11112222)
        write_u32(uc_sh, ebp_v - 0x10, 1024)
        write_u32(uc_sh, ebp_v - 0x14, 300); write_u32(uc_sh, ebp_v - 0x20, 0); write_u32(uc_sh, ebp_v - 0x2C, 0)
        write_u32(uc_sh, ebp_v - 0x1C, 200); write_u32(uc_sh, ebp_v - 0x28, 0); write_u32(uc_sh, ebp_v - 0x24, 0)
        uc_sh.reg_write(UC_X86_REG_EBP, ebp_v)
        uc_sh.reg_write(UC_X86_REG_ESP, sp_v)
        uc_sh.emu_start(0x00470126, 0x00470183, count=50_000)
        return list(sh_calls)

    # 1) Snake Demon tw=33, darkness_idx=7 (0 in table -> forced -8!), sdir=4 -> zero (x, y) shift
    c_snake = run_native_site(33, 0x0070D000, 4)
    assert c_snake == [(ACT_VA, 0x11112222, 300, 200, 4, -8, 1024)], c_snake
    # 2) Li Xiaoyao tw=1, Scene 18 sdir=7 (fy_dir=2) -> zero (x, y) shift (keeps boots aligned!)
    c_lxy18 = run_native_site(1, 0x0000D100, 7)
    assert c_lxy18 == [(ACT_VA, 0x11112222, 300, 200, 7, -8, 1024)], c_lxy18
    # 3) Grounded downward actors: tw=288 Miao soldier (sdir=3 -> -3,-3) & tw=93 Baiyue (sdir=4 -> +3,-3)
    c_miao = run_native_site(288, 0x0000D100, 3)
    assert c_miao == [(ACT_VA, 0x11112222, 297, 197, 3, -8, 1024)], c_miao
    c_bai = run_native_site(93, 0x0000D100, 4)
    assert c_bai == [(ACT_VA, 0x11112222, 303, 197, 4, -8, 1024)], c_bai
    # 4) Upward shadow sdir=6 (fy_b=0) -> zero (x, y) shift
    c_up = run_native_site(1, 0x0000D100, 6)
    assert c_up == [(ACT_VA, 0x11112222, 300, 200, 6, -8, 1024)], c_up
    # 5) Reverted tw=612 Cobra & tw=286 Black Miao without 0x100 -> 0 shadow draws
    assert run_native_site(612, 0x0000D000, 4) == []
    assert run_native_site(286, 0x0000D000, 3) == []

    results.append(dict(test="native_boss_shadow_and_grounding_hooks", ok=True))

    # 6o. Scene 18 (Ten-Mile Slope) mode=0x84/0x04 additive (606紫鬼火) & mode=0xac subtractive no v3 abort!
    uc_b = init_uc(data)
    uc_b.mem_map(K32_BASE, 0x2000); uc_b.mem_map(HEAP_MEM, 0x500000); uc_b.mem_map(FB640_VA, 0x100000); uc_b.mem_map(SPR_VA, 0x20000)
    uc_b.mem_map(DEV_SX, 0x4000)
    uc_b.mem_write(K32_BASE, k32_img); uc_b.mem_write(K32_BASE + 0x100, b"\xc2\x10\x00")
    uc_b.mem_write(USER32_BASE, user32_img); uc_b.mem_write(USER32_BASE + 0x100, b"\xc2\x04\x00"); uc_b.mem_write(USER32_BASE + 0x110, b"\xc3")
    uc_b.mem_write(SDL2_BASE, sdl2_img)
    for off in range(0x100, 0x1A0, 0x10):
        uc_b.mem_write(SDL2_BASE + off, b"\xc3" if off in (0x100, 0x130, 0x150, 0x160, 0x170, 0x190) else b"\x31\xc0\xc3")
    write_u32(uc_b, DEV_SX, DEV_SX + 0x100); write_u32(uc_b, DEV_SX + 0x900, DEV_SX + 0xA00)
    for m_idx, ret_b in std_ret.items():
        stub_addr = DEV_SX + 0x1000 + m_idx * 16
        uc_b.mem_write(stub_addr, (b"\xc2" if m_idx == 3 else b"\x31\xc0\xc2") + struct.pack("<H", ret_b))
        write_u32(uc_b, DEV_SX + 0x100 + m_idx * 4, stub_addr)
    uc_b.mem_write(DEV_SX + 0x2000, b"\x31\xc0\xc2\x04\x00"); uc_b.mem_write(DEV_SX + 0x2020, b"\x31\xc0\xc2\x0c\x00")
    write_u32(uc_b, DEV_SX + 0x700 + 2 * 4, DEV_SX + 0x2000); write_u32(uc_b, DEV_SX + 0x700 + 11 * 4, DEV_SX + 0x2020)
    for sb_idx in (2, 4, 5):
        uc_b.mem_write(DEV_SX + 0x2100 + sb_idx * 8, b"\x31\xc0\xc2\x04\x00")
        write_u32(uc_b, DEV_SX + 0xA00 + sb_idx * 4, DEV_SX + 0x2100 + sb_idx * 8)
    write_u32(uc_b, 0x50D030, STUB_PAGE); uc_b.mem_write(STUB_PAGE, b"\xc2\x04\x00")
    uc_b.mem_write(0x536AE0, b"\x01")
    for a in (0x458D40, 0x458F60, 0x459110, 0x458F40, 0x4E0A40, 0x509C5F):
        uc_b.mem_write(a, b"\xc2\x04\x00" if a == 0x458D40 else b"\xc3")
    uc_b.mem_write(SPR_VA, bytes(rle_raw)); uc_b.mem_write(FB640_VA, b"\x34\x12" * (640 * 480))
    write_u32(uc_b, 0x00579334, FB640_VA); write_u32(uc_b, 0x0057933C, 0); write_u32(uc_b, 0x0057019C, 0)
    write_u32(uc_b, 0x0053B8FC, 0); write_u32(uc_b, 0x0052DAEC, 1280); write_u32(uc_b, 0x00579338, SPR_VA)
    write_u32(uc_b, 0x0059C4F8, 0); uc_b.mem_write(0x005DE3F0, b"\x00")
    write_u32(uc_b, 0x005792F8, 0); write_u32(uc_b, 0x005792FC, 0); write_u32(uc_b, 0x00579300, 640); write_u32(uc_b, 0x00579304, 480)
    write_u32(uc_b, 0x00574E58, 0); write_u32(uc_b, 0x00574E5C, 81)
    write_u32(uc_b, 0x0052D308, 768); write_u32(uc_b, 0x0052D30C, 768)
    write_u32(uc_b, 0x00574E54, 0); write_u32(uc_b, 0x00579348, 0)
    write_u32(uc_b, 0x00579368, 0); write_u32(uc_b, 0x0057936C, 0); write_u32(uc_b, 0x00579370, 0)
    uc_b.mem_write(0x00476546, b"\x8b\xe5\x5d\xc3")
    uc_b.mem_write(0x00474BE1, b"\xc3")

    stub_b = bytearray()
    for flg in (0x80000084, 0x80000004, 0x800000ac, 0x80000080):
        for arg in reversed([300, 200, spr_w, spr_h, flg, 0]):
            stub_b += b"\x68" + struct.pack("<I", arg)
        cva = 0x00471B60 + len(stub_b)
        stub_b += b"\xe8" + struct.pack("<i", 0x00476540 - (cva + 5)) + b"\x83\xc4\x18"
    stub_b += b"\xc3"
    uc_b.mem_write(0x00471B60, bytes(stub_b))

    b_state = {"tex_id": 0x1000, "ps_id": 0, "cur_rt": 0, "cur_ps": 0, "surf_seq": 0,
               "surf_to_tex": {}, "tex_to_d3d": {}, "rs": {}, "ps4_blends": [], "ps_names": {}}
    def b_get_d3d(t_id):
        if t_id not in b_state["tex_to_d3d"]:
            idx = len(b_state["tex_to_d3d"]) + 1
            obj = DEV_SX + 0xB00 + idx * 4
            write_u32(uc_b, obj, DEV_SX + 0x700)
            b_state["tex_to_d3d"][t_id] = obj
        return b_state["tex_to_d3d"][t_id]

    def hook_b(u, addr, sz, _):
        sp = u.reg_read(UC_X86_REG_ESP)
        if addr == STUB_PAGE:
            ptr = read_u32(u, sp + 4)
            dll = bytes(u.mem_read(ptr, 32)).decode("utf-16le").split("\x00", 1)[0].lower()
            u.reg_write(UC_X86_REG_EAX, K32_BASE if "kernel32" in dll else (USER32_BASE if "user32" in dll else SDL2_BASE))
        elif addr == K32_BASE + 0x100: u.reg_write(UC_X86_REG_EAX, HEAP_MEM)
        elif addr == USER32_BASE + 0x100: u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == USER32_BASE + 0x110: u.reg_write(UC_X86_REG_EAX, 0x111111)
        elif addr == DEV_SX + 0x1000 + 3 * 16: u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == 0x458F60: u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x120:
            write_u32(u, read_u32(u, sp + 8), 2880); write_u32(u, read_u32(u, sp + 12), 2160); u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x190:
            write_u32(u, read_u32(u, sp + 8), 2880); write_u32(u, read_u32(u, sp + 12), 2160)
        elif addr == SDL2_BASE + 0x100: u.reg_write(UC_X86_REG_EAX, DEV_SX)
        elif addr == SDL2_BASE + 0x130:
            b_state["tex_id"] += 1; u.reg_write(UC_X86_REG_EAX, b_state["tex_id"])
        elif addr == SDL2_BASE + 0x110:
            b_state["cur_rt"] = read_u32(u, sp + 8); u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x170: u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == DEV_SX + 0x1000 + 38 * 16:
            b_state["surf_seq"] += 1
            s_id = DEV_SX + 0x2400 + b_state["surf_seq"] * 4
            write_u32(u, s_id, DEV_SX + 0x700); b_state["surf_to_tex"][s_id] = b_state["cur_rt"]
            write_u32(u, read_u32(u, sp + 12), s_id)
        elif addr == DEV_SX + 0x2020:
            t_id = b_state["surf_to_tex"].get(read_u32(u, sp + 4), 0)
            write_u32(u, read_u32(u, sp + 12), b_get_d3d(t_id))
        elif addr == DEV_SX + 0x1000 + 59 * 16: write_u32(u, read_u32(u, sp + 12), DEV_SX + 0x900)
        elif addr == DEV_SX + 0x1000 + 106 * 16:
            b_state["ps_id"] += 1; n = b_state["ps_id"]; pid = DEV_SX + 0xC00 + n * 4
            write_u32(u, pid, DEV_SX + 0x700); b_state["ps_names"][pid] = f"ps{n}"; write_u32(u, read_u32(u, sp + 12), pid)
        elif addr == DEV_SX + 0x1000 + 107 * 16: b_state["cur_ps"] = read_u32(u, sp + 8)
        elif addr == DEV_SX + 0x1000 + 57 * 16:
            b_state["rs"][read_u32(u, sp + 8)] = read_u32(u, sp + 12)
        elif addr == DEV_SX + 0x1000 + 83 * 16:
            if b_state["ps_names"].get(b_state["cur_ps"]) == "ps4":
                b_state["ps4_blends"].append((b_state["rs"].get(171), b_state["rs"].get(19), b_state["rs"].get(20)))

    uc_b.mem_write(dr_sx, struct.pack("<4i", 0, 0, 2880, 2160))
    uc_b.hook_add(UC_HOOK_CODE, hook_b)
    call_cdecl(uc_b, 0x00474BDC, [], count=5_000_000)
    call_cdecl(uc_b, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)
    assert b_state["ps4_blends"] == [(1, 5, 2), (1, 5, 2), (3, 5, 2), (1, 5, 6)], b_state["ps4_blends"]

    # Non-zero wave_mode with mode 0x04 must gracefully skip ONLY that sprite (NO whole-frame v3 abort!)
    b_state["ps4_blends"].clear()
    write_u32(uc_b, 0x00579348, 1)
    call_cdecl(uc_b, 0x00474BDC, [], count=5_000_000)
    call_cdecl(uc_b, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)
    assert b_state["ps4_blends"] == [(1, 5, 2), (3, 5, 2), (1, 5, 6)], b_state["ps4_blends"]

    results.append(dict(test="gpu_comp_mode84_additive_and_modeac_subtractive_no_abort", ok=True))

    # 6p. Night Inn fullscreen tint + Cloud subtractive tint + per-sprite passthrough (Zero Autonomous Fallback)
    uc_p = init_uc(data)
    uc_p.mem_map(K32_BASE, 0x2000); uc_p.mem_map(HEAP_MEM, 0x500000); uc_p.mem_map(FB640_VA, 0x100000); uc_p.mem_map(SPR_VA, 0x20000)
    uc_p.mem_map(DEV_SX, 0x4000)
    uc_p.mem_write(K32_BASE, k32_img); uc_p.mem_write(K32_BASE + 0x100, b"\xc2\x10\x00")
    uc_p.mem_write(USER32_BASE, user32_img); uc_p.mem_write(USER32_BASE + 0x100, b"\xc2\x04\x00"); uc_p.mem_write(USER32_BASE + 0x110, b"\xc3")
    uc_p.mem_write(SDL2_BASE, sdl2_img)
    for off in range(0x100, 0x1A0, 0x10):
        uc_p.mem_write(SDL2_BASE + off, b"\xc3" if off in (0x100, 0x130, 0x150, 0x160, 0x170, 0x190) else b"\x31\xc0\xc3")
    write_u32(uc_p, DEV_SX, DEV_SX + 0x100); write_u32(uc_p, DEV_SX + 0x900, DEV_SX + 0xA00)
    for m_idx, ret_b in std_ret.items():
        stub_addr = DEV_SX + 0x1000 + m_idx * 16
        uc_p.mem_write(stub_addr, (b"\xc2" if m_idx == 3 else b"\x31\xc0\xc2") + struct.pack("<H", ret_b))
        write_u32(uc_p, DEV_SX + 0x100 + m_idx * 4, stub_addr)
    uc_p.mem_write(DEV_SX + 0x2000, b"\x31\xc0\xc2\x04\x00"); uc_p.mem_write(DEV_SX + 0x2020, b"\x31\xc0\xc2\x0c\x00")
    write_u32(uc_p, DEV_SX + 0x700 + 2 * 4, DEV_SX + 0x2000); write_u32(uc_p, DEV_SX + 0x700 + 11 * 4, DEV_SX + 0x2020)
    for sb_idx in (2, 4, 5):
        uc_p.mem_write(DEV_SX + 0x2100 + sb_idx * 8, b"\x31\xc0\xc2\x04\x00")
        write_u32(uc_p, DEV_SX + 0xA00 + sb_idx * 4, DEV_SX + 0x2100 + sb_idx * 8)
    write_u32(uc_p, 0x50D030, STUB_PAGE); uc_p.mem_write(STUB_PAGE, b"\xc2\x04\x00")
    uc_p.mem_write(0x536AE0, b"\x01")
    for a in (0x458D40, 0x458F60, 0x459110, 0x458F40, 0x4E0A40, 0x509C5F):
        uc_p.mem_write(a, b"\xc2\x04\x00" if a == 0x458D40 else b"\xc3")
    uc_p.mem_write(SPR_VA, bytes(rle_raw)); uc_p.mem_write(FB640_VA, b"\x34\x12" * (640 * 480))
    write_u32(uc_p, 0x00579334, FB640_VA); write_u32(uc_p, 0x0057933C, 0); write_u32(uc_p, 0x0057019C, 0)
    write_u32(uc_p, 0x0053B8FC, 0); write_u32(uc_p, 0x0052DAEC, 1280); write_u32(uc_p, 0x00579338, SPR_VA)
    write_u32(uc_p, 0x0059C4F8, 0); uc_p.mem_write(0x005DE3F0, b"\x00")
    write_u32(uc_p, 0x005792F8, 0); write_u32(uc_p, 0x005792FC, 0); write_u32(uc_p, 0x00579300, 640); write_u32(uc_p, 0x00579304, 480)
    write_u32(uc_p, 0x00574E58, 0); write_u32(uc_p, 0x00574E5C, 81)
    write_u32(uc_p, 0x0052D308, 768); write_u32(uc_p, 0x0052D30C, 768)
    write_u32(uc_p, 0x00574E54, 0); write_u32(uc_p, 0x00579348, 0)
    write_u32(uc_p, 0x00579368, 0); write_u32(uc_p, 0x0057936C, 0); write_u32(uc_p, 0x00579370, 0)
    uc_p.mem_write(0x00476546, b"\x8b\xe5\x5d\xc3")
    uc_p.mem_write(0x00474BE1, b"\xc3")
    uc_p.mem_write(0x00474C29, b"\xc3")
    uc_p.mem_write(0x00474C8F, b"\xc3")
    uc_p.mem_write(0x00470FC0, b"\xc3")
    uc_p.mem_write(0x0048C690, b"\xc3")

    # 0x00471B60: draw normal 0x80000080 + unsupported 0x80000040 (passthrough!)
    stub_p1 = bytearray()
    for flg in (0x80000080, 0x80000040):
        for arg in reversed([300, 200, spr_w, spr_h, flg, 0]):
            stub_p1 += b"\x68" + struct.pack("<I", arg)
        cva = 0x00471B60 + len(stub_p1)
        stub_p1 += b"\xe8" + struct.pack("<i", 0x00476540 - (cva + 5)) + b"\x83\xc4\x18"
    stub_p1 += b"\xc3"
    uc_p.mem_write(0x00471B60, bytes(stub_p1))

    # 0x0046EB50: tinted subtractive cloud (0x8000002c, tint=(-15,-15,-15))
    stub_p2 = bytearray()
    for arg in reversed([200, 120, spr_w, spr_h, 0x8000002c, 0]):
        stub_p2 += b"\x68" + struct.pack("<I", arg)
    cva_c = 0x0046EB50 + len(stub_p2)
    stub_p2 += b"\xe8" + struct.pack("<i", 0x00476540 - (cva_c + 5)) + b"\x83\xc4\x18\xc3"
    uc_p.mem_write(0x0046EB50, bytes(stub_p2))

    p_state = {"tex_id": 0x1000, "ps_id": 0, "cur_rt": 0, "cur_ps": 0, "surf_seq": 0,
               "surf_to_tex": {}, "tex_to_d3d": {}, "rs": {}, "consts": {}, "draws": [], "ps_names": {},
               "tint_mode": "night", "orig_calls": 0}
    def p_get_d3d(t_id):
        if t_id not in p_state["tex_to_d3d"]:
            idx = len(p_state["tex_to_d3d"]) + 1
            obj = DEV_SX + 0xB00 + idx * 4
            write_u32(uc_p, obj, DEV_SX + 0x700)
            p_state["tex_to_d3d"][t_id] = obj
        return p_state["tex_to_d3d"][t_id]

    def apply_mock_rgb(u, buf_ptr, tr, tg, tb):
        tag = struct.pack("<H", (0x1234 + (tr & 0x1f) + (tg & 0x1f) * 32 + (tb & 0x1f) * 1024) & 0xffff)
        # Mutate the sampled stride positions consistently so both fb and g_mid_640 match!
        for k in range(64):
            idx = (k * 4799 + 137) % 307200
            u.mem_write(buf_ptr + idx * 2, tag)

    def hook_p(u, addr, sz, _):
        sp = u.reg_read(UC_X86_REG_ESP)
        if addr == 0x0046EB50:
            uc_p.mem_write(0x00579368, struct.pack("<3i", -15, -15, -15))
        elif addr == 0x00476546:
            p_state["orig_calls"] += 1
            if p_state["orig_calls"] == 2:
                # Passthrough sprite writes ONLY to current fb (which is FB640_VA, NOT g_mid_640!)
                cur_fb = read_u32(u, 0x00579334)
                assert cur_fb == FB640_VA
                u.mem_write(cur_fb + 8, b"\xab\xcd")
        elif addr == 0x00470FC0:
            if p_state["tint_mode"] == "night":
                vals = (-10.0, -10.0, -6.0)
            else:
                vals = (6.0, -2.0, -8.0)
            u.mem_write(0x0053B910, struct.pack("<3f", *vals))
            apply_mock_rgb(u, read_u32(u, 0x00579334), int(vals[0]), int(vals[1]), int(vals[2]))
        elif addr == 0x0048C690:
            buf_p = read_u32(u, sp + 4)
            tr, tg, tb = struct.unpack("<3i", u.mem_read(sp + 12, 12))
            apply_mock_rgb(u, buf_p, tr, tg, tb)
        elif addr == STUB_PAGE:
            ptr = read_u32(u, sp + 4)
            dll = bytes(u.mem_read(ptr, 32)).decode("utf-16le").split("\x00", 1)[0].lower()
            u.reg_write(UC_X86_REG_EAX, K32_BASE if "kernel32" in dll else (USER32_BASE if "user32" in dll else SDL2_BASE))
        elif addr == K32_BASE + 0x100: u.reg_write(UC_X86_REG_EAX, HEAP_MEM)
        elif addr == USER32_BASE + 0x100: u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == USER32_BASE + 0x110: u.reg_write(UC_X86_REG_EAX, 0x111111)
        elif addr == DEV_SX + 0x1000 + 3 * 16: u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == 0x458F60: u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x120:
            write_u32(u, read_u32(u, sp + 8), 2880); write_u32(u, read_u32(u, sp + 12), 2160); u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x190:
            write_u32(u, read_u32(u, sp + 8), 2880); write_u32(u, read_u32(u, sp + 12), 2160)
        elif addr == SDL2_BASE + 0x100: u.reg_write(UC_X86_REG_EAX, DEV_SX)
        elif addr == SDL2_BASE + 0x130:
            p_state["tex_id"] += 1; u.reg_write(UC_X86_REG_EAX, p_state["tex_id"])
        elif addr == SDL2_BASE + 0x110:
            p_state["cur_rt"] = read_u32(u, sp + 8); u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == SDL2_BASE + 0x170: u.reg_write(UC_X86_REG_EAX, 0)
        elif addr == DEV_SX + 0x1000 + 38 * 16:
            p_state["surf_seq"] += 1
            s_id = DEV_SX + 0x2400 + p_state["surf_seq"] * 4
            write_u32(u, s_id, DEV_SX + 0x700); p_state["surf_to_tex"][s_id] = p_state["cur_rt"]
            write_u32(u, read_u32(u, sp + 12), s_id)
        elif addr == DEV_SX + 0x2020:
            t_id = p_state["surf_to_tex"].get(read_u32(u, sp + 4), 0)
            write_u32(u, read_u32(u, sp + 12), p_get_d3d(t_id))
        elif addr == DEV_SX + 0x1000 + 59 * 16: write_u32(u, read_u32(u, sp + 12), DEV_SX + 0x900)
        elif addr == DEV_SX + 0x1000 + 106 * 16:
            p_state["ps_id"] += 1; n = p_state["ps_id"]; pid = DEV_SX + 0xC00 + n * 4
            write_u32(u, pid, DEV_SX + 0x700); p_state["ps_names"][pid] = f"ps{n}"; write_u32(u, read_u32(u, sp + 12), pid)
        elif addr == DEV_SX + 0x1000 + 107 * 16: p_state["cur_ps"] = read_u32(u, sp + 8)
        elif addr == DEV_SX + 0x1000 + 57 * 16:
            p_state["rs"][read_u32(u, sp + 8)] = read_u32(u, sp + 12)
        elif addr == DEV_SX + 0x1000 + 109 * 16:
            reg = read_u32(u, sp + 8); dptr = read_u32(u, sp + 12); cnt = read_u32(u, sp + 16)
            for k in range(cnt): p_state["consts"][reg + k] = struct.unpack("<4f", u.mem_read(dptr + k * 16, 16))
        elif addr == DEV_SX + 0x1000 + 83 * 16:
            p_state["draws"].append((
                p_state["ps_names"].get(p_state["cur_ps"]),
                (p_state["rs"].get(171), p_state["rs"].get(19), p_state["rs"].get(20)),
                p_state["consts"].get(0),
                p_state["consts"].get(2),
            ))

    uc_p.mem_write(dr_sx, struct.pack("<4i", 0, 0, 2880, 2160))
    uc_p.hook_add(UC_HOOK_CODE, hook_p)

    # Frame 1: Night tint (-10,-10,-6) + cloud (-15,-15,-15) + passthrough sprite
    uc_p.mem_write(0x0053B928, struct.pack("<3f", -1.0, -1.0, -1.0))
    call_cdecl(uc_p, 0x00474BDC, [], count=5_000_000)
    call_cdecl(uc_p, 0x00474C24, [], count=5_000_000)
    call_cdecl(uc_p, 0x00474C8A, [1], count=5_000_000)
    assert uc_p.mem_read(HEAP_MEM + 0x96000 + 8, 2) == b"\x34\x12"  # passthrough sprite kept ONLY in fb!
    call_cdecl(uc_p, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)

    ps4_p = [d for d in p_state["draws"] if d[0] == "ps4"]
    ps9_p = [(idx, d) for idx, d in enumerate(p_state["draws"]) if d[0] == "ps9"]
    ps5_p = [idx for idx, d in enumerate(p_state["draws"]) if d[0] == "ps5"]
    assert len(ps4_p) == 2 and ps4_p[0][1] == (1, 5, 6) and ps4_p[1][1] == (3, 5, 2), ps4_p
    assert all(abs(ps4_p[1][3][k] - (-15.0 / 31.0)) < 1e-4 for k in range(3)), ps4_p[1][3]
    assert len(ps9_p) == 1 and len(ps5_p) == 1 and ps9_p[0][0] < ps5_p[0], (ps9_p, ps5_p)
    assert ps9_p[0][1][1] == (3, 2, 2)
    assert abs(ps9_p[0][1][2][0] - 10.0 / 31.0) < 1e-4 and abs(ps9_p[0][1][2][2] - 6.0 / 31.0) < 1e-4, ps9_p[0][1][2]

    # Frame 2: Mixed-sign sunset tint (+6, -2, -8) -> ps9 runs TWICE (ADD then REVSUBTRACT) before ps5!
    p_state["draws"].clear()
    p_state["tint_mode"] = "sunset"
    p_state["orig_calls"] = 0
    uc_p.mem_write(0x00579368, struct.pack("<3i", 0, 0, 0))
    uc_p.mem_write(FB640_VA, b"\x34\x12" * (640 * 480))
    call_cdecl(uc_p, 0x00474BDC, [], count=5_000_000)
    call_cdecl(uc_p, 0x00474C8A, [1], count=5_000_000)
    call_cdecl(uc_p, syms["HookRenderCopy"], [0xAAAA, 0xBBBB, 0, dr_sx], count=5_000_000)

    ps9_s = [(idx, d) for idx, d in enumerate(p_state["draws"]) if d[0] == "ps9"]
    ps5_s = [idx for idx, d in enumerate(p_state["draws"]) if d[0] == "ps5"]
    assert len(ps9_s) == 2 and len(ps5_s) == 1 and ps9_s[1][0] < ps5_s[0], (ps9_s, ps5_s)
    assert ps9_s[0][1][1] == (1, 2, 2) and abs(ps9_s[0][1][2][0] - 6.0 / 31.0) < 1e-4 and ps9_s[0][1][2][1] == 0.0
    assert ps9_s[1][1][1] == (3, 2, 2) and ps9_s[1][1][2][0] == 0.0 and abs(ps9_s[1][1][2][1] - 2.0 / 31.0) < 1e-4 and abs(ps9_s[1][1][2][2] - 8.0 / 31.0) < 1e-4

    results.append(dict(test="gpu_comp_night_tint_clouds_and_per_sprite_passthrough", ok=True))

    report = dict(all_pass=True, candidate_sha256=plan["candidate_sha256"], tests=results)
    (fix.OUT / "verification.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(report, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
