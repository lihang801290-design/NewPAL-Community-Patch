# -*- coding: utf-8 -*-
"""Build true-HD (1280x960) water Lotus Pond assets from user-delivered art.

Inputs (read-only):
  - 地图开发/生图工作区_待交付/交付区/荷花池_v1.png (water + center Guanyin + 6 Asura statues)
  - 地图开发/生图工作区_待交付/交付区/荷花池_v1_去观音像.png (water + 7 empty platforms)
  - 候选版本/map-nameplates-v1/lotus-atlas.json (ports 1..15 & 15 jump links)
  - 候选版本/map-runtime-v2-hd-preview/lotus_statues_hd.json (canonical 6 statue anchors)

Outputs (into target_res_dir + metadata JSON):
  - np_m2_hd_r_lotus.png (water base + baked center Guanyin + 15 port badges, even-aligned HD bbox)
  - np_m2_hd_st_lotus_0.png .. np_m2_hd_st_lotus_5.png (6 diff-extracted dynamic Asura statues)
  - np_m2_hd_l_lotus_00.png .. np_m2_hd_l_lotus_14.png (15 dashed jump links with warm-paper halo)
  - lotus_water_meta.json (exact fog/hd/statue/link rects for np_maps_v2.bin)
"""
from __future__ import annotations

import json
import math
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

WORK = Path(__file__).resolve().parent.parent
DELIV = WORK / "地图开发/生图工作区_待交付/交付区"
CAND = WORK / "候选版本"
SRC_NP = CAND / "map-nameplates-v1"
HD_PREV = CAND / "map-runtime-v2-hd-preview"

HD_W, HD_H = 1280, 960
COLORS_LOTUS = ["#74502e", "#416d78", "#69713c", "#96554a"]

if str(WORK / "脚本") not in sys.path:
    sys.path.insert(0, str(WORK / "脚本"))
import preview_map_visual_v4 as v4  # noqa: E402


