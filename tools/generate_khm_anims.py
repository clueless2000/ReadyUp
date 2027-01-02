"""
generate_khm_anims.py
Generates custom High Ready and High Port .khm animations for Door Kickers 2
directly from native data/animations/khm/data_store.zip animations using
exact 2-bone analytical arm IK so hands remain locked to grip & handguard.

Outputs 11 .khm files under Ready Up/animations/khm/high_ready/:
  - rifle_idle_high_ready.khm
  - rifle_walk_high_ready.khm
  - rifle_lower_high_ready.khm
  - rifle_idle_high_port.khm
  - rifle_walk_high_port.khm
  - rifle_lower_high_port.khm
  - pistol_idle_high_ready.khm
  - pistol_walk_high_ready.khm
  - pistol_lower_high_ready.khm
  - rifle_tac_sprint.khm
  - pistol_tac_sprint.khm
"""

import math
import os
import struct
import zipfile
from pathlib import Path

DK2_ROOT = Path(r"C:\SteamLibrary\steamapps\common\DoorKickers2")
DATA_STORE_ZIP = DK2_ROOT / "data" / "animations" / "khm" / "data_store.zip"
MODEL_KHM = DK2_ROOT / "data" / "models" / "humans" / "enemy_1.khm"
OUT_DIR = Path(__file__).resolve().parent.parent / "animations" / "khm" / "high_ready"

# --- Vector & Quaternion Math (qx, qy, qz, qw) ---

def v_add(a, b): return (a[0]+b[0], a[1]+b[1], a[2]+b[2])
def v_sub(a, b): return (a[0]-b[0], a[1]-b[1], a[2]-b[2])
def v_mul(a, s): return (a[0]*s, a[1]*s, a[2]*s)
def v_dot(a, b): return a[0]*b[0] + a[1]*b[1] + a[2]*b[2]
def v_cross(a, b): return (a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0])
def v_len(a): return math.sqrt(v_dot(a, a))
def v_norm(a):
    l = v_len(a)
    return (a[0]/l, a[1]/l, a[2]/l) if l > 1e-8 else (0.0, 0.0, 0.0)
def v_lerp(a, b, t): return (a[0]+(b[0]-a[0])*t, a[1]+(b[1]-a[1])*t, a[2]+(b[2]-a[2])*t)

def q_norm(q):
    l = math.sqrt(q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3])
    return (q[0]/l, q[1]/l, q[2]/l, q[3]/l) if l > 1e-8 else (0.0, 0.0, 0.0, 1.0)

def q_conj(q): return (-q[0], -q[1], -q[2], q[3])

def q_mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (
        aw*bx + ax*bw + ay*bz - az*by,
        aw*by - ax*bz + ay*bw + az*bx,
        aw*bz + ax*by - ay*bx + az*bw,
        aw*bw - ax*bx - ay*by - az*bz,
    )

def q_rot(q, v):
    vx, vy, vz = v
    qx, qy, qz, qw = q
    tx = 2.0 * (qy*vz - qz*vy)
    ty = 2.0 * (qz*vx - qx*vz)
    tz = 2.0 * (qx*vy - qy*vx)
    return (
        vx + qw*tx + (qy*tz - qz*ty),
        vy + qw*ty + (qz*tx - qx*tz),
        vz + qw*tz + (qx*ty - qy*tx),
    )

def q_from_axis_angle(axis, deg):
    ax, ay, az = v_norm(axis)
    half = math.radians(deg) * 0.5
    s = math.sin(half)
    return q_norm((ax*s, ay*s, az*s, math.cos(half)))

def q_from_two_vecs(u, v):
    u = v_norm(u)
    v = v_norm(v)
    d = max(-1.0, min(1.0, v_dot(u, v)))
    if d > 0.999999:
        return (0.0, 0.0, 0.0, 1.0)
    if d < -0.999999:
        ortho = v_cross((1.0, 0.0, 0.0), u)
        if v_len(ortho) < 1e-4:
            ortho = v_cross((0.0, 1.0, 0.0), u)
        return q_from_axis_angle(ortho, 180.0)
    c = v_cross(u, v)
    return q_norm((c[0], c[1], c[2], 1.0 + d))

def q_slerp(a, b, t):
    ax, ay, az, aw = q_norm(a)
    bx, by, bz, bw = q_norm(b)
    dot = ax*bx + ay*by + az*bz + aw*bw
    if dot < 0.0:
        bx, by, bz, bw = -bx, -by, -bz, -bw
        dot = -dot
    if dot > 0.9995:
        return q_norm((ax+(bx-ax)*t, ay+(by-ay)*t, az+(bz-az)*t, aw+(bw-aw)*t))
    theta = math.acos(max(-1.0, min(1.0, dot)))
    s0 = math.sin((1.0 - t) * theta) / math.sin(theta)
    s1 = math.sin(t * theta) / math.sin(theta)
    return q_norm((ax*s0+bx*s1, ay*s0+by*s1, az*s0+bz*s1, aw*s0+bw*s1))

def q_from_basis(bx, by, bz):
    # Columns bx, by, bz -> rotation matrix -> quaternion (qx, qy, qz, qw)
    m00, m01, m02 = bx[0], by[0], bz[0]
    m10, m11, m12 = bx[1], by[1], bz[1]
    m20, m21, m22 = bx[2], by[2], bz[2]
    tr = m00 + m11 + m22
    if tr > 0.0:
        s = math.sqrt(tr + 1.0) * 2.0
        w = 0.25 * s
        x = (m21 - m12) / s
        y = (m02 - m20) / s
        z = (m10 - m01) / s
    elif m00 > m11 and m00 > m22:
        s = math.sqrt(1.0 + m00 - m11 - m22) * 2.0
        w = (m21 - m12) / s
        x = 0.25 * s
        y = (m01 + m10) / s
        z = (m02 + m20) / s
    elif m11 > m22:
        s = math.sqrt(1.0 + m11 - m00 - m22) * 2.0
        w = (m02 - m20) / s
        x = (m01 + m10) / s
        y = 0.25 * s
        z = (m12 + m21) / s
    else:
        s = math.sqrt(1.0 + m22 - m00 - m11) * 2.0
        w = (m10 - m01) / s
        x = (m02 + m20) / s
        y = (m12 + m21) / s
        z = 0.25 * s
    return q_norm((x, y, z, w))

# --- KHM I/O ---

def load_bone_parents():
    md = MODEL_KHM.read_bytes()
    parents = {}
    order = []
    off = 0x9
    for i in range(43):
        name = md[off:off+48].split(b"\x00")[0].decode("ascii", errors="replace")
        idx, par = struct.unpack_from("<2i", md, off + 48)
        parents[name] = par
        order.append((idx, par, name))
        off += 184
    # Prop_R parent is Bip001 R Hand (index 31)
    parents["Prop_R"] = 31
    return parents, order

def read_khm(z, rel_path):
    d = z.read(rel_path)
    magic, ver, flags, nbones, u16, dur, nframes = struct.unpack_from("<4sIIIIfI", d, 0)
    assert magic == b"KHM\x00" and ver == 101
    off = 28
    bones = []
    for _ in range(nbones):
        bid = struct.unpack_from("<I", d, off)[0]
        bn = d[off+4:off+52].split(b"\x00")[0].decode("ascii", errors="replace")
        bones.append((bid, bn))
        off += 52
    tr = []
    for b in range(nbones):
        frames = []
        for f in range(nframes):
            vals = struct.unpack_from("<10f", d, off + (b * nframes + f) * 40)
            frames.append([vals[0:4], vals[4:7], vals[7:10]])  # [q, p, s]
        tr.append(frames)
    tail = d[off + nbones * nframes * 40:]
    return {
        "flags": flags,
        "u16": u16,
        "dur": dur,
        "nframes": nframes,
        "bones": bones,
        "tr": tr,
        "tail": tail if tail else b"\x00",
    }

def write_khm(out_path, anim):
    bones = anim["bones"]
    tr = anim["tr"]
    nbones = len(bones)
    nframes = anim["nframes"]
    # Enforce quaternion hemisphere continuity across consecutive frames
    for b in range(nbones):
        prev_q = None
        for f in range(nframes):
            q = q_norm(tr[b][f][0])
            if prev_q is not None and (q[0]*prev_q[0] + q[1]*prev_q[1] + q[2]*prev_q[2] + q[3]*prev_q[3]) < 0.0:
                q = (-q[0], -q[1], -q[2], -q[3])
            tr[b][f][0] = q
            prev_q = q
    buf = bytearray()
    buf += struct.pack("<4sIIIIfI", b"KHM\x00", 101, anim["flags"], nbones, anim["u16"], anim["dur"], nframes)
    for bid, bn in bones:
        raw_name = bn.encode("ascii")[:47].ljust(48, b"\x00")
        buf += struct.pack("<I", bid) + raw_name
    for b in range(nbones):
        for f in range(nframes):
            q, p, s = tr[b][f]
            buf += struct.pack("<10f", q[0], q[1], q[2], q[3], p[0], p[1], p[2], s[0], s[1], s[2])
    buf += anim["tail"]
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(bytes(buf))

def clone_anim(anim):
    return {
        "flags": anim["flags"],
        "u16": anim["u16"],
        "dur": anim["dur"],
        "nframes": anim["nframes"],
        "bones": list(anim["bones"]),
        "tr": [[ [f[0], f[1], f[2]] for f in bone_frames ] for bone_frames in anim["tr"]],
        "tail": anim["tail"],
    }

def compute_fk(bones, tr, frame_idx, parents, bone_order):
    wp, wq = {}, {}
    for i, (_, bn) in enumerate(bones):
        q, p, _ = tr[i][frame_idx]
        par_id = parents.get(bn, -1)
        par_name = bone_order[par_id][2] if 0 <= par_id < len(bone_order) else None
        if par_name and par_name in wq:
            pq, pp = wq[par_name], wp[par_name]
            wp[bn] = v_add(pp, q_rot(pq, p))
            wq[bn] = q_norm(q_mul(pq, q))
        else:
            wp[bn] = p
            wq[bn] = q_norm(q)
    return wp, wq

def left_twist_x(q):
    """
    Decompose quaternion q = q_tw * q_sw where q_tw is a pure axial rotation
    around Forearm's local +X bone axis (pronation/supination) and q_sw has
    zero +X twist component (pure anatomical wrist flexion/extension/deviation).
    """
    l = math.hypot(q[0], q[3])
    if l < 1e-8:
        q_tw = (0.0, 0.0, 0.0, 1.0)
    else:
        q_tw = (q[0] / l, 0.0, 0.0, q[3] / l)
    q_sw = q_norm(q_mul(q_conj(q_tw), q))
    return q_tw, q_sw

def solve_two_bone_arm_ik(bones, tr, frame_idx, parents, bone_order, side, target_hand_pos, target_hand_q, pole_dir_world, ref_hand_local_q=None):
    """
    Analytical 2-bone IK for L or R arm (UpperArm -> Forearm -> Hand).
    Preserves exact bone lengths, transfers axial forearm pronation/supination
    roll onto Forearm (so the wrist never twists unnaturally), and updates
    local quaternions of UpperArm, Forearm, and Hand.
    """
    b_clav = f"Bip001 {side} Clavicle"
    b_up   = f"Bip001 {side} UpperArm"
    b_fore = f"Bip001 {side} Forearm"
    b_hand = f"Bip001 {side} Hand"

    name_to_i = {bn: i for i, (_, bn) in enumerate(bones)}
    i_up, i_fore, i_hand = name_to_i[b_up], name_to_i[b_fore], name_to_i[b_hand]

    wp, wq = compute_fk(bones, tr, frame_idx, parents, bone_order)

    p_sh = wp[b_up]
    p_el = wp[b_fore]
    p_ha = wp[b_hand]

    L1 = v_len(v_sub(p_el, p_sh))
    L2 = v_len(v_sub(p_ha, p_el))

    to_target = v_sub(target_hand_pos, p_sh)
    dist = v_len(to_target)
    max_reach = (L1 + L2) * 0.995
    min_reach = abs(L1 - L2) + 0.02
    clamped = max(min_reach, min(max_reach, dist))
    dir_t = v_norm(to_target)

    # Law of cosines for elbow position
    cos_a = max(-1.0, min(1.0, (L1*L1 + clamped*clamped - L2*L2) / (2.0 * L1 * clamped)))
    sin_a = math.sqrt(max(0.0, 1.0 - cos_a*cos_a))

    # Pole vector orthogonalized to dir_t
    pole = v_sub(pole_dir_world, v_mul(dir_t, v_dot(pole_dir_world, dir_t)))
    if v_len(pole) < 1e-5:
        pole = v_cross(dir_t, (0.0, 1.0, 0.0))
    pole = v_norm(pole)

    desired_el = v_add(p_sh, v_add(v_mul(dir_t, L1 * cos_a), v_mul(pole, L1 * sin_a)))
    desired_ha = v_add(p_sh, v_mul(dir_t, clamped))

    # 1. Rotate UpperArm so its local Forearm direction points to desired_el
    cur_u_dir = v_norm(v_sub(p_el, p_sh))
    des_u_dir = v_norm(v_sub(desired_el, p_sh))
    dq_u = q_from_two_vecs(cur_u_dir, des_u_dir)
    new_wq_up = q_norm(q_mul(dq_u, wq[b_up]))

    # Twist UpperArm minimally around des_u_dir so Forearm bend plane matches pole
    cur_f_dir_after = q_rot(dq_u, v_norm(v_sub(p_ha, p_el)))
    des_f_dir = v_norm(v_sub(desired_ha, desired_el))
    proj_cur = v_sub(cur_f_dir_after, v_mul(des_u_dir, v_dot(cur_f_dir_after, des_u_dir)))
    proj_des = v_sub(des_f_dir, v_mul(des_u_dir, v_dot(des_f_dir, des_u_dir)))
    if v_len(proj_cur) > 1e-4 and v_len(proj_des) > 1e-4:
        dq_twist = q_from_two_vecs(v_norm(proj_cur), v_norm(proj_des))
        new_wq_up = q_norm(q_mul(dq_twist, new_wq_up))

    # Convert UpperArm world quat -> local quat under Clavicle
    wq_clav = wq[b_clav]
    tr[i_up][frame_idx][0] = q_norm(q_mul(q_conj(wq_clav), new_wq_up))

    # Recompute FK for Forearm
    wp2, wq2 = compute_fk(bones, tr, frame_idx, parents, bone_order)
    cur_f_dir2 = v_norm(v_sub(wp2[b_hand], wp2[b_fore]))
    des_f_dir2 = v_norm(v_sub(desired_ha, wp2[b_fore]))
    dq_f = q_from_two_vecs(cur_f_dir2, des_f_dir2)
    new_wq_fore = q_norm(q_mul(dq_f, wq2[b_fore]))

    # Distribute axial pronation/supination roll onto Forearm around its local +X bone axis
    # so Hand retains natural wrist posture (zero axial twist dumped into the wrist joint).
    if ref_hand_local_q is not None:
        q_hand_raw = q_norm(q_mul(q_conj(new_wq_fore), target_hand_q))
        q_delta = q_norm(q_mul(q_hand_raw, q_conj(ref_hand_local_q)))
        q_tw, _ = left_twist_x(q_delta)
        new_wq_fore = q_norm(q_mul(new_wq_fore, q_tw))

    tr[i_fore][frame_idx][0] = q_norm(q_mul(q_conj(wq2[b_up]), new_wq_fore))

    # Set Hand local quat to hit target_hand_q exactly (pure anatomical bend only)
    tr[i_hand][frame_idx][0] = q_norm(q_mul(q_conj(new_wq_fore), target_hand_q))

def build_prop_target(pos, pitch_deg, yaw_deg, roll_deg):
    """
    Construct Prop_R world orientation:
      Local +X = barrel forward (starts along world +Z)
      Local +Y = weapon top     (starts along world +Y)
      Local +Z = weapon right   (starts along world -X)
    pitch_deg > 0 raises muzzle UP (+Y).
    yaw_deg > 0 turns muzzle LEFT (+X, across chest); yaw_deg < 0 turns muzzle RIGHT (-X, outboard).
    roll_deg > 0 cants weapon top outboard/right (-X, away from face/NVGs).
    """
    q_base = q_from_basis((0.0, 0.0, 1.0), (0.0, 1.0, 0.0), (-1.0, 0.0, 0.0))
    q_yaw = q_from_axis_angle((0.0, 1.0, 0.0), yaw_deg)
    # Pitch up around weapon right (-X in world before yaw, i.e., world -X -> +pitch raises +Z toward +Y)
    q_pitch = q_from_axis_angle((-1.0, 0.0, 0.0), pitch_deg)
    q_roll = q_from_axis_angle((0.0, 0.0, 1.0), roll_deg)
    q_rot_world = q_norm(q_mul(q_yaw, q_mul(q_pitch, q_roll)))
    return pos, q_norm(q_mul(q_rot_world, q_base))

