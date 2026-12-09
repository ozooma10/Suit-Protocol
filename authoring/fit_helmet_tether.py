"""Author two-handed upperBody helmet stow and pickup clips for the Candidate B belt carabiner.

Produces 40-frame (1.333 s @ 30 fps) upperBody clips anchored over neutral C_Hips
using OSF Animation's exact upperBody spine feather weights (C_Spine=0.25,
C_Spine1=0.50, C_Spine2=0.75, C_Chest=1.00):

- helmet_held_to_stow.af (F00..F39, stow.handoff at F28, prop destroy at F29):
    F00..F09: Helmet shifts gently forward from helmet_hold while left hand rises
              to cup the left-front dome (R_AnimObject1 stays locked to grip_held
              through F09 so OSF's 0.40 s crossfade has zero right-hand slip).
    F09..F20: Two-handed controlled flip right in front of the right chest/waist:
              left hand actively turns the dome while right hand glides flush along
              the outer shell onto the upper chin-collar rim (grip_contact).
    F20..F28: Left hand releases cleanly back to left idle while torso turns gently
              right (~14.5 deg) and right hand clips the already crown-down helmet
              straight onto the carabiner at the exact Candidate B 58-deg rest hang.
    F28..F29: Two-frame seated contact overlap (0.0 deg / 0.0 mm residual drop).
    F29..F39: Right hand clears outward-forward to neutral idle; torso & head return.

- helmet_stow_to_held.af (F00..F39, prop attach + stow.suspend at F15):
    F00..F15: Torso turns gently right (~14.5 deg), right hand reaches back around
              the hip and lands cleanly on the upper chin-collar rim (grip_contact).
    F15..F21: Right hand unclips upward-outward off the carabiner gate and swings
              the crown-down helmet forward as left hand rises to catch the dome.
    F21..F31: Two-handed flip upright right in front of the right chest while right
              hand transitions flush into grip_held and torso unwinds to neutral.
    F31..F39: Left hand drops smoothly back to idle while right hand tucks the
              upright helmet into exact helmet_hold.af F00 at F39.

Target pose matches SuitProtocol::SolveBeltTetherLayout() for the Constellation
spacesuit + Constellation helmet (Candidate B: rear-right azimuth -55 deg,
chin-collar rim pinned to cradleInPivot, 58-deg gravity-grounded crown droop).
"""
from __future__ import annotations

import argparse
import copy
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
NUM_FRAMES = 40
STOW_CONTACT_FRAMES = (28, 29)
UNSTOW_CONTACT_FRAMES = (15,)

CARRIER = "R_AnimObject1"
R_ARM = ("R_Biceps", "R_Forearm", "R_Wrist")
L_ARM = ("L_Biceps", "L_Forearm", "L_Wrist")
SPINE_FEATHER = {"C_Spine": 0.25, "C_Spine1": 0.50, "C_Spine2": 0.75}

# Wrist-local palm centers (both L_Wrist and R_Wrist have +X fingers, -Z palm normal).
PALM_IN_WRIST = np.array([0.075, 0.0, -0.018])
SHELL_CENTER_H = np.array([0.0, 0.010, 0.125])
# Right hand overhand rim grip right beside the carabiner hook point (accounts for ~1.4 cm EVA glove padding).
R_PALM_CONTACT_H = np.array([0.024, 0.150, 0.055])
# Left hand palm points on the Constellation helmet shell (used as reference constants).
L_PALM_START_H = SHELL_CENTER_H + unit(np.array([-0.74, 0.62, 0.22])) * 0.162
L_PALM_END_H = SHELL_CENTER_H + unit(np.array([-0.70, 0.64, -0.24])) * 0.162

L_FINGER_PREFIXES = ("L_Thumb", "L_Index", "L_Middle", "L_Ring", "L_Pinky", "L_Cup")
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
    """Forward kinematics mirroring OSF Animation's exact upperBody BoneMask over neutral C_Hips.

    C_Hips/legs stay at bind pose; C_Spine/1/2 blend 0.25/0.50/0.75 from bind toward authored;
    C_Chest, neck/head, clavicles, arms, hands, fingers, and R_AnimObject1 take weight 1.0.
    """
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
    """Ergonomic overhand right-hand grip on the upper visor/chin rim beside the carabiner.

    Projects the natural inward-forward-down forearm direction onto the shell tangent plane
    so R_Wrist bend stays <= 35 deg at both flip_end (F20/F21) and carabiner contact (F28/F15).
    """
    r_inv = helmet_world[:3, :3].T
    z_w = unit(np.array([0.84, 0.34, 0.42]))
    x_w = unit(np.array([-0.22, 0.62, -0.75]))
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
    """Analytical 2-bone arm IK for L or R with optional axial forearm pronation sharing."""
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


