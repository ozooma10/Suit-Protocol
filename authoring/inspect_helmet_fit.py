"""Inspect a survey fit's outliers against all ground-model triangle surfaces.

This does not refit or trim the survey result. It distinguishes a sparse vertex
sampling artifact from an actual surface mismatch before a fit is shipped.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path

import numpy as np

import survey_helmet_fits as survey


def triangle_distances(points, triangles):
    """Exact minimum distance to triangle interiors and clamped edges."""
    a, b, c = triangles[:, 0], triangles[:, 1], triangles[:, 2]
    ab, ac = b - a, c - a
    normal = np.cross(ab, ac)
    normal_sq = np.einsum("ij,ij->i", normal, normal)
    d00, d01, d11 = (np.einsum("ij,ij->i", x, y) for x, y in
                     ((ab, ab), (ab, ac), (ac, ac)))
    denominator = d00 * d11 - d01 * d01
    distances = []
    for point in points:
        ap = point - a
        signed = np.einsum("ij,ij->i", ap, normal)
        projection = ap - normal * np.divide(
            signed, normal_sq, out=np.zeros_like(signed), where=normal_sq > 1e-20)[:, None]
        d20 = np.einsum("ij,ij->i", projection, ab)
        d21 = np.einsum("ij,ij->i", projection, ac)
        v = np.divide(d11 * d20 - d01 * d21, denominator,
                      out=np.zeros_like(d20), where=denominator > 1e-20)
        w = np.divide(d00 * d21 - d01 * d20, denominator,
                      out=np.zeros_like(d20), where=denominator > 1e-20)
        inside = (v >= 0) & (w >= 0) & (v + w <= 1) & (denominator > 1e-20)
        squared = np.full(len(triangles), np.inf)
        np.divide(signed * signed, normal_sq, out=squared, where=inside)
        for start, end in ((a, b), (b, c), (c, a)):
            edge = end - start
            length_sq = np.einsum("ij,ij->i", edge, edge)
            t = np.clip(np.divide(np.einsum("ij,ij->i", point - start, edge), length_sq,
                                 out=np.zeros_like(length_sq), where=length_sq > 1e-20), 0, 1)
            delta = point - (start + edge * t[:, None])
            squared = np.minimum(squared, np.einsum("ij,ij->i", delta, delta))
        distances.append(np.sqrt(squared.min()))
    return np.array(distances)


def inspect(args):
    report = json.loads(args.report.read_text(encoding="utf-8"))
    entry = next(h for h in report["helmets"] if h["editorId"] == args.editor_id)
    if entry["status"] != "ok":
        raise ValueError("the selected helmet has no completed fit")
    fit = np.array(entry["male"]["headFromGround"])
    assets = survey.Assets(args.assets.resolve(), survey.load_converter(args.mesh_converter.resolve()))
    ground, worn = assets.model(entry["paths"]["ground"]), assets.model(entry["paths"]["wornMale"])
    _, shell, selected = survey.worn_shell(worn)[0]
    target = survey.apply(shell["head"]["matrix"], shell["positions"][selected])
    cloud = np.concatenate([survey.apply(fit, g["modelPositions"]) for g in ground["geometries"]])
    _, vertex_distance = survey.nearest(target, cloud)
    outliers = vertex_distance * 1000 > args.outlier_mm
    triangles = []
    for geometry in ground["geometries"]:
        if geometry["mesh"].startswith("<internal"):
            raise ValueError("triangle inspection currently requires external .mesh assets")
        mesh = assets.converter.ImportMeshAsNumpy(str(assets.resolve_mesh(geometry["mesh"])))
        triangles.append(survey.apply(fit, geometry["modelPositions"])[mesh["vertex_indices_raw"]])
    surface_distance = triangle_distances(target[outliers], np.concatenate(triangles))
    result = {
        "editorId": entry["editorId"], "paths": entry["paths"],
        "method": entry["male"]["method"], "headFromGround": fit.tolist(),
        "rigidVertices": len(target), "outlierThresholdMm": args.outlier_mm,
        "outlierVertices": int(outliers.sum()),
        "outlierIndices": np.flatnonzero(selected)[outliers].tolist(),
        "allGroundVertexResidual": survey.residual_stats(vertex_distance),
        "remainingVertexResidual": survey.residual_stats(vertex_distance[~outliers]),
        "outlierSurfaceResidual": survey.residual_stats(surface_distance) if len(surface_distance) else None,
        "outliersBeyondSurfaceThreshold": int((surface_distance * 1000 > args.outlier_mm).sum()),
        "outlierHeadBounds": survey.aabb(target[outliers]) if outliers.any() else None,
        "decision": "excluded: full rigid-vertex fit is not verified" if
                    (vertex_distance * 1000 > report["exactToleranceMm"]).any() else
                    "candidate: inspect correspondence before changing method classification",
    }
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "inspection.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    if args.plot:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt

        fig, axes = plt.subplots(1, 3, figsize=(14, 5), layout="constrained")
        for ax, (i, j), title in zip(axes, ((1, 0), (2, 0), (2, 1)),
                                    ("Side (head Y/X)", "Front (head Z/X)", "Top (head Z/Y)")):
            ax.scatter(cloud[:, i] * 1000, cloud[:, j] * 1000, s=1, alpha=.15, c="#64748b",
                       label="Ground model")
            ax.scatter(target[~outliers, i] * 1000, target[~outliers, j] * 1000,
                       s=1, alpha=.2, c="#2563eb", label="Worn rigid vertices")
            ax.scatter(target[outliers, i] * 1000, target[outliers, j] * 1000,
                       s=12, c="#dc2626", label=f"Outliers > {args.outlier_mm:g} mm")
            ax.set(title=title, xlabel="mm", ylabel="mm", aspect="equal")
            ax.grid(alpha=.15)
        axes[0].legend(loc="lower left", fontsize=8)
        fig.suptitle(f"{args.editor_id}: {outliers.sum()} of {len(target)} rigid vertices exceed "
                     f"{args.outlier_mm:g} mm")
        fig.savefig(args.output / "outliers.png", dpi=150)
        plt.close(fig)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report", type=Path, default=Path("build/helmet-fit-survey/report.json"))
    parser.add_argument("--assets", type=Path, default=Path("authoring/local-assets"))
    parser.add_argument("--mesh-converter", type=Path, required=True)
    parser.add_argument("--editor-id", default="Spacesuit_Mark1_Helmet")
    parser.add_argument("--output", type=Path, default=Path("build/helmet-fit-survey/mark1"))
    parser.add_argument("--outlier-mm", type=float, default=1.0)
    parser.add_argument("--plot", action="store_true")
    inspect(parser.parse_args())
