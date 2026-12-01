"""Blender BVH surface-intersection helpers for private helmet motion studies.

The queried region includes the complete head above the lower jaw, including
temples, ears, crown and rear scalp. It excludes neck/clothing. This is sampled
surface intersection, not continuous swept-volume or minimum-distance proof.
"""
from mathutils.bvhtree import BVHTree
import numpy as np


def skin(meshes, worlds, names, label='head', rest=None, fallback_bones=None):
    vertices = meshes[label + 'Vertices']
    if label in ('leftEye', 'rightEye'):
        matrix = worlds[names['C_Head']] @ meshes['headBind'][0]
        return vertices @ matrix[:3, :3].T + matrix[:3, 3]
    result = np.zeros_like(vertices, dtype=float)
    model_rest = None
    if fallback_bones:
        for bone, bind in zip(meshes[label + 'Bones'], meshes[label + 'Bind']):
            if str(bone) in names:
                model_rest = rest[names[str(bone)]] @ bind
                break
    for i, (bone, bind) in enumerate(zip(meshes[label + 'Bones'], meshes[label + 'Bind'])):
        bone = str(bone)
        if bone in names:
            matrix = worlds[names[bone]] @ bind
        else:
            # Cloth-only auxiliary bones absent from the AF rig follow an
            # explicitly supplied parent; head/hand bones never use this path.
            parent = (fallback_bones or {})[bone]
            matrix = worlds[names[parent]] @ np.linalg.inv(rest[names[parent]]) @ model_rest
        influence = np.sum(np.where(meshes[label + 'Indices'] == i, meshes[label + 'Weights'], 0), axis=1)
        result += (vertices @ matrix[:3, :3].T + matrix[:3, 3]) * influence[:, None]
    return result


class HeadShell:
    def __init__(self, meshes, component='shell'):
        if component not in ('shell', 'visor', 'all'):
            raise ValueError('Expected shell, visor, or all')
        parts = [0, 1] if component == 'all' else [1 if component == 'visor' else 0]
        vertices, faces, count = [], [], 0
        for part in parts:
            v = meshes[f'vertices{part}'].astype(float)
            vertices.append(v)
            faces.append(meshes[f'faces{part}'].reshape(-1, 3) + count)
            count += len(v)
        self.vertices = np.concatenate(vertices)
        self.faces = np.concatenate(faces)
        self.tree = BVHTree.FromPolygons(self.vertices.tolist(), self.faces.tolist(), all_triangles=True)
        self.head_local = meshes['headVertices']
        self.all_faces = meshes['headFaces']
        self.selected = np.flatnonzero(np.all(self.head_local[self.all_faces, 0] > -.065, axis=1))
        self.head_faces = self.all_faces[self.selected]
        triangles = self.head_local[self.head_faces]
        self.area = .5 * np.linalg.norm(np.cross(triangles[:, 1] - triangles[:, 0], triangles[:, 2] - triangles[:, 0]), axis=1)
        self.centres = triangles.mean(1)

    def intersections(self, head_world, helmet):
        inverse = np.linalg.inv(helmet)
        points = head_world @ inverse[:3, :3].T + inverse[:3, 3]
        tree = BVHTree.FromPolygons(points.tolist(), self.head_faces.tolist(), all_triangles=True)
        pairs = np.asarray(tree.overlap(self.tree), dtype=int)
        if not len(pairs):
            return np.empty(0, dtype=int)
        ta = points[self.head_faces[pairs[:, 0]]]
        tb = self.vertices[self.faces[pairs[:, 1]]]
        hit = np.zeros(len(pairs), dtype=bool)
        for edges, triangles in ((ta, tb), (tb, ta)):
            e1, e2 = triangles[:, 1] - triangles[:, 0], triangles[:, 2] - triangles[:, 0]
            for i in range(3):
                origin = edges[:, i]
                direction = edges[:, (i + 1) % 3] - origin
                p = np.cross(direction, e2)
                determinant = np.einsum('ij,ij->i', e1, p)
                valid = abs(determinant) > 1e-14
                inv = np.divide(1., determinant, out=np.zeros_like(determinant), where=valid)
                tvec = origin - triangles[:, 0]
                u = np.einsum('ij,ij->i', tvec, p) * inv
                q = np.cross(tvec, e1)
                v = np.einsum('ij,ij->i', direction, q) * inv
                t = np.einsum('ij,ij->i', e2, q) * inv
                hit |= valid & (u >= 0) & (v >= 0) & (u + v <= 1) & (t >= 0) & (t <= 1)
        return np.unique(pairs[hit, 0])

    def summary(self, indices):
        c = self.centres[indices]
        return dict(triangles=len(indices), surfaceAreaMm2=float(self.area[indices].sum() * 1e6),
                    front=int(np.sum(c[:, 1] > .025)), back=int(np.sum(c[:, 1] <= 0)),
                    temples=int(np.sum((abs(c[:, 2]) > .055) & (c[:, 0] > -.01) & (c[:, 0] < .1))),
                    crown=int(np.sum(c[:, 0] > .1)))
