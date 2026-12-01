"""Blender background renderer for build_face_clearance_preview.py output.

Run with --factory-startup -b -P this_file -- <build-directory> [--stills].
Renders exact decoded candidate AFs, never the unquantized requested motion.
The visor is omitted so the face/rim relationship can be inspected.
"""
from pathlib import Path
import json
import sys
import time

import bpy
from mathutils import Matrix, Vector
import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))  # helmet_clearance_geometry
from helmet_clearance_geometry import HeadShell, skin
arguments = sys.argv[sys.argv.index('--') + 1:]
OUT = Path(arguments[0]).resolve()
if not OUT.is_relative_to(ROOT / 'build'):
    raise ValueError('Output must be inside repository build directory')
STILLS = '--stills' in arguments
ANALYZE = '--analyze' in arguments
report = json.loads((OUT / 'report.json').read_text())
mesh_data = dict(np.load(OUT / 'meshes.npz'))
collision = HeadShell(mesh_data)

bpy.ops.object.select_all(action='SELECT')
bpy.ops.object.delete(use_global=False)


def mesh_object(name, vertices, faces, color):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(vertices.tolist(), [], faces.tolist())
    mesh.update()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    obj.color = color
    for polygon in mesh.polygons:
        polygon.use_smooth = True
    return obj


shell_vertices = mesh_data['vertices0']
shell_faces = mesh_data['faces0'].reshape(-1, 3)
# A sagittal cut through the seated helmet: retain the far half in side views.
reference = np.load(OUT / 'lin.npz')
head_index = list(reference['names']).index('C_Head')
fit = np.linalg.inv(reference['current'][-1, head_index]) @ reference['currentHelmet'][-1]
rest_head = reference['rest'][head_index]
rest_shell = shell_vertices @ (rest_head @ fit)[:3, :3].T + (rest_head @ fit)[:3, 3]
signed = rest_shell[:, 0] - rest_head[0, 3]
cut_vertices, cut_faces = [], []
for tri in shell_faces:
    polygon = []
    for i in range(3):
        a, b = int(tri[i]), int(tri[(i + 1) % 3])
        if signed[a] >= 0:
            polygon.append(shell_vertices[a])
        if (signed[a] >= 0) != (signed[b] >= 0):
            u = signed[a] / (signed[a] - signed[b])
            polygon.append(shell_vertices[a] + u * (shell_vertices[b] - shell_vertices[a]))
    base = len(cut_vertices)
    cut_vertices.extend(polygon)
    cut_faces.extend((base, base + j, base + j + 1) for j in range(1, len(polygon) - 1))
head_local = mesh_data['headVertices']
all_head_faces = mesh_data['headFaces']
# Crop only the lower neck to keep the four views from overlapping.
head_faces = all_head_faces[np.all(head_local[all_head_faces, 0] > -.15, axis=1)]
# Map the complete-head query triangles to the cropped display mesh.
render_face_indices = np.flatnonzero(np.all(head_local[all_head_faces, 0] > -.15, axis=1))
render_lookup = {int(source): i for i, source in enumerate(render_face_indices)}
query_to_render = np.array([render_lookup[int(i)] for i in collision.selected])
materials_by_name = {}
for name, color in [('Skin', (.69, .44, .29, 1)), ('Surface intersection', (.95, .08, .045, 1)),
                    ('Seated-fit intersection', (.96, .63, .12, 1)), ('Shell', (.77, .83, .86, 1)), ('Eye', (.18, .22, .24, 1))]:
    material = bpy.data.materials.new(name)
    material.diffuse_color = color
    materials_by_name[name] = material
panels = {}
for variant in ('current', 'candidate'):
    for view in ('front', 'side'):
        objects = {}
        for label in ('head', 'leftEye', 'rightEye'):
            obj = mesh_object(variant + ' ' + view + ' ' + label, mesh_data[label + 'Vertices'],
                              head_faces if label == 'head' else mesh_data[label + 'Faces'], (1, 1, 1, 1))
            for mat in (('Skin', 'Surface intersection', 'Seated-fit intersection') if label == 'head' else ('Eye',)):
                obj.data.materials.append(materials_by_name[mat])
            objects[label] = obj
        obj = mesh_object(variant + ' ' + view + ' shell', shell_vertices if view == 'front' else np.array(cut_vertices),
                          shell_faces if view == 'front' else np.array(cut_faces), (1, 1, 1, 1))
        obj.data.materials.append(materials_by_name['Shell'])
        objects['shell'] = obj
        panels[variant, view] = objects