def _shell_pose_from_center(rot: np.ndarray, shell_center_w: np.ndarray) -> np.ndarray:
    return _m4(rot, shell_center_w - rot @ SHELL_CENTER_H)


def _torso_head_clavicle_deltas(
    torso_w: float,
    left_protract_w: float,
    right_retract_w: float,
    head_flip_w: float,
    head_hip_w: float,
    l_clav_idle_q: np.ndarray,
    r_clav_idle_q: np.ndarray,
    r_clav_held_q: np.ndarray,
    r_held_w: float,
) -> dict[str, tuple[np.ndarray, np.ndarray]]:
    """Build exact local (q, 0) deltas for spine, chest, neck, head, and clavicles.

    In Starfield's human rig:
    - C_Spine*/C_Chest/C_Neck/C_Head: local +X = world +Z (up), +Y = forward, +Z = left.
      So _rx(-rad) = right yaw, _ry(+rad) = right roll, _rz(-rad) = pitch down/forward.
    - L_Clavicle: local +Z = up, so _rz(-rad) swings left shoulder forward (protraction).
    - R_Clavicle: local +Z = up, so _rz(-rad) swings right shoulder backward (retraction).
    """
    z3 = np.zeros(3, dtype=float)
    q_id = np.array([1.0, 0.0, 0.0, 0.0], dtype=float)
    out: dict[str, tuple[np.ndarray, np.ndarray]] = {}

    # C_Spine stays identity so lower-back feathering stays 100% locked to live locomotion.
    out["C_Spine"] = (q_id, z3)
    # Effective right yaw = 0.50*4.0 + 0.75*6.0 + 1.00*8.0 = 14.5 deg at torso_w=1.0!
    r_sp1 = _rx(-math.radians(4.0 * torso_w))
    r_sp2 = _rx(-math.radians(6.0 * torso_w))
    r_chest = (
        _rx(-math.radians(8.0 * torso_w))
        @ _ry(math.radians(2.5 * torso_w))
        @ _rz(-math.radians(2.5 * torso_w + 1.5 * left_protract_w))
    )
    out["C_Spine1"] = (quaternion(_m4(r_sp1, z3)), z3)
    out["C_Spine2"] = (quaternion(_m4(r_sp2, z3)), z3)
    out["C_Chest"] = (quaternion(_m4(r_chest, z3)), z3)

    # Subtle natural head glance: watching hands flip in front, then glancing down-right at hip.
    yaw_deg = 5.0 * head_flip_w + 13.0 * head_hip_w
    pitch_deg = 8.0 * head_flip_w + 11.0 * head_hip_w
    r_neck = _rx(-math.radians(0.40 * yaw_deg)) @ _rz(-math.radians(0.40 * pitch_deg))
    r_head = _rx(-math.radians(0.60 * yaw_deg)) @ _rz(-math.radians(0.60 * pitch_deg))
    out["C_Neck"] = (quaternion(_m4(r_neck, z3)), z3)
    out["C_Head"] = (quaternion(_m4(r_head, z3)), z3)

    # Clavicle protraction/retraction composed cleanly over exact endpoint clavicles.
    r_l_extra = _rz(-math.radians(8.5 * left_protract_w)) @ _ry(math.radians(3.0 * left_protract_w))
    r_l_clav = _quat_to_rot(l_clav_idle_q) @ r_l_extra
    out["L_Clavicle"] = (quaternion(_m4(r_l_clav, z3)), z3)

    r_clav_base_q = _slerp(r_clav_idle_q, r_clav_held_q, r_held_w)
    r_r_extra = _rz(-math.radians(6.5 * right_retract_w)) @ _ry(math.radians(2.5 * right_retract_w))
    r_r_clav = _quat_to_rot(r_clav_base_q) @ r_r_extra
    out["R_Clavicle"] = (quaternion(_m4(r_r_clav, z3)), z3)
    return out


