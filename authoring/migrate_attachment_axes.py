"""Migrate an existing Suit Protocol authoring scene to native NiNode axes.

Run with Blender 5.1:

    blender -b authoring/local/SuitProtocol_HelmetAuthoring.blend \
        -P authoring/migrate_attachment_axes.py

The source scene is never overwritten. The migrated copy is saved beside it as
SuitProtocol_HelmetAuthoring_native_axes.blend.
"""

from __future__ import annotations

import math
import os

import bpy
from mathutils import Matrix


OUTPUT_NAME = "SuitProtocol_HelmetAuthoring_native_axes.blend"
ATTACHMENTS = (
    ("SP_R_Wrist_Node", "SP_Hand_Attachment_EDIT_ME", 50),
    ("SP_C_Hips_Node", "SP_Stow_Attachment_EDIT_ME", 92),
)


def migrate_attachment(node_name: str, guide_name: str, sample_frame: int) -> None:
    blender_basis = bpy.data.objects.get(node_name)
    guide = bpy.data.objects.get(guide_name)
    if blender_basis is None or guide is None:
        raise RuntimeError(f"missing attachment objects: {node_name}, {guide_name}")
    if blender_basis.get("native_starfield_basis"):
        raise RuntimeError(f"{node_name} is already in native Starfield axes")
    if guide.parent != blender_basis:
        raise RuntimeError(f"{guide_name} is not parented directly to {node_name}")
    if guide.rotation_mode != "XYZ":
        raise RuntimeError(f"{guide_name} must use XYZ Euler rotation")

    bpy.context.scene.frame_set(sample_frame)
    bpy.context.view_layer.update()
    old_location = guide.location.copy()
    old_rotation = guide.rotation_euler.copy()
    old_scale = guide.scale.copy()
    collections = tuple(blender_basis.users_collection)

    basis_name = f"{node_name}_BlenderBoneBasis"
    if bpy.data.objects.get(basis_name) is not None:
        raise RuntimeError(f"object already exists: {basis_name}")
    blender_basis.name = basis_name
    blender_basis.show_name = False
    blender_basis.empty_display_size = 0.035
    blender_basis.hide_render = True

    native_node = bpy.data.objects.new(node_name, None)
    for target_collection in collections:
        target_collection.objects.link(native_node)
    native_node.parent = blender_basis
    native_node.matrix_parent_inverse = Matrix.Identity(4)
    native_node.rotation_mode = "XYZ"
    native_node.rotation_euler.z = math.radians(90.0)
    native_node.empty_display_type = "PLAIN_AXES"
    native_node.empty_display_size = 0.07
    native_node.show_name = True
    native_node["native_starfield_basis"] = True
    native_node["blender_bone_axis_correction_degrees"] = 90.0

    # Attachment profiles are static. Clear accidental transform keyframes so
    # they cannot override the converted local values on another scene frame.
    guide.animation_data_clear()
    guide.parent = native_node
    guide.matrix_parent_inverse = Matrix.Identity(4)
    guide.location = (old_location.y, -old_location.x, old_location.z)
    guide.rotation_euler = (
        old_rotation.x,
        old_rotation.y,
        old_rotation.z - math.radians(90.0),
    )
    guide.scale = old_scale
    guide["profile_translation"] = list(guide.location)
    guide["profile_rotation_degrees"] = [
        math.degrees(value) for value in guide.rotation_euler
    ]
    guide["profile_scale"] = guide.scale.x
    guide["note"] = "Native Starfield local transform; copy directly into the profile."


original_frame = bpy.context.scene.frame_current
for attachment in ATTACHMENTS:
    migrate_attachment(*attachment)
bpy.context.scene.frame_set(original_frame)

bpy.context.view_layer.update()
bpy.context.scene["suit_protocol_attachment_axes"] = "native_ninode"

source_path = bpy.data.filepath
if not source_path:
    raise RuntimeError("the source .blend must be saved before migration")
output_path = os.path.join(os.path.dirname(source_path), OUTPUT_NAME)
if os.path.normcase(output_path) == os.path.normcase(source_path):
    raise RuntimeError("refusing to overwrite the source .blend")

bpy.ops.wm.save_as_mainfile(filepath=output_path, compress=True)
print(f"[migration] saved {output_path}")
