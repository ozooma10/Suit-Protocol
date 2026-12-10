"""Build and export Suit Protocol's pluginless collar condensation vapor NIF.

Node hierarchy exported in upright Z-up collar local space (X-Y horizontal plane
wrapping the neck collar, +Z up along the neck; aligned into Starfield's C_Neck
bone basis by CollarVaporVfx at runtime):

  SuitProtocol_CollarVapor (NiNode root)
   ├── SP_CollarVaporCore  (whisper-thin sculpted primary collar ring plume)
   └── SP_CollarVaporWisp  (secondary phase-shifted outer buoyant halo wisp)

Uses 100% vanilla base-game material from Starfield - Materials.ba2
(`Materials\\Effects\\Powers\\PersonalAtmosphereDistortion.mat`, verified in
`meshes/effects/powers/personalatmosphereair.nif`) so no loose material INI
(`bLoadLooseFiles:Materials`) or ESM plugin is required.

Run with Blender 5.1:
  blender -b --python authoring/build_collar_vapor_nif.py
"""
from __future__ import annotations

import json
import math
import shutil
import sys
from pathlib import Path

import bmesh
import bpy
from mathutils import Vector

ADDON_ROOT = r"C:\Users\skunko\AppData\Roaming\Blender Foundation\Blender\5.1\scripts\addons"
if ADDON_ROOT not in sys.path:
    sys.path.append(ADDON_ROOT)
from starfield_blender_extension import MeshConverter

REPO = Path(__file__).resolve().parents[1]
DIST = REPO / "dist"
STAGE = REPO / "build" / "collar-vapor-nif"

MAT_VAPOR = r"Materials\Effects\Powers\PersonalAtmosphereDistortion.mat"


def build_double_sided_vapor_ring(
    name: str,
    profile: list[tuple[float, float, float]],
    radial_segs: int,
    phase: float,
    ripple_r: float,
    ripple_z: float,
    parent: bpy.types.Object,
    collection: bpy.types.Collection,
) -> bpy.types.Object:
    """Build a whisper-thin double-sided organic vapor crown with seamless cylindrical UVs.

    `profile` is a list of (radius_m, z_m, v_coord) stations from inner collar lip
    to outer dissipated crest. A subtle multi-harmonic circumferential undulation
    breaks geometric uniformity so the puff reads as a real depressurization vent.
    """
    bm = bmesh.new()
    uv_layer = bm.loops.layers.uv.verify()

    # Build outer-facing and inner-facing (inset by 0.6 mm) shells so the thin vapor
    # plume remains cleanly visible from every 3P angle without backface dropout.
    for side_sign, thickness in ((1.0, 0.0), (-1.0, -0.0006)):
        rings: list[list[bmesh.types.BMVert]] = []
        for s_idx, (base_r, base_z, _v) in enumerate(profile):
            ring: list[bmesh.types.BMVert] = []
            # Taper undulation near the collar gasket (station 0) and flare outward.
            station_t = s_idx / max(1, len(profile) - 1)
            amp = 0.25 + 0.75 * station_t
            for k in range(radial_segs):
                theta = 2.0 * math.pi * k / radial_segs
                wave = (
                    0.50 * math.sin(3.0 * theta + phase)
                    + 0.32 * math.cos(5.0 * theta - 0.7 * phase)
                    + 0.18 * math.sin(7.0 * theta + 1.3 * phase)
                )
                r = max(0.02, base_r + thickness + amp * ripple_r * wave)
                z = base_z + amp * ripple_z * (
                    0.60 * math.cos(3.0 * theta + phase + 0.4)
                    + 0.40 * math.sin(6.0 * theta - phase)
                )
                ring.append(bm.verts.new(Vector((r * math.cos(theta), r * math.sin(theta), z))))
            rings.append(ring)

        for s_idx in range(len(profile) - 1):
            r0 = rings[s_idx]
            r1 = rings[s_idx + 1]
            v0 = profile[s_idx][2]
            v1 = profile[s_idx + 1][2]
            for k in range(radial_segs):
                k2 = (k + 1) % radial_segs
                u0 = k / radial_segs
                u1 = (k + 1) / radial_segs
                if side_sign > 0.0:
                    verts = (r0[k], r0[k2], r1[k2], r1[k])
                    uvs = ((u0, v0), (u1, v0), (u1, v1), (u0, v1))
                else:
                    verts = (r0[k2], r0[k], r1[k], r1[k2])
                    uvs = ((u1, v0), (u0, v0), (u0, v1), (u1, v1))
                face = bm.faces.new(verts)
                for loop, uv in zip(face.loops, uvs):
                    loop[uv_layer].uv = uv

    bmesh.ops.triangulate(bm, faces=bm.faces[:])

    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    mesh.polygons.foreach_set("use_smooth", [True] * len(mesh.polygons))
    mesh.update()

    mat = bpy.data.materials.get(MAT_VAPOR) or bpy.data.materials.new(MAT_VAPOR)
    mesh.materials.append(mat)

    obj = bpy.data.objects.new(name, mesh)
    obj["Material_Path"] = MAT_VAPOR
    obj.parent = parent
    collection.objects.link(obj)
    return obj


