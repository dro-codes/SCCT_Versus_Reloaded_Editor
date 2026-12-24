"""Regression checks that need no game installation. Levels are written here
in both the old (format 4) and the newer record layouts.

Set SPARK_TEST_LEVELS to a folder of real .level files to parse and convert
each of them as well.
"""
import json
import math
import os
import re
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'Backend'))
import build_meshes
import pipeline
import spark_entities
import spark_level
import spark_materials
import spark_uv
import triangulate
import verify


def chunk(ident, payload):
    return struct.pack('<II', ident, len(payload)) + payload


def text(value, wide=False):
    return struct.pack('<I', len(value)) + value.encode('utf-16-le' if wide else 'latin-1')


def prop(name, kind, values, wide=False):
    if isinstance(values, str):
        body = struct.pack('<3I', kind, 1, 0) + text(values, wide)
    else:
        body = struct.pack('<3I', kind, len(values), 0) + struct.pack(f"<{len(values)}{'i' if kind in spark_level.INTEGER_TYPES else 'f'}", *values)
    return chunk(2, text(name) + body)


def entity(name, props, modern=False, group=0):
    header = struct.pack('<4I', 1, 2, 1, 5) + struct.pack('<I', group) if modern else struct.pack('<2I', 0, group)
    return chunk(1, header + text(name) + b''.join(props))


def level(vertices, faces, materials, entities=(), modern=False, groups=None, face_groups=None, mapping_groups=(), triangles=True, smooth=()):
    """faces: (material, [ring, hole...], mapping) with rings of vertex indices; edges are made here."""
    edges, lookup, records, fans = [], {}, [], []
    for material, rings, *rest in faces:
        loops = b''
        for ring in rings:
            loops += struct.pack('<I', len(ring))
            for i, a in enumerate(ring):
                b = ring[(i + 1) % len(ring)]
                if (a, b) in lookup:
                    loops += struct.pack('<2I', 0, lookup[(a, b)])
                elif (b, a) in lookup:
                    loops += struct.pack('<2I', 1, lookup[(b, a)])
                else:
                    lookup[(a, b)] = len(edges)
                    edges.append((a, b))
                    loops += struct.pack('<2I', 0, len(edges) - 1)
        mapping = rest[0] if rest else spark_level.NO_MAPPING_GROUP
        records.append(struct.pack('<5f3I', 0.0, 0.0, 0.0, 1.0, 1.0, mapping, material, len(rings) - 1) + loops)
        fans.append([(rings[0][0], rings[0][i], rings[0][i + 1]) for i in range(1, len(rings[0]) - 1)])
    mesh = chunk(4, struct.pack('<I', len(materials)) + b''.join(text(m) for m in materials))
    mesh += chunk(1, struct.pack('<I', len(vertices)) + b''.join(struct.pack('<3f', *v) + (b'\0' if modern else b'') for v in vertices))
    mesh += chunk(2, struct.pack('<I', len(edges)) + b''.join(struct.pack('<2I', a, b) + (bytes([i in smooth]) if modern else b'') for i, (a, b) in enumerate(edges)))
    mesh += chunk(3, struct.pack('<I', len(records)) + b''.join(records))
    if mapping_groups:
        mesh += chunk(7, struct.pack('<I', len(mapping_groups)) + b''.join(struct.pack('<I8f', *g) for g in mapping_groups))
    if face_groups:
        body = struct.pack('<2I', 0, 0) + struct.pack('<I', len(face_groups))
        for ident, members in face_groups.items():
            body += struct.pack('<2I', ident, len(members)) + struct.pack(f'<{len(members)}I', *members)
        mesh += chunk(8, body)
    if triangles:
        total = sum(len(f) for f in fans)
        body = struct.pack('<2I', len(fans), total)
        if modern:  # one ghost vertex and one smoothed normal, six indices a triangle
            body = struct.pack('<I3f', 1, 9.0, 9.0, 9.0) + struct.pack('<I3f', 1, 0.0, 1.0, 0.0) + body
        for fan in fans:
            body += struct.pack('<I', len(fan)) + b''.join(struct.pack('<3I', *t) + (struct.pack('<3I', 0, 0, 0) if modern else b'') for t in fan)
        mesh += chunk(5, body)
    data = b'LVL' + bytes([10 if modern else 4])
    if groups:
        data += chunk(5, struct.pack('<I', len(groups)) + b''.join(text(name, True) + struct.pack('<I4sI', 1, b'\xff\0\0\xff', ident) for ident, name in groups.items()))
    return data + chunk(2, mesh) + b''.join(entities)


