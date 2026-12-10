"""Build and export Suit Protocol's pluginless collar condensation vapor NIF.

Node hierarchy exported in upright Z-up collar local space (X-Y horizontal plane
wrapping the neck collar, +Z up along the neck; aligned into Starfield's C_Neck
bone basis by CollarVaporVfx at runtime):

  SuitProtocol_CollarVapor (NiNode root)
   ├── SP_CollarVaporCore  (whisper-thin sculpted primary collar ring plume)
   └── SP_CollarVaporWisp  (secondary phase-shifted outer buoyant halo wisp)

Uses 100% vanilla base-game materials from Starfield - Materials.ba2:
- `Materials\\Effects\\Emissives\\GenericGlow01_White_Dim01.mat` (verified on
  BSGeometry in vanilla `fxgasseousmist_5x5.nif` — soft glowing white mist)
- `Materials\\Effects\\Weather\\Precipitation\\WeatherSystem_Mist_01.mat`
  (vanilla translucent alpha-blended mist halo)
so no loose material INI (`bLoadLooseFiles:Materials`) or ESM plugin is required.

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

MAT_VAPOR_CORE = r"Materials\Effects\Emissives\GenericGlow01_White_Dim01.mat"
MAT_VAPOR_WISP = r"Materials\Effects\Weather\Precipitation\WeatherSystem_Mist_01.mat"


def build_double_sided_vapor_ring(
    name: str,
    profile: list[tuple[float, float, float]],
    radial_segs: int,
    phase: float,
    ripple_r: float,
    ripple_z: float,
    mat_path: str,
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

    mat = bpy.data.materials.get(mat_path) or bpy.data.materials.new(mat_path)
    mesh.materials.append(mat)

    obj = bpy.data.objects.new(name, mesh)
    obj["Material_Path"] = mat_path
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

    # 1. Primary sculpted depressurization collar ring (expands from r~0.06m at scale=0.55
    #    out to r~0.38m at scale=1.95, billowing cleanly outward and upward from the collar seal).
    core_profile = [
        (0.105, -0.014, 0.04),
        (0.128,  0.002, 0.28),
        (0.154,  0.024, 0.56),
        (0.178,  0.050, 0.82),
        (0.196,  0.076, 1.00),
    ]
    build_double_sided_vapor_ring(
        name="SP_CollarVaporCore",
        profile=core_profile,
        radial_segs=24,
        phase=0.35,
        ripple_r=0.011,
        ripple_z=0.009,
        mat_path=MAT_VAPOR_CORE,
        parent=root,
        collection=col,
    )

    # 2. Secondary upper buoyant halo wisp for volumetric mist depth at all 3P camera angles.
    wisp_profile = [
        (0.118,  0.006, 0.06),
        (0.152,  0.030, 0.40),
        (0.190,  0.062, 0.72),
        (0.222,  0.098, 1.00),
    ]
    build_double_sided_vapor_ring(
        name="SP_CollarVaporWisp",
        profile=wisp_profile,
        radial_segs=24,
        phase=2.15,
        ripple_r=0.014,
        ripple_z=0.011,
        mat_path=MAT_VAPOR_WISP,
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