def build_scene() -> bpy.types.Object:
    for obj in list(bpy.data.objects):
        bpy.data.objects.remove(obj, do_unlink=True)
    for mesh in list(bpy.data.meshes):
        bpy.data.meshes.remove(mesh, do_unlink=True)
    col = bpy.context.scene.collection

    root = bpy.data.objects.new("SuitProtocol_CollarVapor", None)
    root.empty_display_type = "PLAIN_AXES"
    col.objects.link(root)

    # 1. Primary sculpted depressurization collar ring (expands from r~0.04m at scale=0.35
    #    out to r~0.25m at scale=1.45, gently curving upward from the collar seal).
    core_profile = [
        (0.098, -0.010, 0.05),
        (0.116, -0.002, 0.30),
        (0.138,  0.012, 0.58),
        (0.160,  0.028, 0.82),
        (0.174,  0.042, 1.00),
    ]
    build_double_sided_vapor_ring(
        name="SP_CollarVaporCore",
        profile=core_profile,
        radial_segs=24,
        phase=0.35,
        ripple_r=0.007,
        ripple_z=0.005,
        parent=root,
        collection=col,
    )

    # 2. Secondary whisper-thin upper buoyant halo wisp for volumetric depth at all camera angles.
    wisp_profile = [
        (0.110,  0.004, 0.08),
        (0.138,  0.018, 0.42),
        (0.168,  0.036, 0.74),
        (0.192,  0.056, 1.00),
    ]
    build_double_sided_vapor_ring(
        name="SP_CollarVaporWisp",
        profile=wisp_profile,
        radial_segs=24,
        phase=2.15,
        ripple_r=0.009,
        ripple_z=0.006,
        parent=root,
        collection=col,
    )

    return root


def main() -> None:
    if STAGE.exists():
        shutil.rmtree(STAGE)
    STAGE.mkdir(parents=True, exist_ok=True)

    root = build_scene()
    bpy.ops.object.select_all(action="DESELECT")
    root.select_set(True)
    bpy.context.view_layer.objects.active = root

    staged_nif = STAGE / "collar_vapor_puff.nif"
    res = bpy.ops.export_scene.custom_nif(
        filepath=str(staged_nif),
        export_template="None",
        WEIGHTS=False,
        export_material=False,
        export_sf_mesh_open_folder=False,
        export_sf_mesh_hash_result=True,
        use_internal_geom_data=False,
    )
    if "FINISHED" not in res or not staged_nif.is_file():
        raise RuntimeError(f"NIF export failed: {res}")

    # Roundtrip verification via MeshConverter
    parsed = json.loads(MeshConverter.ImportNifAsJson(str(staged_nif), False, ""))
    geos = parsed.get("geometries", [])
    if len(geos) != 2:
        raise RuntimeError(f"Expected 2 geometries in exported NIF, got {len(geos)}")

    dst_nif = DIST / "Meshes" / "SuitProtocol" / "collar_vapor_puff.nif"
    dst_nif.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(staged_nif, dst_nif)

    copied_meshes = []
    for geo in geos:
        factory = geo["geo_mesh_lod"][0]["factory_path"].replace("\\", "/")
        src_mesh = STAGE / "geometries" / (factory + ".mesh")
        if not src_mesh.is_file():
            raise FileNotFoundError(f"Missing exported mesh: {src_mesh}")
        dst_mesh = DIST / "Geometries" / (factory + ".mesh")
        dst_mesh.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src_mesh, dst_mesh)
        copied_meshes.append((factory, geo.get("mat_path"), geo["geo_mesh_lod"][0]["num_vertices"]))

    print("EXPORT_OK:", dst_nif)
    for factory, mat, nv in copied_meshes:
        print(f"  MESH {factory}.mesh ({nv} verts) -> {mat}")


if __name__ == "__main__":
    main()
