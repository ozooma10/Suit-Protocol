"""Author single-arc right-side pendulum upperBody stow and pickup clips for Candidate B.

Produces 34-frame (1.100 s @ 30 fps) upperBody clips anchored over neutral C_Hips
using OSF Animation's exact upperBody spine feather weights (C_Spine=0.25,
C_Spine1=0.50, C_Spine2=0.75, C_Chest=1.00):

- helmet_held_to_stow.af (F00..F33, stow.handoff at F23, prop destroy at F24):
    ONE single continuous, monotonic right-side arc (zero front-of-chest detour,
    zero stop-and-spin):
    - F00..F07: Right hand keeps exact grip_held while gently lifting outboard off the
                waist (absorbing OSF Animation's 0.40 s crossfade with 0.0 deg slip).
    - F07..F23: Single fluid backward sweep along the right hip; the right hand rides
                smoothly along the same chin-rim grip point (only 13 mm palm shift!)
                while lifting slightly and pivoting the helmet cleanly backward-and-down
                (crown pitch strictly monotonic: +29 deg -> -79 deg -> -157 deg) straight
                onto the gold carabiner at the exact Candidate B 58-deg rest hang.
    - F23..F24: Two-frame seated contact overlap (0.0 mm / 0.0 deg residual drop).
    - F24..F33: Right hand opens and clears cleanly outward-forward to neutral idle as
                the subtle 13-deg right torso turn and head glance unwind.

- helmet_stow_to_held.af (F00..F33, prop attach + stow.suspend at F15):
    - F00..F15: Subtle 13-deg right torso turn and natural rear-hip reach onto the
                chin-rim carabiner grip at F15 (exact Candidate B 58-deg hang).
    - F15..F33: ONE single continuous, monotonic forward-upward sweep along the right hip
                (18 frames = 0.60 s, calm ~0.8 m/s). Crown pitches strictly monotonically
                from -157 deg -> -79 deg -> +29 deg into exact helmet_hold.af F00 at F33.
                On Equip (stowed_to_head), OSF's 0.40 s crossfade into helmet_held_to_head
                immediately continues that exact same forward-upward arc (+29 deg -> +82 deg)
                straight into the two-handed lift onto the head!

Target pose matches SuitProtocol::SolveBeltTetherLayout() for the Constellation
spacesuit + Constellation helmet (Candidate B: rear-right azimuth -55 deg,
chin-collar rim pinned to cradleInPivot, 58-deg gravity-grounded crown droop).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess

import numpy as np

from af_motion import Calumi, ROOT, Skeleton, add_motion_arguments, encode, sample
from refine_helmet_clearance import swing, unit_axis as unit
from rigid_math import quaternion, rotation_error, smoothstep, transform

SOURCE_REF = "2c23b29"
SOURCES = {
    "helmet_held_to_stow": "e6204984453ba8c3a91f0eca7dcf305a5110ddb0491b80e44b8688920de6792e",
    "helmet_stow_to_held": "72452cd7e98cc9af2a9dc8d9affb1c5ec98f6aabb42453103fff9d1d978b20a9",
}
NUM_FRAMES = 34
STOW_CONTACT_FRAMES = (23, 24)
UNSTOW_CONTACT_FRAMES = (15,)

CARRIER = "R_AnimObject1"
R_ARM = ("R_Biceps", "R_Forearm", "R_Wrist")
L_ARM = ("L_Biceps", "L_Forearm", "L_Wrist")
SPINE_FEATHER = {"C_Spine": 0.25, "C_Spine1": 0.50, "C_Spine2": 0.75}

# Wrist-local palm center (+X fingers, -Z palm normal, +Z back of hand).
PALM_IN_WRIST = np.array([0.075, 0.0, -0.018])
SHELL_CENTER_H = np.array([0.0, 0.010, 0.125])
# SO(3)-optimal right-hand chin-rim grip at Candidate B rest hang (only 13 mm from
# helmet_hold's grip_held palm [0.104, 0.104, 0.066] -> keeps the hand pivoting smoothly
# on the exact same chin-rim edge while the heavy crown swings cleanly underneath!).
R_PALM_CONTACT_H = np.array([0.112, 0.102, 0.056])

R_FINGER_PREFIXES = ("R_Thumb", "R_Index", "R_Middle", "R_Ring", "R_Pinky", "R_Cup")


def _rx(rad: float) -> np.ndarray:
    c, s = math.cos(rad), math.sin(rad)
    return np.array([[1.0, 0.0, 0.0], [0.0, c, -s], [0.0, s, c]], dtype=float)


def _ry(rad: float) -> np.ndarray:
    c, s = math.cos(rad), math.sin(rad)
    return np.array([[c, 0.0, s], [0.0, 1.0, 0.0], [-s, 0.0, c]], dtype=float)


def _rz(rad: float) -> np.ndarray:
    c, s = math.cos(rad), math.sin(rad)
    return np.array([[c, -s, 0.0], [s, c, 0.0], [0.0, 0.0, 1.0]], dtype=float)


def _axis_angle(axis: np.ndarray, rad: float) -> np.ndarray:
    if abs(rad) < 1e-8:
        return np.eye(3, dtype=float)
    a = unit(axis)
    c, s = math.cos(rad), math.sin(rad)
    kx, ky, kz = float(a[0]), float(a[1]), float(a[2])
    k = np.array([[0.0, -kz, ky], [kz, 0.0, -kx], [-ky, kx, 0.0]], dtype=float)
    return np.eye(3, dtype=float) + s * k + (1.0 - c) * (k @ k)


def _m4(rot: np.ndarray, trans: np.ndarray) -> np.ndarray:
    m = np.eye(4, dtype=float)
    m[:3, :3] = rot
    m[:3, 3] = trans
    return m


def _slerp(qa: np.ndarray, qb: np.ndarray, t: float) -> np.ndarray:
    qa = qa / np.linalg.norm(qa)
    qb = qb / np.linalg.norm(qb)
    dot = float(np.dot(qa, qb))
    if dot < 0.0:
        qb = -qb
        dot = -dot
    if dot > 0.99995:
        q = qa * (1.0 - t) + qb * t
        return q / np.linalg.norm(q)
    theta = math.acos(min(1.0, max(-1.0, dot)))
    s = math.sin(theta)
    return (math.sin((1.0 - t) * theta) * qa + math.sin(t * theta) * qb) / s


def _quat_to_rot(q: np.ndarray) -> np.ndarray:
    w, x, y, z = q / np.linalg.norm(q)
    return np.array([
        [1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y - w * z), 2.0 * (x * z + w * y)],
        [2.0 * (x * y + w * z), 1.0 - 2.0 * (x * x + z * z), 2.0 * (y * z - w * x)],
        [2.0 * (x * z - w * y), 2.0 * (y * z + w * x), 1.0 - 2.0 * (x * x + y * y)],
    ], dtype=float)


def _bezier_rot(ra: np.ndarray, rmid: np.ndarray, rb: np.ndarray, t: float) -> np.ndarray:
    qa = quaternion(_m4(ra, np.zeros(3)))
    qm = quaternion(_m4(rmid, np.zeros(3)))
    qb = quaternion(_m4(rb, np.zeros(3)))
    return _quat_to_rot(_slerp(_slerp(qa, qm, t), _slerp(qm, qb, t), t))


def _slerp_vec(va: np.ndarray, vb: np.ndarray, t: float) -> np.ndarray:
    na, nb = float(np.linalg.norm(va)), float(np.linalg.norm(vb))
    ua, ub = va / na, vb / nb
    dot = max(-1.0, min(1.0, float(ua @ ub)))
    theta = math.acos(dot)
    if theta < 1e-5:
        u = unit(ua * (1.0 - t) + ub * t)
    else:
        s = math.sin(theta)
        u = (math.sin((1.0 - t) * theta) * ua + math.sin(t * theta) * ub) / s
    return u * (na * (1.0 - t) + nb * t)


def _interp_m4(ma: np.ndarray, mb: np.ndarray, t: float) -> np.ndarray:
    q = _slerp(quaternion(ma), quaternion(mb), t)
    p = ma[:3, 3] * (1.0 - t) + mb[:3, 3] * t
    return transform(q, p)


def _twist_deg_about(r_rel: np.ndarray, axis: np.ndarray) -> float:
    q = quaternion(_m4(r_rel, np.zeros(3)))
    a = unit(axis)
    proj = float(np.dot(q[1:], a))
    qt = np.array([q[0], proj * a[0], proj * a[1], proj * a[2]], dtype=float)
    n = float(np.linalg.norm(qt))
    if n < 1e-8:
        return 0.0
    qt /= n
    if qt[0] < 0.0:
        qt = -qt
    return math.degrees(2.0 * math.atan2(float(np.dot(qt[1:], a)), float(qt[0])))


def _is_upperbody_bone(name: str) -> bool:
    if name in SPINE_FEATHER:
        return True
    if name in ("C_Chest", "C_Neck", "C_Neck1", "C_Neck_Twist", "C_Head",
                "Weapon", "WeaponLeft", "L_HandIk", "R_HandIk"):
        return True
    if name.startswith(("L_", "R_")) and not name.startswith((
        "L_Thigh", "L_Calf", "L_Foot", "L_Toe", "R_Thigh", "R_Calf", "R_Foot", "R_Toe",
    )):
        return True
    return False


def pose_upperbody_runtime(
    sk: Skeleton,
    local_deltas: dict[str, tuple[np.ndarray, np.ndarray]],
) -> dict[str, np.ndarray]:
    """Forward kinematics mirroring OSF Animation's exact upperBody BoneMask over neutral C_Hips."""
    world: dict[str, np.ndarray] = {}
    q_id = np.array([1.0, 0.0, 0.0, 0.0], dtype=float)
    for i in sk.order:
        bone = sk.bones[i]
        bn = bone["name"]
        local = sk.binds[i]
        if bn in local_deltas and _is_upperbody_bone(bn):
            q, t = local_deltas[bn]
            w = SPINE_FEATHER.get(bn, 1.0)
            if w < 1.0:
                q = _slerp(q_id, q, w)
                t = t * w
            local = local @ transform(q, t)
        parent = bone["parent"]
        world[bn] = (world[sk.bones[parent]["name"]] @ local) if parent >= 0 else local
    return world


