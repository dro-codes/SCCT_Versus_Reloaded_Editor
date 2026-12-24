"""After the native jobs: compare what the editor created and reloaded with
what the converter asked for. Same checks as the R6V converter's verify.py.

    python verify.py <config.json>
"""
import json
import math
import sys
from pathlib import Path


def equal(actual, expected):
    if isinstance(expected, dict):
        return isinstance(actual, dict) and all(k in actual and equal(actual[k], v) for k, v in expected.items())
    if isinstance(expected, list):
        return isinstance(actual, list) and len(actual) == len(expected) and all(equal(a, b) for a, b in zip(actual, expected))
    if isinstance(actual, bool):
        return actual == (str(expected).lower() == 'true')
    if isinstance(actual, (float, int)):
        return math.isclose(actual, float(expected), rel_tol=1e-6, abs_tol=1e-3)
    ref = str(expected)
    if "'" in ref:
        ref = ref.split("'", 1)[1].rstrip("'")
    return str(actual).casefold() == ref.casefold()


def verify(work, package):
    rows = json.loads((work / 'placement-inventory.json').read_text())
    created = json.loads((work / 'native-created.json').read_text())
    loaded = json.loads((work / 'native-reloaded.json').read_text())
    assert len(created) == len(loaded) == len(rows), 'Actor count differs after reload'
    for row in rows:
        actor = row['actor']
        assert created[actor] == loaded[actor], f'Changed on reload: {actor}'
        for key in ('Location', 'Rotation', 'DrawScale', 'DrawScale3D', 'StaticMesh', 'bHidden'):
            if key in row['native_properties']:
                assert equal(loaded[actor][key], row['native_properties'][key]), (actor, key, loaded[actor][key], row['native_properties'][key])
    meshes = json.loads((work / 'delivery-inventory.json').read_text())
    assets = json.loads((work / 'worker/System/native-imported-properties.json').read_text())
    for mesh in meshes:
        slots = assets[mesh['native']]['Materials']
        assert len(slots) == len(mesh['material_slots']), (mesh['native'], 'material slot count')
        for actual, expected in zip(slots, mesh['material_slots']):
            assert equal(actual['Material'], package + '.' + expected), (mesh['native'], actual, expected)
    result = {'passed': True, 'placements': len(rows), 'meshes': len(meshes),
              'verification': 'Transforms, mesh and material references matched; placements unchanged after a fresh native reload.'}
    (work / 'validation.json').write_text(json.dumps(result, indent=2))
    return result


if __name__ == '__main__':
    config = json.loads(Path(sys.argv[1]).read_text(encoding='utf-8-sig'))
    print(json.dumps(verify(Path(config['work']).resolve(), config['package'])))
