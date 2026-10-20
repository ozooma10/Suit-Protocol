"""Generate native model-fit lookup data and OSF scenes from verified measurements.

Normal generation uses the checked-in, geometry-free helmet-model-fits.json.
--survey/--manifest imports only exact <=0.1 mm fits from a private survey into
that source first. Approximate fits (including Mark I) cannot be promoted here.
--check compares generated files without writing them.
"""

from __future__ import annotations

import argparse
import copy
import hashlib
import json
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "authoring/helmet-model-fits.json"
SCENES = ROOT / "dist/OSF/SuitProtocol/suitprotocol.osf.json"
HEADER = ROOT / "src/Core/HelmetModelFits.generated.h"
OUTPUT_SCENES = ROOT / "dist/OSF/SuitProtocol/helmet-model-fits.osf.json"


def model_path(path):
    path = path.replace("\\", "/").lower()
    for prefix in ("./", "data/", "meshes/"):
        if path.startswith(prefix):
            path = path[len(prefix):]
    return path


def rigid_matrix(value):
    matrix = np.array(value, dtype=float)
    if matrix.shape != (4, 4) or not np.isfinite(matrix).all():
        raise ValueError("expected finite 4x4 transform")
    if not np.allclose(matrix[3], [0, 0, 0, 1], atol=1e-8, rtol=0):
        raise ValueError("invalid affine row")
    r = matrix[:3, :3]
    if not np.allclose(r.T @ r, np.eye(3), atol=1e-5, rtol=0) or np.linalg.det(r) < 0:
        raise ValueError("fit must be a rigid proper rotation")
    # Remove floating-point skin-matrix drift before converting to XYZ degrees.
    u, _, vt = np.linalg.svd(r)
    matrix[:3, :3] = u @ vt
    return matrix


def xyz_degrees(rotation):
    """Column-vector Rz * Ry * Rx, the OSF prop authoring convention."""
    y = np.arcsin(np.clip(-rotation[2, 0], -1, 1))
    if abs(np.cos(y)) > 1e-8:
        x = np.arctan2(rotation[2, 1], rotation[2, 2])
        z = np.arctan2(rotation[1, 0], rotation[0, 0])
    else:
        x = np.arctan2(-rotation[1, 2], rotation[1, 1])
        z = 0.
    return np.degrees([x, y, z]).tolist()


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


def generate(source, base):
    header = [
        "// Generated by authoring/build_helmet_model_fits.py; do not edit.",
        "// Standard column-vector rotations; engine storage conversion is applied once.",
        "#pragma once", "", '#include "Core/HelmetModelFits.h"', "",
        "namespace SuitProtocol", "{",
        f"    inline constexpr std::array<HelmetModelFit, {len(source['fits'])}> kHelmetModelFits{{{{",
    ]
    document = {k: copy.deepcopy(v) for k, v in base.items() if k not in ("props", "scenes")}
    document["name"] = "Suit Protocol - Verified Helmet Model Fits"
    document["props"], document["scenes"] = {}, []
    for fit, delta in corrections(source):
        rotation, position = xyz_degrees(delta[:3, :3]), delta[:3, 3].tolist()
        template = copy.deepcopy(base["props"]["helmet"])
        if any(k in template for k in ("position", "rotation", "scale")):
            raise ValueError("base prop must retain its identity attachment")
        template.update(position=position, rotation=rotation)
        prop_key = "helmet_" + fit["id"]
        document["props"][prop_key] = template
        for base_scene in base["scenes"]:
            scene = copy.deepcopy(base_scene)
            scene["id"] += ".fit." + fit["id"]
            for stage in scene["stages"]:
                for action in stage.get("action", []):
                    if action.get("type") == "osf.prop.attach" and action.get("prop") == "helmet":
                        if any(k in action for k in ("source", "node", "attachmentNode", "position", "rotation", "scale", "use")):
                            raise ValueError("unexpected inline attachment override in base scene")
                        # Keep the instance ID 'helmet' unchanged so destroy/reuse
                        # behavior and every cue retain their original semantics.
                        action["use"] = prop_key
            document["scenes"].append(scene)
        def floats(values):
            return ", ".join(f"{float(v):.10e}F" for v in values)
        header += [
            "        {",
            f'            "{fit["id"]}", "{fit["ground"]}", "{fit["worn"]}",',
            f"            {{ {floats(delta[:3, :3].flat)} }},",
            f"            {{ {floats(position)} }},",
            "        },",
        ]
    header += ["    }};", "}", ""]
    return {HEADER: "\n".join(header), OUTPUT_SCENES: json.dumps(document, indent=2) + "\n"}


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
    outputs = generate(source, json.loads(SCENES.read_text(encoding="utf-8")))
    for path, content in outputs.items():
        if args.check:
            if not path.exists() or path.read_text(encoding="utf-8") != content:
                raise SystemExit(f"stale generated artifact: {path}")
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content, encoding="utf-8")
    print(f"{'Verified' if args.check else 'Generated'} {len(source['fits'])} model fits and "
          f"{len(source['fits']) * len(json.loads(SCENES.read_text())['scenes'])} scene variants.")


if __name__ == "__main__":
    main()
