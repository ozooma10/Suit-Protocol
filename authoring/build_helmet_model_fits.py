"""Generate native model-fit lookup data from verified measurements.

Normal generation uses the checked-in, geometry-free helmet-model-fits.json.
--survey/--manifest imports only exact <=0.1 mm fits from a private survey into
that source first. Approximate fits (including Mark I) cannot be promoted here.
--check compares generated files without writing them.
"""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path

import numpy as np

from asset_io import model_path

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "authoring/helmet-model-fits.json"
HEADER = ROOT / "src/Core/HelmetModelFits.generated.h"


def rigid_matrix(value):
    matrix = np.array(value, dtype=float)
    if matrix.shape != (4, 4) or not np.isfinite(matrix).all():
        raise ValueError("expected finite 4x4 transform")
    if not np.allclose(matrix[3], [0, 0, 0, 1], atol=1e-8, rtol=0):
        raise ValueError("invalid affine row")
    r = matrix[:3, :3]
    if not np.allclose(r.T @ r, np.eye(3), atol=1e-5, rtol=0) or np.linalg.det(r) < 0:
        raise ValueError("fit must be a rigid proper rotation")
    # Remove floating-point skin-matrix drift before storing native correction matrices.
    u, _, vt = np.linalg.svd(r)
    matrix[:3, :3] = u @ vt
    return matrix


def import_survey(report, manifest):
    reference = rigid_matrix(report["summary"]["reference"]["headFromGround"])
    files = {model_path(f["path"]): f["sha256"] for f in manifest["extractedFiles"]}
    included, excluded = {}, {}
    for helmet in report["helmets"]:
        key = tuple(model_path(helmet["paths"][k]) for k in ("ground", "wornMale"))
        label = helmet["editorId"] or helmet["formId"]
        fit = helmet.get("male", {})
        accepted = (helmet["status"] == "ok" and fit.get("method") == "exact" and
                    fit["residual"]["kind"] == "vertex-to-vertex" and
                    0 <= fit["residual"]["maxMm"] <= 0.1 and fit["vertices"]["fitted"] >= 100)
        if not accepted:
            excluded.setdefault(key, {"ground": key[0], "worn": key[1], "forms": [],
                                      "reason": "not an exact <=0.1 mm rigid-vertex fit"})["forms"].append(label)
            continue
        matrix = rigid_matrix(fit["headFromGround"])
        if key in included:
            if not np.allclose(included[key]["headFromGround"], matrix, atol=1e-8, rtol=0):
                raise ValueError(f"conflicting transforms for {key}")
            included[key]["forms"].append(label)
            continue
        identifier = hashlib.sha256("\n".join(key).encode()).hexdigest()[:12]
        included[key] = {
            "id": identifier, "ground": key[0], "worn": key[1], "sex": "male",
            "method": "exact", "maxResidualMm": fit["residual"]["maxMm"],
            "rigidVertices": fit["vertices"]["fitted"], "forms": [label],
            "groundNifSha256": files[key[0]], "wornNifSha256": files[key[1]],
            "groundGeometry": fit["geometry"]["ground"], "wornGeometry": fit["geometry"]["worn"],
            "groundMeshSha256": files["geometries/" + model_path(fit["geometry"]["ground"]["mesh"]) + ".mesh"],
            "wornMeshSha256": files["geometries/" + model_path(fit["geometry"]["worn"]["mesh"]) + ".mesh"],
            "headFromGround": matrix.tolist(),
        }
    if not included:
        raise ValueError("survey contains no verified exact fits")
    return {
        "schema": 1, "reference": "Constellation, recomputed with align_helmet_contact.fit_head_from_ground",
        "referenceHeadFromGround": reference.tolist(),
        "sourcePluginSha256": manifest["sourceSha256"],
        "scope": "Base-game male model pairs; no female fallback or same-path replacement geometry validation.",
        "fits": [included[k] for k in sorted(included)],
        "excluded": [excluded[k] for k in sorted(excluded)],
    }


def corrections(source):
    if source["schema"] != 1:
        raise ValueError("unsupported fit source schema")
    reference = rigid_matrix(source["referenceHeadFromGround"])
    seen_ids, seen_pairs = set(), set()
    for fit in source["fits"]:
        key = (model_path(fit["ground"]), model_path(fit["worn"]), fit["sex"])
        if key in seen_pairs or fit["id"] in seen_ids:
            raise ValueError("duplicate model pair or fit ID")
        if fit["method"] != "exact" or not 0 <= fit["maxResidualMm"] <= .1 or fit["rigidVertices"] < 100:
            raise ValueError("only verified exact <=0.1 mm fits may be shipped")
        if fit["sex"] != "male":
            raise ValueError("female fits require independent validation and runtime support")
        if len(fit["id"]) != 12 or any(c not in "0123456789abcdef" for c in fit["id"]):
            raise ValueError("invalid fit identifier")
        seen_pairs.add(key)
        seen_ids.add(fit["id"])
        target = rigid_matrix(fit["headFromGround"])
        # AFs already place the Constellation ground model in head space.
        # Post-multiply each prop/stow placement by this model-local correction.
        delta = rigid_matrix(np.linalg.inv(reference) @ target)
        if not np.allclose(reference @ delta, target, atol=1e-8, rtol=0):
            raise ValueError("reference correction composition failed")
        yield fit, delta


def generate(source):
    header = [
        "// Generated by authoring/build_helmet_model_fits.py; do not edit.",
        "// Standard column-vector rotations; engine storage conversion is applied once.",
        "#pragma once", "", '#include "Core/HelmetModelFits.h"', "",
        "namespace SuitProtocol", "{",
        f"    inline constexpr std::array<HelmetModelFit, {len(source['fits'])}> kHelmetModelFits{{{{",
    ]
    for fit, delta in corrections(source):
        position = delta[:3, 3].tolist()
        def floats(values):
            # Emit the actual native float32 precision, suppressing numerical
            # zero from SVD/inversion so BLAS roundoff cannot dirty the header.
            return ", ".join(f"{float(np.float32(v)) if abs(v) >= 1e-12 else 0.0:.9e}F" for v in values)
        header += [
            "        {",
            f'            "{fit["id"]}", "{fit["ground"]}", "{fit["worn"]}",',
            f"            {{ {floats(delta[:3, :3].flat)} }},",
            f"            {{ {floats(position)} }},",
            "        },",
        ]
    header += ["    }};", "}", ""]
    return {HEADER: "\n".join(header)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=SOURCE)
    parser.add_argument("--survey", type=Path)
    parser.add_argument("--manifest", type=Path)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    if bool(args.survey) != bool(args.manifest) or (args.survey and args.check):
        parser.error("--survey and --manifest must be provided together, without --check")
    if args.survey:
        source = import_survey(json.loads(args.survey.read_text(encoding="utf-8")),
                               json.loads(args.manifest.read_text(encoding="utf-8")))
        args.source.write_text(json.dumps(source, indent=2) + "\n", encoding="utf-8")
    source = json.loads(args.source.read_text(encoding="utf-8"))
    outputs = generate(source)
    for path, content in outputs.items():
        if args.check:
            if not path.exists() or path.read_text(encoding="utf-8") != content:
                raise SystemExit(f"stale generated artifact: {path}")
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content, encoding="utf-8")
    print(f"{'Verified' if args.check else 'Generated'} {len(source['fits'])} native model fits.")


if __name__ == "__main__":
    main()
