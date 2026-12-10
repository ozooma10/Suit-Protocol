"""Author single-clip continuous stowed-to-head equip animations (Belt Clip & Tucked, Lin & Heller).

Replaces the two-stage `stow_to_held -> 0.4s OSF crossfade -> 12f frozen lead -> held_to_head`
flow (which visibly stopped at the right waist and hesitated at the front chest) with ONE
unbroken, C1-continuous, velocity-matched hip-to-head equip clip per route:

- helmet_stowed_to_head.af (182f; Belt Clip Lin):
    F00..F21 identical to helmet_stow_to_held.af (grab F11, carabiner pull, fly-through unclip F21),
    with subtle left-arm anticipation from F18; F21..F42 exact C1 SE(3) sweeping arc directly into
    Lin F25 (offset +17, zero waist stop, left-hand mid-air catch at F37, smooth right-palm shell
    glide); F42..F181 exact Lin lift, clearance arc, seat (F88), adjustment, and return.

- helmet_stowed_to_head_heller.af (144f; Belt Clip Heller):
    F00..F21 identical carabiner pickup/unclip; F21..F42 exact C1 SE(3) sweep directly into
    Heller F33 (offset +9); F42..F143 exact Heller lift, clearance, seat (F82), and collar latch.

- helmet_stowed_to_head_tucked.af (177f; Classic Tucked Lin):
    F00..F15 right-arm tucked rear-right hip pickup (grab F15, exact fit_helmet_hip placement);
    F15..F37 continuous outward-upward SE(3) sweep directly into Lin F25 (offset +12);
    F37..F176 exact Lin lift, seat (F83), and finish.

- helmet_stowed_to_head_heller_tucked.af (139f; Classic Tucked Heller):
    F00..F15 tucked hip pickup (grab F15); F15..F37 continuous sweep into Heller F33 (offset +4);
    F37..F138 exact Heller lift, seat (F77), and finish.

All four clips preserve the exact source equip tail from `src_splice` onward so seated head
alignment (< 0.25 mm), face/hair clearance, and runtime GripMotion::ApplyEquip fits apply
directly via constant frame offset with zero grip-library duplication.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import subprocess

import numpy as np

from af_motion import CHANNELS, Calumi, ROOT, Skeleton, add_motion_arguments, encode, sample
from fit_helmet_hip import placement as tucked_hip_placement
from fit_helmet_tether import (
    CARRIER,
    CLIP_HELM_OUT_DEG,
    CLIP_HELM_TAN_DEG,
    CLIP_HELM_TWIST_DEG,
    CLIP_STRAP_OUT_DEG,
    CLIP_STRAP_TAN_DEG,
    PALM_IN_WRIST,
    SHELL_CENTER_H,
    UNSTOW_GRAB_FRAME,
    UNSTOW_UNCLIP_FRAME,
    _axis_angle,
    _interp_m4,
    _is_upperbody_bone,
    _m4,
    _slerp,
    _slerp_vec,
    _so3_exp,
    _so3_log,
    _twist_deg_about,
    constellation_tether_helmet_in_hips,
    extract_frame_deltas,
    pose_upperbody_runtime,
    solve_arm_ik,
)
from refine_helmet_clearance import unit_axis as unit
from rigid_math import quaternion, rotation_error, smoothstep, transform

ANIMATIONS = ROOT / "dist/OSF/SuitProtocol/Animations"
ARM_BONES = ("L_Biceps", "L_Forearm", "L_Wrist", "R_Biceps", "R_Forearm", "R_Wrist")
L_ARM = ("L_Biceps", "L_Forearm", "L_Wrist")
R_ARM = ("R_Biceps", "R_Forearm", "R_Wrist")
TUCKED_GRAB_FRAME = 15

# Single source of truth for the four continuous equip clips.
# Keep frame offsets aligned with build_variation_scenes.py, HelmetGripRuntime.cpp, and StarfieldRuntime.cpp.
SPECS = (
    dict(
        name="helmet_stowed_to_head",
        mode="belt",
        family="lin",
        prefixClip="helmet_stow_to_held",
        equipClip="helmet_held_to_head",
        prefixEnd=UNSTOW_UNCLIP_FRAME,  # F21
        grabFrame=UNSTOW_GRAB_FRAME,    # F11
        srcSplice=25,                   # Lin F25 (rising 1.13 m/s, pre-carryBase)
        sweepFrames=21,                 # F21 -> F42 (0.70 s)
        arcVec=(0.14, 0.07, 0.03),
        arcSkew=0.15,
        lCatchS=0.78,
        lLeadFrames=3,
    ),
    dict(
        name="helmet_stowed_to_head_heller",
        mode="belt",
        family="heller",
        prefixClip="helmet_stow_to_held",
        equipClip="helmet_held_to_head_heller",
        prefixEnd=UNSTOW_UNCLIP_FRAME,  # F21
        grabFrame=UNSTOW_GRAB_FRAME,    # F11
        srcSplice=33,                   # Heller F33 (rising 0.81 m/s)
        sweepFrames=21,                 # F21 -> F42 (0.70 s)
        arcVec=(0.14, 0.07, 0.03),
        arcSkew=0.15,
        lCatchS=0.78,
        lLeadFrames=3,
    ),
    dict(
        name="helmet_stowed_to_head_tucked",
        mode="tucked",
        family="lin",
        prefixClip="helmet_stow_to_held_tucked",
        equipClip="helmet_held_to_head",
        prefixEnd=TUCKED_GRAB_FRAME,    # F15
        grabFrame=TUCKED_GRAB_FRAME,    # F15
        srcSplice=25,                   # Lin F25
        sweepFrames=22,                 # F15 -> F37 (0.73 s)
        arcVec=(0.25, 0.06, 0.03),
        arcSkew=0.45,
        lCatchS=0.78,
        lLeadFrames=3,
    ),
    dict(
        name="helmet_stowed_to_head_heller_tucked",
        mode="tucked",
        family="heller",
        prefixClip="helmet_stow_to_held_tucked",
        equipClip="helmet_held_to_head_heller",
        prefixEnd=TUCKED_GRAB_FRAME,    # F15
        grabFrame=TUCKED_GRAB_FRAME,    # F15
        srcSplice=33,                   # Heller F33
        sweepFrames=22,                 # F15 -> F37 (0.73 s)
        arcVec=(0.25, 0.06, 0.03),
        arcSkew=0.45,
        lCatchS=0.78,
        lLeadFrames=3,
    ),
)


def so3_bezier_c1(
    r0: np.ndarray,
    w0_body: np.ndarray,
    r1: np.ndarray,
    w1_body: np.ndarray,
    s: float,
    dur: float,
) -> np.ndarray:
    """Exact C1 cubic Bezier on SO(3) (Kim-Kim-Shin cumulative form)."""
    om1 = (dur / 3.0) * w0_body
    om3 = (dur / 3.0) * w1_body
    b1 = r0 @ _so3_exp(om1)
    b2 = r1 @ _so3_exp(-om3)
    om2 = _so3_log(b1.T @ b2)
    beta1 = 1.0 - (1.0 - s) ** 3
    beta2 = 3.0 * s * s - 2.0 * s * s * s
    beta3 = s * s * s
    return r0 @ _so3_exp(beta1 * om1) @ _so3_exp(beta2 * om2) @ _so3_exp(beta3 * om3)


def se3_shell_hermite_c1(
    m0: np.ndarray,
    vc0: np.ndarray,
    w0_body: np.ndarray,
    m1: np.ndarray,
    vc1: np.ndarray,
    w1_body: np.ndarray,
    s: float,
    dur: float,
    arc_vec: np.ndarray,
    arc_skew: float,
) -> np.ndarray:
    """C1-exact spline on SE(3) interpolating shell center c(s) and orientation R(s)."""
    c0 = (m0 @ np.append(SHELL_CENTER_H, 1.0))[:3]
    c1 = (m1 @ np.append(SHELL_CENTER_H, 1.0))[:3]
    h00 = 2.0 * s**3 - 3.0 * s**2 + 1.0
    h10 = s**3 - 2.0 * s**2 + s
    h01 = -2.0 * s**3 + 3.0 * s**2
    h11 = s**3 - s**2
    c = h00 * c0 + h10 * (dur * vc0) + h01 * c1 + h11 * (dur * vc1)
    bump = (math.sin(math.pi * s) ** 2) * (1.0 + arc_skew * (1.0 - 2.0 * s))
    c = c + bump * arc_vec
    r = so3_bezier_c1(m0[:3, :3], w0_body, m1[:3, :3], w1_body, s, dur)
    return _m4(r, c - r @ SHELL_CENTER_H)


def _extract_pole(world: dict[str, np.ndarray], side: str) -> np.ndarray:
    sh = world[f"{side}_Biceps"][:3, 3]
    el = world[f"{side}_Forearm"][:3, 3]
    wr = world[f"{side}_Wrist"][:3, 3]
    d = unit(wr - sh)
    p = (el - sh) - d * float((el - sh) @ d)
    return unit(p)


def _measure_forearm_twist_residual(
    side: str,
    ref_world: dict[str, np.ndarray],
    wrist_bind_rot: np.ndarray,
    forearm_twist_share: float,
) -> float:
    """Axial twist (deg) separating solve_arm_ik's default forearm roll from `ref_world`'s actual forearm roll."""
    pole = _extract_pole(ref_world, side)
    solved, _ = solve_arm_ik(side, ref_world, ref_world[f"{side}_Wrist"], pole, wrist_bind_rot, forearm_twist_share)
    b_el, b_wr = f"{side}_Forearm", f"{side}_Wrist"
    fa_axis_local = unit(solved[b_el][:3, :3].T @ (solved[b_wr][:3, 3] - solved[b_el][:3, 3]))
    return _twist_deg_about(solved[b_el][:3, :3].T @ ref_world[b_el][:3, :3], fa_axis_local)


def _solve_arm_ik_matched(
    side: str,
    world: dict[str, np.ndarray],
    target_wrist: np.ndarray,
    pole_hint: np.ndarray,
    wrist_bind_rot: np.ndarray,
    forearm_twist_share: float,
    extra_fa_twist_deg: float,
) -> tuple[dict[str, np.ndarray], float]:
    """2-bone arm IK with endpoint-matched axial forearm roll so joins have 0.0 deg forearm twist pop."""
    result, reach = solve_arm_ik(side, world, target_wrist, pole_hint, wrist_bind_rot, forearm_twist_share)
    if abs(extra_fa_twist_deg) > 1e-4:
        b_el, b_wr = f"{side}_Forearm", f"{side}_Wrist"
        fa_axis_world = result[b_wr][:3, 3] - result[b_el][:3, 3]
        result[b_el][:3, :3] = _axis_angle(fa_axis_world, math.radians(extra_fa_twist_deg)) @ result[b_el][:3, :3]
    return result, reach


def _finite_diff_vel(sk: Skeleton, tracks: dict[str, dict], frame: int) -> tuple[np.ndarray, np.ndarray]:
    wm = pose_upperbody_runtime(sk, extract_frame_deltas(tracks, frame - 1))
    w0 = pose_upperbody_runtime(sk, extract_frame_deltas(tracks, frame))
    wp = pose_upperbody_runtime(sk, extract_frame_deltas(tracks, frame + 1))
    cm = (wm[CARRIER] @ np.append(SHELL_CENTER_H, 1.0))[:3]
    cp = (wp[CARRIER] @ np.append(SHELL_CENTER_H, 1.0))[:3]
    vc = (cp - cm) * 15.0
    r0 = w0[CARRIER][:3, :3]
    w_body = (_so3_log(r0.T @ wp[CARRIER][:3, :3]) - _so3_log(r0.T @ wm[CARRIER][:3, :3])) * 15.0
    return vc, w_body


def _finite_diff_unclip_vel(sk: Skeleton, unstow_tracks: dict[str, dict]) -> tuple[np.ndarray, np.ndarray]:
    """Second-order backward difference at F21 (pure carabiner-pull exit velocity)."""
    w19 = pose_upperbody_runtime(sk, extract_frame_deltas(unstow_tracks, 19))
    w20 = pose_upperbody_runtime(sk, extract_frame_deltas(unstow_tracks, 20))
    w21 = pose_upperbody_runtime(sk, extract_frame_deltas(unstow_tracks, 21))
    c19 = (w19[CARRIER] @ np.append(SHELL_CENTER_H, 1.0))[:3]
    c20 = (w20[CARRIER] @ np.append(SHELL_CENTER_H, 1.0))[:3]
    c21 = (w21[CARRIER] @ np.append(SHELL_CENTER_H, 1.0))[:3]
    vc = (3.0 * c21 - 4.0 * c20 + c19) * 15.0
    r21 = w21[CARRIER][:3, :3]
    phi20 = _so3_log(r21.T @ w20[CARRIER][:3, :3])
    phi19 = _so3_log(r21.T @ w19[CARRIER][:3, :3])
    w_body = (-4.0 * phi20 + phi19) * 15.0
    return vc, w_body


def _solve_left_approach_wrist(
    w_idle_lw: np.ndarray,
    l_target_now: np.ndarray,
    ao_now: np.ndarray,
    u_l: float,
    l_shoulder: np.ndarray,
    a_len: float,
    b_len: float,
) -> np.ndarray:
    """Ergonomic left-wrist rise from idle to catch the left side of the incoming helmet cleanly."""
    p_idle = w_idle_lw[:3, 3]
    p_tgt = l_target_now[:3, 3]
    clear = math.sin(math.pi * u_l) * np.array([-0.065, 0.015, 0.055])
    p = p_idle * (1.0 - u_l) + p_tgt * u_l + clear

    q = _slerp(quaternion(w_idle_lw), quaternion(l_target_now), smoothstep(u_l))
    r_wr = transform(q, np.zeros(3))[:3, :3]

    c_now = (ao_now @ np.append(SHELL_CENTER_H, 1.0))[:3]
    palm = p + r_wr @ PALM_IN_WRIST
    d_shell = float(np.linalg.norm(palm - c_now))
    min_r = 0.165 * (1.0 - 0.16 * u_l)
    if d_shell < min_r and d_shell > 1e-5:
        p = p + unit(palm - c_now) * (min_r - d_shell)

    max_reach_ratio = 0.968 * (1.0 - smoothstep(u_l * 3.0)) + 0.93 * smoothstep(u_l * 3.0)
    max_d = (a_len + b_len) * max_reach_ratio
    delta = p - l_shoulder
    dist = float(np.linalg.norm(delta))
    if dist > max_d and dist > 1e-5:
        p = l_shoulder + delta * (max_d / dist)

    return _m4(r_wr, p)


def _normalize_tucked_deltas(
    deltas: dict[str, tuple[np.ndarray, np.ndarray]],
    d_idle: dict[str, tuple[np.ndarray, np.ndarray]],
) -> dict[str, tuple[np.ndarray, np.ndarray]]:
    """Tucked source uses rightArm mask; keep non-right-arm upperBody bones at clean neutral idle."""
    q_id = np.array([1.0, 0.0, 0.0, 0.0], dtype=float)
    z3 = np.zeros(3, dtype=float)
    out = dict(deltas)
    for sp in ("C_Spine", "C_Spine1", "C_Spine2", "C_Chest", "C_Neck", "C_Head"):
        out[sp] = (q_id, z3)
    for bn in list(out.keys()):
        if bn.startswith("L_") and bn in d_idle:
            out[bn] = d_idle[bn]
    return out


def build_one(
    spec: dict,
    out: Path,
    api: Calumi,
    sk: Skeleton,
    rig: Path,
    importer: Path,
    fit_head_from_ground: np.ndarray,
    prefix_tracks: dict[str, dict],
    equip_tracks: dict[str, dict],
    equip_blocks: list[dict],
    equip_frame_count: int,
    belt_rest_in_hips: np.ndarray,
    belt_clip_in_hips: np.ndarray,
) -> tuple[dict, list[dict]]:
    name = spec["name"]
    mode = spec["mode"]
    family = spec["family"]
    prefix_end = spec["prefixEnd"]
    grab_frame = spec["grabFrame"]
    src_splice = spec["srcSplice"]
    sweep_frames = spec["sweepFrames"]
    arc_vec = np.array(spec["arcVec"], dtype=float)
    arc_skew = float(spec["arcSkew"])
    l_catch_s = float(spec["lCatchS"])
    l_lead_frames = int(spec["lLeadFrames"])

    out_splice = prefix_end + sweep_frames
    frame_offset = out_splice - src_splice
    total_frames = equip_frame_count + frame_offset
    dur = sweep_frames / 30.0
    q_id = np.array([1.0, 0.0, 0.0, 0.0], dtype=float)
    z3 = np.zeros(3, dtype=float)

    d_idle = extract_frame_deltas(prefix_tracks, 0)
    d_start = extract_frame_deltas(prefix_tracks, prefix_end)
    if mode == "tucked":
        d_idle = _normalize_tucked_deltas(d_idle, d_idle)
        d_start = _normalize_tucked_deltas(d_start, d_idle)

    w_idle = pose_upperbody_runtime(sk, d_idle)
    w_start = pose_upperbody_runtime(sk, d_start)
    d_end = extract_frame_deltas(equip_tracks, src_splice)
    w_end = pose_upperbody_runtime(sk, d_end)

    m0 = w_start[CARRIER]
    m1 = w_end[CARRIER]
    if mode == "belt":
        vc0, w0_body = _finite_diff_unclip_vel(sk, prefix_tracks)
    else:
        vc0 = np.zeros(3, dtype=float)
        w0_body = np.zeros(3, dtype=float)
    vc1, w1_body = _finite_diff_vel(sk, equip_tracks, src_splice)

    g_r0 = np.linalg.inv(m0) @ w_start["R_Wrist"]
    g_r1 = np.linalg.inv(m1) @ w_end["R_Wrist"]
    g_l1 = np.linalg.inv(m1) @ w_end["L_Wrist"]

    p_r0_h = (g_r0 @ np.append(PALM_IN_WRIST, 1.0))[:3]
    p_r1_h = (g_r1 @ np.append(PALM_IN_WRIST, 1.0))[:3]
    z_r0_h = g_r0[:3, 2]
    z_r1_h = g_r1[:3, 2]

    pole_r0 = _extract_pole(w_start, "R")
    pole_r1 = _extract_pole(w_end, "R")
    pole_l0 = _extract_pole(w_idle, "L")
    pole_l1 = _extract_pole(w_end, "L")

    r_wrist_bind_rot = sk.binds[sk.index["R_Wrist"]][:3, :3]
    l_wrist_bind_rot = sk.binds[sk.index["L_Wrist"]][:3, :3]
    carrier_idx = sk.index[CARRIER]
    carrier_bind_inv = np.linalg.inv(sk.binds[carrier_idx])
    l_a_len = float(np.linalg.norm(w_idle["L_Forearm"][:3, 3] - w_idle["L_Biceps"][:3, 3]))
    l_b_len = float(np.linalg.norm(w_idle["L_Wrist"][:3, 3] - w_idle["L_Forearm"][:3, 3]))

    # Exact endpoint axial forearm twist residuals so joins have 0.0 deg forearm twist pop!
    fa_share = 0.75
    r_tw_res0 = _measure_forearm_twist_residual("R", w_start, r_wrist_bind_rot, fa_share)
    r_tw_res1 = _measure_forearm_twist_residual("R", w_end, r_wrist_bind_rot, fa_share)
    l_tw_res0 = _measure_forearm_twist_residual("L", w_idle, l_wrist_bind_rot, fa_share)
    l_tw_res1 = _measure_forearm_twist_residual("L", w_end, l_wrist_bind_rot, fa_share)

    l_start_frame = max(4, prefix_end - l_lead_frames)
    l_catch_frame = prefix_end + int(round(l_catch_s * sweep_frames))
    ao_catch = se3_shell_hermite_c1(
        m0, vc0, w0_body, m1, vc1, w1_body,
        (l_catch_frame - prefix_end) / float(sweep_frames),
        dur, arc_vec, arc_skew,
    )

    # Prepare output animation blocks matching the equip clip's exact bone list.
    blocks_by_name: dict[str, dict] = {}
    for tpl in equip_blocks:
        bn = tpl["boneName"]
        blocks_by_name[bn] = dict(
            boneName=bn,
            boneIndex=tpl["boneIndex"],
            rotationSequence=[],
            translationSequence=[],
            scalarSequence=[],
        )

    # Which bones keep translation channels (matching equip clip).
    has_trans = {b["boneName"] for b in equip_blocks if b["translationSequence"]}
    has_rot = {b["boneName"] for b in equip_blocks if b["rotationSequence"]}

    stats = dict(
        maxRReach=0.0, maxLReach=0.0,
        minRElbowDeg=180.0, minLElbowDeg=180.0,
        maxRWristBendDeg=0.0, maxLWristBendDeg=0.0,
        minTorsoClearCm=99.0, minRForearmClearCm=99.0,
        minSweepSpeedMps=99.0, maxSweepSpeedMps=0.0,
        maxShellStepDeg=0.0, minRPalmDot=1.0,
    )

    solved_worlds: list[dict[str, np.ndarray]] = []
    preview_rows: list[dict] = []
    prev_c, prev_r = None, None

    for f in range(total_frames):
        if f <= prefix_end:
            deltas = extract_frame_deltas(prefix_tracks, f)
            if mode == "tucked":
                deltas = _normalize_tucked_deltas(deltas, d_idle)
            w = pose_upperbody_runtime(sk, deltas)
            l_ik_active = f > l_start_frame
            if l_ik_active:
                u_l = smoothstep((f - l_start_frame) / float(l_catch_frame - l_start_frame))
                u_lc = smoothstep((f - l_start_frame) / float(max(1, out_splice - l_start_frame)))
                deltas["L_Clavicle"] = (_slerp(d_idle["L_Clavicle"][0], d_end["L_Clavicle"][0], u_lc), z3)
                w = pose_upperbody_runtime(sk, deltas)
                l_wr = _solve_left_approach_wrist(
                    w_idle["L_Wrist"], ao_catch @ g_l1, w[CARRIER], u_l,
                    w["L_Biceps"][:3, 3], l_a_len, l_b_len,
                )
                pole_l = unit(pole_l0 * (1.0 - u_lc) + pole_l1 * u_lc)
                l_tw = l_tw_res0 * (1.0 - u_lc) + l_tw_res1 * u_lc
                l_adj, l_reach = _solve_arm_ik_matched("L", w, l_wr, pole_l, l_wrist_bind_rot, fa_share, l_tw)
                for b in L_ARM:
                    w[b] = l_adj[b]
                stats["maxLReach"] = max(stats["maxLReach"], l_reach)
            r_ik_active = False
            ao = w[CARRIER]
        elif f < out_splice:
            s = (f - prefix_end) / float(sweep_frames)
            u_body = smoothstep(s)
            u_lc = smoothstep((f - l_start_frame) / float(max(1, out_splice - l_start_frame)))
            ao = se3_shell_hermite_c1(m0, vc0, w0_body, m1, vc1, w1_body, s, dur, arc_vec, arc_skew)

            deltas = {}
            for bn in blocks_by_name:
                if not _is_upperbody_bone(bn):
                    continue
                q0, t0 = d_start.get(bn, (q_id, z3))
                q1, t1 = d_end.get(bn, (q_id, z3))
                deltas[bn] = (_slerp(q0, q1, u_body), t0 * (1.0 - u_body) + t1 * u_body)
            deltas["L_Clavicle"] = (_slerp(d_idle["L_Clavicle"][0], d_end["L_Clavicle"][0], u_lc), z3)
            w = pose_upperbody_runtime(sk, deltas)

            # Right wrist: smooth palm glide along right hemisphere of helmet shell.
            g_t = smoothstep(min(1.0, max(0.0, (s - 0.05) / 0.90)))
            palm_h = SHELL_CENTER_H + _slerp_vec(p_r0_h - SHELL_CENTER_H, p_r1_h - SHELL_CENTER_H, g_t)
            z_h = unit(_slerp_vec(z_r0_h, z_r1_h, g_t))
            z_w = unit(ao[:3, :3] @ z_h)
            x_w_raw = _slerp_vec(w_start["R_Wrist"][:3, 0], w_end["R_Wrist"][:3, 0], g_t)
            x_w = unit(x_w_raw - z_w * float(x_w_raw @ z_w))
            y_w = np.cross(z_w, x_w)
            r_wr_rot = np.column_stack([x_w, y_w, z_w])
            palm_w = (ao @ np.append(palm_h, 1.0))[:3]
            r_wr = _m4(r_wr_rot, palm_w - r_wr_rot @ PALM_IN_WRIST)

            # Left wrist: approach outside shell until l_catch_frame, then locked on shell.
            if f < l_catch_frame:
                u_l = smoothstep((f - l_start_frame) / float(l_catch_frame - l_start_frame))
                t_live = smoothstep((f - prefix_end) / float(max(1, l_catch_frame - prefix_end)))
                l_tgt = _interp_m4(ao_catch @ g_l1, ao @ g_l1, t_live)
                l_wr = _solve_left_approach_wrist(
                    w_idle["L_Wrist"], l_tgt, ao, u_l,
                    w["L_Biceps"][:3, 3], l_a_len, l_b_len,
                )
            else:
                l_wr = ao @ g_l1

            pole_r = unit(pole_r0 * (1.0 - u_body) + pole_r1 * u_body)
            pole_l = unit(pole_l0 * (1.0 - u_lc) + pole_l1 * u_lc)
            r_tw = r_tw_res0 * (1.0 - u_body) + r_tw_res1 * u_body
            l_tw = l_tw_res0 * (1.0 - u_lc) + l_tw_res1 * u_lc

            r_adj, r_reach = _solve_arm_ik_matched("R", w, r_wr, pole_r, r_wrist_bind_rot, fa_share, r_tw)
            l_adj, l_reach = _solve_arm_ik_matched("L", w, l_wr, pole_l, l_wrist_bind_rot, fa_share, l_tw)
            for b in R_ARM:
                w[b] = r_adj[b]
            for b in L_ARM:
                w[b] = l_adj[b]
            w[CARRIER] = ao.copy()
            r_ik_active = True
            l_ik_active = True

            stats["maxRReach"] = max(stats["maxRReach"], r_reach)
            stats["maxLReach"] = max(stats["maxLReach"], l_reach)
        else:
            src_f = f - frame_offset
            deltas = extract_frame_deltas(equip_tracks, src_f)
            w = pose_upperbody_runtime(sk, deltas)
            ao = w[CARRIER]
            r_ik_active = False
            l_ik_active = False

        solved_worlds.append(w)

        # Diagnostics across sweep window
        c_w = (ao @ np.append(SHELL_CENTER_H, 1.0))[:3]
        hips = w["C_Hips"][:3, 3]
        spd = float(np.linalg.norm(c_w - prev_c) * 30.0) if prev_c is not None else 0.0
        step_deg = rotation_error(_m4(prev_r.T @ ao[:3, :3], np.zeros(3))) if prev_r is not None else 0.0
        if f < out_splice + 16:
            preview_rows.append(dict(f=f, world=w, c_rel=c_w - hips, spd=spd, step_deg=step_deg))

        if prefix_end <= f <= out_splice:
            chest = w["C_Chest"][:3, 3]
            t0_p, t1_p = hips, chest + np.array([0.0, 0.0, 0.12])
            tt = max(0.0, min(1.0, float((c_w - t0_p) @ (t1_p - t0_p) / np.dot(t1_p - t0_p, t1_p - t0_p))))
            torso_cm = float(np.linalg.norm(c_w - (t0_p + tt * (t1_p - t0_p)))) * 100.0
            if f > prefix_end:
                stats["minTorsoClearCm"] = min(stats["minTorsoClearCm"], torso_cm)
                stats["maxSweepSpeedMps"] = max(stats["maxSweepSpeedMps"], spd)
                if f > prefix_end + 1:
                    stats["minSweepSpeedMps"] = min(stats["minSweepSpeedMps"], spd)
                stats["maxShellStepDeg"] = max(stats["maxShellStepDeg"], step_deg)
            for side in ("L", "R"):
                sh, el, wrp = w[f"{side}_Biceps"][:3, 3], w[f"{side}_Forearm"][:3, 3], w[f"{side}_Wrist"][:3, 3]
                v1, v2 = sh - el, wrp - el
                ed = math.degrees(math.acos(max(-1.0, min(1.0, float(v1 @ v2 / (np.linalg.norm(v1) * np.linalg.norm(v2)))))))
                fa = unit(wrp - el)
                bend = math.degrees(math.acos(max(-1.0, min(1.0, float(fa @ w[f"{side}_Wrist"][:3, 0])))))
                tp = max(0.0, min(1.0, float((c_w - el) @ (wrp - el) / np.dot(wrp - el, wrp - el))))
                fc_cm = float(np.linalg.norm(c_w - (el + tp * (wrp - el)))) * 100.0
                if side == "R":
                    stats["minRElbowDeg"] = min(stats["minRElbowDeg"], ed)
                    stats["maxRWristBendDeg"] = max(stats["maxRWristBendDeg"], bend)
                    stats["minRForearmClearCm"] = min(stats["minRForearmClearCm"], fc_cm)
                    p_w = (w["R_Wrist"] @ np.append(PALM_IN_WRIST, 1.0))[:3]
                    dot = float(np.dot(-w["R_Wrist"][:3, 2], unit(c_w - p_w)))
                    stats["minRPalmDot"] = min(stats["minRPalmDot"], dot)
                else:
                    stats["minLElbowDeg"] = min(stats["minLElbowDeg"], ed)
                    stats["maxLWristBendDeg"] = max(stats["maxLWristBendDeg"], bend)

        prev_c = c_w.copy()
        prev_r = ao[:3, :3].copy()

        # Emit frame keys into blocks_by_name!
        for bn, blk in blocks_by_name.items():
            if f >= out_splice:
                # Copy exact equip tail frame (preserving all channels from the accepted equip clip!)
                src_f = f - frame_offset
                tr = equip_tracks[bn]
                if bn in has_rot:
                    blk["rotationSequence"].append({"frame": f, "value": sample(tr["rotationSequence"], src_f, True).tolist()})
                if bn in has_trans:
                    blk["translationSequence"].append({"frame": f, "value": sample(tr["translationSequence"], src_f).tolist()})
            else:
                if bn in R_ARM and r_ik_active:
                    blk["rotationSequence"].append({"frame": f, "value": sk.local_rotation(bn, w)})
                elif bn in L_ARM and l_ik_active:
                    blk["rotationSequence"].append({"frame": f, "value": sk.local_rotation(bn, w)})
                elif bn == CARRIER:
                    local_c = carrier_bind_inv @ np.linalg.inv(w["R_Wrist"]) @ ao
                    blk["rotationSequence"].append({"frame": f, "value": quaternion(local_c).tolist()})
                    blk["translationSequence"].append({"frame": f, "value": local_c[:3, 3].tolist()})
                elif _is_upperbody_bone(bn):
                    q_val, t_val = deltas.get(bn, (q_id, z3))
                    if bn in has_rot:
                        blk["rotationSequence"].append({"frame": f, "value": q_val.tolist()})
                    if bn in has_trans:
                        blk["translationSequence"].append({"frame": f, "value": t_val.tolist()})
                else:
                    # Non-upperBody bone (ignored by upperBody mask at runtime): anchor cleanly to equip src_splice
                    src_tr = equip_tracks[bn]
                    if f in (0, out_splice - 1):
                        if bn in has_rot:
                            blk["rotationSequence"].append({"frame": f, "value": sample(src_tr["rotationSequence"], src_splice, True).tolist()})
                        if bn in has_trans:
                            blk["translationSequence"].append({"frame": f, "value": sample(src_tr["translationSequence"], src_splice).tolist()})

    target = out / f"{name}.af"
    encode(api, list(blocks_by_name.values()), rig, len(sk.bones), target, name=name)

    # Round-trip decode & full quantitative verification!
    dec_after = api.decode(target, rig, out / f"{name}.decoded.json")
    after_tracks = {b["boneName"]: b for b in dec_after["animationBlocks"]}
    actual_fc = struct.unpack_from("<H", target.read_bytes(), 44)[0]
    if actual_fc != total_frames:
        raise ValueError(f"{name}: frame count mismatch {actual_fc} != {total_frames}")

    seat_src = 71 if family == "lin" else 73
    seat_out = seat_src + frame_offset
    hips_bind = w_idle["C_Hips"]
    tucked_target = hips_bind @ tucked_hip_placement()

    errors = dict(
        rWristM=0.0, rWristDeg=0.0,
        lWristM=0.0, lWristDeg=0.0,
        carrierM=0.0, carrierDeg=0.0,
        grabM=0.0, grabDeg=0.0,
        unclipM=0.0, unclipDeg=0.0,
        seatedM=0.0, seatedDeg=0.0,
        tailM=0.0, tailDeg=0.0,
    )
    decoded_worlds: list[dict[str, np.ndarray]] = []
    for f in range(total_frames):
        pose = pose_upperbody_runtime(sk, extract_frame_deltas(after_tracks, f))
        decoded_worlds.append(pose)
        ref = solved_worlds[f]
        for key_m, key_d, bn in (("rWristM", "rWristDeg", "R_Wrist"), ("lWristM", "lWristDeg", "L_Wrist"), ("carrierM", "carrierDeg", CARRIER)):
            d = np.linalg.inv(ref[bn]) @ pose[bn]
            errors[key_m] = max(errors[key_m], float(np.linalg.norm(d[:3, 3])))
            errors[key_d] = max(errors[key_d], rotation_error(d))
        if f == grab_frame:
            expected_grab = (hips_bind @ belt_rest_in_hips) if mode == "belt" else tucked_target
            dg = np.linalg.inv(expected_grab) @ pose[CARRIER]
            errors["grabM"] = float(np.linalg.norm(dg[:3, 3]))
            errors["grabDeg"] = rotation_error(dg)
        if mode == "belt" and f == UNSTOW_UNCLIP_FRAME:
            du = np.linalg.inv(hips_bind @ belt_clip_in_hips) @ pose[CARRIER]
            errors["unclipM"] = float(np.linalg.norm(du[:3, 3]))
            errors["unclipDeg"] = rotation_error(du)
        if seat_out <= f <= seat_out + 2:
            ds = np.linalg.inv(pose["C_Head"] @ fit_head_from_ground) @ pose[CARRIER]
            errors["seatedM"] = max(errors["seatedM"], float(np.linalg.norm(ds[:3, 3])))
            errors["seatedDeg"] = max(errors["seatedDeg"], rotation_error(ds))
        if f >= out_splice:
            # Verify tail matches original equip clip!
            src_pose = pose_upperbody_runtime(sk, extract_frame_deltas(equip_tracks, f - frame_offset))
            for bn in ("C_Head", "L_Wrist", "R_Wrist", CARRIER):
                dt = np.linalg.inv(src_pose[bn]) @ pose[bn]
                errors["tailM"] = max(errors["tailM"], float(np.linalg.norm(dt[:3, 3])))
                errors["tailDeg"] = max(errors["tailDeg"], rotation_error(dt))

    # Measure decoded bone-step continuity across prefix_end and out_splice!
    joins = {}
    for jname, jf in (("prefix", prefix_end), ("splice", out_splice)):
        max_pos_mm = 0.0
        max_rot_deg = 0.0
        worst_bone = ""
        check_bones = ("C_Chest", "C_Head", "R_Forearm", "R_Wrist", "L_Forearm", "L_Wrist", CARRIER)
        if jname == "prefix" and mode == "tucked":
            # Carrier is hidden before F15 grab in tucked mode (attaches at F15)
            check_bones = ("C_Chest", "C_Head", "R_Forearm", "R_Wrist", "L_Forearm", "L_Wrist")
        for bn in check_bones:
            wm = decoded_worlds[jf - 1][bn]
            w0 = decoded_worlds[jf][bn]
            wp = decoded_worlds[jf + 1][bn]
            pj = float(np.linalg.norm((wp[:3, 3] - w0[:3, 3]) - (w0[:3, 3] - wm[:3, 3]))) * 1000.0
            dr1 = _so3_log(wm[:3, :3].T @ w0[:3, :3])
            dr2 = _so3_log(w0[:3, :3].T @ wp[:3, :3])
            rj = math.degrees(float(np.linalg.norm(dr2 - dr1)))
            if rj > max_rot_deg:
                max_rot_deg = rj
                worst_bone = bn
            max_pos_mm = max(max_pos_mm, pj)
        joins[jname] = dict(maxPosAccelMm=round(max_pos_mm, 2), maxRotAccelDeg=round(max_rot_deg, 2), worstBone=worst_bone)

    limits = dict(
        rWristM=0.0020, rWristDeg=0.35,
        lWristM=0.0020, lWristDeg=0.35,
        carrierM=0.0020, carrierDeg=1.10,
        grabM=0.0020, grabDeg=0.35,
        unclipM=0.0020, unclipDeg=0.35,
        seatedM=0.0010, seatedDeg=0.10,
        tailM=0.0015, tailDeg=0.25,
    )
    bad = {k: v for k, v in errors.items() if v > limits[k]}
    if bad:
        raise ValueError(f"{name}: encoded motion outside tolerance: {bad} (all={errors})")

    imported = subprocess.run([str(importer), str(target), str(rig)], capture_output=True, text=True, check=True)
    (out / f"{name}.native-import.txt").write_text(imported.stdout, encoding="utf-8")

    return dict(
        mode=mode,
        family=family,
        outputSHA256=hashlib.sha256(target.read_bytes()).hexdigest(),
        frameCount=total_frames,
        durationSeconds=round((total_frames - 1) / 30.0, 4),
        grabFrame=grab_frame,
        unclipFrame=UNSTOW_UNCLIP_FRAME if mode == "belt" else None,
        srcSpliceFrame=src_splice,
        outSpliceFrame=out_splice,
        frameOffset=frame_offset,
        seatFrame=seat_out,
        hairFadeOutFrame=(62 if family == "lin" else 64) + frame_offset,
        propDestroyFrame=seat_out + 2,
        settledFrame=seat_out + 3,
        sealAudioFrame=seat_out - (56 if family == "lin" else 35),
        diagnostics={k: round(v, 4) for k, v in stats.items()},
        joins=joins,
        errors={k: round(v, 6) for k, v in errors.items()},
        nativeImporterPassed=True,
    ), preview_rows


def render_previews(out: Path, all_rows: dict[str, list[dict]]) -> None:
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.patches import Ellipse

    for name, rows in all_rows.items():
        is_belt = "tucked" not in name
        sample_frames = [11, 21, 26, 31, 37, 42, 48] if is_belt else [15, 20, 26, 32, 37, 43, 49]
        fig, axes = plt.subplots(2, len(sample_frames), figsize=(21, 7), layout="constrained")
        for col, f in enumerate(sample_frames):
            w = rows[f]["world"]
            hips = w["C_Hips"][:3, 3]
            ao = w[CARRIER]
            c = (ao @ np.append(SHELL_CENTER_H, 1.0))[:3] - hips
            vy = ao[:3, 1] * 0.16
            vz = ao[:3, 2] * 0.16
            for row, horiz in enumerate((0, 1)):
                ax = axes[row, col]
                spine_pts = np.array([w[b][:3, 3] - hips for b in ("C_Hips", "C_Spine1", "C_Chest", "C_Neck", "C_Head")])
                ax.plot(spine_pts[:, horiz], spine_pts[:, 2], color="#666666", lw=2.5, marker="o", ms=3)
                hd = w["C_Head"][:3, 3] - hips
                ax.add_patch(Ellipse((hd[horiz], hd[2] + 0.04), 0.17 if horiz == 0 else 0.19, 0.23, fill=False, edgecolor="#555", ls="--"))
                ax.add_patch(Ellipse((0.0, 0.22), 0.36 if horiz == 0 else 0.26, 0.48, fill=False, edgecolor="#bbbbbb", ls="--"))
                for side, col_c in (("L", "#e09b35"), ("R", "#1f77b4")):
                    arm = np.array([w[f"{side}_{j}"][:3, 3] - hips for j in ("Clavicle", "Biceps", "Forearm", "Wrist")])
                    ax.plot(arm[:, horiz], arm[:, 2], color=col_c, lw=2.5, marker="o", ms=4)
                    palm = (w[f"{side}_Wrist"] @ np.append(PALM_IN_WRIST, 1.0))[:3] - hips
                    ax.scatter([palm[horiz]], [palm[2]], color=col_c, s=30, zorder=6)
                ax.add_patch(Ellipse((c[horiz], c[2]), 0.27, 0.27, facecolor="#177eab", alpha=0.28, edgecolor="#177eab", lw=1.5))
                ax.arrow(c[horiz], c[2], vy[horiz], vy[2], head_width=0.025, color="#cc3333", length_includes_head=True)
                ax.arrow(c[horiz], c[2], vz[horiz], vz[2], head_width=0.025, color="#228833", length_includes_head=True)
                ax.set(xlim=(-0.55, 0.60), ylim=(-0.35, 1.05), aspect="equal",
                       title=f"{'Front' if row==0 else 'Side'} F{f}\nspd={rows[f]['spd']:.2f}m/s")
                ax.grid(alpha=0.2)
        fig.suptitle(f"{name} — Continuous Equip Storyboard")
        fig.savefig(out / f"{name}.preview.png", dpi=125)
        plt.close(fig)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "build/continuous-equip")
    parser.add_argument("--stage", action="store_true", help="Copy verified AFs into dist/OSF/SuitProtocol/Animations/")
    parser.add_argument("--preview", action="store_true", help="Render skeletal storyboards into --output")
    add_motion_arguments(parser)
    parser.set_defaults(
        rig=Path(os.environ.get("SUIT_AF_RIG", ROOT / "authoring/local/human_skeleton.rig")),
        tools=Path(os.environ.get("SUIT_AF_TOOLS", ROOT.parent / "Tools/glb2af/tools")),
        calumi=Path(os.environ.get("SUIT_CALUMI", ROOT.parent / "Tools/sf_animation_io/CALUMI.Animation.dll")),
    )
    args = parser.parse_args()

    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    rig = args.rig.resolve()
    sk = Skeleton.read(rig, args.tools.resolve())
    api = Calumi(args.calumi.resolve())
    fit = np.array(json.loads(args.alignment.resolve().read_text(encoding="utf-8"))["headFromGround"], dtype=float)

    belt_rest_in_hips, _ = constellation_tether_helmet_in_hips()
    belt_clip_in_hips, _ = constellation_tether_helmet_in_hips(
        (CLIP_HELM_OUT_DEG, CLIP_HELM_TAN_DEG, CLIP_HELM_TWIST_DEG),
        (CLIP_STRAP_OUT_DEG, CLIP_STRAP_TAN_DEG),
    )

    decoded_cache: dict[str, tuple[dict[str, dict], list[dict], int, str]] = {}

    def load_dist(clip_name: str):
        if clip_name not in decoded_cache:
            path = ANIMATIONS / f"{clip_name}.af"
            fc = struct.unpack_from("<H", path.read_bytes(), 44)[0]
            sha = hashlib.sha256(path.read_bytes()).hexdigest()
            dec = api.decode(path, rig, out / f"src_{clip_name}.json")
            blocks = dec["animationBlocks"]
            tracks = {b["boneName"]: b for b in blocks}
            decoded_cache[clip_name] = (tracks, blocks, fc, sha)
        return decoded_cache[clip_name]

    clips_report = {}
    preview_rows: dict[str, list[dict]] = {}
    sources_report = {}

    for spec in SPECS:
        pre_tracks, _, _, pre_sha = load_dist(spec["prefixClip"])
        eq_tracks, eq_blocks, eq_fc, eq_sha = load_dist(spec["equipClip"])
        sources_report[spec["prefixClip"]] = pre_sha
        sources_report[spec["equipClip"]] = eq_sha
        rep, rows = build_one(
            spec, out, api, sk, rig, args.importer.resolve(), fit,
            pre_tracks, eq_tracks, eq_blocks, eq_fc,
            belt_rest_in_hips, belt_clip_in_hips,
        )
        clips_report[spec["name"]] = rep
        preview_rows[spec["name"]] = rows

    if args.preview:
        render_previews(out, preview_rows)

    report = dict(
        sources=sources_report,
        rigSHA256=hashlib.sha256(rig.read_bytes()).hexdigest(),
        clips=clips_report,
    )
    (out / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))

    if args.stage:
        for spec in SPECS:
            name = spec["name"]
            (ANIMATIONS / f"{name}.af").write_bytes((out / f"{name}.af").read_bytes())
        print(f"Staged {len(SPECS)} continuous equip clips into {ANIMATIONS}")


if __name__ == "__main__":
    main()