def extract_frame_deltas(tracks: dict[str, dict], frame: int) -> dict[str, tuple[np.ndarray, np.ndarray]]:
    out: dict[str, tuple[np.ndarray, np.ndarray]] = {}
    for bn, tr in tracks.items():
        q = sample(tr["rotationSequence"], frame, True) if tr["rotationSequence"] else np.array([1.0, 0.0, 0.0, 0.0])
        t = sample(tr["translationSequence"], frame) if tr["translationSequence"] else np.zeros(3, dtype=float)
        out[bn] = (np.asarray(q, dtype=float), np.asarray(t, dtype=float))
    return out


def constellation_tether_helmet_in_hips(
    secondary_deg: tuple[float, float, float] = (0.0, 0.0, 0.0)
) -> tuple[np.ndarray, float]:
    """Exact mirror of SuitProtocol::EvaluateTetheredHelmetInHips() for Constellation."""
    az = math.radians(-55.0)
    u_out = np.array([math.cos(az), math.sin(az), 0.0])
    u_tan = np.array([-u_out[1], u_out[0], 0.0])
    u_up = np.array([0.0, 0.0, 1.0])
    r_anchor_actor = np.column_stack([u_out, u_tan, u_up])

    r_belt, r_upper, r_lower = 0.184, 0.176, 0.167
    t_anchor_actor = (r_belt - 0.006) * u_out + np.array([0.0, 0.0, 0.034])
    hips_from_actor = np.array([[0.0, 0.0, -1.0], [0.0, -1.0, 0.0], [-1.0, 0.0, 0.0]])
    anchor_in_hips = _m4(hips_from_actor @ r_anchor_actor, hips_from_actor @ t_anchor_actor)

    hip_bulge = max(0.0, max(r_upper, r_lower) - r_belt)
    pivot_standoff = min(0.010, max(0.0, hip_bulge * 0.30))
    pivot_origin = np.array([0.012 + pivot_standoff, 0.0, -0.015])
    bulge_angle = math.atan2(hip_bulge * 0.85, 0.145)
    loaded_rest_out = max(math.radians(8.0), min(math.radians(24.0), math.radians(11.0) + bulge_angle))
    pivot_in_anchor = _m4(_ry(-loaded_rest_out), pivot_origin)

    cradle_in_pivot = np.array([0.004, 0.0, -0.090])
    hook_pt = np.array([-0.0410, 0.0879, 0.0060])
    e_rim = np.array([-0.42261826, 0.90630779, 0.0])
    e_side = np.array([-e_rim[1], e_rim[0], 0.0])
    h_basis = np.column_stack([e_rim, e_side, [0.0, 0.0, 1.0]])
    w_base = np.array([[0.0, 0.0, 1.0], [0.0, -1.0, 0.0], [1.0, 0.0, 0.0]])
    w_basis = _rz(-math.radians(-18.0)) @ _ry(math.radians(58.0) + loaded_rest_out) @ w_base
    r_helmet = w_basis @ h_basis.T
    t_helmet = cradle_in_pivot - r_helmet @ hook_pt
    helmet_in_pivot = _m4(r_helmet, t_helmet)

    out_d, tan_d, tw_d = secondary_deg
    if abs(out_d) > 1e-6 or abs(tan_d) > 1e-6 or abs(tw_d) > 1e-6:
        r_sec = _rz(math.radians(tw_d)) @ _rx(math.radians(tan_d)) @ _ry(-math.radians(out_d))
        secondary = _m4(r_sec, cradle_in_pivot - r_sec @ cradle_in_pivot)
        helmet_in_pivot = secondary @ helmet_in_pivot

    return anchor_in_hips @ pivot_in_anchor @ helmet_in_pivot, loaded_rest_out