# A 4 m room, 3 m tall, seen from inside: Spark is Y up.
ROOM = [(0, 0, 0), (4, 0, 0), (4, 0, 4), (0, 0, 4), (0, 3, 0), (4, 3, 0), (4, 3, 4), (0, 3, 4)]
FLOOR, CEILING = [0, 3, 2, 1], [4, 5, 6, 7]
WALLS = [[0, 1, 5, 4], [1, 2, 6, 5], [2, 3, 7, 6], [3, 0, 4, 7]]


def room(**kwargs):
    faces = [(0, [FLOOR]), (1, [CEILING])] + [(1, [w]) for w in WALLS]
    return level(ROOM, faces, ['materials/dev/floor.material', 'materials/dev/wall.material'], **kwargs)


def options(**extra):
    return {**pipeline.DEFAULTS, **extra}


def cross(a, b, c):
    e1, e2 = [b[k] - a[k] for k in range(3)], [c[k] - a[k] for k in range(3)]
    return (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0])


class LevelTests(unittest.TestCase):
    def test_old_layout(self):
        parsed = spark_level.parse(room(entities=[entity('light_point', [prop('origin', 9, (1.0, 2.0, 3.0)), prop('color', 5, (1.0, 0.5, 0.0))]),
                                                  entity('prop_static', [prop('model', 4, 'models/props/crate.model')])]))
        self.assertEqual((parsed.version, parsed.vertex_count, len(parsed.faces), len(parsed.edges)), (4, 8, 6, 12))
        self.assertTrue(parsed.has_triangles)
        self.assertEqual(parsed.entities[0].vector('origin'), (1.0, 2.0, 3.0))
        self.assertEqual(parsed.entities[1].text('model'), 'models/props/crate.model')
        self.assertEqual(parsed.warnings, [])

    def test_newer_layout(self):
        data = room(modern=True, groups={7: 'CollisionGeometry'}, face_groups={7: [1]}, smooth={0},
                    entities=[entity('location', [prop('name', 0, 'Reactor Core', wide=True)], modern=True, group=7)])
        parsed = spark_level.parse(data)
        self.assertEqual((parsed.version, parsed.vertex_count, len(parsed.vertices)), (10, 8, 9))  # one ghost vertex
        self.assertTrue(parsed.edges[0][2])
        self.assertEqual(parsed.groups, {7: 'CollisionGeometry'})
        self.assertEqual(parsed.face_groups, {7: [1]})
        self.assertEqual((parsed.entities[0].group, parsed.entities[0].layers, parsed.entities[0].text('name')), (7, (5,), 'Reactor Core'))
        self.assertEqual(parsed.warnings, [])

    def test_not_a_level_and_truncated(self):
        with self.assertRaises(spark_level.FormatError):
            spark_level.parse(b'BSP\x04')
        with self.assertRaises(spark_level.FormatError):
            spark_level.parse(room()[:-9])

    def test_unreadable_triangles_fall_back(self):
        data = room(triangles=False)
        parsed = spark_level.parse(data)
        self.assertFalse(parsed.has_triangles)
        rows, _ = build_meshes.collect(parsed, options())
        self.assertEqual(len(rows), 12)

    def test_hole_is_cut_out(self):
        square = [(0, 0, 0), (0, 0, 4), (4, 0, 4), (4, 0, 0), (1, 0, 1), (1, 0, 3), (3, 0, 3), (3, 0, 1)]
        parsed = spark_level.parse(level(square, [(0, [[0, 1, 2, 3], [4, 7, 6, 5]])], ['m.material'], triangles=False))
        tris = triangulate.triangulate(parsed, parsed.faces[0])
        area = sum(math.sqrt(sum(c * c for c in cross(*(parsed.vertices[i] for i in t)))) / 2 for t in tris)
        self.assertAlmostEqual(area, 12.0, places=5)
        normal = spark_uv.face_normal(parsed, parsed.faces[0])
        self.assertTrue(all(sum(a * b for a, b in zip(cross(*(parsed.vertices[i] for i in t)), normal)) > 0 for t in tris))


