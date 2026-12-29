#!/usr/bin/env python3
"""Batch Blender 5.3 custom UV-baker, 20-bone humanoid rigger, procedural animator,
and dual exporter (.glb + compact runtime .im3d) for all 19 Immercenary characters.

Run via:
  blender --background --python scripts/rig_3d_character_blender.py -- [--only 0,1,2]
"""

import math
import struct
import sys
from pathlib import Path

import bmesh
import bpy
import numpy as np
from mathutils import Euler, Matrix, Vector

REPO_ROOT = Path(__file__).resolve().parent.parent
MODELS_ROOT = REPO_ROOT / "build" / "models"

CHAR_NAMES = [
    "Goner", "Picasso", "Tork", "Kilroy", "Venus", "David",
    "Medusa", "Tesla", "Balkan", "Silva", "Fly", "Riberto",
    "Chameleon", "Chance", "Loki", "Raven",
    "PerfectMale", "PerfectFemale", "PerfectRobot",
]

# Fixed 20-bone humanoid skeleton order exported into .im3d
BONE_NAMES = [
    "Root", "Pelvis", "Spine", "Chest", "Neck", "Head",
    "Shoulder.L", "UpperArm.L", "LowerArm.L", "Hand.L",
    "Shoulder.R", "UpperArm.R", "LowerArm.R", "Hand.R",
    "Thigh.L", "Shin.L", "Foot.L",
    "Thigh.R", "Shin.R", "Foot.R",
]


def load_rgba_np(path: Path) -> np.ndarray:
    """Load PNG via Blender image API into (H, W, 4) float32 top-to-bottom array."""
    img = bpy.data.images.load(str(path), check_existing=False)
    w, h = img.size[0], img.size[1]
    pix = np.array(img.pixels[:], dtype=np.float32).reshape((h, w, 4))
    bpy.data.images.remove(img)
    # Flip vertically so row 0 is top of image
    return pix[::-1].copy()


def trim_alpha(arr: np.ndarray) -> np.ndarray:
    mask = arr[..., 3] > 0.05
    ys = np.where(mask.any(axis=1))[0]
    xs = np.where(mask.any(axis=0))[0]
    if len(ys) == 0 or len(xs) == 0:
        return arr
    return arr[ys[0]:ys[-1] + 1, xs[0]:xs[-1] + 1]


