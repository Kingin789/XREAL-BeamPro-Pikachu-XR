#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
================================================================================
Pikachu & Non-Humanoid AR Creature Automated Rigging, Skinning & PKMR Exporter
================================================================================
Supports TWO full workflows:
  1. Existing Rigged GLB Semantic Mapper & Optimizer (`export_glb_to_pkmr`):
     - Parses rigged glTF 2.0 `.glb` models (e.g., PikachuM.glb / PikachuF.glb)
     - Normalizes rest-pose skinning into metric Y-up OpenGL space (+Y Up, +Z Fwd)
     - Normalizes negative/tiled sprite-sheet UVs (Eyes, Mouth, Cheeks) into base tile (0,0)
     - Automatically classifies bone roles (Waist, Spine, Head, Ears/Horns, Arms/Wings, Legs, Tail)
     - Computes rest world basis `R_w0` for universal Character-Space procedural/IK animation

  2. Zero-Bone Static Non-Humanoid Mesh Auto-Rigger (`auto_rig_static_mesh_to_pkmr`):
     - Accepts ANY unrigged 3D creature mesh (.obj or unrigged .glb) with ZERO bones
     - Automatically aligns ground/symmetry, discovers morphological extremities
       (head, horns/ears, wings/front-limbs, hind-legs, multi-segment tail)
     - Constructs a clean hierarchical skeleton + computes smooth Laplacian-diffused
       4-bone heat-falloff LBS skinning weights (`JOINTS_0` + `WEIGHTS_0`)
     - Exports directly to `.pkmr` ready for real-time 72Hz Stereo AR animation!

CLI Usage:
  python tools/auto_rig_and_export.py                  # Builds PikachuM, PikachuF & Auto-Rigged Spirit Beast
  python tools/auto_rig_and_export.py my_creature.obj out_creature.pkmr
