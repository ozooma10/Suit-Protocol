"""Build Suit Protocol's local, scale-accurate helmet animation scene.

Run with Blender 5.1:

    blender -b "<OSF Animation Tools>/_phaseA_work/helmet_unequip_edited.blend" \
        -P authoring/experiments/build_blender_scene.py

The script intentionally writes the finished .blend under authoring/local/, which
is gitignored because it embeds vanilla Starfield meshes extracted from the
user's own installation.
"""

from __future__ import annotations

import math
import os
import shutil
import sys

import bpy
from mathutils import Matrix, Vector


EXPERIMENTS_ROOT = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(os.path.dirname(EXPERIMENTS_ROOT))
AUTHORING_ROOT = os.path.join(REPO_ROOT, "authoring")
if EXPERIMENTS_ROOT not in sys.path:
    sys.path.insert(0, EXPERIMENTS_ROOT)  # retime_helmet_handoff
from retime_helmet_handoff import retime_action

ASSET_ROOT = os.path.join(AUTHORING_ROOT, "local-assets")
NIF_ROOT = os.path.join(ASSET_ROOT, "nif")
OUTPUT_ROOT = os.path.join(AUTHORING_ROOT, "local")
OUTPUT_BLEND = os.path.join(OUTPUT_ROOT, "SuitProtocol_HelmetAuthoring.blend")
PREVIEW_HAND = os.path.join(OUTPUT_ROOT, "SuitProtocol_preview_hand.png")
PREVIEW_STOW = os.path.join(OUTPUT_ROOT, "SuitProtocol_preview_stow.png")

TOOLS_ROOT = r"C:\Modding\Starfield\OSF Animation Tools"
SOURCE_RIG = os.path.join(TOOLS_ROOT, "_phaseA_work", "human_skeleton.rig")
EXPORT_SCRIPT = os.path.join(TOOLS_ROOT, "blender", "export_af.py")

SUIT_NIFS = (
    "spacesuit_constellation_torso_m.nif",
    "spacesuit_constellation_sleeves_m.nif",
    "spacesuit_constellation_legs_m.nif",
    "spacesuit_constellation_backpack_m.nif",
    "spacesuit_constellation_helmet_m.nif",
)
PROP_NIF = "spacesuit_constellation_helmet_go.nif"

DEFORM_RIG = "armature_obj"
CONTROL_RIG = "rig"
FPS = 30
LAST_FRAME = 98

# These are the actual runtime defaults in Suit Protocol.
HAND_TRANSLATION = (0.0, 0.0, 0.0)
HAND_ROTATION_DEG = (0.0, -90.0, 0.0)
HAND_SCALE = 1.0

STOW_TRANSLATION = (0.168112, 0.234543, -0.108735)
STOW_ROTATION_DEG = (180.0, -90.0, 0.0)
STOW_SCALE = 1.0

# Live C_Hips-from-player-root matrix from the reference idle, converted into
# Blender's display basis (180 degrees around world Z).
STOW_IDLE_NODE_MATRIX = (
    (0.048797, 0.081547, 0.995474, 0.014341),
    (0.555126, 0.826335, -0.094903, 0.006347),
    (-0.830334, 0.557244, -0.004946, 1.049272),
    (0.0, 0.0, 0.0, 1.0),
)

# Legacy Blender preview markers on the retimed 0..98, 30-fps clip. Runtime
# route frames are authored and compiled separately.
UNSEAL_HAND_FRAME = 24
UNSEAL_HEAD_FRAME = 36
UNSEAL_STOW_FRAME = 89
SEAL_HAND_FRAME = 10
SEAL_HEAD_FRAME = 75


class BuildError(RuntimeError):
    pass


def require_file(path: str) -> str:
    if not os.path.isfile(path):
        raise BuildError(f"required file not found: {path}")
    return path


def require_object(name: str, object_type: str) -> bpy.types.Object:
    obj = bpy.data.objects.get(name)
    if obj is None or obj.type != object_type:
        raise BuildError(f"required {object_type.lower()} object not found: {name}")
    return obj


def collection(name: str, parent: bpy.types.Collection | None = None) -> bpy.types.Collection:
    existing = bpy.data.collections.get(name)
    if existing is not None:
        return existing
    result = bpy.data.collections.new(name)
    (parent or bpy.context.scene.collection).children.link(result)
    return result


