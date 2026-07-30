"""Export the Constellation suit as a rig-driven preview GLB for OSF Studio.

Run with Blender 5.1 against the generated authoring scene:

    blender -b authoring/local/SuitProtocol_HelmetAuthoring.blend \
        -P authoring/export_suit_preview_glb.py

The output GLB embeds vanilla Starfield meshes, so it is written to the gitignored
authoring/local/ directory and must never be redistributed. Its armature bones are
renamed to native Starfield names (L_Biceps, C_Hips, ...) so OSF Studio's Animate
surface can drive the suit by bone name; bones without a Starfield counterpart
(cloth, backpack) keep their imported names and stay at rest.
"""

from __future__ import annotations

import os
import sys

import bpy

AUTHORING_ROOT = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, AUTHORING_ROOT)

from build_blender_scene import DEFORM_RIG, starfield_target_name  # noqa: E402

OUTPUT_GLB = os.path.join(AUTHORING_ROOT, "local", "constellation_suit_preview.glb")
OUTPUT_PROP_GLB = os.path.join(AUTHORING_ROOT, "local", "constellation_helmet_prop_preview.glb")
SUIT_RIG = "SP_ExactSuit_ReferenceRig"
HELMET_PROXY = "SP_Helmet_Hand_Proxy"
WORN_HELMET_NIF = "spacesuit_constellation_helmet_m.nif"

# The worn helmet is excluded from the suit so Studio can author it as a socket-attached
# prop instead (head/hand/stow). Flip to True for a suit that always wears the helmet.
INCLUDE_WORN_HELMET = False


class ExportError(RuntimeError):
    pass


def hierarchy(root: bpy.types.Object) -> list[bpy.types.Object]:
    result = [root]
    for child in root.children:
        result.extend(hierarchy(child))
    return result


def worn_helmet_meshes() -> set[bpy.types.Object]:
    meshes: set[bpy.types.Object] = set()
    for obj in bpy.data.objects:
        import_path = str(obj.get("Import_Nif_Path", "")).lower()
        if import_path.endswith(WORN_HELMET_NIF):
            meshes.update(child for child in hierarchy(obj) if child.type == "MESH")
    return meshes


def export_selection(filepath: str, objects: list[bpy.types.Object], active: bpy.types.Object) -> None:
    bpy.ops.object.select_all(action="DESELECT")
    for obj in objects:
        obj.select_set(True)
    bpy.context.view_layer.objects.active = active
    os.makedirs(os.path.dirname(filepath), exist_ok=True)
    bpy.ops.export_scene.gltf(
        filepath=filepath,
        export_format="GLB",
        use_selection=True,
        export_animations=False,
        export_skins=True,
        export_yup=True,
        export_apply=False,
    )


def export_helmet_prop() -> None:
    proxy = bpy.data.objects.get(HELMET_PROXY)
    if proxy is None:
        raise ExportError(f"helmet proxy root not found: {HELMET_PROXY}")
    subtree = hierarchy(proxy)
    for obj in subtree:
        obj.animation_data_clear()
        obj.hide_viewport = False
        obj.hide_render = False
        obj.hide_set(False)
    # Identity root: the socket transform in Studio places the prop entirely.
    proxy.parent = None
    proxy.matrix_basis.identity()
    export_selection(OUTPUT_PROP_GLB, subtree, proxy)
    size = os.path.getsize(OUTPUT_PROP_GLB)
    print(f"[suit-preview] wrote {OUTPUT_PROP_GLB} ({size / 1024 / 1024:.1f} MiB)")


def main() -> None:
    rig = bpy.data.objects.get(SUIT_RIG)
    if rig is None or rig.type != "ARMATURE":
        raise ExportError(f"suit reference armature not found: {SUIT_RIG}")
    deform = bpy.data.objects.get(DEFORM_RIG)
    if deform is None or deform.type != "ARMATURE":
        raise ExportError(f"deform rig not found: {DEFORM_RIG}")
    target_bones = set(deform.pose.bones.keys())

    worn = worn_helmet_meshes() if not INCLUDE_WORN_HELMET else set()
    meshes = [
        obj
        for obj in bpy.data.objects
        if obj.type == "MESH"
        and obj not in worn
        and any(mod.type == "ARMATURE" and mod.object == rig for mod in obj.modifiers)
    ]
    if not meshes:
        raise ExportError(f"no meshes are skinned to {SUIT_RIG}")

    # The scene constrains the suit to the animation rig and keys helmet visibility;
    # the preview wants the plain rest-pose suit with everything visible.
    for pose_bone in rig.pose.bones:
        for constraint in list(pose_bone.constraints):
            pose_bone.constraints.remove(constraint)
        pose_bone.matrix_basis.identity()
    for obj in (rig, *meshes):
        obj.animation_data_clear()
        obj.hide_viewport = False
        obj.hide_render = False
        obj.hide_set(False)

    renamed = 0
    unmapped = []
    existing = set(rig.data.bones.keys())
    for bone in rig.data.bones:
        target = starfield_target_name(bone.name, target_bones)
        if target is None:
            unmapped.append(bone.name)
            continue
        if target != bone.name:
            if target in existing:
                unmapped.append(bone.name)
                continue
            existing.discard(bone.name)
            existing.add(target)
            bone.name = target  # Blender renames matching vertex groups automatically.
        renamed += 1

    bpy.context.scene.frame_set(0)
    export_selection(OUTPUT_GLB, [rig, *meshes], rig)
    size = os.path.getsize(OUTPUT_GLB)
    print(f"[suit-preview] wrote {OUTPUT_GLB} ({size / 1024 / 1024:.1f} MiB)")
    print(f"[suit-preview] {renamed} bones use Starfield names; {len(unmapped)} stay at rest: {unmapped}")
    if not INCLUDE_WORN_HELMET:
        print(f"[suit-preview] excluded {len(worn)} worn-helmet meshes (authored as a socket prop instead)")

    export_helmet_prop()


if __name__ == "__main__":
    try:
        main()
    except ExportError as exc:
        raise SystemExit(f"ERROR: {exc}")
