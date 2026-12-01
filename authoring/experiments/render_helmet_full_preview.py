"""Render decoded AF comparisons with the full helmet, tinted visor and hands.

Blender --factory-startup -b --python-exit-code 1 -P this_file -- <build-dir>
Use --stills for selected frames, or --analyze for geometry measurements only.
Private game geometry stays in ignored build output.
"""
from pathlib import Path
import json
import sys

import bpy
import numpy as np
from mathutils import Matrix, Vector

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))  # helmet_clearance_geometry
from helmet_clearance_geometry import HeadShell, skin

argv = sys.argv[sys.argv.index('--') + 1:]
OUT = Path(argv[0]).resolve()
if not OUT.is_relative_to(ROOT / 'build'):
    raise ValueError('Output must stay in repository build directory')
STILLS, ANALYZE = '--stills' in argv, '--analyze' in argv
report = json.loads((OUT / 'report.json').read_text())
meshes = dict(np.load(OUT / 'meshes.npz'))
shell_query, visor_query = HeadShell(meshes), HeadShell(meshes, 'visor')
reference = dict(np.load(OUT / 'lin.npz'))
names = {str(n): i for i, n in enumerate(reference['names'])}
fit = np.linalg.inv(reference['current'][-1, names['C_Head']]) @ reference['currentHelmet'][-1]
rest = reference['rest']
cloth_fallbacks = {f'{side}_{bone}': f'{side}_{parent}' for side in ('L', 'R')
                   for bone, parent in [('Deltoid', 'Biceps'), ('Elbow', 'Forearm')]}

bpy.ops.object.select_all(action='SELECT')
bpy.ops.object.delete(use_global=False)


def material(name, color, roughness=.45, metallic=0., alpha=1.):
    m = bpy.data.materials.new(name)
    m.diffuse_color = (*color, alpha)
    m.use_nodes = True
    shader = m.node_tree.nodes.get('Principled BSDF')
    shader.inputs['Base Color'].default_value = (*color, 1)
    shader.inputs['Roughness'].default_value = roughness
    shader.inputs['Metallic'].default_value = metallic
    shader.inputs['Alpha'].default_value = alpha
    if alpha < 1:
        m.surface_render_method = 'BLENDED'
        m.use_backface_culling = True
    return m


materials = {
    'head': material('Skin', (.48, .29, .17), .58),
    'eye': material('Eyes', (.16, .19, .18), .3),
    'shell': material('Helmet shell', (.65, .72, .76), .3, .2),
    'visor': material('Lightly tinted visor', (.17, .38, .45), .2, .2, .22),
    'suit': material('Suit and gloves', (.36, .43, .47), .7),
}


def make_mesh(name, vertices, faces, mat, parent):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(vertices.tolist(), [], faces.reshape(-1, 3).tolist())
    mesh.update()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    obj.data.materials.append(mat)
    obj.parent = parent
    for polygon in mesh.polygons:
        polygon.use_smooth = True
    return obj


def make_panel(variant, view):
    root = bpy.data.objects.new(variant + ' ' + view, None)
    bpy.context.collection.objects.link(root)
    objects = {}
    for label in ('head', 'leftEye', 'rightEye', 'sleeves'):
        faces = meshes[label + 'Faces']
        if label == 'head':
            faces = faces[np.all(meshes['headVertices'][faces, 0] > -.15, axis=1)]
        elif label == 'sleeves':
            # Show gloves/cuffs only. Cropping the lower forearms keeps the
            # grip readable without implying offline cloth helper poses are final.
            bones = meshes[label + 'Bones']
            hand = np.array([any(part in str(b) for part in ('Wrist', 'Thumb', 'Cup', 'Index', 'Middle', 'Ring', 'Pinky')) for b in bones])
            influence = np.sum(meshes[label + 'Weights'] * hand[meshes[label + 'Indices']], axis=1)
            faces = faces[np.all(influence[faces] > .8, axis=1)]
        mat = materials['head' if label == 'head' else 'suit' if label in ('sleeves', 'torso') else 'eye']
        objects[label] = make_mesh(label, meshes[label + 'Vertices'], faces,
                                   mat, root)
    for i, label in enumerate(('shell', 'visor')):
        objects[label] = make_mesh(label, meshes[f'vertices{i}'], meshes[f'faces{i}'], materials[label], root)
    return dict(root=root, objects=objects)


panels = {} if ANALYZE else {(v, view): make_panel(v, view)
                            for v in ('current', 'candidate') for view in ('front', 'side')}
