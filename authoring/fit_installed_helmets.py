"""Generate loadable corrections for the current installed helmet models.

Run once after changing helmet mods. Reads plugins and winning loose/BA2 assets,
measures rigid fits, caches by content, and writes a Data-root output mod.
No game, MO2 profile, source mesh, or shipped fit table is edited.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile

import numpy as np

from asset_io import digest, load_converter, model_path
from build_helmet_model_fits import rigid_matrix, SOURCE
from installed_helmet_assets import (
    DataFiles, InstalledAssets, archive_paths, configured_archives, enabled_plugins, extract_model,
    installed_helmets, load_plugins, mo2_roots, read_ini,
)
from survey_helmet_fits import Assets, fit_pair
from geometric_helmet_fit import dependency_identity, fit_geometric_pair, require_quality

ROOT = Path(__file__).resolve().parents[1]
FIT_RELATIVE = Path("SFSE/Plugins/SuitProtocol/HelmetFits/50-installed.json")


def atomic_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, temporary = tempfile.mkstemp(prefix=path.name + ".", suffix=".tmp", dir=path.parent)
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as stream:
            json.dump(value, stream, indent=2, allow_nan=False)
            stream.write("\n")
        os.replace(temporary, path)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)


def fingerprint(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True, separators=(",", ":")).encode()).hexdigest()


def correction(ground, worn, fit, reference):
    if fit["method"] == "geometric" and fit["residual"]["kind"] == "nearest-vertex":
        require_quality(fit["quality"])
    elif fit["method"] != "exact" or fit["residual"]["kind"] != "vertex-to-vertex" or not (
            0 <= fit["residual"]["maxMm"] <= .1) or fit["vertices"]["fitted"] < 100:
        raise ValueError("fit does not meet exact <=0.1 mm / 100 rigid vertices acceptance")
    if fit.get("warnings"):
        raise ValueError("model conversion needs review: " + "; ".join(fit["warnings"]))
    delta = rigid_matrix(np.linalg.inv(reference) @ rigid_matrix(fit["headFromGround"]))
    if np.max(np.abs(delta[:3, 3])) > 2:
        raise ValueError("correction exceeds runtime's two-metre translation limit")
    result = {"id": "installed-" + fingerprint([ground, worn])[:16], "ground": ground, "worn": worn,
            "rotation": delta[:3, :3].flatten().tolist(), "translation": delta[:3, 3].tolist(),
            "method": fit["method"], "maxResidualMm": float(fit["residual"]["maxMm"]),
            "rigidVertices": int(fit["vertices"]["fitted"])}
    if fit["method"] == "geometric":
        result.update(quality=fit["quality"], geometry=fit["geometry"])
    return result


def fit_models(helmets, source, converter, cache_dir, solver_identity, reference, *, exact_only=False):
    pairs = {}
    for helmet in helmets:
        for field in ("wornMale", "wornFemale"):
            if helmet[field]:
                key = (model_path(helmet["ground"]), model_path(helmet[field]))
                pairs.setdefault(key, []).append({"form": helmet["form"], "sex": field.removeprefix("worn").lower()})
    fits, report, cache_hits = [], [], 0
    # Extraction is isolated per run. Cache retains only hashes and measurements,
    # never copyrighted geometry or a stale extracted asset from an old load order.
    with tempfile.TemporaryDirectory(prefix="suit-helmet-fit-") as temporary:
        root = Path(temporary)
        assets = Assets(root, converter)
        extracted = {}
        for (ground, worn), users in sorted(pairs.items()):
            entry = {"ground": ground, "worn": worn, "users": users}
            receipts = []
            try:
                for model in (ground, worn):
                    if model not in extracted:
                        extracted[model] = extract_model(source, model, root, converter)
                    receipts.extend(extracted[model])
                # Source locations are provenance only; identical winning bytes
                # have the same cached fit even after moving a mod directory.
                identity = {"solver": solver_identity, "exactOnly": exact_only, "dependencies": dependency_identity(),
                            "pair": [ground, worn], "files": sorted(
                    {(f["path"], f["sha256"]) for f in receipts})}
                key = fingerprint(identity)
                cache_path = cache_dir / (key + ".json")
                cached = None
                if cache_path.is_file():
                    try:
                        value = json.loads(cache_path.read_text(encoding="utf-8"))
                        if isinstance(value, dict) and isinstance(value.get("result"), dict) and value.get("key") == key and value.get("resultHash") == fingerprint(value["result"]):
                            cached = value
                    except (ValueError, OSError):
                        pass
                cache_hit = cached is not None
                if cached is None:
                    try:
                        ground_model, worn_model = assets.model(ground), assets.model(worn)
                        try:
                            measured = fit_pair(ground_model, worn_model, .1, reference, exact_only=True)
                        except ValueError as exact_error:
                            if exact_only:
                                raise
                            try:
                                measured = fit_geometric_pair(ground_model, worn_model, reference)
                            except ValueError as geometric_error:
                                raise ValueError(f"exact: {exact_error}; geometric: {geometric_error}") from geometric_error
                        result = correction(ground, worn, measured, reference)
                    except (ValueError, KeyError, IndexError, np.linalg.LinAlgError) as error:
                        result = {"ground": ground, "worn": worn, "disabled": True, "reason": str(error)}
                    cached = {"key": key, "result": result, "resultHash": fingerprint(result)}
                    atomic_json(cache_path, cached)
                else:
                    cache_hits += 1
                result = cached["result"]
                entry.update(cached=cache_path.name, cacheHit=cache_hit,
                             inputs=receipts)
            except (OSError, ValueError, KeyError, IndexError) as error:
                # Disable the named pair even if it has a built-in correction:
                # a missing/replaced mesh must not inherit a stale vanilla fit.
                result = {"ground": ground, "worn": worn, "disabled": True, "reason": str(error)}
                entry["inputs"] = receipts
            fits.append(result)
            entry.update(result)
            report.append(entry)
            print(f"{'REVIEW' if result.get('disabled') else 'FITTED'} {ground} -> {worn}", flush=True)
    return fits, report, cache_hits


def run(args):
    roots = mo2_roots(args.data, args.mo2_profile, args.mo2_mods, args.mo2_overwrite) if args.mo2_profile else [args.data]
    roots.extend(args.asset_root)
    files = DataFiles(roots)
    ini_paths = [args.data.parent / "Starfield.ini"]
    if args.mo2_profile:
        ini_paths.extend(args.mo2_profile / name for name in ("Starfield.ini", "StarfieldCustom.ini", "initweaks.ini"))
    ini_paths.extend(args.ini)
    config = read_ini(ini_paths)
    plugins_file = args.load_order or args.plugins or (args.mo2_profile / "plugins.txt" if args.mo2_profile else None)
    if plugins_file is None:
        raise ValueError("supply --mo2-profile, --plugins or an enabled-only --load-order file")
    ccc = args.ccc or args.data.parent / "Starfield.ccc"
    names = enabled_plugins(files, plugins_file, config, ccc, explicit=bool(args.load_order))
    ordered, plugins = load_plugins(files, names)
    if not ordered:
        raise ValueError("no active plugins; refusing to replace installed corrections")
    helmets, skipped = installed_helmets(ordered, plugins)
    print(f"Resolved {len(ordered)} plugins, {len(helmets)} standalone helmets; {len(skipped)} excluded.", flush=True)
    converter_path = args.mesh_converter.resolve()
    converter = load_converter(converter_path)
    # Use the reference baked into the animations, never the installed (possibly
    # replaced) Constellation mesh as a new reference frame.
    reference = rigid_matrix(json.loads(SOURCE.read_text(encoding="utf-8"))["referenceHeadFromGround"])
    identity = {"reference": reference.tolist(), "converter": digest(converter_path),
                "dll": digest(converter_path.with_name("MeshConverter.dll")),
                "code": {name: digest(Path(__file__).with_name(name)) for name in (
                    "fit_installed_helmets.py", "installed_helmet_assets.py", "asset_io.py",
                    "survey_helmet_fits.py", "geometric_helmet_fit.py", "rigid_math.py", "build_helmet_model_fits.py")}}
    source = InstalledAssets(files)
    paths = archive_paths(files, ordered, config, args.archives)
    try:
        ini_archives = {name.lower() for name in configured_archives(config)}
        for path in paths:
            group = None
            if not args.archives and path.name.lower() not in ini_archives:
                group = next((p.name for p in ordered if path.stem.lower() == Path(p.name).stem or
                              path.stem.lower().startswith(Path(p.name).stem + " - ")), None)
            source.add_archive(path, group)
        fits, measured, hits = fit_models(helmets, source, converter, args.cache, identity, reference, exact_only=args.exact_only)
    finally:
        source.close()
    supported = sum(not fit.get("disabled", False) for fit in fits)
    report = {"schema": 1, "plugins": [p.name for p in ordered], "dataRoots": [str(p) for p in files.roots],
              "archives": [str(p) for p in paths], "iniFiles": [str(p) for p in ini_paths if p.is_file()],
              "helmets": helmets, "skipped": skipped, "pairs": measured,
              "summary": {"supportedPairs": supported, "reviewPairs": len(fits) - supported, "cacheHits": hits},
              "limitations": ["Rigid standalone models only; geometric fits are approximate, with bounded residuals.",
                              "No grip/clearance adaptation or guarantee of all-angle visual acceptance.",
                              "No inherited models, object-mod geometry swaps or race-dependent addon selection.",
                              "Restart the game after installing; rerun after any helmet/load-order/asset changes."]}
    output = args.output / FIT_RELATIVE
    atomic_json(args.report, report)
    atomic_json(output, {"schema": 1, "reference": "constellation-v1", "fits": fits})
    print(f"Wrote {supported} corrections and {len(fits) - supported} review exclusions ({hits} cached): {output}")
    print(f"Report: {args.report}")
    return report


def parser():
    result = argparse.ArgumentParser(description=__doc__)
    result.add_argument("--data", type=Path, required=True, help="game Data directory (virtual Data when launched through MO2)")
    group = result.add_mutually_exclusive_group(required=True)
    group.add_argument("--mo2-profile", type=Path, help="read this profile's plugins/modlist without launching MO2")
    group.add_argument("--plugins", type=Path, help="Starfield plugins.txt; only starred entries plus official masters")
    group.add_argument("--load-order", type=Path, help="explicit enabled-only list, lowest priority first; no implicit plugins added")
    result.add_argument("--mo2-mods", type=Path, help="override MO2 mods directory")
    result.add_argument("--mo2-overwrite", type=Path, help="override MO2 overwrite directory")
    result.add_argument("--asset-root", type=Path, action="append", default=[], help="additional Data root, increasing priority")
    result.add_argument("--ini", type=Path, action="append", default=[], help="additional effective INI, increasing priority")
    result.add_argument("--ccc", type=Path, help="effective Starfield.ccc (e.g. My Games override)")
    result.add_argument("--archives", type=Path, help="explicit active archive list, increasing priority, replacing INI/discovery")
    result.add_argument("--mesh-converter", type=Path, required=True, help="MeshConverter.py with its DLL beside it")
    result.add_argument("--output", type=Path, default=ROOT / "build/installed-helmet-fits/mod", help="generated Data-root mod folder")
    result.add_argument("--cache", type=Path, default=ROOT / "build/installed-helmet-fits/cache")
    result.add_argument("--report", type=Path, default=ROOT / "build/installed-helmet-fits/report.json")
    result.add_argument("--exact-only", action="store_true", help="disable geometric matching; preserve the original exact-correspondence policy")
    return result


def main():
    try:
        run(parser().parse_args())
    except (OSError, ValueError, KeyError, IndexError) as error:
        print(f"Helmet fitting failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
