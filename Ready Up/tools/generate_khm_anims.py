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
    yaw_deg > 0 turns muzzle LEFT (+X, across chest).
    roll_deg > 0 cants weapon top inboard/left.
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
                        target_pos, pitch_deg, yaw_deg, roll_deg, r_pole, l_pole):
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
        p_t = v_lerp(aim_prop_p0, tgt_prop_p, t)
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

    for f in range(walk_out["nframes"]):
        wpf, _ = compute_fk(walk_out["bones"], walk_out["tr"], f, parents, bone_order)
        delta_spine = v_sub(wpf["Bip001 Spine1"], spine0)
        # Keep weapon steady horizontally while gently following vertical walk bob
        bob = (delta_spine[0] * 0.35, delta_spine[1] * 0.75, delta_spine[2] * 0.35)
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

def main():
    parents, bone_order = load_bone_parents()
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(DATA_STORE_ZIP) as z:
        prop_ref_anim = read_khm(z, "rifle/idle_low.khm")
        # 1. Rifle High Ready (compact CQB high ready: stock tucked under armpit/chest,
        #    muzzle +44 deg UP, +22 deg inward -> compact wall-safe reach, natural wrists)
        generate_stance_set(
            z, parents, bone_order, prop_ref_anim,
            prefix="rifle_high_ready",
            base_aim_rel="rifle/idle_aim.khm",
            base_walk_rel="rifle/walk_front_low.khm",
            base_lower_rel="rifle/lower_weapon.khm",
            target_pos=(-0.070, 1.340, 0.240),
            pitch_deg=44.0,
            yaw_deg=22.0,
            roll_deg=8.0,
            r_pole=(-0.55, -0.78, -0.30),
            l_pole=(0.38, -0.88, 0.12),
        )
        # 2. Rifle High Port (tight sternum tuck, muzzle +64 deg steeply UP -> ultra-compact reach, natural wrists)
        generate_stance_set(
            z, parents, bone_order, prop_ref_anim,
            prefix="rifle_high_port",
            base_aim_rel="rifle/idle_aim.khm",
            base_walk_rel="rifle/walk_front_low.khm",
            base_lower_rel="rifle/lower_weapon.khm",
            target_pos=(-0.045, 1.285, 0.220),
            pitch_deg=64.0,
            yaw_deg=20.0,
            roll_deg=10.0,
            r_pole=(-0.50, -0.82, -0.28),
            l_pole=(0.45, -0.85, 0.12),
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

if __name__ == "__main__":
    main()
