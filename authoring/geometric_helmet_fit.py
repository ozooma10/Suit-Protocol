"""Conservative rigid registration for independently exported helmet meshes.

This is a nearest-vertex geometric fit, not exact indexed correspondence or a
surface deformation. It never rescales a model. All acceptance distances are in
metres internally and millimetres in the retained quality report.
"""
from itertools import permutations, product

import numpy as np

from survey_helmet_fits import apply, describe, kabsch, residual_stats, rigid, worn_shell

try:
    import scipy
    from scipy.spatial import cKDTree
except ImportError:
    scipy = None
    cKDTree = None


def dependency_identity():
    return {"numpy": np.__version__, "scipy": scipy.__version__ if scipy else None}


def cloud(points):
    points = np.asarray(points, dtype=float)
    if points.ndim != 2 or points.shape[1] != 3 or not len(points) or not np.isfinite(points).all():
        raise ValueError("geometric fit requires finite 3D vertices")
    # Coincident UV/normal seam vertices must not bias registration or coverage.
    _, indices = np.unique(np.round(points, 7), axis=0, return_index=True)
    return points[np.sort(indices)]


def check_spread(points):
    values = np.linalg.eigvalsh(np.cov(points.T))
    if len(points) < 100 or values[0] < 1e-6 or values[0] / values[-1] < .002:
        raise ValueError("geometric shell needs >=100 distinct vertices with three-dimensional spread")


def seeds(source, target, reference):
    _, sa = np.linalg.eigh(np.cov(source.T))
    _, ta = np.linalg.eigh(np.cov(target.T))
    rotations = [np.eye(3)]
    if reference is not None:
        rotations.append(np.asarray(reference)[:3, :3])
    # Axis permutations also cover near-equal PCA eigenvalues changing order.
    for order in permutations(range(3)):
        for signs in product((-1, 1), repeat=3):
            basis = np.eye(3)[:, order] @ np.diag(signs)
            # PCA axes are unstable on isotropic shapes. Also probe a fixed
            # frame and the animation reference frame so that symmetry cannot
            # disappear merely because eigensolvers picked different bases.
            if np.linalg.det(basis) > .999:
                rotations.append(basis)
                if reference is not None:
                    rotations.append(np.asarray(reference)[:3, :3] @ basis)
            rotation = ta @ basis @ sa.T
            if np.linalg.det(rotation) > .999:
                rotations.append(rotation)
    unique = []
    for rotation in rotations:
        if not any(np.allclose(rotation, previous, atol=1e-7, rtol=0) for previous in unique):
            unique.append(rotation)
    return [rigid(r, target.mean(0) - r @ source.mean(0)) for r in unique]


def distances(tree, target, pose):
    # Query the static ground tree in its own coordinates; no rebuild per step.
    local = (target - pose[:3, 3]) @ pose[:3, :3]
    return tree.query(local, workers=1)


def refine(source, tree, target, pose, iterations):
    for _ in range(iterations):
        distance, indices = distances(tree, target, pose)
        keep = distance <= np.quantile(distance, .95)
        updated = kabsch(source[indices[keep]], target[keep])
        movement = np.max(np.linalg.norm(apply(updated, source[indices[keep]]) -
                                         apply(pose, source[indices[keep]]), axis=1))
        pose = updated
        if movement < 1e-7:
            break
    return pose


def require_quality(quality):
    """Same gates at measurement and publication, including every rigid piece."""
    def bounded(value, upper):
        return isinstance(value, (int, float)) and np.isfinite(value) and 0 <= value <= upper

    shell = quality["shell"]
    if not all(bounded(shell[key], limit) for key, limit in
               (("maxMm", 2.), ("p95Mm", .75), ("rmsMm", .35))):
        raise ValueError(f"geometric shell exceeds 2 mm max / 0.75 mm p95 / 0.35 mm RMS: {shell}")
    coverage = quality["groundCoverageWithin2mm"]
    if not bounded(coverage, 1.) or coverage < .8:
        raise ValueError(f"geometric shell covers only {coverage:.1%} of the ground shell (need 80%)")
    if quality["distinctShellVertices"] < 100 or not quality["pieces"]:
        raise ValueError("insufficient geometric evidence")
    for piece in quality["pieces"]:
        if not all(bounded(piece[key], limit) for key, limit in
                   (("maxMm", 10.), ("p95Mm", 7.), ("rmsMm", 4.))):
            raise ValueError(f"rigid piece exceeds 10 mm max / 7 mm p95 / 4 mm RMS: {piece['name']}")
    if not bounded(quality["poseDisagreementMm"], 2.):
        raise ValueError("ambiguous geometric fit: accepted starting poses disagree by more than 2 mm")


