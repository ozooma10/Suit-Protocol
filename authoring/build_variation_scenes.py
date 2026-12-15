"""Regenerate Heller, Constellation, Tucked and left-hand routes from the base scenes."""
import argparse
import copy
import json
from pathlib import Path
from scene_routes import read_route, write_routes

ROOT = Path(__file__).resolve().parents[1]
PATH = ROOT / 'dist/OSF/SuitProtocol/suitprotocol.osf.json'
PREFIX = 'suitprotocol.route.helmet.'
FILES = 'OSF/SuitProtocol/Animations/'
BASE_IDS = ['stowed_to_head','held_to_head','head_to_stowed','head_to_held','abort_to_stowed','hold']
# Align the recording's main contact transient with the fitted seated pose.
# Decoded 10 ms RMS peaks: Lin 1.87 s (~56 frames), Heller 1.16 s (~35).
# The original quest markers left Lin's peak about 0.4 s after seating.
EQUIP_SOUNDS = {
    'lin': (56, 'event:QSTMQ10108LinPutOnHelmetOneshot'),
    'heller': (35, 'event:QSTMQ10106HellerPutOnHelmetOneshot'),
}
# The foley file includes the full removal timeline, including leading silence.
# Start with the animation so its contact/release peaks remain at F55/F63.
REMOVAL_SOUND = (0, 'Sound/OSF/SuitProtocol/helmet_unequip_foley.wav')
# Hip handling foley (belt carabiner / tucked pickup & stow) is driven by F0 cues
# in StarfieldRuntime so only the player plays close-mic hip foley, avoiding
# companion double-unclip/clip echoes through Wwise external-source projection.
HANDLING_AUDIO_CUES = {
    'helmet_stow_to_held.af': 'suitprotocol.audio.unstow',
    'helmet_held_to_stow.af': 'suitprotocol.audio.stow',
    'helmet_stowed_to_head.af': 'suitprotocol.audio.unstow',
    'helmet_stowed_to_head_heller.af': 'suitprotocol.audio.unstow',
}
TUCKED_CLIPS = {
    'helmet_stow_to_held.af': (
        FILES + 'helmet_stow_to_held_tucked.af',
        'suitprotocol.audio.unstow_tucked',
    ),
    'helmet_held_to_stow.af': (
        FILES + 'helmet_held_to_stow_tucked.af',
        'suitprotocol.audio.stow_tucked',
    ),
    'helmet_stowed_to_head.af': (
        FILES + 'helmet_stowed_to_head_tucked.af',
        'suitprotocol.audio.unstow_tucked',
    ),
    'helmet_stowed_to_head_heller.af': (
        FILES + 'helmet_stowed_to_head_heller_tucked.af',
        'suitprotocol.audio.unstow_tucked',
    ),
}
CONTINUOUS_EQUIP_CLIPS = frozenset({
    'helmet_stowed_to_head.af',
    'helmet_stowed_to_head_heller.af',
    'helmet_stowed_to_head_tucked.af',
    'helmet_stowed_to_head_heller_tucked.af',
})
CONTINUOUS_PREFIX_CUES = frozenset({
    'suitprotocol.helmet.apply_appearance',
    'suitprotocol.stow.suspend',
})
CONTINUOUS_TAIL_CUES = frozenset({
    'suitprotocol.hair.fade_out',
    'suitprotocol.helmet.show_head',
    'suitprotocol.transition.commit',
    'suitprotocol.seat.settled',
})
# Frame-offset deltas matching build_continuous_equip.py SPECS:
# Belt Lin offset=+17 (seat F88), Belt Heller offset=+9 (seat F82) -> tail delta -6.
# Belt -> Tucked shifts outSplice F42 -> F37 -> tail delta -5 for both Lin & Heller.
CONTINUOUS_HELLER_TAIL_DELTA = -6
CONTINUOUS_TUCKED_TAIL_DELTA = -5
ALL_HANDLING_AUDIO_CUES = frozenset({
    *HANDLING_AUDIO_CUES.values(),
    *(cue for _, cue in TUCKED_CLIPS.values()),
})


def event_sort_key(event):
    if event.get('at') == 'enter':
        return (0, 0)
    return (1, event.get('atFrame', 0))


def set_handling_audio_cue(stage, cue_id, *, preserve_sound=False):
    if not preserve_sound:
        stage.pop('sound', None)
    cues = [cue for cue in stage.get('cue', []) if cue.get('id') not in ALL_HANDLING_AUDIO_CUES]
    cues.append({'atFrame': 0, 'id': cue_id})
    cues.sort(key=event_sort_key)
    stage['cue'] = cues