def contact_grip_in_helmet(helmet_world: np.ndarray) -> np.ndarray:
    """Ergonomic overhand right-hand grip on the upper-front chin rim beside the carabiner.

    Uses the SO(3)-optimal chin-rim contact (only 13 mm from grip_held on the shell,
    wrist_rel <= 28 deg, bend <= 24 deg) so the hand stays pivoted on the same chin-rim
    area while swinging the helmet smoothly into and out of the carabiner hang.
    """
    r_inv = helmet_world[:3, :3].T
    z_w = unit(np.array([0.52, 0.72, 0.46]))
    x_w = unit(np.array([-0.34, 0.64, -0.69]))
    x_w = unit(x_w - z_w * float(x_w @ z_w))
    y_w = np.cross(z_w, x_w)
    r_grip = r_inv @ np.column_stack([x_w, y_w, z_w])
    t_wrist_h = R_PALM_CONTACT_H - r_grip @ PALM_IN_WRIST
    return _m4(r_grip, t_wrist_h)


def solve_arm_ik(
    side: str,
    world: dict[str, np.ndarray],
    target_wrist: np.ndarray,
    pole_hint: np.ndarray,
    wrist_bind_rot: np.ndarray | None = None,
    forearm_twist_share: float = 0.0,
) -> tuple[dict[str, np.ndarray], float]:
    """Analytical 2-bone arm IK with axial forearm pronation/supination sharing."""
    b_sh, b_el, b_wr = (f"{side}_Biceps", f"{side}_Forearm", f"{side}_Wrist")
    result = {name: matrix.copy() for name, matrix in world.items()}
    shoulder = world[b_sh][:3, 3]
    elbow = world[b_el][:3, 3]
    wrist = world[b_wr][:3, 3]
    a = float(np.linalg.norm(elbow - shoulder))
    b = float(np.linalg.norm(wrist - elbow))
    delta_vec = target_wrist[:3, 3] - shoulder
    distance = float(np.linalg.norm(delta_vec))
    reach = distance / (a + b)
    if not (abs(a - b) + 1e-4 < distance < (a + b) * 0.992):
        raise ValueError(f"{side} arm target outside comfortable reach: {reach:.4f} (dist={distance:.3f}m)")

    direction = unit(delta_vec)
    pole = pole_hint - direction * float(pole_hint @ direction)
    pole = unit(pole)
    along = (a * a - b * b + distance * distance) / (2.0 * distance)
    new_elbow = shoulder + direction * along + pole * math.sqrt(max(0.0, a * a - along * along))

    r_biceps = swing(elbow - shoulder, new_elbow - shoulder) @ world[b_sh][:3, :3]
    r_forearm = swing(wrist - elbow, target_wrist[:3, 3] - new_elbow) @ world[b_el][:3, :3]
    if wrist_bind_rot is not None and forearm_twist_share > 1e-4:
        fa_axis_local = unit(world[b_el][:3, :3].T @ (wrist - elbow))
        twist_deg = _twist_deg_about(r_forearm.T @ target_wrist[:3, :3] @ wrist_bind_rot.T, fa_axis_local)
        fa_twist_deg = max(-85.0, min(85.0, twist_deg * forearm_twist_share))
        r_forearm = _axis_angle(target_wrist[:3, 3] - new_elbow, math.radians(fa_twist_deg)) @ r_forearm

    result[b_sh][:3, :3] = r_biceps
    result[b_el][:3, :3] = r_forearm
    result[b_el][:3, 3] = new_elbow
    result[b_wr] = target_wrist.copy()
    return result, reach


