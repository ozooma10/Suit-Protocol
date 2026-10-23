"""Regenerate the two Heller equip scenes from the five accepted base scenes."""
import argparse
import copy
import json
from pathlib import Path
from scene_routes import read_route, write_routes

ROOT = Path(__file__).resolve().parents[1]
PATH = ROOT / 'dist/OSF/SuitProtocol/suitprotocol.osf.json'
PREFIX = 'suitprotocol.route.helmet.'
FILES = 'OSF/SuitProtocol/Animations/'
BASE_IDS = ['stowed_to_head','held_to_head','head_to_stowed','head_to_held','hold']


def build(document):
    base = {name: read_route(document, PREFIX + name) for name in BASE_IDS}
    if set(base) != set(BASE_IDS):
        raise ValueError('Expected the five accepted base scenes')
    scenes = [copy.deepcopy(base[n]) for n in BASE_IDS]

    def heller(scene):
        scene = copy.deepcopy(scene)
        scene['id'] += '.heller'
        scene['name'] += ' - Heller'
        stage = scene['stages'][-1]
        if stage['clips'][0]['file'] != FILES+'helmet_held_to_head.af':
            raise ValueError('Equip stage must be last')
        stage['clips'][0]['file'] = FILES+'helmet_held_to_head_heller.af'
        for lane in ('action','cue','sound'):
            for event in stage.get(lane,[]):
                # Heller seats two frames later in the fitted, padded crop.
                if event['atFrame'] > 0:
                    event['atFrame'] += 2
        return scene

    scenes += [heller(base['stowed_to_head']),heller(base['held_to_head'])]
    return write_routes(document, scenes)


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