def equip_sound(stage, family):
    peak_offset, spec = EQUIP_SOUNDS[family]
    seat_cues = [event for event in stage['cue']
                 if event['id'] == 'suitprotocol.helmet.show_head']
    if len(seat_cues) != 1:
        raise ValueError('Equip stage must have exactly one show_head cue')
    frame = seat_cues[0]['atFrame'] - peak_offset
    if frame < 0:
        raise ValueError(f'Seal audio frame underflow ({frame}) for {family}')
    audio_cues = [event for event in stage['cue']
                  if event['id'] == 'suitprotocol.audio.seal']
    if len(audio_cues) != 1:
        raise ValueError('Equip stage must have exactly one seal audio cue')
    audio_cues[0]['atFrame'] = frame
    stage['cue'].sort(key=event_sort_key)
    stage['sound'] = [{'atFrame':frame, 'spec':spec,
                       'role':'player', 'emitter':'role'}]


def build(document):
    base = {name: read_route(document, PREFIX + name) for name in BASE_IDS}
    if set(base) != set(BASE_IDS):
        raise ValueError('Expected the five accepted base scenes')
    for route in base.values():
        for stage in route['stages']:
            filename = stage['clips'][0]['file'].rsplit('/', 1)[-1]
            if filename in HANDLING_AUDIO_CUES:
                set_handling_audio_cue(
                    stage,
                    HANDLING_AUDIO_CUES[filename],
                    preserve_sound=filename in CONTINUOUS_EQUIP_CLIPS,
                )
    for name in ('stowed_to_head', 'held_to_head'):
        equip_sound(base[name]['stages'][-1], 'lin')
    for name in ('head_to_stowed', 'head_to_held'):
        stage = base[name]['stages'][0]
        frame, spec = REMOVAL_SOUND
        cues = [cue for cue in stage['cue'] if cue['id'] == 'suitprotocol.audio.unseal']
        if len(cues) != 1:
            raise ValueError('Removal must have exactly one unseal audio cue')
        cues[0]['atFrame'] = frame
        stage['cue'].sort(key=event_sort_key)
        stage['sound'] = [{'atFrame':frame, 'spec':spec, 'role':'player', 'emitter':'role'}]
    carry_stage = base['hold']['stages'][1]
    carry_stage['loops'] = 0
    carry_stage['advanceEdge'] = {
        'id': 'stow',
        'label': 'Stow helmet',
        'when': 'advance',
        'default': True,
    }
    scenes = [copy.deepcopy(base[n]) for n in BASE_IDS]

    def heller(scene):
        scene = copy.deepcopy(scene)
        scene['id'] += '.heller'
        scene['name'] += ' - Heller'
        stage = scene['stages'][-1]
        filename = stage['clips'][0]['file'].rsplit('/', 1)[-1]
        if filename == 'helmet_held_to_head.af':
            stage['clips'][0]['file'] = FILES + 'helmet_held_to_head_heller.af'
            for lane in ('action', 'cue'):
                for event in stage.get(lane, []):
                    # Heller seats two frames later in the fitted, padded crop.
                    if event.get('id') != 'suitprotocol.audio.seal' and event.get('atFrame', 0) > 0:
                        event['atFrame'] += 2
        elif filename == 'helmet_stowed_to_head.af':
            stage['clips'][0]['file'] = FILES + 'helmet_stowed_to_head_heller.af'
            for action in stage.get('action', []):
                if action.get('type') == 'osf.prop.destroy':
                    action['atFrame'] += CONTINUOUS_HELLER_TAIL_DELTA
            for cue in stage.get('cue', []):
                if cue.get('id') in CONTINUOUS_TAIL_CUES:
                    cue['atFrame'] += CONTINUOUS_HELLER_TAIL_DELTA
        else:
            raise ValueError(f'Unexpected equip clip for Heller variant: {filename}')
        # Keep Heller's recording aligned to its own seated handoff.
        equip_sound(stage, 'heller')
        return scene

    heller_stowed = heller(base['stowed_to_head'])
    scenes += [heller_stowed, heller(base['held_to_head'])]
    for name in ('head_to_stowed', 'head_to_held'):
        scene = copy.deepcopy(base[name])
        scene['id'] += '.constellation'
        scene['name'] += ' - Constellation grip'
        contact = scene['stages'][0]['clips'][0]
        if contact['file'] != FILES + 'helmet_head_to_held.af':
            raise ValueError('Removal contact must be the first clip')
        # Retain the published scene IDs. All removals sample the same clip.
        scenes.append(scene)

    def tucked(scene):
        scene = copy.deepcopy(scene)
        scene['id'] += '.tucked'
        scene['name'] += ' - Tucked'
        for stage in scene['stages']:
            clip = stage['clips'][0]
            filename = clip['file'].rsplit('/', 1)[-1]
            if filename not in TUCKED_CLIPS:
                continue
            new_clip, new_cue = TUCKED_CLIPS[filename]
            clip['file'] = new_clip
            if filename in CONTINUOUS_EQUIP_CLIPS:
                clip['mask'] = 'upperBody'
                for action in stage.get('action', []):
                    if action.get('type') == 'osf.prop.attach':
                        action['atFrame'] = 15
                    elif action.get('type') == 'osf.prop.destroy':
                        action['atFrame'] += CONTINUOUS_TUCKED_TAIL_DELTA
                updated_cues = []
                for cue in stage.get('cue', []):
                    cid = cue.get('id')
                    if cid in ('suitprotocol.tether.unclip', *ALL_HANDLING_AUDIO_CUES):
                        continue
                    if cid in CONTINUOUS_PREFIX_CUES:
                        updated_cues.append({**cue, 'atFrame': 15})
                    elif cid in CONTINUOUS_TAIL_CUES:
                        updated_cues.append({**cue, 'atFrame': cue['atFrame'] + CONTINUOUS_TUCKED_TAIL_DELTA})
                    else:
                        updated_cues.append(cue)
                stage['cue'] = updated_cues
                set_handling_audio_cue(stage, new_cue, preserve_sound=True)
                family = 'heller' if 'heller' in filename else 'lin'
                equip_sound(stage, family)
                continue
            clip['mask'] = 'rightArm'
            if filename == 'helmet_stow_to_held.af':
                for action in stage.get('action', []):
                    if action.get('type') == 'osf.prop.attach':
                        action['atFrame'] = 15
                stage['cue'] = [
                    {**cue, 'atFrame': 15}
                    for cue in stage.get('cue', [])
                    if cue.get('id') not in ('suitprotocol.tether.unclip', *ALL_HANDLING_AUDIO_CUES)
                ]
            elif filename == 'helmet_held_to_stow.af':
                for action in stage.get('action', []):
                    if action.get('type') == 'osf.prop.destroy':
                        action['atFrame'] = 17
                for cue in stage.get('cue', []):
                    if cue.get('id') == 'suitprotocol.stow.handoff':
                        cue['atFrame'] = 16
            set_handling_audio_cue(stage, new_cue)
        return scene

    for source in (
        base['stowed_to_head'],
        base['head_to_stowed'],
        base['head_to_held'],
        base['abort_to_stowed'],
        base['hold'],
        heller_stowed,
    ):
        scenes.append(tucked(source))

    result = write_routes(document, scenes)
    # The native pose callback mirrors each fitted sample before masking.
    # Keep the same prop ID so OSF can reattach it across camera changes.
    for original in list(result['nodes']):
        if '.tucked' in original['id']:
            continue
        node = copy.deepcopy(original)
        node['id'] += '.left'
        node['name'] += ' - Left'
        for edge in node.get('edges', []):
            if edge['to'] != '$end':
                edge['to'] += '.left'
        for stage in node['stages']:
            for clip in stage['clips']:
                if clip['mask'] == 'rightArm':
                    clip['mask'] = 'leftArm'
        for action in node.get('action', []):
            if action['type'] == 'osf.prop.attach':
                action['attachmentNode'] = 'L_AnimObject1'
        result['nodes'].append(node)
    result['nodes'].extend(copy.deepcopy(node) for node in document['nodes']
                           if not node['id'].startswith(PREFIX))
    return result


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check',action='store_true')
    args=parser.parse_args()
    original=json.loads(PATH.read_text(encoding='utf-8'))
    result=build(original)
    if args.check:
        if original != result:
            raise SystemExit('Variation scenes differ; regenerate with build_variation_scenes.py')
    else:
        PATH.write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print(f'{len(result["nodes"])} helmet nodes verified' if args.check else f'Wrote {len(result["nodes"])} helmet nodes')


if __name__=='__main__':
    main()