def save_tight_even(im: Image.Image, out_path: Path, alpha_thr: int = 2) -> dict:
    """Tight-crop an HD 1280x960 RGBA layer to an even-aligned bbox so 1x fog == 2x HD exactly."""
    arr = np.asarray(im)
    ys, xs = np.where(arr[:, :, 3] >= alpha_thr)
    if len(xs) == 0:
        raise ValueError(f"Empty image for {out_path.name}")
    x0 = (int(xs.min()) // 2) * 2
    y0 = (int(ys.min()) // 2) * 2
    x1 = min(HD_W, ((int(xs.max()) + 2) // 2) * 2)
    y1 = min(HD_H, ((int(ys.max()) + 2) // 2) * 2)
    crop = im.crop((x0, y0, x1, y1))
    out_path.parent.mkdir(parents=True, exist_ok=True)
    crop.save(out_path, optimize=True)
    return {
        "file": out_path.name,
        "hd": [x0, y0, x1 - x0, y1 - y0],
        "fog": [x0 // 2, y0 // 2, (x1 - x0) // 2, (y1 - y0) // 2],
        "bytes": out_path.stat().st_size,
    }


def save_tight_hd(im: Image.Image, out_path: Path, alpha_thr: int = 2) -> dict:
    arr = np.asarray(im)
    ys, xs = np.where(arr[:, :, 3] >= alpha_thr)
    if len(xs) == 0:
        raise ValueError(f"Empty image for {out_path.name}")
    x0, y0 = int(xs.min()), int(ys.min())
    x1, y1 = int(xs.max()) + 1, int(ys.max()) + 1
    crop = im.crop((x0, y0, x1, y1))
    out_path.parent.mkdir(parents=True, exist_ok=True)
    crop.save(out_path, optimize=True)
    return {
        "file": out_path.name,
        "x": x0,
        "y": y0,
        "w": x1 - x0,
        "h": y1 - y0,
        "bytes": out_path.stat().st_size,
    }


def build_lotus_water_assets(out_res: Path, meta_out: Path | None = None) -> dict:
    out_res.mkdir(parents=True, exist_ok=True)

    new_no = Image.open(DELIV / "荷花池_v1_去观音像.png").convert("RGBA")
    new_with = Image.open(DELIV / "荷花池_v1.png").convert("RGBA").resize(new_no.size, Image.Resampling.LANCZOS)
    W0, H0 = new_no.size  # 1881 x 1254

    a_with = np.asarray(new_with, dtype=np.float32)
    a_no = np.asarray(new_no, dtype=np.float32)
    opaque_mask = (a_with[:, :, 3] > 128) & (a_no[:, :, 3] > 128)
    diff = np.abs(a_with[:, :, :3] - a_no[:, :, :3]).max(axis=2) * opaque_mask

    m_im = (
        Image.fromarray(((diff > 32).astype(np.uint8) * 255), "L")
        .filter(ImageFilter.MaxFilter(9))
        .filter(ImageFilter.MinFilter(5))
    )
    m_s = np.asarray(m_im.resize((W0 // 4, H0 // 4), Image.Resampling.NEAREST)) > 128
    Hs, Ws = m_s.shape
    vis = np.zeros((Hs, Ws), dtype=bool)
    boxes = []
    for y in range(Hs):
        for x in range(Ws):
            if m_s[y, x] and not vis[y, x]:
                q = [(y, x)]
                vis[y, x] = True
                xs, ys = [], []
                while q:
                    cy, cx = q.pop()
                    xs.append(cx)
                    ys.append(cy)
                    for dy, dx in ((-1, 0), (1, 0), (0, -1), (0, 1)):
                        ny, nx = cy + dy, cx + dx
                        if 0 <= ny < Hs and 0 <= nx < Ws and m_s[ny, nx] and not vis[ny, nx]:
                            vis[ny, nx] = True
                            q.append((ny, nx))
                if len(xs) >= 12:
                    boxes.append((min(xs) * 4, min(ys) * 4, (max(xs) + 1) * 4, (max(ys) + 1) * 4, len(xs) * 16))
    boxes.sort(key=lambda b: b[4], reverse=True)

    outer_blobs = []
    center_blob = None
    for b in boxes[:7]:
        cx, cy = (b[0] + b[2]) / 2.0, (b[1] + b[3]) / 2.0
        if 550 < cx < 780 and 580 < cy < 820:
            center_blob = b
        else:
            outer_blobs.append(b)
    assert center_blob is not None and len(outer_blobs) == 6, (center_blob, len(outer_blobs))

    statues_old = json.loads((HD_PREV / "lotus_statues_hd.json").read_text(encoding="utf-8"))
    pairs = []
    for st in statues_old:
        ox = st["x"] + st["w"] / 2.0
        oy = st["y"] + st["h"] / 2.0
        est_nx = (ox - 36.0) / 1052.0 * W0
        est_ny = (oy - 174.0) / 698.0 * H0
        best_b = min(outer_blobs, key=lambda b: math.hypot((b[0] + b[2]) / 2.0 - est_nx, (b[1] + b[3]) / 2.0 - est_ny))
        nx, ny = (best_b[0] + best_b[2]) / 2.0, (best_b[1] + best_b[3]) / 2.0
        pairs.append((st, nx, ny, ox, oy, best_b))

    nxs = np.array([p[1] for p in pairs])
    nys = np.array([p[2] for p in pairs])
    oxs = np.array([p[3] for p in pairs])
    oys = np.array([p[4] for p in pairs])
    ax, tx = np.polyfit(nxs, oxs, 1)
    ay, ty = np.polyfit(nys, oys, 1)
    fit_w = round(ax * W0)
    fit_h = round(ay * H0)
    fit_x = round(tx)
    fit_y = round(ty)

    # 1. Bake ONLY the unbreakable center Guanyin statue onto the empty-platform water base
    base_full = new_no.copy()
    cx0, cy0, cx1, cy1, _ = center_blob
    pad = 14
    rx0, ry0, rx1, ry1 = max(0, cx0 - pad), max(0, cy0 - pad), min(W0, cx1 + pad), min(H0, cy1 + pad)
    sub_diff = diff[ry0:ry1, rx0:rx1]
    sub_mask = np.clip((sub_diff - 12.0) / 24.0, 0.0, 1.0)
    sub_mask_im = (
        Image.fromarray((sub_mask * 255).astype(np.uint8), "L")
        .filter(ImageFilter.MaxFilter(5))
        .filter(ImageFilter.GaussianBlur(2.0))
    )
    patch_with = new_with.crop((rx0, ry0, rx1, ry1)).copy()
    patch_with.putalpha(sub_mask_im)
    base_full.alpha_composite(patch_with, (rx0, ry0))

    placed_base = Image.new("RGBA", (HD_W, HD_H), (0, 0, 0, 0))
    placed_base.alpha_composite(base_full.resize((fit_w, fit_h), Image.Resampling.LANCZOS), (fit_x, fit_y))

    # Gently fade any faint water mist under the bottom caption box (479..802, 823..874)
    # because map_runtime_v2 draws page caption (Layer 1) before terrain (Layer 2).
    arr_b = np.asarray(placed_base, dtype=np.float32).copy()
    yy, xx = np.mgrid[0:HD_H, 0:HD_W]
    # Smooth rectangular distance from caption text rect [472..810, 818..880]
    dx = np.maximum(0.0, np.maximum(472.0 - xx, xx - 810.0))
    dy = np.maximum(0.0, np.maximum(818.0 - yy, yy - 880.0))
    dist = np.hypot(dx, dy)
    cap_keep = np.clip(dist / 26.0, 0.0, 1.0)
    arr_b[:, :, 3] *= cap_keep
    placed_base = Image.fromarray(np.clip(arr_b, 0, 255).astype(np.uint8), "RGBA")

    # 2. Bake all 15 port badges (1..15, including bottom-left 14 and top-right 15) at 4x -> 2x
    lotus_atlas = json.loads((SRC_NP / "lotus-atlas.json").read_text(encoding="utf-8"))
    S = 4
    hi_badges = Image.new("RGBA", (2560, 1920), (0, 0, 0, 0))
    dl = ImageDraw.Draw(hi_badges)
    f_num = ImageFont.truetype("C:/Windows/Fonts/timesbd.ttf", 11 * S)
    for key, p in lotus_atlas["rows"][0]["ports"].items():
        n = int(str(key).split(":")[-1])
        x, y = p["page"]
        col = COLORS_LOTUS[(n - 1) % 4] if n <= 13 else "#593c25"
        dl.rounded_rectangle(
            ((x - 6) * S, (y - 6) * S, (x + 6) * S, (y + 6) * S),
            radius=2 * S,
            fill="#f4e5c4",
            outline=col,
            width=S,
        )
        dl.text((x * S, y * S), str(n), font=f_num, fill=col, anchor="mm")
    badges_hd = hi_badges.resize((HD_W, HD_H), Image.Resampling.LANCZOS)
    placed_base.alpha_composite(badges_hd)

    terrain_meta = save_tight_even(placed_base, out_res / "np_m2_hd_r_lotus.png")

    # 3. Extract 6 dynamic smashable Asura statues in exact aligned 1280x960 space
    statues_meta = []
    for st, nx, ny, ox, oy, b in pairs:
        bx0, by0, bx1, by1, _ = b
        spad = 10
        rx0, ry0, rx1, ry1 = max(0, bx0 - spad), max(0, by0 - spad), min(W0, bx1 + spad), min(H0, by1 + spad)
        sub_diff = diff[ry0:ry1, rx0:rx1]
        sub_mask = np.clip((sub_diff - 12.0) / 22.0, 0.0, 1.0)
        sub_mask_im = (
            Image.fromarray((sub_mask * 255).astype(np.uint8), "L")
            .filter(ImageFilter.MaxFilter(3))
            .filter(ImageFilter.GaussianBlur(1.5))
        )
        pw_im = new_with.crop((rx0, ry0, rx1, ry1)).copy()
        pw_im.putalpha(sub_mask_im)

        sx0 = round(fit_x + rx0 * fit_w / W0)
        sy0 = round(fit_y + ry0 * fit_h / H0)
        sx1 = round(fit_x + rx1 * fit_w / W0)
        sy1 = round(fit_y + ry1 * fit_h / H0)
        sp_img = pw_im.resize((max(1, sx1 - sx0), max(1, sy1 - sy0)), Image.Resampling.LANCZOS)

        full_st = Image.new("RGBA", (HD_W, HD_H), (0, 0, 0, 0))
        full_st.alpha_composite(sp_img, (sx0, sy0))
        sm = save_tight_hd(full_st, out_res / st["file"])
        sm["index"] = st["index"]
        sm["actor_id"] = st["actor_id"]
        sm["world"] = st["world"]
        sm["page640"] = st["page640"]
        assert 30 <= sm["w"] <= 85 and 50 <= sm["h"] <= 115, f"Unexpected statue bbox: {sm}"
        statues_meta.append(sm)

    # 4. Regenerate ALL 15 dashed jump links with thin warm-parchment halo for crisp water contrast
    graph, lanes = v4.lane_graph(lotus_atlas["links"])
    offsets = [0, 1.2, -1.2, 2.4, -2.4, 3, -3, 3.6]
    links_meta = []
    for i, link in enumerate(lotus_atlas["links"]):
        n = link["number"]
        pts = np.array(link["points"], dtype=float)
        normals = []
        for a, b in zip(pts, pts[1:]):
            vec = b - a
            ln = np.linalg.norm(vec)
            normals.append(np.array([-vec[1], vec[0]]) / (ln or 1.0))
        off = offsets[lanes[n]]
        vnorm = [normals[0]]
        for j in range(1, len(pts) - 1):
            vec = normals[j - 1] + normals[j]
            vnorm.append(vec / (np.linalg.norm(vec) or 1.0))
        vnorm.append(normals[-1])
        lengths = [float(np.linalg.norm(b - a)) for a, b in zip(pts, pts[1:])]
        tot = sum(lengths)
        dcur = 0.0
        moved = []
        for j, (a, b) in enumerate(zip(pts, pts[1:])):
            ln = lengths[j]
            if not ln:
                continue
            for s in sorted(set([0, min(8, ln / 3), max(ln - 8, ln * 2 / 3), ln])):
                tt = s / ln
                vec = (1 - tt) * vnorm[j] + tt * vnorm[j + 1]
                vec /= np.linalg.norm(vec) or 1.0
                ramp = max(0.0, min(1.0, (dcur + s) / 8.0, (tot - dcur - s) / 8.0))
                moved.append(a + (b - a) * tt + off * vec * ramp)
            dcur += ln
        moved = np.array(moved)
        moved[0] = pts[0]
        moved[-1] = pts[-1]

        hi = Image.new("RGBA", (2560, 1920), (0, 0, 0, 0))
        dh = ImageDraw.Draw(hi)
        dash, gap = [(4, 3), (7, 3), (2, 3)][((n - 1) // 4) % 3]
        col = COLORS_LOTUS[(n - 1) % 4]

        # Pass 1: thin warm-paper halo
        phase = 0.0
        for a, b in zip(moved, moved[1:]):
            ln = float(np.linalg.norm(b - a))
            for s in np.arange(0, ln, 0.2):
                if (phase + s) % (dash + gap) < dash:
                    x, y = (a + (b - a) * (s / ln)) * S
                    dh.ellipse((x - 3.0, y - 3.0, x + 3.0, y + 3.0), fill=(244, 229, 196, 175))
            phase += ln
        # Pass 2: crisp colored dash core
        phase = 0.0
        for a, b in zip(moved, moved[1:]):
            ln = float(np.linalg.norm(b - a))
            for s in np.arange(0, ln, 0.2):
                if (phase + s) % (dash + gap) < dash:
                    x, y = (a + (b - a) * (s / ln)) * S
                    dh.ellipse((x - 1.9, y - 1.9, x + 1.9, y + 1.9), fill=col)
            phase += ln

        al = hi.getchannel("A")
        ad = ImageDraw.Draw(al)
        for port in lotus_atlas["rows"][0]["ports"].values():
            px, py = port["page"]
            ad.rectangle(((px - 7) * S, (py - 7) * S, (px + 7) * S, (py + 7) * S), fill=0)
        hi.putalpha(al)
        lm = save_tight_hd(hi.resize((HD_W, HD_H), Image.Resampling.LANCZOS), out_res / f"np_m2_hd_l_lotus_{i:02d}.png")
        lm["index"] = i
        links_meta.append(lm)

    meta = {
        "fit": {"x": fit_x, "y": fit_y, "w": fit_w, "h": fit_h},
        "terrain": terrain_meta,
        "statues": statues_meta,
        "links": links_meta,
    }
    if meta_out is not None:
        meta_out.parent.mkdir(parents=True, exist_ok=True)
        meta_out.write_text(json.dumps(meta, ensure_ascii=False, indent=2), encoding="utf-8")
    return meta


if __name__ == "__main__":
    out_dir = CAND / "lotus-water-hd-v1"
    meta = build_lotus_water_assets(out_dir / "Resource", out_dir / "lotus_water_meta.json")
    print("Built lotus water HD assets:", json.dumps(meta["terrain"], ensure_ascii=False))
    for st in meta["statues"]:
        print(f"  statue {st['index']} (actor {st['actor_id']}): pos=({st['x']},{st['y']}) size=({st['w']}x{st['h']}) bytes={st['bytes']}")
    print(f"  links: {len(meta['links'])} regenerated with warm halo")