def _plan_key_orientations(ao_held: np.ndarray, rest_helmet: np.ndarray) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Build the three smooth helmet key orientations bridging held -> two-handed flip -> Candidate B rest.

    - flip_start: upright crown-up in front of right-center chest.
    - flip_mid:   halfway through a controlled forward-outward pitch/roll flip (crown
                  pointing forward-right, visor outward-right-up, right cheek facing right hand).
    - flip_end:   crown-down right in front of the right waist, yawed +32 deg forward from
                  Candidate B rest_helmet so the visor & chin-collar rim stay facing OUTWARD-RIGHT
                  (never turning back into the torso!). From here the left hand releases and the
                  right hand sweeps back a smooth -32 deg around the hip straight onto the carabiner
                  with 0.0 deg local hand slip and <= 35 deg wrist bend!
    """
    r_flip_start = _rx(math.radians(10.0)) @ ao_held[:3, :3]
    r_flip_end = _rz(math.radians(32.0)) @ rest_helmet[:3, :3]
    # Controlled mid-flip orientation: crown sweeps forward-outward (+X,+Y) rather than inward toward chest!
    z_mid = unit(np.array([0.52, 0.84, 0.14]))
    y_mid = np.array([0.78, -0.42, 0.46])
    y_mid = unit(y_mid - z_mid * float(y_mid @ z_mid))
    x_mid = np.cross(y_mid, z_mid)
    r_flip_mid = np.column_stack([x_mid, y_mid, z_mid])
    return r_flip_start, r_flip_mid, r_flip_end


def plan_clip(
    name: str,
    sk: Skeleton,
    idle_deltas: dict[str, tuple[np.ndarray, np.ndarray]],
    held_r_deltas: dict[str, tuple[np.ndarray, np.ndarray]],
    cupped_l_fingers: dict[str, tuple[np.ndarray, np.ndarray]],
    cupped_r_fingers: dict[str, tuple[np.ndarray, np.ndarray]],
    helmet_in_hips: np.ndarray,
):
    """Build all 40 frames of upperBody pose targets (spine, clavicles, head, L/R arms, helmet, fingers)."""
    z3 = np.zeros(3, dtype=float)
    q_id = np.array([1.0, 0.0, 0.0, 0.0], dtype=float)

    # Neutral spine + idle left arm + held right arm -> exact F00 stow / F39 unstow held pose!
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
    l_wrist_idle = w_idle["L_Wrist"]

    r_flip_start, r_flip_mid, r_flip_end = _plan_key_orientations(ao_held, rest_helmet)
    # Key helmet poses in bind-Hips world: clear of Constellation chest pack & belt pouches
    # by >= 3 cm while keeping both L & R arm reaches comfortable and wrists ergonomic.
    ao_flip_start = _shell_pose_from_center(r_flip_start, np.array([0.105, 0.275, 1.190]))
    ao_flip_mid = _shell_pose_from_center(r_flip_mid, np.array([0.135, 0.285, 1.180]))
    ao_flip_end = _shell_pose_from_center(r_flip_end, np.array([0.185, 0.245, 1.085]))

    # Right palm shell trajectory for gliding smoothly along the RIGHT outer shell
    # from grip_held -> right cheek midpoint -> grip_contact during the two-handed flip.
    # Uses 0.166 m midpoint radius to account for Constellation EVA glove padding thickness.
    r_palm_held_h = (grip_held @ np.append(PALM_IN_WRIST, 1.0))[:3]
    r_palm_mid_h = SHELL_CENTER_H + unit(np.array([0.82, 0.52, -0.22])) * 0.166
    r_z_held_h = grip_held[:3, 2]
    r_z_mid_h = unit(r_palm_mid_h - SHELL_CENTER_H)
    r_z_cont_h = grip_contact[:3, 2]

    def right_palm_on_shell(ao: np.ndarray, g_t: float) -> np.ndarray:
        """Keep right palm glued flush to the helmet sphere while sliding grip_held -> grip_contact."""
        if g_t <= 1e-6:
            return ao @ grip_held
        if g_t >= 1.0 - 1e-6:
            return ao @ grip_contact
        # Quadratic Bezier along the spherical shell via right-cheek waypoint (never stretches over front visor).
        v0 = r_palm_held_h - SHELL_CENTER_H
        v1 = r_palm_mid_h - SHELL_CENTER_H
        v2 = R_PALM_CONTACT_H - SHELL_CENTER_H
        palm_h = SHELL_CENTER_H + _slerp_vec(_slerp_vec(v0, v1, g_t), _slerp_vec(v1, v2, g_t), g_t)
        z_h = unit(_slerp_vec(_slerp_vec(r_z_held_h, r_z_mid_h, g_t), _slerp_vec(r_z_mid_h, r_z_cont_h, g_t), g_t))
        z_w = unit(ao[:3, :3] @ z_h)
        # Keep world finger direction flowing smoothly from flip_start's held fingers through
        # inward-forward-down midpoint into grip_contact (never spinning outward mid-slide!).
        x_a = (ao_flip_start @ grip_held)[:3, 0]
        x_mid_w = unit(np.array([-0.55, 0.72, -0.42]))
        x_b = (ao @ grip_contact)[:3, 0]
        x_t = _slerp_vec(_slerp_vec(x_a, x_mid_w, g_t), _slerp_vec(x_mid_w, x_b, g_t), g_t)
        x_w = unit(x_t - z_w * float(x_t @ z_w))
        y_w = np.cross(z_w, x_w)
        r_wr = np.column_stack([x_w, y_w, z_w])
        palm_w = (ao @ np.append(palm_h, 1.0))[:3]
        return _m4(r_wr, palm_w - r_wr @ PALM_IN_WRIST)

    def left_palm_on_shell(ao: np.ndarray, flip_u: float) -> np.ndarray:
        """Place left palm flush on the left-front hemisphere of the helmet during the flip.

        Uses L_Wrist conventions: +X = fingers wrapping along the shell tangent in natural
        continuation of the left forearm, -Z = palm normal pointing inward toward SHELL_CENTER_H.
        """
        # Keep the left palm cleanly on the front-left surface of the helmet (zero torso graze!).
        n_start_w = unit(np.array([-0.74, 0.60, 0.22]))
        n_end_w = unit(np.array([-0.70, 0.62, -0.24]))
        z_w = unit(_slerp_vec(n_start_w, n_end_w, flip_u))
        # Place palm at 0.163 m radius from SHELL_CENTER_H so the padded EVA glove sits flush outside the shell.
        c_w = (ao @ np.append(SHELL_CENTER_H, 1.0))[:3]
        palm_w = c_w + z_w * 0.163
        # Fingers flow naturally along the left forearm direction (right-forward-slightly-down).
        x_start_w = unit(np.array([0.58, 0.79, -0.18]))
        x_end_w = unit(np.array([0.62, 0.74, -0.24]))
        x_t = _slerp_vec(x_start_w, x_end_w, flip_u)
        x_w = unit(x_t - z_w * float(x_t @ z_w))
        y_w = np.cross(z_w, x_w)
        r_wr = np.column_stack([x_w, y_w, z_w])
        return _m4(r_wr, palm_w - r_wr @ PALM_IN_WRIST)

    # Precompute exact left-hand wrist pose at flip start & flip end for smooth approach/release.
    l_wrist_flip_start = left_palm_on_shell(ao_flip_start, 0.0)
    l_wrist_flip_end = left_palm_on_shell(ao_flip_end, 1.0)

    hip_clear_w = np.array([0.85, -0.15, 0.06])
    hand_clear_w = np.array([0.88, 0.25, 0.28])
    hook_lift_w = np.array([0.28, -0.14, 0.95])
    l_clear_w = np.array([-0.55, 0.72, 0.42])

    l_clav_idle_q = base_idle_deltas["L_Clavicle"][0]
    r_clav_idle_q = base_idle_deltas["R_Clavicle"][0]
    r_clav_held_q = base_held_deltas["R_Clavicle"][0]

    plan = []
    for f in range(NUM_FRAMES):
        if name == "helmet_held_to_stow":
            # === STOW (F00..F39, contact F28..F29) ===
            # Envelope curves
            if f <= 9:
                torso_w = 0.25 * smoothstep(f / 9.0)
            elif f <= 28:
                torso_w = 0.25 + 0.75 * smoothstep((f - 9.0) / 17.0)
            elif f == 29:
                torso_w = 1.0
            else:
                torso_w = 1.0 - smoothstep((f - 29.0) / 10.0)

            left_protract_w = smoothstep(f / 9.0) * (1.0 - smoothstep((f - 19.0) / 11.0))
            right_retract_w = smoothstep((f - 17.0) / 10.0) * (1.0 - smoothstep((f - 29.0) / 9.0))
            head_flip_w = smoothstep(f / 8.0) * (1.0 - smoothstep((f - 19.0) / 8.0))
            head_hip_w = smoothstep((f - 16.0) / 10.0) * (1.0 - smoothstep((f - 29.0) / 10.0))
            r_held_w = 1.0 - smoothstep((f - 6.0) / 12.0)

            l_cup_w = smoothstep((f - 3.0) / 6.0) * (1.0 - smoothstep((f - 19.0) / 7.0))
            r_grip_w = 1.0 - smoothstep((f - 29.0) / 6.0)
            r_contact_blend = smoothstep((f - 18.0) / 9.0) * (1.0 - smoothstep((f - 29.0) / 9.0))
            l_active_w = smoothstep(f / 8.0) * (1.0 - smoothstep((f - 20.0) / 11.0))

            # Helmet & right wrist trajectory
            if f == 0:
                ao = ao_held.copy()
                r_wr = r_wrist_held.copy()
                r_on_shell = True
            elif f <= 9:
                # Right hand stays 100% LOCKED to grip_held (0.0 deg slip through OSF 0.40s crossfade!).
                u = smoothstep(f / 9.0)
                ao = _interp_m4(ao_held, ao_flip_start, u)
                r_wr = ao @ grip_held
                r_on_shell = True
            elif f <= 20:
                # Two-handed flip: helmet rotates smoothly through flip_mid -> flip_end!
                u = smoothstep((f - 9.0) / 11.0)
                r_ao = _bezier_rot(r_flip_start, r_flip_mid, r_flip_end, u)
                # Quadratic Bezier on shell center so it arcs smoothly around right chest without dipping in.
                c0 = (ao_flip_start @ np.append(SHELL_CENTER_H, 1.0))[:3]
                c1 = (ao_flip_mid @ np.append(SHELL_CENTER_H, 1.0))[:3]
                c2 = (ao_flip_end @ np.append(SHELL_CENTER_H, 1.0))[:3]
                c_w = (1.0 - u) ** 2 * c0 + 2.0 * (1.0 - u) * u * c1 + u ** 2 * c2
                ao = _shell_pose_from_center(r_ao, c_w)
                # Right hand glides smoothly around the outer rim from grip_held -> grip_contact across F09..F18!
                g_t = smoothstep((f - 9.0) / 9.0)
                r_wr = right_palm_on_shell(ao, g_t)
                r_on_shell = True
            elif f <= 28:
                # Right hand locked 100% to grip_contact -> sweeps outboard around hip and clips onto carabiner!
                u = smoothstep((f - 20.0) / 8.0)
                ao = _interp_m4(ao_flip_end, rest_helmet, u)
                ao[:3, 3] += 0.140 * math.sin(math.pi * u) * hip_clear_w
                lift_env = smoothstep((f - 22.0) / 3.0) * (1.0 - smoothstep((f - 25.5) / 2.5))
                ao[:3, 3] += 0.024 * lift_env * hook_lift_w
                r_wr = ao @ grip_contact
                r_on_shell = True
            elif f == 29:
                # Rock-solid 2-frame overlap (F28..F29) at exact Candidate B rest hang!
                ao = rest_helmet.copy()
                r_wr = r_wrist_contact.copy()
                r_on_shell = True
            elif f < NUM_FRAMES - 1:
                t_rel = (f - 29.0) / (NUM_FRAMES - 1 - 29.0)
                v = smoothstep(t_rel)
                r_wr = _interp_m4(r_wrist_contact, r_wrist_idle, v)
                r_wr[:3, 3] += 0.068 * math.sin(math.pi * v) * hand_clear_w
                rel_29 = np.linalg.inv(r_wrist_contact) @ rest_helmet
                ao = r_wr @ _interp_m4(rel_29, np.eye(4), v)
                r_on_shell = False
            else:
                ao = w_idle[CARRIER].copy()
                r_wr = r_wrist_idle.copy()
                r_on_shell = False

            # Left wrist trajectory
            if f == 0:
                l_wr = l_wrist_idle.copy()
                l_on_shell = False
            elif f < 9:
                u = smoothstep(f / 9.0)
                l_wr = _interp_m4(l_wrist_idle, l_wrist_flip_start, u)
                l_wr[:3, 3] += 0.055 * math.sin(math.pi * u) * l_clear_w
                l_on_shell = False
            elif f <= 20:
                # Left palm glued flush to left-front dome across the ENTIRE two-handed flip!
                u = smoothstep((f - 9.0) / 11.0)
                l_wr = left_palm_on_shell(ao, u)
                l_on_shell = True
            elif f <= 32:
                v = smoothstep((f - 20.0) / 12.0)
                l_wr = _interp_m4(l_wrist_flip_end, l_wrist_idle, v)
                l_wr[:3, 3] += 0.055 * math.sin(math.pi * v) * l_clear_w
                l_on_shell = False
            else:
                l_wr = l_wrist_idle.copy()
                l_on_shell = False

            exact_r_endpoint = (f in (0, NUM_FRAMES - 1))
            exact_l_endpoint = (f == 0 or f >= 32)
        else:
            # === UNSTOW (F00..F39, pickup contact at F15) ===
            if f <= 15:
                torso_w = smoothstep(f / 14.0)
            elif f <= 21:
                torso_w = 1.0 - 0.60 * smoothstep((f - 15.0) / 6.0)
            elif f <= 33:
                torso_w = 0.40 * (1.0 - smoothstep((f - 21.0) / 12.0))
            else:
                torso_w = 0.0

            left_protract_w = smoothstep((f - 12.0) / 9.0) * (1.0 - smoothstep((f - 30.0) / 9.0))
            right_retract_w = smoothstep(f / 14.0) * (1.0 - smoothstep((f - 15.0) / 7.0))
            head_hip_w = smoothstep(f / 12.0) * (1.0 - smoothstep((f - 15.0) / 7.0))
            head_flip_w = smoothstep((f - 17.0) / 6.0) * (1.0 - smoothstep((f - 30.0) / 8.0))
            r_held_w = smoothstep((f - 26.0) / 12.0)

            l_cup_w = smoothstep((f - 15.0) / 6.0) * (1.0 - smoothstep((f - 30.0) / 7.0))
            r_grip_w = smoothstep((f - 8.0) / 6.0)
            r_contact_blend = smoothstep(f / 14.0) * (1.0 - smoothstep((f - 15.0) / 8.0))
            l_active_w = smoothstep((f - 12.0) / 8.0) * (1.0 - smoothstep((f - 31.0) / 8.0))

            # Helmet & right wrist trajectory
            if f == 0:
                ao = w_idle[CARRIER].copy()
                r_wr = r_wrist_idle.copy()
                r_on_shell = False
            elif f < 15:
                u = smoothstep((f / 15.0) ** 1.10)
                r_wr = _interp_m4(r_wrist_idle, r_wrist_contact, u)
                r_wr[:3, 3] += 0.050 * math.sin(math.pi * u) * hand_clear_w
                rel_15 = np.linalg.inv(r_wrist_contact) @ rest_helmet
                ao = r_wr @ _interp_m4(np.eye(4), rel_15, smoothstep((f - 8.0) / 6.0))
                r_on_shell = False
            elif f == 15:
                ao = rest_helmet.copy()
                r_wr = r_wrist_contact.copy()
                r_on_shell = True
            elif f <= 21:
                # Unclip cleanly off carabiner gate and swing crown-down helmet outboard-forward to meet left hand!
                u = smoothstep((f - 15.0) / 6.0)
                ao = _interp_m4(rest_helmet, ao_flip_end, u)
                ao[:3, 3] += 0.140 * math.sin(math.pi * u) * hip_clear_w
                lift_env = smoothstep((f - 15.0) / 1.8) * (1.0 - smoothstep((f - 17.5) / 3.0))
                ao[:3, 3] += 0.024 * lift_env * hook_lift_w
                r_wr = ao @ grip_contact
                r_on_shell = True
            elif f <= 31:
                # Two-handed flip upright: flip_end -> flip_mid -> flip_start!
                u = smoothstep((f - 21.0) / 10.0)
                r_ao = _bezier_rot(r_flip_end, r_flip_mid, r_flip_start, u)
                c0 = (ao_flip_end @ np.append(SHELL_CENTER_H, 1.0))[:3]
                c1 = (ao_flip_mid @ np.append(SHELL_CENTER_H, 1.0))[:3]
                c2 = (ao_flip_start @ np.append(SHELL_CENTER_H, 1.0))[:3]
                c_w = (1.0 - u) ** 2 * c0 + 2.0 * (1.0 - u) * u * c1 + u ** 2 * c2
                ao = _shell_pose_from_center(r_ao, c_w)
                # Right hand slides cleanly along the right shell from grip_contact -> grip_held!
                g_t = 1.0 - smoothstep((f - 21.0) / 10.0)
                r_wr = right_palm_on_shell(ao, g_t)
                r_on_shell = True
            elif f < NUM_FRAMES - 1:
                # Right hand locked 100% to grip_held -> settles cleanly into exact helmet_hold.af F00!
                u = smoothstep((f - 31.0) / (NUM_FRAMES - 1 - 31.0))
                ao = _interp_m4(ao_flip_start, ao_held, u)
                r_wr = ao @ grip_held
                r_on_shell = True
            else:
                ao = ao_held.copy()
                r_wr = r_wrist_held.copy()
                r_on_shell = True

            # Left wrist trajectory
            if f <= 12:
                l_wr = l_wrist_idle.copy()
                l_on_shell = False
            elif f < 21:
                u = smoothstep((f - 12.0) / 9.0)
                l_wr = _interp_m4(l_wrist_idle, l_wrist_flip_end, u)
                l_wr[:3, 3] += 0.055 * math.sin(math.pi * u) * l_clear_w
                l_on_shell = False
            elif f <= 31:
                u = smoothstep((f - 21.0) / 10.0)
                l_wr = left_palm_on_shell(ao, 1.0 - u)
                l_on_shell = True
            elif f < NUM_FRAMES - 1:
                v = smoothstep((f - 31.0) / (NUM_FRAMES - 1 - 31.0))
                l_wr = _interp_m4(l_wrist_flip_start, l_wrist_idle, v)
                l_wr[:3, 3] += 0.055 * math.sin(math.pi * v) * l_clear_w
                l_on_shell = False
            else:
                l_wr = l_wrist_idle.copy()
                l_on_shell = False

            exact_r_endpoint = (f in (0, NUM_FRAMES - 1))
            exact_l_endpoint = (f <= 12 or f == NUM_FRAMES - 1)

        # Build torso/head/clavicle frame deltas for this frame
        upper_deltas = _torso_head_clavicle_deltas(
            torso_w, left_protract_w, right_retract_w, head_flip_w, head_hip_w,
            l_clav_idle_q, r_clav_idle_q, r_clav_held_q, r_held_w,
        )
        # Blend fingers smoothly
        finger_deltas: dict[str, tuple[np.ndarray, np.ndarray]] = {}
        for fn, (q_cup, _) in cupped_l_fingers.items():
            q_idl = base_idle_deltas[fn][0]
            finger_deltas[fn] = (_slerp(q_idl, q_cup, l_cup_w), z3)
        for fn, (q_cup, _) in cupped_r_fingers.items():
            q_idl = base_idle_deltas[fn][0]
            q_hld = base_held_deltas[fn][0]
            # Blend from idle -> cupped rim grip -> held cradle grip
            q_target = _slerp(q_cup, q_hld, r_held_w)
            finger_deltas[fn] = (_slerp(q_idl, q_target, r_grip_w), z3)

        plan.append(dict(
            frame=f,
            ao=ao,
            r_wr=r_wr,
            l_wr=l_wr,
            r_on_shell=r_on_shell,
            l_on_shell=l_on_shell,
            r_contact_blend=r_contact_blend,
            l_active_w=l_active_w,
            upper_deltas=upper_deltas,
            finger_deltas=finger_deltas,
            exact_r_endpoint=exact_r_endpoint,
            exact_l_endpoint=exact_l_endpoint,
        ))

    return plan, base_idle_deltas, base_held_deltas, rest_helmet


def _pole_r(contact_blend: float) -> np.ndarray:
    front_pole = unit(np.array([0.82, -0.48, -0.22]))
    rear_pole = unit(np.array([0.62, -0.76, 0.22]))
    return unit(front_pole * (1.0 - contact_blend) + rear_pole * contact_blend)


def _pole_l(active_w: float) -> np.ndarray:
    idle_pole = unit(np.array([-0.70, -0.60, -0.38]))
    front_pole = unit(np.array([-0.82, -0.28, -0.50]))
    return unit(idle_pole * (1.0 - active_w) + front_pole * active_w)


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

    cupped_l_fingers = {k: h2h_63[k] for k in h2h_63 if k.startswith(L_FINGER_PREFIXES)}
    cupped_r_fingers = {k: h2h_63[k] for k in h2h_63 if k.startswith(R_FINGER_PREFIXES)}

    plan, base_idle_deltas, base_held_deltas, rest_helmet = plan_clip(
        name, sk, idle_deltas, held_r_deltas, cupped_l_fingers, cupped_r_fingers, helmet_in_hips,
    )

    # Prepare dense 40-frame output blocks preserving the exact 97-bone table from source AF.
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
    l_wrist_bind_rot = sk.binds[sk.index["L_Wrist"]][:3, :3]
    l_wrist_bind_inv = np.linalg.inv(sk.binds[sk.index["L_Wrist"]])

    stats = dict(
        maxRightReach=0.0, maxLeftReach=0.0,
        minRightElbowDeg=180.0, minLeftElbowDeg=180.0,
        maxRightWristRelDeg=0.0, maxLeftWristRelDeg=0.0,
        maxRightPalmDist=0.0, minRightPalmDist=9.0,
        maxLeftPalmDist=0.0, minLeftPalmDist=9.0,
        minRightPalmDot=1.0, minLeftPalmDot=1.0,
        maxHelmetStepDeg=0.0,
    )

    solved_worlds: list[dict[str, np.ndarray]] = []
    prev_ao_rot = None
    for item in plan:
        f = item["frame"]
        # Assemble exact pre-IK deltas for this frame.
        frame_deltas = dict(base_idle_deltas)
        frame_deltas.update(item["upper_deltas"])
        frame_deltas.update(item["finger_deltas"])

        # Seed arms from endpoint poses so exact endpoints preserve exact elbow twist.
        if item["exact_r_endpoint"]:
            src_r = base_held_deltas if ((name == "helmet_held_to_stow") == (f == 0)) else base_idle_deltas
            for b in R_ARM:
                frame_deltas[b] = src_r[b]
        if item["exact_l_endpoint"]:
            for b in L_ARM:
                frame_deltas[b] = base_idle_deltas[b]

        # Evaluate runtime-accurate upperBody FK (with feathered spine!).
        world = pose_upperbody_runtime(sk, frame_deltas)

        # Solve Right Arm IK
        if item["exact_r_endpoint"]:
            r_adj = world
            sh, el, wr = (r_adj[n][:3, 3] for n in R_ARM)
            r_ratio = float(np.linalg.norm(wr - sh) / (np.linalg.norm(el - sh) + np.linalg.norm(wr - el)))
        else:
            r_adj, r_ratio = solve_arm_ik(
                "R", world, item["r_wr"], _pole_r(item["r_contact_blend"]), r_wrist_bind_rot, 0.72
            )
            for b in R_ARM:
                world[b] = r_adj[b]

        # Solve Left Arm IK
        if item["exact_l_endpoint"]:
            l_adj = world
            sh, el, wr = (l_adj[n][:3, 3] for n in L_ARM)
            l_ratio = float(np.linalg.norm(wr - sh) / (np.linalg.norm(el - sh) + np.linalg.norm(wr - el)))
        else:
            l_adj, l_ratio = solve_arm_ik(
                "L", world, item["l_wr"], _pole_l(item["l_active_w"]), l_wrist_bind_rot, 0.72 * item["l_active_w"]
            )
            for b in L_ARM:
                world[b] = l_adj[b]

        world[CARRIER] = item["ao"].copy()
        solved_worlds.append(world)

        # Ergonomic & contact diagnostics
        stats["maxRightReach"] = max(stats["maxRightReach"], r_ratio)
        stats["maxLeftReach"] = max(stats["maxLeftReach"], l_ratio)
        for side, elb_key, wr_key, wr_inv in (
            ("R", "minRightElbowDeg", "maxRightWristRelDeg", r_wrist_bind_inv),
            ("L", "minLeftElbowDeg", "maxLeftWristRelDeg", l_wrist_bind_inv),
        ):
            v1 = world[f"{side}_Biceps"][:3, 3] - world[f"{side}_Forearm"][:3, 3]
            v2 = world[f"{side}_Wrist"][:3, 3] - world[f"{side}_Forearm"][:3, 3]
            ed = math.degrees(math.acos(max(-1.0, min(1.0, float(v1 @ v2 / (np.linalg.norm(v1) * np.linalg.norm(v2)))))))
            stats[elb_key] = min(stats[elb_key], ed)
            wl = wr_inv @ np.linalg.inv(world[f"{side}_Forearm"]) @ world[f"{side}_Wrist"]
            stats[wr_key] = max(stats[wr_key], rotation_error(wl))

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
                stats["maxHelmetStepDeg"] = max(stats["maxHelmetStepDeg"], rotation_error(_m4(prev_ao_rot.T @ ao[:3, :3], np.zeros(3))))
            prev_ao_rot = ao[:3, :3].copy()
        else:
            prev_ao_rot = None

        if item["l_on_shell"]:
            c_w = (ao @ np.append(SHELL_CENTER_H, 1.0))[:3]
            p_w = (world["L_Wrist"] @ np.append(PALM_IN_WRIST, 1.0))[:3]
            d = float(np.linalg.norm(p_w - c_w))
            dot = float(np.dot(-world["L_Wrist"][:3, 2], unit(c_w - p_w)))
            stats["maxLeftPalmDist"] = max(stats["maxLeftPalmDist"], d)
            stats["minLeftPalmDist"] = min(stats["minLeftPalmDist"], d)
            stats["minLeftPalmDot"] = min(stats["minLeftPalmDot"], dot)

        # Write local bone rotations into blocks
        for bn, blk in blocks_by_name.items():
            if bn in R_ARM or bn in L_ARM:
                blk["rotationSequence"].append({"frame": f, "value": sk.local_rotation(bn, world)})
            elif bn == CARRIER:
                local_c = carrier_bind_inv @ np.linalg.inv(world["R_Wrist"]) @ ao
                blk["rotationSequence"].append({"frame": f, "value": quaternion(local_c).tolist()})
                blk["translationSequence"].append({"frame": f, "value": local_c[:3, 3].tolist()})
            elif bn in item["upper_deltas"]:
                blk["rotationSequence"].append({"frame": f, "value": item["upper_deltas"][bn][0].tolist()})
            elif bn in item["finger_deltas"]:
                blk["rotationSequence"].append({"frame": f, "value": item["finger_deltas"][bn][0].tolist()})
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
        rWristM=0.0, rWristDeg=0.0, lWristM=0.0, lWristDeg=0.0,
        carrierM=0.0, carrierDeg=0.0, contactM=0.0, contactDeg=0.0,
        endpointM=0.0, endpointDeg=0.0,
    )
    for f in range(NUM_FRAMES):
        f_deltas = extract_frame_deltas(after_tracks, f)
        pose = pose_upperbody_runtime(sk, f_deltas)
        item = plan[f]
        ref = solved_worlds[f]
        dr = np.linalg.inv(ref["R_Wrist"]) @ pose["R_Wrist"]
        dl = np.linalg.inv(ref["L_Wrist"]) @ pose["L_Wrist"]
        da = np.linalg.inv(ref[CARRIER]) @ pose[CARRIER]
        errors["rWristM"] = max(errors["rWristM"], float(np.linalg.norm(dr[:3, 3])))
        errors["rWristDeg"] = max(errors["rWristDeg"], rotation_error(dr))
        errors["lWristM"] = max(errors["lWristM"], float(np.linalg.norm(dl[:3, 3])))
        errors["lWristDeg"] = max(errors["lWristDeg"], rotation_error(dl))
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
        rWristM=0.0015, rWristDeg=0.25, lWristM=0.0015, lWristDeg=0.25,
        carrierM=0.0015, carrierDeg=0.50, contactM=0.0015, contactDeg=0.25,
        endpointM=0.0015, endpointDeg=0.25,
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

    # Load immutable source AFs from Git 2c23b29 plus shipped helmet_hold & helmet_head_to_held finger poses.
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
        tetherTarget="Constellation Candidate B chin-collar hang (two-handed upperBody flip & direct 58-deg clip)",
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