def move_to_collection(obj: bpy.types.Object, target: bpy.types.Collection) -> None:
    for owner in list(obj.users_collection):
        owner.objects.unlink(obj)
    target.objects.link(obj)


def make_material(
    name: str,
    color: tuple[float, float, float, float],
    *,
    metallic: float = 0.0,
    roughness: float = 0.55,
) -> bpy.types.Material:
    mat = bpy.data.materials.get(name) or bpy.data.materials.new(name)
    mat.diffuse_color = color
    mat.metallic = metallic
    mat.roughness = roughness
    mat.use_nodes = True
    principled = mat.node_tree.nodes.get("Principled BSDF")
    if principled is not None:
        principled.inputs["Base Color"].default_value = color
        principled.inputs["Metallic"].default_value = metallic
        principled.inputs["Roughness"].default_value = roughness
        principled.inputs["Alpha"].default_value = color[3]
    return mat


def assign_material(obj: bpy.types.Object, material: bpy.types.Material) -> None:
    if obj.type != "MESH":
        return
    obj.data.materials.clear()
    obj.data.materials.append(material)
    obj.color = material.diffuse_color


def import_nifs(names: tuple[str, ...]) -> list[bpy.types.Object]:
    before = set(bpy.data.objects)
    result = bpy.ops.import_scene.custom_nif(
        directory=NIF_ROOT + os.sep,
        files=[{"name": name} for name in names],
        assets_folder=ASSET_ROOT,
        skeleton_name=" ",
        max_lod=1,
        load_havok_skeleten=False,
    )
    if "FINISHED" not in result:
        raise BuildError(f"Starfield NIF importer returned {result!r} for {names!r}")
    return [obj for obj in bpy.data.objects if obj not in before]


def starfield_target_name(imported_name: str, target_bones: set[str]) -> str | None:
    if imported_name in target_bones:
        return imported_name
    if imported_name.endswith(".L"):
        candidate = "L_" + imported_name[:-2]
        return candidate if candidate in target_bones else None
    if imported_name.endswith(".R"):
        candidate = "R_" + imported_name[:-2]
        return candidate if candidate in target_bones else None
    aliases = {
        "WEAPON": "Weapon",
        "HandIk.L": "L_HandIk",
        "HandIk.R": "R_HandIk",
    }
    candidate = aliases.get(imported_name)
    return candidate if candidate in target_bones else None


def drive_reference_rig(
    reference: bpy.types.Object, target: bpy.types.Object
) -> tuple[int, list[str]]:
    target_bones = set(target.pose.bones.keys())
    mapped = 0
    unmapped = []
    for pose_bone in reference.pose.bones:
        target_name = starfield_target_name(pose_bone.name, target_bones)
        if target_name is None:
            unmapped.append(pose_bone.name)
            continue
        constraint = pose_bone.constraints.new("COPY_TRANSFORMS")
        constraint.name = "Suit Protocol — follow deform rig"
        constraint.target = target
        constraint.subtarget = target_name
        constraint.owner_space = "WORLD"
        constraint.target_space = "WORLD"
        mapped += 1
    return mapped, unmapped


def make_bone_node(
    name: str,
    rig: bpy.types.Object,
    bone: str,
    target_collection: bpy.types.Collection,
) -> bpy.types.Object:
    blender_basis = bpy.data.objects.new(f"{name}_BlenderBoneBasis", None)
    target_collection.objects.link(blender_basis)
    blender_basis.empty_display_type = "PLAIN_AXES"
    blender_basis.empty_display_size = 0.035
    blender_basis.show_name = False
    blender_basis.hide_render = True
    constraint = blender_basis.constraints.new("COPY_TRANSFORMS")
    constraint.name = f"Follow {bone}"
    constraint.target = rig
    constraint.subtarget = bone
    constraint.owner_space = "WORLD"
    constraint.target_space = "WORLD"

    # Animation IO represents Starfield bones with a -90-degree local Z
    # display-axis correction. Cancel it here so child local transforms are
    # native NiNode transforms and can be copied into profiles verbatim.
    node = bpy.data.objects.new(name, None)
    target_collection.objects.link(node)
    node.parent = blender_basis
    node.matrix_parent_inverse = Matrix.Identity(4)
    node.rotation_mode = "XYZ"
    node.rotation_euler.z = math.radians(90.0)
    node.empty_display_type = "PLAIN_AXES"
    node.empty_display_size = 0.07
    node.show_name = True
    node["native_starfield_basis"] = True
    node["blender_bone_axis_correction_degrees"] = 90.0
    return node