class GeometryTests(unittest.TestCase):
    def test_uv_projection_of_flat_faces(self):
        # Checked against real levels: a ceiling at 1.2303 repeats a metre maps (3.25, 0, 16.26) to (20, 4).
        up = spark_uv.projector((0.0, 1.0, 0.0), 0.0, (0.0, 0.0), (1.0, 1.0))
        down = spark_uv.projector((0.0, -1.0, 0.0), 0.0, (0.25, 0.5), (2.0, 2.0))
        self.assertEqual(up((3.0, 0.0, 5.0)), (-5.0, -3.0))
        self.assertEqual(down((3.0, 0.0, 5.0)), (10.25, 5.5))
        wall = spark_uv.projector((1.0, 0.0, 0.0), 0.0, (0.0, 0.0), (1.0, 1.0))
        low, high = wall((0.0, 0.0, 2.0)), wall((0.0, 3.0, 2.0))
        self.assertAlmostEqual(high[1] - low[1], 3.0)  # V rises with height
        self.assertAlmostEqual(high[0], low[0])

    def test_mapping_group_overrides_face(self):
        parsed = spark_level.parse(level(ROOM, [(0, [FLOOR], 3)], ['m.material'], mapping_groups=[(3, 0.0, 4.0, 4.0, 0.0, 0.0, 0.0, 1.0, 0.0)]))
        project = spark_uv.face_projector(parsed, parsed.faces[0])
        self.assertEqual(project((1.0, 0.0, 1.0)), (-4.0, -4.0))

    def test_faces_point_into_the_room_after_import(self):
        # The editor's ASE import restores Y and reverses each face with it.
        parsed = spark_level.parse(room())
        rows, report = build_meshes.collect(parsed, options())
        mesh = build_meshes.build_mesh(rows, [0, 0, 0])
        centre = [200.0, 200.0, 150.0]
        for (a, b, c), _, _, _ in mesh['faces']:
            native = [[mesh['vertices'][i][0] + mesh['pivot'][0], -mesh['vertices'][i][1] + mesh['pivot'][1], mesh['vertices'][i][2] + mesh['pivot'][2]] for i in (a, c, b)]
            normal = cross(*native)
            inward = [centre[k] - native[0][k] for k in range(3)]
            self.assertGreater(sum(n * d for n, d in zip(normal, inward)), 0)
        self.assertEqual(build_meshes.bounds(rows), [[0, 0, 0], [400, 400, 300]])
        self.assertEqual(report, {})

    def test_mirror_keeps_faces_inward(self):
        parsed = spark_level.parse(room())
        rows, _ = build_meshes.collect(parsed, options(mirror=True))
        self.assertEqual(build_meshes.bounds(rows)[0][0], -400)
        mesh = build_meshes.build_mesh(rows, [0, 0, 0])
        for (a, b, c), _, _, _ in mesh['faces']:
            native = [[mesh['vertices'][i][0] + mesh['pivot'][0], -mesh['vertices'][i][1] + mesh['pivot'][1], mesh['vertices'][i][2] + mesh['pivot'][2]] for i in (a, c, b)]
            self.assertGreater(sum(n * d for n, d in zip(cross(*native), [-200 - native[0][0], 200 - native[0][1], 150 - native[0][2]])), 0)

    def test_ase_text(self):
        parsed = spark_level.parse(room())
        rows, _ = build_meshes.collect(parsed, options())
        mesh = build_meshes.build_mesh(rows, [0, 0, 0])
        ase = build_meshes.ase('M0000', mesh, ['SPM0000', 'SPM0001'])
        self.assertIn('*NUMSUBMTLS 2', ase)
        self.assertIn('\t\t\t\t*BITMAP "SPM0001.tga"', ase)
        self.assertEqual(len(re.findall(r'\*MESH_FACE \d+: A: \d+ B: \d+ C: \d+ AB: 1 BC: 1 CA: 1 \*MESH_SMOOTHING \d+ \*MESH_MTLID [01]', ase)), 12)
        self.assertEqual(len(re.findall(r'\*MESH_TFACE \d+ \d+ \d+ \d+', ase)), 12)
        self.assertIn(f"*MESH_NUMVERTEX {len(mesh['vertices'])}", ase)
        self.assertEqual(len(mesh['vertices']), 8)
        self.assertNotIn('*TM_ROW0', ase)

    def test_flat_neighbours_get_different_smoothing(self):
        parsed = spark_level.parse(room())
        groups, crowded = build_meshes.smoothing_groups(parsed)
        self.assertEqual(crowded, 0)
        # Faces 0 and 1 are the floor and ceiling; each wall touches both and its two neighbours.
        for wall in range(2, 6):
            self.assertNotIn(groups[wall], (groups[0], groups[1], groups[2 + (wall - 1) % 4]))
        smooth = spark_level.parse(room(modern=True, smooth=set(range(12))))
        self.assertEqual(len(set(build_meshes.smoothing_groups(smooth)[0])), 1)

    def test_split_by_count_and_span(self):
        vertices, faces = [], []
        for i in range(40):
            base = len(vertices)
            vertices += [(i * 3.0, 0, 0), (i * 3.0, 0, 2), (i * 3.0 + 2, 0, 2), (i * 3.0 + 2, 0, 0)]
            faces.append((0, [[base, base + 1, base + 2, base + 3]]))
        parsed = spark_level.parse(level(vertices, faces, ['m.material']))
        rows, _ = build_meshes.collect(parsed, options())
        by_count = build_meshes.chunks(rows, options(maxTriangles=16, meshSpan=1e9))
        self.assertTrue(all(len(part) <= 16 for _, part in by_count))
        self.assertEqual(sum(len(part) for _, part in by_count), 80)
        by_span = build_meshes.chunks(rows, options(maxTriangles=10 ** 6, meshSpan=4096))
        self.assertGreater(len(by_span), 1)
        self.assertEqual(sum(len(part) for _, part in by_span), 80)

    def test_special_groups(self):
        parsed = spark_level.parse(room(modern=True, groups={7: 'CollisionGeometry', 8: 'OcclusionGeometry'}, face_groups={7: [1], 8: [2]}))
        rows, report = build_meshes.collect(parsed, options())
        self.assertEqual(sorted({r[0] for r in rows}), ['collision', 'visible'])
        self.assertEqual(report['faces_left_out_occlusion'], 1)


