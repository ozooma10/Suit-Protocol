"""Survey ground-to-worn rigid fits for spacesuit helmets.

Offline authoring only. Requires numpy and the Starfield Blender extension's
MeshConverter.py. Inputs are privately extracted NIF/mesh files (local-assets
layout: nif/ and geometries/) plus a manifest exported from xEdit. Nothing read
here is redistributed; the report contains transforms, bounds and paths only.

For every helmet this measures headFromGround: the rigid transform mapping the
ground model (*_go.nif, the Clone3D used for the hand prop and hip proxy) onto
the worn shell in C_Head space. The worn shell is the skinned geometry with the
most vertices weighted entirely to C_Head. When the ground geometry has the same
vertex count, the fit is an exact Kabsch fit over those vertices; otherwise a
centroid + PCA start refined by trimmed ICP, flagged approximate.
"""

from __future__ import annotations

import argparse
import csv
import importlib.util
import io
import json
from pathlib import Path
import re
import sys

import numpy as np


REPO = Path(__file__).resolve().parents[1]
NO_GEOMETRY = 4294967295
HEAD = "C_Head"
RIGID_WEIGHT = 0.999
MIN_SHELL_VERTICES = 100
# Known Constellation result baked into the head-contact AFs.
CONSTELLATION = ("spacesuit_constellation_helmet_go.nif", "spacesuit_constellation_helmet_m.nif")
CONSTELLATION_VERTICES = 32465
FIELDS = {
    "editorId": ("editorid", "edid", "eid"),
    "formId": ("formid", "fid", "id"),
    "name": ("name", "full", "fullname"),
    "ground": ("ground", "groundnif", "groundmodel", "worldmodel", "worldmodelmale", "groundmale"),
    "wornMale": ("worn", "wornmale", "male", "malenif", "maleworn", "malemodel", "malewornmodel",
                 "wornmodelmale", "biped", "bipedmale"),
    "wornFemale": ("wornfemale", "female", "femalenif", "femaleworn", "femalemodel",
                   "femalewornmodel", "wornmodelfemale", "bipedfemale"),
}


# ---------------------------------------------------------------- transforms

def rigid(rotation, translation):
    result = np.eye(4)
    result[:3, :3] = rotation
    result[:3, 3] = translation
    return result


def apply(matrix, points):
    return points @ matrix[:3, :3].T + matrix[:3, 3]


def quaternion(matrix):
    # Largest eigenvector avoids the 180-degree branch of trace-based conversion.
    r = matrix[:3, :3]
    k = np.array([
        [r[0, 0]-r[1, 1]-r[2, 2], r[1, 0]+r[0, 1], r[2, 0]+r[0, 2], r[2, 1]-r[1, 2]],
        [r[1, 0]+r[0, 1], r[1, 1]-r[0, 0]-r[2, 2], r[2, 1]+r[1, 2], r[0, 2]-r[2, 0]],
        [r[2, 0]+r[0, 2], r[2, 1]+r[1, 2], r[2, 2]-r[0, 0]-r[1, 1], r[1, 0]-r[0, 1]],
        [r[2, 1]-r[1, 2], r[0, 2]-r[2, 0], r[1, 0]-r[0, 1], np.trace(r)],
    ])
    _, vectors = np.linalg.eigh(k)
    q = vectors[:, -1][[3, 0, 1, 2]]
    return q if q[0] >= 0 else -q


def rotation_from_quaternion(q):
    w, x, y, z = q / np.linalg.norm(q)
    return np.array([
        [1-2*(y*y+z*z), 2*(x*y-w*z), 2*(x*z+w*y)],
        [2*(x*y+w*z), 1-2*(x*x+z*z), 2*(y*z-w*x)],
        [2*(x*z-w*y), 2*(y*z+w*x), 1-2*(x*x+y*y)],
    ])


def rotation_vector(matrix):
    q = quaternion(matrix)
    angle = 2 * np.arccos(np.clip(q[0], -1, 1))
    s = np.linalg.norm(q[1:])
    axis = q[1:] / s if s > 1e-12 else np.array([1., 0., 0.])
    return axis, float(np.degrees(angle))


def pose(matrix):
    axis, angle = rotation_vector(matrix)
    return {"translationMm": (matrix[:3, 3] * 1000).tolist(),
            "translationMagnitudeMm": float(np.linalg.norm(matrix[:3, 3]) * 1000),
            "rotationVectorDegrees": (axis * angle).tolist(),
            "angleDegrees": angle, "axis": axis.tolist()}


def pose_difference(a, b):
    """Translation (mm) and rotation (degrees) of inv(a) @ b."""
    delta = np.linalg.inv(a) @ b
    return float(np.linalg.norm(delta[:3, 3]) * 1000), rotation_vector(delta)[1]


