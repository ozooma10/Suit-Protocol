"""Build and export Suit Protocol's grounded EVA belt-carabiner quickdraw NIF.

Node hierarchy exported in BeltAnchor local space (+X outward, +Y forward-right
belt tangent, +Z up; origin at back face of belt clip flush on spacesuit belt):

  SuitProtocol_BeltTether (BSFadeNode / NiNode root)
   ├── BeltClip          (EVA belt clamp bracket, MetalSteel02_Gray01.mat)
   ├── BeltDRing         (hinge D-ring eye at pivot, MetalSteel02_Gray01.mat)
   └── TetherPivot       (child NiNode at (0.012, 0.0, -0.015) — pendulum driven!)
         ├── QuickdrawWebbing  (tactical nylon strap, PlasticPlainMatte02_Black01.mat)
         ├── CarabinerBody     (D-shaped EVA carabiner spine/basket, MetalSteel02_Gray01.mat)
         └── CarabinerGate     (child NiNode at lower gate hinge — spring-latch driven!)
               └── SP_CarabinerGate (locking gate bar + knurled sleeve, NAMetalGoldPattern01b.mat)

Uses 100% vanilla base-game materials from Starfield - Materials.ba2 so no loose
material INI (bLoadLooseFiles:Materials) or ESM plugin is required.

Run with Blender 5.1:
  blender -b --python authoring/build_belt_tether_nif.py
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
STAGE = REPO / "build" / "belt-tether-nif"

MAT_STEEL = r"Materials\SetDressing\Common_MaterialSwaps\Metal\MetalSteel02_Gray01.mat"
MAT_WEBBING = r"Materials\SetDressing\Common_MaterialSwaps\Plastic\PlasticPlainMatte02_Black01.mat"
MAT_GATE_GOLD = r"Materials\Architecture\City\NewAtlantis\NAMetalGoldPattern01b.mat"

# Must stay aligned with src/Core/BeltTether.cpp kBasePivotOrigin.
PIVOT_ORIGIN = Vector((0.012, 0.0, -0.015))


def box_project_uvs(bm: bmesh.types.BMesh, uv_scale: float = 4.0) -> None:
    """Assign clean box-projected UVs (tileable PBR texel density ~4 repeats/m)."""
    uv_layer = bm.loops.layers.uv.verify()
    bm.faces.ensure_lookup_table()
    for face in bm.faces:
        n = face.normal
        ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
        for loop in face.loops:
            co = loop.vert.co
            if az >= ax and az >= ay:
                u, v = co.x * uv_scale, co.y * uv_scale
            elif ax >= ay and ax >= az:
                u, v = co.y * uv_scale, co.z * uv_scale
            else:
                u, v = co.x * uv_scale, co.z * uv_scale
            loop[uv_layer].uv = (u, v)


def finalize_mesh_obj(
    name: str,
    bm: bmesh.types.BMesh,
    mat_path: str,
    parent: bpy.types.Object,
    collection: bpy.types.Collection,
) -> bpy.types.Object:
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    box_project_uvs(bm, uv_scale=4.5)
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


def add_beveled_box(bm: bmesh.types.BMesh, center: Vector, size: Vector, bevel: float, segments: int = 2) -> None:
    ret = bmesh.ops.create_cube(bm, size=1.0)
    verts = ret["verts"]
    for v in verts:
        v.co.x = v.co.x * size.x + center.x
        v.co.y = v.co.y * size.y + center.y
        v.co.z = v.co.z * size.z + center.z
    edges = list({e for v in verts for e in v.link_edges})
    if bevel > 0.0:
        bmesh.ops.bevel(bm, geom=edges, offset=bevel, segments=segments, affect="EDGES", clamp_overlap=True)


def add_swept_tube(
    bm: bmesh.types.BMesh,
    points: list[Vector],
    radii: list[float],
    closed: bool,
    segs: int = 14,
) -> None:
    rings = []
    n = len(points)
    for i in range(n):
        p = points[i]
        r = radii[i]
        if closed:
            t = (points[(i + 1) % n] - points[(i - 1) % n]).normalized()
        elif i == 0:
            t = (points[1] - points[0]).normalized()
        elif i == n - 1:
            t = (points[-1] - points[-2]).normalized()
        else:
            t = (points[i + 1] - points[i - 1]).normalized()
        ref = Vector((0.0, 1.0, 0.0)) if abs(t.y) < 0.85 else Vector((1.0, 0.0, 0.0))
        u = t.cross(ref).normalized()
        v = t.cross(u).normalized()
        ring = []
        for s in range(segs):
            ang = 2.0 * math.pi * s / segs
            # Slight oval cross-section (thinner along Y, taller along spine radial) like real forged carabiners
            ring.append(bm.verts.new(p + r * (0.90 * math.cos(ang) * u + 1.05 * math.sin(ang) * v)))
        rings.append(ring)

    count = n if closed else n - 1
    for i in range(count):
        r0 = rings[i]
        r1 = rings[(i + 1) % n]
        for s in range(segs):
            s2 = (s + 1) % segs
            bm.faces.new((r0[s], r0[s2], r1[s2], r1[s]))
    if not closed:
        bm.faces.new(list(reversed(rings[0])))
        bm.faces.new(rings[-1])


def build_scene() -> bpy.types.Object:
    for obj in list(bpy.data.objects):
        bpy.data.objects.remove(obj, do_unlink=True)
    for mesh in list(bpy.data.meshes):
        bpy.data.meshes.remove(mesh, do_unlink=True)
    col = bpy.context.scene.collection

    root = bpy.data.objects.new("SuitProtocol_BeltTether", None)
    root.empty_display_type = "PLAIN_AXES"
    col.objects.link(root)

    # 1. BeltClip (EVA MOLLE / belt clamp bracket; anchor X=0 sits 6 mm inside belt surface,
    #    so extending the backing to X=-5 mm guarantees solid seating on curved belts with no gap shadow)
    bm_clip = bmesh.new()
    # Main clamp plate (24 mm wide along Y, 30 mm tall along Z, X spans -5.0 mm .. +10.0 mm)
    add_beveled_box(bm_clip, Vector((0.0025, 0.0, 0.0)), Vector((0.015, 0.024, 0.030)), bevel=0.0024, segments=2)
    # Recessed center rib / mounting lug bridging plate (+5..+10 mm) into D-ring eye (+12 mm)
    add_beveled_box(bm_clip, Vector((0.0090, 0.0, -0.009)), Vector((0.008, 0.015, 0.013)), bevel=0.0018, segments=2)
    finalize_mesh_obj("SP_BeltClip", bm_clip, MAT_STEEL, root, col)

    # 2. BeltDRing (horizontal D-ring eye centered right at PIVOT_ORIGIN)
    bm_dring = bmesh.new()
    d_pts = []
    d_rads = []
    for k in range(18):
        ang = 2.0 * math.pi * k / 18
        p = PIVOT_ORIGIN + Vector((0.0, 0.009 * math.cos(ang), 0.0065 * math.sin(ang)))
        d_pts.append(p)
        d_rads.append(0.0023)
    add_swept_tube(bm_dring, d_pts, d_rads, closed=True, segs=10)
    finalize_mesh_obj("SP_BeltDRing", bm_dring, MAT_STEEL, root, col)

    # 3. TetherPivot child NiNode (origin at PIVOT_ORIGIN; pendulum rotates this node!)
    pivot = bpy.data.objects.new("TetherPivot", None)
    pivot.empty_display_type = "PLAIN_AXES"
    pivot.location = PIVOT_ORIGIN
    pivot.parent = root
    col.objects.link(pivot)

    # 3a. QuickdrawWebbing (tactical nylon quickdraw dogbone, z = +0.003 down to -0.041)
    bm_web = bmesh.new()
    add_beveled_box(bm_web, Vector((0.0, 0.0, -0.019)), Vector((0.0060, 0.0185, 0.044)), bevel=0.0016, segments=2)
    # Stitched keeper sleeves near top D-ring & bottom carabiner eye
    add_beveled_box(bm_web, Vector((0.0, 0.0, -0.006)), Vector((0.0080, 0.0205, 0.007)), bevel=0.0014, segments=2)
    add_beveled_box(bm_web, Vector((0.0, 0.0, -0.034)), Vector((0.0080, 0.0205, 0.007)), bevel=0.0014, segments=2)
    finalize_mesh_obj("SP_QuickdrawWebbing", bm_web, MAT_WEBBING, pivot, col)

    # 3b. CarabinerBody (forged D-shaped EVA carabiner in X-Z plane of TetherPivot,
    #     spanning z = -0.036 down to z = -0.104; collar cradle sits at (0.004, 0, -0.090))
    z_top = -0.036
    z_bot = -0.104
    z_mid = 0.5 * (z_top + z_bot)
    half_h = 0.5 * (z_top - z_bot)  # +0.034
    w_in = -0.017
    w_out = +0.024
    body_2d = [
        (w_out * 0.68, +half_h * 0.66, 0.0044),  # upper nose latch
        (w_out * 0.34, +half_h * 0.96, 0.0045),  # top outer curve
        (-0.006,       +half_h * 1.00, 0.0046),  # top eye (webbing loop sits here)
        (w_in * 0.92,  +half_h * 0.72, 0.0048),  # upper spine
        (w_in,         +half_h * 0.18, 0.0049),  # mid-upper spine
        (w_in,         -half_h * 0.36, 0.0049),  # mid-lower spine
        (w_in * 0.86,  -half_h * 0.82, 0.0048),  # lower inner bend
        (+0.002,       -half_h * 1.04, 0.0050),  # bottom basket (under collar lip!)
        (w_out * 0.76, -half_h * 0.94, 0.0047),  # bottom outer bend
        (w_out * 1.04, -half_h * 0.56, 0.0046),  # lower gate hinge
    ]
    bm_cara = bmesh.new()
    add_swept_tube(
        bm_cara,
        [Vector((x, 0.0, z_mid + z)) for (x, z, _) in body_2d],
        [r for (_, _, r) in body_2d],
        closed=False,
        segs=14,
    )
    finalize_mesh_obj("SP_CarabinerBody", bm_cara, MAT_STEEL, pivot, col)

    # 3c. CarabinerGate child NiNode (origin at lower gate hinge; spring-latch rotates this node!)
    gate_hinge = Vector((w_out * 1.04, 0.0, z_mid - half_h * 0.56))
    gate_pivot = bpy.data.objects.new("CarabinerGate", None)
    gate_pivot.empty_display_type = "PLAIN_AXES"
    gate_pivot.location = gate_hinge
    gate_pivot.parent = pivot
    col.objects.link(gate_pivot)

    # Spring locking gate + wider screwlock barrel sleeve on visible outward side,
    # authored in CarabinerGate local coordinates (origin at lower gate hinge).
    gate_2d = [
        (w_out * 1.04, -half_h * 0.56, 0.0038),
        (w_out * 0.96, -half_h * 0.28, 0.0038),
        (w_out * 0.90, -half_h * 0.16, 0.0054),  # locking barrel lower shoulder
        (w_out * 0.84, +half_h * 0.24, 0.0054),  # locking barrel upper shoulder
        (w_out * 0.78, +half_h * 0.36, 0.0038),
        (w_out * 0.68, +half_h * 0.66, 0.0038),
    ]
    bm_gate = bmesh.new()
    add_swept_tube(
        bm_gate,
        [Vector((x, 0.0, z_mid + z)) - gate_hinge for (x, z, _) in gate_2d],
        [r for (_, _, r) in gate_2d],
        closed=False,
        segs=12,
    )
    finalize_mesh_obj("SP_CarabinerGate", bm_gate, MAT_GATE_GOLD, gate_pivot, col)

    return root


def main() -> None:
    if STAGE.exists():
        shutil.rmtree(STAGE)
    STAGE.mkdir(parents=True, exist_ok=True)

    root = build_scene()
    bpy.ops.object.select_all(action="DESELECT")
    root.select_set(True)
    bpy.context.view_layer.objects.active = root

    staged_nif = STAGE / "helmet_carabiner.nif"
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
    found_pivot = None
    found_gate = None

    def walk(node, under_pivot: bool = False):
        nonlocal found_pivot, found_gate
        name = node.get("name")
        in_pivot = under_pivot or (name == "TetherPivot")
        if name == "TetherPivot":
            found_pivot = node
        elif name == "CarabinerGate" and under_pivot:
            found_gate = node
        for c in node.get("children", []):
            walk(c, in_pivot)

    walk(parsed)
    if found_pivot is None:
        raise RuntimeError("Exported NIF is missing required TetherPivot child NiNode!")
    if found_gate is None:
        raise RuntimeError("Exported NIF is missing required CarabinerGate child NiNode under TetherPivot!")

    geos = parsed.get("geometries", [])
    if len(geos) != 5:
        raise RuntimeError(f"Expected 5 geometries in exported NIF, got {len(geos)}")

    # Stage into dist/Meshes/SuitProtocol/ and dist/Geometries/
    dst_nif = DIST / "Meshes" / "SuitProtocol" / "helmet_carabiner.nif"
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
    print("PIVOT_MATRIX:", found_pivot.get("matrix"))
    print("GATE_MATRIX:", found_gate.get("matrix"))
    for factory, mat, nv in copied_meshes:
        print(f"  MESH {factory}.mesh ({nv} verts) -> {mat}")


if __name__ == "__main__":
    main()