def apply_pose_to_frame(anim, frame_idx, ref_offsets, parents, bone_order, prop_pos, prop_q, r_pole, l_pole, ref_hand_local=None):
    bones = anim["bones"]
    tr = anim["tr"]
    # Target world poses for R Hand and L Hand from Prop_R target
    r_off_p, r_off_q = ref_offsets["R"]
    l_off_p, l_off_q = ref_offsets["L"]

    r_hand_p = v_add(prop_pos, q_rot(prop_q, r_off_p))
    r_hand_q = q_norm(q_mul(prop_q, r_off_q))

    l_hand_p = v_add(prop_pos, q_rot(prop_q, l_off_p))
    l_hand_q = q_norm(q_mul(prop_q, l_off_q))

    r_ref_q = ref_hand_local["R"] if ref_hand_local else None
    l_ref_q = ref_hand_local["L"] if ref_hand_local else None
    solve_two_bone_arm_ik(bones, tr, frame_idx, parents, bone_order, "R", r_hand_p, r_hand_q, r_pole, r_ref_q)
    solve_two_bone_arm_ik(bones, tr, frame_idx, parents, bone_order, "L", l_hand_p, l_hand_q, l_pole, l_ref_q)

def get_hand_offsets_in_prop(anim, frame_idx, parents, bone_order):
    wp, wq = compute_fk(anim["bones"], anim["tr"], frame_idx, parents, bone_order)
    pq, pp = wq["Prop_R"], wp["Prop_R"]
    inv_pq = q_conj(pq)
    out = {}
    for side in ("R", "L"):
        hb = f"Bip001 {side} Hand"
        rel_p = q_rot(inv_pq, v_sub(wp[hb], pp))
        rel_q = q_norm(q_mul(inv_pq, wq[hb]))
        out[side] = (rel_p, rel_q)
    return out, pp, pq

def append_missing_prop_bones(anim, prop_ref_anim):
    """
    Reorder and pad every generated .khm to match the exact canonical 54-bone table
    (sequential bid 0..53) of native rifle/idle_low.khm (including shield, Prop_L,
    Prop_R, prop_back_rifle, prop_back_rpg, vest_*, prop_front_rifle, prop_sidearm).
    Guarantees zero duplicate bone IDs and keeps slung rifles/sidearms/vests mounted
    cleanly on both vanilla and modded operator skeletons.
    """
    cur_map = {bn: anim["tr"][i] for i, (_, bn) in enumerate(anim["bones"])}
    nf = anim["nframes"]
    new_bones = []
    new_tr = []
    for ref_i, (ref_bid, bn) in enumerate(prop_ref_anim["bones"]):
        new_bones.append((ref_i, bn))
        if bn in cur_map:
            new_tr.append(cur_map[bn])
        else:
            src = prop_ref_anim["tr"][ref_i][0]
            new_tr.append([[src[0], src[1], src[2]] for _ in range(nf)])
    anim["bones"] = new_bones
    anim["tr"] = new_tr

def generate_stance_set(z, parents, bone_order, prop_ref_anim, prefix, base_aim_rel, base_walk_rel, base_lower_rel,
                        target_pos, pitch_deg, yaw_deg, roll_deg, r_pole, l_pole,
                        upright_head_wq=None, head_level_blend=0.0):
    aim_anim = read_khm(z, base_aim_rel)
    walk_anim = read_khm(z, base_walk_rel)
    lower_anim = read_khm(z, base_lower_rel)

    ref_offsets, aim_prop_p0, aim_prop_q0 = get_hand_offsets_in_prop(aim_anim, 0, parents, bone_order)
    aim_name_to_i = {bn: i for i, (_, bn) in enumerate(aim_anim["bones"])}
    ref_hand_local = {
        "R": aim_anim["tr"][aim_name_to_i["Bip001 R Hand"]][0][0],
        "L": aim_anim["tr"][aim_name_to_i["Bip001 L Hand"]][0][0],
    }
    tgt_prop_p, tgt_prop_q = build_prop_target(target_pos, pitch_deg, yaw_deg, roll_deg)

    # 1. IDLE: clone aim_anim (preserves breathing on pelvis/spine/head/legs), apply IK per frame
    idle_out = clone_anim(aim_anim)
    wp0, _ = compute_fk(aim_anim["bones"], aim_anim["tr"], 0, parents, bone_order)
    spine0 = wp0["Bip001 Spine1"]
    for f in range(idle_out["nframes"]):
        if upright_head_wq is not None and head_level_blend > 0.0:
            level_head_upright(idle_out, f, parents, bone_order, upright_head_wq, head_level_blend)
        wpf, _ = compute_fk(idle_out["bones"], idle_out["tr"], f, parents, bone_order)
        delta_spine = v_sub(wpf["Bip001 Spine1"], spine0)
        apply_pose_to_frame(
            idle_out, f, ref_offsets, parents, bone_order,
            v_add(tgt_prop_p, delta_spine), tgt_prop_q, r_pole, l_pole, ref_hand_local
        )
    append_missing_prop_bones(idle_out, prop_ref_anim)
    write_khm(OUT_DIR / f"{prefix}_idle.khm", idle_out)

    # 2. LOWER WEAPON: clone lower_anim (11 frames, 0.333s).
    #    Frame 0 = exact native aim_anim frame 0 (0.0 deg seam with idle_aim!);
    #    Frame N-1 = exact target pose (0.0 deg seam with idle_high_ready/port!);
    #    Pole vectors smoothly blend from native aim elbow direction -> target pole!
    lower_out = clone_anim(lower_anim)
    for b_idx, (_, bn) in enumerate(lower_out["bones"]):
        if bn in aim_name_to_i:
            src = aim_anim["tr"][aim_name_to_i[bn]][0]
            for f in range(lower_out["nframes"]):
                lower_out["tr"][b_idx][f] = [src[0], src[1], src[2]]

    def extract_elbow_pole(wp_map, side):
        sh = wp_map[f"Bip001 {side} UpperArm"]
        el = wp_map[f"Bip001 {side} Forearm"]
        ha = wp_map[f"Bip001 {side} Hand"]
        d = v_norm(v_sub(ha, sh))
        v = v_sub(el, sh)
        perp = v_sub(v, v_mul(d, v_dot(v, d)))
        return v_norm(perp) if v_len(perp) > 1e-4 else (0.0, -1.0, 0.0)

    aim_r_pole = extract_elbow_pole(wp0, "R")
    aim_l_pole = extract_elbow_pole(wp0, "L")

    nf = lower_out["nframes"]
    for f in range(1, nf):  # frame 0 stays exact native aim_anim frame 0!
        u = f / float(nf - 1)
        t = u * u * (3.0 - 2.0 * u)  # smoothstep
        arc = math.sin(math.pi * u)
        if upright_head_wq is not None and head_level_blend > 0.0:
            level_head_upright(lower_out, f, parents, bone_order, upright_head_wq, head_level_blend * t)
        # Subtle outboard/downward mid-arc keeps optics/PEQ clear of flipped-down NVGs during ADS->Ready/Port transition
        p_t = v_add(v_lerp(aim_prop_p0, tgt_prop_p, t), (-0.025 * arc, -0.025 * arc, +0.035 * arc))
        q_t = q_slerp(aim_prop_q0, tgt_prop_q, t)
        rp_t = v_norm(v_lerp(aim_r_pole, v_norm(r_pole), t))
        lp_t = v_norm(v_lerp(aim_l_pole, v_norm(l_pole), t))
        apply_pose_to_frame(lower_out, f, ref_offsets, parents, bone_order, p_t, q_t, rp_t, lp_t, ref_hand_local)
    append_missing_prop_bones(lower_out, prop_ref_anim)
    write_khm(OUT_DIR / f"{prefix}_lower.khm", lower_out)

    # 3. WALK: clone walk_anim (21 frames, 0.6667s), keep lower body 100% native,
    #    copy upper-body neutral pose from aim_anim frame 0, add Prop_R bone if missing, and solve IK per frame!
    walk_out = clone_anim(walk_anim)
    has_prop = any(bn == "Prop_R" for _, bn in walk_out["bones"])
    if not has_prop:
        prop_src = aim_anim["tr"][aim_name_to_i["Prop_R"]][0]
        walk_out["bones"].append((len(walk_out["bones"]), "Prop_R"))
        walk_out["tr"].append([[prop_src[0], prop_src[1], prop_src[2]] for _ in range(walk_out["nframes"])])

    upper_bones = {
        "Bip001 Spine1", "Bip001 Neck", "Bip001 Head", "Bip001 HeadNub",
        "Bip001 L Clavicle", "Bip001 L UpperArm", "Bip001 L Forearm", "Bip001 L Hand",
        "Bip001 L Finger0", "Bip001 L Finger01", "Bip001 L Finger0Nub",
        "Bip001 L Finger1", "Bip001 L Finger11", "Bip001 L Finger1Nub",
        "Bip001 L Finger2", "Bip001 L Finger21", "Bip001 L Finger2Nub",
        "Bip001 R Clavicle", "Bip001 R UpperArm", "Bip001 R Forearm", "Bip001 R Hand",
        "Bip001 R Finger0", "Bip001 R Finger01", "Bip001 R Finger0Nub",
        "Bip001 R Finger1", "Bip001 R Finger11", "Bip001 R Finger1Nub",
        "Bip001 R Finger2", "Bip001 R Finger21", "Bip001 R Finger2Nub",
        "Prop_R",
    }
    for b_idx, (_, bn) in enumerate(walk_out["bones"]):
        if bn in upper_bones and bn in aim_name_to_i:
            src = aim_anim["tr"][aim_name_to_i[bn]][0]
            for f in range(walk_out["nframes"]):
                walk_out["tr"][b_idx][f] = [src[0], src[1], src[2]]

    chest0 = v_mul(v_add(wp0["Bip001 R UpperArm"], wp0["Bip001 L UpperArm"]), 0.5)
    head0 = wp0["Bip001 Head"]
    for f in range(walk_out["nframes"]):
        if upright_head_wq is not None and head_level_blend > 0.0:
            level_head_upright(walk_out, f, parents, bone_order, upright_head_wq, head_level_blend)
        wpf, _ = compute_fk(walk_out["bones"], walk_out["tr"], f, parents, bone_order)
        chest_f = v_mul(v_add(wpf["Bip001 R UpperArm"], wpf["Bip001 L UpperArm"]), 0.5)
        delta_chest = v_sub(chest_f, chest0)
        delta_head = v_sub(wpf["Bip001 Head"], head0)
        # Follow torso forward walk lean 100% (so NVGs & shoulders keep the exact same clearance
        # and arm reach as idle), while damping lateral X sway for a steady muzzle.
        bob = (
            delta_chest[0] * 0.40,
            min(delta_chest[1] * 0.90, delta_head[1] * 0.90),
            max(delta_chest[2], delta_head[2]),
        )
        apply_pose_to_frame(
            walk_out, f, ref_offsets, parents, bone_order,
            v_add(tgt_prop_p, bob), tgt_prop_q, r_pole, l_pole, ref_hand_local
        )
    append_missing_prop_bones(walk_out, prop_ref_anim)
    write_khm(OUT_DIR / f"{prefix}_walk.khm", walk_out)

    # Verification summary
    wp_check, wq_check = compute_fk(idle_out["bones"], idle_out["tr"], 0, parents, bone_order)
    ax = q_rot(wq_check["Prop_R"], (1.0, 0.0, 0.0))
    pitch_actual = math.degrees(math.asin(max(-1.0, min(1.0, ax[1]))))
    yaw_actual = math.degrees(math.atan2(ax[0], ax[2]))
    r_err = v_len(v_sub(wp_check["Prop_R"], tgt_prop_p))
    print(f"[OK] {prefix:18s}: Prop_R=({wp_check['Prop_R'][0]:+.3f},{wp_check['Prop_R'][1]:+.3f},{wp_check['Prop_R'][2]:+.3f}) "
          f"err={r_err:.4f}m | barrel=({ax[0]:+.2f},{ax[1]:+.2f},{ax[2]:+.2f}) pitch={pitch_actual:+.1f}deg yaw={yaw_actual:+.1f}deg")
    print(f"     R_Elbow=({wp_check['Bip001 R Forearm'][0]:+.3f},{wp_check['Bip001 R Forearm'][1]:+.3f},{wp_check['Bip001 R Forearm'][2]:+.3f}) "
          f"L_Elbow=({wp_check['Bip001 L Forearm'][0]:+.3f},{wp_check['Bip001 L Forearm'][1]:+.3f},{wp_check['Bip001 L Forearm'][2]:+.3f})")

def generate_tac_sprint(z, parents, bone_order, prop_ref_anim, out_name, base_aim_rel,
                        rel_pos_from_rsh, pitch_deg, yaw_deg, roll_deg, r_pole,
                        pump_z=0.045, pump_y=0.020, pump_pitch=5.0, pump_yaw=4.0):
    """
    Generate COD 3rd-person style one-handed Tactical Sprint .khm:
      - Base: native unarmed/run_weaponless.khm (25 frames, 0.80s, identical lower-body
        stride to rifle/sprint.khm & pistol/sprint.khm, WITH native stride-synced free-pumping
        left arm, clenched left fist, and athletic forward torso lean).
      - Right arm + Prop_R: one-handed raised beside right shoulder with barrel angled steeply UP,
        riding the shoulder's organic sprint stride + smooth 2*pi periodic opposite-phase pump,
        solved via zero-twist 2-bone arm IK.
    """
    aim_anim = read_khm(z, base_aim_rel)
    run_anim = read_khm(z, "unarmed/run_weaponless.khm")
    out_anim = clone_anim(run_anim)

    ref_offsets, _, _ = get_hand_offsets_in_prop(aim_anim, 0, parents, bone_order)
    aim_name_to_i = {bn: i for i, (_, bn) in enumerate(aim_anim["bones"])}
    r_ref_hand_q = aim_anim["tr"][aim_name_to_i["Bip001 R Hand"]][0][0]
    r_off_p, r_off_q = ref_offsets["R"]

    # Add Prop_R bone (child of Bip001 R Hand) from aim_anim
    has_prop = any(bn == "Prop_R" for _, bn in out_anim["bones"])
    if not has_prop:
        prop_src = aim_anim["tr"][aim_name_to_i["Prop_R"]][0]
        out_anim["bones"].append((len(out_anim["bones"]), "Prop_R"))
        out_anim["tr"].append([[prop_src[0], prop_src[1], prop_src[2]] for _ in range(out_anim["nframes"])])

    # Copy right-hand grip finger poses from aim_anim so the right hand firmly grips the pistol grip
    # while leaving the entire left arm + left fist 100% native from unarmed/run_weaponless.khm!
    r_finger_bones = {
        "Bip001 R Finger0", "Bip001 R Finger01", "Bip001 R Finger0Nub",
        "Bip001 R Finger1", "Bip001 R Finger11", "Bip001 R Finger1Nub",
        "Bip001 R Finger2", "Bip001 R Finger21", "Bip001 R Finger2Nub",
        "Prop_R",
    }
    for b_idx, (_, bn) in enumerate(out_anim["bones"]):
        if bn in r_finger_bones and bn in aim_name_to_i:
            src = aim_anim["tr"][aim_name_to_i[bn]][0]
            for f in range(out_anim["nframes"]):
                out_anim["tr"][b_idx][f] = [src[0], src[1], src[2]]

    nf = out_anim["nframes"]
    for f in range(nf):
        wpf, _ = compute_fk(out_anim["bones"], out_anim["tr"], f, parents, bone_order)
        r_sh = wpf["Bip001 R UpperArm"]

        # Periodic phase: f=0 (R foot forward, L arm forward -> R arm back);
        # f=12 (L foot forward, L arm back -> R arm pumps forward & up);
        # f=24 == f=0 (exact 0.0 deg loop seam!).
        phase = 2.0 * math.pi * (f / float(nf - 1))
        swing = -math.cos(phase)       # -1 at f=0/24, +1 at f=12
        bounce = -math.cos(2.0 * phase) # 2x stride vertical bounce

        prop_pos = (
            r_sh[0] + rel_pos_from_rsh[0] - 0.012 * swing,
            r_sh[1] + rel_pos_from_rsh[1] + pump_y * 0.5 * swing + 0.012 * bounce,
            r_sh[2] + rel_pos_from_rsh[2] + pump_z * swing,
        )
        p_deg = pitch_deg + pump_pitch * swing
        y_deg = yaw_deg + pump_yaw * swing
        r_deg = roll_deg + 3.0 * swing

        _, prop_q = build_prop_target(prop_pos, p_deg, y_deg, r_deg)
        r_hand_p = v_add(prop_pos, q_rot(prop_q, r_off_p))
        r_hand_q = q_norm(q_mul(prop_q, r_off_q))

        # Subtle periodic pole follow-through so elbow swings naturally with arm pump
        pole_f = v_norm((r_pole[0], r_pole[1] + 0.08 * swing, r_pole[2] + 0.14 * swing))
        solve_two_bone_arm_ik(
            out_anim["bones"], out_anim["tr"], f, parents, bone_order,
            "R", r_hand_p, r_hand_q, pole_f, r_ref_hand_q
        )

    append_missing_prop_bones(out_anim, prop_ref_anim)
    write_khm(OUT_DIR / f"{out_name}.khm", out_anim)

    wp_c, wq_c = compute_fk(out_anim["bones"], out_anim["tr"], 12, parents, bone_order)
    ax = q_rot(wq_c["Prop_R"], (1.0, 0.0, 0.0))
    pa = math.degrees(math.asin(max(-1.0, min(1.0, ax[1]))))
    ya = math.degrees(math.atan2(ax[0], ax[2]))
    print(f"[OK] {out_name:18s}: Prop_R(f12)=({wp_c['Prop_R'][0]:+.3f},{wp_c['Prop_R'][1]:+.3f},{wp_c['Prop_R'][2]:+.3f}) "
          f"| barrel=({ax[0]:+.2f},{ax[1]:+.2f},{ax[2]:+.2f}) pitch={pa:+.1f}deg yaw={ya:+.1f}deg "
          f"| R_El=({wp_c['Bip001 R Forearm'][0]:+.2f},{wp_c['Bip001 R Forearm'][1]:+.2f},{wp_c['Bip001 R Forearm'][2]:+.2f}) "
          f"L_Ha=({wp_c['Bip001 L Hand'][0]:+.2f},{wp_c['Bip001 L Hand'][1]:+.2f},{wp_c['Bip001 L Hand'][2]:+.2f})")

