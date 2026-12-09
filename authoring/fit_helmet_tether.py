"""Retarget helmet stow and pickup clips to the Candidate B belt-carabiner hang.

Uses the immutable pre-fit AFs from Git (commit 2c23b29). Only four tracks
change: R_Biceps, R_Forearm, R_Wrist (rotations only) and R_AnimObject1
(rotation + translation). All other bone tracks, fingers, scales, priorities,
durations and cue frames survive byte-for-byte.

Target pose matches SuitProtocol::SolveBeltTetherLayout() for the Constellation
spacesuit + Constellation helmet (Candidate B: chin-collar rim clipped onto the
belt carabiner at rear-right azimuth -55 deg, visor facing outward-rear).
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

from af_motion import Calumi, ROOT, Skeleton, add_motion_arguments, encode, tool_module
from refine_helmet_clearance import swing, unit_axis as unit
from rigid_math import quaternion, rotation_error, smoothstep, transform

SOURCE_REF = "2c23b29"
SOURCES = {
    "helmet_held_to_stow": "e6204984453ba8c3a91f0eca7dcf305a5110ddb0491b80e44b8688920de6792e",
    "helmet_stow_to_held": "72452cd7e98cc9af2a9dc8d9affb1c5ec98f6aabb42453103fff9d1d978b20a9",
}
ARM = ("R_Biceps", "R_Forearm", "R_Wrist")
CARRIER = "R_AnimObject1"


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
    """Quadratic De Casteljau quaternion Bezier avoiding the 180-deg SLERP singularity."""
    qa = quaternion(_m4(ra, np.zeros(3)))
    qm = quaternion(_m4(rmid, np.zeros(3)))
    qb = quaternion(_m4(rb, np.zeros(3)))
    return _quat_to_rot(_slerp(_slerp(qa, qm, t), _slerp(qm, qb, t), t))


def _slerp_vec(va: np.ndarray, vb: np.ndarray, t: float) -> np.ndarray:
    """Spherical interpolation of direction plus linear interpolation of radius."""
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


# Wrist-local palm center and Constellation helmet-local shell center (ground space).
PALM_IN_WRIST = np.array([0.075, 0.0, -0.018])
SHELL_CENTER_H = np.array([0.0, 0.010, 0.125])
PALM_CONTACT_H = np.array([0.014, 0.144, 0.048])


def _midpoint_helmet_rot() -> np.ndarray:
    """Controlled mid-swing helmet orientation between waist-hold and Candidate B hang.

    Splits the 173.8-deg flip cleanly into ~113 deg + ~79 deg while keeping the visor
    and crown sweeping outboard (+X) around the spacesuit hip instead of diving inward.
    """
    y_mid = unit(np.array([0.82, 0.56, 0.08]))
    z_mid = np.array([0.52, -0.78, 0.10])
    z_mid = unit(z_mid - y_mid * float(z_mid @ y_mid))
    x_mid = np.cross(y_mid, z_mid)
    return np.column_stack([x_mid, y_mid, z_mid])


# Rigid-grip stow clip-on hinge angles (deg) strictly around cradleInPivot:
# Helmet stays 100% locked to the F00 waist-hold hand grip (0.0 deg local spin!) while
# seating the chin-collar rim directly onto the carabiner ring at F16; gravity (TetherPendulum
# Link 2) then drops the heavy crown outward-and-down around cradleInPivot into the 58-deg hang.
STOW_CLIP_ANGLES_DEG = (135.0, 10.0, 20.0)


def constellation_tether_helmet_in_hips(
    secondary_deg: tuple[float, float, float] = (0.0, 0.0, 0.0)
) -> tuple[np.ndarray, float]:
    """Exact mirror of SuitProtocol::EvaluateTetheredHelmetInHips() for Constellation."""
    az = math.radians(-55.0)
    u_out = np.array([math.cos(az), math.sin(az), 0.0])
    u_tan = np.array([-u_out[1], u_out[0], 0.0])
    u_up = np.array([0.0, 0.0, 1.0])
    r_anchor_actor = np.column_stack([u_out, u_tan, u_up])

    # Constellation measured SuitHipProfile (belt=184 mm, upperHip=176 mm, lowerHip=167 mm).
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
    """Ergonomic overhand grip on the upper visor/chin-collar rim for the gravity-grounded hang.

    Defined in world anatomical directions (back-of-hand outward-up, fingers hanging
    down-rear in natural continuation of the forearm) and projected into helmet space
    so the wrist never over-twists regardless of crown droop angle.
    """
    r_inv = helmet_world[:3, :3].T
    # Back-of-hand (+Z_wrist) faces outward-right and slightly up; fingers (+X_wrist) descend naturally.
    z_w = unit(np.array([0.88, 0.38, 0.28]))
    x_w = unit(np.array([0.16, -0.18, -0.97]))
    x_w = unit(x_w - z_w * float(x_w @ z_w))
    y_w = np.cross(z_w, x_w)

    r_grip = r_inv @ np.column_stack([x_w, y_w, z_w])

    # Place palm center snug on the upper outer visor/chin rim right beside the carabiner hook.
    t_wrist_h = PALM_CONTACT_H - r_grip @ PALM_IN_WRIST
    return _m4(r_grip, t_wrist_h)


def solve_right_arm_ik(
    world: dict[str, np.ndarray],
    target_wrist: np.ndarray,
    pole_hint: np.ndarray,
    wrist_bind_rot: np.ndarray | None = None,
    forearm_twist_share: float = 0.0,
) -> tuple[dict[str, np.ndarray], float]:
    result = {name: matrix.copy() for name, matrix in world.items()}
    shoulder = world["R_Biceps"][:3, 3]
    elbow = world["R_Forearm"][:3, 3]
    wrist = world["R_Wrist"][:3, 3]
    a = float(np.linalg.norm(elbow - shoulder))
    b = float(np.linalg.norm(wrist - elbow))
    delta_vec = target_wrist[:3, 3] - shoulder
    distance = float(np.linalg.norm(delta_vec))
    reach = distance / (a + b)
    if not (abs(a - b) + 1e-4 < distance < (a + b) * 0.992):
        raise ValueError(f"right arm target outside comfortable reach: {reach:.4f}")

    direction = unit(delta_vec)
    pole = pole_hint - direction * float(pole_hint @ direction)
    pole = unit(pole)
    along = (a * a - b * b + distance * distance) / (2.0 * distance)
    new_elbow = shoulder + direction * along + pole * math.sqrt(max(0.0, a * a - along * along))

    # Swing biceps and forearm cleanly, then share axial pronation/supination into R_Forearm
    # so OSF's twist drivers distribute sleeve roll naturally instead of kinking R_Wrist.
    r_biceps = swing(elbow - shoulder, new_elbow - shoulder) @ world["R_Biceps"][:3, :3]
    r_forearm = swing(wrist - elbow, target_wrist[:3, 3] - new_elbow) @ world["R_Forearm"][:3, :3]
    if wrist_bind_rot is not None and forearm_twist_share > 1e-4:
        fa_axis_local = unit(world["R_Forearm"][:3, :3].T @ (wrist - elbow))
        twist_deg = _twist_deg_about(r_forearm.T @ target_wrist[:3, :3] @ wrist_bind_rot.T, fa_axis_local)
        fa_twist_deg = max(-80.0, min(80.0, twist_deg * forearm_twist_share))
        r_forearm = _axis_angle(target_wrist[:3, 3] - new_elbow, math.radians(fa_twist_deg)) @ r_forearm

    result["R_Biceps"][:3, :3] = r_biceps
    result["R_Forearm"][:3, :3] = r_forearm
    result["R_Forearm"][:3, 3] = new_elbow
    result["R_Wrist"] = target_wrist.copy()
    return result, reach


def _pole_for_frame(world: dict[str, np.ndarray], blend_contact: float) -> np.ndarray:
    """Blend source elbow pole smoothly toward the natural rear-outward clip-on pole."""
    sh, el, wr = (world[n][:3, 3] for n in ARM)
    old_dir = unit(wr - sh)
    src_pole = unit(el - sh - old_dir * float((el - sh) @ old_dir))
    contact_pole = unit(np.array([0.55, -0.82, 0.15]))
    blended = src_pole * (1.0 - blend_contact) + contact_pole * blend_contact
    return unit(blended)


def plan_clip_targets(name: str, worlds: list[dict[str, np.ndarray]], helmet_in_hips: np.ndarray,
                      stow_clip_in_hips: np.ndarray):
    """Build smooth, palm-locked 25-frame targets for wrist and helmet carrier."""
    hips = worlds[0]["C_Hips"]
    rest_helmet = hips @ helmet_in_hips
    stow_clip_helmet = hips @ stow_clip_in_hips
    grip_contact = contact_grip_in_helmet(rest_helmet)
    wrist_contact = rest_helmet @ grip_contact

    held_idx = 0 if name == "helmet_held_to_stow" else 24
    idle_idx = 24 if name == "helmet_held_to_stow" else 0
    ao_held = worlds[held_idx][CARRIER]
    wrist_held = worlds[held_idx]["R_Wrist"]
    grip_held = np.linalg.inv(ao_held) @ wrist_held
    wrist_idle = worlds[idle_idx]["R_Wrist"]
    # For stow, the hand keeps its EXACT F00 waist-hold grip (0.0 deg local spin!) all the way
    # onto the carabiner cradle at F16; gravity then drops the helmet around cradleInPivot.
    wrist_stow_clip = stow_clip_helmet @ grip_held

    r_mid = _midpoint_helmet_rot()
    palm_held_h = (grip_held @ np.append(PALM_IN_WRIST, 1.0))[:3]
    z_held_h = grip_held[:3, 2]
    z_cont_h = grip_contact[:3, 2]

    def palm_locked_wrist(ao: np.ndarray, g_t: float) -> np.ndarray:
        """Keep the palm flat on the spherical helmet shell throughout unstow."""
        palm_h = SHELL_CENTER_H + _slerp_vec(palm_held_h - SHELL_CENTER_H, PALM_CONTACT_H - SHELL_CENTER_H, g_t)
        z_h = unit(_slerp_vec(z_held_h, z_cont_h, g_t))
        z_w = unit(ao[:3, :3] @ z_h)
        # Keep finger direction continuous along the forearm in world space, orthogonalized to z_w.
        x_target_w = _slerp_vec(wrist_held[:3, 0], wrist_contact[:3, 0], g_t)
        x_w = unit(x_target_w - z_w * float(x_target_w @ z_w))
        y_w = np.cross(z_w, x_w)
        r_wr = np.column_stack([x_w, y_w, z_w])
        palm_w = (ao @ np.append(palm_h, 1.0))[:3]
        return _m4(r_wr, palm_w - r_wr @ PALM_IN_WRIST)

    hip_clear_w = np.array([0.85, -0.15, 0.06])
    hand_clear_w = np.array([0.85, 0.18, 0.30])
    hook_lift_w = np.array([0.28, -0.14, 0.95])

    targets_wrist: list[np.ndarray] = []
    targets_ao: list[np.ndarray] = []
    contact_blends: list[float] = []
    contact_target = stow_clip_helmet if name == "helmet_held_to_stow" else rest_helmet

    for f in range(len(worlds)):
        if name == "helmet_held_to_stow":
            if f == 0:
                targets_wrist.append(wrist_held.copy())
                targets_ao.append(ao_held.copy())
                contact_blends.append(0.0)
            elif f <= 16:
                u = smoothstep(f / 16.0)
                ao = _interp_m4(ao_held, stow_clip_helmet, u)
                # Gentle outboard arc around the belt/hip, then crisp seat down onto the gate at F16.
                ao[:3, 3] += 0.028 * math.sin(math.pi * u) * hip_clear_w
                lift_env = smoothstep((f - 8.0) / 4.5) * (1.0 - smoothstep((f - 13.0) / 3.0))
                ao[:3, 3] += 0.022 * lift_env * hook_lift_w
                targets_ao.append(ao)
                # Zero-spin rigid hand carry: helmet stays locked 0.0 deg / 0.0 mm in the gloved hand!
                targets_wrist.append(ao @ grip_held)
                contact_blends.append(smoothstep(f / 15.0))
            elif f == 17:
                # Two-frame overlap at exact carabiner clip-on pose (F16..F17).
                targets_ao.append(stow_clip_helmet.copy())
                targets_wrist.append(wrist_stow_clip.copy())
                contact_blends.append(1.0)
            elif f < 24:
                # Brisk initial clearance off the rim (F17->F20) so the hand clears the dropping helmet cleanly.
                t_rel = (f - 17.0) / 7.0
                v = 1.0 - (1.0 - t_rel) ** 2 * (1.0 + 0.55 * t_rel)
                wr = _interp_m4(wrist_stow_clip, wrist_idle, v)
                wr[:3, 3] += 0.075 * math.sin(math.pi * v) * np.array([0.92, 0.34, 0.20])
                # Hidden carrier after F17: blend smoothly back to identity on wrist.
                rel_17 = np.linalg.inv(wrist_stow_clip) @ stow_clip_helmet
                ao = wr @ _interp_m4(rel_17, np.eye(4), v)
                targets_wrist.append(wr)
                targets_ao.append(ao)
                contact_blends.append(1.0 - v)
            else:
                targets_wrist.append(wrist_idle.copy())
                targets_ao.append(worlds[24][CARRIER].copy())
                contact_blends.append(0.0)
        else:
            # helmet_stow_to_held: F00 idle -> F15 exact Candidate B pickup -> F24 held
            if f == 0:
                targets_wrist.append(wrist_idle.copy())
                targets_ao.append(worlds[0][CARRIER].copy())
                contact_blends.append(0.0)
            elif f < 15:
                # Purposeful reach that lands crisply on the rim at F15 instead of stalling from F12.
                u = smoothstep((f / 15.0) ** 1.15)
                wr = _interp_m4(wrist_idle, wrist_contact, u)
                wr[:3, 3] += 0.045 * math.sin(math.pi * u) * hand_clear_w
                # Hidden carrier before F15: blend into exact contact offset so F14->F15 has zero jump.
                rel_15 = np.linalg.inv(wrist_contact) @ rest_helmet
                ao = wr @ _interp_m4(np.eye(4), rel_15, smoothstep((f - 8.0) / 6.0))
                targets_wrist.append(wr)
                targets_ao.append(ao)
                contact_blends.append(u)
            elif f == 15:
                # Exact Candidate B pose at attach + stow.suspend cue (F15).
                targets_ao.append(rest_helmet.copy())
                targets_wrist.append(wrist_contact.copy())
                contact_blends.append(1.0)
            elif f < 24:
                # Brisk immediate unclip off the gate at F15->F16 with exact zero-velocity settle into F24.
                t_lin = (f - 15.0) / 9.0
                v = 1.0 - (1.0 - t_lin) ** 2 * (1.0 + 0.65 * t_lin)
                r_ao = _bezier_rot(rest_helmet[:3, :3], r_mid, ao_held[:3, :3], v)
                p_ao = rest_helmet[:3, 3] * (1.0 - v) + ao_held[:3, 3] * v
                p_ao = p_ao + 0.055 * math.sin(math.pi * v) * hip_clear_w
                # Crisp upward-outward unclip lift off the carabiner gate at F16..F18.
                lift_env = smoothstep((f - 15.0) / 1.8) * (1.0 - smoothstep((f - 17.0) / 4.0))
                p_ao = p_ao + 0.022 * lift_env * hook_lift_w
                ao = _m4(r_ao, p_ao)
                targets_ao.append(ao)
                targets_wrist.append(palm_locked_wrist(ao, 1.0 - v))
                contact_blends.append(1.0 - v)
            else:
                targets_wrist.append(wrist_held.copy())
                targets_ao.append(ao_held.copy())
                contact_blends.append(0.0)

    return targets_wrist, targets_ao, contact_blends, contact_target


def build(name: str, out: Path, api: Calumi, sk: Skeleton, rig: Path, tools: Path, importer: Path,
          helmet_in_hips: np.ndarray, stow_clip_in_hips: np.ndarray) -> dict:
    Clip = tool_module("af_blocks", tools).Clip
    source = subprocess.run(["git", "show", f"{SOURCE_REF}:dist/OSF/SuitProtocol/Animations/{name}.af"],
                            cwd=ROOT, capture_output=True, check=True).stdout
    if hashlib.sha256(source).hexdigest() != SOURCES[name]:
        raise ValueError(f"{name}: source AF hash mismatch")
    before = out / "before" / f"{name}.af"
    before.write_bytes(source)
    decoded = api.decode(before, rig, out / f"{name}.source.json")
    tracks = {b["boneName"]: b for b in decoded["animationBlocks"] if b["boneName"].startswith("R_")}
    original = Clip.read(source)
    frames = original.frame_count
    worlds = [sk.pose(tracks, f) for f in range(frames)]

    targets_wrist, targets_ao, contact_blends, cand_helmet = plan_clip_targets(
        name, worlds, helmet_in_hips, stow_clip_in_hips
    )

    edited_arm = {n: copy.deepcopy(tracks[n]) for n in ARM}
    for track in edited_arm.values():
        track["rotationSequence"] = []
    edited_carrier = copy.deepcopy(tracks[CARRIER])
    edited_carrier["rotationSequence"] = []
    edited_carrier["translationSequence"] = []

    carrier_idx = sk.index[CARRIER]
    carrier_bind_inv = np.linalg.inv(sk.binds[carrier_idx])
    wrist_idx = sk.index["R_Wrist"]
    wrist_bind_rot = sk.binds[wrist_idx][:3, :3]
    wrist_bind_inv = np.linalg.inv(sk.binds[wrist_idx])

    max_reach = 0.0
    max_wrist_rel_deg = 0.0
    min_elbow_deg = 180.0

    for f in range(frames):
        world = worlds[f]
        if f in (0, frames - 1):
            adjusted = world
            sh, el, wr = (adjusted[n][:3, 3] for n in ARM)
            ratio = float(np.linalg.norm(wr - sh) / (np.linalg.norm(el - sh) + np.linalg.norm(wr - el)))
        else:
            pole = _pole_for_frame(world, contact_blends[f])
            # Blend forearm pronation/supination smoothly with contact so endpoints stay exact.
            twist_share = 0.70 * contact_blends[f]
            adjusted, ratio = solve_right_arm_ik(world, targets_wrist[f], pole, wrist_bind_rot, twist_share)

        max_reach = max(max_reach, ratio)
        # Measure ergonomic diagnostics.
        v1 = adjusted["R_Biceps"][:3, 3] - adjusted["R_Forearm"][:3, 3]
        v2 = adjusted["R_Wrist"][:3, 3] - adjusted["R_Forearm"][:3, 3]
        elb_deg = math.degrees(math.acos(max(-1.0, min(1.0, float(v1 @ v2 / (np.linalg.norm(v1) * np.linalg.norm(v2)))))))
        min_elbow_deg = min(min_elbow_deg, elb_deg)
        wr_local = wrist_bind_inv @ np.linalg.inv(adjusted["R_Forearm"]) @ adjusted["R_Wrist"]
        max_wrist_rel_deg = max(max_wrist_rel_deg, rotation_error(wr_local))

        for bone in ARM:
            edited_arm[bone]["rotationSequence"].append({"frame": f, "value": sk.local_rotation(bone, adjusted)})

        local_carrier = carrier_bind_inv @ np.linalg.inv(adjusted["R_Wrist"]) @ targets_ao[f]
        edited_carrier["rotationSequence"].append({"frame": f, "value": quaternion(local_carrier).tolist()})
        edited_carrier["translationSequence"].append({"frame": f, "value": local_carrier[:3, 3].tolist()})

    arm_af = out / f"{name}.arms.af"
    encode(api, list(edited_arm.values()), rig, len(sk.bones), arm_af)
    packed_arm = Clip.read(arm_af.read_bytes())

    carrier_af = out / f"{name}.carrier.af"
    api.encode_carrier(edited_carrier, rig, len(sk.bones), carrier_af)
    packed_carrier = Clip.read(carrier_af.read_bytes())

    result = copy.deepcopy(original)
    arm_indices = {sk.index[n] for n in ARM}
    for i in arm_indices:
        block = copy.deepcopy(packed_arm.blocks[i])
        block.counts[2:] = original.blocks[i].counts[2:]
        block.frames[1:] = original.blocks[i].frames[1:]
        block.payloads[2:] = original.blocks[i].payloads[2:]
        result.blocks[i] = block

    c_block = copy.deepcopy(packed_carrier.blocks[carrier_idx])
    c_block.frames[2:] = original.blocks[carrier_idx].frames[2:]
    c_block.counts[4:] = original.blocks[carrier_idx].counts[4:]
    c_block.payloads[4:] = original.blocks[carrier_idx].payloads[4:]
    result.blocks[carrier_idx] = c_block

    target = out / f"{name}.af"
    target.write_bytes(result.write())

    # Byte-level integrity verification.
    roundtrip = Clip.read(target.read_bytes())
    changed_indices = arm_indices | {carrier_idx}
    if roundtrip.frame_count != frames or any(
            a != b for i, (a, b) in enumerate(zip(original.blocks, roundtrip.blocks)) if i not in changed_indices):
        raise ValueError("unrelated packed tracks or duration changed")
    for i in arm_indices:
        a, b = original.blocks[i], roundtrip.blocks[i]
        if (a.counts[2:], a.frames[1:], a.payloads[2:]) != (b.counts[2:], b.frames[1:], b.payloads[2:]):
            raise ValueError("non-rotation arm channels changed")
    if (original.blocks[carrier_idx].frames[2:], original.blocks[carrier_idx].counts[4:],
            original.blocks[carrier_idx].payloads[4:]) != (roundtrip.blocks[carrier_idx].frames[2:],
            roundtrip.blocks[carrier_idx].counts[4:], roundtrip.blocks[carrier_idx].payloads[4:]):
        raise ValueError("carrier scale or priority channels changed")

    # Decode roundtrip & validate kinematic tolerances.
    dec_after = api.decode(target, rig, out / f"{name}.decoded.json")
    after_tracks = {b["boneName"]: b for b in dec_after["animationBlocks"] if b["boneName"].startswith("R_")}
    errors = dict(wristM=0.0, wristDeg=0.0, carrierM=0.0, carrierDeg=0.0, contactM=0.0, contactDeg=0.0,
                  endpointM=0.0, endpointDeg=0.0)
    contact_frames = (16, 17) if name == "helmet_held_to_stow" else (15,)
    for f in range(frames):
        pose = sk.pose(after_tracks, f)
        dw = np.linalg.inv(targets_wrist[f]) @ pose["R_Wrist"]
        errors["wristM"] = max(errors["wristM"], float(np.linalg.norm(dw[:3, 3])))
        errors["wristDeg"] = max(errors["wristDeg"], rotation_error(dw))
        da = np.linalg.inv(targets_ao[f]) @ pose[CARRIER]
        errors["carrierM"] = max(errors["carrierM"], float(np.linalg.norm(da[:3, 3])))
        errors["carrierDeg"] = max(errors["carrierDeg"], rotation_error(da))
        if f in contact_frames:
            dc = np.linalg.inv(cand_helmet) @ pose[CARRIER]
            errors["contactM"] = max(errors["contactM"], float(np.linalg.norm(dc[:3, 3])))
            errors["contactDeg"] = max(errors["contactDeg"], rotation_error(dc))
        if f in (0, frames - 1):
            de_w = np.linalg.inv(worlds[f]["R_Wrist"]) @ pose["R_Wrist"]
            de_a = np.linalg.inv(worlds[f][CARRIER]) @ pose[CARRIER]
            errors["endpointM"] = max(errors["endpointM"], float(np.linalg.norm(de_w[:3, 3])), float(np.linalg.norm(de_a[:3, 3])))
            errors["endpointDeg"] = max(errors["endpointDeg"], rotation_error(de_w), rotation_error(de_a))

    limits = dict(wristM=0.001, wristDeg=0.15, carrierM=0.001, carrierDeg=0.50,
                  contactM=0.001, contactDeg=0.15, endpointM=0.0005, endpointDeg=0.10)
    if any(v > limits[k] for k, v in errors.items()):
        raise ValueError(f"{name}: encoded motion outside tolerance: {errors}")

    imported = subprocess.run([str(importer), str(target), str(rig)], capture_output=True, text=True, check=True)
    (out / f"{name}.native-import.txt").write_text(imported.stdout)
    return dict(
        sourceSHA256=SOURCES[name],
        outputSHA256=hashlib.sha256(target.read_bytes()).hexdigest(),
        frameCount=frames,
        maxArmReachRatio=round(max_reach, 4),
        minElbowDegrees=round(min_elbow_deg, 2),
        maxWristRelForearmDegrees=round(max_wrist_rel_deg, 2),
        errors={k: round(v, 6) for k, v in errors.items()},
        unchangedOtherPackedTracks=True,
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
    stow_clip_in_hips, _ = constellation_tether_helmet_in_hips(STOW_CLIP_ANGLES_DEG)

    report = dict(
        sourceCommit=SOURCE_REF,
        tetherTarget="Constellation Candidate B chin-collar hang (rigid clip-and-drop stow)",
        loadedRestOutDegrees=round(math.degrees(loaded_rest_out), 3),
        stowClipSecondaryDegrees=list(STOW_CLIP_ANGLES_DEG),
        helmetInHips=helmet_in_hips.tolist(),
        stowClipHelmetInHips=stow_clip_in_hips.tolist(),
        reference="rightArm over neutral human rig",
        clips={name: build(name, out, api, sk, rig, args.tools, args.importer.resolve(),
                           helmet_in_hips, stow_clip_in_hips)
               for name in SOURCES},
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