def bake_8view_uv_texture(mesh_obj, view_dir: Path, tex_size: int = 256) -> np.ndarray:
    """Project all 8 retail turntable sprites directly onto the mesh's Smart-UV 256x256 texture.
    Returns (tex_size, tex_size, 4) uint8 RGBA array (top-to-bottom)."""
    views = []
    for vi in range(8):
        p = view_dir / f"view_{vi}.png"
        arr = trim_alpha(load_rgba_np(p))
        views.append((math.radians(vi * 45.0), arr))

    me = mesh_obj.data
    me.calc_loop_triangles()
    uv_layer = me.uv_layers.active.data

    verts_w = np.array([[v.co.x, v.co.y, v.co.z] for v in me.vertices], dtype=np.float32)
    norms_w = np.array([[v.normal.x, v.normal.y, v.normal.z] for v in me.vertices], dtype=np.float32)
    vmin = verts_w.min(axis=0)
    vmax = verts_w.max(axis=0)
    cx = 0.5 * (vmin[0] + vmax[0])
    cy = 0.5 * (vmin[1] + vmax[1])
    z_min, z_span = float(vmin[2]), max(1e-5, float(vmax[2] - vmin[2]))

    # Precompute projected horizontal bounds of mesh in each of the 8 views (Blender Z-up, front=-Y)
    # At theta=0: cam_dir = (0, -1, 0), cam_right = (+1, 0, 0)
    # At theta=90: cam_dir = (+1, 0, 0), cam_right = (0, +1, 0) -> nose (-Y) points viewer-LEFT!
    view_info = []
    for theta, arr in views:
        cd = np.array([math.sin(theta), -math.cos(theta), 0.0], dtype=np.float32)
        cr = np.array([math.cos(theta), math.sin(theta), 0.0], dtype=np.float32)
        px = (verts_w[:, 0] - cx) * cr[0] + (verts_w[:, 1] - cy) * cr[1]
        px_min, px_max = float(px.min()), float(px.max())
        view_info.append((cd, cr, px_min, max(1e-5, px_max - px_min), arr))

    # Rasterize UV triangles into world pos + world normal buffers
    pos_buf = np.zeros((tex_size, tex_size, 3), dtype=np.float32)
    nrm_buf = np.zeros((tex_size, tex_size, 3), dtype=np.float32)
    cov_buf = np.zeros((tex_size, tex_size), dtype=bool)

    for tri in me.loop_triangles:
        li = tri.loops
        vi = tri.vertices
        u0, v0 = uv_layer[li[0]].uv.x, 1.0 - uv_layer[li[0]].uv.y
        u1, v1 = uv_layer[li[1]].uv.x, 1.0 - uv_layer[li[1]].uv.y
        u2, v2 = uv_layer[li[2]].uv.x, 1.0 - uv_layer[li[2]].uv.y
        x0, y0 = u0 * (tex_size - 1), v0 * (tex_size - 1)
        x1, y1 = u1 * (tex_size - 1), v1 * (tex_size - 1)
        x2, y2 = u2 * (tex_size - 1), v2 * (tex_size - 1)

        min_x = max(0, int(math.floor(min(x0, x1, x2))))
        max_x = min(tex_size - 1, int(math.ceil(max(x0, x1, x2))))
        min_y = max(0, int(math.floor(min(y0, y1, y2))))
        max_y = min(tex_size - 1, int(math.ceil(max(y0, y1, y2))))
        if min_x > max_x or min_y > max_y:
            continue

        denom = (y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2)
        if abs(denom) < 1e-6:
            continue
        inv_d = 1.0 / denom

        xs = np.arange(min_x, max_x + 1, dtype=np.float32)[None, :]
        ys = np.arange(min_y, max_y + 1, dtype=np.float32)[:, None]
        w0 = ((y1 - y2) * (xs - x2) + (x2 - x1) * (ys - y2)) * inv_d
        w1 = ((y2 - y0) * (xs - x2) + (x0 - x2) * (ys - y2)) * inv_d
        w2 = 1.0 - w0 - w1
        inside = (w0 >= -0.02) & (w1 >= -0.02) & (w2 >= -0.02)
        if not inside.any():
            continue

        p0, p1, p2 = verts_w[vi[0]], verts_w[vi[1]], verts_w[vi[2]]
        n0, n1, n2 = norms_w[vi[0]], norms_w[vi[1]], norms_w[vi[2]]

        iy, ix = np.where(inside)
        bw0 = w0[iy, ix][:, None]
        bw1 = w1[iy, ix][:, None]
        bw2 = w2[iy, ix][:, None]
        py = min_y + iy
        px = min_x + ix
        pos_buf[py, px] = bw0 * p0 + bw1 * p1 + bw2 * p2
        nrm_buf[py, px] = bw0 * n0 + bw1 * n1 + bw2 * n2
        cov_buf[py, px] = True

    # Project all covered texels into all 8 views
    pts = pos_buf[cov_buf]
    nrm = nrm_buf[cov_buf]
    nlen = np.linalg.norm(nrm, axis=1, keepdims=True) + 1e-6
    nrm = nrm / nlen

    v_norm = np.clip(1.0 - (pts[:, 2] - z_min) / z_span, 0.0, 1.0)
    accum_rgb = np.zeros((len(pts), 3), dtype=np.float32)
    accum_w = np.zeros((len(pts), 1), dtype=np.float32)
    fb_rgb = np.zeros((len(pts), 3), dtype=np.float32)
    fb_w = np.zeros((len(pts), 1), dtype=np.float32)

    for cd, cr, px_min, px_span, arr in view_info:
        H_img, W_img, _ = arr.shape
        proj_x = (pts[:, 0] - cx) * cr[0] + (pts[:, 1] - cy) * cr[1]
        u_norm = np.clip((proj_x - px_min) / px_span, 0.0, 1.0)

        # Bilinear sampling from retail sprite
        fx = u_norm * (W_img - 1)
        fy = v_norm * (H_img - 1)
        x0 = np.floor(fx).astype(np.int32)
        y0 = np.floor(fy).astype(np.int32)
        x1 = np.minimum(x0 + 1, W_img - 1)
        y1 = np.minimum(y0 + 1, H_img - 1)
        tx = (fx - x0)[:, None]
        ty = (fy - y0)[:, None]
        c00 = arr[y0, x0]
        c10 = arr[y0, x1]
        c01 = arr[y1, x0]
        c11 = arr[y1, x1]
        samp = (c00 * (1 - tx) + c10 * tx) * (1 - ty) + (c01 * (1 - tx) + c11 * tx) * ty

        alpha = samp[:, 3:4]
        rgb = samp[:, :3]
        ndot = (nrm[:, 0] * cd[0] + nrm[:, 1] * cd[1])[:, None]
        w = (np.clip(ndot, 0.0, 1.0) ** 3.5) * alpha
        accum_rgb += rgb * w
        accum_w += w

        fw = np.clip(ndot + 0.45, 0.02, 1.45) * alpha
        fb_rgb += rgb * fw
        fb_w += fw

    res_rgb = np.full((len(pts), 3), 0.5, dtype=np.float32)
    m_pri = accum_w[:, 0] > 1e-4
    res_rgb[m_pri] = accum_rgb[m_pri] / accum_w[m_pri]
    m_fb = (~m_pri) & (fb_w[:, 0] > 1e-4)
    res_rgb[m_fb] = fb_rgb[m_fb] / fb_w[m_fb]

    tex = np.zeros((tex_size, tex_size, 4), dtype=np.uint8)
    tex[cov_buf, :3] = np.clip(res_rgb * 255.0, 0, 255).astype(np.uint8)
    tex[cov_buf, 3] = 255

    # 3-pass UV seam dilation so mip/bilinear filtering never bleeds black background
    valid = cov_buf.copy()
    for _ in range(4):
        need = ~valid
        if not need.any():
            break
        acc = np.zeros((tex_size, tex_size, 3), dtype=np.float32)
        cnt = np.zeros((tex_size, tex_size, 1), dtype=np.float32)
        for dy, dx in ((-1, 0), (1, 0), (0, -1), (0, 1)):
            sv = np.roll(valid, shift=(dy, dx), axis=(0, 1))
            sc = np.roll(tex[..., :3], shift=(dy, dx), axis=(0, 1)).astype(np.float32)
            m = need & sv
            acc[m] += sc[m]
            cnt[m] += 1.0
        fill = need & (cnt[..., 0] > 0)
        tex[fill, :3] = (acc[fill] / cnt[fill]).astype(np.uint8)
        tex[fill, 3] = 255
        valid[fill] = True

    return tex


