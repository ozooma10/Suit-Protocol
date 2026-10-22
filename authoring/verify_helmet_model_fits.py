"""Verify shipped OSF prop corrections against the original extracted vertices."""

import argparse
import hashlib
import json
import re
from pathlib import Path

import numpy as np

import build_helmet_model_fits as build
import survey_helmet_fits as survey


def native_corrections():
    """Read the actual float32 matrices compiled into the plugin."""
    entries = re.findall(r'"([0-9a-f]{12})", "[^"\n]+", "[^"\n]+",\s*\{([^}]+)\},\s*\{([^}]+)\}',
                         build.HEADER.read_text(encoding="utf-8"))
    result = {}
    for identifier, rotation, position in entries:
        def floats(text):
            return np.array([float(v.strip().removesuffix("F")) for v in text.split(",") if v.strip()], dtype=np.float32).astype(float)
        result[identifier] = survey.rigid(floats(rotation).reshape(3, 3), floats(position))
    if len(result) != len(entries):
        raise ValueError("duplicate native fit IDs")
    return result


def verify(args):
    source = json.loads(build.SOURCE.read_text(encoding="utf-8"))
    corrections = native_corrections()
    assets = survey.Assets(args.assets.resolve(), survey.load_converter(args.mesh_converter.resolve()))
    reference = np.array(source["referenceHeadFromGround"])
    results = []
    for fit in source["fits"]:
        for side in ("ground", "worn"):
            nif = assets.resolve_nif(fit[side])
            mesh = assets.resolve_mesh(fit[side + "Geometry"]["mesh"])
            if hashlib.sha256(nif.read_bytes()).hexdigest() != fit[side + "NifSha256"]:
                raise ValueError(f"{fit['id']}: {side} NIF differs from measured input")
            if hashlib.sha256(mesh.read_bytes()).hexdigest() != fit[side + "MeshSha256"]:
                raise ValueError(f"{fit['id']}: {side} mesh differs from measured input")

        def geometry(side):
            expected = fit[side + "Geometry"]
            matches = [g for g in assets.model(fit[side])["geometries"]
                       if g["mesh"] == expected["mesh"] and g["name"] == expected["name"]]
            if len(matches) != 1:
                raise ValueError(f"{fit['id']}: selected {side} geometry is missing or ambiguous")
            return matches[0]

        ground, worn = geometry("ground"), geometry("worn")
        selected = worn["head"]["weight"] > survey.RIGID_WEIGHT
        if int(selected.sum()) != fit["rigidVertices"]:
            raise ValueError("rigid vertex selection differs from survey")
        delta = corrections[fit["id"]]
        predicted = survey.apply(reference @ delta, ground["modelPositions"][selected])
        target = survey.apply(worn["head"]["matrix"], worn["positions"][selected])
        residual = survey.residual_stats(np.linalg.norm(predicted - target, axis=1))
        if residual["maxMm"] > .1:
            raise ValueError(f"{fit['id']}: shipped transform exceeds 0.1 mm: {residual}")
        results.append({"id": fit["id"], "ground": fit["ground"], "vertices": int(selected.sum()), **residual})
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps({"verified": len(results), "fits": results}, indent=2) + "\n", encoding="utf-8")
    print(f"Verified {len(results)} shipped corrections against extracted geometry; "
          f"maximum residual {max(r['maxMm'] for r in results):.6f} mm.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--assets", type=Path, default=Path("authoring/local-assets"))
    parser.add_argument("--mesh-converter", type=Path, required=True)
    parser.add_argument("--output", type=Path, default=Path("build/helmet-fit-survey/shipped-fit-verification.json"))
    verify(parser.parse_args())
