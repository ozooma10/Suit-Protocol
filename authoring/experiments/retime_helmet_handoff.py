"""Hold the helmet grip pose through the light-preserving visual handoff.

Run against the verified helmet_unequip_edited.blend source:

    blender -b helmet_unequip_edited.blend \
        -P authoring/experiments/retime_helmet_handoff.py -- output/helmet_unequip.af

The source .blend is never saved. The active control-rig action is retimed in
memory, then Animation IO samples the evaluated deform rig into the output AF.
"""

from __future__ import annotations

import importlib.util
import os
import sys

import bpy


CONTROL_RIG = "rig"
HELMET_CARRIER_LOCATION = 'pose.bones["R_AnimObject1"].location'
HANDOFF_SOURCE_FRAME = 24
HANDOFF_SWAP_FRAME = 36
ALIGN_RELEASE_FRAME = 48
LAST_FRAME = 98
FPS = 30
RETIME_MARKER = "suit_protocol_light_handoff_retime"

# At source frame 24, the hand proxy's combined helmet/visor bounds are offset
# from the worn helmet by roughly (+0.2229, +0.0807, +0.1014) in world space.
# Expressed in the carrier bone's parent space, this translation makes both
# helmets coincident during the visual swap. It then fades out while the proxy
# resumes its authored trajectory.
HELMET_ALIGN_LOCAL_OFFSET = (-0.0084, 0.1284, -0.2235)

TOOLS_ROOT = r"C:\Modding\Starfield\OSF Animation Tools"
EXPORT_SCRIPT = os.path.join(TOOLS_ROOT, "blender", "export_af.py")


class RetimeError(RuntimeError):
    pass


def _active_action_and_fcurves():
    control = bpy.data.objects.get(CONTROL_RIG)
    if control is None or control.type != "ARMATURE":
        raise RetimeError(f"control armature not found: {CONTROL_RIG}")
    animation = control.animation_data
    action = animation.action if animation is not None else None
    slot = animation.action_slot if animation is not None else None
    if action is None or slot is None:
        raise RetimeError(f"{CONTROL_RIG} has no active slotted action")

    fcurves = []
    for layer in action.layers:
        for strip in layer.strips:
            channelbag = strip.channelbag(slot)
            if channelbag is not None:
                fcurves.extend(channelbag.fcurves)
    if not fcurves:
        raise RetimeError(f"active action {action.name!r} has no f-curves")
    return action, fcurves


def _source_frame(target_frame: int) -> float:
    if target_frame <= HANDOFF_SOURCE_FRAME:
        return float(target_frame)
    if target_frame <= HANDOFF_SWAP_FRAME:
        return float(HANDOFF_SOURCE_FRAME)

    source_span = LAST_FRAME - HANDOFF_SOURCE_FRAME
    target_span = LAST_FRAME - HANDOFF_SWAP_FRAME
    return HANDOFF_SOURCE_FRAME + (
        (target_frame - HANDOFF_SWAP_FRAME) * source_span / target_span
    )


def _alignment_weight(target_frame: int) -> float:
    if target_frame < HANDOFF_SOURCE_FRAME:
        return 0.0
    if target_frame <= HANDOFF_SWAP_FRAME:
        return 1.0
    if target_frame >= ALIGN_RELEASE_FRAME:
        return 0.0
    return 1.0 - (
        (target_frame - HANDOFF_SWAP_FRAME)
        / (ALIGN_RELEASE_FRAME - HANDOFF_SWAP_FRAME)
    )


def retime_action() -> int:
    """Retime the open source action and return the number of changed curves."""
    action, fcurves = _active_action_and_fcurves()
    marker = (
        f"{HANDOFF_SOURCE_FRAME}:{HANDOFF_SWAP_FRAME}:{ALIGN_RELEASE_FRAME}:"
        f"{LAST_FRAME}:{HELMET_ALIGN_LOCAL_OFFSET}"
    )
    if action.get(RETIME_MARKER) == marker:
        return 0
    if action.get(RETIME_MARKER) is not None:
        raise RetimeError(
            f"action {action.name!r} was already retimed with different values"
        )

    target_frames = range(0, LAST_FRAME + 1)
    changed = 0
    for fcurve in fcurves:
        points = {}
        for key in fcurve.keyframe_points:
            frame = int(round(key.co.x))
            if abs(key.co.x - frame) <= 1e-4 and 0 <= frame <= LAST_FRAME:
                points[frame] = key

        # Sample every target before mutating or densifying this curve. Most
        # transform channels are baked per frame, while a few control-rig custom
        # properties are sparse; both must follow the same time mapping.
        values = {
            frame: fcurve.evaluate(_source_frame(frame))
            for frame in target_frames
        }
        if (
            fcurve.data_path == HELMET_CARRIER_LOCATION
            and 0 <= fcurve.array_index < len(HELMET_ALIGN_LOCAL_OFFSET)
        ):
            offset = HELMET_ALIGN_LOCAL_OFFSET[fcurve.array_index]
            values = {
                frame: value + offset * _alignment_weight(frame)
                for frame, value in values.items()
            }
        for frame, value in values.items():
            key = points.get(frame)
            if key is None:
                key = fcurve.keyframe_points.insert(frame, value, options={"FAST"})
            key.co.y = value
            key.handle_left.y = value
            key.handle_right.y = value
            key.interpolation = "LINEAR"
        fcurve.update()
        changed += 1

    action[RETIME_MARKER] = marker
    bpy.context.scene.frame_start = 0
    bpy.context.scene.frame_end = LAST_FRAME
    bpy.context.scene.render.fps = FPS
    return changed


def _output_path() -> str:
    if "--" in sys.argv:
        arguments = sys.argv[sys.argv.index("--") + 1 :]
        if arguments:
            return os.path.abspath(arguments[0])
    raise RetimeError("missing output .af path after --")


def export_retimed_af(path: str) -> None:
    if not os.path.isfile(EXPORT_SCRIPT):
        raise RetimeError(f"AF exporter not found: {EXPORT_SCRIPT}")
    changed = retime_action()
    os.makedirs(os.path.dirname(path), exist_ok=True)

    module_name = "suit_protocol_af_exporter"
    spec = importlib.util.spec_from_file_location(module_name, EXPORT_SCRIPT)
    if spec is None or spec.loader is None:
        raise RetimeError(f"could not load AF exporter: {EXPORT_SCRIPT}")
    exporter = importlib.util.module_from_spec(spec)
    sys.modules[module_name] = exporter
    spec.loader.exec_module(exporter)
    try:
        exporter.unregister()
    except Exception:
        pass
    exporter.register()

    result = bpy.ops.osf.export_af(filepath=path)
    if "FINISHED" not in result:
        raise RetimeError(f"AF export failed: {result}")
    print(
        f"[handoff] retimed {changed} curves; held frame {HANDOFF_SOURCE_FRAME} "
        f"through {HANDOFF_SWAP_FRAME}; aligned carrier through "
        f"{ALIGN_RELEASE_FRAME}; exported {path}"
    )


if __name__ == "__main__":
    export_retimed_af(_output_path())
