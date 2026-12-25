"""Spark (.level) to SCCT conversion: inspect a level, or prepare everything
the editor's native import needs.

    python pipeline.py inspect <map.level> [--ns2-root DIR ...]
    python pipeline.py convert <config.json>

The config holds: level, work (a new output folder), package (a unique
static mesh package name), ns2Roots (folders that hold materials/..., in
search order: the game's ns2 folder, then a mod's output folder), and
optionally uuPerMetre (100), meshSpan (4096), maxTriangles (3000), maxTexture
(1024), lights (true), lightGain (16), mirror, flipWinding, recentre (true),
skipMaterials (substrings of material paths to leave out), props (true:
convert the .model files the level places), animatedProps (true: a
prop_dynamic that names an animation becomes a skeletal mesh that plays it;
false: a static mesh in that animation's first frame), blendParameters
({"name": value} for the blend parameters of blended sequences, with
{"models/....model": {"name": value}} to set one model's; 0 when left
out), animPackage (the animation package's name) and propMap (a JSON file of
{"models/....model": "Package.Group.Mesh"}, which wins over conversion).

Nothing here touches the game or the editor. The job files it writes are run
by the R6V converter's native worker (see README.md).
"""
import argparse
import collections
import json
import math
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_meshes
import spark_entities
import spark_level
import spark_materials
import spark_model
import spark_pose
import spark_skeletal

DEFAULTS = {'uuPerMetre': 100.0, 'meshSpan': 4096.0, 'maxTriangles': 3000, 'maxTexture': 1024, 'lights': True, 'lightGain': 16.0,
            'mirror': False, 'flipWinding': False, 'recentre': True, 'props': True, 'animatedProps': True, 'blendParameters': {}, 'flipSkeletalWinding': False, 'skipMaterials': [], 'ns2Roots': []}
WORLD_LIMIT = 262144


def save(path, value):
    path.write_text(json.dumps(value, indent=2), encoding='utf-8')


def inspect(level_path, roots=(), options=None):
    options = {**DEFAULTS, **(options or {})}
    level = spark_level.load(level_path)
    triangles = collections.Counter()
    for face in level.faces:
        triangles[face.material] += len(face.triangles or [])
    lo = [min(v[k] for v in level.vertices) for k in range(3)] if level.vertices else [0, 0, 0]
    hi = [max(v[k] for v in level.vertices) for k in range(3)] if level.vertices else [0, 0, 0]
    materials = []
    for index, name in enumerate(level.materials):
        row = {'material': name, 'triangles': triangles[index]}
        if roots:
            row['found'] = spark_materials.resolve(name, roots) is not None
        materials.append(row)
    models = collections.Counter(e.text('model').replace('\\', '/') for e in level.entities if e.class_name in spark_entities.PROP_CLASSES)
    model_rows = []
    for name, count in models.most_common():
        row = {'model': name, 'placements': count}
        if roots and name:
            file = spark_materials.resolve(name, roots)
            row['found'] = file is not None
            if file is not None:
                try:
                    model = spark_model.load(file)
                    row.update(formatVersion=model.version, triangles=len(model.triangles), materials=model.materials, bones=len(model.bones),
                               sequences=[name for name, _, _ in model.sequences], collisionSolids=len(model.solids))
                    if spark_pose.blend_ranges(model):
                        row['blendParameters'] = {k: list(v) for k, v in spark_pose.blend_ranges(model).items()}
                    if model.animation_model:
                        row['animationModel'] = model.animation_model
                    if model.warnings:
                        row['warnings'] = model.warnings
                except (spark_level.FormatError, OSError) as error:
                    row['error'] = str(error)
        model_rows.append(row)
    k = options['uuPerMetre']
    return {'level': str(level_path), 'formatVersion': level.version, 'vertices': level.vertex_count, 'faces': len(level.faces),
            'triangles': sum(triangles.values()), 'ownTriangulation': level.has_triangles, 'materials': materials,
            'entities': dict(collections.Counter(e.class_name for e in level.entities).most_common()),
            'models': model_rows,
            'groups': sorted(level.groups.values()), 'layers': sorted(level.layers.values()),
            'boundsMetres': [lo, hi], 'sizeUnreal': [round((hi[0] - lo[0]) * k), round((hi[2] - lo[2]) * k), round((hi[1] - lo[1]) * k)],
            'warnings': level.warnings}