class MaterialTests(unittest.TestCase):
    def test_parse_and_resolve(self):
        fields = spark_materials.parse_material('shader = "shaders/Level_alpha.surface_shader"\nalbedoMap = "materials/dev/Grate.dds"\n  normalMap="x_normal.dds"\nscale = 2\n')
        self.assertEqual(fields, {'shader': 'shaders/Level_alpha.surface_shader', 'albedoMap': 'materials/dev/Grate.dds', 'normalMap': 'x_normal.dds', 'scale': '2'})
        with tempfile.TemporaryDirectory() as directory:
            file = Path(directory) / 'Materials' / 'Dev' / 'grate.DDS'
            file.parent.mkdir(parents=True)
            file.write_bytes(b'x')
            self.assertEqual(spark_materials.resolve('materials\\dev\\Grate.dds', [Path(directory) / 'missing', Path(directory)]), file)
            self.assertIsNone(spark_materials.resolve('materials/dev/other.dds', [directory]))

    def test_missing_material_is_a_visible_exception(self):
        with tempfile.TemporaryDirectory() as directory:
            results, imports, shaders, edits = spark_materials.convert(['materials/dev/gone.material'], [], Path(directory), 'Pkg', {})
            self.assertEqual(results[0]['quality'], 'missing colour')
            self.assertEqual(shaders[0], {'class': 'Engine.Shader', 'package': 'Pkg', 'name': 'SPM0000', 'properties': {'TwoSided': 'False', 'Diffuse': "Texture'Pkg.SPT0000'"}})
            data = Path(imports[0]['file']).read_bytes()
            self.assertEqual((data[:2], len(data)), (b'BM', 54 + 32 * 32 * 3))

    @unittest.skipIf(spark_materials.Image is None, 'Pillow is not installed')
    def test_textures_and_alpha(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / 'ns2'
            (root / 'materials/dev').mkdir(parents=True)
            spark_materials.Image.new('RGBA', (100, 64), (10, 200, 30, 255)).save(root / 'materials/dev/wall.dds', 'PNG')
            spark_materials.Image.new('RGBA', (64, 64), (10, 200, 30, 0)).save(root / 'materials/dev/grate.dds', 'PNG')
            (root / 'materials/dev/wall.material').write_text('shader = "shaders/Level.surface_shader"\nalbedoMap = "materials/dev/wall.dds"\nnormalMap = "materials/dev/wall_normal.dds"\n')
            (root / 'materials/dev/grate.material').write_text('shader = "shaders/Level_alpha.surface_shader"\nalbedoMap = "materials/dev/grate.dds"\n')
            results, imports, shaders, edits = spark_materials.convert(['materials/dev/wall.material', 'materials/dev/grate.material'], [root], Path(directory) / 'out', 'Pkg', {})
            self.assertEqual([r['quality'] for r in results.values()], ['source texture', 'source texture'])
            self.assertEqual((imports[0]['width'], imports[0]['height'], imports[0]['alpha']), (128, 64, False))
            self.assertTrue(imports[0]['file'].endswith('SPT0000.bmp') and imports[1]['file'].endswith('SPT0001.tga'))
            self.assertEqual(shaders[1]['properties']['OutputBlending'], 'OB_Masked')
            self.assertEqual(edits, [{'object': 'Pkg.SPT0001', 'properties': {'bAlphaTexture': 'True'}}])
            self.assertTrue(any('normalMap is not used' in n for n in results[0]['notes']))


class EntityTests(unittest.TestCase):
    def test_lights(self):
        parsed = spark_level.parse(room(entities=[
            entity('light_point', [prop('origin', 9, (1.0, 2.0, 3.0)), prop('color', 5, (1.0, 0.0, 0.0)), prop('distance', 9, (5.0,)), prop('intensity', 2, (4.0,))]),
            entity('light_spot', [prop('origin', 9, (0.0, 0.0, 0.0)), prop('angles', 7, (0.0, math.pi / 2, 0.0)), prop('distance', 9, (10.0,))]),
            entity('light_ambient', [prop('color', 5, (0.1, 0.1, 0.1))])]))
        actors, report = spark_entities.lights(parsed, options(), [0, 0, 0])
        self.assertEqual(len(actors), 2)
        point = actors[0]['properties']
        self.assertEqual(point['Location'], {'X': '100.0', 'Y': '300.0', 'Z': '200.0'})
        self.assertEqual((point['LightRadius'], point['EchelonRange'], point['LightHue'], point['LightSaturation'], point['LightBrightness']), ('20.0', '500.0', '0', '0', '64.0'))
        spot = actors[1]['properties']
        self.assertEqual((spot['LightEffect'], spot['Rotation']), ('LE_Spotlight', {'Pitch': '49152', 'Yaw': '0', 'Roll': '0'}))  # straight down
        self.assertIn('ZoneInfo', report[2]['note'])

    def test_prop_map_and_rotation(self):
        self.assertEqual(spark_entities.prop_rotator((0.0, 0.0, 0.0)), (0, 0, 0))
        # Spark yaw turns +Z towards +X; in Unreal that is +Y towards +X, a negative yaw.
        self.assertEqual(spark_entities.prop_rotator((0.0, 0.0, math.pi / 2)), (0, 49152, 0))
        parsed = spark_level.parse(room(entities=[entity('prop_static', [prop('origin', 9, (1.0, 0.0, 2.0)), prop('model', 4, 'models/props/Crate.model'), prop('scale', 2, (1.0, 2.0, 3.0))]),
                                                  entity('prop_dynamic', [prop('model', 4, 'models/props/door.model')])]))
        actors, manifest = spark_entities.props(parsed, options(), [10, 20, 30], {'models/props/crate.model': 'Stock.Crates.CrateA'})
        self.assertEqual(len(manifest), 2)
        self.assertEqual(len(actors), 1)
        self.assertEqual(actors[0]['properties']['DrawScale3D'], {'X': '1.0', 'Y': '3.0', 'Z': '2.0'})
        self.assertEqual(actors[0]['properties']['Location'], {'X': '110.0', 'Y': '220.0', 'Z': '30.0'})

    def test_hints_keep_gameplay_entities(self):
        parsed = spark_level.parse(room(entities=[entity('tech_point', [prop('origin', 9, (1.0, 0.0, 2.0)), prop('cameraHeight', 9, (10.0,))])]))
        self.assertEqual(spark_entities.hints(parsed, options(), [0, 0, 0]), [{'class': 'tech_point', 'at': [100.0, 200.0, 0.0], 'yaw': 90.0, 'properties': {'cameraHeight': 1000.0}}])


class PipelineTests(unittest.TestCase):
    def convert(self, directory, data, **extra):
        root = Path(directory)
        (root / 'map.level').write_bytes(data)
        (root / 'config.json').write_text(json.dumps({'level': str(root / 'map.level'), 'work': str(root / 'run'), 'package': 'Room_STM', **extra}))
        return pipeline.convert(root / 'config.json'), root / 'run'

    def test_end_to_end_jobs(self):
        with tempfile.TemporaryDirectory() as directory:
            data = room(modern=True, groups={7: 'CollisionGeometry'}, face_groups={7: [1]},
                        entities=[entity('light_point', [prop('origin', 9, (2.0, 2.0, 2.0)), prop('distance', 9, (5.0,))], modern=True)])
            summary, work = self.convert(directory, data)
            self.assertEqual((summary['meshes'], summary['collisionMeshes'], summary['triangles'], summary['lights']), (2, 1, 12, 1))
            self.assertEqual(summary['offsetUnreal'], [-192, -192, -144])
            build = json.loads((work / 'build-job.json').read_text())
            self.assertEqual(len(build['commands']), 2)
            self.assertTrue(all(c.startswith('TEXTURE IMPORT FILE="') and c.endswith(' PACKAGE=Room_STM MIPS=1') for c in build['commands']))
            self.assertEqual([c.split(' NAME=')[1] for c in build['meshCommands']], ['M0000 PACKAGE=Room_STM GROUP=Level', 'C0001 PACKAGE=Room_STM GROUP=Collision'])
            self.assertEqual(build['expected'], ['Room_STM.Level.M0000', 'Room_STM.Collision.C0001'])
            self.assertTrue(build['after'][0].startswith('OBJ SAVEPACKAGE PACKAGE=Room_STM FILE="'))
            job = json.loads((work / 'map-job.json').read_text())
            self.assertEqual(job['room'], 4096)
            self.assertEqual(job['expected'], ['MyLevel.Spark_M0000', 'MyLevel.Spark_C0001', 'MyLevel.SparkLight_0000'])
            self.assertEqual([c.split(' ')[0] + ' ' + c.split(' ')[1] for c in job['commands']], ['OBJ LOAD', 'MAP IMPORTADD', 'MAP IMPORTADD'])
            placed = (work / 'Placements.t3d').read_text()
            self.assertIn("Begin Actor Class=Engine.StaticMeshActor Name=Spark_C0001", placed)
            self.assertIn("    StaticMesh=StaticMesh'Room_STM.Collision.C0001'\n    DrawType=DT_StaticMesh\n    bHidden=True", placed)
            self.assertIn('Begin Actor Class=Engine.Light Name=SparkLight_0000\n    Location=(X=8.0,Y=8.0,Z=56.0)', (work / 'Lights.t3d').read_text())
            rows = json.loads((work / 'placement-inventory.json').read_text())
            self.assertEqual(set(rows[0]), {'actor', 'native_mesh', 'native_properties', 'source'})
            self.assertEqual(len(json.loads((work / 'material-exceptions.json').read_text())), 2)
            self.assertTrue((work / 'preview.obj').read_text().count('\nf ') == 12)

    def test_verify_matches_native_reports(self):
        with tempfile.TemporaryDirectory() as directory:
            _, work = self.convert(directory, room())
            rows = json.loads((work / 'placement-inventory.json').read_text())
            native = {r['actor']: {'Location': {k: float(v) for k, v in r['native_properties']['Location'].items()}, 'Rotation': {'Pitch': 0, 'Yaw': 0, 'Roll': 0},
                                   'DrawScale': 1.0, 'DrawScale3D': {'X': 1.0, 'Y': 1.0, 'Z': 1.0}, 'StaticMesh': r['native_mesh'], 'bHidden': False} for r in rows}
            (work / 'native-created.json').write_text(json.dumps(native))
            (work / 'native-reloaded.json').write_text(json.dumps(native))
            (work / 'worker/System').mkdir(parents=True)
            meshes = json.loads((work / 'delivery-inventory.json').read_text())
            (work / 'worker/System/native-imported-properties.json').write_text(json.dumps({m['native']: {'Materials': [{'Material': 'Room_STM.' + s} for s in m['material_slots']]} for m in meshes}))
            self.assertTrue(verify.verify(work, 'Room_STM')['passed'])
            native[rows[0]['actor']]['Location']['X'] += 16
            (work / 'native-reloaded.json').write_text(json.dumps(native))
            with self.assertRaises(AssertionError):
                verify.verify(work, 'Room_STM')

    def test_bad_package_and_far_geometry_refused(self):
        with tempfile.TemporaryDirectory() as directory:
            with self.assertRaisesRegex(ValueError, 'package'):
                root = Path(directory)
                (root / 'c.json').write_text(json.dumps({'level': 'x', 'work': str(root / 'w'), 'package': '9 bad'}))
                pipeline.convert(root / 'c.json')
        with tempfile.TemporaryDirectory() as directory:
            with self.assertRaisesRegex(RuntimeError, 'world limit'):
                self.convert(directory, room(), uuPerMetre=1000000.0)

    def test_real_levels(self):
        folder = os.environ.get('SPARK_TEST_LEVELS')
        if not folder:
            self.skipTest('SPARK_TEST_LEVELS is not set')
        for file in sorted(Path(folder).glob('*.level')):
            with self.subTest(level=file.name), tempfile.TemporaryDirectory() as directory:
                report = pipeline.inspect(file)
                self.assertGreater(report['triangles'], 0)
                summary, _ = self.convert(directory, file.read_bytes())
                self.assertGreaterEqual(summary['triangles'], report['triangles'] * 0.99)


if __name__ == '__main__':
    unittest.main()
