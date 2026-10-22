"""Rigid WXYZ quaternion math shared by motion and helmet-fit authoring."""

import numpy as np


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


def rotation_from_quaternion(q, normalize=True):
    q = np.asarray(q, dtype=float)
    w, x, y, z = q / np.linalg.norm(q) if normalize else q
    return np.array([
        [1-2*(y*y+z*z), 2*(x*y-w*z), 2*(x*z+w*y)],
        [2*(x*y+w*z), 1-2*(x*x+z*z), 2*(y*z-w*x)],
        [2*(x*z-w*y), 2*(y*z+w*x), 1-2*(x*x+y*y)],
    ])


def transform(q, t):
    # AF bind quaternions are already decoded. Match af_retarget.qrot exactly,
    # including its treatment of quantized, nearly-unit input.
    return rigid(rotation_from_quaternion(q, normalize=False), t)


def rotation_error(matrix):
    return float(np.degrees(2 * np.arccos(np.clip(abs(quaternion(matrix)[0]), 0, 1))))


def smoothstep(x):
    x = float(np.clip(x, 0, 1))
    return x * x * (3 - 2 * x)
