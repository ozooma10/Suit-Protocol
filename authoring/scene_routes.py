"""Read and write Suit Protocol's finite routes of Animation 2.0 nodes."""
import copy

TRACKS = ('action', 'cue', 'sound', 'camera')


def read_route(document, entry):
    nodes = {node['id']: node for node in document['nodes']}
    first = nodes[entry]
    route = {key: copy.deepcopy(value) for key, value in first.items()
             if key not in (*TRACKS, 'stages', 'edges', 'loops')}
    route['stages'] = []
    visited = set()
    current = entry
    while current != '$end':
        if current in visited:
            raise ValueError(f'Helmet route cycles at {current}')
        visited.add(current)
        node = nodes[current]
        if len(node['stages']) != 1:
            raise ValueError(f'Expected one timed segment at {current}')
        stage = copy.deepcopy(node['stages'][0])
        if 'loops' in node:
            stage['loops'] = copy.deepcopy(node['loops'])
        stage.update({key: copy.deepcopy(node[key]) for key in TRACKS if key in node})
        edges = node.get('edges', [])
        if len(edges) > 1 or any(edge['when'] not in ('end', 'advance') for edge in edges):
            raise ValueError(f'Expected a single continuation at {current}')
        if edges and edges[0]['when'] == 'advance':
            stage['advanceEdge'] = {key: copy.deepcopy(value) for key, value in edges[0].items() if key != 'to'}
        route['stages'].append(stage)
        current = edges[0]['to'] if edges else '$end'
    return route


def write_routes(document, routes):
    result = copy.deepcopy(document)
    result['nodes'] = []
    for route in routes:
        segments = route['stages']
        ids = [route['id'] if index == 0 else f"{route['id']}/segment-{index + 1}"
               for index in range(len(segments))]
        for index, stage in enumerate(segments):
            node = {key: copy.deepcopy(value) for key, value in route.items() if key != 'stages'}
            node['id'] = ids[index]
            advance_edge = stage.get('advanceEdge')
            hold_node = advance_edge is not None and stage.get('loops') == 0
            if hold_node:
                node['loops'] = 0
            stage_skip = set(TRACKS) | {'advanceEdge'} | ({'loops'} if hold_node else set())
            node['stages'] = [{key: copy.deepcopy(value) for key, value in stage.items() if key not in stage_skip}]
            node.update({key: copy.deepcopy(stage[key]) for key in TRACKS if key in stage})
            if index + 1 < len(ids):
                if advance_edge is not None:
                    edge = copy.deepcopy(advance_edge)
                    edge['to'] = ids[index + 1]
                    node['edges'] = [edge]
                else:
                    node['edges'] = [{'to': ids[index + 1], 'when': 'end'}]
            result['nodes'].append(node)
    return result
