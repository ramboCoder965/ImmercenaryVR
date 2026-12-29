#!/usr/bin/env python3
"""Batch multi-view 3D reconstruction for all 19 Immercenary characters (0..18)
using Hunyuan3D-2mv on local CUDA GPU.

Requires user's own extracted retail disc in build/disc-eu/ (no copyrighted assets in git).
Outputs raw upright GLBs in build/models/raw/ and 8-view turntable PNGs in build/models/views/.
"""

import argparse
import os
import sys
import time
from pathlib import Path

import numpy as np
import torch
import trimesh
from PIL import Image, ImageFilter

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))
sys.path.insert(0, str(REPO_ROOT / "build" / "proto3d" / "Hunyuan3D-2"))

import cel
from hy3dgen.shapegen import Hunyuan3DDiTFlowMatchingPipeline

CHAR_NAMES = [
    "Goner", "Picasso", "Tork", "Kilroy", "Venus", "David",
    "Medusa", "Tesla", "Balkan", "Silva", "Fly", "Riberto",
    "Chameleon", "Chance", "Loki", "Raven",
    "PerfectMale", "PerfectFemale", "PerfectRobot",
]


def resolve_ci(base: Path, rel: str) -> Path | None:
    cur = base
    for part in rel.split("/"):
        if not cur.is_dir():
            return None
        target = part.lower()
        found = None
        for child in cur.iterdir():
            if child.name.lower() == target:
                found = child
                break
        if found is None:
            return None
        cur = found
    return cur if cur.is_file() else None


def char_sprite_candidates(cid: int) -> list[str]:
    """Return preferred sprite .anim paths (stand first, then run)."""
    n = CHAR_NAMES[cid]
    if cid <= 5:
        return [f"Perfect/Characters/{n}.3.anim", f"Perfect/Characters/{n}.2.anim", f"Perfect/Characters/{n}.1.anim"]
    if cid == 6:
        return ["Perfect/Medusa/Medusa.Run.anim", "Perfect/Characters/Medusa.1.anim"]
    if cid == 11:
        return ["Perfect/Riberto/Riberto.Run.anim"]
    if cid == 14:
        return ["Perfect/Loki/Loki.Run.anim"]
    if cid in (7, 8, 9, 10, 13):
        return [f"Perfect/{n}/{n}.stand.anim", f"Perfect/{n}/{n}.Run.anim"]
    if cid == 12:
        return ["Perfect/Chameleon/chameleon.Stand.anim", "Perfect/Chameleon/chameleon.run.anim"]
    if cid == 15:
        return ["Perfect/Loki/Raven.stand.anim", "Perfect/Loki/Raven.Run.anim"]
    if cid == 16:
        return ["Perfect/PerfectOne/Male/pmale.stand.anim", "Perfect/PerfectOne/Male/pmale.Run.anim"]
    if cid == 17:
        return ["Perfect/PerfectOne/Female/pfemale.stand.anim", "Perfect/PerfectOne/Female/pfemale.Run.anim"]
    if cid == 18:
        return ["Perfect/PerfectOne/Robot/probot.stand.anim", "Perfect/PerfectOne/Robot/probot.Run.anim"]
    return []