scene = bpy.context.scene
scene.render.engine = 'BLENDER_EEVEE'
scene.eevee.taa_render_samples = 32
scene.eevee.use_shadows = False
scene.render.resolution_x, scene.render.resolution_y = 1280, 1080
scene.render.resolution_percentage = 100
scene.render.image_settings.file_format = 'PNG'
scene.render.film_transparent = False
scene.world.use_nodes = True
scene.world.node_tree.nodes['Background'].inputs[0].default_value = (.10, .14, .19, 1)
scene.world.node_tree.nodes['Background'].inputs[1].default_value = .45
scene.view_settings.view_transform = 'AgX'
scene.view_settings.look = 'AgX - Medium High Contrast'
for label, pos, energy, size in [('Key', (1.5, 3, 2.5), 90, 5), ('Fill', (-2, 2, .5), 65, 4),
                                  ('Rim', (0, -2, 2), 80, 3)]:
    bpy.ops.object.light_add(type='AREA', location=pos)
    light = bpy.context.object
    light.name = label
    light.data.energy, light.data.shape, light.data.size = energy, 'DISK', size
    light.rotation_euler = (Vector((0, 0, 0)) - light.location).to_track_quat('-Z', 'Y').to_euler()
bpy.ops.object.camera_add(location=(0, 5, 0))
camera = bpy.context.object
scene.camera = camera
camera.data.type = 'ORTHO'
WIDTH = 1.08
camera.data.ortho_scale = 2 * WIDTH
camera.rotation_euler = (Vector((0, 0, 0)) - camera.location).to_track_quat('-Z', 'Y').to_euler()


def pose_panel(panel, worlds, helmet, skinned, transform):
    panel['root'].matrix_world = Matrix(transform.tolist())
    for label, points in skinned.items():
        obj = panel['objects'][label]
        obj.data.vertices.foreach_set('co', points.astype(np.float32).ravel())
        obj.data.update()
    for label in ('shell', 'visor'):
        panel['objects'][label].matrix_basis = Matrix(helmet.tolist())


measurements = []
for clip in report['clips']:
    key = clip['key']
    if '--clip' in argv and key != argv[argv.index('--clip') + 1]:
        continue
    d = dict(np.load(OUT / (key + '.npz')))
    centre = d['current'][:, names['C_Head'], :3, 3].mean(0) + [0, .015, .05]
    indices = range(len(d['frames']))
    if STILLS:
        wanted = [35, 48, 58, 65, 70, 75] if key != 'removal' else [60, 64, 69, 76, 86, 99]
        indices = sorted(set(int(np.argmin(abs(d['frames'] - f))) for f in wanted))
    if '--frame' in argv:
        indices = [int(np.argmin(abs(d['frames'] - float(argv[argv.index('--frame') + 1]))))]
    for i in indices:
        for variant in ('current', 'candidate'):
            worlds, helmet = d[variant][i], d[variant + 'Helmet'][i]
            skinned = {label: skin(meshes, worlds, names, label, rest, cloth_fallbacks)
                       for label in ('head', 'leftEye', 'rightEye', 'sleeves')}
            hits = shell_query.intersections(skinned['head'], helmet)
            seated = shell_query.intersections(skinned['head'], worlds[names['C_Head']] @ fit)
            visor = visor_query.intersections(skinned['head'], helmet)
            measurements.append(dict(clip=key, variant=variant, frame=float(d['frames'][i]),
                                     shell=shell_query.summary(hits),
                                     additionalShell=shell_query.summary(np.setdiff1d(hits, seated)),
                                     visor=visor_query.summary(visor),
                                     helmetUpDot=float(helmet[2, 2])))
            if not ANALYZE:
                for view in ('front', 'side'):
                    transform = np.eye(4)
                    if view == 'side':
                        transform[:3, :3] = [[0, 1, 0], [-1, 0, 0], [0, 0, 1]]
                    offset = np.array([WIDTH / 2 if view == 'front' else -WIDTH / 2, 0,
                                       WIDTH * 540 / 1280 * (1 if variant == 'current' else -1)])
                    transform[:3, 3] = offset - transform[:3, :3] @ centre
                    pose_panel(panels[variant, view], worlds, helmet, skinned, transform)
        if not ANALYZE:
            bpy.context.view_layer.update()
            dest = OUT / 'mosaic' / key
            dest.mkdir(parents=True, exist_ok=True)
            scene.render.filepath = str(dest / f'{i:04d}.png')
            bpy.ops.render.render(write_still=True)
        if i % 20 == 0 or STILLS:
            print('PROGRESS', key, float(d['frames'][i]), flush=True)
    print('FINISHED', key, flush=True)
suffix = 'sampled' if STILLS else 'all'
(OUT / ('full-helmet-overlaps-' + suffix + '.json')).write_text(json.dumps(measurements, indent=2) + '\n')
if not STILLS:
    bad = [m for m in measurements if m['variant'] == 'candidate' and m['visor']['triangles']]
    if bad:
        raise ValueError(f'Candidate intersects visor in {len(bad)} sampled poses; inspect before preview acceptance')