def apply_torso_lunge(anim, frame_idx, parents, bone_order, lean_deg, twist_deg):
    """
    Apply dynamic forward upper-torso lunge (world +X pitch) and right-shoulder
    punch drive (world +Y yaw) split across Spine (45%) and Spine1 (55%), while
    counter-rotating Neck so the operator's head/eyes stay locked straight ahead.
    """
    if abs(lean_deg) < 1e-4 and abs(twist_deg) < 1e-4:
        return
    bones = anim["bones"]
    tr = anim["tr"]
    name_to_i = {bn: i for i, (_, bn) in enumerate(bones)}

    def rot_bone_world(bone_name, d_lean, d_twist):
        if bone_name not in name_to_i:
            return
        idx = name_to_i[bone_name]
        par_id = parents.get(bone_name, -1)
        par_name = bone_order[par_id][2] if 0 <= par_id < len(bone_order) else None
        _, wq = compute_fk(bones, tr, frame_idx, parents, bone_order)
        if par_name not in wq or bone_name not in wq:
            return
        # World +X positive rotation pitches +Y (up) toward +Z (forward)
        dq_lean = q_from_axis_angle((1.0, 0.0, 0.0), d_lean)
        # World +Y positive rotation turns right shoulder (-X) forward (+Z)
        dq_twist = q_from_axis_angle((0.0, 1.0, 0.0), d_twist)
        dq = q_norm(q_mul(dq_twist, dq_lean))
        new_wq = q_norm(q_mul(dq, wq[bone_name]))
        tr[idx][frame_idx][0] = q_norm(q_mul(q_conj(wq[par_name]), new_wq))

    rot_bone_world("Bip001 Spine",  lean_deg * 0.45, twist_deg * 0.40)
    rot_bone_world("Bip001 Spine1", lean_deg * 0.55, twist_deg * 0.60)
    # Keep head & eyes level and locked forward on target
    rot_bone_world("Bip001 Neck",  -lean_deg * 0.85, -twist_deg * 0.80)


def extract_elbow_pole(wp_map, side):
    sh = wp_map[f"Bip001 {side} UpperArm"]
    el = wp_map[f"Bip001 {side} Forearm"]
    ha = wp_map[f"Bip001 {side} Hand"]
    d = v_norm(v_sub(ha, sh))
    v = v_sub(el, sh)
    perp = v_sub(v, v_mul(d, v_dot(v, d)))
    return v_norm(perp) if v_len(perp) > 1e-4 else (0.0, -1.0, 0.0)


def generate_muzzle_strike(z, parents, bone_order, prop_ref_anim, out_name,
                           base_aim_rel, base_hit_rel,
                           keyframes, end_exact_aim=True, start_exact_anim_rel=None,
                           start_exact_anim=None, end_exact_anim=None,
                           upright_head_wq=None, head_level_start=0.0, head_level_end=1.0,
                           head_level_end_frame=6):
    """
    Generate a 21-frame (0.6667s, <Event frame="7"/>) CQB muzzle-strike .khm animation.
      - keyframes: list of tuples
        (frame, prop_pos, prop_q, lean_deg, twist_deg, r_pole, l_pole, ease_mode)
        where frame spans 0..20 and ease_mode in ("smooth", "snap_in", "snap_out").
      - Frame 0 matches the starting stance cleanly; Frame 7-8 is the impact apex;
        Frame 20 returns cleanly to aiming pose (end_exact_anim or base_aim_rel frame 0).
    """
    aim_anim = read_khm(z, base_aim_rel)
    hit_template = read_khm(z, base_hit_rel)
    start_anim = start_exact_anim if start_exact_anim is not None else (
        read_khm(z, start_exact_anim_rel) if start_exact_anim_rel else None
    )

    out_anim = clone_anim(hit_template)
    nf = out_anim["nframes"]
    assert nf == 21, f"Expected 21 frames for {base_hit_rel}, got {nf}"

    aim_name_to_i = {bn: i for i, (_, bn) in enumerate(aim_anim["bones"])}
    start_name_to_i = {bn: i for i, (_, bn) in enumerate(start_anim["bones"])} if start_anim else None
    end_name_to_i = {bn: i for i, (_, bn) in enumerate(end_exact_anim["bones"])} if end_exact_anim else None

    # Initialize every frame to clean aim_anim frame 0 neutral body/finger posture
    for b_idx, (_, bn) in enumerate(out_anim["bones"]):
        if bn in aim_name_to_i:
            src = aim_anim["tr"][aim_name_to_i[bn]][0]
            for f in range(nf):
                out_anim["tr"][b_idx][f] = [src[0], src[1], src[2]]

    ref_offsets, _, _ = get_hand_offsets_in_prop(aim_anim, 0, parents, bone_order)
    ref_hand_local = {
        "R": aim_anim["tr"][aim_name_to_i["Bip001 R Hand"]][0][0],
        "L": aim_anim["tr"][aim_name_to_i["Bip001 L Hand"]][0][0],
    }

    max_err = 0.0
    min_r_el, max_r_el = 180.0, 0.0
    min_l_el, max_l_el = 180.0, 0.0
    apex_info = None

    for f in range(nf):
        if f == 0 and start_anim is not None:
            for b_idx, (_, bn) in enumerate(out_anim["bones"]):
                if bn in start_name_to_i:
                    src = start_anim["tr"][start_name_to_i[bn]][0]
                    out_anim["tr"][b_idx][0] = [src[0], src[1], src[2]]
            continue
        if f == nf - 1 and end_exact_anim is not None:
            # Frame 20 stays exact end_exact_anim frame 0 (e.g. rifle_cant_idle) for 0.0 deg post-strike seam
            for b_idx, (_, bn) in enumerate(out_anim["bones"]):
                if bn in end_name_to_i:
                    src = end_exact_anim["tr"][end_name_to_i[bn]][0]
                    out_anim["tr"][b_idx][f] = [src[0], src[1], src[2]]
            continue
        if f == nf - 1 and end_exact_aim:
            # Frame 20 stays exact native aim_anim frame 0 for 0.0 deg post-strike seam
            continue

        # Locate surrounding keyframes
        k0 = keyframes[0]
        k1 = keyframes[-1]
        for idx in range(len(keyframes) - 1):
            if keyframes[idx][0] <= f <= keyframes[idx + 1][0]:
                k0 = keyframes[idx]
                k1 = keyframes[idx + 1]
                break

        span = max(1, k1[0] - k0[0])
        u = max(0.0, min(1.0, (f - k0[0]) / float(span)))
        mode = k1[7]
        if mode == "snap_in":
            # Explosive punch acceleration into apex
            t = 1.0 - (1.0 - u) * (1.0 - u) * (1.0 - u)
        elif mode == "snap_out":
            # Crisp recoil / chamber load
            t = u * u * (2.0 - u)
        else:
            t = u * u * (3.0 - 2.0 * u)

        pos   = v_lerp(k0[1], k1[1], t)
        q     = q_slerp(k0[2], k1[2], t)
        lean  = k0[3] + (k1[3] - k0[3]) * t
        twist = k0[4] + (k1[4] - k0[4]) * t
        rp    = v_norm(v_lerp(v_norm(k0[5]), v_norm(k1[5]), t))
        lp    = v_norm(v_lerp(v_norm(k0[6]), v_norm(k1[6]), t))

        apply_torso_lunge(out_anim, f, parents, bone_order, lean, twist)
        if upright_head_wq is not None:
            u_h = min(1.0, f / float(max(1, head_level_end_frame)))
            t_h = u_h * u_h * (3.0 - 2.0 * u_h)
            hb = head_level_start + (head_level_end - head_level_start) * t_h
            if hb > 1e-4:
                level_head_upright(out_anim, f, parents, bone_order, upright_head_wq, hb)
        apply_pose_to_frame(out_anim, f, ref_offsets, parents, bone_order, pos, q, rp, lp, ref_hand_local)

        wp_c, wq_c = compute_fk(out_anim["bones"], out_anim["tr"], f, parents, bone_order)
        err = v_len(v_sub(wp_c["Prop_R"], pos))
        if err > max_err:
            max_err = err
        for side in ("R", "L"):
            sh = wp_c[f"Bip001 {side} UpperArm"]
            el = wp_c[f"Bip001 {side} Forearm"]
            ha = wp_c[f"Bip001 {side} Hand"]
            ang = math.degrees(math.acos(max(-1.0, min(1.0, v_dot(v_norm(v_sub(sh, el)), v_norm(v_sub(ha, el)))))))
            if side == "R":
                min_r_el = min(min_r_el, ang); max_r_el = max(max_r_el, ang)
            else:
                min_l_el = min(min_l_el, ang); max_l_el = max(max_l_el, ang)
        if f == 7:
            ax = q_rot(wq_c["Prop_R"], (1.0, 0.0, 0.0))
            ay = q_rot(wq_c["Prop_R"], (0.0, 1.0, 0.0))
            pa = math.degrees(math.asin(max(-1.0, min(1.0, ax[1]))))
            ya = math.degrees(math.atan2(ax[0], ax[2]))
            ra = math.degrees(math.atan2(-ay[0], ay[1]))
            l_el = wp_c["Bip001 L Forearm"]
            l_sh = wp_c["Bip001 L UpperArm"]
            l_ha = wp_c["Bip001 L Hand"]
            u1 = v_norm(v_sub(l_sh, l_el))
            u2 = v_norm(v_sub(l_ha, l_el))
            l_ang = math.degrees(math.acos(max(-1.0, min(1.0, v_dot(u1, u2)))))
            apex_info = (wp_c["Prop_R"], pa, ya, ra, l_ang, err)

    append_missing_prop_bones(out_anim, prop_ref_anim)
    write_khm(OUT_DIR / f"{out_name}.khm", out_anim)
    p7, pa7, ya7, ra7, lang7, e7 = apex_info
    print(f"[OK] {out_name:28s}: f7 Prop=({p7[0]:+.3f},{p7[1]:+.3f},{p7[2]:+.3f}) "
          f"p={pa7:+.1f} y={ya7:+.1f} r={ra7:+.1f}deg R_el=[{min_r_el:.0f},{max_r_el:.0f}] "
          f"L_el=[{min_l_el:.0f},{max_l_el:.0f}] err={max_err:.4f}m")
    return out_anim


def generate_depressed_aim_clip(z, parents, bone_order, prop_ref_anim, out_name, src_rel,
                                pivot_back, target_pitch_deg, relax_down, relax_fwd,
                                r_pole_bias, l_pole_bias, pole_blend=0.35,
                                upright_head_wq=None, head_level_blend=0.0):
    """
    Generate a Layer-1 True Low Ready (shoulder-mounted depressed muzzle) .khm directly
    from a native aimed idle or directional movement clip (idle_aim, walk_front_aim,
    walk_back_aim, walk_left_aim, walk_right_aim).
      - Preserves 100% of native lower-body stride, torso lean/twist, head gaze, breathing,
        and exact frame count / duration / loop seam.
      - Computes the exact vertical pitch delta on each frame so all directional clips
        (idle, walk_f, walk_b, strafe_l, strafe_r) share a consistent depressed pitch
        with zero jump when starting, stopping, or changing strafe direction.
      - Pivots Prop_R purely downward around the horizontal right axis at the shoulder/stock
        pivot so the buttstock stays seated in the shoulder pocket while the optic/muzzle
        drops just below eye level for clear PID of hands & floor with natural elbow flex.
    """
    src_anim = read_khm(z, src_rel)
    out_anim = clone_anim(src_anim)
    name_to_i = {bn: i for i, (_, bn) in enumerate(out_anim["bones"])}
    nf = out_anim["nframes"]

    max_err = 0.0
    min_r_el = 180.0
    min_l_el = 180.0
    max_r_el = 0.0
    max_l_el = 0.0

    for f in range(nf):
        wp_orig, wq_orig = compute_fk(src_anim["bones"], src_anim["tr"], f, parents, bone_order)
        ref_offsets, orig_p, orig_q = get_hand_offsets_in_prop(src_anim, f, parents, bone_order)
        ref_hand_local = {
            "R": src_anim["tr"][name_to_i["Bip001 R Hand"]][f][0],
            "L": src_anim["tr"][name_to_i["Bip001 L Hand"]][f][0],
        }
        if upright_head_wq is not None and head_level_blend > 0.0:
            level_head_upright(out_anim, f, parents, bone_order, upright_head_wq, head_level_blend)

        w_fwd = q_rot(orig_q, (1.0, 0.0, 0.0))
        orig_pitch = math.degrees(math.asin(max(-1.0, min(1.0, w_fwd[1]))))
        depress_deg = target_pitch_deg - orig_pitch
        # Horizontal right axis perpendicular to barrel forward -> pure vertical pitch depression
        horiz_right = v_cross(w_fwd, (0.0, 1.0, 0.0))
        if v_len(horiz_right) < 1e-4:
            horiz_right = (-1.0, 0.0, 0.0)
        else:
            horiz_right = v_norm(horiz_right)

        pivot = v_sub(orig_p, v_mul(w_fwd, pivot_back))
        dq_dep = q_from_axis_angle(horiz_right, depress_deg)
        new_p = v_add(pivot, q_rot(dq_dep, v_sub(orig_p, pivot)))
        new_p = v_add(new_p, (0.0, relax_down, 0.0))
        new_p = v_add(new_p, v_mul(w_fwd, relax_fwd))
        new_q = q_norm(q_mul(dq_dep, orig_q))

        orig_rp = extract_elbow_pole(wp_orig, "R")
        orig_lp = extract_elbow_pole(wp_orig, "L")
        rp = v_norm(v_lerp(orig_rp, v_norm(r_pole_bias), pole_blend))
        lp = v_norm(v_lerp(orig_lp, v_norm(l_pole_bias), pole_blend))

        apply_pose_to_frame(out_anim, f, ref_offsets, parents, bone_order, new_p, new_q, rp, lp, ref_hand_local)

        wp_c, _ = compute_fk(out_anim["bones"], out_anim["tr"], f, parents, bone_order)
        err = v_len(v_sub(wp_c["Prop_R"], new_p))
        if err > max_err:
            max_err = err
        for side in ("R", "L"):
            sh = wp_c[f"Bip001 {side} UpperArm"]
            el = wp_c[f"Bip001 {side} Forearm"]
            ha = wp_c[f"Bip001 {side} Hand"]
            ang = math.degrees(math.acos(max(-1.0, min(1.0, v_dot(v_norm(v_sub(sh, el)), v_norm(v_sub(ha, el)))))))
            if side == "R":
                min_r_el = min(min_r_el, ang); max_r_el = max(max_r_el, ang)
            else:
                min_l_el = min(min_l_el, ang); max_l_el = max(max_l_el, ang)

    append_missing_prop_bones(out_anim, prop_ref_anim)
    write_khm(OUT_DIR / f"{out_name}.khm", out_anim)

    wp0, wq0 = compute_fk(out_anim["bones"], out_anim["tr"], 0, parents, bone_order)
    ax = q_rot(wq0["Prop_R"], (1.0, 0.0, 0.0))
    pa = math.degrees(math.asin(max(-1.0, min(1.0, ax[1]))))
    ya = math.degrees(math.atan2(ax[0], ax[2]))
    print(f"[OK] {out_name:24s}: Prop=({wp0['Prop_R'][0]:+.3f},{wp0['Prop_R'][1]:+.3f},{wp0['Prop_R'][2]:+.3f}) "
          f"pitch={pa:+5.1f}deg yaw={ya:+5.1f}deg max_err={max_err:.4f}m "
          f"R_el=[{min_r_el:.0f},{max_r_el:.0f}] L_el=[{min_l_el:.0f},{max_l_el:.0f}]")
    return out_anim


