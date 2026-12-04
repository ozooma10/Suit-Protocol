"""Build writable, dense AF key tables and the parent-space reference poses for runtime grips."""
import json
import struct

import numpy as np
from af_motion import ROOT, frame_count, prepare_tracks
from rigid_math import quaternion


def dense_af(path, selected):
    src = path.read_bytes()
    frames, atlas, fill, pre = struct.unpack_from("<4H", src, 44)
    if src[36] != 0 or fill or pre or src[64:64 + atlas] != bytes((0, 87)):
        raise ValueError("Unexpected first-person AF header")
    pos = 64 + atlas
    dst = bytearray(src[:pos])
    layout = {}

    def take(n):
        nonlocal pos
        data = src[pos:pos+n]
        pos += n
        if len(data) != n:
            raise ValueError("Truncated AF")
        return data

    for index in range(87):
        rot, rp, tr, tp, sc, bp = take(6)
        if sc or bp:
            raise ValueError("Unexpected scalar or auxiliary keys")
        keys = take(rot + tr)
        fine_r, prefixes = take(rot * 3), take(rp * 4)
        fine_t = take(tr * 3)
        if tp:
            pos += pos % 2
        wide = take(tp * 8)
        if index in selected:
            if rot != frames or keys[:rot] != bytes(range(frames)):
                raise ValueError("Expected one rotation key per frame")
            prefixes = expand(prefixes, 4)
            rp = frames
            if selected[index] == 26:
                if tr != frames or keys[rot:] != bytes(range(frames)):
                    raise ValueError("Expected dense carrier translations")
                wide, tp = expand(wide, 8), frames
        dst.extend(bytes((rot, rp, tr, tp, sc, bp)) + keys)
        rot_at = len(dst)
        dst.extend(fine_r)
        prefix_at = len(dst)
        dst.extend(prefixes)
        trans_at = len(dst)
        dst.extend(fine_t)
        if tp and len(dst) % 2:
            dst.append(0)
        wide_at = len(dst)
        dst.extend(wide)
        if index in selected:
            layout[selected[index]] = [rot_at, prefix_at, trans_at, wide_at]
    if pos != len(src):
        raise ValueError("Unexpected AF footer")
    return bytes(dst), [layout[i] for i in range(len(selected))]


def expand(data, width):
    blocks = []
    for i in range(0, len(data), width):
        entry = data[i:i+width]
        if width == 4:
            count = 1 + (entry[3] & 63)
            value = entry[:3] + bytes([entry[3] & 192])
        else:
            count = int.from_bytes(entry[6:], "little")
            value = entry[:6] + bytes((1, 0))
        blocks.append(value * count)
    return b"".join(blocks)


def pose(matrix):
    return [*quaternion(matrix).round(8).tolist(), *matrix[:3, 3].round(8).tolist()]


def build_template(api, source, target, source_rig, target_rig, fp, body, output, scratch, first_route_frame):
    library = json.loads((ROOT / "dist/SFSE/Plugins/SuitProtocol/grip-library.json").read_text())
    names = library["output"]
    atlas = {target.index[n]: i for i, n in enumerate(names)}
    binary, offsets = dense_af(fp, atlas)

    def locals_for(skeleton, rig, clip):
        tracks = prepare_tracks(api.decode(clip, rig, scratch / "grip-decode.json")["animationBlocks"])
        parents = [skeleton.bones[skeleton.bones[skeleton.index[n]]["parent"]]["name"] for n in names]
        samples, clavicles = [], []
        for f in range(frame_count(clip)):
            w = skeleton.pose(tracks, f, names=names)
            clavicles.append([pose(w[side + "_Clavicle"]) for side in "LR"])
            samples.append([pose(np.linalg.solve(w[p], w[n])) for n, p in zip(names, parents)])
        return samples, clavicles

    source_frames, _ = locals_for(source, source_rig, body)
    dest_frames, clavicles = locals_for(target, target_rig, fp)
    ref = [[s[:4] for s in row] for row in source_frames]
    meta = dict(firstRouteFrame=first_route_frame, bind=[pose(target.binds[target.index[n]]) for n in names], keys=offsets,
                local=dest_frames, source=ref, clavicles=clavicles)
    # Rig layout has three u64 identifiers before the translation precisions at 48/52.
    meta["low"], meta["high"] = struct.unpack_from("<2f", target_rig.read_bytes(), 48)
    header = json.dumps(meta, separators=(",", ":")).encode()
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(b"SPG1" + struct.pack("<I", len(header)) + header + binary)