================================================================================
"""

import os
import sys
import math
import json
import struct
import shutil
import numpy as np
from PIL import Image, ImageDraw

# Semantic Bone Role IDs (shared 1:1 with C++ pikachu_mr.cpp)
ROLE_ROOT      = 0
ROLE_WAIST     = 1
ROLE_HIPS      = 2
ROLE_SPINE1    = 3
ROLE_SPINE2    = 4
ROLE_HEAD      = 5
ROLE_EAR       = 6
ROLE_SHOULDER  = 7
ROLE_UPPER_ARM = 8
ROLE_FORE_ARM  = 9
ROLE_HAND      = 10
ROLE_THIGH     = 11
ROLE_SHIN      = 12
ROLE_FOOT      = 13
ROLE_TOE       = 14
ROLE_TAIL      = 15
ROLE_BELLY     = 16
ROLE_END       = 17


def quat_to_mat3(q):
    x, y, z, w = q
    n = math.sqrt(x*x + y*y + z*z + w*w)
    if n > 1e-8:
        x, y, z, w = x/n, y/n, z/n, w/n
    return np.array([
        [1 - 2*(y*y + z*z), 2*(x*y - z*w),     2*(x*z + y*w)],
        [2*(x*y + z*w),     1 - 2*(x*x + z*z), 2*(y*z - x*w)],
        [2*(x*z - y*w),     2*(y*z + x*w),     1 - 2*(x*x + y*y)]
    ], dtype=np.float64)


def mat3_to_quat(R):
    tr = R[0, 0] + R[1, 1] + R[2, 2]
    if tr > 0.0:
        S = math.sqrt(tr + 1.0) * 2.0
        w = 0.25 * S
        x = (R[2, 1] - R[1, 2]) / S
        y = (R[0, 2] - R[2, 0]) / S
        z = (R[1, 0] - R[0, 1]) / S
    elif (R[0, 0] > R[1, 1]) and (R[0, 0] > R[2, 2]):
        S = math.sqrt(1.0 + R[0, 0] - R[1, 1] - R[2, 2]) * 2.0
        w = (R[2, 1] - R[1, 2]) / S
        x = 0.25 * S
        y = (R[0, 1] + R[1, 0]) / S
        z = (R[0, 2] + R[2, 0]) / S
    elif R[1, 1] > R[2, 2]:
        S = math.sqrt(1.0 + R[1, 1] - R[0, 0] - R[2, 2]) * 2.0
        w = (R[0, 2] - R[2, 0]) / S
        x = (R[0, 1] + R[1, 0]) / S
        y = 0.25 * S
        z = (R[1, 2] + R[2, 1]) / S
    else:
        S = math.sqrt(1.0 + R[2, 2] - R[0, 0] - R[1, 1]) * 2.0
        w = (R[1, 0] - R[0, 1]) / S
        x = (R[0, 2] + R[2, 0]) / S
        y = (R[1, 2] + R[2, 1]) / S
        z = 0.25 * S
    q = np.array([x, y, z, w], dtype=np.float64)
    q /= max(np.linalg.norm(q), 1e-8)
    return q


def classify_bone_semantic(name, pos_yup):
    """Automatically classifies bone role, left/right side, and chain index."""
    low = name.lower().split('.')[0]
    if low.startswith('end'):
        side = 1 if ('l' in low[3:5]) else (-1 if ('r' in low[3:5]) else 0)
        return ROLE_END, side, 0

    side = 0
    if low.startswith('l') and len(low) > 1 and low[1].isupper() or low.startswith(('lear', 'larm', 'lfore', 'lhand', 'lsho', 'lthi', 'lleg', 'lfoot', 'ltoe', 'lwing')):
        side = 1
    elif low.startswith(('rear', 'rarm', 'rfore', 'rhand', 'rsho', 'rthi', 'rleg', 'rfoot', 'rtoe', 'rwing')):
        side = -1
    elif abs(pos_yup[0]) > 0.025:
        side = 1 if pos_yup[0] > 0 else -1

    # Extract trailing digit if any (1-based -> 0-based chain index)
    digits = [int(ch) for ch in low if ch.isdigit()]
    cidx = max(0, digits[-1] - 1) if digits else 0

    if 'waist' in low:
        return ROLE_WAIST, 0, 0
    if 'hip' in low or 'pelvis' in low:
        return ROLE_HIPS, 0, 0
    if 'feeler' in low or 'belly' in low:
        return ROLE_BELLY, 0, 0
    if 'spine1' in low or low == 'spine':
        return ROLE_SPINE1, 0, 0
    if 'spine2' in low or 'chest' in low or 'neck' in low:
        return ROLE_SPINE2, 0, 0
    if 'head' in low:
        return ROLE_HEAD, 0, 0
    if 'ear' in low or 'horn' in low or 'ant' in low:
        return ROLE_EAR, side, cidx
    if 'shoulder' in low or 'clav' in low:
        return ROLE_SHOULDER, side, 0
    if 'forearm' in low or 'elbow' in low or 'wing2' in low:
        return ROLE_FORE_ARM, side, 0
    if 'arm' in low or 'wing1' in low:
        return ROLE_UPPER_ARM, side, 0
    if 'hand' in low or 'wrist' in low or 'wing3' in low or 'frontpaw' in low:
        return ROLE_HAND, side, 0
    if 'thigh' in low:
        return ROLE_THIGH, side, 0
    if 'leg' in low or 'shin' in low or 'calf' in low or 'knee' in low:
        return ROLE_SHIN, side, 0
    if 'foot' in low or 'ankle' in low:
        return ROLE_FOOT, side, 0
    if 'toe' in low:
        return ROLE_TOE, side, 0
    if 'tail' in low:
        return ROLE_TAIL, 0, cidx
    return ROLE_ROOT, 0, 0


def write_pkmr_binary(out_path, bones, submeshes):
    """
    Writes compact, aligned `.pkmr` skeletal model file for instant Android NDK loading.
    All matrices are written in OpenGL column-major order (`mat.T.flatten()`).
    """
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, 'wb') as f:
        f.write(b'PKMR')
        f.write(struct.pack('<III', 1, len(bones), len(submeshes)))

        for b in bones:
            f.write(struct.pack('<iiii',
                                int(b['parent']),
                                int(b['role']),
                                int(b['side']),
                                int(b['chain_idx'])))
            f.write(np.asarray(b['local_pos'], dtype=np.float32).tobytes())
            f.write(np.asarray(b['local_quat'], dtype=np.float32).tobytes())
            f.write(np.asarray(b['world_pos'], dtype=np.float32).tobytes())
            # 3x3 column-major
            rw_col = np.asarray(b['world_rot'], dtype=np.float32).T.reshape(-1)
            f.write(rw_col.tobytes())
            # 4x4 column-major
            ibm_col = np.asarray(b['inv_bind_mat'], dtype=np.float32).T.reshape(-1)
            f.write(ibm_col.tobytes())

        for sm in submeshes:
            vcount = len(sm['pos'])
            indices = np.asarray(sm['indices'], dtype=np.uint16).reshape(-1)
            icount = len(indices)
            f.write(struct.pack('<III', int(sm['mat_slot']), vcount, icount))

            # Pack interleaved 52-byte vertex struct: pos(3f), norm(3f), uv(2f), joints(4B), weights(4f)
            v_dtype = np.dtype([
                ('pos', '<f4', (3,)),
                ('norm', '<f4', (3,)),
                ('uv', '<f4', (2,)),
                ('joints', 'u1', (4,)),
                ('weights', '<f4', (4,))
            ])
            assert v_dtype.itemsize == 52
            v_arr = np.zeros(vcount, dtype=v_dtype)
            v_arr['pos'] = sm['pos']
            v_arr['norm'] = sm['norm']
            v_arr['uv'] = sm['uv']
            v_arr['joints'] = sm['joints']
            v_arr['weights'] = sm['weights']
            f.write(v_arr.tobytes())

            idx_bytes = indices.tobytes()
            f.write(idx_bytes)
            if len(idx_bytes) % 4 != 0:
                f.write(b'\x00' * (4 - (len(idx_bytes) % 4)))

    sz_kb = os.path.getsize(out_path) / 1024.0
    print(f"  [PKMR] Wrote {os.path.basename(out_path)} ({sz_kb:.1f} KB, bones={len(bones)}, submeshes={len(submeshes)})")


# ==============================================================================
# PART 1: Existing Rigged GLB Semantic Analyzer & Metric Y-Up Exporter
# ==============================================================================
def export_glb_to_pkmr(glb_path, out_pkmr_path, unit_scale=0.01):
    print(f"=== Exporting Rigged GLB: {os.path.basename(glb_path)} ===")
    with open(glb_path, 'rb') as f:
        magic, version, _ = struct.unpack('<4sII', f.read(12))
        assert magic == b'glTF'
        cl, _ = struct.unpack('<I4s', f.read(8))
        j = json.loads(f.read(cl).decode('utf-8'))
        bl, _ = struct.unpack('<I4s', f.read(8))
        bd = f.read(bl)

    def read_acc(acc_idx):
        acc = j['accessors'][acc_idx]
        bv = j['bufferViews'][acc['bufferView']]
        cmap = {5120: np.int8, 5121: np.uint8, 5122: np.int16, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
        tmap = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4, 'MAT4': 16}
        dt = cmap[acc['componentType']]
        cnt = tmap[acc['type']]
        off = bv.get('byteOffset', 0) + acc.get('byteOffset', 0)
        stride = bv.get('byteStride', np.dtype(dt).itemsize * cnt)
        out = np.zeros((acc['count'], cnt), dtype=dt)
        for i in range(acc['count']):
            out[i] = np.frombuffer(bd, dtype=dt, count=cnt, offset=off + i * stride)
        return out

    # Parent map across glTF nodes
    node_parent = {}
    for ni, nd in enumerate(j['nodes']):
        for c in nd.get('children', []):
            node_parent[c] = ni

    def node_local_raw(nd):
        if 'matrix' in nd:
            return np.array(nd['matrix'], dtype=np.float64).reshape(4, 4).T
        t = np.array(nd.get('translation', [0.0, 0.0, 0.0]), dtype=np.float64) * unit_scale
        q = np.array(nd.get('rotation', [0.0, 0.0, 0.0, 1.0]), dtype=np.float64)
        s = np.array(nd.get('scale', [1.0, 1.0, 1.0]), dtype=np.float64)
        M = np.eye(4, dtype=np.float64)
        M[:3, :3] = quat_to_mat3(q) @ np.diag(s)
        M[:3, 3] = t
        return M

    world_cache = {}
    def get_world_scaled(ni):
        if ni in world_cache:
            return world_cache[ni]
        L = node_local_raw(j['nodes'][ni])
        W = (get_world_scaled(node_parent[ni]) @ L) if ni in node_parent else L
        world_cache[ni] = W
        return W

    skin = j['skins'][0]
    joint_nodes = skin['joints']
    node_to_jidx = {nidx: ji for ji, nidx in enumerate(joint_nodes)}

    # Read original IBMs to transform bind-pose vertices accurately into Y-up rest space
    orig_ibms_col = read_acc(skin['inverseBindMatrices']).reshape(-1, 4, 4)
    orig_ibms = np.transpose(orig_ibms_col, (0, 2, 1)).astype(np.float64)
    # Apply metric unit_scale to translation part of original world matrices vs unscaled IBMs
    world_unscaled = {}
    def get_world_unscaled(ni):
        if ni in world_unscaled:
            return world_unscaled[ni]
        nd = j['nodes'][ni]
        t = np.array(nd.get('translation', [0.0, 0.0, 0.0]), dtype=np.float64)
        q = np.array(nd.get('rotation', [0.0, 0.0, 0.0, 1.0]), dtype=np.float64)
        s = np.array(nd.get('scale', [1.0, 1.0, 1.0]), dtype=np.float64)
        L = np.eye(4, dtype=np.float64)
        L[:3, :3] = quat_to_mat3(q) @ np.diag(s)
        L[:3, 3] = t
        W = (get_world_unscaled(node_parent[ni]) @ L) if ni in node_parent else L
        world_unscaled[ni] = W
        return W

    rest_skin_mats = np.zeros((len(joint_nodes), 4, 4), dtype=np.float64)
    for ji, nidx in enumerate(joint_nodes):
        rest_skin_mats[ji] = get_world_unscaled(nidx) @ orig_ibms[ji]

    # Build clean metric bone table where IBM = inv(WorldBindScaled) -> rest skinning = Identity!
    bones = []
    for ji, nidx in enumerate(joint_nodes):
        nd = j['nodes'][nidx]
        p_node = node_parent.get(nidx, -1)
        p_jidx = node_to_jidx.get(p_node, -1)

        W = get_world_scaled(nidx)
        L = (np.linalg.inv(get_world_scaled(p_node)) @ W) if p_jidx >= 0 else W

        l_pos = L[:3, 3].copy()
        l_rot = L[:3, :3].copy()
        # Orthonormalize rotation
        u, _, vt = np.linalg.svd(l_rot)
        l_rot = u @ vt
        if np.linalg.det(l_rot) < 0:
            u[:, -1] *= -1
            l_rot = u @ vt
        l_quat = mat3_to_quat(l_rot)

        w_pos = W[:3, 3].copy()
        w_rot = W[:3, :3].copy()
        uw, _, vtw = np.linalg.svd(w_rot)
        w_rot = uw @ vtw
        if np.linalg.det(w_rot) < 0:
            uw[:, -1] *= -1
            w_rot = uw @ vtw

        W_clean = np.eye(4, dtype=np.float64)
        W_clean[:3, :3] = w_rot
        W_clean[:3, 3] = w_pos
        ibm = np.linalg.inv(W_clean)

        role, side, cidx = classify_bone_semantic(nd.get('name', f'bone_{ji}'), w_pos)
        bones.append({
            'name': nd.get('name', f'bone_{ji}'),
            'parent': p_jidx,
            'role': role,
            'side': side,
            'chain_idx': cidx,
            'local_pos': l_pos,
            'local_quat': l_quat,
            'world_pos': w_pos,
            'world_rot': w_rot,
            'inv_bind_mat': ibm,
        })

    # Process submeshes & bake rest_skin_mats + unit_scale into vertices
    submeshes = []
    min_y_all = 1e9
    raw_submeshes = []
    for mi, m in enumerate(j['meshes']):
        prim = m['primitives'][0]
        attrs = prim['attributes']
        pos_raw = read_acc(attrs['POSITION']).astype(np.float64)
        norm_raw = read_acc(attrs['NORMAL']).astype(np.float64)
        uv_raw = read_acc(attrs['TEXCOORD_0']).astype(np.float64)
        j_raw = read_acc(attrs['JOINTS_0']).astype(np.uint8)
        w_raw = read_acc(attrs['WEIGHTS_0']).astype(np.float64)
        idx_raw = read_acc(prim['indices']).reshape(-1).astype(np.uint16)
        mat_slot = int(prim.get('material', mi))

        # Normalize weights
        w_sum = np.sum(w_raw, axis=1, keepdims=True)
        w_sum[w_sum < 1e-6] = 1.0
        w_raw /= w_sum

        vcount = len(pos_raw)
        pos_yup = np.zeros_like(pos_raw)
        norm_yup = np.zeros_like(norm_raw)
        for vi in range(vcount):
            M = np.zeros((4, 4), dtype=np.float64)
            for k in range(4):
                wk = w_raw[vi, k]
                if wk > 0.0:
                    M += wk * rest_skin_mats[j_raw[vi, k]]
            p4 = M @ np.array([pos_raw[vi, 0], pos_raw[vi, 1], pos_raw[vi, 2], 1.0])
            pos_yup[vi] = p4[:3] * unit_scale
            n3 = M[:3, :3] @ norm_raw[vi]
            nl = np.linalg.norm(n3)
            norm_yup[vi] = n3 / nl if nl > 1e-8 else np.array([0.0, 1.0, 0.0])

        min_y_all = min(min_y_all, float(pos_yup[:, 1].min()))

        # Normalize negative sprite-sheet UVs into [0, 1] base tile (0, 0)
        if mat_slot in (1, 2, 3):
            u_shift = math.floor(float(uv_raw[:, 0].min()))
            v_shift = math.floor(float(uv_raw[:, 1].min()))
            uv_raw[:, 0] -= u_shift
            uv_raw[:, 1] -= v_shift

        raw_submeshes.append({
            'mat_slot': mat_slot,
            'pos': pos_yup,
            'norm': norm_yup,
            'uv': uv_raw,
            'joints': j_raw,
            'weights': w_raw,
            'indices': idx_raw
        })

    # Shift ground contact strictly to Y = 0.000m
    if abs(min_y_all) > 1e-5:
        for sm in raw_submeshes:
            sm['pos'][:, 1] -= min_y_all
        for b in bones:
            b['world_pos'][1] -= min_y_all
            if b['parent'] < 0 or b['role'] == ROLE_WAIST:
                pass
        # Recompute local_pos & IBM cleanly after Y ground shift
        for bi, b in enumerate(bones):
            W_clean = np.eye(4, dtype=np.float64)
            W_clean[:3, :3] = b['world_rot']
            W_clean[:3, 3] = b['world_pos']
            b['inv_bind_mat'] = np.linalg.inv(W_clean)
            if b['parent'] >= 0:
                p = bones[b['parent']]
                P_clean = np.eye(4, dtype=np.float64)
                P_clean[:3, :3] = p['world_rot']
                P_clean[:3, 3] = p['world_pos']
                L_clean = np.linalg.inv(P_clean) @ W_clean
                b['local_pos'] = L_clean[:3, 3]
            else:
                b['local_pos'] = b['world_pos'].copy()

    write_pkmr_binary(out_pkmr_path, bones, raw_submeshes)


# ==============================================================================
# PART 2: Zero-Bone Static Non-Humanoid Mesh Generator & Auto-Rigger
# ==============================================================================
def create_unrigged_electro_spirit_beast_obj(obj_path, tex_path):
    """
    Procedurally sculpts a cute, distinctly NON-HUMANOID 6-appendage creature:
    '星电幻灵兽 (Electro-Astral Manta-Fox)' as a PURE UNRIGGED STATIC MESH (.obj)
    with ZERO bones, so `auto_rig_static_mesh_to_pkmr` can prove full automatic
    skeleton discovery + heat-falloff skinning weight generation!
    """
    verts = []
    uvs = []
    tris = []

    def add_ellipsoid_limb(p0, p1, r0, r1, rings=10, segs=14, uv_box=(0.05, 0.05, 0.45, 0.45), bulge=0.0):
        p0 = np.array(p0, dtype=np.float64)
        p1 = np.array(p1, dtype=np.float64)
        axis = p1 - p0
        length = max(np.linalg.norm(axis), 1e-5)
        d = axis / length
        up = np.array([0.0, 1.0, 0.0]) if abs(d[1]) < 0.9 else np.array([1.0, 0.0, 0.0])
        u_ax = np.cross(up, d); u_ax /= np.linalg.norm(u_ax)
        v_ax = np.cross(d, u_ax)

        base_idx = len(verts)
        for i in range(rings + 1):
            t = i / rings
            # Rounded hemisphere caps at t=0 and t=1
            profile = math.sin(t * math.pi)
            rad = (r0 * (1.0 - t) + r1 * t) * (0.22 + 0.78 * (profile ** 0.42)) + bulge * math.sin(t * math.pi)
            center = p0 + axis * t
            for j in range(segs + 1):
                s = j / segs
                ang = s * 2.0 * math.pi
                offset = (math.cos(ang) * u_ax + math.sin(ang) * v_ax) * rad
                verts.append(center + offset)
                uu = uv_box[0] + (uv_box[2] - uv_box[0]) * s
                vv = uv_box[1] + (uv_box[3] - uv_box[1]) * t
                uvs.append([uu, vv])

        for i in range(rings):
            for j in range(segs):
                a = base_idx + i * (segs + 1) + j
                b = a + 1
                c = a + (segs + 1)
                d_i = c + 1
                tris.append([a, c, b])
                tris.append([b, c, d_i])

    # 1. Plump Floating Astral Body + Cute Round Head Snout
    add_ellipsoid_limb([0.0, 0.06, -0.02], [0.0, 0.25, 0.01], 0.075, 0.088, 14, 20, (0.04, 0.05, 0.46, 0.48), bulge=0.028)
    add_ellipsoid_limb([0.0, 0.23, 0.00], [0.0, 0.37, 0.045], 0.082, 0.068, 12, 20, (0.52, 0.05, 0.96, 0.48), bulge=0.022)

    # 2. Twin Long Swept-Back Dragon-Rabbit Feeler Horns (Left +X, Right -X)
    for sx in (+1.0, -1.0):
        add_ellipsoid_limb([0.045 * sx, 0.34, 0.02], [0.165 * sx, 0.50, -0.05], 0.026, 0.009, 12, 12, (0.05, 0.55, 0.45, 0.95), bulge=0.004)

    # 3. Wide Manta-Ray / Fairy Gliding Wing-Fins (Non-humanoid lateral wings!)
    for sx in (+1.0, -1.0):
        add_ellipsoid_limb([0.065 * sx, 0.21, 0.01], [0.235 * sx, 0.25, 0.05], 0.034, 0.010, 12, 12, (0.55, 0.55, 0.95, 0.95), bulge=0.010)

    # 4. Cute Stubby Hover-Paws (Lower Left & Lower Right)
    for sx in (+1.0, -1.0):
        add_ellipsoid_limb([0.055 * sx, 0.11, 0.00], [0.078 * sx, 0.005, 0.045], 0.030, 0.022, 10, 12, (0.05, 0.05, 0.45, 0.45), bulge=0.005)

    # 5. Long Articulated Astral Comet Tail (-Z rear)
    add_ellipsoid_limb([0.0, 0.11, -0.06], [0.0, 0.17, -0.20], 0.034, 0.022, 10, 12, (0.05, 0.55, 0.45, 0.95))
    add_ellipsoid_limb([0.0, 0.165, -0.19], [0.0, 0.31, -0.31], 0.024, 0.040, 10, 12, (0.55, 0.55, 0.95, 0.95), bulge=0.012)

    verts = np.array(verts, dtype=np.float64)
    uvs = np.array(uvs, dtype=np.float64)
    tris = np.array(tris, dtype=np.int32)

    # Compute smooth vertex normals
    norms = np.zeros_like(verts)
    for t in tris:
        v0, v1, v2 = verts[t[0]], verts[t[1]], verts[t[2]]
        fn = np.cross(v1 - v0, v2 - v0)
        norms[t[0]] += fn
        norms[t[1]] += fn
        norms[t[2]] += fn
    nl = np.linalg.norm(norms, axis=1, keepdims=True)
    nl[nl < 1e-8] = 1.0
    norms /= nl

    # Save genuine unrigged static .obj file to disk
    os.makedirs(os.path.dirname(obj_path), exist_ok=True)
    with open(obj_path, 'w', encoding='utf-8') as f:
        f.write("# Unrigged Zero-Bone Non-Humanoid Creature Mesh (Electro-Astral Manta-Beast)\n")
        for v in verts:
            f.write(f"v {v[0]:.6f} {v[1]:.6f} {v[2]:.6f}\n")
        for uv in uvs:
            f.write(f"vt {uv[0]:.6f} {uv[1]:.6f}\n")
        for n in norms:
            f.write(f"vn {n[0]:.6f} {n[1]:.6f} {n[2]:.6f}\n")
        for t in tris:
            i0, i1, i2 = t[0] + 1, t[1] + 1, t[2] + 1
            f.write(f"f {i0}/{i0}/{i0} {i1}/{i1}/{i1} {i2}/{i2}/{i2}\n")

    # Paint a vibrant celestial cyan-gold spirit texture with cute glowing star eyes on Head UV region
    im = Image.new('RGBA', (512, 512), (38, 198, 235, 255))
    draw = ImageDraw.Draw(im)
    # Soft gradient bands & golden wing/horn tips
    for y in range(512):
        ratio = y / 511.0
        # Top half (0..255): body (left) & head (right)
        if y < 256:
            t = y / 255.0
            r = int(52 + 65 * (1.0 - t))
            g = int(205 + 38 * (1.0 - t))
            b = int(248)
            draw.line([(0, y), (511, y)], fill=(r, g, b, 255))
        else:
            # Bottom half (256..511): horns/tail (left) & wings (right) -> warm electric gold-violet!
            t = (y - 256) / 255.0
            r = int(68 + 187 * t)
            g = int(190 + 42 * t)
            b = int(245 - 165 * t)
            draw.line([(0, y), (511, y)], fill=(r, g, b, 255))

    # Cute anime eyes + rosy cheeks + smile on Head UV quadrant (x in 266..490, y in 26..245)
    # Note: In OpenGL/glTF UV, v=0.25 maps to y = 0.25*512 = 128; front (+Z) of head corresponds to angle ~ pi/4..3pi/4
    for ex in (352, 416):
        draw.ellipse([ex - 16, 118 - 20, ex + 16, 118 + 20], fill=(22, 24, 42, 255))
        draw.ellipse([ex - 6, 108 - 7, ex + 6, 108 + 7], fill=(255, 255, 255, 255))
        draw.ellipse([ex - 26, 146 - 10, ex + 26, 146 + 10], fill=(255, 118, 156, 255))
    draw.arc([372, 132, 396, 152], start=10, end=170, fill=(28, 30, 48, 255), width=4)

    os.makedirs(os.path.dirname(tex_path), exist_ok=True)
    im.save(tex_path)
    print(f"  [OBJ] Generated unrigged non-humanoid static mesh: {os.path.basename(obj_path)} ({len(verts)} verts, {len(tris)} tris)")


def load_static_obj(obj_path):
    v_raw, vt_raw, vn_raw = [], [], []
    vert_map = {}
    out_pos, out_norm, out_uv, out_idx = [], [], [], []

    with open(obj_path, 'r', encoding='utf-8') as f:
        for line in f:
            parts = line.strip().split()
            if not parts or parts[0].startswith('#'):
                continue
            if parts[0] == 'v':
                v_raw.append([float(parts[1]), float(parts[2]), float(parts[3])])
            elif parts[0] == 'vt':
                vt_raw.append([float(parts[1]), float(parts[2])])
            elif parts[0] == 'vn':
                vn_raw.append([float(parts[1]), float(parts[2]), float(parts[3])])
            elif parts[0] == 'f':
                face_ids = []
                for tok in parts[1:]:
                    if tok not in vert_map:
                        sp = tok.split('/')
                        vi = int(sp[0]) - 1
                        ti = (int(sp[1]) - 1) if len(sp) > 1 and sp[1] else 0
                        ni = (int(sp[2]) - 1) if len(sp) > 2 and sp[2] else 0
                        vert_map[tok] = len(out_pos)
                        out_pos.append(v_raw[vi])
                        out_uv.append(vt_raw[ti] if vt_raw else [0.5, 0.5])
                        out_norm.append(vn_raw[ni] if vn_raw else [0.0, 1.0, 0.0])
                    face_ids.append(vert_map[tok])
                for k in range(1, len(face_ids) - 1):
                    out_idx.extend([face_ids[0], face_ids[k], face_ids[k + 1]])

    return (np.array(out_pos, dtype=np.float64),
            np.array(out_norm, dtype=np.float64),
            np.array(out_uv, dtype=np.float64),
            np.array(out_idx, dtype=np.uint16))


def point_to_segment_dist_sq(pts, a, b):
    """Vectorized squared distance from N points `pts` to 3D bone segment `[a, b]`."""
    ab = b - a
    ab_len_sq = np.dot(ab, ab)
    if ab_len_sq < 1e-10:
        diff = pts - a
        return np.sum(diff * diff, axis=1)
    t = np.clip(np.dot(pts - a, ab) / ab_len_sq, 0.0, 1.0)
    proj = a[None, :] + t[:, None] * ab[None, :]
    diff = pts - proj
    return np.sum(diff * diff, axis=1)


def auto_rig_static_mesh_to_pkmr(obj_path, out_pkmr_path, target_height=0.50):
    """
    Automatic Non-Humanoid Skeleton & Skinning Generator:
    Takes a ZERO-BONE static mesh (.obj), discovers its trunk & extremity tips
    (horns/ears, lateral wings/arms, hind limbs, tail), builds a 25-bone hierarchy,
    computes smooth Laplacian-diffused 4-bone LBS weights, and writes `.pkmr`.
    """
    print(f"=== Auto-Rigging Zero-Bone Non-Humanoid Mesh: {os.path.basename(obj_path)} ===")
    pos, norm, uv, indices = load_static_obj(obj_path)

    # 1. Ground & Scale Normalization
    pmin = pos.min(axis=0)
    pmax = pos.max(axis=0)
    h = max(pmax[1] - pmin[1], 1e-4)
    scale = target_height / h
    cx = 0.5 * (pmin[0] + pmax[0])
    pos[:, 0] = (pos[:, 0] - cx) * scale
    pos[:, 1] = (pos[:, 1] - pmin[1]) * scale
    pos[:, 2] = pos[:, 2] * scale

    H = float(pos[:, 1].max())

    # 2. Automatic Morphological Extremity Discovery across 6 Spatial Regions
    def find_extremity(mask, score_fn, fallback):
        pts = pos[mask]
        if len(pts) < 4:
            return np.array(fallback, dtype=np.float64)
        scores = score_fn(pts)
        top_k = pts[np.argsort(scores)[-max(1, min(8, len(pts)//6)):]]
        return top_k.mean(axis=0)

    # Core spine landmarks
    waist_p  = np.array([0.0, H * 0.28, 0.00])
    hips_p   = np.array([0.0, H * 0.24, -0.01])
    spine1_p = np.array([0.0, H * 0.36, 0.005])
    spine2_p = np.array([0.0, H * 0.46, 0.012])
    head_p   = np.array([0.0, H * 0.56, 0.025])
    crown_p  = find_extremity((np.abs(pos[:, 0]) < H * 0.14) & (pos[:, 1] > H * 0.55) & (pos[:, 2] > -H * 0.05),
                              lambda p: p[:, 1] + 0.5 * p[:, 2], [0.0, H * 0.74, 0.04])

    # Upper Left/Right Horns / Ears
    l_ear_tip = find_extremity((pos[:, 0] > H * 0.08) & (pos[:, 1] > H * 0.65),
                               lambda p: p[:, 1] + 0.8 * p[:, 0], [0.15, H * 0.95, -0.04])
    r_ear_tip = np.array([-l_ear_tip[0], l_ear_tip[1], l_ear_tip[2]])

    # Mid Left/Right Wings / Front Limbs
    l_wing_tip = find_extremity((pos[:, 0] > H * 0.16) & (pos[:, 1] > H * 0.25) & (pos[:, 1] < H * 0.68),
                                lambda p: p[:, 0] + 0.2 * p[:, 2], [0.22, H * 0.48, 0.04])
    r_wing_tip = np.array([-l_wing_tip[0], l_wing_tip[1], l_wing_tip[2]])

    # Lower Left/Right Hind Paws
    l_foot_tip = find_extremity((pos[:, 0] > H * 0.05) & (pos[:, 1] < H * 0.20),
                                lambda p: -p[:, 1] + 0.5 * p[:, 0] + 0.4 * p[:, 2], [0.07, 0.01, 0.04])
    r_foot_tip = np.array([-l_foot_tip[0], l_foot_tip[1], l_foot_tip[2]])

    # Rear Multi-Segment Tail (-Z)
    tail_tip = find_extremity(pos[:, 2] < -H * 0.20,
                              lambda p: -p[:, 2] + 0.3 * p[:, 1], [0.0, H * 0.55, -0.30])

    # 3. Assemble Clean 27-Bone Hierarchical Tree
    bone_defs = []
    def add_bone(name, parent, wpos, role, side=0, cidx=0):
        idx = len(bone_defs)
        bone_defs.append({
            'name': name,
            'parent': parent,
            'world_pos': np.array(wpos, dtype=np.float64),
            'role': role,
            'side': side,
            'chain_idx': cidx,
            'world_rot': np.eye(3, dtype=np.float64)
        })
        return idx

    b_root   = add_bone('AutoRoot',   -1,       [0.0, 0.0, 0.0], ROLE_ROOT)
    b_waist  = add_bone('AutoWaist',  b_root,   waist_p,         ROLE_WAIST)
    b_hips   = add_bone('AutoHips',   b_waist,  hips_p,          ROLE_HIPS)
    b_spine1 = add_bone('AutoSpine1', b_waist,  spine1_p,        ROLE_SPINE1)
    b_spine2 = add_bone('AutoSpine2', b_spine1, spine2_p,        ROLE_SPINE2)
    b_head   = add_bone('AutoHead',   b_spine2, head_p,          ROLE_HEAD)
    add_bone('EndHead', b_head, crown_p, ROLE_END)

    # Left & Right 3-segment Ear/Horn chains
    for side, pfx, tip in ((+1, 'L', l_ear_tip), (-1, 'R', r_ear_tip)):
        base = head_p + np.array([0.045 * side, 0.06, -0.005])
        p_cur = b_head
        for k in range(3):
            pt = base + (tip - base) * (k / 3.0)
            p_cur = add_bone(f'{pfx}Ear{k+1}', p_cur, pt, ROLE_EAR, side, k)
        add_bone(f'End{pfx}Ear3', p_cur, tip, ROLE_END, side, 0)

    # Left & Right 3-segment Wing/Arm chains
    for side, pfx, tip in ((+1, 'L', l_wing_tip), (-1, 'R', r_wing_tip)):
        sh = spine2_p + np.array([0.055 * side, -0.02, 0.00])
        b_sh  = add_bone(f'{pfx}Shoulder', b_spine2, sh, ROLE_SHOULDER, side, 0)
        b_arm = add_bone(f'{pfx}Arm',      b_sh,     sh + (tip - sh) * 0.34, ROLE_UPPER_ARM, side, 0)
        b_fa  = add_bone(f'{pfx}ForeArm',  b_arm,    sh + (tip - sh) * 0.68, ROLE_FORE_ARM, side, 0)
        b_hd  = add_bone(f'{pfx}Hand',     b_fa,     sh + (tip - sh) * 0.90, ROLE_HAND, side, 0)
        add_bone(f'End{pfx}Hand', b_hd, tip, ROLE_END, side, 0)

    # Left & Right Hind Leg chains
    for side, pfx, tip in ((+1, 'L', l_foot_tip), (-1, 'R', r_foot_tip)):
        th = hips_p + np.array([0.052 * side, -0.02, 0.00])
        b_th = add_bone(f'{pfx}Thigh', b_hips, th, ROLE_THIGH, side, 0)
        b_lg = add_bone(f'{pfx}Leg',   b_th,   th + (tip - th) * 0.52, ROLE_SHIN, side, 0)
        b_ft = add_bone(f'{pfx}Foot',  b_lg,   tip, ROLE_FOOT, side, 0)
        add_bone(f'End{pfx}Foot', b_ft, tip + np.array([0.0, 0.0, 0.02]), ROLE_END, side, 0)

    # 3-segment Tail chain
    t_base = hips_p + np.array([0.0, -0.01, -0.05])
    t_mid  = 0.5 * (t_base + tail_tip) + np.array([0.0, -0.03, -0.03])
    b_t1 = add_bone('Tail1', b_hips, t_base, ROLE_TAIL, 0, 0)
    b_t2 = add_bone('Tail2', b_t1,   t_mid,  ROLE_TAIL, 0, 1)
    b_t3 = add_bone('Tail3', b_t2,   0.45 * t_mid + 0.55 * tail_tip, ROLE_TAIL, 0, 2)
    add_bone('EndTail3', b_t3, tail_tip, ROLE_END, 0, 0)

    # Compute local transforms & IBMs (all world_rot = Identity -> Character-space == Local-space!)
    for b in bone_defs:
        W = np.eye(4, dtype=np.float64)
        W[:3, 3] = b['world_pos']
        b['inv_bind_mat'] = np.linalg.inv(W)
        if b['parent'] >= 0:
            b['local_pos'] = b['world_pos'] - bone_defs[b['parent']]['world_pos']
        else:
            b['local_pos'] = b['world_pos'].copy()
        b['local_quat'] = np.array([0.0, 0.0, 0.0, 1.0], dtype=np.float64)

    # 4. Automatic Smooth 4-Bone Heat-Falloff Skinning + Laplacian Mesh Smoothing
    num_v = len(pos)
    num_b = len(bone_defs)
    children_map = {bi: [] for bi in range(num_b)}
    for bi, b in enumerate(bone_defs):
        if b['parent'] >= 0:
            children_map[b['parent']].append(bi)

    raw_weights = np.zeros((num_v, num_b), dtype=np.float64)
    for bi, b in enumerate(bone_defs):
        if b['role'] in (ROLE_ROOT, ROLE_WAIST, ROLE_END):
            continue
        p0 = b['world_pos']
        ch = children_map[bi]
        p1 = bone_defs[ch[0]]['world_pos'] if ch else p0
        d2 = point_to_segment_dist_sq(pos, p0, p1)
        # Adaptive falloff radius (tighter on delicate appendages, broader on torso)
        sigma = 0.038 if b['role'] in (ROLE_HIPS, ROLE_SPINE1, ROLE_SPINE2, ROLE_HEAD) else 0.022
        raw_weights[:, bi] = 1.0 / ((d2 + sigma * sigma) ** 2.2)

    # Build vertex adjacency from triangles for 3-pass Laplacian weight diffusion
    adj = [set() for _ in range(num_v)]
    tris = indices.reshape(-1, 3)
    for t in tris:
        a, b_i, c = int(t[0]), int(t[1]), int(t[2])
        adj[a].update((b_i, c))
        adj[b_i].update((a, c))
        adj[c].update((a, b_i))

    # Normalize before smoothing
    raw_weights /= np.maximum(raw_weights.sum(axis=1, keepdims=True), 1e-8)
    for _ in range(3):
        smoothed = raw_weights.copy()
        for vi in range(num_v):
            nbrs = list(adj[vi])
            if nbrs:
                smoothed[vi] = 0.55 * raw_weights[vi] + 0.45 * raw_weights[nbrs].mean(axis=0)
        raw_weights = smoothed

    # Keep top-4 bones per vertex & normalize to 1.0
    top4_idx = np.argsort(raw_weights, axis=1)[:, -4:][:, ::-1]
    top4_w = np.take_along_axis(raw_weights, top4_idx, axis=1)
    top4_w /= np.maximum(top4_w.sum(axis=1, keepdims=True), 1e-8)

    submeshes = [{
        'mat_slot': 0,
        'pos': pos,
        'norm': norm,
        'uv': uv,
        'joints': top4_idx.astype(np.uint8),
        'weights': top4_w.astype(np.float32),
        'indices': indices
    }]
    write_pkmr_binary(out_pkmr_path, bone_defs, submeshes)
    print(f"  [AUTO-RIG] Successfully generated {num_b} bones & smooth 4-bone weights for {os.path.basename(obj_path)}!")


def stage_pikachu_textures(raw_dir, out_tex_dir):
    os.makedirs(out_tex_dir, exist_ok=True)
    mapping = [
        ('images/pm0025_00_BodyA1.png',       'pika_body.png'),
        ('images/pm0025_00_BodyB1.png',       'pika_cheek.png'),
        ('images/pm0025_00_Mouth1.png',       'pika_mouth.png'),
        ('images/pm0025_00_Eye1.png',         'pika_eye.png'),
        ('images/pm0025_00_BodyANor.png',     'pika_body_nor.png'),
        ('images_shiny/pm0025_00_BodyA1.png', 'shiny_body.png'),
        ('images_shiny/pm0025_00_BodyB1.png', 'shiny_cheek.png'),
        ('images_shiny/pm0025_00_Mouth1.png', 'shiny_mouth.png'),
        ('images_shiny/pm0025_00_Eye1.png',   'shiny_eye.png'),
    ]
    for src_rel, dst_name in mapping:
        src = os.path.join(raw_dir, src_rel)
        dst = os.path.join(out_tex_dir, dst_name)
        shutil.copy2(src, dst)
    print(f"  [TEX] Staged {len(mapping)} Pikachu & Shiny textures into {out_tex_dir}")


def auto_rig_charizard_fbx_to_pkmr(raw_char_dir, out_pkmr_path, out_tex_dir):
    """
    Precision Component-Isolated Dragon Auto-Rigger for Charizard.fbx:
      - Imports `face_1` from `Charizard.fbx` via `bpy` in metric OpenGL Y-up space (+Y Up, +Z Fwd)
      - Separates connected mesh islands so Giant Dragon Wings (Mat 0 lateral islands),
        Head/Snout/Fangs/Eyes, Clawed Front Arms, Hind Legs + Foot Claws, and Long Tail
        receive 100% isolated, zero-bleed 4-bone LBS skinning weights!
      - Stages both Normal Orange Charizard and Shiny Black Charizard textures.
    """
    import bpy
    fbx_path = os.path.join(raw_char_dir, 'Charizard.fbx')
    print(f"=== Auto-Rigging Enemy Boss FBX: {os.path.basename(fbx_path)} ===")

    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.fbx(filepath=fbx_path)
    obj = bpy.data.objects['face_1']
    mesh = obj.data
    mesh.calc_loop_triangles()

    # Raw local coordinates * 0.01 are already metric Y-up (+Y Up 0..1.71m, +Z Forward snout, -Z Tail)!
    v_co = np.array([vt.co[:] for vt in mesh.vertices], dtype=np.float64) * 0.01
    v_no = np.array([vt.normal[:] for vt in mesh.vertices], dtype=np.float64)
    min_y = float(v_co[:, 1].min())
    v_co[:, 1] -= min_y  # Ground feet strictly at Y = 0.000m

    # Find connected components across original mesh vertices per material so wings/head/claws never bleed!
    num_orig_v = len(v_co)
    adj_orig = [set() for _ in range(num_orig_v)]
    v_mat_mask = np.zeros((num_orig_v, 3), dtype=bool)
    for p in mesh.polygons:
        mi = p.material_index
        vs = list(p.vertices)
        for vi in vs:
            if 0 <= mi < 3:
                v_mat_mask[vi, mi] = True
        for k in range(len(vs)):
            a, b_i = vs[k], vs[(k + 1) % len(vs)]
            adj_orig[a].add(b_i)
            adj_orig[b_i].add(a)

    comp_id = np.full(num_orig_v, -1, dtype=np.int32)
    comp_list = []
    for vi in range(num_orig_v):
        if comp_id[vi] < 0:
            cid = len(comp_list)
            st = [vi]
            comp_id[vi] = cid
            members = []
            while st:
                u = st.pop()
                members.append(u)
                for w in adj_orig[u]:
                    if comp_id[w] < 0:
                        comp_id[w] = cid
                        st.append(w)
            comp_list.append(members)

    # Construct 29-Bone Winged-Dragon Hierarchical Skeleton
    bone_defs = []
    def add_bone(name, parent, wpos, role, side=0, cidx=0):
        idx = len(bone_defs)
        p_adj = np.array(wpos, dtype=np.float64)
        if idx > 0:
            p_adj[1] -= min_y
        bone_defs.append({
            'name': name,
            'parent': parent,
            'world_pos': p_adj,
            'role': role,
            'side': side,
            'chain_idx': cidx,
            'world_rot': np.eye(3, dtype=np.float64)
        })
        return idx

    b_root   = add_bone('CharRoot',   -1,       [0.0, 0.0,   0.0],    ROLE_ROOT)
    b_waist  = add_bone('CharWaist',  b_root,   [0.0, 0.45,  0.02],   ROLE_WAIST)
    b_hips   = add_bone('CharHips',   b_waist,  [0.0, 0.42, -0.04],   ROLE_HIPS)
    b_spine1 = add_bone('CharChest',  b_waist,  [0.0, 0.84,  0.08],   ROLE_SPINE1)
    b_spine2 = add_bone('CharNeck',   b_spine1, [0.0, 1.05,  0.21],   ROLE_SPINE2)
    b_head   = add_bone('CharHead',   b_spine2, [0.0, 1.28,  0.37],   ROLE_HEAD)
    add_bone('EndHead', b_head, [0.0, 1.265, 0.845], ROLE_END)  # Exact Snout/Mouth Flame Emitter!

    # Left (+1) & Right (-1) 3-Segment Giant Dragon Wings (mapped to ROLE_EAR chain 0..2 for independent wing beats!)
    wing_bones = {+1: [], -1: []}
    for side, pfx in ((+1, 'L'), (-1, 'R')):
        w1 = add_bone(f'{pfx}Wing1', b_spine1, [0.128 * side, 0.935, -0.146], ROLE_EAR, side, 0)
        w2 = add_bone(f'{pfx}Wing2', w1,       [0.526 * side, 1.588,  0.058], ROLE_EAR, side, 1)
        w3 = add_bone(f'{pfx}Wing3', w2,       [0.880 * side, 1.260, -0.160], ROLE_EAR, side, 2)
        add_bone(f'End{pfx}Wing', w3,          [1.186 * side, 0.951, -0.357], ROLE_END, side, 0)
        wing_bones[side] = [w1, w2, w3]

    # Left (+1) & Right (-1) Clawed Dragon Arms
    arm_bones = {+1: [], -1: []}
    for side, pfx in ((+1, 'L'), (-1, 'R')):
        sh = add_bone(f'{pfx}Shoulder', b_spine1, [0.210 * side, 0.830, 0.060], ROLE_SHOULDER,  side, 0)
        ar = add_bone(f'{pfx}Arm',      sh,       [0.255 * side, 0.790, 0.068], ROLE_UPPER_ARM, side, 0)
        fa = add_bone(f'{pfx}ForeArm',  ar,       [0.325 * side, 0.720, 0.090], ROLE_FORE_ARM,  side, 0)
        hd = add_bone(f'{pfx}Hand',     fa,       [0.405 * side, 0.625, 0.190], ROLE_HAND,      side, 0)
        add_bone(f'End{pfx}Hand', hd,             [0.455 * side, 0.580, 0.275], ROLE_END,       side, 0)
        arm_bones[side] = [sh, ar, fa, hd]

    # Left (+1) & Right (-1) Hind Legs & Feet
    leg_bones = {+1: [], -1: []}
    foot_bone = {}
    for side, pfx in ((+1, 'L'), (-1, 'R')):
        th = add_bone(f'{pfx}Thigh', b_hips, [0.335 * side, 0.462, 0.080], ROLE_THIGH, side, 0)
        lg = add_bone(f'{pfx}Leg',   th,     [0.320 * side, 0.255, 0.030], ROLE_SHIN,  side, 0)
        ft = add_bone(f'{pfx}Foot',  lg,     [0.415 * side, 0.050, 0.085], ROLE_FOOT,  side, 0)
        add_bone(f'End{pfx}Foot', ft,        [0.440 * side, 0.025, 0.220], ROLE_END,   side, 0)
        leg_bones[side] = [th, lg, ft]
        foot_bone[side] = ft

    # 3-Segment Long Flaming Tail + Exact Tail-Flame Tip Anchor (`EndTail3`)
    b_t1 = add_bone('Tail1', b_hips, [0.0, 0.480, -0.320], ROLE_TAIL, 0, 0)
    b_t2 = add_bone('Tail2', b_t1,   [0.0, 0.175, -0.880], ROLE_TAIL, 0, 1)
    b_t3 = add_bone('Tail3', b_t2,   [0.0, 0.098, -1.520], ROLE_TAIL, 0, 2)
    add_bone('EndTail3', b_t3,       [0.0, 0.112, -2.209], ROLE_END,  0, 0)
    tail_bones = [b_t1, b_t2, b_t3]

    # Compute local transforms & IBMs
    for b in bone_defs:
        W = np.eye(4, dtype=np.float64)
        W[:3, 3] = b['world_pos']
        b['inv_bind_mat'] = np.linalg.inv(W)
        if b['parent'] >= 0:
            b['local_pos'] = b['world_pos'] - bone_defs[b['parent']]['world_pos']
        else:
            b['local_pos'] = b['world_pos'].copy()
        b['local_quat'] = np.array([0.0, 0.0, 0.0, 1.0], dtype=np.float64)

    num_b = len(bone_defs)
    children_map = {bi: [] for bi in range(num_b)}
    for bi, b in enumerate(bone_defs):
        if b['parent'] >= 0:
            children_map[b['parent']].append(bi)

    # Precompute segment endpoints & heat falloff per bone
    bone_segs = {}
    for bi, b in enumerate(bone_defs):
        if b['role'] in (ROLE_ROOT, ROLE_WAIST, ROLE_END):
            continue
        p0 = b['world_pos']
        ch = children_map[bi]
        p1 = bone_defs[ch[0]]['world_pos'] if ch else p0
        bone_segs[bi] = (p0, p1)

    # Assign clean component-isolated bone weights on original vertices
    orig_weights = np.zeros((num_orig_v, num_b), dtype=np.float64)
    body_bone_set = ([b_hips, b_spine1, b_spine2, b_head] +
                     arm_bones[+1] + arm_bones[-1] +
                     leg_bones[+1] + leg_bones[-1] + tail_bones)

    for members in comp_list:
        pts = v_co[members]
        pmin_c = pts.min(axis=0)
        pmax_c = pts.max(axis=0)
        cx_c   = float(pts[:, 0].mean())

        # Classify each disconnected mesh island!
        if len(members) <= 24 and pmax_c[1] < 0.18:
            # Individual Left or Right Foot Claw -> 100% rigid with LFoot / RFoot!
            s = +1 if cx_c >= 0.0 else -1
            orig_weights[members, foot_bone[s]] = 1.0
            continue
        if v_mat_mask[members[0], 1] or (len(members) <= 80 and pmin_c[1] > 1.15 and pmin_c[2] > 0.45):
            # Left/Right Eyes, Tongue, and Fangs -> 100% rigid with CharHead!
            orig_weights[members, b_head] = 1.0
            continue
        if v_mat_mask[members[0], 0] and abs(cx_c) > 0.25 and pmax_c[2] < 0.25:
            # Left or Right Giant Dragon Wing Island -> ONLY Spine1 + Wing1/2/3 (zero bleed onto arms/legs/head!)
            s = +1 if cx_c > 0.0 else -1
            allowed = [b_spine1] + wing_bones[s]
            for bi in allowed:
                p0, p1 = bone_segs[bi]
                d2 = point_to_segment_dist_sq(pts, p0, p1)
                sigma = 0.055 if bi == b_spine1 else 0.085
                w = 1.0 / ((d2 + sigma * sigma) ** 2.0)
                if bi == b_spine1:
                    # Only anchor the inner root seam near the back!
                    w *= np.where(np.abs(pts[:, 0]) < 0.22, 1.5, 0.04)
                orig_weights[members, bi] = w
            continue
        if v_mat_mask[members[0], 0] and pmin_c[1] > 1.10 and pmax_c[2] > 0.60:
            # Head/Snout/Horns island -> Head + smooth neck blend into Spine2!
            for bi in (b_head, b_spine2):
                p0, p1 = bone_segs[bi]
                d2 = point_to_segment_dist_sq(pts, p0, p1)
                sigma = 0.08
                w = 1.0 / ((d2 + sigma * sigma) ** 2.2)
                if bi == b_spine2:
                    w *= np.where(pts[:, 2] < 0.46, 0.85, 0.02)
                orig_weights[members, bi] = w
            continue

        # Main Torso + Neck + Arms + Hind Legs + Long Tail island (`Mat 2`)
        for bi in body_bone_set:
            p0, p1 = bone_segs[bi]
            d2 = point_to_segment_dist_sq(pts, p0, p1)
            role = bone_defs[bi]['role']
            bside = bone_defs[bi]['side']
            sigma = 0.095 if role in (ROLE_HIPS, ROLE_SPINE1, ROLE_SPINE2) else 0.052
            w = 1.0 / ((d2 + sigma * sigma) ** 2.2)
            if bside == +1:
                w *= np.where(pts[:, 0] > -0.02, 1.0, 0.0)
            elif bside == -1:
                w *= np.where(pts[:, 0] <  0.02, 1.0, 0.0)
            if role == ROLE_TAIL:
                w *= np.where(pts[:, 2] < -0.08, 1.4, 0.02)
            orig_weights[members, bi] = w

    # Normalize & run 3-pass Laplacian smoothing strictly within connected islands
    orig_weights /= np.maximum(orig_weights.sum(axis=1, keepdims=True), 1e-8)
    for _ in range(3):
        sm_w = orig_weights.copy()
        for vi in range(num_orig_v):
            # Keep eyes, fangs, tongue & foot claws 100% rigid
            if np.max(orig_weights[vi]) > 0.999 and len(adj_orig[vi]) < 20:
                continue
            nbrs = list(adj_orig[vi])
            if nbrs:
                sm_w[vi] = 0.60 * orig_weights[vi] + 0.40 * orig_weights[nbrs].mean(axis=0)
        orig_weights = sm_w

    top4_idx = np.argsort(orig_weights, axis=1)[:, -4:][:, ::-1].astype(np.uint8)
    top4_w   = np.take_along_axis(orig_weights, top4_idx, axis=1)
    top4_w  /= np.maximum(top4_w.sum(axis=1, keepdims=True), 1e-8)
    top4_w   = top4_w.astype(np.float32)

    # Map FBX material index -> PKMR mat_slot & integer V-tile shift:
    #   FBX Mat 2 (BodyA1) -> slot 0, v_shift =  0.0
    #   FBX Mat 0 (BodyB1) -> slot 1, v_shift = +1.0
    #   FBX Mat 1 (Eye1)   -> slot 3, v_shift = +2.0 (lands cleanly in Row 0 [0.084..0.180]!)
    fbx_to_slot = {
        2: (0, 0.0),
        0: (1, 1.0),
        1: (3, 2.0),
    }
    uv_data = mesh.uv_layers.active.data

    submeshes = []
    for fbx_mi in (2, 0, 1):
        slot_id, v_off = fbx_to_slot[fbx_mi]
        vert_dedup = {}
        sm_pos, sm_norm, sm_uv, sm_j, sm_w, sm_idx = [], [], [], [], [], []

        for tri in mesh.loop_triangles:
            if tri.material_index != fbx_mi:
                continue
            tri_out = []
            for v_i, l_i in zip(tri.vertices, tri.loops):
                raw_uv = uv_data[l_i].uv
                u_val = round(float(raw_uv[0]), 5)
                v_val = round(float(1.0 - raw_uv[1] + v_off), 5)
                key = (int(v_i), u_val, v_val)
                if key not in vert_dedup:
                    vert_dedup[key] = len(sm_pos)
                    sm_pos.append(v_co[v_i])
                    sm_norm.append(v_no[v_i])
                    sm_uv.append([u_val, v_val])
                    sm_j.append(top4_idx[v_i])
                    sm_w.append(top4_w[v_i])
                tri_out.append(vert_dedup[key])
            sm_idx.extend(tri_out)

        submeshes.append({
            'mat_slot': slot_id,
            'pos': np.array(sm_pos, dtype=np.float32),
            'norm': np.array(sm_norm, dtype=np.float32),
            'uv': np.array(sm_uv, dtype=np.float32),
            'joints': np.array(sm_j, dtype=np.uint8),
            'weights': np.array(sm_w, dtype=np.float32),
            'indices': np.array(sm_idx, dtype=np.uint16),
        })

    write_pkmr_binary(out_pkmr_path, bone_defs, submeshes)

    os.makedirs(out_tex_dir, exist_ok=True)
    char_tex_map = [
        ('BodyA1_0.png', 'charizard_body_a.png'),
        ('BodyB1_0.png', 'charizard_body_b.png'),
        ('Eye1_0.png',   'charizard_eye.png'),
        ('BodyA1_1.png', 'charizard_shiny_a.png'),
        ('BodyB1_1.png', 'charizard_shiny_b.png'),
        ('Eye1_1.png',   'charizard_shiny_eye.png'),
    ]
    for src_fn, dst_fn in char_tex_map:
        src_p = os.path.join(raw_char_dir, src_fn)
        if os.path.exists(src_p):
            shutil.copy2(src_p, os.path.join(out_tex_dir, dst_fn))
    print(f"  [CHARIZARD] Auto-rigged {len(bone_defs)} dragon bones & staged 6 Charizard textures!")


def main():
    proj_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

    # Custom CLI mode for arbitrary user model
    if len(sys.argv) >= 3:
        in_file = sys.argv[1]
        out_file = sys.argv[2]
        if in_file.lower().endswith('.glb'):
            export_glb_to_pkmr(in_file, out_file)
        else:
            auto_rig_static_mesh_to_pkmr(in_file, out_file)
        return

    raw_pika = os.path.join(proj_root, 'raw_pikachu', 'Pikachu')
    raw_char = os.path.join(proj_root, 'raw_charizard')
    assets_models = os.path.join(proj_root, 'android', 'app', 'src', 'main', 'assets', 'models')
    assets_tex = os.path.join(proj_root, 'android', 'app', 'src', 'main', 'assets', 'textures')

    # 1. Export Male & Female Rigged Pikachu GLBs -> .pkmr
    export_glb_to_pkmr(os.path.join(raw_pika, 'PikachuM.glb'), os.path.join(assets_models, 'pikachu_m.pkmr'))
    export_glb_to_pkmr(os.path.join(raw_pika, 'PikachuF.glb'), os.path.join(assets_models, 'pikachu_f.pkmr'))

    # 2. Stage Normal & Shiny Pikachu Texture Atlases
    stage_pikachu_textures(raw_pika, assets_tex)

    # 3. Generate Zero-Bone Non-Humanoid Creature (.obj) & Auto-Rig -> .pkmr
    unrigged_obj = os.path.join(proj_root, 'raw_nonhumanoid', 'electro_spirit_unrigged.obj')
    spirit_tex = os.path.join(assets_tex, 'spirit_body.png')
    create_unrigged_electro_spirit_beast_obj(unrigged_obj, spirit_tex)
    auto_rig_static_mesh_to_pkmr(unrigged_obj, os.path.join(assets_models, 'spirit_beast.pkmr'))

    # 4. Auto-Rig Enemy Boss Charizard.fbx -> charizard.pkmr + Normal & Shiny Textures!
    if os.path.exists(os.path.join(raw_char, 'Charizard.fbx')):
        auto_rig_charizard_fbx_to_pkmr(raw_char, os.path.join(assets_models, 'charizard.pkmr'), assets_tex)


if __name__ == '__main__':
    main()
