"""Lossless channel replacements for the short, packed AFs used by the grip bake."""

from dataclasses import dataclass
import struct


@dataclass
class BoneBlock:
    counts: list
    frames: list
    payloads: list

    def replace_pose(self, other, translate):
        # The first two counts/payloads describe rotation, the next two translation.
        stop = 4 if translate else 2
        self.counts[:stop] = other.counts[:stop]
        self.payloads[:stop] = other.payloads[:stop]
        self.frames[:stop // 2] = other.frames[:stop // 2]


@dataclass
class ShortClip:
    frame_count: int
    header: bytes
    bones: list
    tail: bytes

    @classmethod
    def read(cls, source):
        frames, runs, fill, preamble = struct.unpack_from("<4H", source, 44)
        if source[36] & 6 or frames > 255 or fill or preamble:
            raise ValueError("Expected a short AF with plain packed bone blocks")
        header = source[:64 + runs]
        offset = len(header)

        def take(size, aligned=False):
            nonlocal offset
            if size and aligned:
                offset += offset % 2
            chunk = source[offset:offset + size]
            if len(chunk) != size:
                raise ValueError("Truncated packed AF channel")
            offset += size
            return chunk

        def read_bone():
            counts = list(take(6))
            rot, rot_values, pos, pos_values, scale, priority = counts
            keys = [take(n) for n in (rot, pos, scale, priority)]
            payloads = [take(rot * 3), take(rot_values * 4), take(pos * 3),
                        take(pos_values * 8, True), take(scale * 2, True), take(priority)]
            return BoneBlock(counts, keys, payloads)

        bones = []
        for i, count in enumerate(header[64:]):
            bones.extend(read_bone() if i % 2 else None for _ in range(count))
        clip = cls(frames, header, bones, source[offset:])
        if len(clip.tail) >= 8 or clip.pack() != source:
            raise ValueError("AF layout failed lossless round trip")
        return clip

    def pack(self):
        result = bytearray(self.header)
        for bone in self.bones:
            if bone is None:
                continue
            result.extend(bone.counts)
            for keys in bone.frames:
                result.extend(keys)
            for index, payload in enumerate(bone.payloads):
                if index in (3, 4) and payload and len(result) % 2:
                    result.append(0)
                result.extend(payload)
        return bytes(result) + self.tail