def level_head_upright(anim, frame_idx, parents, bone_order, upright_head_wq, blend=1.0):
    """
    Keep Bip001 Head upright, level (0 deg roll), and facing straight forward toward +Z
    (matching native unarmed/idle_weaponless.khm head orientation) so the operator never
    tilts their head sideways to match a 45 deg canted rifle.
    """
    bones = anim["bones"]
    tr = anim["tr"]
    name_to_i = {bn: i for i, (_, bn) in enumerate(bones)}
    if "Bip001 Head" not in name_to_i or "Bip001 Neck" not in name_to_i:
        return
    _, wq = compute_fk(bones, tr, frame_idx, parents, bone_order)
    cur_hq = wq["Bip001 Head"]
    tgt_hq = q_slerp(cur_hq, upright_head_wq, max(0.0, min(1.0, blend)))
    tr[name_to_i["Bip001 Head"]][frame_idx][0] = q_norm(q_mul(q_conj(wq["Bip001 Neck"]), tgt_hq))


def generate_canted_aim_clip(z, parents, bone_order, prop_ref_anim, upright_head_wq,
                             out_name, src_rel, cant_deg=-45.0,
                             shift_inboard=-0.065, shift_down=+0.020, shift_fwd=-0.025,
                             r_pole_bias=(-0.88, -0.44, -0.18),
                             l_pole_bias=(0.28, -0.92, 0.26),
                             pole_blend=0.78):
    """
    Generate a standing Canted Aim .khm (idle, directional walk/strafe, or fire) directly
    from a native aimed clip:
      - Rifle stays aligned straight toward the target along native barrel forward (preserving
        breathing sway, walk/strafe torso lean, and fire_aim recoil kick), then rolls
        cant_deg (-45 deg = counter-clockwise inward to the left for right-handed shooters).
      - Buttstock seats cleanly on/over the right shoulder pocket (outboard -X shift) with
        a slightly raised outboard right elbow while the support left arm stays extended cleanly.
      - Head & Neck stay upright, level (0 deg roll), and facing straight forward.
    """
    src_anim = read_khm(z, src_rel)
    out_anim = clone_anim(src_anim)
    name_to_i = {bn: i for i, (_, bn) in enumerate(out_anim["bones"])}
    nf = out_anim["nframes"]

    max_err = 0.0
    min_r_el, max_r_el = 180.0, 0.0
    min_l_el, max_l_el = 180.0, 0.0

    for f in range(nf):
        wp_orig, wq_orig = compute_fk(src_anim["bones"], src_anim["tr"], f, parents, bone_order)
        ref_offsets, orig_p, orig_q = get_hand_offsets_in_prop(src_anim, f, parents, bone_order)
        ref_hand_local = {
            "R": src_anim["tr"][name_to_i["Bip001 R Hand"]][f][0],
            "L": src_anim["tr"][name_to_i["Bip001 L Hand"]][f][0],
        }
        if upright_head_wq is not None:
            # Keep head upright and level before arm IK (independent of rifle cant)
            level_head_upright(out_anim, f, parents, bone_order, upright_head_wq, 1.0)

        w_fwd = v_norm(q_rot(orig_q, (1.0, 0.0, 0.0)))
        w_right_flat = v_cross(w_fwd, (0.0, 1.0, 0.0))
        w_right_flat = v_norm(w_right_flat) if v_len(w_right_flat) > 1e-4 else (-1.0, 0.0, 0.0)
        w_up_flat = v_norm(v_cross(w_right_flat, w_fwd))
        q_flat = q_from_basis(w_fwd, w_up_flat, w_right_flat)

        # Roll cant_deg (-45 deg = counter-clockwise inward toward shooter's left +X) around w_fwd
        q_roll = q_from_axis_angle(w_fwd, cant_deg)
        new_q = q_norm(q_mul(q_roll, q_flat))

        # Seat buttstock over right shoulder pocket (shift_inboard < 0 moves outboard along w_right_flat)
        inboard_left = v_mul(w_right_flat, -shift_inboard)
        new_p = v_add(orig_p, v_add(inboard_left, (0.0, shift_down, 0.0)))
        new_p = v_add(new_p, v_mul(w_fwd, shift_fwd))

        orig_rp = extract_elbow_pole(wp_orig, "R")
        orig_lp = extract_elbow_pole(wp_orig, "L")
        rp = v_norm(v_lerp(orig_rp, v_norm(r_pole_bias), pole_blend))
        lp = v_norm(v_lerp(orig_lp, v_norm(l_pole_bias), pole_blend))

        apply_pose_to_frame(out_anim, f, ref_offsets, parents, bone_order, new_p, new_q, rp, lp, ref_hand_local)

        wp_c, _ = compute_fk(out_anim["bones"], out_anim["tr"], f, parents, bone_order)
        err = v_len(v_sub(wp_c["Prop_R"], new_p))
        if err > max_err:
            max_err = err
        for side in ("R", "L"):
            sh = wp_c[f"Bip001 {side} UpperArm"]
            el = wp_c[f"Bip001 {side} Forearm"]
            ha = wp_c[f"Bip001 {side} Hand"]
            ang = math.degrees(math.acos(max(-1.0, min(1.0, v_dot(v_norm(v_sub(sh, el)), v_norm(v_sub(ha, el)))))))
            if side == "R":
                min_r_el = min(min_r_el, ang); max_r_el = max(max_r_el, ang)
            else:
                min_l_el = min(min_l_el, ang); max_l_el = max(max_l_el, ang)

    append_missing_prop_bones(out_anim, prop_ref_anim)
    write_khm(OUT_DIR / f"{out_name}.khm", out_anim)

    wp0, wq0 = compute_fk(out_anim["bones"], out_anim["tr"], 0, parents, bone_order)
    ax = q_rot(wq0["Prop_R"], (1.0, 0.0, 0.0))
    ay = q_rot(wq0["Prop_R"], (0.0, 1.0, 0.0))
    pa = math.degrees(math.asin(max(-1.0, min(1.0, ax[1]))))
    ya = math.degrees(math.atan2(ax[0], ax[2]))
    ra = math.degrees(math.atan2(-ay[0], ay[1]))
    hy = q_rot(wq0["Bip001 Head"], (0.0, 1.0, 0.0))
    hroll = math.degrees(math.asin(max(-1.0, min(1.0, hy[1]))))
    print(f"[OK] {out_name:24s}: Prop=({wp0['Prop_R'][0]:+.3f},{wp0['Prop_R'][1]:+.3f},{wp0['Prop_R'][2]:+.3f}) "
          f"p={pa:+5.1f} y={ya:+5.1f} roll={ra:+5.1f}deg headRoll={hroll:+4.1f}deg "
          f"err={max_err:.4f}m R_el=[{min_r_el:.0f},{max_r_el:.0f}] L_el=[{min_l_el:.0f},{max_l_el:.0f}]")
    return out_anim


def generate_canted_low_ready_clip(z, parents, bone_order, prop_ref_anim, upright_head_wq,
                                   out_name, src_rel,
                                   pivot_back=0.16, target_pitch_deg=-20.0, cant_deg=-45.0,
                                   relax_down=+0.005, relax_fwd=-0.045, shift_inboard=-0.062,
                                   r_pole_bias=(-0.84, -0.48, -0.22),
                                   l_pole_bias=(0.28, -0.92, 0.24),
                                   pole_blend=0.75):
    """
    Generate a combined Canted True Low Ready .khm (shoulder-mounted -20 deg depressed
    muzzle + -45 deg inward counter-clockwise roll + upright level head) for when BOTH
    True Low Ready (Non-Aiming) and Tactical Weapon Cant are active simultaneously.
    Snaps straight vertically (+20 deg) into Full Canted Aim on target acquisition with
    zero roll discontinuity.
    """
    src_anim = read_khm(z, src_rel)
    out_anim = clone_anim(src_anim)
    name_to_i = {bn: i for i, (_, bn) in enumerate(out_anim["bones"])}
    nf = out_anim["nframes"]

    max_err = 0.0
    min_r_el, max_r_el = 180.0, 0.0
    min_l_el, max_l_el = 180.0, 0.0

    for f in range(nf):
        wp_orig, wq_orig = compute_fk(src_anim["bones"], src_anim["tr"], f, parents, bone_order)
        ref_offsets, orig_p, orig_q = get_hand_offsets_in_prop(src_anim, f, parents, bone_order)
        ref_hand_local = {
            "R": src_anim["tr"][name_to_i["Bip001 R Hand"]][f][0],
            "L": src_anim["tr"][name_to_i["Bip001 L Hand"]][f][0],
        }
        level_head_upright(out_anim, f, parents, bone_order, upright_head_wq, 1.0)

        w_fwd_orig = v_norm(q_rot(orig_q, (1.0, 0.0, 0.0)))
        orig_pitch = math.degrees(math.asin(max(-1.0, min(1.0, w_fwd_orig[1]))))
        depress_deg = target_pitch_deg - orig_pitch

        horiz_right = v_cross(w_fwd_orig, (0.0, 1.0, 0.0))
        horiz_right = v_norm(horiz_right) if v_len(horiz_right) > 1e-4 else (-1.0, 0.0, 0.0)

        # 1. Pivot purely vertically downward around shoulder pocket to exact target_pitch_deg
        pivot = v_sub(orig_p, v_mul(w_fwd_orig, pivot_back))
        dq_dep = q_from_axis_angle(horiz_right, depress_deg)
        new_p = v_add(pivot, q_rot(dq_dep, v_sub(orig_p, pivot)))
        new_p = v_add(new_p, (0.0, relax_down, 0.0))
        new_p = v_add(new_p, v_mul(w_fwd_orig, relax_fwd))
        new_p = v_add(new_p, v_mul(horiz_right, -shift_inboard))

        # 2. Construct clean flat depressed basis, then roll cant_deg (-45 deg inward) around depressed barrel axis
        dep_fwd = v_norm(q_rot(dq_dep, w_fwd_orig))
        dep_right = v_cross(dep_fwd, (0.0, 1.0, 0.0))
        dep_right = v_norm(dep_right) if v_len(dep_right) > 1e-4 else (-1.0, 0.0, 0.0)
        dep_up = v_norm(v_cross(dep_right, dep_fwd))
        q_dep_flat = q_from_basis(dep_fwd, dep_up, dep_right)
        new_q = q_norm(q_mul(q_from_axis_angle(dep_fwd, cant_deg), q_dep_flat))

        orig_rp = extract_elbow_pole(wp_orig, "R")
        orig_lp = extract_elbow_pole(wp_orig, "L")
        rp = v_norm(v_lerp(orig_rp, v_norm(r_pole_bias), pole_blend))
        lp = v_norm(v_lerp(orig_lp, v_norm(l_pole_bias), pole_blend))

        apply_pose_to_frame(out_anim, f, ref_offsets, parents, bone_order, new_p, new_q, rp, lp, ref_hand_local)

        wp_c, _ = compute_fk(out_anim["bones"], out_anim["tr"], f, parents, bone_order)
        err = v_len(v_sub(wp_c["Prop_R"], new_p))
        if err > max_err:
            max_err = err
        for side in ("R", "L"):
            sh = wp_c[f"Bip001 {side} UpperArm"]
            el = wp_c[f"Bip001 {side} Forearm"]
            ha = wp_c[f"Bip001 {side} Hand"]
            ang = math.degrees(math.acos(max(-1.0, min(1.0, v_dot(v_norm(v_sub(sh, el)), v_norm(v_sub(ha, el)))))))
            if side == "R":
                min_r_el = min(min_r_el, ang); max_r_el = max(max_r_el, ang)
            else:
                min_l_el = min(min_l_el, ang); max_l_el = max(max_l_el, ang)

    append_missing_prop_bones(out_anim, prop_ref_anim)
    write_khm(OUT_DIR / f"{out_name}.khm", out_anim)

    wp0, wq0 = compute_fk(out_anim["bones"], out_anim["tr"], 0, parents, bone_order)
    ax = q_rot(wq0["Prop_R"], (1.0, 0.0, 0.0))
    ay = q_rot(wq0["Prop_R"], (0.0, 1.0, 0.0))
    pa = math.degrees(math.asin(max(-1.0, min(1.0, ax[1]))))
    ya = math.degrees(math.atan2(ax[0], ax[2]))
    ra = math.degrees(math.atan2(-ay[0], ay[1]))
    hy = q_rot(wq0["Bip001 Head"], (0.0, 1.0, 0.0))
    hroll = math.degrees(math.asin(max(-1.0, min(1.0, hy[1]))))
    print(f"[OK] {out_name:24s}: Prop=({wp0['Prop_R'][0]:+.3f},{wp0['Prop_R'][1]:+.3f},{wp0['Prop_R'][2]:+.3f}) "
          f"p={pa:+5.1f} y={ya:+5.1f} roll={ra:+5.1f}deg headRoll={hroll:+4.1f}deg "
          f"err={max_err:.4f}m R_el=[{min_r_el:.0f},{max_r_el:.0f}] L_el=[{min_l_el:.0f},{max_l_el:.0f}]")
    return out_anim


def generate_direct_transition(z, parents, bone_order, prop_ref_anim, upright_head_wq,
                               base_aim_rel, base_lower_rel, start_idle_anim, out_name,
                               end_prop_p, end_prop_q, end_r_pole, end_l_pole,
                               end_exact_anim_rel=None,
                               start_head_blend=0.75, end_head_blend=0.85,
                               arc_offset=(-0.015, -0.015, +0.020)):
    """
    Generate an 11-frame (0.333s) direct transition between Layer-1 True Low Ready (frame 0)
    and a Layer-2 Ready stance (frame 10) with ZERO 0-deg ADS overshoot and 0.00 deg seams
    at both ends (works for both rifle and pistol animsets).
    """
    aim_anim = read_khm(z, base_aim_rel)
    lower_tmpl = read_khm(z, base_lower_rel)
    end_exact = read_khm(z, end_exact_anim_rel) if end_exact_anim_rel else None

    out_anim = clone_anim(lower_tmpl)
    nf = out_anim["nframes"]
    aim_name_to_i = {bn: i for i, (_, bn) in enumerate(aim_anim["bones"])}
    start_name_to_i = {bn: i for i, (_, bn) in enumerate(start_idle_anim["bones"])}
    end_name_to_i = {bn: i for i, (_, bn) in enumerate(end_exact["bones"])} if end_exact else None

    for b_idx, (_, bn) in enumerate(out_anim["bones"]):
        if bn in aim_name_to_i:
            src = aim_anim["tr"][aim_name_to_i[bn]][0]
            for f in range(nf):
                out_anim["tr"][b_idx][f] = [src[0], src[1], src[2]]

    # Frame 0 = exact start_idle_anim frame 0 (0.0 deg seam with True Low Ready!)
    for b_idx, (_, bn) in enumerate(out_anim["bones"]):
        if bn in start_name_to_i:
            src = start_idle_anim["tr"][start_name_to_i[bn]][0]
            out_anim["tr"][b_idx][0] = [src[0], src[1], src[2]]

    ref_offsets, _, _ = get_hand_offsets_in_prop(aim_anim, 0, parents, bone_order)
    ref_hand_local = {
        "R": aim_anim["tr"][aim_name_to_i["Bip001 R Hand"]][0][0],
        "L": aim_anim["tr"][aim_name_to_i["Bip001 L Hand"]][0][0],
    }

    wp_s0, wq_s0 = compute_fk(start_idle_anim["bones"], start_idle_anim["tr"], 0, parents, bone_order)
    start_p, start_q = wp_s0["Prop_R"], wq_s0["Prop_R"]
    start_rp = extract_elbow_pole(wp_s0, "R")
    start_lp = extract_elbow_pole(wp_s0, "L")

    max_err = 0.0
    for f in range(1, nf):
        if f == nf - 1 and end_exact is not None:
            for b_idx, (_, bn) in enumerate(out_anim["bones"]):
                if bn in end_name_to_i:
                    src = end_exact["tr"][end_name_to_i[bn]][0]
                    out_anim["tr"][b_idx][f] = [src[0], src[1], src[2]]
            continue

        u = f / float(nf - 1)
        t = u * u * (3.0 - 2.0 * u)
        arc = math.sin(math.pi * u)

        hb = start_head_blend * (1.0 - t) + end_head_blend * t
        if upright_head_wq is not None and hb > 0.0:
            level_head_upright(out_anim, f, parents, bone_order, upright_head_wq, hb)

        p_t = v_add(v_lerp(start_p, end_prop_p, t), (arc_offset[0] * arc, arc_offset[1] * arc, arc_offset[2] * arc))
        q_t = q_slerp(start_q, end_prop_q, t)
        rp_t = v_norm(v_lerp(start_rp, v_norm(end_r_pole), t))
        lp_t = v_norm(v_lerp(start_lp, v_norm(end_l_pole), t))
        apply_pose_to_frame(out_anim, f, ref_offsets, parents, bone_order, p_t, q_t, rp_t, lp_t, ref_hand_local)

        wp_chk, _ = compute_fk(out_anim["bones"], out_anim["tr"], f, parents, bone_order)
        err = v_len(v_sub(wp_chk["Prop_R"], p_t))
        if err > max_err:
            max_err = err

    append_missing_prop_bones(out_anim, prop_ref_anim)
    write_khm(OUT_DIR / f"{out_name}.khm", out_anim)
    print(f"[OK] {out_name:24s}: direct LR<->ready transition ({nf} frames) max_err={max_err:.4f}m")