def fit_geometric_pair(ground_model, worn_model, reference=None):
    if cKDTree is None:
        raise ValueError("geometric matching needs SciPy; install authoring/requirements.txt or use --exact-only")
    warnings = ground_model["warnings"] + worn_model["warnings"]
    if warnings:
        raise ValueError("geometric conversion needs review: " + "; ".join(warnings))
    count, worn, selected = worn_shell(worn_model)[0]
    target = cloud(apply(worn["head"]["matrix"], worn["positions"][selected]))
    check_spread(target)
    # A material match anchors the main shell. Accessories may be split/merged
    # differently; validate them against the whole ground model after fitting.
    grounds = [g for g in ground_model["geometries"] if g["head"] is None and
               worn["matPath"] and g["matPath"].casefold() == worn["matPath"].casefold()]
    if not grounds:
        raise ValueError("geometric fit requires an unskinned ground shell with the worn shell's material")
    all_ground = cloud(np.concatenate([g["modelPositions"] for g in ground_model["geometries"]]))
    all_tree = cKDTree(all_ground)
    target_tree = cKDTree(target)
    pieces = []
    for geometry in worn_model["geometries"]:
        if geometry["head"] is not None:
            keep = geometry["head"]["weight"] > .999
            if keep.any():
                pieces.append((geometry["name"], cloud(apply(geometry["head"]["matrix"], geometry["positions"][keep]))))
    coarse = target[np.random.default_rng(41).choice(len(target), min(len(target), 1500), replace=False)]
    accepted, failures, starts = [], [], 0
    for ground in grounds:
        source = cloud(ground["modelPositions"])
        try:
            check_spread(source)
        except ValueError as error:
            failures.append(str(error))
            continue
        tree = cKDTree(source)
        for initial in seeds(source, target, reference):
            starts += 1
            pose = refine(source, tree, coarse, initial, 35)
            d, _ = distances(tree, coarse, pose)
            # This only prunes obviously wrong seeds. Full, untrimmed evidence
            # below decides acceptance, never the ICP's trimmed objective.
            if np.quantile(d, .95) > .012:
                continue
            pose = refine(source, tree, target, pose, 75)
            d, _ = distances(tree, target, pose)
            reverse, _ = target_tree.query(apply(pose, source), workers=1)
            quality = {"shell": residual_stats(d), "groundCoverageWithin2mm": float(np.mean(reverse <= .002)),
                       "distinctShellVertices": len(target), "pieces": [], "poseDisagreementMm": 0.}
            for name, points in pieces:
                error, _ = distances(all_tree, points, pose)
                quality["pieces"].append({"name": name, "vertices": len(points), **residual_stats(error)})
            try:
                require_quality(quality)
            except ValueError as error:
                failures.append(str(error))
                continue
            accepted.append((quality["shell"]["rmsMm"], pose, quality, ground))
    if not accepted:
        raise ValueError("no acceptable geometric fit; " + (failures[0] if failures else "all starting poses failed coarse alignment"))
    accepted.sort(key=lambda entry: entry[0])
    _, pose, quality, ground = accepted[0]
    # Compare displacement over the prop, not just translation at the origin:
    # a near-symmetric shell may have two excellent but incompatible rotations.
    quality["poseDisagreementMm"] = max(float(np.max(np.linalg.norm(
        apply(pose, all_ground) - apply(other, all_ground), axis=1)) * 1000) for _, other, _, _ in accepted)
    quality.update(startingPoses=starts, acceptedPoses=len(accepted))
    require_quality(quality)
    return {"method": "geometric", "warnings": warnings, "headFromGround": pose,
            "residual": {"kind": "nearest-vertex", **quality["shell"]},
            "vertices": {"fitted": count}, "quality": quality,
            "geometry": {"ground": describe(ground), "worn": describe(worn)}}
