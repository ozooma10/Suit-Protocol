"""Build and export Suit Protocol's grounded EVA belt-carabiner quickdraw NIF.

Optimized 4-draw-call hierarchy exported in BeltAnchor local space (+X outward,
+Y forward-right belt tangent, +Z up; origin near back face of belt clip flush
on spacesuit belt):

  SuitProtocol_BeltTether (BSFadeNode / NiNode root)
   ├── SP_BeltClip         (belt clamp bracket + clevis lug + integrated bail, MetalSteel02_Gray01.mat)
   └── TetherPivot         (child NiNode at (0.012, 0.0, -0.015) — pendulum driven!)
         ├── SP_QuickdrawWebbing (sculpted nylon quickdraw dogbone, PlasticPlainMatte02_Black01.mat)
         ├── SP_CarabinerBody    (curvature-adaptive forged D-carabiner, MetalSteel02_Gray01.mat)
         └── SP_CarabinerGate    (locking gate bar + chamfered screwlock barrel, NAMetalGoldPattern01b.mat)

Topology & shading principles:
- Theoretical minimum 4 draw calls for 2 rigid transform domains x 3 vanilla materials
  (static steel clip + hinge bail merged on root; unused CarabinerGate NiNode flattened).
- Face-weighted custom normals on 1-segment chamfered hard surfaces (zero pillow shading,
  zero unnecessary normal splits).
- Curvature-adaptive planar-framed swept tubes (zero frame-twist kinks, straight spine uses
  a single span, arcs get smooth silhouette density, 6-8 cross-section segments).
- Continuous single-seam tubular/strip UVs placed on hidden interior/belt-facing faces
  (eliminates box-projection UV vertex explosion and tangent discontinuities).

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
UV_SCALE = 4.5


def cap_ring_quads(bm: bmesh.types.BMesh, ring: list[bmesh.types.BMVert], reverse: bool) -> list[bmesh.types.BMFace]:
    """Close an even-sided ring cleanly with quad/tri strips instead of a high-valence pole fan."""
    verts = list(reversed(ring)) if reverse else list(ring)
    n = len(verts)
    faces: list[bmesh.types.BMFace] = []
    if n < 3:
        return faces
    # Fan-free strip across the ring: pairs opposite sides (0, 1, n-1), (1, 2, n-2, n-1), ...
    lo = 0
    hi = n - 1
    while hi - lo >= 2:
        if hi - lo == 2:
            faces.append(bm.faces.new((verts[lo], verts[lo + 1], verts[hi])))
            break
        faces.append(bm.faces.new((verts[lo], verts[lo + 1], verts[hi - 1], verts[hi])))
        lo += 1
        hi -= 1
    return faces


def assign_planar_cap_uvs(
    faces: list[bmesh.types.BMFace],
    uv_layer,
    origin: Vector,
    u_axis: Vector,
    v_axis: Vector,
    uv_scale: float = UV_SCALE,
) -> None:
    """Assign distortion-free planar UVs to cap faces."""
    for f in faces:
        for loop in f.loops:
            d = loop.vert.co - origin
            loop[uv_layer].uv = (d.dot(u_axis) * uv_scale, d.dot(v_axis) * uv_scale)


def add_chamfered_box_with_uvs(
    bm: bmesh.types.BMesh,
    center: Vector,
    size: Vector,
    bevel: float,
    uv_scale: float = UV_SCALE,
) -> list[bmesh.types.BMFace]:
    """Create a 1-segment convex-chamfered box with continuous front-unfolded UVs.

    Unfolding from the +X outward face places all UV seams on the belt-facing -X rear
    perimeter, eliminating visible seams and minimizing GPU vertex splits.
    """
    uv_layer = bm.loops.layers.uv.verify()
    ret = bmesh.ops.create_cube(bm, size=1.0)
    verts = ret["verts"]
    for v in verts:
        v.co.x = v.co.x * size.x + center.x
        v.co.y = v.co.y * size.y + center.y
        v.co.z = v.co.z * size.z + center.z

    edges = list({e for v in verts for e in v.link_edges})
    if bevel > 0.0:
        bev = bmesh.ops.bevel(
            bm,
            geom=edges,
            offset=bevel,
            offset_type="OFFSET",
            segments=1,
            profile=0.5,
            affect="EDGES",
            clamp_overlap=True,
        )
        # Collect all faces belonging to this box (original + bevel faces)
        box_verts = set(verts)
        for g in bev.get("verts", []):
            box_verts.add(g)
        box_faces = list({f for v in box_verts if v.is_valid for f in v.link_faces})
    else:
        box_faces = list({f for v in verts for f in v.link_faces})

    bmesh.ops.recalc_face_normals(bm, faces=box_faces)

    # Continuous front-face (+X) unfold:
    # A point on the box has local offset (dx, dy, dz) from center with half-extents (hx, hy, hz).
    # For any face with normal.x >= -0.5 (front + sides + front bevels), unfold depth (hx - dx)
    # outward along Y or Z smoothly across the front bevels. Only the rear (-X) face uses a
    # separate planar island, keeping every visible edge UV-continuous.
    hx, hy, hz = 0.5 * size.x, 0.5 * size.y, 0.5 * size.z
    for f in box_faces:
        n = f.normal
        if n.x < -0.7:
            # Rear (-X) face buried against spacesuit belt: simple planar island
            for loop in f.loops:
                d = loop.vert.co - center
                loop[uv_layer].uv = ((-d.y + 2.0 * hy) * uv_scale, d.z * uv_scale)
        else:
            # Front (+X), front bevels, and 4 side walls: continuous radial depth unfold
            for loop in f.loops:
                d = loop.vert.co - center
                depth = max(0.0, hx - d.x)
                # Push outward along the dominant lateral axis without tearing at bevels
                ny_s = 1.0 if d.y >= 0.0 else -1.0
                nz_s = 1.0 if d.z >= 0.0 else -1.0
                if abs(d.y) / max(hy, 1e-6) >= abs(d.z) / max(hz, 1e-6):
                    u = (d.y + ny_s * depth) * uv_scale
                    v = d.z * uv_scale
                else:
                    u = d.y * uv_scale
                    v = (d.z + nz_s * depth) * uv_scale
                loop[uv_layer].uv = (u, v)

    return box_faces


def add_planar_swept_tube(
    bm: bmesh.types.BMesh,
    points: list[Vector],
    radii_u: list[float],
    radii_v: list[float],
    plane_normal: Vector,
    closed: bool = False,
    segs: int = 8,
    seam_angle: float = math.pi,
    sharp_ring_indices: set[int] | None = None,
    cap_ends: bool = True,
    uv_scale: float = UV_SCALE,
    cross_section_fn=None,
    start_tangent: Vector | None = None,
    end_tangent: Vector | None = None,
) -> tuple[list[list[bmesh.types.BMVert]], list[bmesh.types.BMFace]]:
    """Sweep a twist-free tube along a planar curve with continuous single-seam UVs.

    plane_normal is the constant binormal axis `u` (e.g. (0, 1, 0) for X-Z curves or
    (1, 0, 0) for Y-Z curves), completely eliminating Frenet-frame flips and bowtie quads.
    `v = (t x u).normalized()` points radially outward in the curve plane.
    seam_angle places the single UV seam (default pi = -v, facing the hidden interior).
    """
    uv_layer = bm.loops.layers.uv.verify()
    u_const = plane_normal.normalized()
    n = len(points)
    sharp_rings = sharp_ring_indices or set()

    # Arc-length parameterization for distortion-free UVs along the sweep
    arc = [0.0]
    for i in range(1, n):
        arc.append(arc[-1] + (points[i] - points[i - 1]).length)
    if closed:
        total_len = arc[-1] + (points[0] - points[-1]).length
    else:
        total_len = arc[-1]

    rings: list[list[bmesh.types.BMVert]] = []
    frames: list[tuple[Vector, Vector, Vector]] = []
    mean_circ = 0.0

    for i in range(n):
        p = points[i]
        if closed:
            t_prev = (p - points[(i - 1) % n]).normalized()
            t_next = (points[(i + 1) % n] - p).normalized()
            t = (t_prev + t_next).normalized()
        elif i == 0:
            t = start_tangent.normalized() if start_tangent is not None else (points[1] - points[0]).normalized()
        elif i == n - 1:
            t = end_tangent.normalized() if end_tangent is not None else (points[-1] - points[-2]).normalized()
        else:
            t_prev = (p - points[i - 1]).normalized()
            t_next = (points[i + 1] - p).normalized()
            t = (t_prev + t_next).normalized()

        v_axis = t.cross(u_const).normalized()
        # Re-orthogonalize u in case points have slight out-of-plane drift
        u_axis = v_axis.cross(t).normalized()
        frames.append((t, u_axis, v_axis))

        ru = radii_u[i]
        rv = radii_v[i]
        ring: list[bmesh.types.BMVert] = []
        perim = 0.0
        pts_ring: list[Vector] = []
        for s in range(segs):
            ang = seam_angle + 2.0 * math.pi * s / segs
            if cross_section_fn is not None:
                cu, cv = cross_section_fn(ang, ru, rv)
            else:
                cu, cv = ru * math.sin(ang), rv * math.cos(ang)
            pt = p + cu * u_axis + cv * v_axis
            pts_ring.append(pt)
            ring.append(bm.verts.new(pt))
        for s in range(segs):
            perim += (pts_ring[(s + 1) % segs] - pts_ring[s]).length
        mean_circ += perim / n
        rings.append(ring)

    # Build quad strips with continuous UVs (only s=0..segs wraps cleanly without seam tearing)
    created_faces: list[bmesh.types.BMFace] = []
    span_count = n if closed else n - 1
    for i in range(span_count):
        r0 = rings[i]
        r1 = rings[(i + 1) % n]
        u0 = arc[i] * uv_scale
        u1 = (total_len if (closed and i == n - 1) else arc[i + 1]) * uv_scale
        for s in range(segs):
            s2 = (s + 1) % segs
            v0 = (s / segs) * mean_circ * uv_scale
            v1 = ((s + 1) / segs) * mean_circ * uv_scale
            face = bm.faces.new((r0[s], r0[s2], r1[s2], r1[s]))
            uvs = ((u0, v0), (u0, v1), (u1, v1), (u1, v0))
            for loop, uv_val in zip(face.loops, uvs):
                loop[uv_layer].uv = uv_val
            created_faces.append(face)

    # Mark requested axial ring seams sharp (e.g. machined screwlock shoulders)
    for ring_idx in sharp_rings:
        ring = rings[ring_idx]
        for s in range(segs):
            e = bm.edges.get((ring[s], ring[(s + 1) % segs]))
            if e is not None:
                e.smooth = False

    if not closed and cap_ends:
        cap0 = cap_ring_quads(bm, rings[0], reverse=True)
        _, u0, v0 = frames[0]
        assign_planar_cap_uvs(cap0, uv_layer, points[0], u0, v0, uv_scale)
        cap1 = cap_ring_quads(bm, rings[-1], reverse=False)
        _, u1, v1 = frames[-1]
        assign_planar_cap_uvs(cap1, uv_layer, points[-1], u1, v1, uv_scale)
        created_faces.extend(cap0)
        created_faces.extend(cap1)
        # Keep cap rim edges sharp so flat end caps never pull smooth barrel normals inward
        for end_ring in (rings[0], rings[-1]):
            for s in range(segs):
                e = bm.edges.get((end_ring[s], end_ring[(s + 1) % segs]))
                if e is not None:
                    e.smooth = False

    bmesh.ops.recalc_face_normals(bm, faces=created_faces)
    return rings, created_faces


def stadium_section(ang: float, half_u: float, half_v: float) -> tuple[float, float]:
    """8-sided rounded-rectangle / flat-webbing cross section (superellipse n=3.2)."""
    sa = math.sin(ang)
    ca = math.cos(ang)
    p = 2.0 / 3.2
    su = math.copysign(abs(sa) ** p, sa)
    cv = math.copysign(abs(ca) ** p, ca)
    return half_u * su, half_v * cv


def compute_weighted_face_vert_normals(
    bm: bmesh.types.BMesh,
    power: float = 3.0,
) -> dict[tuple[bmesh.types.BMFace, bmesh.types.BMVert], Vector]:
    """Compute face-area-weighted custom corner normals while respecting hard (sharp) edges.

    Keyed by (pre_triangulation_face, vert) so bmesh.ops.triangulate's face_map preserves
    exact shared normals across all newly split quad diagonals with zero unintended splits.
    """
    bm.normal_update()
    bm.faces.ensure_lookup_table()
    bm.verts.ensure_lookup_table()

    corner_normals: dict[tuple[bmesh.types.BMFace, bmesh.types.BMVert], Vector] = {}
    for v in bm.verts:
        faces = list(v.link_faces)
        if not faces:
            continue
        face_set = set(faces)
        adj: dict[bmesh.types.BMFace, list[bmesh.types.BMFace]] = {f: [] for f in faces}
        for e in v.link_edges:
            if not e.smooth or len(e.link_faces) != 2:
                continue
            f0, f1 = e.link_faces
            if f0 in face_set and f1 in face_set:
                adj[f0].append(f1)
                adj[f1].append(f0)

        visited: set[bmesh.types.BMFace] = set()
        for f in faces:
            if f in visited:
                continue
            group: list[bmesh.types.BMFace] = []
            stack = [f]
            visited.add(f)
            while stack:
                cur = stack.pop()
                group.append(cur)
                for nb in adj[cur]:
                    if nb not in visited:
                        visited.add(nb)
                        stack.append(nb)

            acc = Vector((0.0, 0.0, 0.0))
            for gf in group:
                area = max(gf.calc_area(), 1e-12)
                acc += gf.normal * (area ** power)
            if acc.length < 1e-12:
                acc = f.normal.copy()
            else:
                acc.normalize()
            for gf in group:
                corner_normals[(gf, v)] = acc

    return corner_normals


def finalize_mesh_obj(
    name: str,
    bm: bmesh.types.BMesh,
    mat_path: str,
    parent: bpy.types.Object,
    collection: bpy.types.Collection,
    weighted_normals: bool = False,
    weight_power: float = 3.0,
) -> bpy.types.Object:
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])

    corner_normals = compute_weighted_face_vert_normals(bm, power=weight_power) if weighted_normals else None
    tri_ret = bmesh.ops.triangulate(bm, faces=bm.faces[:], quad_method="SHORT_EDGE", ngon_method="BEAUTY")
    face_map = tri_ret.get("face_map", {})

    custom_loop_normals = None
    if corner_normals is not None:
        custom_loop_normals = []
        for f in bm.faces:
            orig_f = face_map.get(f, f)
            for loop in f.loops:
                nv = corner_normals.get((orig_f, loop.vert))
                if nv is None:
                    nv = f.normal
                custom_loop_normals.append((nv.x, nv.y, nv.z))

    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    mesh.polygons.foreach_set("use_smooth", [True] * len(mesh.polygons))
    if custom_loop_normals is not None:
        mesh.normals_split_custom_set(custom_loop_normals)
    mesh.update()

    mat = bpy.data.materials.get(mat_path) or bpy.data.materials.new(mat_path)
    mesh.materials.append(mat)

    obj = bpy.data.objects.new(name, mesh)
    obj["Material_Path"] = mat_path
    obj.parent = parent
    collection.objects.link(obj)
    return obj


def cubic_bezier_samples(p0: Vector, p1: Vector, p2: Vector, p3: Vector, steps: int, include_start: bool = True) -> list[Vector]:
    """Sample a planar cubic Bezier curve uniformly in t."""
    pts: list[Vector] = []
    start = 0 if include_start else 1
    for i in range(start, steps + 1):
        t = i / steps
        omt = 1.0 - t
        p = (omt ** 3) * p0 + 3.0 * (omt ** 2) * t * p1 + 3.0 * omt * (t ** 2) * p2 + (t ** 3) * p3
        pts.append(p)
    return pts


def build_belt_clip_mesh(root: bpy.types.Object, col: bpy.types.Collection) -> bpy.types.Object:
    """1. SP_BeltClip: EVA belt clamp bracket + clevis lug + integrated U-bail D-ring.

    Merged into a single MAT_STEEL BSGeometry under SuitProtocol_BeltTether root (1 draw call
    instead of 2), eliminating the twisted 360-tri D-ring torus and broken concave bevels.
    """
    bm = bmesh.new()

    # 1a. Main EVA clamp bracket: X spans -5.0 mm .. +9.0 mm so backing embeds solidly
    #     into curved spacesuit belts (kBeltEmbed = 6 mm) with zero gap shadow.
    add_chamfered_box_with_uvs(
        bm,
        center=Vector((0.0020, 0.0, 0.0)),
        size=Vector((0.0140, 0.0230, 0.0290)),
        bevel=0.0018,
    )

    # 1b. Lower clevis lug bridging front face (+8.0..+14.8 mm) directly into the bail ends
    #     so the hinge bail seats mechanically inside a solid steel boss.
    add_chamfered_box_with_uvs(
        bm,
        center=Vector((0.0110, 0.0, -0.0075)),
        size=Vector((0.0076, 0.0176, 0.0076)),
        bevel=0.0012,
    )

    # 1c. Integrated U-bail / D-ring eye in the Y-Z plane (X = +12.0 mm = PIVOT_ORIGIN.x),
    #     centered around PIVOT_ORIGIN = (0.012, 0.0, -0.015).
    #     Terminates cleanly inside the clevis lug at Z = -0.0085 (zero buried waste loop).
    #     Stations concentrate on the exposed side curves while keeping the hidden bottom
    #     bar inside the webbing minimal. Constant plane normal +X prevents frame-flip twist.
    bail_angles_deg = [-68.0, -40.0, -14.0, 12.0, 42.0, 90.0, 138.0, 168.0, 194.0, 220.0, 248.0]
    bail_pts: list[Vector] = []
    bail_ru: list[float] = []
    bail_rv: list[float] = []
    for deg in bail_angles_deg:
        rad = math.radians(deg)
        # Angle 90 deg = bottom of bail (-Z), 0/180 = sides (±Y), -68/248 = anchored inside lug (+Z)
        y = 0.0090 * math.cos(rad)
        z = -0.0066 * math.sin(rad)
        bail_pts.append(PIVOT_ORIGIN + Vector((0.0, y, z)))
        bail_ru.append(0.0022)
        bail_rv.append(0.0022)

    add_planar_swept_tube(
        bm,
        points=bail_pts,
        radii_u=bail_ru,
        radii_v=bail_rv,
        plane_normal=Vector((1.0, 0.0, 0.0)),
        closed=False,
        segs=6,
        seam_angle=math.pi,  # seam on inner/back side
        cap_ends=True,
    )

    return finalize_mesh_obj("SP_BeltClip", bm, MAT_STEEL, root, col, weighted_normals=True, weight_power=3.0)


def build_quickdraw_webbing_mesh(pivot: bpy.types.Object, col: bpy.types.Collection) -> bpy.types.Object:
    """2. SP_QuickdrawWebbing: Single manifold sculpted nylon quickdraw dogbone.

    Replaces 3 intersecting broken-beveled boxes with 1 continuous 8-sided rounded-stadium
    loft featuring integral stitched bar-tack keeper collars and snug top/bottom eye wraps.
    """
    bm = bmesh.new()

    # Profile stations in TetherPivot local space: (z, x_center, half_y_width, half_x_thick)
    # Note: with plane_normal = (0, 1, 0) and downward tangent t = (0, 0, -1),
    # u_axis = (0, 1, 0) (width along Y) and v_axis = t x u = (1, 0, 0) (thickness along X).
    stations = [
        (+0.0022,  0.0000, 0.0068, 0.0022),  # top loop crest inside D-ring eye
        (-0.0008,  0.0000, 0.0084, 0.0033),  # top loop full width
        (-0.0032,  0.0000, 0.0096, 0.0040),  # upper stitched keeper collar top
        (-0.0086,  0.0000, 0.0096, 0.0040),  # upper stitched keeper collar bottom
        (-0.0108, -0.0004, 0.0084, 0.0028),  # main flat webbing top
        (-0.0272, -0.0018, 0.0084, 0.0028),  # main flat webbing bottom
        (-0.0294, -0.0020, 0.0095, 0.0040),  # lower stitched keeper collar top
        (-0.0346, -0.0020, 0.0095, 0.0040),  # lower stitched keeper collar bottom
        (-0.0372, -0.0022, 0.0078, 0.0036),  # carabiner top-eye wrap
        (-0.0404, -0.0022, 0.0062, 0.0022),  # bottom loop underside hugging carabiner bar
    ]

    pts = [Vector((x, 0.0, z)) for (z, x, _, _) in stations]
    ru = [hy for (_, _, hy, _) in stations]
    rv = [hx for (_, _, _, hx) in stations]

    # Gentle crispness at the outer edges of the keeper collars while keeping fabric organic
    add_planar_swept_tube(
        bm,
        points=pts,
        radii_u=ru,
        radii_v=rv,
        plane_normal=Vector((0.0, 1.0, 0.0)),
        closed=False,
        segs=8,
        seam_angle=math.pi,  # hidden -X (spacesuit-facing) seam
        cap_ends=True,
        cross_section_fn=stadium_section,
    )

    return finalize_mesh_obj("SP_QuickdrawWebbing", bm, MAT_WEBBING, pivot, col, weighted_normals=True, weight_power=2.0)


def build_carabiner_body_and_gate(
    pivot: bpy.types.Object,
    col: bpy.types.Collection,
) -> tuple[bpy.types.Object, bpy.types.Object]:
    """3 & 4. SP_CarabinerBody + SP_CarabinerGate in TetherPivot local space.

    Preserves exact collar cradle geometry (kCollarCradleInPivot = (0.004, 0, -0.090)) and
    gate-to-body alignment while concentrating rings strictly on curved arcs and using a
    single straight span on the vertical spine.
    """
    # Exact geometric anchors in TetherPivot local space (X-Z plane, Y = 0):
    nose_pt = Vector((0.0163, 0.0, -0.0476))   # upper nose latch
    hinge_pt = Vector((0.0250, 0.0, -0.0890))  # lower gate hinge socket
    gate_dir = nose_pt - hinge_pt
    gate_len = gate_dir.length
    gate_u = gate_dir / gate_len

    # Curvature-adaptive D-carabiner spine centerline with C1 tangent continuity:
    # End tangents at nose_pt and hinge_pt are aligned exactly collinear with gate_u so the
    # gold gate shaft enters perpendicular and flush into both forged steel sockets (zero step).
    # A. Top arch: nose -> top webbing eye (-0.0025, -0.036) -> upper straight spine (-0.017, -0.054)
    top_apex = Vector((-0.0025, 0.0, -0.0360))
    spine_top = Vector((-0.0170, 0.0, -0.0540))
    top_arch = (
        cubic_bezier_samples(
            nose_pt,
            nose_pt + gate_u * 0.0095,               # exact C1 continuation of gate axis
            Vector((0.0065, 0.0, -0.0360)),          # horizontal tangent into top apex
            top_apex,
            steps=3,
            include_start=True,
        )
        + cubic_bezier_samples(
            top_apex,
            Vector((-0.0110, 0.0, -0.0360)),         # horizontal tangent leaving top apex
            Vector((-0.0170, 0.0, -0.0435)),         # vertical tangent entering straight spine
            spine_top,
            steps=3,
            include_start=False,
        )
    )

    # B. Straight vertical spine: ONE single clean span from Z = -0.0540 down to Z = -0.0860!
    #    (No wasted intermediate edge loops on a straight segment.)
    spine_bot = Vector((-0.0170, 0.0, -0.0860))

    # C. Bottom basket arch: lower spine -> bottom cradle (0.0040, -0.1045) -> lower gate hinge
    #    Inner basket top sits at Z ≈ -0.0995, cleanly cradling kCollarCradleInPivot (0.004, 0, -0.090).
    bot_cradle = Vector((0.0040, 0.0, -0.1045))
    bot_arch = (
        cubic_bezier_samples(
            spine_bot,
            Vector((-0.0170, 0.0, -0.0970)),         # vertical tangent leaving straight spine
            Vector((-0.0075, 0.0, -0.1045)),         # horizontal tangent into bottom cradle
            bot_cradle,
            steps=3,
            include_start=True,
        )
        + cubic_bezier_samples(
            bot_cradle,
            Vector((0.0160, 0.0, -0.1045)),          # horizontal tangent leaving bottom cradle
            hinge_pt - gate_u * 0.0115,              # exact C1 entry into gate axis at hinge
            hinge_pt,
            steps=4,
            include_start=False,
        )
    )

    body_pts = top_arch + bot_arch  # 7 + 8 = 15 curvature-adaptive rings (14 quad spans)

    # Subtle forged-aluminum thickness profile: slimmer along Y (0.85x), taller radially (1.05x)
    # Slightly beefier on load-bearing spine & bottom basket, tapered cleanly at nose/hinge.
    base_radii = [
        0.0043, 0.0044, 0.0045, 0.0046,  # nose -> top apex
        0.0047, 0.0048, 0.0048,          # top apex -> upper spine
        0.0048, 0.0049, 0.0050, 0.0050,  # lower spine -> bottom basket
        0.0049, 0.0048, 0.0046, 0.0045,  # bottom basket -> lower hinge
    ]
    assert len(base_radii) == len(body_pts)

    bm_body = bmesh.new()
    add_planar_swept_tube(
        bm_body,
        points=body_pts,
        radii_u=[r * 0.85 for r in base_radii],  # thinner in Y (sleek forged profile)
        radii_v=[r * 1.05 for r in base_radii],  # deeper radially
        plane_normal=Vector((0.0, 1.0, 0.0)),
        closed=False,
        segs=8,
        seam_angle=math.pi,  # single UV seam facing inward into carabiner opening
        cap_ends=True,
        start_tangent=gate_u,   # exact perpendicular socket at upper nose latch
        end_tangent=gate_u,     # exact perpendicular socket at lower hinge
    )
    body_obj = finalize_mesh_obj("SP_CarabinerBody", bm_body, MAT_STEEL, pivot, col, weighted_normals=False)

    # 4. SP_CarabinerGate: straight locking gate bar + machined chamfered screwlock barrel,
    #    extending 1.2 mm into both lower hinge & upper nose sockets so there is zero gap.

    # (axial_fraction, radius) along hinge -> nose
    gate_profile = [
        (-0.025, 0.0033),  # lower shaft seated inside hinge
        ( 0.210, 0.0033),  # lower shaft / barrel undercut
        ( 0.255, 0.0050),  # lower chamfered screwlock shoulder
        ( 0.745, 0.0050),  # upper chamfered screwlock shoulder
        ( 0.790, 0.0033),  # upper shaft / barrel undercut
        ( 1.025, 0.0033),  # upper shaft seated inside nose latch
    ]
    gate_pts = [hinge_pt + gate_u * (t * gate_len) for (t, _) in gate_profile]
    gate_r = [r for (_, r) in gate_profile]

    bm_gate = bmesh.new()
    add_planar_swept_tube(
        bm_gate,
        points=gate_pts,
        radii_u=gate_r,
        radii_v=gate_r,
        plane_normal=Vector((0.0, 1.0, 0.0)),
        closed=False,
        segs=8,
        seam_angle=math.pi,  # hidden inward-facing seam
        sharp_ring_indices={1, 2, 3, 4},  # crisp machined cylindrical barrel & chamfer shoulders!
        cap_ends=True,
    )
    gate_obj = finalize_mesh_obj("SP_CarabinerGate", bm_gate, MAT_GATE_GOLD, pivot, col, weighted_normals=False)

    return body_obj, gate_obj


def build_scene() -> bpy.types.Object:
    for obj in list(bpy.data.objects):
        bpy.data.objects.remove(obj, do_unlink=True)
    for mesh in list(bpy.data.meshes):
        bpy.data.meshes.remove(mesh, do_unlink=True)
    col = bpy.context.scene.collection

    root = bpy.data.objects.new("SuitProtocol_BeltTether", None)
    root.empty_display_type = "PLAIN_AXES"
    col.objects.link(root)

    # 1. Static belt mount (clamp bracket + clevis lug + integrated bail)
    build_belt_clip_mesh(root, col)

    # 2. TetherPivot child NiNode (origin at PIVOT_ORIGIN; pendulum rotates this node!)
    pivot = bpy.data.objects.new("TetherPivot", None)
    pivot.empty_display_type = "PLAIN_AXES"
    pivot.location = PIVOT_ORIGIN
    pivot.parent = root
    col.objects.link(pivot)

    # 3. Sculpted quickdraw nylon webbing
    build_quickdraw_webbing_mesh(pivot, col)

    # 4 & 5. Forged D-carabiner body + machined gold screwlock gate
    build_carabiner_body_and_gate(pivot, col)

    return root


def collect_existing_carabiner_meshes(dst_nif: Path) -> list[Path]:
    """Read factory_path meshes referenced by the previously shipped NIF for clean pruning."""
    if not dst_nif.is_file():
        return []
    try:
        parsed = json.loads(MeshConverter.ImportNifAsJson(str(dst_nif), False, ""))
    except Exception:
        return []
    old_files: list[Path] = []
    for geo in parsed.get("geometries", []):
        for lod in geo.get("geo_mesh_lod", []):
            factory = lod.get("factory_path", "").replace("\\", "/")
            if factory:
                old_files.append(DIST / "Geometries" / (factory + ".mesh"))
    return old_files


def main() -> None:
    if STAGE.exists():
        shutil.rmtree(STAGE)
    STAGE.mkdir(parents=True, exist_ok=True)

    dst_nif = DIST / "Meshes" / "SuitProtocol" / "helmet_carabiner.nif"
    previous_meshes = collect_existing_carabiner_meshes(dst_nif)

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

    def walk(node):
        nonlocal found_pivot
        if node.get("name") == "TetherPivot":
            found_pivot = node
        for c in node.get("children", []):
            walk(c)

    walk(parsed)
    if found_pivot is None:
        raise RuntimeError("Exported NIF is missing required TetherPivot child NiNode!")

    geos = parsed.get("geometries", [])
    if len(geos) != 4:
        raise RuntimeError(f"Expected 4 geometries in exported NIF, got {len(geos)}")

    # Prune previously shipped carabiner meshes so no orphaned hashed folders remain
    new_factories = {
        geo["geo_mesh_lod"][0]["factory_path"].replace("\\", "/")
        for geo in geos
    }
    for old_mesh in previous_meshes:
        rel = old_mesh.relative_to(DIST / "Geometries").as_posix()
        if rel.removesuffix(".mesh") in new_factories:
            continue
        if old_mesh.is_file():
            old_mesh.unlink()
        if old_mesh.parent.is_dir() and not any(old_mesh.parent.iterdir()):
            old_mesh.parent.rmdir()

    # Stage into dist/Meshes/SuitProtocol/ and dist/Geometries/
    dst_nif.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(staged_nif, dst_nif)

    copied_meshes = []
    total_verts = 0
    total_tris = 0
    for geo in geos:
        lod0 = geo["geo_mesh_lod"][0]
        factory = lod0["factory_path"].replace("\\", "/")
        src_mesh = STAGE / "geometries" / (factory + ".mesh")
        if not src_mesh.is_file():
            raise FileNotFoundError(f"Missing exported mesh: {src_mesh}")
        dst_mesh = DIST / "Geometries" / (factory + ".mesh")
        dst_mesh.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src_mesh, dst_mesh)
        nv = lod0["num_vertices"]
        nt = lod0["num_indices"] // 3
        total_verts += nv
        total_tris += nt
        copied_meshes.append((factory, geo.get("mat_path"), nv, nt, dst_mesh.stat().st_size))

    print("EXPORT_OK:", dst_nif)
    print("PIVOT_MATRIX:", found_pivot.get("matrix"))
    print(f"TOTAL: {len(copied_meshes)} geometries, {total_verts} verts, {total_tris} tris")
    for factory, mat, nv, nt, sz in copied_meshes:
        print(f"  MESH {factory}.mesh ({nv} verts, {nt} tris, {sz} bytes) -> {mat}")


if __name__ == "__main__":
    main()