scene = bpy.context.scene
scene.render.engine = 'BLENDER_WORKBENCH'
scene.render.resolution_x = 1280
scene.render.resolution_y = 1080
scene.render.resolution_percentage = 100
scene.render.image_settings.file_format = 'PNG'
scene.render.film_transparent = False
shading = scene.display.shading
shading.light = 'STUDIO'
shading.studiolight_rotate_z = .4
shading.color_type = 'MATERIAL'
shading.show_shadows = False
shading.show_cavity = False
shading.cavity_type = 'BOTH'
shading.curvature_ridge_factor = 1.1
shading.curvature_valley_factor = 1.
shading.background_type = 'WORLD'
scene.world.color = (.025, .035, .048)
shading.show_specular_highlight = True
shading.show_object_outline = False
scene.display.render_aa = 'FXAA'
scene.view_settings.view_transform = 'Standard'
scene.view_settings.look = 'None'
bpy.ops.object.camera_add()
camera = bpy.context.object
scene.camera = camera
camera.data.type = 'ORTHO'
panel_width = 1.0 if report.get('path') else .84
camera.data.ortho_scale = panel_width * 2
camera.location = (0, 5, 0)
camera.rotation_euler = (Vector((0, 0, 0)) - camera.location).to_track_quat('-Z', 'Y').to_euler()


measurements = []
for clip in report['clips']:
    key = clip['key']
    data = np.load(OUT / (key + '.npz'))
    names = {str(n): i for i, n in enumerate(data['names'])}
    centre = data['current'][:, names['C_Head'], :3, 3].mean(0) + [0, .01, .10 if report.get('path') else .075]
    if STILLS:
        equivalent = [49, 58, 64, 68, 71]
        wanted = [134 - f if key == 'removal' else f + (2 if key == 'heller' else 0) for f in equivalent]
        sample_indices = sorted(set(int(np.argmin(abs(data['frames'] - f))) for f in wanted))
    else:
        sample_indices = range(len(data['frames']))
    for sample_index in sample_indices:
        sample_started = time.perf_counter()
        for variant in ('current', 'candidate'):
            worlds = data[variant][sample_index]
            helmet = data[variant + 'Helmet'][sample_index]
            skinned = {label: skin(mesh_data, worlds, names, label) for label in ('head', 'leftEye', 'rightEye')}
            head_points = skinned['head']
            hits = collision.intersections(head_points, helmet)
            seated = collision.intersections(head_points, worlds[names['C_Head']] @ fit)
            extra = np.setdiff1d(hits, seated)
            inherited = np.intersect1d(hits, seated)
            measurements.append(dict(clip=key, variant=variant, frame=float(data['frames'][sample_index]),
                                     total=collision.summary(hits), additional=collision.summary(extra),
                                     seatedFit=collision.summary(seated)))
            materials = np.zeros(len(head_faces), dtype=np.int32)
            materials[query_to_render[extra]] = 1
            materials[query_to_render[inherited]] = 2
            for view in ('front', 'side'):
                transform = np.eye(4)
                if view == 'side':
                    transform[:3, :3] = [[0, 1, 0], [-1, 0, 0], [0, 0, 1]]
                offset = np.array([panel_width / 2 if view == 'front' else -panel_width / 2, 0,
                                   panel_width * 540 / 1280 * (1 if variant == 'current' else -1)])
                transform[:3, 3] = offset - transform[:3, :3] @ centre
                objects = panels[variant, view]
                for label, points in skinned.items():
                    obj = objects[label]
                    obj.data.vertices.foreach_set('co', points.astype(np.float32).ravel())
                    obj.matrix_world = Matrix(transform.tolist())
                    if label == 'head':
                        obj.data.polygons.foreach_set('material_index', materials)
                    obj.data.update()
                objects['shell'].matrix_world = Matrix((transform @ helmet).tolist())
        if not ANALYZE:
            bpy.context.view_layer.update()
            destination = OUT / 'mosaic' / key
            destination.mkdir(parents=True, exist_ok=True)
            scene.render.filepath = str(destination / f'{sample_index:04d}.png')
            render_started = time.perf_counter()
            bpy.ops.render.render(write_still=True)
            if sample_index % 10 == 0:
                print('TIMING', key, sample_index, 'pose', round(render_started - sample_started, 3),
                      'render', round(time.perf_counter() - render_started, 3), flush=True)
        if sample_index % 20 == 0 or STILLS:
            print('PROGRESS', key, float(data['frames'][sample_index]), flush=True)
    print('FINISHED', key, flush=True)
if measurements:
    suffix = 'sampled' if STILLS else 'all'
    (OUT / ('head-overlaps-' + suffix + '.json')).write_text(json.dumps(measurements, indent=2) + '\n')