def mean_rotation(matrices):
    quats = np.array([quaternion(m) for m in matrices])
    _, vectors = np.linalg.eigh(quats.T @ quats)
    return rotation_from_quaternion(vectors[:, -1])


def aabb(points):
    low, high = points.min(0), points.max(0)
    return {"min": low.tolist(), "max": high.tolist(),
            "extents": (high - low).tolist(), "center": ((low + high) / 2).tolist()}


# ---------------------------------------------------------------- fitting

def kabsch(source, target):
    sc, tc = source.mean(0), target.mean(0)
    u, _, vt = np.linalg.svd((source - sc).T @ (target - tc))
    d = np.sign(np.linalg.det(vt.T @ u.T)) or 1.0
    rotation = vt.T @ np.diag([1., 1., d]) @ u.T
    return rigid(rotation, tc - rotation @ sc)


def nearest(points, cloud):
    """Brute-force nearest neighbour; chunked so memory stays near 32 MB."""
    cloud_sq = np.einsum("ij,ij->i", cloud, cloud)
    chunk = max(1, (1 << 22) // len(cloud))
    index = np.empty(len(points), dtype=np.int64)
    for start in range(0, len(points), chunk):
        block = points[start:start + chunk]
        index[start:start + chunk] = (cloud_sq[None, :] - 2 * block @ cloud.T).argmin(1)
    return index, np.linalg.norm(points - cloud[index], axis=1)


def pick(total, count, seed=0):
    if total <= count:
        return np.arange(total)
    return np.random.default_rng(seed).choice(total, count, replace=False)


def axis_angle_matrix(vector):
    angle = np.linalg.norm(vector)
    if angle < 1e-15:
        return np.eye(3)
    return rotation_from_quaternion(np.concatenate(([np.cos(angle / 2)], vector / angle * np.sin(angle / 2))))


def icp(source, target, fit, iterations, trim=0.9, normals=None):
    # Correspondences run target -> source: every rigid worn vertex should have
    # a ground counterpart, while extra ground geometry (collar) is ignored.
    # With target normals each step is a linearized point-to-plane solve.
    for _ in range(iterations):
        moved = apply(fit, source)
        index, distance = nearest(target, moved)
        keep = distance <= np.quantile(distance, trim)
        matched, goal = moved[index[keep]], target[keep]
        if normals is None:
            step = kabsch(matched, goal)
        else:
            n = normals[keep]
            centre = matched.mean(0)
            arm = matched - centre
            x = np.linalg.lstsq(np.hstack([np.cross(arm, n), n]), np.einsum("ij,ij->i", goal - matched, n),
                                rcond=None)[0]
            rotation = axis_angle_matrix(x[:3])
            step = rigid(rotation, centre + x[3:] - rotation @ centre)
        fit = step @ fit
        if np.linalg.norm(step[:3, 3]) < 1e-7 and rotation_vector(step)[1] < 1e-5:
            break
    return fit


def residual_stats(distance):
    mm = distance * 1000
    return {"maxMm": float(mm.max()), "rmsMm": float(np.sqrt(np.mean(mm * mm))),
            "p95Mm": float(np.quantile(mm, 0.95)), "medianMm": float(np.median(mm))}


def approximate_fit(source, target, normals=None, priors=()):
    """Centroid + PCA start (plus priors), refined by trimmed ICP.

    Returns the fit, the winning start, worn-to-ground nearest-neighbour
    distances and, with normals, worn-to-ground point-to-plane distances.
    """
    sc, tc = source.mean(0), target.mean(0)
    _, source_axes = np.linalg.eigh(np.cov((source - sc).T))
    _, target_axes = np.linalg.eigh(np.cov((target - tc).T))
    starts = {"identity": np.eye(3)}
    for signs in ((1, 1, 1), (1, -1, -1), (-1, 1, -1), (-1, -1, 1)):
        rotation = target_axes @ np.diag(signs) @ source_axes.T
        if np.linalg.det(rotation) < 0:
            rotation = target_axes @ np.diag(signs) @ np.diag([1, 1, -1]) @ source_axes.T
        starts[f"pca{signs}"] = rotation
    for name, rotation in priors:
        starts[name] = rotation
    small_source, small_target = source[pick(len(source), 4000, 1)], target[pick(len(target), 1500, 2)]
    scored = []
    for name, rotation in starts.items():
        fit = icp(small_source, small_target, rigid(rotation, tc - rotation @ sc), 15)
        _, distance = nearest(small_target, apply(fit, small_source))
        scored.append((float(np.sqrt(np.mean(np.sort(distance)[:int(len(distance) * 0.9)] ** 2))), name, fit))
    _, init, fit = min(scored, key=lambda item: item[0])
    source_pick, target_pick = pick(len(source), 20000, 3), pick(len(target), 6000, 4)
    fit = icp(source[source_pick], target[target_pick], fit, 40)
    plane = None
    if normals is not None:
        fit = icp(source[source_pick], target[target_pick], fit, 40, normals=normals[target_pick])
    index, distance = nearest(target, apply(fit, source))
    if normals is not None:
        plane = np.abs(np.einsum("ij,ij->i", apply(fit, source)[index] - target, normals))
    return fit, init, distance, plane


# ---------------------------------------------------------------- assets

def load_converter(path):
    spec = importlib.util.spec_from_file_location("MeshConverter", path)
    converter = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(converter)
    return converter


def normalize(path):
    path = str(path).strip().replace("\\", "/").lower()
    return re.sub(r"^(\./)?(data/)?", "", path)


class MissingAsset(Exception):
    pass


class Assets:
    def __init__(self, root, converter):
        self.root, self.converter = root, converter
        self.models, self.missing = {}, set()
        self._index = None

    def _basename_index(self):
        if self._index is None:
            self._index = {}
            for nif in self.root.rglob("*.nif"):
                self._index.setdefault(nif.name.lower(), []).append(nif)
        return self._index

    def resolve_nif(self, path):
        relative = normalize(path)
        stripped = re.sub(r"^meshes/", "", relative)
        for candidate in (relative, f"nif/{relative}", f"meshes/{relative}",
                          stripped, f"nif/{stripped}", f"meshes/{stripped}"):
            if (self.root / candidate).is_file():
                return (self.root / candidate).resolve()
        matches = self._basename_index().get(Path(relative).name, [])
        if len(matches) == 1:
            return matches[0].resolve()
        if len(matches) > 1:
            raise MissingAsset(f"ambiguous NIF {path}: {[str(m) for m in matches]}")
        self.missing.add(f"nif: {path}")
        raise MissingAsset(f"missing NIF {path}")

    def resolve_mesh(self, factory):
        relative = normalize(factory)
        relative = relative[:-5] if relative.endswith(".mesh") else relative
        for candidate in (f"geometries/{relative}.mesh", f"{relative}.mesh"):
            if (self.root / candidate).is_file():
                return (self.root / candidate).resolve()
        self.missing.add(f"geometries/{relative}.mesh")
        raise MissingAsset(f"missing mesh geometries/{relative}.mesh")

    def model(self, path):
        resolved = self.resolve_nif(path)
        if resolved not in self.models:
            self.models[resolved] = self._load(resolved)
        return self.models[resolved]

    def _load(self, nif_path):
        nif = json.loads(self.converter.ImportNifAsJson(str(nif_path), False, ""))
        root_inverse = np.linalg.inv(node_matrix(nif))
        nodes = {}

        def walk(node):
            if node.get("geometry_index", NO_GEOMETRY) != NO_GEOMETRY:
                nodes[node["geometry_index"]] = node
            for child in node.get("children", []):
                walk(child)
        walk(nif)
        geometries, missing, warnings = [], [], []
        for index, data in enumerate(nif.get("geometries", [])):
            node = nodes.get(index, {})
            name = node.get("name", f"geometry{index}")
            if not data.get("geo_mesh_lod"):
                warnings.append(f"{name}: skipped (no LOD0 mesh)")
                continue
            lod = data["geo_mesh_lod"][0]
            if data.get("use_internal_geom_data"):
                factory, mesh = f"<internal {nif_path.name}:{index}>", internal_mesh(lod["mesh_data"])
            else:
                factory = lod["factory_path"]
                try:
                    mesh = self.converter.ImportMeshAsNumpy(str(self.resolve_mesh(factory)))
                except MissingAsset as error:
                    missing.append(str(error))
                    continue
            geometry = {
                "index": index, "name": name, "matPath": data.get("mat_path", ""), "mesh": factory,
                "positions": mesh["positions_raw"].astype(float),
                "normals": unit(mesh["normals"].astype(float)),
                # Ground models are unskinned; their node transform is part of model space.
                "nodeMatrix": root_inverse @ node_matrix(node) if node else np.eye(4),
                "head": None,
            }
            bones = data.get("bone_names", []) if data.get("has_skin") else []
            if HEAD in bones:
                head = bones.index(HEAD)
                info = data["bone_infos"][head]
                if abs(info.get("scale", 1) - 1) > 1e-6:
                    warnings.append(f"{name}: {HEAD} skin scale {info['scale']} ignored")
                geometry["head"] = {
                    "matrix": np.array(info["matrix"], dtype=float),
                    "weight": np.sum(np.where(mesh["bone_indices"] == head, mesh["weights"], 0), axis=1),
                }
            geometry["modelPositions"] = apply(geometry["nodeMatrix"], geometry["positions"])
            geometries.append(geometry)
        if missing:
            raise MissingAsset(f"{nif_path.name}: " + "; ".join(missing))
        return {"path": nif_path, "geometries": geometries, "warnings": warnings}


def internal_mesh(data):
    """Geometry embedded in the NIF (common in modded files): OBJ text plus weight pairs."""
    lines = data["obj_content"].splitlines()
    positions = np.array([l.split()[1:4] for l in lines if l.startswith("v ")], dtype=float)
    normals = np.array([l.split()[1:4] for l in lines if l.startswith("vn ")], dtype=float)
    if normals.shape != positions.shape:
        normals = np.zeros_like(positions)
    pairs = np.array(data.get("vertex_weights") or np.zeros((len(positions), 1, 2)), dtype=float)
    if len(pairs) != len(positions):
        raise ValueError("internal mesh weight count does not match its vertices")
    return {"positions_raw": positions, "normals": normals,
            "bone_indices": pairs[:, :, 0].astype(int), "weights": pairs[:, :, 1]}


def unit(vectors):
    length = np.linalg.norm(vectors, axis=1, keepdims=True)
    return np.divide(vectors, length, out=np.zeros_like(vectors), where=length > 1e-12)


def node_matrix(node):
    matrix = np.array(node.get("matrix", np.eye(4)), dtype=float)
    norms = np.linalg.norm(matrix[:3, :3], axis=0)
    if "scale" in node and np.all(norms > 1e-12):
        matrix[:3, :3] *= node["scale"] / norms
    return matrix


def describe(geometry, **extra):
    return {"name": geometry["name"], "matPath": geometry["matPath"], "mesh": geometry["mesh"],
            "vertices": len(geometry["positions"]), **extra}


# ---------------------------------------------------------------- survey

def worn_shell(model):
    candidates = []
    for geometry in model["geometries"]:
        if geometry["head"] is not None:
            rigid_mask = geometry["head"]["weight"] > RIGID_WEIGHT
            candidates.append((int(rigid_mask.sum()), geometry, rigid_mask))
    candidates.sort(key=lambda item: -item[0])
    if not candidates or candidates[0][0] < MIN_SHELL_VERTICES:
        raise ValueError(f"{model['path'].name}: no geometry with >= {MIN_SHELL_VERTICES} "
                         f"vertices weighted > {RIGID_WEIGHT} to {HEAD}")
    return candidates


def fit_pair(ground_model, worn_model, tolerance, reference=None):
    candidates = worn_shell(worn_model)
    count, worn, selected = candidates[0]
    skin = worn["head"]["matrix"]
    target = worn["positions"][selected]
    grounds = [g for g in ground_model["geometries"] if g["head"] is None] or ground_model["geometries"]
    result = {"warnings": ground_model["warnings"] + worn_model["warnings"],
              "wornCandidates": [describe(g, rigidVertices=n) for n, g, _ in candidates]}
    best = None
    for ground in grounds:
        if len(ground["positions"]) != len(worn["positions"]):
            continue
        source = ground["modelPositions"][selected]
        fit = kabsch(source, target)
        distance = np.linalg.norm(apply(fit, source) - target, axis=1)
        if best is None or distance.max() < best[2].max():
            best = (ground, fit, distance)
    if best is not None and best[2].max() * 1000 <= tolerance:
        ground, fit, distance = best
        result.update(method="exact", init="vertex-correspondence")
    else:
        if best is not None:
            result["exactAttemptResidualMm"] = float(best[2].max() * 1000)
        same = [g for g in grounds if g["matPath"] and g["matPath"] == worn["matPath"]]
        ground = same[0] if len(same) == 1 else max(grounds, key=lambda g: len(g["positions"]))
        priors = []
        if reference is not None:
            priors.append(("reference", (np.linalg.inv(skin) @ reference)[:3, :3]))
        normals = worn["normals"][selected]
        if np.mean(np.linalg.norm(normals, axis=1) < 0.5) > 0.1:
            normals = None  # Point-to-plane needs real normals.
        fit, init, distance, plane = approximate_fit(ground["modelPositions"], target, normals, priors)
        result.update(method="approximate", init=init,
                      pointToPlaneResidual=residual_stats(plane) if plane is not None else None)
    head_from_ground = skin @ fit
    ground_points = ground["modelPositions"]
    # Bind-pose head-space bounds: rigid shell vertices, the whole shell geometry,
    # and every C_Head-skinned geometry (what a runtime bound would cover).
    worn_geometry = apply(skin, worn["positions"])
    worn_model = np.concatenate([apply(g["head"]["matrix"], g["positions"])
                                 for g in worn_model["geometries"] if g["head"] is not None])
    all_ground = np.concatenate([g["modelPositions"] for g in ground_model["geometries"]])
    result.update(
        vertices={"ground": len(ground["positions"]), "worn": len(worn["positions"]), "fitted": count},
        residual={"kind": "vertex-to-vertex" if result["method"] == "exact" else "worn-to-ground nearest neighbour",
                  **residual_stats(distance)},
        headFromGround=head_from_ground,
        wornShellHeadAABB=aabb(apply(skin, target)),
        wornGeometryHeadAABB=aabb(worn_geometry),
        wornModelHeadAABB=aabb(worn_model),
        groundShellAABB=aabb(ground_points),
        groundModelAABB=aabb(all_ground),
        groundShellNodeIdentity=bool(np.allclose(ground["nodeMatrix"], np.eye(4), atol=1e-6)),
        geometry={"worn": describe(worn, rigidVertices=count), "ground": describe(ground),
                  "sameMeshFile": normalize(worn["mesh"]) == normalize(ground["mesh"])},
    )
    if reference is not None:
        # What a runtime bounds fit would predict: the reference rotation, with
        # the ground AABB centre placed on the worn AABB centre in C_Head space.
        def bounds_fit(ground_box, worn_box):
            rotation = reference[:3, :3]
            predicted = rigid(rotation, np.array(result[worn_box]["center"])
                              - rotation @ np.array(result[ground_box]["center"]))
            error = np.linalg.norm(apply(predicted, ground_points) - apply(head_from_ground, ground_points), axis=1)
            translation, degrees = pose_difference(head_from_ground, predicted)
            return {"maxVertexErrorMm": float(error.max() * 1000),
                    "rmsVertexErrorMm": float(np.sqrt(np.mean(error ** 2)) * 1000),
                    "poseTranslationErrorMm": translation, "poseRotationErrorDegrees": degrees}
        result["boundsAutoFit"] = {"shell": bounds_fit("groundShellAABB", "wornGeometryHeadAABB"),
                                   "model": bounds_fit("groundModelAABB", "wornModelHeadAABB")}
    return result


def serialize_fit(fit, reference):
    out = {k: v for k, v in fit.items() if k != "headFromGround"}
    out["headFromGround"] = fit["headFromGround"].tolist()
    out["headFromGroundPose"] = pose(fit["headFromGround"])
    if reference is not None:
        # Correction applied in prop (ground-model) space: carrier @ delta.
        delta = np.linalg.inv(reference) @ fit["headFromGround"]
        out["relativeToReference"] = {"matrix": delta.tolist(), **pose(delta)}
    return out


def read_manifest(path):
    text = path.read_text(encoding="utf-8-sig")
    if path.suffix.lower() == ".json":
        data = json.loads(text)
        if isinstance(data, dict):
            data = data.get("helmets", data)
        if isinstance(data, dict):
            data = [{"editorId": key, **value} for key, value in data.items()]
        rows = data
    else:
        try:
            dialect = csv.Sniffer().sniff(text[:4096], delimiters=",;\t|")
        except csv.Error:
            dialect = csv.excel
        rows = list(csv.DictReader(io.StringIO(text), dialect=dialect))
    helmets = []
    for number, row in enumerate(rows, 1):
        keyed = {re.sub(r"[^a-z0-9]", "", str(k).lower()): v for k, v in row.items() if k is not None}
        entry = {}
        for field, aliases in FIELDS.items():
            value = next((keyed[a] for a in (field.lower(),) + aliases if keyed.get(a)), None)
            entry[field] = str(value).strip() if value not in (None, "") else None
        if not (entry["editorId"] or entry["formId"]) or not entry["ground"] or not entry["wornMale"]:
            raise ValueError(f"{path.name} row {number}: need editorId or formId, ground and wornMale "
                             f"(columns seen: {sorted(keyed)})")
        helmets.append(entry)
    return helmets


def stats(values):
    values = np.asarray(values, dtype=float)
    if not len(values):
        return None
    return {"count": int(len(values)), "min": float(values.min()), "median": float(np.median(values)),
            "p90": float(np.quantile(values, 0.9)), "max": float(values.max()), "std": float(values.std())}


def spread(fits):
    if not fits:
        return None
    matrices = [f["headFromGround"] for f in fits]
    rotation = mean_rotation(matrices)
    translation = np.mean([m[:3, 3] for m in matrices], axis=0)
    mean = rigid(rotation, translation)
    angles = [pose_difference(mean, m)[1] for m in matrices]
    offsets = [np.linalg.norm(m[:3, 3] - translation) * 1000 for m in matrices]
    return {"meanHeadFromGround": pose(mean), "rotationFromMeanDegrees": stats(angles),
            "translationFromMeanMm": stats(offsets)}


def groups(helmets, key):
    found = {}
    for helmet in helmets:
        value = key(helmet)
        if value:
            found.setdefault(value, []).append(helmet["editorId"] or helmet["formId"])
    return [{"path": k, "forms": v} for k, v in sorted(found.items()) if len(v) > 1]


def distinct_fits(entries, translation_mm=1.0, degrees=0.1):
    clusters = []
    for label, matrix in entries:
        for cluster in clusters:
            t, r = pose_difference(cluster["matrix"], matrix)
            if t <= translation_mm and r <= degrees:
                cluster["forms"].append(label)
                break
        else:
            clusters.append({"matrix": matrix, "forms": [label]})
    return [{"forms": c["forms"], "headFromGroundPose": pose(c["matrix"])} for c in clusters]


def survey(args):
    converter = load_converter(args.mesh_converter.resolve())
    assets = Assets(args.assets.resolve(), converter)
    helmets = read_manifest(args.manifest)
    cache = {}

    def fit(ground, worn, reference):
        key = (assets.resolve_nif(ground), assets.resolve_nif(worn))
        if key not in cache:
            cache[key] = fit_pair(assets.model(ground), assets.model(worn), args.exact_tolerance_mm, reference)
        return cache[key]

    reference, reference_source = None, None
    if args.reference_report:
        reference = np.array(json.loads(args.reference_report.read_text())["headFromGround"], dtype=float)
        reference_source = str(args.reference_report)
    target = args.reference.lower()
    match = next((h for h in helmets if target in {(h["editorId"] or "").lower(), (h["formId"] or "").lower(),
                                                   Path(normalize(h["ground"])).name,
                                                   Path(normalize(h["ground"])).stem}), None)
    pair = (match["ground"], match["wornMale"]) if match else CONSTELLATION
    computed_reference = None
    try:
        computed_reference = fit(*pair, None)["headFromGround"]
    except (MissingAsset, ValueError) as error:
        print(f"reference fit unavailable: {error}", file=sys.stderr)
    if reference is None and computed_reference is not None:
        reference, reference_source = computed_reference, f"computed: {pair[0]} -> {pair[1]}"
    if reference is not None:
        cache.clear()  # Refit with the reference prior and bounds check available.

    entries, ok = [], []
    for helmet in helmets:
        label = helmet["editorId"] or helmet["formId"]
        entry = {**{k: helmet[k] for k in ("editorId", "formId", "name")},
                 "paths": {k: helmet[k] for k in ("ground", "wornMale", "wornFemale")}}
        try:
            male = fit(helmet["ground"], helmet["wornMale"], reference)
            female = fit(helmet["ground"], helmet["wornFemale"], reference) if helmet["wornFemale"] else None
        except (MissingAsset, ValueError) as error:
            entry.update(status="error", error=str(error))
            entries.append(entry)
            print(f"{label}: {error}", file=sys.stderr)
            continue
        entry["status"] = "ok"
        entry["method"] = "exact" if male["method"] == "exact" and (
            female is None or female["method"] == "exact") else "approximate"
        entry["male"] = serialize_fit(male, reference)
        entry["female"] = serialize_fit(female, reference) if female is not None else None
        if female is not None:
            translation, degrees = pose_difference(male["headFromGround"], female["headFromGround"])
            entry["maleFemaleDifference"] = {
                "samePath": normalize(helmet["wornMale"]) == normalize(helmet["wornFemale"]),
                "translationMm": translation, "rotationDegrees": degrees,
                "wornExtentsDifferenceMm": ((np.array(female["wornShellHeadAABB"]["extents"])
                                             - np.array(male["wornShellHeadAABB"]["extents"])) * 1000).tolist()}
        entries.append(entry)
        ok.append((helmet, male, female))
        print(f"{label}: {entry['method']} residual {male['residual']['maxMm']:.3f} mm")

    exact = [m for _, m, _ in ok if m["method"] == "exact"]
    deltas = [pose(np.linalg.inv(reference) @ m["headFromGround"]) for _, m, _ in ok] if reference is not None else []
    summary = {
        "helmets": len(helmets), "ok": len(ok), "failed": len(helmets) - len(ok),
        "exact": sum(e.get("method") == "exact" for e in entries),
        "approximate": sum(e.get("method") == "approximate" for e in entries),
        "exactShare": (sum(e.get("method") == "exact" for e in entries) / len(ok)) if ok else None,
        "sameMeshFile": sum(m["geometry"]["sameMeshFile"] for _, m, _ in ok),
        "reference": {"source": reference_source,
                      "headFromGround": reference.tolist() if reference is not None else None,
                      "computedVsReport": dict(zip(("translationMm", "rotationDegrees"), pose_difference(
                          reference, computed_reference))) if args.reference_report and computed_reference is not None
                      else None},
        "deltaFromReference": {
            "angleDegrees": stats([d["angleDegrees"] for d in deltas]),
            "translationMm": stats([d["translationMagnitudeMm"] for d in deltas]),
        } if deltas else None,
        "spreadAll": spread([m for _, m, _ in ok]),
        "spreadExact": spread(exact),
        "boundsAutoFitMaxVertexErrorMm": {
            level: stats([m["boundsAutoFit"][level]["maxVertexErrorMm"] for _, m, _ in ok if "boundsAutoFit" in m])
            for level in ("shell", "model")},
        "maleFemaleRotationDegrees": stats([e["maleFemaleDifference"]["rotationDegrees"]
                                            for e in entries if e.get("maleFemaleDifference")]),
        "maleFemaleTranslationMm": stats([e["maleFemaleDifference"]["translationMm"]
                                          for e in entries if e.get("maleFemaleDifference")]),
        "sharedMeshGroups": {
            "ground": groups(helmets, lambda h: normalize(h["ground"])),
            "wornMale": groups(helmets, lambda h: normalize(h["wornMale"])),
            "wornFemale": groups(helmets, lambda h: h["wornFemale"] and normalize(h["wornFemale"])),
            "groundAndWorn": groups(helmets, lambda h: " | ".join(
                normalize(p) for p in (h["ground"], h["wornMale"], h["wornFemale"] or "") if p)),
        },
        "distinctMaleFits": distinct_fits([(h["editorId"] or h["formId"], m["headFromGround"]) for h, m, _ in ok]),
        "missingFiles": sorted(assets.missing),
    }
    report = {"tool": "authoring/survey_helmet_fits.py", "assets": str(assets.root), "manifest": str(args.manifest),
              "exactToleranceMm": args.exact_tolerance_mm, "summary": summary, "helmets": entries}
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    (args.output / "summary.md").write_text(markdown(report), encoding="utf-8")
    print(f"wrote {args.output / 'report.json'}")
    return 0 if ok else 1


def markdown(report):
    s = report["summary"]

    def num(value, digits=2):
        return "—" if value is None else f"{value:.{digits}f}"

    def line(name, block, unit):
        if not block:
            return f"- {name}: —"
        return (f"- {name}: median {num(block['median'])} {unit}, p90 {num(block['p90'])}, "
                f"max {num(block['max'])} (n={block['count']})")

    out = ["# Helmet fit survey", "",
           f"{s['ok']} of {s['helmets']} helmets fitted ({s['failed']} failed). "
           f"Exact: {s['exact']}, approximate: {s['approximate']}, exact share "
           f"{num(100 * s['exactShare'] if s['exactShare'] is not None else None, 1)}%. "
           f"Same .mesh file for ground and worn shell: {s['sameMeshFile']}.", "",
           f"Reference: {s['reference']['source'] or 'none'}", "", "## Spread", ""]
    if s["deltaFromReference"]:
        out.append(line("Rotation delta from reference", s["deltaFromReference"]["angleDegrees"], "deg"))
        out.append(line("Translation delta from reference", s["deltaFromReference"]["translationMm"], "mm"))
    for name, block in (("all", s["spreadAll"]), ("exact only", s["spreadExact"])):
        if block:
            out.append(line(f"Rotation from mean ({name})", block["rotationFromMeanDegrees"], "deg"))
            out.append(line(f"Translation from mean ({name})", block["translationFromMeanMm"], "mm"))
    for level, block in s["boundsAutoFitMaxVertexErrorMm"].items():
        out.append(line(f"Bounds auto-fit max vertex error ({level} AABB)", block, "mm"))
    out.append(line("Male vs female rotation", s["maleFemaleRotationDegrees"], "deg"))
    out.append(line("Male vs female translation", s["maleFemaleTranslationMm"], "mm"))
    out += ["", f"Distinct male fits (1 mm / 0.1 deg): {len(s['distinctMaleFits'])}", "",
            "## Helmets", "",
            "| Form | Method (M/F) | Residual max mm | Δt mm | Δr deg | M/F Δr deg | Bounds fit mm |",
            "|---|---|---|---|---|---|---|"]
    for e in report["helmets"]:
        label = e["editorId"] or e["formId"]
        if e["status"] != "ok":
            out.append(f"| {label} | error: {e['error'][:80]} | | | | | |")
            continue
        male = e["male"]
        rel = male.get("relativeToReference")
        mf = e.get("maleFemaleDifference")
        method = male["method"] + (f" / {e['female']['method']}" if e["female"] else "")
        out.append(f"| {label} | {method} | {num(male['residual']['maxMm'], 3)} | "
                   f"{num(rel and rel['translationMagnitudeMm'], 1)} | {num(rel and rel['angleDegrees'])} | "
                   f"{num(mf and mf['rotationDegrees'])} | "
                   f"{num(male.get('boundsAutoFit', {}).get('model', {}).get('maxVertexErrorMm'), 1)} |")
    shared = s["sharedMeshGroups"]
    out += ["", "## Shared mesh paths", ""]
    for kind in ("ground", "wornMale", "groundAndWorn"):
        out.append(f"- {kind}: {len(shared[kind])} shared groups")
        out += [f"  - `{g['path']}`: {', '.join(g['forms'])}" for g in shared[kind]]
    if s["missingFiles"]:
        out += ["", "## Missing files", ""] + [f"- `{m}`" for m in s["missingFiles"]]
    return "\n".join(out) + "\n"


# ---------------------------------------------------------------- self-test

def synthetic_test():
    rng = np.random.default_rng(7)

    def shell(count):
        # Ellipsoid shell with a tilted face opening: only mirror-symmetric, so
        # the rigid fit is unique. Returns points and analytic normals.
        axes = np.array([0.13, 0.16, 0.15])
        u = rng.normal(size=(count * 3, 3))
        points = u / np.linalg.norm(u, axis=1, keepdims=True) * axes
        points = points[points[:, 2] > -0.02 + 0.6 * points[:, 1]][:count]
        return points, unit(points / axes ** 2)

    truth = rigid(rotation_from_quaternion(np.array([0.95, 0.12, -0.2, 0.18])), [0.012, -0.034, 0.051])
    source, _ = shell(12000)
    fit = kabsch(source, apply(truth, source))
    assert np.abs(apply(fit, source) - apply(truth, source)).max() < 1e-9, "Kabsch did not recover the fit"
    axis, degrees = rotation_vector(truth)
    back = rotation_from_quaternion(np.concatenate(([np.cos(np.radians(degrees) / 2)],
                                                    axis * np.sin(np.radians(degrees) / 2))))
    assert np.allclose(back, truth[:3, :3], atol=1e-9), "axis-angle round trip failed"
    # Different vertex sets on the same surface: the approximate path must land close.
    target, normals = shell(18000)
    target, normals = apply(truth, target), normals @ truth[:3, :3].T
    fit, init, distance, plane = approximate_fit(source, target, normals)
    translation, rotation = pose_difference(truth, fit)
    assert rotation < 0.25 and translation < 0.5, f"approximate fit off: {translation} mm, {rotation} deg ({init})"
    return {"kabsch": "ok", "approximate": {"init": init, "translationErrorMm": translation,
                                            "rotationErrorDegrees": rotation,
                                            "nearestNeighbour": residual_stats(distance),
                                            "pointToPlane": residual_stats(plane)}}


def constellation_test(args):
    converter = load_converter(args.mesh_converter.resolve())
    assets = Assets(args.assets.resolve(), converter)
    result = fit_pair(assets.model(CONSTELLATION[0]), assets.model(CONSTELLATION[1]), args.exact_tolerance_mm)
    checks = {"method": result["method"] == "exact",
              "vertices": result["vertices"]["fitted"] == CONSTELLATION_VERTICES,
              "residual": result["residual"]["maxMm"] <= 0.1}
    report = {"checks": checks, "vertices": result["vertices"], "residual": result["residual"],
              "geometry": result["geometry"], "headFromGround": result["headFromGround"].tolist()}
    if args.reference_report:
        baked = np.array(json.loads(args.reference_report.read_text())["headFromGround"], dtype=float)
        translation, degrees = pose_difference(baked, result["headFromGround"])
        checks["matchesReport"] = translation <= 0.01 and degrees <= 0.001
        report["vsReport"] = {"translationMm": translation, "rotationDegrees": degrees}
    return report


def self_test(args):
    print(json.dumps({"synthetic": synthetic_test()}, indent=2))
    if args.mesh_converter is None:
        print("Constellation check skipped: pass --mesh-converter and --assets.", file=sys.stderr)
        return 2
    try:
        report = constellation_test(args)
    except MissingAsset as error:
        print(f"Constellation check skipped: {error}\nExtract {CONSTELLATION[0]}, {CONSTELLATION[1]} "
              f"and the .mesh files they reference into {args.assets}.", file=sys.stderr)
        return 2
    print(json.dumps({"constellation": report}, indent=2))
    return 0 if all(report["checks"].values()) else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--manifest", type=Path, help="JSON or CSV: editorId/formId, ground, wornMale, wornFemale")
    parser.add_argument("--assets", type=Path, default=Path(__file__).parent / "local-assets",
                        help="extracted assets root containing nif/ and geometries/")
    parser.add_argument("--mesh-converter", type=Path, help="MeshConverter.py")
    parser.add_argument("--output", type=Path, default=REPO / "build" / "helmet-fit-survey")
    parser.add_argument("--reference", default=CONSTELLATION[0],
                        help="EditorID, FormID or ground NIF name of the reference helmet")
    parser.add_argument("--reference-report", type=Path,
                        help="alignment-report.json from align_helmet_contact.py (the baked headFromGround)")
    parser.add_argument("--exact-tolerance-mm", type=float, default=0.1)
    parser.add_argument("--self-test", action="store_true",
                        help="synthetic checks, then reproduce the Constellation fit from --assets")
    args = parser.parse_args()
    if args.self_test:
        return self_test(args)
    if args.manifest is None or args.mesh_converter is None:
        parser.error("--manifest and --mesh-converter are required (or use --self-test)")
    return survey(args)


if __name__ == "__main__":
    sys.exit(main())