def make_stow_idle_node(
    name: str,
    target_collection: bpy.types.Collection,
) -> bpy.types.Object:
    node = bpy.data.objects.new(name, None)
    target_collection.objects.link(node)
    node.matrix_world = Matrix(STOW_IDLE_NODE_MATRIX)
    node.empty_display_type = "PLAIN_AXES"
    node.empty_display_size = 0.07
    node.show_name = True
    node["native_starfield_basis"] = True
    node["runtime_node"] = "C_Hips"
    node["calibration"] = "captured live-game reference idle"
    return node


def make_attachment(
    name: str,
    parent: bpy.types.Object,
    translation: tuple[float, float, float],
    rotation_degrees: tuple[float, float, float],
    scale: float,
    target_collection: bpy.types.Collection,
) -> bpy.types.Object:
    guide = bpy.data.objects.new(name, None)
    target_collection.objects.link(guide)
    guide.parent = parent
    guide.matrix_parent_inverse = Matrix.Identity(4)
    guide.location = translation
    guide.rotation_mode = "XYZ"
    guide.rotation_euler = tuple(math.radians(value) for value in rotation_degrees)
    guide.scale = (scale, scale, scale)
    guide.empty_display_type = "ARROWS"
    guide.empty_display_size = 0.11
    guide.show_name = True
    guide.color = (1.0, 0.25, 0.05, 1.0)
    guide["profile_translation"] = list(translation)
    guide["profile_rotation_degrees"] = list(rotation_degrees)
    guide["profile_scale"] = scale
    guide["note"] = "Edit this object's local transform; copy values into the helmet profile."
    return guide


def hierarchy(root: bpy.types.Object) -> list[bpy.types.Object]:
    result = [root]
    for child in root.children:
        result.extend(hierarchy(child))
    return result


def worn_helmet_meshes(objects) -> set[bpy.types.Object]:
    meshes = set()
    for obj in objects:
        if str(obj.get("Import_Nif_Path", "")).lower().endswith("spacesuit_constellation_helmet_m.nif"):
            meshes.update(child for child in hierarchy(obj) if child.type == "MESH")
    return meshes


def clone_hierarchy(
    source: bpy.types.Object,
    suffix: str,
    target_collection: bpy.types.Collection,
    parent: bpy.types.Object | None = None,
) -> bpy.types.Object:
    clone = source.copy()
    if source.data is not None:
        clone.data = source.data
    clone.name = f"{source.name}_{suffix}"
    target_collection.objects.link(clone)
    clone.parent = parent
    clone.matrix_parent_inverse = source.matrix_parent_inverse.copy()
    clone.matrix_basis = source.matrix_basis.copy()
    for child in source.children:
        clone_hierarchy(child, suffix, target_collection, clone)
    return clone


def clone_proxy_hierarchy(
    source: bpy.types.Object,
    name: str,
    suffix: str,
    target_collection: bpy.types.Collection,
) -> bpy.types.Object:
    root = bpy.data.objects.new(name, None)
    target_collection.objects.link(root)
    for child in source.children:
        clone_hierarchy(child, suffix, target_collection, root)
    return root


def parent_at_attachment_origin(root: bpy.types.Object, parent: bpy.types.Object) -> None:
    bpy.context.view_layer.update()
    root.parent = parent
    root.matrix_parent_inverse = Matrix.Identity(4)
    root.location = (0.0, 0.0, 0.0)
    root.rotation_mode = "XYZ"
    root.rotation_euler = (0.0, 0.0, 0.0)
    root.scale = (1.0, 1.0, 1.0)
    bpy.context.view_layer.update()


def key_visibility(
    objects: list[bpy.types.Object],
    keyframes: tuple[tuple[int, bool], ...],
) -> None:
    for obj in objects:
        for frame, visible in keyframes:
            obj.hide_viewport = not visible
            obj.hide_render = not visible
            obj.keyframe_insert(data_path="hide_viewport", frame=frame)
            obj.keyframe_insert(data_path="hide_render", frame=frame)


