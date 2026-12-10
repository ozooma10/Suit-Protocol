"""Author Balanced Guided Catch (v9) continuous-arc stow (28f) & pull-unclip (34f) clips.

Produces upperBody clips anchored over neutral C_Hips using OSF Animation's exact
upperBody spine feather weights (C_Spine=0.25, C_Spine1=0.50, C_Spine2=0.75, C_Chest=1.00):

- helmet_held_to_stow.af (28 frames = 0.900 s @ 30 fps; stow.handoff F16, destroy F17):
    - F00..F16: ONE continuous C1 SE(3) Hermite arc on the exact helmet_hold -> rest geodesic
                (detour = 2.2 deg!), letting the heavy crown pivot naturally by gravity inside
                the palm (0.0 mm palm slide) into the contact-driven carabiner gate (strapTan=+38 deg)
                with ZERO deceleration stop at F16!
    - F16..F17: Moving 1-frame overlap: F17 moves along the exact live 2-link 1g pendulum step while
                C++ TetherPendulum inherits the live carried angular velocity with zero freeze frame.
    - F17..F27: Fingers uncurl gently off the rim and right hand peels cleanly outward-forward
                back to idle while 1g compound-pendulum physics catches the momentum smoothly.

- helmet_stow_to_held.af (34 frames = 1.100 s @ 30 fps; grab/suspend F11, unclip F21):
    - F00..F11: Subtle right torso turn and natural rear-hip reach onto the stowed helmet.
    - F11..F21: 10-frame (0.33 s) fly-through pull forward ON the swinging carabiner strap
                (0 -> +38 deg) with non-zero forward momentum at F21 (zero mid-pull stop!).
    - F21:      Carabiner unclips cleanly in motion (suitprotocol.tether.unclip) and springs
                back down to empty rest under live pendulum physics.
    - F21..F33: C1-matched SE(3) Hermite lift straight into exact helmet_hold.af F00 (0.0 mm
                palm slide!), flowing seamlessly into helmet_held_to_head on Equip.

Target rest pose matches SuitProtocol::SolveBeltTetherLayout() for Constellation
(Candidate B: rear-right azimuth -55 deg, 58-deg crown droop, 11-deg loaded strap).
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
STOW_FRAMES = 28
UNSTOW_FRAMES = 34
STOW_CLIP_FRAME = 16
STOW_CONTACT_FRAMES = (STOW_CLIP_FRAME,)
UNSTOW_GRAB_FRAME = 11
UNSTOW_UNCLIP_FRAME = 21

CARRIER = "R_AnimObject1"
R_ARM = ("R_Biceps", "R_Forearm", "R_Wrist")
SPINE_FEATHER = {"C_Spine": 0.25, "C_Spine1": 0.50, "C_Spine2": 0.75}

# Wrist-local palm center (+X fingers, -Z palm normal, +Z back of hand).
PALM_IN_WRIST = np.array([0.075, 0.0, -0.018])
SHELL_CENTER_H = np.array([0.0, 0.010, 0.125])
# Outer-right shell grab point on stowed rest helmet (keeps palm & fingertips ~18-20 cm clear of R_Thigh!).
R_PALM_CONTACT_H = np.array([0.045, 0.158, 0.130])
R_FINGER_PREFIXES = ("R_Thumb", "R_Index", "R_Middle", "R_Ring", "R_Pinky", "R_Cup")

# Balanced Guided Catch (v9) fly-through clip/unclip pose on the exact helmet_hold -> rest geodesic
# (detour = 2.2 deg!): contact-driven 38-deg strap deflection (no early magnet float), relaxed
# 115-deg elbow, 15.6 cm forearm clearance, 0.0 mm palm slide (45-deg gravity pivot in palm).
CLIP_STRAP_OUT_DEG = 22.0
CLIP_STRAP_TAN_DEG = 38.0
CLIP_HELM_OUT_DEG = 78.0
CLIP_HELM_TAN_DEG = -20.0
CLIP_HELM_TWIST_DEG = 25.0
CLIP_PALM_PIVOT_DEG = -45.0

# Exact C1 fly-through angular velocity (rad/s) at stow clip-on (F16), inherited directly by C++ TetherPendulum!
# Matched to the brisk 16-frame carry (~0.92 m/s, ~310 deg/s) so true 1g gravity crests smoothly (~1.12 m/s).
CLIP_RELEASE_VEL_RAD_S = (-0.28, -2.85, -3.70, 0.78, -1.25)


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


def _so3_log(r: np.ndarray) -> np.ndarray:
    """Exact logarithm SO(3) -> R^3 via unit quaternion (singularity-free up to pi)."""
    q = quaternion(_m4(r, np.zeros(3)))
    if q[0] < 0.0:
        q = -q
    v = q[1:]
    nv = float(np.linalg.norm(v))
    if nv < 1e-8:
        return np.zeros(3, dtype=float)
    angle = 2.0 * math.atan2(nv, float(q[0]))
    return (angle / nv) * v


def _so3_exp(phi: np.ndarray) -> np.ndarray:
    angle = float(np.linalg.norm(phi))
    if angle < 1e-8:
        return np.eye(3, dtype=float)
    return _axis_angle(phi / angle, angle)


def _se3_hermite(
    m0: np.ndarray,
    v0: np.ndarray,
    w0_body: np.ndarray,
    m1: np.ndarray,
    v1: np.ndarray,
    w1_body: np.ndarray,
    s: float,
    duration_s: float,
    arc_vec: np.ndarray | None = None,
) -> np.ndarray:
    """C1-exact cubic Hermite spline on SE(3) matching endpoint poses and linear/angular velocities.

    Uses right-invariant Lie-algebra coordinates relative to m1 so dR/dt at s=1 equals R1*[w1_body]_x
    identically; optional arc_vec uses sin^2(pi*s) so endpoint derivatives remain exact!
    """
    h00 = 2.0 * s * s * s - 3.0 * s * s + 1.0
    h10 = s * s * s - 2.0 * s * s + s
    h01 = -2.0 * s * s * s + 3.0 * s * s
    h11 = s * s * s - s * s

    p = h00 * m0[:3, 3] + h10 * (duration_s * v0) + h01 * m1[:3, 3] + h11 * (duration_s * v1)
    if arc_vec is not None:
        p = p + (math.sin(math.pi * s) ** 2) * arc_vec

    # For zero start velocity (stow) use m1-anchored log; for zero end velocity (unstow) use m0-anchored log
    # so the non-zero velocity endpoint sits at phi=0 where d(exp)/d(phi) = I identically!
    if float(np.linalg.norm(w0_body)) < 1e-7:
        phi0 = _so3_log(m1[:3, :3].T @ m0[:3, :3])
        phi = h00 * phi0 + h11 * (duration_s * w1_body)
        r = m1[:3, :3] @ _so3_exp(phi)
    else:
        phi1 = _so3_log(m0[:3, :3].T @ m1[:3, :3])
        phi = h10 * (duration_s * w0_body) + h01 * phi1
        r = m0[:3, :3] @ _so3_exp(phi)
    return _m4(r, p)


def step_2link_pendulum(
    q_rad: tuple[float, float, float, float, float],
    v_rad_s: tuple[float, float, float, float, float],
    dt_total: float,
    loaded_rest_out: float = math.radians(11.0),
) -> tuple[tuple[float, float, float, float, float], tuple[float, float, float, float, float]]:
    """Exact Python mirror of SuitProtocol::TetherPendulum::Step() during 2-link 1g release catch."""
    so, st, ho, ht, htw = q_rad
    v_so, v_st, v_ho, v_ht, v_htw = v_rad_s
    substeps = max(1, int(round(dt_total / (1.0 / 120.0))))
    dt = dt_total / substeps
    w1, z1 = 6.7, 0.58
    w2 = 6.4
    w_tw, z_tw = 6.7, 0.58
    min_so = loaded_rest_out
    min_ho = -math.radians(5.25)
    for _ in range(substeps):
        z2 = 0.46 if (ho > 0.05 and v_ho < 0.0) else 0.68
        dd_so = (w1 * w1) * math.sin(loaded_rest_out - so) - (2.0 * z1 * w1) * v_so
        dd_st = (w1 * w1) * math.sin(-st) - (2.0 * z1 * w1) * v_st
        dd_ho = (w2 * w2) * math.sin(-ho) - (2.0 * z2 * w2) * v_ho
        dd_ht = (w2 * w2) * math.sin(-ht) - (2.0 * z2 * w2) * v_ht - 0.12 * dd_st
        dd_htw = -(w_tw * w_tw) * math.sin(htw) - (2.0 * z_tw * w_tw) * v_htw
        v_so += dd_so * dt; v_st += dd_st * dt
        v_ho += dd_ho * dt; v_ht += dd_ht * dt; v_htw += dd_htw * dt
        so += v_so * dt; st += v_st * dt
        ho += v_ho * dt; ht += v_ht * dt; htw += v_htw * dt
        if so < min_so:
            so = min_so
            if v_so < 0.0: v_so = 0.0
        if ho < min_ho:
            ho = min_ho
            if v_ho < 0.0: v_ho = -v_ho * 0.10
    return (so, st, ho, ht, htw), (v_so, v_st, v_ho, v_ht, v_htw)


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
    secondary_deg: tuple[float, float, float] = (0.0, 0.0, 0.0),
    strap_deg: tuple[float, float] | None = None,
) -> tuple[np.ndarray, float]:
    """Exact mirror of SuitProtocol::EvaluateTetheredHelmetInHips() for Constellation (full 2-link)."""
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

    if strap_deg is None:
        so_r, st_r = loaded_rest_out, 0.0
    else:
        so_r, st_r = math.radians(strap_deg[0]), math.radians(strap_deg[1])
    pivot_in_anchor = _m4(_rx(st_r) @ _ry(-so_r), pivot_origin)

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
    """Ergonomic outer-right shell grab at the rear-right hanging rest pose (F11 unstow)."""
    r_inv = helmet_world[:3, :3].T
    sc_w = (helmet_world @ np.append(SHELL_CENTER_H, 1.0))[:3]
    palm_w = (helmet_world @ np.append(R_PALM_CONTACT_H, 1.0))[:3]
    z_w = unit(palm_w - sc_w)
    x_hint = np.array([-0.08, 0.25, -0.96])
    x_w = unit(x_hint - z_w * float(x_hint @ z_w))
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


def _extract_pole(world: dict[str, np.ndarray], side: str) -> np.ndarray:
    sh = world[f"{side}_Biceps"][:3, 3]
    el = world[f"{side}_Forearm"][:3, 3]
    wr = world[f"{side}_Wrist"][:3, 3]
    d = unit(wr - sh)
    p = (el - sh) - d * float((el - sh) @ d)
    return unit(p)


def _measure_arm_twist_residuals(
    side: str,
    seed_world: dict[str, np.ndarray],
    ref_world: dict[str, np.ndarray],
    wrist_bind_rot: np.ndarray,
    forearm_twist_share: float,
) -> tuple[np.ndarray, float, float]:
    """Measure exact elbow pole and (biceps, forearm) axial twist residuals relative to solve_arm_ik."""
    b_sh, b_el, b_wr = f"{side}_Biceps", f"{side}_Forearm", f"{side}_Wrist"
    pole = _extract_pole(ref_world, side)
    solved, _ = solve_arm_ik(side, seed_world, ref_world[b_wr], pole, wrist_bind_rot, forearm_twist_share)
    ua_axis_local = unit(solved[b_sh][:3, :3].T @ (solved[b_el][:3, 3] - solved[b_sh][:3, 3]))
    fa_axis_local = unit(solved[b_el][:3, :3].T @ (solved[b_wr][:3, 3] - solved[b_el][:3, 3]))
    ua_tw = _twist_deg_about(solved[b_sh][:3, :3].T @ ref_world[b_sh][:3, :3], ua_axis_local)
    fa_tw = _twist_deg_about(solved[b_el][:3, :3].T @ ref_world[b_el][:3, :3], fa_axis_local)
    return pole, ua_tw, fa_tw


def _solve_arm_ik_matched(
    side: str,
    world: dict[str, np.ndarray],
    target_wrist: np.ndarray,
    pole_hint: np.ndarray,
    wrist_bind_rot: np.ndarray,
    forearm_twist_share: float,
    extra_ua_twist_deg: float,
    extra_fa_twist_deg: float,
) -> tuple[dict[str, np.ndarray], float]:
    """2-bone arm IK with endpoint-matched upper-arm and forearm axial twist for C1-smooth endpoints."""
    result, reach = solve_arm_ik(side, world, target_wrist, pole_hint, wrist_bind_rot, forearm_twist_share)
    b_sh, b_el, b_wr = f"{side}_Biceps", f"{side}_Forearm", f"{side}_Wrist"
    if abs(extra_ua_twist_deg) > 1e-4:
        ua_axis_world = result[b_el][:3, 3] - result[b_sh][:3, 3]
        result[b_sh][:3, :3] = _axis_angle(ua_axis_world, math.radians(extra_ua_twist_deg)) @ result[b_sh][:3, :3]
    if abs(extra_fa_twist_deg) > 1e-4:
        fa_axis_world = result[b_wr][:3, 3] - result[b_el][:3, 3]
        result[b_el][:3, :3] = _axis_angle(fa_axis_world, math.radians(extra_fa_twist_deg)) @ result[b_el][:3, :3]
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
    # Effective right yaw = 0.50*3.5 + 0.75*5.5 + 1.00*7.5 = 13.4 deg at torso_w=1.0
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

    yaw_deg = 11.0 * head_hip_w
    pitch_deg = 8.0 * head_hip_w
    r_neck = _rx(-math.radians(0.40 * yaw_deg)) @ _rz(-math.radians(0.40 * pitch_deg))
    r_head = _rx(-math.radians(0.60 * yaw_deg)) @ _rz(-math.radians(0.60 * pitch_deg))
    out["C_Neck"] = (quaternion(_m4(r_neck, z3)), z3)
    out["C_Head"] = (quaternion(_m4(r_head, z3)), z3)

    out["L_Clavicle"] = (l_clav_idle_q, z3)
    r_clav_base_q = _slerp(r_clav_idle_q, r_clav_held_q, r_held_w)
    r_r_extra = _rz(-math.radians(6.0 * right_retract_w)) @ _ry(math.radians(2.0 * right_retract_w))
    r_r_clav = _quat_to_rot(r_clav_base_q) @ r_r_extra
    out["R_Clavicle"] = (quaternion(_m4(r_r_clav, z3)), z3)
    return out


def plan_clip(
    name: str,
    sk: Skeleton,
    idle_deltas: dict[str, tuple[np.ndarray, np.ndarray]],
    held_r_deltas: dict[str, tuple[np.ndarray, np.ndarray]],
    cupped_r_fingers: dict[str, tuple[np.ndarray, np.ndarray]],
    rest_in_hips: np.ndarray,
    clip_in_hips: np.ndarray,
):
    """Build all 28 frames of animated-carabiner side-waist clip/drop & pull-unclip motion."""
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
    rest_helmet = hips_bind @ rest_in_hips
    clip_helmet = hips_bind @ clip_in_hips

    ao_held = w_held[CARRIER]
    r_wrist_held = w_held["R_Wrist"]
    grip_held = np.linalg.inv(ao_held) @ r_wrist_held
    grip_rest = contact_grip_in_helmet(rest_helmet)
    r_wrist_rest = rest_helmet @ grip_rest
    r_wrist_idle = w_idle["R_Wrist"]

    r_palm_held_h = (grip_held @ np.append(PALM_IN_WRIST, 1.0))[:3]
    r_z_held_h = grip_held[:3, 2]
    r_z_rest_h = grip_rest[:3, 2]

    def pivoted_grip(roll_deg: float) -> np.ndarray:
        """Pure gravity pivot around palm normal at the exact held contact point (0.0 mm palm slide!)."""
        if abs(roll_deg) < 1e-6:
            return grip_held
        r_piv = _axis_angle(r_z_held_h, math.radians(roll_deg))
        r_g = r_piv @ grip_held[:3, :3]
        t_g = r_palm_held_h - r_g @ PALM_IN_WRIST
        return _m4(r_g, t_g)

    grip_clip = pivoted_grip(CLIP_PALM_PIVOT_DEG)
    r_wrist_clip = clip_helmet @ grip_clip

    def eval_2link_world(q_rad: tuple[float, float, float, float, float]) -> np.ndarray:
        so, st, ho, ht, htw = q_rad
        h_hips, _ = constellation_tether_helmet_in_hips(
            (math.degrees(ho), math.degrees(ht), math.degrees(htw)),
            (math.degrees(so), math.degrees(st)),
        )
        return hips_bind @ h_hips

    # Exact C1 release velocity at STOW_CLIP_FRAME (F20) & 1-frame overlap pose (F21) moving in lockstep with physics!
    q_clip_rad = (
        math.radians(CLIP_STRAP_OUT_DEG),
        math.radians(CLIP_STRAP_TAN_DEG),
        math.radians(CLIP_HELM_OUT_DEG),
        math.radians(CLIP_HELM_TAN_DEG),
        math.radians(CLIP_HELM_TWIST_DEG),
    )
    eps = 1e-4
    q_plus = tuple(q_clip_rad[i] + eps * CLIP_RELEASE_VEL_RAD_S[i] for i in range(5))
    q_minus = tuple(q_clip_rad[i] - eps * CLIP_RELEASE_VEL_RAD_S[i] for i in range(5))
    m_plus = eval_2link_world(q_plus)
    m_minus = eval_2link_world(q_minus)
    v_clip_world = (m_plus[:3, 3] - m_minus[:3, 3]) / (2.0 * eps)
    w_clip_body = (_so3_log(clip_helmet[:3, :3].T @ m_plus[:3, :3]) - _so3_log(clip_helmet[:3, :3].T @ m_minus[:3, :3])) / (2.0 * eps)
    q_f21_rad, _ = step_2link_pendulum(q_clip_rad, CLIP_RELEASE_VEL_RAD_S, 1.0 / 30.0)
    clip_overlap_helmet = eval_2link_world(q_f21_rad)

    # Exact C1 fly-through velocity at UNSTOW_UNCLIP_FRAME (F21) so unstow NEVER stops mid-pull!
    unstow_pull_dur = float(UNSTOW_UNCLIP_FRAME - UNSTOW_GRAB_FRAME) / 30.0
    unstow_exit_slope = 1.15  # du/ds at s=1: continuous forward-upward momentum through unclip!
    u_dot_unclip = unstow_exit_slope / unstow_pull_dur
    q_rest_rad = (math.radians(11.0), 0.0, 0.0, 0.0, 0.0)
    q_unclip_vel = tuple((q_clip_rad[i] - q_rest_rad[i]) * u_dot_unclip for i in range(5))
    mu_plus = eval_2link_world(tuple(q_clip_rad[i] + eps * q_unclip_vel[i] for i in range(5)))
    mu_minus = eval_2link_world(tuple(q_clip_rad[i] - eps * q_unclip_vel[i] for i in range(5)))
    v_unclip_world = (mu_plus[:3, 3] - mu_minus[:3, 3]) / (2.0 * eps)
    w_unclip_body = (_so3_log(clip_helmet[:3, :3].T @ mu_plus[:3, :3]) - _so3_log(clip_helmet[:3, :3].T @ mu_minus[:3, :3])) / (2.0 * eps)

    def pull_wrist_on_shell(ao: np.ndarray, g_t: float) -> np.ndarray:
        """Smoothly blend right palm from rest grab (g_t=0) -> grip_clip (g_t=1) during F11..F21 pull."""
        if g_t <= 1e-6:
            return ao @ grip_rest
        if g_t >= 1.0 - 1e-6:
            return ao @ grip_clip
        r_palm_clip_h = (grip_clip @ np.append(PALM_IN_WRIST, 1.0))[:3]
        r_z_clip_h = grip_clip[:3, 2]
        palm_h = SHELL_CENTER_H + _slerp_vec(
            R_PALM_CONTACT_H - SHELL_CENTER_H, r_palm_clip_h - SHELL_CENTER_H, g_t
        )
        z_h = unit(_slerp_vec(r_z_rest_h, r_z_clip_h, g_t))
        z_w = unit(ao[:3, :3] @ z_h)
        x_t = _slerp_vec(r_wrist_rest[:3, 0], r_wrist_clip[:3, 0], g_t)
        x_w = unit(x_t - z_w * float(x_t @ z_w))
        y_w = np.cross(z_w, x_w)
        r_wr = np.column_stack([x_w, y_w, z_w])
        palm_w = (ao @ np.append(palm_h, 1.0))[:3]
        return _m4(r_wr, palm_w - r_wr @ PALM_IN_WRIST)

    hand_clear_w = np.array([0.88, 0.30, 0.14])
    hip_clear_w = np.array([0.85, -0.15, 0.12])
    l_clav_idle_q = base_idle_deltas["L_Clavicle"][0]
    r_clav_idle_q = base_idle_deltas["R_Clavicle"][0]
    r_clav_held_q = base_held_deltas["R_Clavicle"][0]

    contact_target = clip_helmet if name == "helmet_held_to_stow" else rest_helmet
    num_frames = STOW_FRAMES if name == "helmet_held_to_stow" else UNSTOW_FRAMES
    stow_approach_dur = float(STOW_CLIP_FRAME) / 30.0
    unstow_lift_dur = float(num_frames - 1 - UNSTOW_UNCLIP_FRAME) / 30.0

    # Hand follow-through velocity at F18 release: peels briskly outward-down off the moving rim
    # so the glove clears the helmet cheek cleanly on F19..F22 with generous daylight.
    r_wr_rel_vel = np.array([0.42, 0.14, -0.16], dtype=float)

    plan = []
    for f in range(num_frames):
        if name == "helmet_held_to_stow":
            # === STOW (F00..F27, C1 fly-through clip at F16, moving overlap at F17, organic follow-through!) ===
            # Subtle offset torso/shoulder lead-follow: leads by ~1f on approach, settles smoothly after release.
            if f <= STOW_CLIP_FRAME + 2:
                torso_w = 0.80 * smoothstep(f / float(STOW_CLIP_FRAME - 1))
            else:
                torso_w = 0.80 * (1.0 - smoothstep((f - (STOW_CLIP_FRAME + 2.0)) / float(num_frames - 1 - (STOW_CLIP_FRAME + 2.0))))

            right_retract_w = 0.72 * smoothstep((f - 1.0) / float(STOW_CLIP_FRAME - 2)) * (1.0 - smoothstep((f - (STOW_CLIP_FRAME + 1.0)) / 9.0))
            head_hip_w = 0.72 * smoothstep((f - 1.0) / float(STOW_CLIP_FRAME - 2)) * (1.0 - smoothstep((f - (STOW_CLIP_FRAME + 1.0)) / 9.0))
            r_held_w = 1.0 - 0.65 * smoothstep((f - 2.0) / float(STOW_CLIP_FRAME - 2))
            if f > STOW_CLIP_FRAME:
                r_held_w = 0.35 * (1.0 - smoothstep((f - float(STOW_CLIP_FRAME)) / 9.0))
            # Fingers begin uncurling gently right across F16..F21 as the hand lets go of the rim!
            r_grip_w = 1.0 - smoothstep((f - (STOW_CLIP_FRAME - 0.5)) / 4.5)
            r_contact_blend = smoothstep((f - 2.0) / float(STOW_CLIP_FRAME - 2)) * (1.0 - smoothstep((f - (STOW_CLIP_FRAME + 1.0)) / 9.0))
            r_held_ik_w = 1.0 - smoothstep(f / float(STOW_CLIP_FRAME))
            r_idle_ik_w = smoothstep((f - float(STOW_CLIP_FRAME)) / float(num_frames - 1 - STOW_CLIP_FRAME))

            if f == 0:
                ao = ao_held.copy()
                r_wr = r_wrist_held.copy()
                r_on_shell = True
            elif f <= STOW_CLIP_FRAME:
                # ONE continuous C1 SE(3) Hermite arc accelerating smoothly through F00..F16 into exact 1g pendulum velocity!
                s = f / float(STOW_CLIP_FRAME)
                ao = _se3_hermite(
                    ao_held, z3, z3, clip_helmet, v_clip_world, w_clip_body,
                    s, stow_approach_dur, 0.022 * hip_clear_w,
                )
                # Hold exact grip_held during early blend (F00..F02), then smooth gravity pivot in palm to F16 (0.0 mm slide!).
                piv_w = smoothstep((f - 2.0) / float(STOW_CLIP_FRAME - 2.0))
                r_wr = ao @ pivoted_grip(CLIP_PALM_PIVOT_DEG * piv_w)
                r_on_shell = True
            elif f < num_frames - 1:
                # Organic follow-through hand release (F21..F30): Hermite out of clip wrist with outward-forward peel!
                t_rel = (f - float(STOW_CLIP_FRAME)) / float(num_frames - 1 - STOW_CLIP_FRAME)
                rel_dur = float(num_frames - 1 - STOW_CLIP_FRAME) / 30.0
                h00 = 2.0 * t_rel**3 - 3.0 * t_rel**2 + 1.0
                h10 = t_rel**3 - 2.0 * t_rel**2 + t_rel
                h01 = -2.0 * t_rel**3 + 3.0 * t_rel**2
                wr_p = h00 * r_wrist_clip[:3, 3] + h10 * (rel_dur * r_wr_rel_vel) + h01 * r_wrist_idle[:3, 3]
                wr_p = wr_p + (0.092 * math.sin(math.pi * t_rel)) * hand_clear_w
                wr_q = _slerp(quaternion(r_wrist_clip), quaternion(r_wrist_idle), smoothstep(t_rel))
                r_wr = transform(wr_q, wr_p)
                if f == STOW_CLIP_FRAME + 1:
                    # 1-frame moving overlap (F21 = osf.prop.destroy): stays in EXACT lockstep with live pendulum step!
                    ao = clip_overlap_helmet.copy()
                else:
                    rel_end = np.linalg.inv(r_wrist_clip) @ clip_helmet
                    ao = r_wr @ _interp_m4(rel_end, np.eye(4), smoothstep(t_rel))
                r_on_shell = False
            else:
                ao = w_idle[CARRIER].copy()
                r_wr = r_wrist_idle.copy()
                r_on_shell = False

            exact_r_endpoint = (f in (0, num_frames - 1))
        else:
            # === UNSTOW (F00..F33, grab F11 -> continuous pull on carabiner -> fly-through unclip F21 -> lift F33!) ===
            if f <= UNSTOW_GRAB_FRAME:
                torso_w = 0.90 * smoothstep(f / float(UNSTOW_GRAB_FRAME))
            elif f <= UNSTOW_UNCLIP_FRAME:
                torso_w = 0.90 - 0.12 * smoothstep((f - UNSTOW_GRAB_FRAME) / float(UNSTOW_UNCLIP_FRAME - UNSTOW_GRAB_FRAME))
            else:
                torso_w = 0.78 * (1.0 - smoothstep((f - UNSTOW_UNCLIP_FRAME) / float(num_frames - 1 - UNSTOW_UNCLIP_FRAME)))

            right_retract_w = 0.85 * smoothstep(f / float(UNSTOW_GRAB_FRAME)) * (1.0 - smoothstep((f - 18.0) / 14.0))
            head_hip_w = 0.85 * smoothstep(f / 10.0) * (1.0 - smoothstep((f - 18.0) / 14.0))
            r_held_w = smoothstep((f - 12.0) / 16.0)
            r_grip_w = smoothstep((f - 6.0) / 5.0)
            r_contact_blend = smoothstep(f / float(UNSTOW_GRAB_FRAME)) * (1.0 - smoothstep((f - 20.0) / 12.0))
            r_idle_ik_w = 1.0 - smoothstep(f / float(UNSTOW_GRAB_FRAME))
            r_held_ik_w = smoothstep((f - float(UNSTOW_UNCLIP_FRAME)) / float(num_frames - 1 - UNSTOW_UNCLIP_FRAME))

            if f == 0:
                ao = w_idle[CARRIER].copy()
                r_wr = r_wrist_idle.copy()
                r_on_shell = False
            elif f < UNSTOW_GRAB_FRAME:
                u = smoothstep((f / float(UNSTOW_GRAB_FRAME)) ** 1.05)
                r_wr = _interp_m4(r_wrist_idle, r_wrist_rest, u)
                r_wr[:3, 3] += 0.048 * math.sin(math.pi * u) * hand_clear_w
                rel_11 = np.linalg.inv(r_wrist_rest) @ rest_helmet
                ao = r_wr @ _interp_m4(np.eye(4), rel_11, smoothstep((f - 5.0) / 5.0))
                r_on_shell = False
            elif f == UNSTOW_GRAB_FRAME:
                ao = rest_helmet.copy()
                r_wr = r_wrist_rest.copy()
                r_on_shell = True
            elif f <= UNSTOW_UNCLIP_FRAME:
                # Fly-through cubic pull ON the carabiner strap (0 -> +38 deg): u'(0)=0, u'(1)=1.15 (ZERO stop at F21!).
                s = (f - UNSTOW_GRAB_FRAME) / float(UNSTOW_UNCLIP_FRAME - UNSTOW_GRAB_FRAME)
                u = (3.0 - unstow_exit_slope) * s * s + (unstow_exit_slope - 2.0) * s * s * s
                q_now = tuple(q_rest_rad[i] * (1.0 - u) + q_clip_rad[i] * u for i in range(5))
                ao = eval_2link_world(q_now)
                r_wr = pull_wrist_on_shell(ao, smoothstep(s))
                r_on_shell = True
            elif f < num_frames - 1:
                # Post-unclip (F21..F33): C1-matched SE(3) Hermite lift straight into helmet_hold (0.0 mm palm slide!).
                s = (f - UNSTOW_UNCLIP_FRAME) / float(num_frames - 1 - UNSTOW_UNCLIP_FRAME)
                ao = _se3_hermite(
                    clip_helmet, v_unclip_world, w_unclip_body, ao_held, z3, z3,
                    s, unstow_lift_dur, 0.024 * hip_clear_w,
                )
                piv_w = 1.0 - smoothstep(s)
                r_wr = ao @ pivoted_grip(CLIP_PALM_PIVOT_DEG * piv_w)
                r_on_shell = True
            else:
                ao = ao_held.copy()
                r_wr = r_wrist_held.copy()
                r_on_shell = True

            exact_r_endpoint = (f in (0, num_frames - 1))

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
            r_idle_ik_w=r_idle_ik_w,
            r_held_ik_w=r_held_ik_w,
            upper_deltas=upper_deltas,
            finger_deltas=finger_deltas,
            exact_r_endpoint=exact_r_endpoint,
        ))

    return plan, base_idle_deltas, base_held_deltas, contact_target, clip_helmet


def _pole_r_matched(
    pole_idle: np.ndarray,
    pole_held: np.ndarray,
    rear_pole: np.ndarray,
    r_idle_ik_w: float,
    r_held_ik_w: float,
) -> np.ndarray:
    if r_idle_ik_w > 1e-6:
        return unit(_slerp_vec(rear_pole, pole_idle, r_idle_ik_w))
    if r_held_ik_w > 1e-6:
        return unit(_slerp_vec(rear_pole, pole_held, r_held_ik_w))
    return rear_pole


def build(
    name: str,
    out: Path,
    api: Calumi,
    sk: Skeleton,
    rig: Path,
    importer: Path,
    rest_in_hips: np.ndarray,
    clip_in_hips: np.ndarray,
    idle_tracks: dict[str, dict],
    hold_tracks: dict[str, dict],
    h2h_tracks: dict[str, dict],
    template_blocks: list[dict],
) -> dict:
    idle_deltas = extract_frame_deltas(idle_tracks, 24)
    held_r_deltas = extract_frame_deltas(hold_tracks, 0)
    h2h_63 = extract_frame_deltas(h2h_tracks, 63)
    cupped_r_fingers = {k: h2h_63[k] for k in h2h_63 if k.startswith(R_FINGER_PREFIXES)}

    plan, base_idle_deltas, base_held_deltas, contact_target, clip_helmet = plan_clip(
        name, sk, idle_deltas, held_r_deltas, cupped_r_fingers, rest_in_hips, clip_in_hips,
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

    w_idle_ref = pose_upperbody_runtime(sk, base_idle_deltas)
    w_held_ref = pose_upperbody_runtime(sk, base_held_deltas)
    held_seed_deltas = dict(base_idle_deltas)
    held_seed_deltas["R_Clavicle"] = base_held_deltas["R_Clavicle"]
    w_held_seed = pose_upperbody_runtime(sk, held_seed_deltas)

    fa_share = 0.75
    pole_idle, ua_tw_idle, fa_tw_idle = _measure_arm_twist_residuals(
        "R", w_idle_ref, w_idle_ref, r_wrist_bind_rot, fa_share,
    )
    pole_held, ua_tw_held, fa_tw_held = _measure_arm_twist_residuals(
        "R", w_held_seed, w_held_ref, r_wrist_bind_rot, fa_share,
    )
    rear_pole = unit(np.array([0.74, -0.64, -0.10]))

    stats = dict(
        maxRightReach=0.0,
        minRightElbowDeg=180.0,
        maxRightWristRelDeg=0.0,
        maxRightWristBendDeg=0.0,
        minForearmClearCm=99.0,
        maxRightPalmDist=0.0, minRightPalmDist=9.0,
        minRightPalmDot=1.0,
        maxHelmetStepDeg=0.0,
        maxHelmetSpeedMps=0.0,
        minThighPalmClearCm=99.0,
        minThighFingerClearCm=99.0,
        firstStepMaxArmDeg=0.0,
        lastStepMaxArmDeg=0.0,
    )

    r_thigh_p0 = w_idle_ref["R_Thigh"][:3, 3] - w_idle_ref["C_Hips"][:3, 3]
    r_thigh_p1 = w_idle_ref["R_Calf"][:3, 3] - w_idle_ref["C_Hips"][:3, 3]
    r_thigh_seg = r_thigh_p1 - r_thigh_p0
    r_thigh_seg_sq = float(np.dot(r_thigh_seg, r_thigh_seg))

    def _thigh_clear_cm(pt_world: np.ndarray, hips_pos: np.ndarray) -> float:
        rel = pt_world - hips_pos
        t = max(0.0, min(1.0, float((rel - r_thigh_p0) @ r_thigh_seg / r_thigh_seg_sq)))
        return float(np.linalg.norm(rel - (r_thigh_p0 + t * r_thigh_seg))) * 100.0

    num_frames = len(plan)
    solved_worlds: list[dict[str, np.ndarray]] = []
    prev_ao_rot = None
    prev_shell_pos = None
    for item in plan:
        f = item["frame"]
        frame_deltas = dict(base_idle_deltas)
        frame_deltas.update(item["upper_deltas"])
        frame_deltas.update(item["finger_deltas"])

        world = pose_upperbody_runtime(sk, frame_deltas)

        pole = _pole_r_matched(pole_idle, pole_held, rear_pole, item["r_idle_ik_w"], item["r_held_ik_w"])
        ua_tw = ua_tw_idle * item["r_idle_ik_w"] + ua_tw_held * item["r_held_ik_w"]
        fa_tw = fa_tw_idle * item["r_idle_ik_w"] + fa_tw_held * item["r_held_ik_w"]
        r_adj, r_ratio = _solve_arm_ik_matched(
            "R", world, item["r_wr"], pole, r_wrist_bind_rot, fa_share, ua_tw, fa_tw,
        )
        for b in R_ARM:
            world[b] = r_adj[b]

        if item["exact_r_endpoint"]:
            ref_end = w_held_ref if ((name == "helmet_held_to_stow") == (f == 0)) else w_idle_ref
            for b in R_ARM:
                d_end = np.linalg.inv(ref_end[b]) @ world[b]
                if float(np.linalg.norm(d_end[:3, 3])) > 1e-4 or rotation_error(d_end) > 0.05:
                    raise ValueError(
                        f"{name} F{f} {b} endpoint IK residual too large: "
                        f"pos={float(np.linalg.norm(d_end[:3, 3]))*1000:.3f}mm rot={rotation_error(d_end):.3f}deg"
                    )

        world[CARRIER] = item["ao"].copy()
        solved_worlds.append(world)

        stats["maxRightReach"] = max(stats["maxRightReach"], r_ratio)
        el = world["R_Forearm"][:3, 3]
        wrp = world["R_Wrist"][:3, 3]
        sh_b = world["R_Biceps"][:3, 3]
        v1, v2 = sh_b - el, wrp - el
        ed = math.degrees(math.acos(max(-1.0, min(1.0, float(v1 @ v2 / (np.linalg.norm(v1) * np.linalg.norm(v2)))))))
        stats["minRightElbowDeg"] = min(stats["minRightElbowDeg"], ed)
        wl = r_wrist_bind_inv @ np.linalg.inv(world["R_Forearm"]) @ world["R_Wrist"]
        stats["maxRightWristRelDeg"] = max(stats["maxRightWristRelDeg"], rotation_error(wl))
        r_fa = unit(wrp - el)
        bend = math.degrees(math.acos(max(-1.0, min(1.0, float(r_fa @ world["R_Wrist"][:3, 0])))))
        stats["maxRightWristBendDeg"] = max(stats["maxRightWristBendDeg"], bend)

        hips_pos = world["C_Hips"][:3, 3]
        palm_w_all = (world["R_Wrist"] @ np.append(PALM_IN_WRIST, 1.0))[:3]
        fing_w_all = (world["R_Wrist"] @ np.array([0.14, 0.0, -0.02, 1.0]))[:3]
        stats["minThighPalmClearCm"] = min(stats["minThighPalmClearCm"], _thigh_clear_cm(palm_w_all, hips_pos))
        stats["minThighFingerClearCm"] = min(stats["minThighFingerClearCm"], _thigh_clear_cm(fing_w_all, hips_pos))

        ao = item["ao"]
        if item["r_on_shell"]:
            c_w = (ao @ np.append(SHELL_CENTER_H, 1.0))[:3]
            p_w = (world["R_Wrist"] @ np.append(PALM_IN_WRIST, 1.0))[:3]
            d = float(np.linalg.norm(p_w - c_w))
            dot = float(np.dot(-world["R_Wrist"][:3, 2], unit(c_w - p_w)))
            stats["maxRightPalmDist"] = max(stats["maxRightPalmDist"], d)
            stats["minRightPalmDist"] = min(stats["minRightPalmDist"], d)
            stats["minRightPalmDot"] = min(stats["minRightPalmDot"], dot)
            tp = max(0.0, min(1.0, float((c_w - el) @ (wrp - el) / np.dot(wrp - el, wrp - el))))
            fc = float(np.linalg.norm(c_w - (el + tp * (wrp - el)))) * 100.0
            stats["minForearmClearCm"] = min(stats["minForearmClearCm"], fc)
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
                if f in (0, num_frames - 1):
                    blk["rotationSequence"].append({"frame": f, "value": q_s.tolist()})
            elif bn in ("Weapon", "WeaponLeft", "R_HandIk", "L_HandIk"):
                q_s, t_s = base_idle_deltas[bn]
                if f in (0, num_frames - 1):
                    blk["rotationSequence"].append({"frame": f, "value": q_s.tolist()})
                    blk["translationSequence"].append({"frame": f, "value": t_s.tolist()})
            else:
                if f in (0, num_frames - 1):
                    blk["rotationSequence"].append({"frame": f, "value": q_id_list})
                    if bn in ("COM", "C_Hips", "C_Spine"):
                        blk["translationSequence"].append({"frame": f, "value": z3_list})

    target = out / f"{name}.af"
    encode(api, list(blocks_by_name.values()), rig, len(sk.bones), target, name=name)

    dec_after = api.decode(target, rig, out / f"{name}.decoded.json")
    after_tracks = {b["boneName"]: b for b in dec_after["animationBlocks"]}
    contact_frames = STOW_CONTACT_FRAMES if name == "helmet_held_to_stow" else (UNSTOW_GRAB_FRAME,)
    errors = dict(
        rWristM=0.0, rWristDeg=0.0, carrierM=0.0, carrierDeg=0.0,
        contactM=0.0, contactDeg=0.0, endpointM=0.0, endpointDeg=0.0,
    )
    for f in range(num_frames):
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
            dc = np.linalg.inv(contact_target) @ pose[CARRIER]
            errors["contactM"] = max(errors["contactM"], float(np.linalg.norm(dc[:3, 3])))
            errors["contactDeg"] = max(errors["contactDeg"], rotation_error(dc))
        if name == "helmet_stow_to_held" and f == UNSTOW_UNCLIP_FRAME:
            du = np.linalg.inv(clip_helmet) @ pose[CARRIER]
            errors["contactM"] = max(errors["contactM"], float(np.linalg.norm(du[:3, 3])))
            errors["contactDeg"] = max(errors["contactDeg"], rotation_error(du))
        if f in (0, num_frames - 1):
            for bn in ("C_Chest", "L_Wrist", "R_Biceps", "R_Forearm", "R_Wrist", CARRIER):
                de = np.linalg.inv(ref[bn]) @ pose[bn]
                errors["endpointM"] = max(errors["endpointM"], float(np.linalg.norm(de[:3, 3])))
                errors["endpointDeg"] = max(errors["endpointDeg"], rotation_error(de))

    def _max_arm_step_deg(fa: int, fb: int) -> float:
        da = extract_frame_deltas(after_tracks, fa)
        db = extract_frame_deltas(after_tracks, fb)
        worst = 0.0
        for bn in R_ARM:
            qa, qb = da[bn][0], db[bn][0]
            dot = min(1.0, abs(float(np.dot(qa, qb))))
            worst = max(worst, math.degrees(2.0 * math.acos(dot)))
        return worst

    stats["firstStepMaxArmDeg"] = _max_arm_step_deg(0, 1)
    stats["lastStepMaxArmDeg"] = _max_arm_step_deg(num_frames - 2, num_frames - 1)

    limits = dict(
        rWristM=0.0015, rWristDeg=0.25, carrierM=0.0015, carrierDeg=0.50,
        contactM=0.0015, contactDeg=0.25, endpointM=0.0015, endpointDeg=0.25,
    )
    if any(v > limits[k] for k, v in errors.items()):
        raise ValueError(f"{name}: encoded motion outside tolerance: {errors}")
    if stats["firstStepMaxArmDeg"] > 10.0 or stats["lastStepMaxArmDeg"] > 10.0:
        raise ValueError(
            f"{name}: endpoint right-arm step too large: "
            f"first={stats['firstStepMaxArmDeg']:.2f}deg last={stats['lastStepMaxArmDeg']:.2f}deg"
        )
    if stats["minThighPalmClearCm"] < 14.0 or stats["minThighFingerClearCm"] < 14.0:
        raise ValueError(
            f"{name}: right hand clips thigh: "
            f"palm={stats['minThighPalmClearCm']:.1f}cm fingers={stats['minThighFingerClearCm']:.1f}cm"
        )

    imported = subprocess.run([str(importer), str(target), str(rig)], capture_output=True, text=True, check=True)
    (out / f"{name}.native-import.txt").write_text(imported.stdout)
    return dict(
        sourceSHA256=SOURCES[name],
        outputSHA256=hashlib.sha256(target.read_bytes()).hexdigest(),
        frameCount=num_frames,
        durationSeconds=round((num_frames - 1) / 30.0, 4),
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
    parser.set_defaults(
        rig=Path(os.environ.get("SUIT_AF_RIG", ROOT / "authoring/local/human_skeleton.rig")),
        tools=Path(os.environ.get("SUIT_AF_TOOLS", ROOT.parent / "Tools/glb2af/tools")),
        calumi=Path(os.environ.get("SUIT_CALUMI", ROOT.parent / "Tools/sf_animation_io/CALUMI.Animation.dll")),
    )
    args = parser.parse_args()

    out = args.output.resolve()
    (out / "before").mkdir(parents=True, exist_ok=True)
    rig = args.rig.resolve()
    sk, api = Skeleton.read(rig, args.tools), Calumi(args.calumi.resolve())
    rest_in_hips, loaded_rest_out = constellation_tether_helmet_in_hips()
    clip_in_hips, _ = constellation_tether_helmet_in_hips(
        (CLIP_HELM_OUT_DEG, CLIP_HELM_TAN_DEG, CLIP_HELM_TWIST_DEG),
        (CLIP_STRAP_OUT_DEG, CLIP_STRAP_TAN_DEG),
    )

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
        tetherTarget="Constellation Candidate B (animated-carabiner side-waist clip/drop & pull-unclip)",
        loadedRestOutDegrees=round(math.degrees(loaded_rest_out), 3),
        clipStrapDegrees=[CLIP_STRAP_OUT_DEG, CLIP_STRAP_TAN_DEG],
        clipHelmDegrees=[CLIP_HELM_OUT_DEG, CLIP_HELM_TAN_DEG, CLIP_HELM_TWIST_DEG],
        helmetInHips=rest_in_hips.tolist(),
        clipHelmetInHips=clip_in_hips.tolist(),
        reference="upperBody feathered spine over neutral C_Hips",
        clips={
            name: build(
                name, out, api, sk, rig, args.importer.resolve(),
                rest_in_hips, clip_in_hips, idle_tracks, hold_tracks, h2h_tracks, template_blocks,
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