def generate_canted_transition(z, parents, bone_order, prop_ref_anim, upright_head_wq,
                               canted_idle_anim, out_name,
                               end_prop_p, end_prop_q, end_r_pole, end_l_pole,
                               end_exact_anim_rel=None, end_exact_anim=None,
                               keep_head_upright=False, end_head_blend=0.0):
    """
    Generate an 11-frame (0.333s) lower/raise transition between Canted Aim (frame 0) and
    a Ready stance (frame 10). When played in reverse (raise_weapon, speed=-1.0), the
    operator raises the rifle AND simultaneously rolls it ~45 deg inward along its barrel
    axis (or lifts vertically while maintaining -45 deg cant for Canted Compressed Low Ready)
    in one continuous motion (0.0 deg seam at both ends).
    """
    aim_anim = read_khm(z, "rifle/idle_aim.khm")
    lower_tmpl = read_khm(z, "rifle/lower_weapon.khm")
    end_exact = end_exact_anim if end_exact_anim is not None else (
        read_khm(z, end_exact_anim_rel) if end_exact_anim_rel else None
    )

    out_anim = clone_anim(lower_tmpl)
    nf = out_anim["nframes"]
    aim_name_to_i = {bn: i for i, (_, bn) in enumerate(aim_anim["bones"])}
    cant_name_to_i = {bn: i for i, (_, bn) in enumerate(canted_idle_anim["bones"])}
    end_name_to_i = {bn: i for i, (_, bn) in enumerate(end_exact["bones"])} if end_exact else None

    # Initialize neutral upper/lower body from native idle_aim frame 0
    for b_idx, (_, bn) in enumerate(out_anim["bones"]):
        if bn in aim_name_to_i:
            src = aim_anim["tr"][aim_name_to_i[bn]][0]
            for f in range(nf):
                out_anim["tr"][b_idx][f] = [src[0], src[1], src[2]]

    # Frame 0 = exact canted_idle_anim frame 0 (0.0 deg seam with Canted Aim!)
    for b_idx, (_, bn) in enumerate(out_anim["bones"]):
        if bn in cant_name_to_i:
            src = canted_idle_anim["tr"][cant_name_to_i[bn]][0]
            out_anim["tr"][b_idx][0] = [src[0], src[1], src[2]]

    ref_offsets, _, _ = get_hand_offsets_in_prop(aim_anim, 0, parents, bone_order)
    ref_hand_local = {
        "R": aim_anim["tr"][aim_name_to_i["Bip001 R Hand"]][0][0],
        "L": aim_anim["tr"][aim_name_to_i["Bip001 L Hand"]][0][0],
    }

    wp_c0, wq_c0 = compute_fk(canted_idle_anim["bones"], canted_idle_anim["tr"], 0, parents, bone_order)
    start_p, start_q = wp_c0["Prop_R"], wq_c0["Prop_R"]
    start_rp = extract_elbow_pole(wp_c0, "R")
    start_lp = extract_elbow_pole(wp_c0, "L")

    max_err = 0.0
    for f in range(1, nf):
        if f == nf - 1 and end_exact is not None:
            for b_idx, (_, bn) in enumerate(out_anim["bones"]):
                if bn in end_name_to_i:
                    src = end_exact["tr"][end_name_to_i[bn]][0]
                    out_anim["tr"][b_idx][f] = [src[0], src[1], src[2]]
            continue

        u = f / float(nf - 1)
        t = u * u * (3.0 - 2.0 * u)
        arc = math.sin(math.pi * u)

        # Keep head upright level throughout (for Canted LRC) or blend upright (1.0) -> ready head blend
        tgt_hb = 1.0 if keep_head_upright else end_head_blend
        head_blend = (1.0 - t) + tgt_hb * t
        level_head_upright(out_anim, f, parents, bone_order, upright_head_wq, head_blend)

        p_t = v_add(v_lerp(start_p, end_prop_p, t), (-0.020 * arc, -0.020 * arc, +0.030 * arc))
        q_t = q_slerp(start_q, end_prop_q, t)
        rp_t = v_norm(v_lerp(start_rp, v_norm(end_r_pole), t))
        lp_t = v_norm(v_lerp(start_lp, v_norm(end_l_pole), t))
        apply_pose_to_frame(out_anim, f, ref_offsets, parents, bone_order, p_t, q_t, rp_t, lp_t, ref_hand_local)

        wp_chk, _ = compute_fk(out_anim["bones"], out_anim["tr"], f, parents, bone_order)
        err = v_len(v_sub(wp_chk["Prop_R"], p_t))
        if err > max_err:
            max_err = err

    append_missing_prop_bones(out_anim, prop_ref_anim)
    write_khm(OUT_DIR / f"{out_name}.khm", out_anim)
    print(f"[OK] {out_name:24s}: simultaneous cant<->ready transition ({nf} frames) max_err={max_err:.4f}m")


def generate_canted_compressed_lr_pair(z, parents, bone_order, prop_ref_anim, upright_head_wq,
                                       target_pos, pitch_deg, yaw_deg, cant_deg, r_pole, l_pole):
    """
    Generate Layer-2 Canted Compressed Low Ready idle + walk_low clips (-38 deg depressed
    muzzle + -45 deg inward roll + upright level head) so operators in Keep Ready / Guarded
    Low Ready maintain their tactical weapon cant instead of un-canting and re-canting.
    """
    aim_anim = read_khm(z, "rifle/idle_aim.khm")
    walk_anim = read_khm(z, "rifle/walk_front_low.khm")
    ref_offsets, _, _ = get_hand_offsets_in_prop(aim_anim, 0, parents, bone_order)
    aim_name_to_i = {bn: i for i, (_, bn) in enumerate(aim_anim["bones"])}
    ref_hand_local = {
        "R": aim_anim["tr"][aim_name_to_i["Bip001 R Hand"]][0][0],
        "L": aim_anim["tr"][aim_name_to_i["Bip001 L Hand"]][0][0],
    }

    tgt_p, tgt_q = build_prop_target(target_pos, pitch_deg, yaw_deg, cant_deg)

    # 1. Idle (subtle breathing sway, upright level head)
    idle_out = clone_anim(aim_anim)
    nf = idle_out["nframes"]
    max_err_i = 0.0
    for f in range(nf):
        phase = 2.0 * math.pi * f / max(1, nf - 1)
        sway = (0.0, 0.004 * math.sin(phase), 0.002 * math.cos(phase))
        p_f = v_add(tgt_p, sway)
        level_head_upright(idle_out, f, parents, bone_order, upright_head_wq, 1.0)
        apply_pose_to_frame(idle_out, f, ref_offsets, parents, bone_order, p_f, tgt_q, r_pole, l_pole, ref_hand_local)
        wp_c, _ = compute_fk(idle_out["bones"], idle_out["tr"], f, parents, bone_order)
        max_err_i = max(max_err_i, v_len(v_sub(wp_c["Prop_R"], p_f)))
    append_missing_prop_bones(idle_out, prop_ref_anim)
    write_khm(OUT_DIR / "rifle_cant_low_ready_comp_idle.khm", idle_out)

    # 2. Walk (preserves walk_front_low lower-body stride, neutral fingers from aim_anim, upright level head)
    walk_out = clone_anim(walk_anim)
    has_prop = any(bn == "Prop_R" for _, bn in walk_out["bones"])
    if not has_prop:
        prop_src = aim_anim["tr"][aim_name_to_i["Prop_R"]][0]
        walk_out["bones"].append((len(walk_out["bones"]), "Prop_R"))
        walk_out["tr"].append([[prop_src[0], prop_src[1], prop_src[2]] for _ in range(walk_out["nframes"])])

    upper_bones = {
        "Bip001 Spine1", "Bip001 Neck", "Bip001 Head", "Bip001 HeadNub",
        "Bip001 L Clavicle", "Bip001 L UpperArm", "Bip001 L Forearm", "Bip001 L Hand",
        "Bip001 L Finger0", "Bip001 L Finger01", "Bip001 L Finger0Nub",
        "Bip001 L Finger1", "Bip001 L Finger11", "Bip001 L Finger1Nub",
        "Bip001 L Finger2", "Bip001 L Finger21", "Bip001 L Finger2Nub",
        "Bip001 R Clavicle", "Bip001 R UpperArm", "Bip001 R Forearm", "Bip001 R Hand",
        "Bip001 R Finger0", "Bip001 R Finger01", "Bip001 R Finger0Nub",
        "Bip001 R Finger1", "Bip001 R Finger11", "Bip001 R Finger1Nub",
        "Bip001 R Finger2", "Bip001 R Finger21", "Bip001 R Finger2Nub",
        "Prop_R",
    }
    for b_idx, (_, bn) in enumerate(walk_out["bones"]):
        if bn in upper_bones and bn in aim_name_to_i:
            src = aim_anim["tr"][aim_name_to_i[bn]][0]
            for f in range(walk_out["nframes"]):
                walk_out["tr"][b_idx][f] = [src[0], src[1], src[2]]

    wp0, _ = compute_fk(aim_anim["bones"], aim_anim["tr"], 0, parents, bone_order)
    chest0 = v_mul(v_add(wp0["Bip001 R UpperArm"], wp0["Bip001 L UpperArm"]), 0.5)
    head0 = wp0["Bip001 Head"]
    nf_w = walk_out["nframes"]
    max_err_w = 0.0
    for f in range(nf_w):
        wpf, _ = compute_fk(walk_out["bones"], walk_out["tr"], f, parents, bone_order)
        chest_f = v_mul(v_add(wpf["Bip001 R UpperArm"], wpf["Bip001 L UpperArm"]), 0.5)
        delta_chest = v_sub(chest_f, chest0)
        delta_head = v_sub(wpf["Bip001 Head"], head0)
        bob = (
            delta_chest[0] * 0.40,
            min(delta_chest[1] * 0.90, delta_head[1] * 0.90),
            max(delta_chest[2], delta_head[2]),
        )
        p_f = v_add(tgt_p, bob)
        level_head_upright(walk_out, f, parents, bone_order, upright_head_wq, 1.0)
        apply_pose_to_frame(walk_out, f, ref_offsets, parents, bone_order, p_f, tgt_q, r_pole, l_pole, ref_hand_local)
        wp_c, _ = compute_fk(walk_out["bones"], walk_out["tr"], f, parents, bone_order)
        max_err_w = max(max_err_w, v_len(v_sub(wp_c["Prop_R"], p_f)))
    append_missing_prop_bones(walk_out, prop_ref_anim)
    write_khm(OUT_DIR / "rifle_cant_low_ready_comp_walk.khm", walk_out)

    print(f"[OK] rifle_cant_low_ready_comp: Prop=({tgt_p[0]:+.3f},{tgt_p[1]:+.3f},{tgt_p[2]:+.3f}) "
          f"p={pitch_deg:+.1f} y={yaw_deg:+.1f} roll={cant_deg:+.1f}deg err_idle={max_err_i:.4f}m err_walk={max_err_w:.4f}m")
    return idle_out, tgt_p, tgt_q