def find_prop_root(objects: list[bpy.types.Object]) -> bpy.types.Object:
    roots = [
        obj
        for obj in objects
        if obj.type == "EMPTY"
        and obj.parent is None
        and "Helmet_GO" in obj.name
    ]
    if len(roots) != 1:
        raise BuildError(f"expected one helmet GO root, found {[obj.name for obj in roots]}")
    return roots[0]


def style_reference_meshes(
    objects: list[bpy.types.Object],
    suit_material: bpy.types.Material,
    visor_material: bpy.types.Material,
) -> list[bpy.types.Object]:
    worn_helmet = worn_helmet_meshes(objects)

    for obj in objects:
        if obj.type != "MESH":
            continue
        material_names = " ".join(
            slot.material.name.lower()
            for slot in obj.material_slots
            if slot.material is not None
        )
        assign_material(
            obj,
            visor_material if "glass" in material_names or "visor" in material_names else suit_material,
        )
    return list(worn_helmet)


def create_camera(
    name: str,
    location: tuple[float, float, float],
    look_at: tuple[float, float, float],
    target_collection: bpy.types.Collection,
    lens: float = 58.0,
) -> bpy.types.Object:
    camera_data = bpy.data.cameras.new(name)
    camera = bpy.data.objects.new(name, camera_data)
    target_collection.objects.link(camera)
    camera.location = location
    camera.rotation_euler = (
        Vector(look_at) - camera.location
    ).to_track_quat("-Z", "Y").to_euler()
    camera_data.lens = lens
    return camera


def create_floor(target_collection: bpy.types.Collection, material: bpy.types.Material) -> None:
    bpy.ops.mesh.primitive_plane_add(size=7.0, location=(0.0, 0.0, 0.0))
    floor = bpy.context.object
    floor.name = "SP_Floor"
    move_to_collection(floor, target_collection)
    assign_material(floor, material)


def add_markers(scene: bpy.types.Scene) -> None:
    scene.timeline_markers.clear()
    for name, frame in (
        ("SEAL • OSF hand prop + suspend stow", SEAL_HAND_FRAME),
        ("UNSEAL • OSF hand prop", UNSEAL_HAND_FRAME),
        ("UNSEAL • hide head + commit", UNSEAL_HEAD_FRAME),
        ("SEAL • destroy OSF prop + show head + commit", SEAL_HEAD_FRAME),
        ("UNSEAL • destroy OSF prop + create persistent stow", UNSEAL_STOW_FRAME),
    ):
        scene.timeline_markers.new(name, frame=frame)


def embed_text(name: str, body: str) -> None:
    text = bpy.data.texts.get(name) or bpy.data.texts.new(name)
    text.clear()
    text.write(body)


def render_preview(
    scene: bpy.types.Scene,
    camera: bpy.types.Object,
    frame: int,
    path: str,
) -> None:
    scene.camera = camera
    scene.frame_set(frame)
    scene.render.filepath = path
    bpy.ops.render.render(write_still=True)