def slice_center(verts, z_min, z_max, x_min=-10.0, x_max=10.0, fallback=(0.0, 0.0, 0.0)):
    pts = [v for v in verts if z_min <= v.z <= z_max and x_min <= v.x <= x_max]
    if not pts:
        return Vector(fallback)
    avg = Vector((0.0, 0.0, 0.0))
    for p in pts:
        avg += p
    return avg / len(pts)


def build_humanoid_rig(mesh_obj):
    """Custom 20-bone humanoid armature fitted to mesh geometry (no external services)."""
    verts = [mesh_obj.matrix_world @ v.co for v in mesh_obj.data.vertices]
    zs = [v.z for v in verts]
    xs = [v.x for v in verts]
    z0, z1 = min(zs), max(zs)
    H = max(0.5, z1 - z0)
    half_w = max(abs(min(xs)), abs(max(xs)))

    pelvis = slice_center(verts, z0 + 0.49 * H, z0 + 0.55 * H, -0.16, 0.16, (0, 0, z0 + 0.52 * H))
    pelvis.x = 0.0
    spine_top = slice_center(verts, z0 + 0.63 * H, z0 + 0.68 * H, -0.18, 0.18, (0, 0, z0 + 0.65 * H))
    spine_top.x = 0.0
    chest_top = slice_center(verts, z0 + 0.77 * H, z0 + 0.83 * H, -0.18, 0.18, (0, 0, z0 + 0.80 * H))
    chest_top.x = 0.0
    neck_top = slice_center(verts, z0 + 0.85 * H, z0 + 0.89 * H, -0.12, 0.12, (0, 0, z0 + 0.87 * H))
    neck_top.x = 0.0
    head_top = Vector((0.0, neck_top.y, z1 - 0.01 * H))

    sh_x = max(0.15, min(half_w * 0.54, 0.24))
    sh_l = slice_center(verts, z0 + 0.75 * H, z0 + 0.83 * H, sh_x * 0.6, sh_x * 1.4, (sh_x, chest_top.y, z0 + 0.79 * H))
    sh_l.x = max(sh_l.x, 0.15)
    sh_l.z = z0 + 0.79 * H

    def outer_arm_pt(z_frac, default_x):
        band = [v for v in verts if (z0 + (z_frac - 0.04) * H) <= v.z <= (z0 + (z_frac + 0.04) * H) and v.x > 0.16]
        if not band:
            return Vector((default_x, chest_top.y, z0 + z_frac * H))
        band.sort(key=lambda v: v.x, reverse=True)
        top_n = band[:max(4, len(band) // 3)]
        c = sum(top_n, Vector((0, 0, 0))) / len(top_n)
        c.z = z0 + z_frac * H
        return c

    elbow_l = outer_arm_pt(0.64, sh_l.x + 0.06)
    wrist_l = outer_arm_pt(0.50, elbow_l.x + 0.04)
    hand_tip_l = Vector((wrist_l.x + 0.02, wrist_l.y, max(z0 + 0.42 * H, wrist_l.z - 0.08 * H)))

    hip_l = slice_center(verts, z0 + 0.46 * H, z0 + 0.51 * H, 0.04, 0.22, (0.10, pelvis.y, z0 + 0.48 * H))
    hip_l.x = max(0.08, min(hip_l.x, 0.14))
    hip_l.z = z0 + 0.49 * H
    knee_l = slice_center(verts, z0 + 0.25 * H, z0 + 0.30 * H, 0.03, 0.25, (0.11, pelvis.y - 0.01, z0 + 0.27 * H))
    knee_l.z = z0 + 0.27 * H
    ankle_l = slice_center(verts, z0 + 0.05 * H, z0 + 0.10 * H, 0.03, 0.28, (0.11, pelvis.y + 0.01, z0 + 0.07 * H))
    ankle_l.z = z0 + 0.07 * H
    toe_l = Vector((ankle_l.x, ankle_l.y - 0.12, z0 + 0.02))

    def mirror_x(v: Vector) -> Vector:
        return Vector((-v.x, v.y, v.z))

    arm_data = bpy.data.armatures.new("CharRig")
    arm_obj = bpy.data.objects.new("CharRig", arm_data)
    bpy.context.collection.objects.link(arm_obj)
    bpy.context.view_layer.objects.active = arm_obj
    arm_obj.select_set(True)
    bpy.ops.object.mode_set(mode="EDIT")
    eb = arm_data.edit_bones

    def add_bone(name, head, tail, parent=None, connected=False):
        b = eb.new(name)
        b.head = head
        b.tail = tail if (tail - head).length > 0.01 else head + Vector((0, 0, 0.05))
        if parent is not None:
            b.parent = parent
            b.use_connect = connected
        return b

    root = add_bone("Root", Vector((0, 0, z0)), Vector((0, 0, z0 + 0.15)))
    b_pelvis = add_bone("Pelvis", pelvis, spine_top, root, False)
    b_spine = add_bone("Spine", spine_top, chest_top, b_pelvis, True)
    b_chest = add_bone("Chest", chest_top, neck_top, b_spine, True)
    b_neck = add_bone("Neck", neck_top, Vector((0, neck_top.y, z0 + 0.91 * H)), b_chest, True)
    add_bone("Head", Vector((0, neck_top.y, z0 + 0.91 * H)), head_top, b_neck, True)

    for side, fn in [("L", lambda v: v), ("R", mirror_x)]:
        clav_h = fn(Vector((0.04, chest_top.y, z0 + 0.79 * H)))
        b_sh = add_bone(f"Shoulder.{side}", clav_h, fn(sh_l), b_chest, False)
        b_ua = add_bone(f"UpperArm.{side}", fn(sh_l), fn(elbow_l), b_sh, True)
        b_la = add_bone(f"LowerArm.{side}", fn(elbow_l), fn(wrist_l), b_ua, True)
        add_bone(f"Hand.{side}", fn(wrist_l), fn(hand_tip_l), b_la, True)

        b_th = add_bone(f"Thigh.{side}", fn(hip_l), fn(knee_l), b_pelvis, False)
        b_shn = add_bone(f"Shin.{side}", fn(knee_l), fn(ankle_l), b_th, True)
        add_bone(f"Foot.{side}", fn(ankle_l), fn(toe_l), b_shn, True)

    bpy.ops.object.mode_set(mode="OBJECT")

    # Parent with Automatic Bone Heat Weights
    bpy.ops.object.select_all(action="DESELECT")
    mesh_obj.select_set(True)
    arm_obj.select_set(True)
    bpy.context.view_layer.objects.active = arm_obj
    try:
        bpy.ops.object.parent_set(type="ARMATURE_AUTO")
    except Exception:
        bpy.ops.object.parent_set(type="ARMATURE_ENVELOPE")

    # Ensure every vertex has valid normalized weights (nearest-bone fallback if bone heat missed any)
    deform_bones = [b for b in arm_data.bones if b.name != "Root"]
    bone_segs = [(b.name, b.head_local.copy(), b.tail_local.copy()) for b in deform_bones]
    vgroups = {vg.name: vg for vg in mesh_obj.vertex_groups}
    for v in mesh_obj.data.vertices:
        total_w = sum(g.weight for g in v.groups)
        if total_w < 0.01:
            p = v.co
            best_name = "Pelvis"
            best_d = 1e9
            for bname, bh, bt in bone_segs:
                ab = bt - bh
                t = max(0.0, min(1.0, (p - bh).dot(ab) / max(1e-6, ab.length_squared)))
                d = (p - (bh + ab * t)).length
                if d < best_d:
                    best_d = d
                    best_name = bname
            if best_name not in vgroups:
                vgroups[best_name] = mesh_obj.vertex_groups.new(name=best_name)
            vgroups[best_name].add([v.index], 1.0, "REPLACE")
        elif abs(total_w - 1.0) > 0.01:
            for g in v.groups:
                g.weight /= total_w

    return arm_obj


def set_pose_bone(arm_obj, bone_name, rot_deg=(0, 0, 0), loc=(0, 0, 0), frame=1):
    pb = arm_obj.pose.bones.get(bone_name)
    if not pb:
        return
    pb.rotation_mode = "XYZ"
    pb.rotation_euler = Euler((math.radians(rot_deg[0]), math.radians(rot_deg[1]), math.radians(rot_deg[2])), "XYZ")
    pb.location = Vector(loc)
    pb.keyframe_insert(data_path="rotation_euler", frame=frame)
    pb.keyframe_insert(data_path="location", frame=frame)


def clear_pose(arm_obj):
    for pb in arm_obj.pose.bones:
        pb.rotation_mode = "XYZ"
        pb.rotation_euler = Euler((0, 0, 0), "XYZ")
        pb.location = Vector((0, 0, 0))


def author_actions(arm_obj):
    """Author 4 procedural clips: Idle, Run, Strike, Hit (all 12 keyframes for compact .im3d)."""
    arm_obj.animation_data_create()

    def make_act(name):
        act = bpy.data.actions.new(name)
        arm_obj.animation_data.action = act
        clear_pose(arm_obj)
        return act

    # 0: Idle (subtle breathing + combat ready)
    act_idle = make_act("Idle")
    for f, s in [(1, 0.0), (6, 1.0), (12, 0.0)]:
        set_pose_bone(arm_obj, "Spine", (2 + 1.5 * s, 0, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "Chest", (2 * s, 0, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "UpperArm.L", (6 + 2 * s, 0, -4), (0, 0, 0), f)
        set_pose_bone(arm_obj, "UpperArm.R", (6 + 2 * s, 0, 4), (0, 0, 0), f)
        set_pose_bone(arm_obj, "LowerArm.L", (-14, 0, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "LowerArm.R", (-14, 0, 0), (0, 0, 0), f)

    # 1: Run (smooth athletic stride; moderate angles to keep all body types clean)
    act_run = make_act("Run")
    for f in (1, 4, 7, 10, 13):
        ph = ((f - 1) / 12.0) * 2.0 * math.pi
        s = math.sin(ph)
        bob = 0.035 * abs(s)
        set_pose_bone(arm_obj, "Pelvis", (7, 6 * s, 0), (0, bob, 0), f)
        set_pose_bone(arm_obj, "Spine", (5, -7 * s, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "Chest", (3, -6 * s, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "Head", (-7, 5 * s, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "Thigh.L", (-28 * s - 4, 0, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "Shin.L", (max(4, 38 * (-s + 0.3)), 0, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "Thigh.R", (28 * s - 4, 0, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "Shin.R", (max(4, 38 * (s + 0.3)), 0, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "UpperArm.L", (26 * s, 0, -6), (0, 0, 0), f)
        set_pose_bone(arm_obj, "LowerArm.L", (-36 - 10 * s, 0, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "UpperArm.R", (-26 * s, 0, 6), (0, 0, 0), f)
        set_pose_bone(arm_obj, "LowerArm.R", (-36 + 10 * s, 0, 0), (0, 0, 0), f)

    # 2: Strike (forward attack lunge)
    act_strike = make_act("Strike")
    for f, k in [(1, 0.0), (6, 1.0), (12, 0.0)]:
        set_pose_bone(arm_obj, "Pelvis", (5 * k, -14 * k, 0), (0, -0.04 * k, 0), f)
        set_pose_bone(arm_obj, "Spine", (8 * k, -12 * k, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "Chest", (5 * k, -10 * k, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "Head", (-8 * k, 22 * k, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "UpperArm.R", (-62 * k, 0, 12 * k), (0, 0, 0), f)
        set_pose_bone(arm_obj, "LowerArm.R", (-10 * k, 0, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "UpperArm.L", (20 * k, 0, -14 * k), (0, 0, 0), f)
        set_pose_bone(arm_obj, "LowerArm.L", (-48 * k, 0, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "Thigh.L", (-16 * k, 0, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "Shin.L", (18 * k, 0, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "Thigh.R", (14 * k, 0, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "Shin.R", (12 * k, 0, 0), (0, 0, 0), f)

    # 3: Hit (recoil backward)
    act_hit = make_act("Hit")
    for f, k in [(1, 0.0), (4, 1.0), (12, 0.0)]:
        set_pose_bone(arm_obj, "Pelvis", (-12 * k, 0, 0), (0, 0.03 * k, 0), f)
        set_pose_bone(arm_obj, "Spine", (-14 * k, 0, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "Chest", (-10 * k, 0, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "Head", (-18 * k, 0, 0), (0, 0, 0), f)
        set_pose_bone(arm_obj, "UpperArm.L", (-24 * k, 0, -20 * k), (0, 0, 0), f)
        set_pose_bone(arm_obj, "UpperArm.R", (-24 * k, 0, 20 * k), (0, 0, 0), f)

    for act in (act_idle, act_run, act_strike, act_hit):
        trk = arm_obj.animation_data.nla_tracks.new()
        trk.name = act.name
        trk.strips.new(act.name, 1, act)

    return [act_idle, act_run, act_strike, act_hit]


def export_im3d(mesh_obj, arm_obj, actions, tex_rgba: np.ndarray, out_path: Path):
    """Export compact zero-dependency binary .im3d for ImmercenaryVR C++20 Vulkan engine.
    Coordinate space stored in .im3d: X=right, Y=forward (+facing), Z=up (feet at Z=0, height=1.85m).
    Wait: Blender has X=right, -Y=forward, Z=up -> rotate 180 deg around Z? No, just negate X & Y or keep
    Immercenary world space: X=east, Y=north, Z=up (facing +Y when yaw=0 -> simply (x, -y, z) or (-x, -y, z)!)
    Let's store in clean right-handed Z-up with front = +Y: (x_out = -x_bl, y_out = -y_bl, z_out = z_bl)!
    """
    me = mesh_obj.data
    me.calc_loop_triangles()
    uv_layer = me.uv_layers.active.data

    bone_idx_map = {name: i for i, name in enumerate(BONE_NAMES)}
    vg_to_bone = {}
    for vg in mesh_obj.vertex_groups:
        if vg.name in bone_idx_map:
            vg_to_bone[vg.index] = bone_idx_map[vg.name]

    # Build deduplicated vertex list (by vertex index + quantized UV)
    vert_map = {}
    verts_out = []  # (px, py, pz, nx, ny, nz, u, v, j0, j1, j2, j3, w0, w1, w2, w3)
    indices_out = []

    # Coordinate conversion matrix from Blender (X right, -Y front, Z up) to Immercenary (X right, +Y front, Z up):
    # Rotate 180 deg around Z: (-x, -y, +z) -> preserves right-handedness and winding!
    rot_z180 = Matrix.Rotation(math.pi, 4, "Z")

    for tri in me.loop_triangles:
        for li, vi in zip(tri.loops, tri.vertices):
            uv = uv_layer[li].uv
            u, v = float(uv.x), float(1.0 - uv.y)
            key = (vi, int(round(u * 2048)), int(round(v * 2048)))
            idx = vert_map.get(key)
            if idx is None:
                vtx = me.vertices[vi]
                p = rot_z180 @ vtx.co
                n = (rot_z180.to_3x3() @ vtx.normal).normalized()
                # Gather top-4 bone weights
                bw = []
                for g in vtx.groups:
                    bi = vg_to_bone.get(g.group)
                    if bi is not None and g.weight > 0.0:
                        bw.append((g.weight, bi))
                bw.sort(reverse=True)
                bw = bw[:4]
                if not bw:
                    bw = [(1.0, 1)]  # Pelvis
                wsum = sum(x[0] for x in bw)
                js = [0, 0, 0, 0]
                ws = [0, 0, 0, 0]
                for k, (wt, bi) in enumerate(bw):
                    js[k] = bi
                    ws[k] = int(round((wt / wsum) * 255.0))
                # Ensure sum == 255
                ws[0] = max(0, min(255, ws[0] + (255 - sum(ws))))
                idx = len(verts_out)
                vert_map[key] = idx
                verts_out.append((p.x, p.y, p.z, n.x, n.y, n.z, u, v, js[0], js[1], js[2], js[3], ws[0], ws[1], ws[2], ws[3]))
            indices_out.append(idx)

    # Pre-sample skinning matrices (pose_world @ rest_world_inv) for all 4 clips x 12 frames x 20 bones!
    # Storing pre-baked 4x3 (or 4x4) skinning matrices in Immercenary Z-up space means ZERO hierarchy traversal in C++!
    num_bones = len(BONE_NAMES)
    num_clips = len(actions)
    frames_per_clip = 12

    rest_inv = []
    for bname in BONE_NAMES:
        b = arm_obj.data.bones.get(bname)
        m_rest = (rot_z180 @ b.matrix_local) if b else Matrix.Identity(4)
        rest_inv.append(m_rest.inverted())

    skin_frames = np.zeros((num_clips, frames_per_clip, num_bones, 16), dtype=np.float32)
    scene = bpy.context.scene
    depsgraph = bpy.context.evaluated_depsgraph_get()
    for ci, act in enumerate(actions):
        arm_obj.animation_data.action = act
        for fi in range(frames_per_clip):
            scene.frame_set(fi + 1)
            depsgraph.update()
            for bi, bname in enumerate(BONE_NAMES):
                pb = arm_obj.pose.bones.get(bname)
                m_pose = (rot_z180 @ pb.matrix) if pb else Matrix.Identity(4)
                m_skin = m_pose @ rest_inv[bi]
                # Store column-major 4x4 (matches glm::mat4!)
                col_maj = [m_skin[r][c] for c in range(4) for r in range(4)]
                skin_frames[ci, fi, bi] = col_maj

    tex_h, tex_w, _ = tex_rgba.shape
    with open(out_path, "wb") as f:
        # Header: magic(4) version(u32) num_verts(u32) num_indices(u32) num_bones(u32)
        #         num_clips(u32) frames_per_clip(u32) tex_w(u32) tex_h(u32)
        f.write(b"IM3D")
        f.write(struct.pack("<8I", 1, len(verts_out), len(indices_out), num_bones, num_clips, frames_per_clip, tex_w, tex_h))
        # Vertices: 8 floats (32B) + 8 uint8 (8B) = 40 bytes/vert
        for v in verts_out:
            f.write(struct.pack("<8f8B", *v))
        # Indices: uint32
        f.write(np.array(indices_out, dtype=np.uint32).tobytes())
        # Pre-baked skinning matrices: float32[num_clips][frames_per_clip][num_bones][16]
        f.write(skin_frames.tobytes())
        # Texture: RGBA8 (tex_w * tex_h * 4)
        f.write(tex_rgba.tobytes())


def process_character(cid: int):
    name = CHAR_NAMES[cid]
    raw_glb = MODELS_ROOT / "raw" / f"char_{cid:02d}_{name}_raw.glb"
    view_dir = MODELS_ROOT / "views" / f"char_{cid:02d}"
    glb_out = MODELS_ROOT / "glb" / f"char_{cid:02d}_{name}.glb"
    im3d_out = MODELS_ROOT / f"char_{cid:02d}.im3d"
    glb_out.parent.mkdir(parents=True, exist_ok=True)

    if not raw_glb.exists():
        print(f"  [{cid:02d} {name}] MISSING raw GLB: {raw_glb}")
        return

    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=str(raw_glb))
    meshes = [o for o in bpy.data.objects if o.type == "MESH"]
    bpy.ops.object.select_all(action="DESELECT")
    for m in meshes:
        m.select_set(True)
    bpy.context.view_layer.objects.active = meshes[0]
    if len(meshes) > 1:
        bpy.ops.object.join()
    obj = bpy.context.view_layer.objects.active
    obj.name = f"Char_{cid:02d}_{name}"
    bpy.ops.object.parent_clear(type="CLEAR_KEEP_TRANSFORM")
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    for o in list(bpy.data.objects):
        if o != obj:
            bpy.data.objects.remove(o, do_unlink=True)

    # Decimate to Quest-3-friendly ~3,600 tris (~1,800 verts)
    target_faces = 3600
    if len(obj.data.polygons) > target_faces:
        mod = obj.modifiers.new("Decimate", type="DECIMATE")
        mod.ratio = max(0.02, min(1.0, target_faces / len(obj.data.polygons)))
        bpy.ops.object.modifier_apply(modifier=mod.name)

    for p in obj.data.polygons:
        p.use_smooth = True

    # Smart UV unwrap for crisp 256x256 retail multi-view texture
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.uv.smart_project(angle_limit=math.radians(66.0), island_margin=0.02)
    bpy.ops.object.mode_set(mode="OBJECT")

    tex_rgba = bake_8view_uv_texture(obj, view_dir, tex_size=256)

    # Attach baked texture as Principled BSDF image material (exports cleanly into .glb!)
    tex_png = MODELS_ROOT / "glb" / f"char_{cid:02d}_{name}_albedo.png"
    bimg = bpy.data.images.new(f"Tex_{cid:02d}", width=256, height=256, alpha=True)
    bimg.pixels = (tex_rgba[::-1].astype(np.float32) / 255.0).ravel().tolist()
    bimg.filepath_raw = str(tex_png)
    bimg.file_format = "PNG"
    bimg.save()
    bimg.pack()

    mat = bpy.data.materials.new(f"Mat_{cid:02d}")
    mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()
    out_n = nt.nodes.new("ShaderNodeOutputMaterial")
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.inputs["Roughness"].default_value = 0.62
    tex_n = nt.nodes.new("ShaderNodeTexImage")
    tex_n.image = bimg
    nt.links.new(tex_n.outputs["Color"], bsdf.inputs["Base Color"])
    nt.links.new(bsdf.outputs["BSDF"], out_n.inputs["Surface"])
    obj.data.materials.clear()
    obj.data.materials.append(mat)

    # Custom 20-bone rig + 4 procedural clips
    arm_obj = build_humanoid_rig(obj)
    actions = author_actions(arm_obj)

    # Export standard rigged+textured .glb
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    arm_obj.select_set(True)
    bpy.ops.export_scene.gltf(
        filepath=str(glb_out),
        export_format="GLB",
        use_selection=True,
        export_animations=True,
        export_skins=True,
    )

    # Export compact binary .im3d for ImmercenaryVR C++20 Vulkan engine
    export_im3d(obj, arm_obj, actions, tex_rgba, im3d_out)
    print(f"  [{cid:02d} {name}] -> {glb_out.name} ({glb_out.stat().st_size/1024:.0f} KiB) + {im3d_out.name} ({im3d_out.stat().st_size/1024:.0f} KiB)")


def main():
    only = []
    if "--" in sys.argv:
        extra = sys.argv[sys.argv.index("--") + 1:]
        for i, a in enumerate(extra):
            if a == "--only" and i + 1 < len(extra):
                only = [int(x.strip()) for x in extra[i + 1].split(",") if x.strip()]
    cids = only if only else list(range(19))
    for cid in cids:
        process_character(cid)


if __name__ == "__main__":
    main()