def extract_8_views(disc_root: Path, cid: int, tmp_dir: Path) -> list[Image.Image]:
    """Decode best available turnaround views for character cid into 8 RGBA images (0..315 deg)."""
    chosen_path = None
    for rel in char_sprite_candidates(cid):
        p = resolve_ci(disc_root, rel)
        if p is not None:
            chosen_path = p
            break
    if chosen_path is None:
        raise FileNotFoundError(f"No sprite .anim found for cid={cid} ({CHAR_NAMES[cid]})")

    dump_dir = tmp_dir / f"cid_{cid:02d}"
    dump_dir.mkdir(parents=True, exist_ok=True)
    for old in dump_dir.glob("*.png"):
        old.unlink()
    cel.convert(str(chosen_path), str(dump_dir))
    pngs = sorted(dump_dir.glob("*.png"))
    imgs = [Image.open(p).convert("RGBA") for p in pngs]
    n = len(imgs)
    print(f"  [{cid:02d} {CHAR_NAMES[cid]}] decoded {n} frames from {chosen_path.name} (f0={imgs[0].size})")

    # Map frame array to 8 views (0, 45, 90, 135, 180, 225, 270, 315 deg)
    if n == 5:
        v = [imgs[0], imgs[1], imgs[2], imgs[3], imgs[4]]
        views = [
            v[0], v[1], v[2], v[3], v[4],
            v[3].transpose(Image.FLIP_LEFT_RIGHT),
            v[2].transpose(Image.FLIP_LEFT_RIGHT),
            v[1].transpose(Image.FLIP_LEFT_RIGHT),
        ]
    elif n == 40:
        # 5 mirrored views x 8 run frames -> pick frame 0 of each view
        v = [imgs[i * 8] for i in range(5)]
        views = [
            v[0], v[1], v[2], v[3], v[4],
            v[3].transpose(Image.FLIP_LEFT_RIGHT),
            v[2].transpose(Image.FLIP_LEFT_RIGHT),
            v[1].transpose(Image.FLIP_LEFT_RIGHT),
        ]
    elif n == 8:
        views = imgs[:8]
    elif n >= 64:
        views = [imgs[i * 8] for i in range(8)]
    elif n >= 8:
        step = max(1, n // 8)
        views = [imgs[(i * step) % n] for i in range(8)]
    else:
        views = [imgs[i % n] for i in range(8)]
    return views


def prep_mv_input(im: Image.Image, size: int = 512) -> Image.Image:
    bbox = im.getbbox()
    if bbox:
        im = im.crop(bbox)
    inner = int(size * 0.84)
    scale = min(inner / max(1, im.width), inner / max(1, im.height))
    nw = max(1, int(round(im.width * scale)))
    nh = max(1, int(round(im.height * scale)))
    im = im.resize((nw, nh), Image.Resampling.LANCZOS)
    rgb = im.convert("RGB").filter(ImageFilter.UnsharpMask(radius=1.0, percent=75, threshold=2))
    alpha = im.getchannel("A")
    im = Image.merge("RGBA", (*rgb.split(), alpha))
    canvas = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    canvas.paste(im, ((size - nw) // 2, (size - nh) // 2), im)
    return canvas


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--only", type=str, default="", help="Comma-separated character IDs (e.g. 0,1,2)")
    parser.add_argument("--skip-existing", action="store_true")
    parser.add_argument("--steps", type=int, default=8)
    parser.add_argument("--octree", type=int, default=256)
    args = parser.parse_args()

    disc_root = REPO_ROOT / "build" / "disc-eu"
    models_root = REPO_ROOT / "build" / "models"
    raw_dir = models_root / "raw"
    views_dir = models_root / "views"
    tmp_dir = models_root / "tmp_sprites"
    raw_dir.mkdir(parents=True, exist_ok=True)
    views_dir.mkdir(parents=True, exist_ok=True)
    tmp_dir.mkdir(parents=True, exist_ok=True)

    cids = list(range(19))
    if args.only:
        cids = [int(x.strip()) for x in args.only.split(",") if x.strip()]

    print("Loading Hunyuan3D-2mv-turbo on CUDA...")
    t0 = time.time()
    pipe = Hunyuan3DDiTFlowMatchingPipeline.from_pretrained(
        "tencent/Hunyuan3D-2mv",
        subfolder="hunyuan3d-dit-v2-mv-turbo",
        variant="fp16",
    )
    pipe.enable_flashvdm()
    print(f"Pipeline ready in {time.time() - t0:.1f}s.")

    for cid in cids:
        name = CHAR_NAMES[cid]
        out_raw = raw_dir / f"char_{cid:02d}_{name}_raw.glb"
        cview_dir = views_dir / f"char_{cid:02d}"
        cview_dir.mkdir(parents=True, exist_ok=True)

        views = extract_8_views(disc_root, cid, tmp_dir)
        for vi, vim in enumerate(views):
            vim.save(cview_dir / f"view_{vi}.png")

        if args.skip_existing and out_raw.exists() and out_raw.stat().st_size > 10000:
            print(f"  [{cid:02d} {name}] skipping existing {out_raw.name}")
            continue

        # Multi-view inputs: front (view 0), left (view 6 = right-facing side), back (view 4)
        mv_images = {
            "front": prep_mv_input(views[0], 512),
            "left": prep_mv_input(views[6], 512),
            "back": prep_mv_input(views[4], 512),
        }

        t1 = time.time()
        mesh = pipe(
            image=mv_images,
            num_inference_steps=args.steps,
            octree_resolution=args.octree,
            num_chunks=20000,
            generator=torch.manual_seed(100 + cid),
            output_type="trimesh",
        )[0]
        dt = time.time() - t1

        # Normalize upright Y-up (glTF), facing +Z, feet at Y=0, height = 1.85 m
        ext = mesh.bounds[1] - mesh.bounds[0]
        if ext[2] > ext[1] * 1.2:
            mesh.apply_transform(trimesh.transformations.rotation_matrix(-np.pi / 2.0, [1, 0, 0]))
            ext = mesh.bounds[1] - mesh.bounds[0]
        if ext[2] > ext[0] * 1.15:
            mesh.apply_transform(trimesh.transformations.rotation_matrix(np.pi / 2.0, [0, 1, 0]))
            ext = mesh.bounds[1] - mesh.bounds[0]

        scale = 1.85 / max(1e-6, ext[1])
        mesh.apply_scale(scale)
        bmin, bmax = mesh.bounds
        mesh.apply_translation([
            -0.5 * (bmin[0] + bmax[0]),
            -bmin[1],
            -0.5 * (bmin[2] + bmax[2]),
        ])

        mesh.export(str(out_raw))
        print(f"  [{cid:02d} {name}] generated in {dt:.1f}s -> {out_raw.name} ({len(mesh.vertices)}v, {len(mesh.faces)}f)")


if __name__ == "__main__":
    main()