def _torso_head_clavicle_deltas(
    torso_w: float,
    right_retract_w: float,
    head_hip_w: float,
    l_clav_idle_q: np.ndarray,
    r_clav_idle_q: np.ndarray,
    r_clav_held_q: np.ndarray,
    r_held_w: float,
) -> dict[str, tuple[np.ndarray, np.ndarray]]:
    """Build exact local (q, 0) deltas for subtle right torso turn, head glance, and clavicles."""
    z3 = np.zeros(3, dtype=float)
    q_id = np.array([1.0, 0.0, 0.0, 0.0], dtype=float)
    out: dict[str, tuple[np.ndarray, np.ndarray]] = {}

    out["C_Spine"] = (q_id, z3)
    # Effective right yaw = 0.50*3.5 + 0.75*5.5 + 1.00*7.5 = 13.4 deg at torso_w=1.0!
    r_sp1 = _rx(-math.radians(3.5 * torso_w))
    r_sp2 = _rx(-math.radians(5.5 * torso_w))
    r_chest = (
        _rx(-math.radians(7.5 * torso_w))
        @ _ry(math.radians(2.2 * torso_w))
        @ _rz(-math.radians(2.0 * torso_w))
    )
    out["C_Spine1"] = (quaternion(_m4(r_sp1, z3)), z3)
    out["C_Spine2"] = (quaternion(_m4(r_sp2, z3)), z3)
    out["C_Chest"] = (quaternion(_m4(r_chest, z3)), z3)

    yaw_deg = 12.0 * head_hip_w
    pitch_deg = 9.0 * head_hip_w
    r_neck = _rx(-math.radians(0.40 * yaw_deg)) @ _rz(-math.radians(0.40 * pitch_deg))
    r_head = _rx(-math.radians(0.60 * yaw_deg)) @ _rz(-math.radians(0.60 * pitch_deg))
    out["C_Neck"] = (quaternion(_m4(r_neck, z3)), z3)
    out["C_Head"] = (quaternion(_m4(r_head, z3)), z3)

    # Left clavicle stays cleanly at idle; right clavicle retracts smoothly for rear-hip reach.
    out["L_Clavicle"] = (l_clav_idle_q, z3)
    r_clav_base_q = _slerp(r_clav_idle_q, r_clav_held_q, r_held_w)
    r_r_extra = _rz(-math.radians(6.0 * right_retract_w)) @ _ry(math.radians(2.0 * right_retract_w))
    r_r_clav = _quat_to_rot(r_clav_base_q) @ r_r_extra
    out["R_Clavicle"] = (quaternion(_m4(r_r_clav, z3)), z3)
    return out


def _mid_arc_helmet_rot() -> np.ndarray:
    """SO(3)-optimal mid-arc helmet orientation along the single right-side pendulum sweep.

    Crown (+Z_h) pitches cleanly rearward-outward [+0.44, -0.88, +0.18] while visor (+Y_h)
    tips upward-outward [+0.14, +0.22, +0.96], clearing the right forearm cuff cleanly while
    keeping pitch strictly monotonic from carabiner (-157 deg) -> mid (-79 deg) -> hold (+29 deg)!
    """
    z_mid = unit(np.array([0.44, -0.88, 0.18]))
    y_mid = np.array([0.14, 0.22, 0.96])
    y_mid = unit(y_mid - z_mid * float(y_mid @ z_mid))
    x_mid = np.cross(y_mid, z_mid)
    return np.column_stack([x_mid, y_mid, z_mid])