def convert(config_path):
    config_path = Path(config_path).resolve()
    config = json.loads(config_path.read_text(encoding='utf-8-sig'))
    options = {**DEFAULTS, **config}
    package = options['package']
    if not re.fullmatch(r'[A-Za-z][A-Za-z0-9_]{0,31}', package):
        raise ValueError('package is 1 to 32 letters, digits and underscores, starting with a letter')
    work = Path(options['work']).resolve()
    assets = work / 'assets'
    (assets / 'ase').mkdir(parents=True, exist_ok=True)
    roots = [Path(r) for r in options['ns2Roots']]
    level = spark_level.load(options['level'])

    rows, geometry_report = build_meshes.collect(level, options)
    skip = [s.lower() for s in options['skipMaterials']]
    if skip:
        kept = [r for r in rows if not any(s in level.materials[r[1]].lower() for s in skip)]
        geometry_report['triangles_left_out_by_skipMaterials'] = len(rows) - len(kept)
        rows = kept
    if not rows:
        raise RuntimeError('The level has no geometry to convert.')
    box = build_meshes.bounds(rows)
    offset = [-round((box[0][k] + box[1][k]) / 2 / 16) * 16 if options['recentre'] else 0 for k in range(3)]

    prop_map = json.loads(Path(options['propMap']).read_text(encoding='utf-8-sig')) if options.get('propMap') else {}

    # Props first: which models the level places, read once each.
    models, model_errors = {}, {}
    if options['props']:
        for entity in level.entities:
            name = entity.text('model').replace('\\', '/')
            if entity.class_name not in spark_entities.PROP_CLASSES or not name or name in models or name in model_errors:
                continue
            if prop_map.get(name) or prop_map.get(name.lower()):
                continue
            file = spark_materials.resolve(name, roots)
            if file is None:
                model_errors[name] = 'Model file not found under the given roots.' if roots else 'No NS2 folder was given, so no model was read.'
                continue
            try:
                models[name] = spark_model.load(file)
            except (spark_level.FormatError, OSError) as error:
                model_errors[name] = f'Model could not be read: {error}'
                continue
            donor = models[name].animation_model.replace('\\', '/')
            if donor and not models[name].animations:
                donor_file = spark_materials.resolve(donor, roots)
                try:
                    spark_model.borrow_animations(models[name], spark_model.load(donor_file))
                except (spark_level.FormatError, OSError, TypeError):
                    models[name].warnings.append(f'Its animation model {donor} was not found or did not read.')

    # One material table for the level and its props, by .material path.
    paths = []
    for index in sorted({r[1] for r in rows}):
        name = level.materials[index] if index < len(level.materials) else f'<material {index}>'
        if name not in paths:
            paths.append(name)
    level_slot = {index: paths.index(level.materials[index] if index < len(level.materials) else f'<material {index}>') for index in {r[1] for r in rows}}
    for model in models.values():
        for name in model.materials:
            if name not in paths:
                paths.append(name)
    rows = [(kind, level_slot[material], smoothing, corners) for kind, material, smoothing, corners in rows]
    materials, imports, shaders, edits = spark_materials.convert(paths, roots, assets / 'prepared', package, options)

    meshes, placements, actors = [], [], []
    for number, (key, part) in enumerate(build_meshes.chunks(rows, options)):
        mesh = build_meshes.build_mesh(part, offset)
        if not mesh['faces']:
            continue
        collision = key == 'collision'
        name = f"{'C' if collision else 'M'}{number:04d}"
        group = 'Collision' if collision else 'Level'
        slots = [materials[i]['name'] for i in mesh['slots']]
        file = assets / 'ase' / (name + '.ase')
        file.write_text(build_meshes.ase(name, mesh, slots))
        native = f'{package}.{group}.{name}'
        meshes.append({'name': name, 'group': group, 'native': native, 'ase': str(file), 'triangles': len(mesh['faces']),
                       'vertices': len(mesh['vertices']), 'material_slots': slots, 'bounds': mesh['bounds'], 'pivot': mesh['pivot']})
        props = {'Location': dict(zip('XYZ', (str(v) for v in mesh['pivot']))), 'Rotation': {'Pitch': '0', 'Yaw': '0', 'Roll': '0'},
                 'DrawScale': '1', 'DrawScale3D': {'X': '1', 'Y': '1', 'Z': '1'}, 'StaticMesh': "StaticMesh'" + native + "'",
                 'DrawType': 'DT_StaticMesh', 'bHidden': 'True' if collision else 'False'}
        actor = 'Spark_' + name
        actors.append({'id': actor, 'class': 'Engine.StaticMeshActor', 'properties': props})
        placements.append({'actor': 'MyLevel.' + actor, 'native_mesh': native, 'native_properties': props,
                           'source': {'actor': actor, 'kind': key}})

    # Each model becomes one mesh for each form the level asks of it (mirrored by a negative scale, held
    # in an animation's first frame, or skeletal and animated), on first use.
    anim_package = options.get('animPackage') or (package[:-4] if package.upper().endswith('_STM') else package)[:28] + '_ANM'
    if not re.fullmatch(r'[A-Za-z][A-Za-z0-9_]{0,31}', anim_package) or anim_package.lower() == package.lower():
        raise ValueError('animPackage is 1 to 32 letters, digits and underscores, starting with a letter, and not the mesh package')
    (assets / 'skeletal').mkdir(exist_ok=True)
    prop_meshes, preview_rows, skeletal, collision_meshes, bind_worlds = {}, {}, {}, {}, {}

    def suffix(signs):
        return '' if signs == (1, 1, 1) else '_m' + ''.join('n' if s < 0 else 'p' for s in signs)

    def leaf(name):
        return re.sub('[^A-Za-z0-9_]', '_', Path(name).stem)[:28]

    def add_static(name, signs, mesh_name, group, part, extra):
        mesh = build_meshes.build_mesh(part, [0, 0, 0], pivot=[0, 0, 0])
        slots = [materials[i]['name'] for i in mesh['slots']]
        file = assets / 'ase' / (mesh_name + '.ase')
        file.write_text(build_meshes.ase(mesh_name, mesh, slots))
        native = f'{package}.{group}.{mesh_name}'
        meshes.append({'name': mesh_name, 'group': group, 'native': native, 'ase': str(file), 'triangles': len(mesh['faces']),
                       'vertices': len(mesh['vertices']), 'material_slots': slots, 'bounds': mesh['bounds'], 'pivot': mesh['pivot'],
                       'source': name, 'sourceVersion': models[name].version, **extra})
        preview_rows[native] = part
        return native

    def material_index(model):
        return {i: paths.index(m) for i, m in enumerate(model.materials)}

    clips = {}

    def clip_of(name, node):
        """The sequence at a node of a model, played into keyframes once."""
        if (name, node) not in clips:
            chosen = {k.lower(): float(v) for k, v in options['blendParameters'].items() if not isinstance(v, dict)}
            for key, values in options['blendParameters'].items():
                if isinstance(values, dict) and key.replace('\\', '/').lower() == name.lower():
                    chosen.update({k.lower(): float(v) for k, v in values.items()})
            clips[(name, node)] = spark_pose.bake(models[name], node, chosen)
        return clips[(name, node)]

    def convert_model(name, signs, animation):
        if name in model_errors:
            return {'reason': model_errors[name]}
        if name not in models:
            return {'reason': 'Prop conversion is off (props: false).'}
        model, notes, sequence, clip = models[name], [], None, None
        notes += model.warnings
        if animation:
            sequence = spark_pose.find_sequence(model, animation) if model.bones else None
            if sequence is None:
                notes.append(f"The model has no animation '{animation}'; the prop is in its bind pose.")
            else:
                clip = clip_of(name, sequence[1])
                notes += clip.notes
        result = {'notes': notes}
        if clip and options['animatedProps'] and len(clip.frames) > 1:
            key = (name, signs)
            wanted = skeletal.setdefault(key, {'sequences': {}, 'name': f'A{len(skeletal):04d}_{leaf(name)}{suffix(signs)}'})
            wanted['sequences'].setdefault(sequence[0], clip)
            try:   # proves the model fits a PSK before anything is placed; the files are written once every prop is known
                if 'checked' not in wanted:
                    spark_skeletal.build(model, options, signs, [materials[i]['name'] for i in material_index(model).values()], [])
                    wanted['checked'] = True
            except ValueError as error:
                del skeletal[key]
                notes.append(f'Not animated: {error} The prop is a static mesh in the first frame.')
            else:
                played = re.sub('[^A-Za-z0-9_]', '_', sequence[0])[:60]
                rows_key = ('skeletal', f"{anim_package}.{wanted['name']}", played)
                if rows_key not in preview_rows:
                    preview_rows[rows_key] = build_meshes.model_rows(model, options, material_index(model), signs, spark_pose.pose_parts(model, clip.frames[0])[0])[0]
                result.update(mesh=f"{anim_package}.{wanted['name']}", skeletal=True, sequence=played, looping=clip.looping)
                if model.solids:
                    if key not in collision_meshes:
                        if name not in bind_worlds:
                            bind_worlds[name] = spark_pose.world(model.bones, spark_pose.bind_locals(model))
                        part = build_meshes.solid_rows(model, options, material_index(model)[model.face_sets[0].material], signs, bind_worlds[name])
                        collision_meshes[key] = add_static(name, signs, f'PC{len(collision_meshes):04d}_{leaf(name)}{suffix(signs)}', 'Collision', part, {}) if part else None
                    if collision_meshes[key]:
                        result['collision'] = collision_meshes[key]
                        notes.append('Collision is a hidden static mesh of the model\'s solids in the bind pose; it does not follow the animation.')
                return result
        held = tuple(clip.frames[0]) if clip else None
        if held == tuple(bone.parts for bone in model.bones):
            held = None
        key = (name, signs, held)   # by the pose itself: sequences that start alike share a mesh
        if key not in prop_meshes:
            positions = spark_pose.pose_parts(model, held)[0] if held else None
            part, dropped = build_meshes.model_rows(model, options, material_index(model), signs, positions)
            if not part:
                model_errors[name] = 'The model has no triangles.'
                return {'reason': model_errors[name]}
            tag = '_' + re.sub('[^A-Za-z0-9_]', '_', sequence[0])[:16] if held else ''
            prop_meshes[key] = add_static(name, signs, f'P{len(prop_meshes):04d}_{leaf(name)}{tag}{suffix(signs)}', 'Props', part,
                                          {'skinned': bool(model.bones), 'heldAnimation': sequence[0] if held else None, 'trianglesDropped': dropped})
        if clip:
            notes.append(f"Static mesh held in the first frame of '{sequence[0]}'." if len(clip.frames) > 1 else f"'{sequence[0]}' is a single pose; the prop is a static mesh in it.")
        elif model.animations and not animation:
            notes.append('The prop names no animation; it is in its bind pose.')
        result['mesh'] = prop_meshes[key]
        return result

    level_meshes = len(meshes)
    prop_actors, prop_manifest = spark_entities.props(level, options, offset, prop_map, convert_model)
    light_actors, light_report = spark_entities.lights(level, options, offset) if options['lights'] else ([], [])
    for row in prop_manifest:
        if 'actor' in row:
            placements.append({'actor': row['actor'], 'native_mesh': row['native_mesh'], 'native_properties': row['native_properties'],
                               'source': {'actor': row['actor'].split('.')[-1], 'kind': 'animated prop' if row['via'] == 'skeletal' else 'prop', 'model': row['model']}})
        if 'collision' in row:
            placements.append({**row['collision'], 'source': {'actor': row['collision']['actor'].split('.')[-1], 'kind': 'prop collision', 'model': row['model']}})

    # The skeletal meshes and their animations, now that every sequence the level plays is known.
    skeletal_report = []
    for (name, signs), wanted in skeletal.items():
        model = models[name]
        sequences = [(re.sub('[^A-Za-z0-9_]', '_', sequence)[:60], clip) for sequence, clip in wanted['sequences'].items()]
        built = spark_skeletal.build(model, options, signs, [materials[i]['name'] for i in material_index(model).values()], sequences)
        mesh_file, anim_file = assets / 'skeletal' / (wanted['name'] + '.psk'), assets / 'skeletal' / (wanted['name'] + '.psa')
        mesh_file.write_bytes(spark_skeletal.psk(built))
        anim_file.write_bytes(spark_skeletal.psa(built))
        skeletal_report.append({'name': wanted['name'], 'native': f"{anim_package}.{wanted['name']}", 'animation': f"{anim_package}.{wanted['name']}_Anims",
                                'psk': str(mesh_file), 'psa': str(anim_file), 'source': name, 'sourceVersion': model.version, 'bones': len(built['bones']),
                                'points': len(built['points']), 'triangles': len(built['faces']), 'material_slots': built['materials'],
                                'sequences': [{'name': a['name'], 'frames': len(a['keys']), 'rate': a['rate'], 'looping': a['looping']} for a in built['animations']],
                                'notes': built['notes']})
        for row in prop_manifest:
            if row.get('via') == 'skeletal' and row['native_mesh'] == skeletal_report[-1]['native'] and built['notes']:
                row['notes'] = row.get('notes', []) + built['notes']

    extent_points = [abs(v) for mesh in meshes[:level_meshes] for corner in mesh['bounds'] for v in corner] + [abs(v) for row in prop_manifest for v in row['at']]
    extent = 2 ** math.ceil(math.log2(max(extent_points) + 2048))
    if extent > WORLD_LIMIT:
        raise RuntimeError(f'The level reaches {max(extent_points):.0f} units from the origin, past the world limit; lower uuPerMetre or keep recentre on.')

    build = {'commands': [f'TEXTURE IMPORT FILE="{t["file"]}" NAME={t["name"]} PACKAGE={package} MIPS=1' for t in imports],
             'materials': shaders, 'edits': edits,
             'meshCommands': [f'STATICMESH IMPORT FILE="{m["ase"]}" NAME={m["name"]} PACKAGE={package} GROUP={m["group"]}' for m in meshes],
             'after': [f'OBJ SAVEPACKAGE PACKAGE={package} FILE="{assets / (package + ".usx")}"'],
             'inspect': [m['native'] for m in meshes] + [m['native'] for m in materials.values()],
             'expected': [m['native'] for m in meshes], 'skipSnapshot': True, 'inspectionFile': 'native-imported-properties.json'}
    save(work / 'build-job.json', build)

    # The animation package: skeletal meshes find their materials by name, so the mesh package is loaded first.
    anim_job = work / 'anim-job.json'
    if skeletal_report:
        zero = 'YAW=0 PITCH=0 ROLL=0'
        save(anim_job, {'commands': [f'OBJ LOAD FILE="{assets / (package + ".usx")}"'],
                        'animCommands': [f'NEWANIM IMPORT FILE="{m["psk"]}" PACKAGE="{anim_package}" NAME="{m["name"]}" {zero}' for m in skeletal_report]
                        + [f'NEWANIM IMPORT FILE="{m["psa"]}" PACKAGE="{anim_package}" NAME="{m["name"]}_Anims" {zero}' for m in skeletal_report],
                        'defaultAnimations': [{'mesh': m['native'], 'animation': m['animation']} for m in skeletal_report],
                        'after': [f'OBJ SAVEPACKAGE PACKAGE={anim_package} FILE="{assets / (anim_package + ".ukx")}"'],
                        'expected': [m['native'] for m in skeletal_report] + [m['animation'] for m in skeletal_report], 'skipSnapshot': True})
    elif anim_job.exists():
        anim_job.unlink()
    save(work / 'skeletal-inventory.json', skeletal_report)

    placed = work / 'Placements.t3d'
    placed.write_text(spark_entities.t3d(actors + prop_actors))
    commands = [f'OBJ LOAD FILE="{assets / (package + ".usx")}"'] + ([f'OBJ LOAD FILE="{assets / (anim_package + ".ukx")}"'] if skeletal_report else [])
    commands.append(f'MAP IMPORTADD FILE="{placed}"')
    expected = [p['actor'] for p in placements]
    if light_actors:
        lit = work / 'Lights.t3d'
        lit.write_text(spark_entities.t3d(light_actors))
        commands.append(f'MAP IMPORTADD FILE="{lit}"')
        expected += ['MyLevel.' + a['id'] for a in light_actors]
    target = work / (package + '.sdc')
    fields = ['Location', 'Rotation', 'DrawScale', 'DrawScale3D', 'StaticMesh', 'Mesh', 'bHidden']
    mesh_actors = [p['actor'] for p in placements]
    save(work / 'map-job.json', {'room': extent, 'commands': commands, 'after': [f'MAP SAVE FILE="{target}"'], 'inspect': mesh_actors,
                                 'inspectFields': fields, 'inspectionFile': str(work / 'native-created.json'), 'skipSnapshot': True, 'expected': expected})
    save(work / 'reload-job.json', {'commands': commands[:-1 - bool(light_actors)] + [f'MAP LOAD FILE="{target}"'], 'inspect': mesh_actors, 'inspectFields': fields,
                                    'inspectionFile': str(work / 'native-reloaded.json'), 'skipSnapshot': True, 'expected': expected})

    # The preview holds the props where the editor will put them, through the same rotators the actors get.
    placed_rows = list(rows)
    for row in prop_manifest:
        if row.get('via') in ('converted', 'skeletal'):
            source = preview_rows[row['native_mesh'] if row['via'] == 'converted' else ('skeletal', row['native_mesh'], row['sequence'])]
            placed_rows += spark_entities.transform_rows(source, row['native_properties'], offset)
    (work / 'preview.obj').write_text(build_meshes.obj(placed_rows, offset, lambda i: materials[i]['name']))
    textures = {t['name']: Path(t['file']).name for t in imports}
    (work / 'preview.mtl').write_text(''.join(
        f"newmtl {row['name']}\nmap_Kd assets/prepared/{textures['SPT' + row['name'][3:]]}\n" for row in materials.values()))
    save(work / 'delivery-inventory.json', meshes)
    save(work / 'placement-inventory.json', placements)
    save(work / 'material-conversion.json', materials)
    exceptions = [row for row in materials.values() if row['quality'] != 'source texture']
    save(work / 'material-exceptions.json', exceptions)
    save(work / 'props-manifest.json', prop_manifest)
    save(work / 'lights.json', light_report)
    save(work / 'gameplay-hints.json', spark_entities.hints(level, options, offset))
    unplaced = collections.Counter(row['model'] for row in prop_manifest if 'actor' not in row)
    summary = {'level': str(options['level']), 'formatVersion': level.version, 'package': package, 'meshes': len(meshes),
               'triangles': sum(m['triangles'] for m in meshes[:level_meshes]), 'largestMesh': max(m['triangles'] for m in meshes),
               'collisionMeshes': sum(m['group'] == 'Collision' for m in meshes[:level_meshes]), 'materials': len(materials), 'materialExceptions': len(exceptions),
               'lights': len(light_actors), 'props': len(prop_manifest), 'propsPlaced': sum('actor' in row for row in prop_manifest), 'propMeshes': len(prop_meshes),
               'propsAnimated': sum(row.get('via') == 'skeletal' for row in prop_manifest), 'skeletalMeshes': len(skeletal_report),
               'animPackage': anim_package if skeletal_report else None, 'propCollisionMeshes': sum(1 for v in collision_meshes.values() if v),
               'propTrianglesPlaced': sum(next(m['triangles'] for m in meshes if m['native'] == row['native_mesh']) for row in prop_manifest if row.get('via') == 'converted'),
               'propModelsNotPlaced': {name: {'placements': count, 'reason': model_errors.get(name, 'No model named.')} for name, count in unplaced.most_common()},
               'uuPerMetre': options['uuPerMetre'], 'offsetUnreal': offset, 'reviewRoomHalfExtent': extent,
               'worldBoundsUnreal': [[min(m['bounds'][0][k] for m in meshes[:level_meshes]) for k in range(3)], [max(m['bounds'][1][k] for m in meshes[:level_meshes]) for k in range(3)]],
               'geometry': geometry_report, 'warnings': level.warnings,
               'limitations': ['Level geometry is static meshes in an empty subtractive room: no BSP, zones, portals or lightmaps from the source.',
                               'Texture coordinates follow a reverse-engineered projection; check alignment in the editor.',
                               'Animated props play one sequence from the start of the level. A blended sequence is played at fixed blend parameter values (blendParameters); bone scale is not carried.',
                               'Animated props need the native worker built from this version to link each mesh to its animations (see README).',
                               'NS2 gameplay entities are notes in gameplay-hints.json; SvM spawns and objectives are laid out by hand.',
                               'Static mesh collision must be checked in game.']}
    save(work / 'summary.json', summary)
    print(json.dumps(summary), flush=True)
    return summary


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    commands = parser.add_subparsers(dest='action', required=True)
    look = commands.add_parser('inspect')
    look.add_argument('level')
    look.add_argument('--ns2-root', action='append', default=[])
    run = commands.add_parser('convert')
    run.add_argument('config')
    args = parser.parse_args()
    try:
        if args.action == 'inspect':
            print(json.dumps(inspect(args.level, [Path(r) for r in args.ns2_root]), indent=2))
        else:
            convert(args.config)
    except Exception:
        import traceback
        traceback.print_exc()
        sys.exit(1)