def main() -> None:
    retimed_curves = retime_action()
    os.makedirs(OUTPUT_ROOT, exist_ok=True)
    require_file(EXPORT_SCRIPT)
    require_file(SOURCE_RIG)
    for nif_name in (*SUIT_NIFS, PROP_NIF):
        require_file(os.path.join(NIF_ROOT, nif_name))

    scene = bpy.context.scene
    scene.name = "Suit Protocol — Helmet Authoring"
    scene.render.fps = FPS
    scene.frame_start = 0
    scene.frame_end = LAST_FRAME
    scene.unit_settings.system = "METRIC"
    scene.unit_settings.scale_length = 1.0
    scene["sp_clip"] = "helmet_unequip"
    scene["sp_note"] = "Frame 24: OSF hand prop/commit. Frame 89: separate persistent stow."

    deform = require_object(DEFORM_RIG, "ARMATURE")
    control = require_object(CONTROL_RIG, "ARMATURE")

    root_collection = collection("SP_AUTHORING")
    exact_suit_collection = collection("SP_Exact_Constellation_Suit", root_collection)
    prop_collection = collection("SP_Helmet_Proxy_Preview", root_collection)
    guide_collection = collection("SP_Attachment_Guides_EDIT_ME", root_collection)
    stage_collection = collection("SP_Stage", root_collection)

    suit_white = make_material("SP Suit Reference", (0.72, 0.75, 0.77, 1.0), metallic=0.1)
    helmet_white = make_material("SP Helmet Proxy", (0.82, 0.84, 0.85, 1.0), metallic=0.15)
    visor = make_material("SP Visor", (0.045, 0.075, 0.085, 1.0), metallic=0.45, roughness=0.2)
    floor_material = make_material("SP Floor", (0.07, 0.085, 0.105, 1.0), roughness=0.85)

    suit_objects = import_nifs(SUIT_NIFS)
    reference_rigs = [obj for obj in suit_objects if obj.type == "ARMATURE"]
    if len(reference_rigs) != 1:
        raise BuildError(
            f"expected one imported suit armature, found {[obj.name for obj in reference_rigs]}"
        )
    reference_rig = reference_rigs[0]
    reference_rig.name = "SP_ExactSuit_ReferenceRig"
    reference_rig.data.name = reference_rig.name
    reference_rig.hide_set(True)
    reference_rig.hide_render = True
    reference_rig.display_type = "WIRE"
    mapped, unmapped = drive_reference_rig(reference_rig, deform)
    reference_rig["mapped_to_animation_rig"] = mapped
    reference_rig["unmapped_reference_bones"] = unmapped
    for obj in suit_objects:
        move_to_collection(obj, exact_suit_collection)
    worn_helmet = style_reference_meshes(suit_objects, suit_white, visor)
    key_visibility(
        worn_helmet,
        ((0, True), (UNSEAL_HEAD_FRAME - 1, True), (UNSEAL_HEAD_FRAME, False)),
    )

    prop_objects = import_nifs((PROP_NIF,))
    source_prop_root = find_prop_root(prop_objects)
    for obj in prop_objects:
        move_to_collection(obj, prop_collection)
        if obj.type == "MESH":
            assign_material(
                obj,
                visor if obj.name.endswith(":1") else helmet_white,
            )
    hand_root = clone_proxy_hierarchy(
        source_prop_root, "SP_Helmet_Hand_Proxy", "HAND", prop_collection
    )
    stow_root = clone_proxy_hierarchy(
        source_prop_root, "SP_Helmet_Stow_Proxy", "STOW", prop_collection
    )
    for obj in reversed(hierarchy(source_prop_root)):
        bpy.data.objects.remove(obj, do_unlink=True)

    hand_node = make_bone_node(
        "SP_R_AnimObject1_Node", deform, "R_AnimObject1", guide_collection
    )
    make_bone_node(
        "SP_C_Hips_Animation_Node", deform, "C_Hips", guide_collection
    )
    stow_node = make_stow_idle_node("SP_C_Hips_Node", guide_collection)
    hand_guide = make_attachment(
        "SP_Hand_Attachment_EDIT_ME",
        hand_node,
        HAND_TRANSLATION,
        HAND_ROTATION_DEG,
        HAND_SCALE,
        guide_collection,
    )
    stow_guide = make_attachment(
        "SP_Stow_Attachment_EDIT_ME",
        stow_node,
        STOW_TRANSLATION,
        STOW_ROTATION_DEG,
        STOW_SCALE,
        guide_collection,
    )

    parent_at_attachment_origin(hand_root, hand_guide)
    parent_at_attachment_origin(stow_root, stow_guide)

    key_visibility(
        hierarchy(hand_root),
        (
            (0, False),
            (UNSEAL_HAND_FRAME - 1, False),
            (UNSEAL_HAND_FRAME, True),
            (UNSEAL_STOW_FRAME - 1, True),
            (UNSEAL_STOW_FRAME, False),
        ),
    )
    key_visibility(
        hierarchy(stow_root),
        ((0, False), (UNSEAL_STOW_FRAME - 1, False), (UNSEAL_STOW_FRAME, True)),
    )

    # The clean body is useful for face/hand clearance; hide the body under the exact suit.
    clean_body = bpy.data.objects.get("Clean_Body_M")
    if clean_body is not None:
        clean_body.hide_viewport = True
        clean_body.hide_render = True

    create_floor(stage_collection, floor_material)
    hand_camera = create_camera(
        "SP_Camera_Hand",
        (1.85, -2.25, 1.48),
        (-0.1, -0.03, 1.2),
        stage_collection,
        lens=68.0,
    )
    stow_camera = create_camera(
        "SP_Camera_RearStow",
        (-1.05, 1.45, 1.12),
        (-0.12, 0.08, 0.9),
        stage_collection,
        lens=70.0,
    )

    add_markers(scene)
    scene.render.engine = "BLENDER_WORKBENCH"
    scene.render.resolution_x = 640
    scene.render.resolution_y = 760
    scene.render.resolution_percentage = 100
    scene.render.image_settings.file_format = "PNG"
    scene.display.shading.light = "STUDIO"
    scene.display.shading.color_type = "MATERIAL"
    scene.display.shading.show_shadows = True
    scene.display.shading.show_cavity = True
    scene.display.shading.cavity_type = "WORLD"
    scene.display.shading.show_specular_highlight = True
    scene.render.film_transparent = False

    readme = f"""Suit Protocol — helmet animation authoring scene

WHAT IS ALREADY SET UP
- Blender 5.1 / 30 fps / frames 0..98 (3.3 seconds).
- Auto-Rig Pro control rig: object "{CONTROL_RIG}".
- Starfield export skeleton: object "{DEFORM_RIG}".
- Exact Constellation suit and helmet geometry at game scale.
- Current unequip animation on the control rig.
- Legacy preview markers for the route handoff workflow.

HOW TO ANIMATE
1. Select "{CONTROL_RIG}" and enter Pose Mode.
2. Work mainly at frames 0, 24, 36, 50, 75, 89, and 98.
3. At frame 24 OSF creates a scene-owned prop under R_AnimObject1.
4. The worn helmet remains visible until frame 36 so its active face light survives
   the initial near-face handoff; the retimer holds the complete upper-body grip pose,
   co-locates the R_AnimObject1 carrier for the swap, then eases the proxy back onto
   its authored path.
5. Make the right fingers close around the helmet rim/handle and keep contact stable.
6. At frame 89 OSF destroys that prop and Suit Protocol creates a different
   persistent visual at the rear stow guide.

HOW TO TUNE PLACEMENT
- Select "SP_Hand_Attachment_EDIT_ME" or "SP_Stow_Attachment_EDIT_ME".
- Edit its LOCAL Location / Rotation XYZ / Scale.
- Copy hand values to the OSF action and stow values to the Suit Protocol profile.
- The parent node cancels Animation IO's 90-degree Blender bone-axis correction.
- The stow parent uses a captured live-game C_Hips reference pose. In game the
  persistent visual remains parented to C_Hips so it follows pelvis and body animation.
- Do not move the helmet mesh children to tune the mod; move the guide.

EXPORT
- In the Text Editor, open "export_af.py" and click Run Script once.
- Press F3 and run "Export SF Animation (.af)".
- human_skeleton.rig is copied beside this .blend automatically.
"""
    embed_text("SP_README_FIRST", readme)
    with open(EXPORT_SCRIPT, "r", encoding="utf-8") as handle:
        embed_text("export_af.py", handle.read())

    shutil.copy2(SOURCE_RIG, os.path.join(OUTPUT_ROOT, "human_skeleton.rig"))

    render_preview(scene, hand_camera, 50, PREVIEW_HAND)
    render_preview(scene, stow_camera, 92, PREVIEW_STOW)

    scene.camera = hand_camera
    scene.frame_set(UNSEAL_HAND_FRAME)
    bpy.context.view_layer.objects.active = control
    control.select_set(True)
    bpy.ops.wm.save_as_mainfile(filepath=OUTPUT_BLEND, compress=True)

    print(f"[scene] saved {OUTPUT_BLEND}")
    print(f"[scene] light-preserving handoff retimed {retimed_curves} curves")
    print(f"[scene] suit reference mapped {mapped} bones; {len(unmapped)} remain at imported rest")
    print(f"[scene] previews {PREVIEW_HAND} and {PREVIEW_STOW}")


if __name__ == "__main__":
    try:
        main()
    except BuildError as exc:
        raise SystemExit(f"ERROR: {exc}")