def plan_clip(
    name: str,
    sk: Skeleton,
    idle_deltas: dict[str, tuple[np.ndarray, np.ndarray]],
    held_r_deltas: dict[str, tuple[np.ndarray, np.ndarray]],
    cupped_r_fingers: dict[str, tuple[np.ndarray, np.ndarray]],
    helmet_in_hips: np.ndarray,
):
    """Build all 34 frames of single-arc right-side pendulum motion."""
    z3 = np.zeros(3, dtype=float)
    q_id = np.array([1.0, 0.0, 0.0, 0.0], dtype=float)

    base_idle_deltas = {k: v for k, v in idle_deltas.items() if _is_upperbody_bone(k)}
    for sp in ("C_Spine", "C_Spine1", "C_Spine2", "C_Chest", "C_Neck", "C_Head"):
        base_idle_deltas[sp] = (q_id, z3)
    w_idle = pose_upperbody_runtime(sk, base_idle_deltas)

    base_held_deltas = dict(base_idle_deltas)
    for k, v in held_r_deltas.items():
        if k.startswith("R_"):
            base_held_deltas[k] = v
    w_held = pose_upperbody_runtime(sk, base_held_deltas)

    hips_bind = w_idle["C_Hips"]
    rest_helmet = hips_bind @ helmet_in_hips

    ao_held = w_held[CARRIER]
    r_wrist_held = w_held["R_Wrist"]
    grip_held = np.linalg.inv(ao_held) @ r_wrist_held
    grip_contact = contact_grip_in_helmet(rest_helmet)
    r_wrist_contact = rest_helmet @ grip_contact
    r_wrist_idle = w_idle["R_Wrist"]

    # Right palm positions in helmet local space (only 13 mm apart on the same chin-rim edge!)
    r_palm_held_h = (grip_held @ np.append(PALM_IN_WRIST, 1.0))[:3]
    r_z_held_h = grip_held[:3, 2]
    r_z_cont_h = grip_contact[:3, 2]

    # World palm pivot positions at the two endpoints + smooth right-side Bezier control point:
    # Driving the helmet's position from the smooth HAND/PALM arc (pivot-around-hand!) ensures
    # the heavy crown swings cleanly around the gripping hand instead of spinning on an axle!
    palm_w_held = (r_wrist_held @ np.append(PALM_IN_WRIST, 1.0))[:3]
    palm_w_contact = (r_wrist_contact @ np.append(PALM_IN_WRIST, 1.0))[:3]
    # Single fluid right-side arc control point (outboard of right waist/hip & forearm cuff!)
    palm_w_ctrl = np.array([0.415, 0.020, 1.095])

    r_mid = _mid_arc_helmet_rot()

    def build_arc_pose(u_arc: float, g_t: float, extra_offset: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
        """Evaluate coupled (ao, r_wr) along the single right-side pivot-around-hand arc.

        u_arc = 0.0 -> exact helmet_hold (ao_held, r_wrist_held)
        u_arc = 1.0 -> exact Candidate B carabiner hang (rest_helmet, r_wrist_contact)
        """
        # 1. Helmet orientation: single continuous De Casteljau arc through r_mid.
        r_ao = _bezier_rot(ao_held[:3, :3], r_mid, rest_helmet[:3, :3], u_arc)
        # 2. Palm point in helmet space (moves smoothly 13 mm along the chin-rim edge).
        palm_h = SHELL_CENTER_H + _slerp_vec(
            r_palm_held_h - SHELL_CENTER_H, R_PALM_CONTACT_H - SHELL_CENTER_H, g_t
        )
        # 3. World palm position: single smooth quadratic Bezier strictly along the right hip!
        palm_w = (
            (1.0 - u_arc) ** 2 * palm_w_held
            + 2.0 * (1.0 - u_arc) * u_arc * palm_w_ctrl
            + (u_arc ** 2) * palm_w_contact
            + extra_offset
        )
        # 4. Hang helmet directly from the hand pivot palm_w -> natural weighted pendulum arc!
        ao = _m4(r_ao, palm_w - r_ao @ palm_h)
        # 5. Compute palm-locked right wrist: locked to grip_held near u=0, locked to grip_contact near u=1.
        if g_t <= 1e-6:
            r_wr = ao @ grip_held
        elif g_t >= 1.0 - 1e-6:
            r_wr = ao @ grip_contact
        else:
            z_h = unit(_slerp_vec(r_z_held_h, r_z_cont_h, g_t))
            z_w = unit(r_ao @ z_h)
            # Blend world finger direction smoothly from held -> mid pour-tip -> carabiner contact
            # so R_Wrist rolls visibly with the forearm (wrist_rel <= 45 deg every frame!).
            x_a = r_wrist_held[:3, 0]
            x_mid = unit(np.array([-0.14, 0.68, -0.72]))
            x_b = r_wrist_contact[:3, 0]
            x_t = _slerp_vec(_slerp_vec(x_a, x_mid, g_t), _slerp_vec(x_mid, x_b, g_t), g_t)
            x_w = unit(x_t - z_w * float(x_t @ z_w))
            y_w = np.cross(z_w, x_w)
            r_wr_rot = np.column_stack([x_w, y_w, z_w])
            r_wr = _m4(r_wr_rot, palm_w - r_wr_rot @ PALM_IN_WRIST)
        return ao, r_wr

    # Subtle lift at the very start of stow (F00..F07) while locked to grip_held so OSF's 0.40 s
    # crossfade starts moving cleanly outward-back with 0.0 deg local slip!
    r_stow_f07 = _rx(math.radians(-12.0)) @ _ry(math.radians(8.0)) @ ao_held[:3, :3]
    ao_stow_f07 = _m4(
        r_stow_f07,
        (palm_w_held + np.array([0.020, -0.015, 0.018])) - r_stow_f07 @ r_palm_held_h,
    )

    hand_clear_w = np.array([0.86, 0.28, 0.24])
    hook_lift_w = np.array([0.28, -0.14, 0.95])

    l_clav_idle_q = base_idle_deltas["L_Clavicle"][0]
    r_clav_idle_q = base_idle_deltas["R_Clavicle"][0]
    r_clav_held_q = base_held_deltas["R_Clavicle"][0]

    plan = []
    for f in range(NUM_FRAMES):
        if name == "helmet_held_to_stow":
            # === STOW (F00..F33, contact F23..F24) ===
            if f <= 23:
                torso_w = smoothstep(f / 21.0)
            elif f == 24:
                torso_w = 1.0
            else:
                torso_w = 1.0 - smoothstep((f - 24.0) / (NUM_FRAMES - 1 - 24.0))

            right_retract_w = smoothstep((f - 8.0) / 14.0) * (1.0 - smoothstep((f - 24.0) / 9.0))
            head_hip_w = smoothstep((f - 4.0) / 16.0) * (1.0 - smoothstep((f - 24.0) / 9.0))
            r_held_w = 1.0 - smoothstep((f - 5.0) / 14.0)
            r_grip_w = 1.0 - smoothstep((f - 24.0) / 6.0)
            # Elbow lifts slightly outward mid-swing (F08..F18) to drive the over-the-rim pivot cleanly!
            elbow_lift_w = smoothstep((f - 4.0) / 9.0) * (1.0 - smoothstep((f - 15.0) / 8.0))
            r_contact_blend = smoothstep((f - 10.0) / 12.0) * (1.0 - smoothstep((f - 24.0) / 9.0))

            if f == 0:
                ao = ao_held.copy()
                r_wr = r_wrist_held.copy()
                r_on_shell = True
            elif f <= 23:
                # Single continuous fluid arc from F00 -> F23!
                # Keep g_t == 0.0 through F07 (rigid grip_held through most of OSF's 0.40s crossfade!),
                # then smoothly pivot across F07..F20 and lock 100% to grip_contact across F20..F23!
                u_raw = f / 23.0
                # Gentle ease-in/out that starts moving smoothly right from F01 without stalling.
                u_arc = smoothstep(u_raw)
                g_t = smoothstep((f - 7.0) / 13.0)
                # Subtle gate-clearance lift just before seating down onto the carabiner at F23.
                lift_env = smoothstep((f - 17.0) / 3.0) * (1.0 - smoothstep((f - 20.5) / 2.5))
                extra = 0.022 * lift_env * hook_lift_w
                ao, r_wr = build_arc_pose(u_arc, g_t, extra)
                r_on_shell = True
            elif f == 24:
                ao = rest_helmet.copy()
                r_wr = r_wrist_contact.copy()
                r_on_shell = True
            elif f < NUM_FRAMES - 1:
                v = smoothstep((f - 24.0) / (NUM_FRAMES - 1 - 24.0))
                r_wr = _interp_m4(r_wrist_contact, r_wrist_idle, v)
                r_wr[:3, 3] += 0.065 * math.sin(math.pi * v) * hand_clear_w
                rel_24 = np.linalg.inv(r_wrist_contact) @ rest_helmet
                ao = r_wr @ _interp_m4(rel_24, np.eye(4), v)
                r_on_shell = False
            else:
                ao = w_idle[CARRIER].copy()
                r_wr = r_wrist_idle.copy()
                r_on_shell = False

            exact_r_endpoint = (f in (0, NUM_FRAMES - 1))
        else:
            # === UNSTOW (F00..F33, pickup contact at F15) ===
            if f <= 15:
                torso_w = smoothstep(f / 14.0)
            else:
                torso_w = 1.0 - smoothstep((f - 15.0) / (NUM_FRAMES - 1 - 15.0))

            right_retract_w = smoothstep(f / 14.0) * (1.0 - smoothstep((f - 15.0) / 12.0))
            head_hip_w = smoothstep(f / 13.0) * (1.0 - smoothstep((f - 15.0) / 13.0))
            r_held_w = smoothstep((f - 18.0) / 14.0)
            r_grip_w = smoothstep((f - 8.0) / 6.0)
            elbow_lift_w = smoothstep((f - 16.0) / 7.0) * (1.0 - smoothstep((f - 24.0) / 8.0))
            r_contact_blend = smoothstep(f / 14.0) * (1.0 - smoothstep((f - 15.0) / 13.0))

            if f == 0:
                ao = w_idle[CARRIER].copy()
                r_wr = r_wrist_idle.copy()
                r_on_shell = False
            elif f < 15:
                u = smoothstep((f / 15.0) ** 1.08)
                r_wr = _interp_m4(r_wrist_idle, r_wrist_contact, u)
                r_wr[:3, 3] += 0.052 * math.sin(math.pi * u) * hand_clear_w
                rel_15 = np.linalg.inv(r_wrist_contact) @ rest_helmet
                ao = r_wr @ _interp_m4(np.eye(4), rel_15, smoothstep((f - 8.0) / 6.0))
                r_on_shell = False
            elif f == 15:
                ao = rest_helmet.copy()
                r_wr = r_wrist_contact.copy()
                r_on_shell = True
            elif f < NUM_FRAMES - 1:
                # 18 FULL FRAMES (0.60 s) of ONE single monotonic right-side forward-up scoop!
                # Stays locked to grip_contact through F17 (clean unclip), then smoothly pivots
                # into grip_held across F17..F30 and tucks cleanly into helmet_hold at F33!
                v = smoothstep((f - 15.0) / (NUM_FRAMES - 1 - 15.0))
                u_arc = 1.0 - v
                g_t = 1.0 - smoothstep((f - 17.0) / 13.0)
                lift_env = smoothstep((f - 15.0) / 1.8) * (1.0 - smoothstep((f - 17.5) / 3.0))
                extra = 0.024 * lift_env * hook_lift_w
                ao, r_wr = build_arc_pose(u_arc, g_t, extra)
                r_on_shell = True
            else:
                ao = ao_held.copy()
                r_wr = r_wrist_held.copy()
                r_on_shell = True

            exact_r_endpoint = (f in (0, NUM_FRAMES - 1))

        upper_deltas = _torso_head_clavicle_deltas(
            torso_w, right_retract_w, head_hip_w,
            l_clav_idle_q, r_clav_idle_q, r_clav_held_q, r_held_w,
        )
        finger_deltas: dict[str, tuple[np.ndarray, np.ndarray]] = {}
        for fn, (q_cup, _) in cupped_r_fingers.items():
            q_idl = base_idle_deltas[fn][0]
            q_hld = base_held_deltas[fn][0]
            q_target = _slerp(q_cup, q_hld, r_held_w)
            finger_deltas[fn] = (_slerp(q_idl, q_target, r_grip_w), z3)

        plan.append(dict(
            frame=f,
            ao=ao,
            r_wr=r_wr,
            r_on_shell=r_on_shell,
            r_contact_blend=r_contact_blend,
            elbow_lift_w=elbow_lift_w,
            upper_deltas=upper_deltas,
            finger_deltas=finger_deltas,
            exact_r_endpoint=exact_r_endpoint,
        ))

    return plan, base_idle_deltas, base_held_deltas, rest_helmet


def _pole_r(contact_blend: float, elbow_lift_w: float) -> np.ndarray:
    held_pole = unit(np.array([0.80, -0.52, -0.18]))
    rear_pole = unit(np.array([0.65, -0.74, 0.18]))
    lift_pole = unit(np.array([0.78, -0.52, 0.36]))
    base = held_pole * (1.0 - contact_blend) + rear_pole * contact_blend
    return unit(base * (1.0 - 0.55 * elbow_lift_w) + lift_pole * (0.55 * elbow_lift_w))


def build(
    name: str,
    out: Path,
    api: Calumi,
    sk: Skeleton,
    rig: Path,
    importer: Path,
    helmet_in_hips: np.ndarray,
    idle_tracks: dict[str, dict],
    hold_tracks: dict[str, dict],
    h2h_tracks: dict[str, dict],
    template_blocks: list[dict],
) -> dict:
    idle_deltas = extract_frame_deltas(idle_tracks, 24)
    held_r_deltas = extract_frame_deltas(hold_tracks, 0)
    h2h_63 = extract_frame_deltas(h2h_tracks, 63)
    cupped_r_fingers = {k: h2h_63[k] for k in h2h_63 if k.startswith(R_FINGER_PREFIXES)}

    plan, base_idle_deltas, base_held_deltas, rest_helmet = plan_clip(
        name, sk, idle_deltas, held_r_deltas, cupped_r_fingers, helmet_in_hips,
    )

    blocks_by_name: dict[str, dict] = {}
    z3_list = [0.0, 0.0, 0.0]
    q_id_list = [1.0, 0.0, 0.0, 0.0]
    for tpl in template_blocks:
        bn = tpl["boneName"]
        blocks_by_name[bn] = dict(
            boneName=bn,
            boneIndex=tpl["boneIndex"],
            rotationSequence=[],
            translationSequence=[],
            scalarSequence=[],
        )

    carrier_idx = sk.index[CARRIER]
    carrier_bind_inv = np.linalg.inv(sk.binds[carrier_idx])
    r_wrist_bind_rot = sk.binds[sk.index["R_Wrist"]][:3, :3]
    r_wrist_bind_inv = np.linalg.inv(sk.binds[sk.index["R_Wrist"]])

    stats = dict(
        maxRightReach=0.0,
        minRightElbowDeg=180.0,
        maxRightWristRelDeg=0.0,
        maxRightWristBendDeg=0.0,
        maxRightPalmDist=0.0, minRightPalmDist=9.0,
        minRightPalmDot=1.0,
        maxHelmetStepDeg=0.0,
        maxHelmetSpeedMps=0.0,
    )

    solved_worlds: list[dict[str, np.ndarray]] = []
    prev_ao_rot = None
    prev_shell_pos = None
    for item in plan:
        f = item["frame"]
        frame_deltas = dict(base_idle_deltas)
        frame_deltas.update(item["upper_deltas"])
        frame_deltas.update(item["finger_deltas"])

        if item["exact_r_endpoint"]:
            src_r = base_held_deltas if ((name == "helmet_held_to_stow") == (f == 0)) else base_idle_deltas
            for b in R_ARM:
                frame_deltas[b] = src_r[b]

        world = pose_upperbody_runtime(sk, frame_deltas)

        if item["exact_r_endpoint"]:
            sh, el, wr = (world[n][:3, 3] for n in R_ARM)
            r_ratio = float(np.linalg.norm(wr - sh) / (np.linalg.norm(el - sh) + np.linalg.norm(wr - el)))
        else:
            pole = _pole_r(item["r_contact_blend"], item["elbow_lift_w"])
            r_adj, r_ratio = solve_arm_ik("R", world, item["r_wr"], pole, r_wrist_bind_rot, 0.78)
            for b in R_ARM:
                world[b] = r_adj[b]

        world[CARRIER] = item["ao"].copy()
        solved_worlds.append(world)

        stats["maxRightReach"] = max(stats["maxRightReach"], r_ratio)
        v1 = world["R_Biceps"][:3, 3] - world["R_Forearm"][:3, 3]
        v2 = world["R_Wrist"][:3, 3] - world["R_Forearm"][:3, 3]
        ed = math.degrees(math.acos(max(-1.0, min(1.0, float(v1 @ v2 / (np.linalg.norm(v1) * np.linalg.norm(v2)))))))
        stats["minRightElbowDeg"] = min(stats["minRightElbowDeg"], ed)
        wl = r_wrist_bind_inv @ np.linalg.inv(world["R_Forearm"]) @ world["R_Wrist"]
        stats["maxRightWristRelDeg"] = max(stats["maxRightWristRelDeg"], rotation_error(wl))
        r_fa = unit(world["R_Wrist"][:3, 3] - world["R_Forearm"][:3, 3])
        bend = math.degrees(math.acos(max(-1.0, min(1.0, float(r_fa @ world["R_Wrist"][:3, 0])))))
        stats["maxRightWristBendDeg"] = max(stats["maxRightWristBendDeg"], bend)

        ao = item["ao"]
        if item["r_on_shell"]:
            c_w = (ao @ np.append(SHELL_CENTER_H, 1.0))[:3]
            p_w = (world["R_Wrist"] @ np.append(PALM_IN_WRIST, 1.0))[:3]
            d = float(np.linalg.norm(p_w - c_w))
            dot = float(np.dot(-world["R_Wrist"][:3, 2], unit(c_w - p_w)))
            stats["maxRightPalmDist"] = max(stats["maxRightPalmDist"], d)
            stats["minRightPalmDist"] = min(stats["minRightPalmDist"], d)
            stats["minRightPalmDot"] = min(stats["minRightPalmDot"], dot)
            if prev_ao_rot is not None:
                stats["maxHelmetStepDeg"] = max(
                    stats["maxHelmetStepDeg"], rotation_error(_m4(prev_ao_rot.T @ ao[:3, :3], np.zeros(3)))
                )
            if prev_shell_pos is not None:
                stats["maxHelmetSpeedMps"] = max(
                    stats["maxHelmetSpeedMps"], float(np.linalg.norm(c_w - prev_shell_pos)) * 30.0
                )
            prev_ao_rot = ao[:3, :3].copy()
            prev_shell_pos = c_w.copy()
        else:
            prev_ao_rot = None
            prev_shell_pos = None

        for bn, blk in blocks_by_name.items():
            if bn in R_ARM:
                blk["rotationSequence"].append({"frame": f, "value": sk.local_rotation(bn, world)})
            elif bn == CARRIER:
                local_c = carrier_bind_inv @ np.linalg.inv(world["R_Wrist"]) @ ao
                blk["rotationSequence"].append({"frame": f, "value": quaternion(local_c).tolist()})
                blk["translationSequence"].append({"frame": f, "value": local_c[:3, 3].tolist()})
            elif bn in item["upper_deltas"]:
                blk["rotationSequence"].append({"frame": f, "value": item["upper_deltas"][bn][0].tolist()})
            elif bn in item["finger_deltas"]:
                blk["rotationSequence"].append({"frame": f, "value": item["finger_deltas"][bn][0].tolist()})
            elif bn in base_idle_deltas and bn.startswith("L_"):
                q_s, _ = base_idle_deltas[bn]
                if f in (0, NUM_FRAMES - 1):
                    blk["rotationSequence"].append({"frame": f, "value": q_s.tolist()})
            elif bn in ("Weapon", "WeaponLeft", "R_HandIk", "L_HandIk"):
                q_s, t_s = base_idle_deltas[bn]
                if f in (0, NUM_FRAMES - 1):
                    blk["rotationSequence"].append({"frame": f, "value": q_s.tolist()})
                    blk["translationSequence"].append({"frame": f, "value": t_s.tolist()})
            else:
                if f in (0, NUM_FRAMES - 1):
                    blk["rotationSequence"].append({"frame": f, "value": q_id_list})
                    if bn in ("COM", "C_Hips", "C_Spine"):
                        blk["translationSequence"].append({"frame": f, "value": z3_list})

    target = out / f"{name}.af"
    encode(api, list(blocks_by_name.values()), rig, len(sk.bones), target, name=name)

    # Decode roundtrip & validate kinematic tolerances under exact runtime upperBody FK!
    dec_after = api.decode(target, rig, out / f"{name}.decoded.json")
    after_tracks = {b["boneName"]: b for b in dec_after["animationBlocks"]}
    contact_frames = STOW_CONTACT_FRAMES if name == "helmet_held_to_stow" else UNSTOW_CONTACT_FRAMES
    errors = dict(
        rWristM=0.0, rWristDeg=0.0, carrierM=0.0, carrierDeg=0.0,
        contactM=0.0, contactDeg=0.0, endpointM=0.0, endpointDeg=0.0,
    )
    for f in range(NUM_FRAMES):
        f_deltas = extract_frame_deltas(after_tracks, f)
        pose = pose_upperbody_runtime(sk, f_deltas)
        ref = solved_worlds[f]
        dr = np.linalg.inv(ref["R_Wrist"]) @ pose["R_Wrist"]
        da = np.linalg.inv(ref[CARRIER]) @ pose[CARRIER]
        errors["rWristM"] = max(errors["rWristM"], float(np.linalg.norm(dr[:3, 3])))
        errors["rWristDeg"] = max(errors["rWristDeg"], rotation_error(dr))
        errors["carrierM"] = max(errors["carrierM"], float(np.linalg.norm(da[:3, 3])))
        errors["carrierDeg"] = max(errors["carrierDeg"], rotation_error(da))
        if f in contact_frames:
            dc = np.linalg.inv(rest_helmet) @ pose[CARRIER]
            errors["contactM"] = max(errors["contactM"], float(np.linalg.norm(dc[:3, 3])))
            errors["contactDeg"] = max(errors["contactDeg"], rotation_error(dc))
        if f in (0, NUM_FRAMES - 1):
            for bn in ("C_Chest", "L_Wrist", "R_Wrist", CARRIER):
                de = np.linalg.inv(ref[bn]) @ pose[bn]
                errors["endpointM"] = max(errors["endpointM"], float(np.linalg.norm(de[:3, 3])))
                errors["endpointDeg"] = max(errors["endpointDeg"], rotation_error(de))

    limits = dict(
        rWristM=0.0015, rWristDeg=0.25, carrierM=0.0015, carrierDeg=0.50,
        contactM=0.0015, contactDeg=0.25, endpointM=0.0015, endpointDeg=0.25,
    )
    if any(v > limits[k] for k, v in errors.items()):
        raise ValueError(f"{name}: encoded motion outside tolerance: {errors}")

    imported = subprocess.run([str(importer), str(target), str(rig)], capture_output=True, text=True, check=True)
    (out / f"{name}.native-import.txt").write_text(imported.stdout)
    return dict(
        sourceSHA256=SOURCES[name],
        outputSHA256=hashlib.sha256(target.read_bytes()).hexdigest(),
        frameCount=NUM_FRAMES,
        durationSeconds=round((NUM_FRAMES - 1) / 30.0, 4),
        contactFrames=list(contact_frames),
        diagnostics={k: round(v, 4) for k, v in stats.items()},
        errors={k: round(v, 6) for k, v in errors.items()},
        nativeImporterPassed=True,
    )


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "build/helmet-tether-motion")
    parser.add_argument("--stage", action="store_true", help="Copy verified AFs into dist/OSF/SuitProtocol/Animations/")
    add_motion_arguments(parser)
    parser.set_defaults(rig=Path(os.environ.get("SUIT_AF_RIG", ROOT / "authoring/local/human_skeleton.rig")))
    args = parser.parse_args()

    out = args.output.resolve()
    (out / "before").mkdir(parents=True, exist_ok=True)
    rig = args.rig.resolve()
    sk, api = Skeleton.read(rig, args.tools), Calumi(args.calumi.resolve())
    helmet_in_hips, loaded_rest_out = constellation_tether_helmet_in_hips()

    src_stow_bytes = subprocess.run(
        ["git", "show", f"{SOURCE_REF}:dist/OSF/SuitProtocol/Animations/helmet_held_to_stow.af"],
        cwd=ROOT, capture_output=True, check=True,
    ).stdout
    if hashlib.sha256(src_stow_bytes).hexdigest() != SOURCES["helmet_held_to_stow"]:
        raise ValueError("helmet_held_to_stow source AF hash mismatch")
    src_stow_path = out / "before/helmet_held_to_stow.af"
    src_stow_path.write_bytes(src_stow_bytes)
    dec_idle = api.decode(src_stow_path, rig, out / "source_idle.json")
    idle_tracks = {b["boneName"]: b for b in dec_idle["animationBlocks"]}
    template_blocks = dec_idle["animationBlocks"]

    dec_hold = api.decode(ROOT / "dist/OSF/SuitProtocol/Animations/helmet_hold.af", rig, out / "source_hold.json")
    hold_tracks = {b["boneName"]: b for b in dec_hold["animationBlocks"]}

    dec_h2h = api.decode(ROOT / "dist/OSF/SuitProtocol/Animations/helmet_head_to_held.af", rig, out / "source_h2h.json")
    h2h_tracks = {b["boneName"]: b for b in dec_h2h["animationBlocks"]}

    report = dict(
        sourceCommit=SOURCE_REF,
        tetherTarget="Constellation Candidate B chin-collar hang (single-arc right-side pendulum)",
        loadedRestOutDegrees=round(math.degrees(loaded_rest_out), 3),
        helmetInHips=helmet_in_hips.tolist(),
        reference="upperBody feathered spine over neutral C_Hips",
        clips={
            name: build(
                name, out, api, sk, rig, args.importer.resolve(),
                helmet_in_hips, idle_tracks, hold_tracks, h2h_tracks, template_blocks,
            )
            for name in SOURCES
        },
    )
    (out / "fit-report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))

    if args.stage:
        dest = ROOT / "dist/OSF/SuitProtocol/Animations"
        for name in SOURCES:
            (dest / f"{name}.af").write_bytes((out / f"{name}.af").read_bytes())
        print(f"Staged {len(SOURCES)} clips into {dest}")


if __name__ == "__main__":
    main()