def main():
    parents, bone_order = load_bone_parents()
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(DATA_STORE_ZIP) as z:
        prop_ref_anim = read_khm(z, "rifle/idle_low.khm")
        unarmed_idle = read_khm(z, "unarmed/idle_weaponless.khm")
        _, wq_unarmed = compute_fk(unarmed_idle["bones"], unarmed_idle["tr"], 0, parents, bone_order)
        upright_head_wq = wq_unarmed["Bip001 Head"]

        # 1. Rifle High Ready (Aesthetic diagonal across-the-chest CQB High Ready: buttstock
        #    tucked low under right ribs/armpit, rifle angled diagonally across the chest toward
        #    upper-left at +43 deg pitch / +36 deg yaw / -10 deg inward roll so muzzle clears
        #    helmet/NVGs by 34 cm while looking sharp & natural from DK2's isometric camera)
        generate_stance_set(
            z, parents, bone_order, prop_ref_anim,
            prefix="rifle_high_ready",
            base_aim_rel="rifle/idle_aim.khm",
            base_walk_rel="rifle/walk_front_low.khm",
            base_lower_rel="rifle/lower_weapon.khm",
            target_pos=(-0.128, 1.250, 0.318),
            pitch_deg=43.0,
            yaw_deg=36.0,
            roll_deg=-10.0,
            r_pole=(-0.46, -0.84, -0.28),
            l_pole=(0.38, -0.88, 0.28),
            upright_head_wq=upright_head_wq,
            head_level_blend=0.85,
        )
        # 2. Rifle High Port (tight right-side-of-helmet vertical stack port: compact Z=0.308,
        #    steep +68 deg pitch, subtle -3 deg outboard yaw & +10 deg roll clear NVGs/helmet
        #    cleanly while keeping a tight hallway/stack silhouette and alert upright head)
        generate_stance_set(
            z, parents, bone_order, prop_ref_anim,
            prefix="rifle_high_port",
            base_aim_rel="rifle/idle_aim.khm",
            base_walk_rel="rifle/walk_front_low.khm",
            base_lower_rel="rifle/lower_weapon.khm",
            target_pos=(-0.185, 1.255, 0.308),
            pitch_deg=68.0,
            yaw_deg=-3.0,
            roll_deg=10.0,
            r_pole=(-0.46, -0.82, -0.34),
            l_pole=(0.32, -0.90, 0.28),
            upright_head_wq=upright_head_wq,
            head_level_blend=0.85,
        )
        # 3. Pistol High Ready (upper-chest compressed ready below helmet/NVGs, muzzle +22 deg UP)
        generate_stance_set(
            z, parents, bone_order, prop_ref_anim,
            prefix="pistol_high_ready",
            base_aim_rel="pistol/idle_aim.khm",
            base_walk_rel="pistol/walk_front_low.khm",
            base_lower_rel="pistol/lower_weapon.khm",
            target_pos=(-0.030, 1.375, 0.385),
            pitch_deg=22.0,
            yaw_deg=5.0,
            roll_deg=0.0,
            r_pole=(-0.45, -0.88, -0.15),
            l_pole=(0.45, -0.88, -0.15),
            upright_head_wq=upright_head_wq,
            head_level_blend=0.80,
        )
        # 4. Rifle Tactical Sprint (COD 3rd-person one-handed raised beside right shoulder,
        #    steep +66 deg barrel up, native free-pumping left arm from unarmed/run_weaponless.khm)
        generate_tac_sprint(
            z, parents, bone_order, prop_ref_anim,
            out_name="rifle_tac_sprint",
            base_aim_rel="rifle/idle_aim.khm",
            rel_pos_from_rsh=(-0.085, +0.025, +0.165),
            pitch_deg=66.0,
            yaw_deg=12.0,
            roll_deg=14.0,
            r_pole=(-0.62, -0.72, -0.32),
            pump_z=0.045,
            pump_y=0.020,
            pump_pitch=5.0,
            pump_yaw=4.0,
        )
        # 5. Pistol Tactical Sprint (COD 3rd-person one-handed raised near right shoulder,
        #    muzzle +56 deg UP, native free-pumping left arm)
        generate_tac_sprint(
            z, parents, bone_order, prop_ref_anim,
            out_name="pistol_tac_sprint",
            base_aim_rel="pistol/idle_aim.khm",
            rel_pos_from_rsh=(-0.055, +0.035, +0.220),
            pitch_deg=56.0,
            yaw_deg=10.0,
            roll_deg=8.0,
            r_pole=(-0.55, -0.78, -0.28),
            pump_z=0.055,
            pump_y=0.025,
            pump_pitch=6.0,
            pump_yaw=4.0,
        )

        # --- 6. Muzzle Strike Variations (21 frames / 0.667s, <Event frame="7"/>) ---
        r_aim_a = read_khm(z, "rifle/idle_aim.khm")
        r_low_a = read_khm(z, "rifle/idle_low.khm")
        p_aim_a = read_khm(z, "pistol/idle_aim.khm")
        p_low_a = read_khm(z, "pistol/idle_low.khm")

        r_aim_wp, r_aim_wq = compute_fk(r_aim_a["bones"], r_aim_a["tr"], 0, parents, bone_order)
        r_low_wp, r_low_wq = compute_fk(r_low_a["bones"], r_low_a["tr"], 0, parents, bone_order)
        p_aim_wp, p_aim_wq = compute_fk(p_aim_a["bones"], p_aim_a["tr"], 0, parents, bone_order)
        p_low_wp, p_low_wq = compute_fk(p_low_a["bones"], p_low_a["tr"], 0, parents, bone_order)

        r_aim_p, r_aim_q = r_aim_wp["Prop_R"], r_aim_wq["Prop_R"]
        r_low_p, r_low_q = r_low_wp["Prop_R"], r_low_wq["Prop_R"]
        p_aim_p, p_aim_q = p_aim_wp["Prop_R"], p_aim_wq["Prop_R"]
        p_low_p, p_low_q = p_low_wp["Prop_R"], p_low_wq["Prop_R"]

        r_aim_rp, r_aim_lp = extract_elbow_pole(r_aim_wp, "R"), extract_elbow_pole(r_aim_wp, "L")
        r_low_rp, r_low_lp = extract_elbow_pole(r_low_wp, "R"), extract_elbow_pole(r_low_wp, "L")
        p_aim_rp, p_aim_lp = extract_elbow_pole(p_aim_wp, "R"), extract_elbow_pole(p_aim_wp, "L")
        p_low_rp, p_low_lp = extract_elbow_pole(p_low_wp, "R"), extract_elbow_pole(p_low_wp, "L")

        r_hr_p, r_hr_q = build_prop_target((-0.128, 1.250, 0.318), 43.0, 36.0, -10.0)
        r_hp_p, r_hp_q = build_prop_target((-0.185, 1.255, 0.308), 68.0, -3.0, 10.0)
        p_hr_p, p_hr_q = build_prop_target((-0.030, 1.375, 0.385), 22.0, 5.0, 0.0)

        r_hr_rp, r_hr_lp = (-0.46, -0.84, -0.28), (0.38, -0.88, 0.28)
        r_hp_rp, r_hp_lp = (-0.46, -0.82, -0.34), (0.32, -0.90, 0.28)
        p_hr_rp, p_hr_lp = (-0.45, -0.88, -0.15), (0.45, -0.88, -0.15)

        r_punch_rp = (-0.58, -0.76, -0.28)
        r_punch_lp = (0.30, -0.92, -0.22)
        p_punch_rp = (-0.48, -0.86, -0.14)
        p_punch_lp = (0.48, -0.86, -0.14)

        def qt(pitch, yaw, roll):
            return build_prop_target((0.0, 0.0, 0.0), pitch, yaw, roll)[1]

        # 6a. Rifle Low Ready Muzzle Strike: downward slide wind-up -> explosive upward-forward horizontal punch -> aim
        generate_muzzle_strike(
            z, parents, bone_order, prop_ref_anim,
            out_name="rifle_melee_low_ready",
            base_aim_rel="rifle/idle_aim.khm",
            base_hit_rel="rifle/hit_in_face.khm",
            start_exact_anim_rel="rifle/idle_low.khm",
            keyframes=[
                (0,  r_low_p,                 r_low_q,            0.0,  0.0, r_low_rp,   r_low_lp,   "smooth"),
                (3,  (-0.095, 1.225, 0.215),  qt(-56.0, 10.0, 12.0), -4.0, -5.0, (-0.55, -0.72, -0.42), (0.35, -0.88, 0.28), "snap_out"),
                (5,  (-0.105, 1.385, 0.385),  qt(-14.0,  3.0,  3.0),  6.0,  3.0, r_punch_rp, r_punch_lp, "snap_in"),
                (7,  (-0.100, 1.490, 0.545),  qt(  0.0,  0.0,  0.0), 14.0,  8.0, r_punch_rp, r_punch_lp, "snap_in"),
                (9,  (-0.105, 1.486, 0.525),  qt( +1.0,  0.0,  0.0), 12.0,  6.0, r_punch_rp, r_punch_lp, "smooth"),
                (14, (-0.116, 1.480, 0.425),  qt(  0.0,  0.0,  0.0),  4.0,  2.0, r_aim_rp,   r_aim_lp,   "smooth"),
                (20, r_aim_p,                 r_aim_q,            0.0,  0.0, r_aim_rp,   r_aim_lp,   "smooth"),
            ],
        )

        # 6b. Rifle High Ready Muzzle Strike: fluid diagonal sweep down-forward from High Ready into horizontal punch -> aim
        generate_muzzle_strike(
            z, parents, bone_order, prop_ref_anim,
            out_name="rifle_melee_high_ready",
            base_aim_rel="rifle/idle_aim.khm",
            base_hit_rel="rifle/hit_in_face.khm",
            upright_head_wq=upright_head_wq,
            head_level_start=0.85,
            head_level_end=0.0,
            head_level_end_frame=6,
            keyframes=[
                (0,  r_hr_p,                  r_hr_q,             0.0,  0.0, r_hr_rp,    r_hr_lp,    "smooth"),
                (3,  (-0.124, 1.375, 0.335),  qt(+22.0, 16.0, -4.0), -2.0, -4.0, r_hr_rp,    r_hr_lp,    "snap_out"),
                (5,  (-0.110, 1.462, 0.445),  qt( +5.0,  4.0,  0.0),  7.0,  4.0, r_punch_rp, r_punch_lp, "snap_in"),
                (7,  (-0.100, 1.500, 0.545),  qt(  0.0,  0.0,  0.0), 14.0,  8.0, r_punch_rp, r_punch_lp, "snap_in"),
                (9,  (-0.106, 1.494, 0.525),  qt(  0.0,  0.0,  0.0), 11.0,  6.0, r_punch_rp, r_punch_lp, "smooth"),
                (14, (-0.116, 1.482, 0.425),  qt(  0.0,  0.0,  0.0),  4.0,  2.0, r_aim_rp,   r_aim_lp,   "smooth"),
                (20, r_aim_p,                 r_aim_q,            0.0,  0.0, r_aim_rp,   r_aim_lp,   "smooth"),
            ],
        )

        # 6c. Rifle High Port Muzzle Strike: fluid pitch-down from High Port into straight horizontal punch -> aim
        generate_muzzle_strike(
            z, parents, bone_order, prop_ref_anim,
            out_name="rifle_melee_high_port",
            base_aim_rel="rifle/idle_aim.khm",
            base_hit_rel="rifle/hit_in_face.khm",
            upright_head_wq=upright_head_wq,
            head_level_start=0.85,
            head_level_end=0.0,
            head_level_end_frame=6,
            keyframes=[
                (0,  r_hp_p,                  r_hp_q,             0.0,  0.0, r_hp_rp,    r_hp_lp,    "smooth"),
                (3,  (-0.158, 1.375, 0.335),  qt(+38.0, -2.0,  6.0), -2.0, -3.0, r_hp_rp,    r_hp_lp,    "snap_out"),
                (5,  (-0.122, 1.465, 0.450),  qt( +9.0, -1.0,  2.0),  7.0,  4.0, r_punch_rp, r_punch_lp, "snap_in"),
                (7,  (-0.100, 1.500, 0.545),  qt(  0.0,  0.0,  0.0), 14.0,  8.0, r_punch_rp, r_punch_lp, "snap_in"),
                (9,  (-0.106, 1.494, 0.525),  qt(  0.0,  0.0,  0.0), 11.0,  6.0, r_punch_rp, r_punch_lp, "smooth"),
                (14, (-0.116, 1.482, 0.425),  qt(  0.0,  0.0,  0.0),  4.0,  2.0, r_aim_rp,   r_aim_lp,   "smooth"),
                (20, r_aim_p,                 r_aim_q,            0.0,  0.0, r_aim_rp,   r_aim_lp,   "smooth"),
            ],
        )

        # 6d. Rifle Muzzle Strike While Aiming ("Muzzle Thump"): short draw-back w/ subtle dip -> explosive solar-plexus jab -> snap back
        generate_muzzle_strike(
            z, parents, bone_order, prop_ref_anim,
            out_name="rifle_melee_aim",
            base_aim_rel="rifle/idle_aim.khm",
            base_hit_rel="rifle/hit_in_face.khm",
            start_exact_anim_rel="rifle/idle_aim.khm",
            keyframes=[
                (0,  r_aim_p,                 r_aim_q,            0.0,  0.0, r_aim_rp,   r_aim_lp,   "smooth"),
                (3,  (-0.135, 1.425, 0.250),  qt( -7.0,  2.0,  4.0), -5.0, -6.0, (-0.56, -0.78, -0.26), (0.36, -0.90, 0.22), "snap_out"),
                (5,  (-0.114, 1.448, 0.435),  qt( -2.0,  0.0,  0.0),  8.0,  4.0, r_punch_rp, r_punch_lp, "snap_in"),
                (7,  (-0.102, 1.458, 0.555),  qt(  0.0,  0.0,  0.0), 16.0,  9.0, r_punch_rp, r_punch_lp, "snap_in"),
                (9,  (-0.108, 1.462, 0.532),  qt(  0.0,  0.0,  0.0), 13.0,  7.0, r_punch_rp, r_punch_lp, "smooth"),
                (13, (-0.119, 1.474, 0.415),  qt(  0.0,  0.0,  0.0),  4.0,  2.0, r_aim_rp,   r_aim_lp,   "smooth"),
                (20, r_aim_p,                 r_aim_q,            0.0,  0.0, r_aim_rp,   r_aim_lp,   "smooth"),
            ],
        )

        # 6e. Pistol High Ready Muzzle Strike: compressed High Ready -> two-handed level horizontal muzzle punch -> aim
        generate_muzzle_strike(
            z, parents, bone_order, prop_ref_anim,
            out_name="pistol_melee_high_ready",
            base_aim_rel="pistol/idle_aim.khm",
            base_hit_rel="pistol/hit_in_face.khm",
            upright_head_wq=upright_head_wq,
            head_level_start=0.80,
            head_level_end=0.0,
            head_level_end_frame=6,
            keyframes=[
                (0,  p_hr_p,                  p_hr_q,             0.0,  0.0, p_hr_rp,    p_hr_lp,    "smooth"),
                (3,  (-0.036, 1.430, 0.340),  qt(+40.0,  3.0,  0.0), -3.0, -4.0, p_hr_rp,    p_hr_lp,    "snap_out"),
                (5,  (-0.050, 1.525, 0.590),  qt(+10.0,  1.0,  0.0),  6.0,  3.0, p_punch_rp, p_punch_lp, "snap_in"),
                (7,  (-0.055, 1.558, 0.805),  qt(  0.0,  0.0,  0.0), 13.0,  6.0, p_punch_rp, p_punch_lp, "snap_in"),
                (9,  (-0.058, 1.560, 0.785),  qt(  0.0,  0.0,  0.0), 10.0,  4.0, p_punch_rp, p_punch_lp, "smooth"),
                (14, (-0.062, 1.563, 0.718),  qt(  0.0,  0.0,  0.0),  3.0,  1.0, p_aim_rp,   p_aim_lp,   "smooth"),
                (20, p_aim_p,                 p_aim_q,            0.0,  0.0, p_aim_rp,   p_aim_lp,   "smooth"),
            ],
        )

        # 6f. Pistol Low Ready Muzzle Strike: snap up to compressed chest -> two-handed level horizontal muzzle punch -> aim
        generate_muzzle_strike(
            z, parents, bone_order, prop_ref_anim,
            out_name="pistol_melee_low_ready",
            base_aim_rel="pistol/idle_aim.khm",
            base_hit_rel="pistol/hit_in_face.khm",
            start_exact_anim_rel="pistol/idle_low.khm",
            keyframes=[
                (0,  p_low_p,                 p_low_q,            0.0,  0.0, p_low_rp,   p_low_lp,   "smooth"),
                (3,  (-0.038, 1.385, 0.335),  qt(+28.0,  3.0,  0.0), -2.0, -3.0, p_hr_rp,    p_hr_lp,    "snap_out"),
                (5,  (-0.050, 1.515, 0.585),  qt( +6.0,  1.0,  0.0),  6.0,  3.0, p_punch_rp, p_punch_lp, "snap_in"),
                (7,  (-0.055, 1.555, 0.805),  qt(  0.0,  0.0,  0.0), 13.0,  6.0, p_punch_rp, p_punch_lp, "snap_in"),
                (9,  (-0.058, 1.558, 0.785),  qt(  0.0,  0.0,  0.0), 10.0,  4.0, p_punch_rp, p_punch_lp, "smooth"),
                (14, (-0.062, 1.563, 0.718),  qt(  0.0,  0.0,  0.0),  3.0,  1.0, p_aim_rp,   p_aim_lp,   "smooth"),
                (20, p_aim_p,                 p_aim_q,            0.0,  0.0, p_aim_rp,   p_aim_lp,   "smooth"),
            ],
        )

        # 6g. Pistol Aiming Muzzle Strike: quick chest compression -> explosive two-handed horizontal punch -> snap back to aim
        generate_muzzle_strike(
            z, parents, bone_order, prop_ref_anim,
            out_name="pistol_melee_aim",
            base_aim_rel="pistol/idle_aim.khm",
            base_hit_rel="pistol/hit_in_face.khm",
            start_exact_anim_rel="pistol/idle_aim.khm",
            keyframes=[
                (0,  p_aim_p,                 p_aim_q,            0.0,  0.0, p_aim_rp,   p_aim_lp,   "smooth"),
                (3,  (-0.048, 1.490, 0.425),  qt(+18.0,  2.0,  0.0), -4.0, -5.0, p_hr_rp,    p_hr_lp,    "snap_out"),
                (5,  (-0.053, 1.545, 0.640),  qt( +4.0,  0.0,  0.0),  7.0,  3.0, p_punch_rp, p_punch_lp, "snap_in"),
                (7,  (-0.055, 1.558, 0.810),  qt(  0.0,  0.0,  0.0), 14.0,  6.0, p_punch_rp, p_punch_lp, "snap_in"),
                (9,  (-0.058, 1.560, 0.788),  qt(  0.0,  0.0,  0.0), 10.0,  4.0, p_punch_rp, p_punch_lp, "smooth"),
                (13, (-0.062, 1.563, 0.718),  qt(  0.0,  0.0,  0.0),  3.0,  1.0, p_aim_rp,   p_aim_lp,   "smooth"),
                (20, p_aim_p,                 p_aim_q,            0.0,  0.0, p_aim_rp,   p_aim_lp,   "smooth"),
            ],
        )

        # --- 7. Layer 1: True Low Ready (Shoulder-Mounted Depressed Muzzle, Non-Aiming) ---
        # Inspired by Jeff Gurwitch ("High vs Low Ready" 12:50) & community feedback:
        # Stock stays seated in the shoulder pocket while muzzle tilts down just enough (~20 deg)
        # so the operator looks right over the optic to see hands & floor for faster PID.
        # Preserves 100% of native breathing, lower-body stride, and directional strafe torso dynamics.
        rifle_lr_aim_specs = [
            ("rifle_low_ready_idle",   "rifle/idle_aim.khm"),
            ("rifle_low_ready_walk_f", "rifle/walk_front_aim.khm"),
            ("rifle_low_ready_walk_b", "rifle/walk_back_aim.khm"),
            ("rifle_low_ready_walk_l", "rifle/walk_left_aim.khm"),
            ("rifle_low_ready_walk_r", "rifle/walk_right_aim.khm"),
        ]
        flat_lr_idle_anim = None
        for out_nm, src_rel in rifle_lr_aim_specs:
            gen_lr = generate_depressed_aim_clip(
                z, parents, bone_order, prop_ref_anim,
                out_name=out_nm,
                src_rel=src_rel,
                pivot_back=0.16,
                target_pitch_deg=-22.0,
                relax_down=-0.012,
                relax_fwd=-0.035,
                r_pole_bias=(-0.54, -0.78, -0.32),
                l_pole_bias=(0.34, -0.90, 0.24),
                pole_blend=0.35,
                upright_head_wq=upright_head_wq,
                head_level_blend=0.75,
            )
            if out_nm == "rifle_low_ready_idle":
                flat_lr_idle_anim = gen_lr

        pistol_lr_aim_specs = [
            ("pistol_low_ready_idle",   "pistol/idle_aim.khm"),
            ("pistol_low_ready_walk_f", "pistol/walk_front_aim.khm"),
            ("pistol_low_ready_walk_b", "pistol/walk_back_aim.khm"),
            ("pistol_low_ready_walk_l", "pistol/walk_left_aim.khm"),
            ("pistol_low_ready_walk_r", "pistol/walk_right_aim.khm"),
        ]
        pistol_lr_idle_anim = None
        for out_nm, src_rel in pistol_lr_aim_specs:
            gen_plr = generate_depressed_aim_clip(
                z, parents, bone_order, prop_ref_anim,
                out_name=out_nm,
                src_rel=src_rel,
                pivot_back=0.42,
                target_pitch_deg=-22.0,
                relax_down=-0.015,
                relax_fwd=-0.055,
                r_pole_bias=(-0.46, -0.86, -0.18),
                l_pole_bias=(0.46, -0.86, -0.18),
                pole_blend=0.35,
                upright_head_wq=upright_head_wq,
                head_level_blend=0.70,
            )
            if out_nm == "pistol_low_ready_idle":
                pistol_lr_idle_anim = gen_plr

        # --- 8. Layer 2: Compressed True Low Ready (Jeff Gurwitch 2:11 / 4:20) ---
        # Distinct from vanilla Low Port (-64 deg across chest): buttstock stays seated cleanly
        # in the right shoulder pocket (X=-0.145, Y=1.318), muzzle depressed -36 deg straight
        # downrange (yaw +2 deg, roll +2 deg), upright head looking right over the optic.
        generate_stance_set(
            z, parents, bone_order, prop_ref_anim,
            prefix="rifle_low_ready_comp",
            base_aim_rel="rifle/idle_aim.khm",
            base_walk_rel="rifle/walk_front_low.khm",
            base_lower_rel="rifle/lower_weapon.khm",
            target_pos=(-0.145, 1.318, 0.292),
            pitch_deg=-36.0,
            yaw_deg=2.0,
            roll_deg=2.0,
            r_pole=(-0.52, -0.78, -0.34),
            l_pole=(0.32, -0.90, 0.26),
            upright_head_wq=upright_head_wq,
            head_level_blend=0.85,
        )
        generate_stance_set(
            z, parents, bone_order, prop_ref_anim,
            prefix="pistol_low_ready_comp",
            base_aim_rel="pistol/idle_aim.khm",
            base_walk_rel="pistol/walk_front_low.khm",
            base_lower_rel="pistol/lower_weapon.khm",
            target_pos=(-0.040, 1.245, 0.440),
            pitch_deg=-34.0,
            yaw_deg=2.0,
            roll_deg=0.0,
            r_pole=(-0.46, -0.86, -0.20),
            l_pole=(0.46, -0.86, -0.20),
            upright_head_wq=upright_head_wq,
            head_level_blend=0.75,
        )

        # 8b. Rifle Compressed Low Ready Muzzle Strike (0.0 deg seam from Compressed Low Ready -> horizontal punch -> aim)
        r_lrc_p, r_lrc_q = build_prop_target((-0.145, 1.318, 0.292), -36.0, 2.0, 2.0)
        r_lrc_rp, r_lrc_lp = (-0.52, -0.78, -0.34), (0.32, -0.90, 0.26)
        generate_muzzle_strike(
            z, parents, bone_order, prop_ref_anim,
            out_name="rifle_melee_low_ready_comp",
            base_aim_rel="rifle/idle_aim.khm",
            base_hit_rel="rifle/hit_in_face.khm",
            upright_head_wq=upright_head_wq,
            head_level_start=0.85,
            head_level_end=0.0,
            head_level_end_frame=6,
            keyframes=[
                (0,  r_lrc_p,                 r_lrc_q,            0.0,  0.0, r_lrc_rp,   r_lrc_lp,   "smooth"),
                (3,  (-0.135, 1.285, 0.258),  qt(-42.0,  3.0,  3.0), -3.0, -4.0, r_lrc_rp,   r_lrc_lp,   "snap_out"),
                (5,  (-0.114, 1.408, 0.415),  qt(-10.0,  1.0,  1.0),  6.0,  3.0, r_punch_rp, r_punch_lp, "snap_in"),
                (7,  (-0.100, 1.490, 0.545),  qt(  0.0,  0.0,  0.0), 14.0,  8.0, r_punch_rp, r_punch_lp, "snap_in"),
                (9,  (-0.105, 1.486, 0.525),  qt( +1.0,  0.0,  0.0), 12.0,  6.0, r_punch_rp, r_punch_lp, "smooth"),
                (14, (-0.116, 1.480, 0.425),  qt(  0.0,  0.0,  0.0),  4.0,  2.0, r_aim_rp,   r_aim_lp,   "smooth"),
                (20, r_aim_p,                 r_aim_q,            0.0,  0.0, r_aim_rp,   r_aim_lp,   "smooth"),
            ],
        )

        # 8c. Pistol Compressed Low Ready Muzzle Strike (0.0 deg seam from Compressed Pistol Low Ready -> punch -> aim)
        p_lrc_p, p_lrc_q = build_prop_target((-0.040, 1.245, 0.440), -34.0, 2.0, 0.0)
        p_lrc_rp, p_lrc_lp = (-0.46, -0.86, -0.20), (0.46, -0.86, -0.20)
        generate_muzzle_strike(
            z, parents, bone_order, prop_ref_anim,
            out_name="pistol_melee_low_ready_comp",
            base_aim_rel="pistol/idle_aim.khm",
            base_hit_rel="pistol/hit_in_face.khm",
            upright_head_wq=upright_head_wq,
            head_level_start=0.75,
            head_level_end=0.0,
            head_level_end_frame=6,
            keyframes=[
                (0,  p_lrc_p,                 p_lrc_q,            0.0,  0.0, p_lrc_rp,   p_lrc_lp,   "smooth"),
                (3,  (-0.040, 1.335, 0.375),  qt(-10.0,  2.0,  0.0), -2.0, -3.0, p_hr_rp,    p_hr_lp,    "snap_out"),
                (5,  (-0.050, 1.510, 0.595),  qt( +2.0,  1.0,  0.0),  6.0,  3.0, p_punch_rp, p_punch_lp, "snap_in"),
                (7,  (-0.055, 1.555, 0.805),  qt(  0.0,  0.0,  0.0), 13.0,  6.0, p_punch_rp, p_punch_lp, "snap_in"),
                (9,  (-0.058, 1.558, 0.785),  qt(  0.0,  0.0,  0.0), 10.0,  4.0, p_punch_rp, p_punch_lp, "smooth"),
                (14, (-0.062, 1.563, 0.718),  qt(  0.0,  0.0,  0.0),  3.0,  1.0, p_aim_rp,   p_aim_lp,   "smooth"),
                (20, p_aim_p,                 p_aim_q,            0.0,  0.0, p_aim_rp,   p_aim_lp,   "smooth"),
            ],
        )

        # 8d. Direct Flat True Low Ready (-22 deg) <-> Layer 2 Ready Stance transitions (ZERO 0-deg ADS overshoot!)
        generate_direct_transition(
            z, parents, bone_order, prop_ref_anim, upright_head_wq,
            base_aim_rel="rifle/idle_aim.khm", base_lower_rel="rifle/lower_weapon.khm",
            start_idle_anim=flat_lr_idle_anim, out_name="rifle_lr_lower_hr",
            end_prop_p=r_hr_p, end_prop_q=r_hr_q, end_r_pole=r_hr_rp, end_l_pole=r_hr_lp,
            start_head_blend=0.75, end_head_blend=0.85, arc_offset=(-0.015, -0.010, +0.025),
        )
        generate_direct_transition(
            z, parents, bone_order, prop_ref_anim, upright_head_wq,
            base_aim_rel="rifle/idle_aim.khm", base_lower_rel="rifle/lower_weapon.khm",
            start_idle_anim=flat_lr_idle_anim, out_name="rifle_lr_lower_hp",
            end_prop_p=r_hp_p, end_prop_q=r_hp_q, end_r_pole=r_hp_rp, end_l_pole=r_hp_lp,
            start_head_blend=0.75, end_head_blend=0.85, arc_offset=(-0.020, -0.015, +0.025),
        )
        generate_direct_transition(
            z, parents, bone_order, prop_ref_anim, upright_head_wq,
            base_aim_rel="rifle/idle_aim.khm", base_lower_rel="rifle/lower_weapon.khm",
            start_idle_anim=flat_lr_idle_anim, out_name="rifle_lr_lower_lrc",
            end_prop_p=r_lrc_p, end_prop_q=r_lrc_q, end_r_pole=r_lrc_rp, end_l_pole=r_lrc_lp,
            start_head_blend=0.75, end_head_blend=0.85, arc_offset=(0.0, -0.008, +0.008),
        )
        generate_direct_transition(
            z, parents, bone_order, prop_ref_anim, upright_head_wq,
            base_aim_rel="rifle/idle_aim.khm", base_lower_rel="rifle/lower_weapon.khm",
            start_idle_anim=flat_lr_idle_anim, out_name="rifle_lr_lower_lp",
            end_prop_p=r_low_p, end_prop_q=r_low_q, end_r_pole=r_low_rp, end_l_pole=r_low_lp,
            end_exact_anim_rel="rifle/idle_low.khm",
            start_head_blend=0.75, end_head_blend=0.0, arc_offset=(0.0, -0.010, +0.010),
        )
        generate_direct_transition(
            z, parents, bone_order, prop_ref_anim, upright_head_wq,
            base_aim_rel="pistol/idle_aim.khm", base_lower_rel="pistol/lower_weapon.khm",
            start_idle_anim=pistol_lr_idle_anim, out_name="pistol_lr_lower_hr",
            end_prop_p=p_hr_p, end_prop_q=p_hr_q, end_r_pole=p_hr_rp, end_l_pole=p_hr_lp,
            start_head_blend=0.70, end_head_blend=0.80, arc_offset=(0.0, -0.010, +0.015),
        )
        generate_direct_transition(
            z, parents, bone_order, prop_ref_anim, upright_head_wq,
            base_aim_rel="pistol/idle_aim.khm", base_lower_rel="pistol/lower_weapon.khm",
            start_idle_anim=pistol_lr_idle_anim, out_name="pistol_lr_lower_lrc",
            end_prop_p=p_lrc_p, end_prop_q=p_lrc_q, end_r_pole=p_lrc_rp, end_l_pole=p_lrc_lp,
            start_head_blend=0.70, end_head_blend=0.75, arc_offset=(0.0, -0.006, +0.006),
        )
        generate_direct_transition(
            z, parents, bone_order, prop_ref_anim, upright_head_wq,
            base_aim_rel="pistol/idle_aim.khm", base_lower_rel="pistol/lower_weapon.khm",
            start_idle_anim=pistol_lr_idle_anim, out_name="pistol_lr_lower_lp",
            end_prop_p=p_low_p, end_prop_q=p_low_q, end_r_pole=p_low_rp, end_l_pole=p_low_lp,
            end_exact_anim_rel="pistol/idle_low.khm",
            start_head_blend=0.70, end_head_blend=0.0, arc_offset=(0.0, -0.008, +0.008),
        )

        # 8e. Missing Layer-1 Flat True Low Ready Muzzle Strikes (0.0 deg seam from -22 deg True Low Ready -> punch -> ADS)
        r_flr_wp, r_flr_wq = compute_fk(flat_lr_idle_anim["bones"], flat_lr_idle_anim["tr"], 0, parents, bone_order)
        r_flr_p, r_flr_q = r_flr_wp["Prop_R"], r_flr_wq["Prop_R"]
        r_flr_rp, r_flr_lp = extract_elbow_pole(r_flr_wp, "R"), extract_elbow_pole(r_flr_wp, "L")
        generate_muzzle_strike(
            z, parents, bone_order, prop_ref_anim,
            out_name="rifle_melee_dep_lr",
            base_aim_rel="rifle/idle_aim.khm",
            base_hit_rel="rifle/hit_in_face.khm",
            start_exact_anim=flat_lr_idle_anim,
            upright_head_wq=upright_head_wq,
            head_level_start=0.75,
            head_level_end=0.0,
            head_level_end_frame=6,
            keyframes=[
                (0,  r_flr_p,                 r_flr_q,            0.0,  0.0, r_flr_rp,   r_flr_lp,   "smooth"),
                (3,  (-0.125, 1.375, 0.265),  qt(-26.0,  1.5,  2.0), -4.0, -5.0, (-0.54, -0.78, -0.30), (0.34, -0.90, 0.22), "snap_out"),
                (5,  (-0.108, 1.445, 0.430),  qt( -6.0,  0.5,  0.5),  7.0,  4.0, r_punch_rp, r_punch_lp, "snap_in"),
                (7,  (-0.100, 1.488, 0.548),  qt(  0.0,  0.0,  0.0), 15.0,  8.0, r_punch_rp, r_punch_lp, "snap_in"),
                (9,  (-0.106, 1.485, 0.526),  qt(  0.0,  0.0,  0.0), 12.0,  6.0, r_punch_rp, r_punch_lp, "smooth"),
                (14, (-0.116, 1.480, 0.425),  qt(  0.0,  0.0,  0.0),  4.0,  2.0, r_aim_rp,   r_aim_lp,   "smooth"),
                (20, r_aim_p,                 r_aim_q,            0.0,  0.0, r_aim_rp,   r_aim_lp,   "smooth"),
            ],
        )

        p_flr_wp, p_flr_wq = compute_fk(pistol_lr_idle_anim["bones"], pistol_lr_idle_anim["tr"], 0, parents, bone_order)
        p_flr_p, p_flr_q = p_flr_wp["Prop_R"], p_flr_wq["Prop_R"]
        p_flr_rp, p_flr_lp = extract_elbow_pole(p_flr_wp, "R"), extract_elbow_pole(p_flr_wp, "L")
        generate_muzzle_strike(
            z, parents, bone_order, prop_ref_anim,
            out_name="pistol_melee_dep_lr",
            base_aim_rel="pistol/idle_aim.khm",
            base_hit_rel="pistol/hit_in_face.khm",
            start_exact_anim=pistol_lr_idle_anim,
            upright_head_wq=upright_head_wq,
            head_level_start=0.70,
            head_level_end=0.0,
            head_level_end_frame=6,
            keyframes=[
                (0,  p_flr_p,                 p_flr_q,            0.0,  0.0, p_flr_rp,   p_flr_lp,   "smooth"),
                (3,  (-0.052, 1.385, 0.425),  qt(-16.0,  2.0,  0.0), -3.0, -4.0, p_hr_rp,    p_hr_lp,    "snap_out"),
                (5,  (-0.052, 1.525, 0.625),  qt( -2.0,  0.5,  0.0),  7.0,  3.0, p_punch_rp, p_punch_lp, "snap_in"),
                (7,  (-0.055, 1.558, 0.808),  qt(  0.0,  0.0,  0.0), 14.0,  6.0, p_punch_rp, p_punch_lp, "snap_in"),
                (9,  (-0.058, 1.560, 0.786),  qt(  0.0,  0.0,  0.0), 10.0,  4.0, p_punch_rp, p_punch_lp, "smooth"),
                (14, (-0.062, 1.563, 0.718),  qt(  0.0,  0.0,  0.0),  3.0,  1.0, p_aim_rp,   p_aim_lp,   "smooth"),
                (20, p_aim_p,                 p_aim_q,            0.0,  0.0, p_aim_rp,   p_aim_lp,   "smooth"),
            ],
        )

        # --- 9. Standing Tactical Weapon Cant (~45 deg inward counter-clockwise roll + upright level head) ---
        cant_idle_anim = generate_canted_aim_clip(
            z, parents, bone_order, prop_ref_anim, upright_head_wq,
            out_name="rifle_cant_idle",
            src_rel="rifle/idle_aim.khm",
            cant_deg=-45.0,
        )
        for out_nm, src_rel in [
            ("rifle_cant_walk_f", "rifle/walk_front_aim.khm"),
            ("rifle_cant_walk_b", "rifle/walk_back_aim.khm"),
            ("rifle_cant_walk_l", "rifle/walk_left_aim.khm"),
            ("rifle_cant_walk_r", "rifle/walk_right_aim.khm"),
            ("rifle_cant_fire",   "rifle/fire_aim.khm"),
        ]:
            generate_canted_aim_clip(
                z, parents, bone_order, prop_ref_anim, upright_head_wq,
                out_name=out_nm,
                src_rel=src_rel,
                cant_deg=-45.0,
            )

        # 9b. Layer-2 Canted Compressed Low Ready (-36 deg depressed + -45 deg inward roll + right-shoulder seated)
        r_cant_lrc_rp, r_cant_lrc_lp = (-0.80, -0.52, -0.24), (0.26, -0.92, 0.22)
        cant_lrc_idle_anim, r_cant_lrc_p, r_cant_lrc_q = generate_canted_compressed_lr_pair(
            z, parents, bone_order, prop_ref_anim, upright_head_wq,
            target_pos=(-0.175, 1.320, 0.295),
            pitch_deg=-36.0,
            yaw_deg=2.0,
            cant_deg=-45.0,
            r_pole=r_cant_lrc_rp,
            l_pole=r_cant_lrc_lp,
        )

        # 9c. Simultaneous Ready Positions <-> Full Canted Aim (0 deg) transitions (0.0 deg seam at both ends)
        generate_canted_transition(
            z, parents, bone_order, prop_ref_anim, upright_head_wq, cant_idle_anim,
            out_name="rifle_cant_lower_hr",
            end_prop_p=r_hr_p, end_prop_q=r_hr_q, end_r_pole=r_hr_rp, end_l_pole=r_hr_lp,
            end_head_blend=0.85,
        )
        generate_canted_transition(
            z, parents, bone_order, prop_ref_anim, upright_head_wq, cant_idle_anim,
            out_name="rifle_cant_lower_hp",
            end_prop_p=r_hp_p, end_prop_q=r_hp_q, end_r_pole=r_hp_rp, end_l_pole=r_hp_lp,
            end_head_blend=0.85,
        )
        generate_canted_transition(
            z, parents, bone_order, prop_ref_anim, upright_head_wq, cant_idle_anim,
            out_name="rifle_cant_lower_lrc",
            end_prop_p=r_cant_lrc_p, end_prop_q=r_cant_lrc_q,
            end_r_pole=r_cant_lrc_rp, end_l_pole=r_cant_lrc_lp,
            end_exact_anim=cant_lrc_idle_anim,
            keep_head_upright=True,
        )
        generate_canted_transition(
            z, parents, bone_order, prop_ref_anim, upright_head_wq, cant_idle_anim,
            out_name="rifle_cant_lower_lp",
            end_prop_p=r_low_p, end_prop_q=r_low_q, end_r_pole=r_low_rp, end_l_pole=r_low_lp,
            end_exact_anim_rel="rifle/idle_low.khm",
        )

        # 9d. Combined Canted True Low Ready (-20 deg depressed muzzle + -45 deg inward roll + right-shoulder seated)
        cant_lr_idle_anim = None
        for out_nm, src_rel in [
            ("rifle_cant_lr_idle",   "rifle/idle_aim.khm"),
            ("rifle_cant_lr_walk_f", "rifle/walk_front_aim.khm"),
            ("rifle_cant_lr_walk_b", "rifle/walk_back_aim.khm"),
            ("rifle_cant_lr_walk_l", "rifle/walk_left_aim.khm"),
            ("rifle_cant_lr_walk_r", "rifle/walk_right_aim.khm"),
        ]:
            gen_clr = generate_canted_low_ready_clip(
                z, parents, bone_order, prop_ref_anim, upright_head_wq,
                out_name=out_nm,
                src_rel=src_rel,
                target_pitch_deg=-20.0,
                cant_deg=-45.0,
            )
            if out_nm == "rifle_cant_lr_idle":
                cant_lr_idle_anim = gen_clr

        # 9d-2. Direct Ready Positions <-> Canted True Low Ready (-20 deg) transitions (no 0 deg overshoot!)
        generate_canted_transition(
            z, parents, bone_order, prop_ref_anim, upright_head_wq, cant_lr_idle_anim,
            out_name="rifle_cant_lr_lower_hr",
            end_prop_p=r_hr_p, end_prop_q=r_hr_q, end_r_pole=r_hr_rp, end_l_pole=r_hr_lp,
            end_head_blend=0.85,
        )
        generate_canted_transition(
            z, parents, bone_order, prop_ref_anim, upright_head_wq, cant_lr_idle_anim,
            out_name="rifle_cant_lr_lower_hp",
            end_prop_p=r_hp_p, end_prop_q=r_hp_q, end_r_pole=r_hp_rp, end_l_pole=r_hp_lp,
            end_head_blend=0.85,
        )
        generate_canted_transition(
            z, parents, bone_order, prop_ref_anim, upright_head_wq, cant_lr_idle_anim,
            out_name="rifle_cant_lr_lower_lrc",
            end_prop_p=r_cant_lrc_p, end_prop_q=r_cant_lrc_q,
            end_r_pole=r_cant_lrc_rp, end_l_pole=r_cant_lrc_lp,
            end_exact_anim=cant_lrc_idle_anim,
            keep_head_upright=True,
        )
        generate_canted_transition(
            z, parents, bone_order, prop_ref_anim, upright_head_wq, cant_lr_idle_anim,
            out_name="rifle_cant_lr_lower_lp",
            end_prop_p=r_low_p, end_prop_q=r_low_q, end_r_pole=r_low_rp, end_l_pole=r_low_lp,
            end_exact_anim_rel="rifle/idle_low.khm",
        )

        # 9e. Canted Muzzle Strike Variations (21 frames / 0.667s, <Event frame="7"/>)
        # Every variant enters at 0.0 deg seam from its exact pre-melee pose, drives an explosive
        # -45 deg canted horizontal muzzle punch from the right shoulder pocket at frame 7, and
        # recovers at 0.0 deg seam into rifle_cant_idle frame 0.
        r_cant_wp, r_cant_wq = compute_fk(cant_idle_anim["bones"], cant_idle_anim["tr"], 0, parents, bone_order)
        r_cant_p, r_cant_q = r_cant_wp["Prop_R"], r_cant_wq["Prop_R"]
        r_cant_rp, r_cant_lp = extract_elbow_pole(r_cant_wp, "R"), extract_elbow_pole(r_cant_wp, "L")

        r_clr_wp, r_clr_wq = compute_fk(cant_lr_idle_anim["bones"], cant_lr_idle_anim["tr"], 0, parents, bone_order)
        r_clr_p, r_clr_q = r_clr_wp["Prop_R"], r_clr_wq["Prop_R"]
        r_clr_rp, r_clr_lp = extract_elbow_pole(r_clr_wp, "R"), extract_elbow_pole(r_clr_wp, "L")

        r_cant_punch_rp = (-0.82, -0.50, -0.20)
        r_cant_punch_lp = (0.24, -0.94, 0.16)

        # 9e-1. Full Canted Aim -> Canted Muzzle Thump -> Full Canted Aim
        generate_muzzle_strike(
            z, parents, bone_order, prop_ref_anim,
            out_name="rifle_melee_cant_aim",
            base_aim_rel="rifle/idle_aim.khm",
            base_hit_rel="rifle/hit_in_face.khm",
            start_exact_anim=cant_idle_anim,
            end_exact_anim=cant_idle_anim,
            upright_head_wq=upright_head_wq,
            head_level_start=1.0,
            head_level_end=1.0,
            keyframes=[
                (0,  r_cant_p,                r_cant_q,             0.0,  0.0, r_cant_rp,       r_cant_lp,       "smooth"),
                (3,  (-0.185, 1.455, 0.250),  qt( -6.0, +2.0, -47.0), -5.0, -6.0, (-0.84, -0.48, -0.22), (0.28, -0.92, 0.20), "snap_out"),
                (5,  (-0.160, 1.472, 0.425),  qt( -1.5,  0.0, -45.0),  8.0,  4.0, r_cant_punch_rp, r_cant_punch_lp, "snap_in"),
                (7,  (-0.145, 1.480, 0.535),  qt(  0.0,  0.0, -45.0), 16.0,  9.0, r_cant_punch_rp, r_cant_punch_lp, "snap_in"),
                (9,  (-0.155, 1.484, 0.510),  qt(  0.0,  0.0, -45.0), 13.0,  7.0, r_cant_punch_rp, r_cant_punch_lp, "smooth"),
                (13, (-0.178, 1.492, 0.400),  qt( +0.5, +0.3, -45.0),  4.0,  2.0, r_cant_rp,       r_cant_lp,       "smooth"),
                (20, r_cant_p,                r_cant_q,             0.0,  0.0, r_cant_rp,       r_cant_lp,       "smooth"),
            ],
        )

        # 9e-2. Canted True Low Ready (-20 deg, -45 deg roll) -> Canted Muzzle Strike -> Full Canted Aim
        generate_muzzle_strike(
            z, parents, bone_order, prop_ref_anim,
            out_name="rifle_melee_cant_lr",
            base_aim_rel="rifle/idle_aim.khm",
            base_hit_rel="rifle/hit_in_face.khm",
            start_exact_anim=cant_lr_idle_anim,
            end_exact_anim=cant_idle_anim,
            upright_head_wq=upright_head_wq,
            head_level_start=1.0,
            head_level_end=1.0,
            keyframes=[
                (0,  r_clr_p,                 r_clr_q,              0.0,  0.0, r_clr_rp,        r_clr_lp,        "smooth"),
                (3,  (-0.180, 1.395, 0.248),  qt(-25.0, +2.0, -46.0), -4.0, -5.0, (-0.82, -0.50, -0.24), (0.30, -0.92, 0.16), "snap_out"),
                (5,  (-0.158, 1.455, 0.420),  qt( -6.0, +0.5, -45.0),  7.0,  4.0, r_cant_punch_rp, r_cant_punch_lp, "snap_in"),
                (7,  (-0.145, 1.482, 0.535),  qt(  0.0,  0.0, -45.0), 15.0,  8.0, r_cant_punch_rp, r_cant_punch_lp, "snap_in"),
                (9,  (-0.155, 1.486, 0.510),  qt( +0.5,  0.0, -45.0), 12.0,  6.0, r_cant_punch_rp, r_cant_punch_lp, "smooth"),
                (14, (-0.178, 1.492, 0.402),  qt( +0.8, +0.3, -45.0),  4.0,  2.0, r_cant_rp,       r_cant_lp,       "smooth"),
                (20, r_cant_p,                r_cant_q,             0.0,  0.0, r_cant_rp,       r_cant_lp,       "smooth"),
            ],
        )

        # 9e-3. Diagonal High Ready -> Simultaneous Sweep & Roll to -45 deg Canted Punch -> Full Canted Aim
        generate_muzzle_strike(
            z, parents, bone_order, prop_ref_anim,
            out_name="rifle_melee_cant_high_ready",
            base_aim_rel="rifle/idle_aim.khm",
            base_hit_rel="rifle/hit_in_face.khm",
            end_exact_anim=cant_idle_anim,
            upright_head_wq=upright_head_wq,
            head_level_start=0.85,
            head_level_end=1.0,
            head_level_end_frame=6,
            keyframes=[
                (0,  r_hr_p,                  r_hr_q,               0.0,  0.0, r_hr_rp,         r_hr_lp,         "smooth"),
                (3,  (-0.140, 1.375, 0.330),  qt(+22.0, +16.0, -24.0), -2.0, -4.0, (-0.66, -0.70, -0.26), (0.32, -0.90, 0.20), "snap_out"),
                (5,  (-0.148, 1.465, 0.435),  qt( +4.0,  +4.0, -40.0),  7.0,  4.0, r_cant_punch_rp, r_cant_punch_lp, "snap_in"),
                (7,  (-0.145, 1.488, 0.535),  qt(  0.0,   0.0, -45.0), 14.0,  8.0, r_cant_punch_rp, r_cant_punch_lp, "snap_in"),
                (9,  (-0.155, 1.490, 0.510),  qt(  0.0,   0.0, -45.0), 11.0,  6.0, r_cant_punch_rp, r_cant_punch_lp, "smooth"),
                (14, (-0.178, 1.494, 0.402),  qt( +0.5,  +0.3, -45.0),  4.0,  2.0, r_cant_rp,       r_cant_lp,       "smooth"),
                (20, r_cant_p,                r_cant_q,             0.0,  0.0, r_cant_rp,       r_cant_lp,       "smooth"),
            ],
        )

        # 9e-4. High Port -> Simultaneous Drop & Roll to -45 deg Canted Punch -> Full Canted Aim
        generate_muzzle_strike(
            z, parents, bone_order, prop_ref_anim,
            out_name="rifle_melee_cant_high_port",
            base_aim_rel="rifle/idle_aim.khm",
            base_hit_rel="rifle/hit_in_face.khm",
            end_exact_anim=cant_idle_anim,
            upright_head_wq=upright_head_wq,
            head_level_start=0.85,
            head_level_end=1.0,
            head_level_end_frame=6,
            keyframes=[
                (0,  r_hp_p,                  r_hp_q,               0.0,  0.0, r_hp_rp,         r_hp_lp,         "smooth"),
                (3,  (-0.172, 1.378, 0.332),  qt(+38.0, -2.0, -10.0), -2.0, -3.0, (-0.68, -0.68, -0.26), (0.30, -0.92, 0.22), "snap_out"),
                (5,  (-0.155, 1.468, 0.440),  qt( +8.0, -1.0, -36.0),  7.0,  4.0, r_cant_punch_rp, r_cant_punch_lp, "snap_in"),
                (7,  (-0.145, 1.488, 0.535),  qt(  0.0,  0.0, -45.0), 14.0,  8.0, r_cant_punch_rp, r_cant_punch_lp, "snap_in"),
                (9,  (-0.155, 1.490, 0.510),  qt(  0.0,  0.0, -45.0), 11.0,  6.0, r_cant_punch_rp, r_cant_punch_lp, "smooth"),
                (14, (-0.178, 1.494, 0.402),  qt( +0.5, +0.3, -45.0),  4.0,  2.0, r_cant_rp,       r_cant_lp,       "smooth"),
                (20, r_cant_p,                r_cant_q,             0.0,  0.0, r_cant_rp,       r_cant_lp,       "smooth"),
            ],
        )

        # 9e-5. Canted Compressed Low Ready (-38 deg, -45 deg roll) -> Canted Punch -> Full Canted Aim
        generate_muzzle_strike(
            z, parents, bone_order, prop_ref_anim,
            out_name="rifle_melee_cant_low_ready_comp",
            base_aim_rel="rifle/idle_aim.khm",
            base_hit_rel="rifle/hit_in_face.khm",
            start_exact_anim=cant_lrc_idle_anim,
            end_exact_anim=cant_idle_anim,
            upright_head_wq=upright_head_wq,
            head_level_start=1.0,
            head_level_end=1.0,
            keyframes=[
                (0,  r_cant_lrc_p,            r_cant_lrc_q,         0.0,  0.0, r_cant_lrc_rp,   r_cant_lrc_lp,   "smooth"),
                (3,  (-0.172, 1.285, 0.258),  qt(-42.0, +2.0, -46.0), -3.0, -4.0, (-0.80, -0.52, -0.24), (0.26, -0.92, 0.20), "snap_out"),
                (5,  (-0.155, 1.415, 0.408),  qt(-10.0, +1.0, -45.0),  6.0,  3.0, r_cant_punch_rp, r_cant_punch_lp, "snap_in"),
                (7,  (-0.145, 1.485, 0.535),  qt(  0.0,  0.0, -45.0), 14.0,  8.0, r_cant_punch_rp, r_cant_punch_lp, "snap_in"),
                (9,  (-0.155, 1.488, 0.510),  qt( +0.5,  0.0, -45.0), 12.0,  6.0, r_cant_punch_rp, r_cant_punch_lp, "smooth"),
                (14, (-0.178, 1.494, 0.402),  qt( +0.8, +0.3, -45.0),  4.0,  2.0, r_cant_rp,       r_cant_lp,       "smooth"),
                (20, r_cant_p,                r_cant_q,             0.0,  0.0, r_cant_rp,       r_cant_lp,       "smooth"),
            ],
        )

        # 9e-6. Low Port (Native idle_low) -> Upward Drive & Roll to -45 deg Canted Punch -> Full Canted Aim
        generate_muzzle_strike(
            z, parents, bone_order, prop_ref_anim,
            out_name="rifle_melee_cant_low_ready",
            base_aim_rel="rifle/idle_aim.khm",
            base_hit_rel="rifle/hit_in_face.khm",
            start_exact_anim_rel="rifle/idle_low.khm",
            end_exact_anim=cant_idle_anim,
            upright_head_wq=upright_head_wq,
            head_level_start=0.0,
            head_level_end=1.0,
            head_level_end_frame=6,
            keyframes=[
                (0,  r_low_p,                 r_low_q,              0.0,  0.0, r_low_rp,        r_low_lp,        "smooth"),
                (3,  (-0.125, 1.240, 0.220),  qt(-54.0, +7.0, -10.0), -4.0, -5.0, (-0.64, -0.70, -0.30), (0.30, -0.90, 0.22), "snap_out"),
                (5,  (-0.145, 1.400, 0.385),  qt(-12.0, +2.0, -35.0),  6.0,  3.0, r_cant_punch_rp, r_cant_punch_lp, "snap_in"),
                (7,  (-0.145, 1.485, 0.535),  qt(  0.0,  0.0, -45.0), 14.0,  8.0, r_cant_punch_rp, r_cant_punch_lp, "snap_in"),
                (9,  (-0.155, 1.488, 0.510),  qt( +0.5,  0.0, -45.0), 12.0,  6.0, r_cant_punch_rp, r_cant_punch_lp, "smooth"),
                (14, (-0.178, 1.494, 0.402),  qt( +0.8, +0.3, -45.0),  4.0,  2.0, r_cant_rp,       r_cant_lp,       "smooth"),
                (20, r_cant_p,                r_cant_q,             0.0,  0.0, r_cant_rp,       r_cant_lp,       "smooth"),
            ],
        )

if __name__ == "__main__":
    main()
