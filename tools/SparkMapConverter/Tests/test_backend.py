"""Regression checks that need no game installation. Levels are written here
in both the old (format 4) and the newer record layouts.

Set SPARK_TEST_LEVELS to a folder of real .level files to parse and convert
each of them as well, and SPARK_TEST_MODELS to a folder holding real .model
files (searched recursively) to read and convert each of those.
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
import spark_model
import spark_pose
import spark_skeletal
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


def parts(translation=(0, 0, 0), rotation=(0, 0, 0, 1), scale=(1, 1, 1)):
    return (*translation, *rotation, *scale, 0, 0, 0, 1, 1)


def about_z(angle):
    return (0.0, 0.0, math.sin(angle / 2), math.cos(angle / 2))


def model(vertices, triangles, materials=('models/props/crate.material',), sets=None, version=7, bones=(), animations=(), nodes=(), sequences=(), solids=()):
    """vertices: (position, normal, uv[, ((weight, slot), ...)]). sets: (material, first triangle, count[, bone list]);
    one set of everything by default. bones: (name, parent, parts). animations: (flags, frames, rate, {bone: [parts]}
    [, {bone: five (times, values) curves}]). nodes: tuples as stored. sequences: (name, node, seconds).
    solids: (name, bone, vertices, triangles)."""
    def vertex(position, normal, uv, weights=()):
        body = struct.pack('<14f', *position, *normal, 1, 0, 0, 0, 0, 1, *uv)
        flat = [x for pair in (list(weights) + [(0.0, 0)] * 4)[:4] for x in pair]
        return body + (struct.pack('<I', 0xFFFFFFFF) if version > 3 else b'') + struct.pack('<fIfIfIfI', *flat)
    sets = sets or [(0, 0, len(triangles))]
    data = b'MDL' + bytes([version])
    data += chunk(1, struct.pack('<I', len(vertices)) + b''.join(vertex(*v) for v in vertices))
    data += chunk(2, struct.pack('<I', len(triangles) * 3) + b''.join(struct.pack('<3I', *t) for t in triangles))
    data += chunk(3, struct.pack('<I', len(sets)) + b''.join(
        struct.pack('<4I', m, first, count, len(rest[0]) if rest else 0) + struct.pack(f'<{len(rest[0]) if rest else 0}I', *(rest[0] if rest else ())) for m, first, count, *rest in sets))
    data += chunk(6, struct.pack('<I', len(bones)) + b''.join(text(name) + struct.pack('<I', parent % 2 ** 32) + struct.pack('<15f', *p) for name, parent, p in bones))
    data += chunk(4, struct.pack('<I', len(materials)) + b''.join(text(m) for m in materials))
    if animations:
        body = struct.pack('<I', len(animations))
        for flags, frames, rate, tracks, *curves in animations:
            body += struct.pack('<2If', flags, frames, rate)
            if version > 5:
                body += struct.pack('<I', bool(curves))
                if curves:
                    body += struct.pack('<I', len(curves[0]))
                    for bone in sorted(curves[0]):
                        for times, values in curves[0][bone]:
                            body += struct.pack('<I', len(times)) + struct.pack(f'<{len(times)}f', *times) + b''.join(struct.pack(f'<{len(v)}f', *v) for v in values)
            body += struct.pack('<I', len(tracks)) + b''.join(struct.pack('<I', bone) + b''.join(struct.pack('<15f', *k) for k in keys) for bone, keys in tracks.items())
            body += struct.pack('<I', 1) + struct.pack('<I', 0) + text('start')
        data += chunk(7, body)
        data += chunk(8, struct.pack('<I', len(nodes)) + b''.join(struct.pack('<' + ''.join('f' if isinstance(x, float) else 'I' for x in node), *node) for node in nodes))
        data += chunk(9, struct.pack('<I', len(sequences)) + b''.join(text(name) + struct.pack('<If', node, seconds) for name, node, seconds in sequences))
        data += chunk(10, struct.pack('<I', 2) + text('aim_angle') + text('turn'))
    if solids:
        data += chunk(5, struct.pack('<I', len(solids)) + b''.join(
            text(name) + struct.pack('<I', bone % 2 ** 32) + struct.pack('<12f', 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0) + struct.pack('<f', 1.0)
            + struct.pack('<I', len(points)) + b''.join(struct.pack('<3f', *v) for v in points)
            + struct.pack('<I', len(faces)) + b''.join(struct.pack('<3I', *t) for t in faces) for name, bone, points, faces in solids))
    return data + chunk(17, struct.pack('<6f', 0, 0, 0, 1, 1, 1))


# A flag on a post: the lower edge rides the base bone, the upper edge the tip bone one metre up, which
# the "spin" animation turns about Z in quarter turns. The face set lists its bones tip first.
BACK = (0, 0, 1)
FLAG = [((0, 0, 0), BACK, (0, 1), ((1.0, 1),)), ((1, 0, 0), BACK, (1, 1), ((1.0, 1),)), ((0, 1, 0), BACK, (0, 0), ((1.0, 0),)), ((1, 1, 0), BACK, (1, 0), ((1.0, 0),))]
FLAG_TRIANGLES = [(0, 1, 2), (1, 3, 2)]
FLAG_BONES = [('base', -1, parts()), ('tip', 0, parts((0, 1, 0)))]
SPIN = (2, 3, 30.0, {1: [parts((0, 1, 0), about_z(a)) for a in (0, math.pi / 2, math.pi)]})
OFFSET = (1, 1, 30.0, {1: [parts()]})                    # relative: changes nothing
RAISE = (1, 1, 30.0, {1: [parts((0, 1, 0))]})            # relative: the tip one metre further up
QUARTER = (0, 1, 30.0, {1: [parts((0, 1, 0), about_z(math.pi / 2))]})
UPRIGHT = (0, 1, 30.0, {1: [parts((0, 1, 0))]})
# Nodes 0 to 4 play one animation each. 5 blends "nothing" into "raised" along aim_angle; 6 layers that on
# the spin; 7 blends two poses along turn; 8 does the same round a wrapping range.
FLAG_NODES = [(1, 0, 0), (1, 0, 1), (1, 0, 2), (1, 0, 3), (1, 0, 4), (2, 0, 0, 0.0, 360.0, 2, 0, 2), (3, 0, 2, 1, 5),
              (2, 0, 1, 0.0, 1.0, 2, 4, 3), (2, 1, 1, 0.0, 1.0, 2, 4, 3)]


def flag(version=7, **extra):
    """The flag with its spin, relative animations, blends, a layer of the two and a collision solid on the tip."""
    fields = dict(sets=[(0, 0, 2, (1, 0))], bones=FLAG_BONES, animations=[OFFSET, SPIN, RAISE, QUARTER, UPRIGHT], nodes=FLAG_NODES,
                  sequences=[('spin', 1, 0.1), ('aim', 6, 0.0), ('offset', 0, 0.0), ('turn', 7, 0.0), ('swing', 8, 0.0)],
                  solids=[('lid', 1, [(0, 0, 0), (1, 0, 0), (0, 0, 1)], [(0, 1, 2)])])
    fields.update(extra)
    return model(FLAG, FLAG_TRIANGLES, version=version, **fields)


# A lopsided wedge on the ground, so that turning or mirroring it shows: a floor
# quad facing up (smooth) and a wall facing +X with its own normals.
UP, EAST = (0, 1, 0), (1, 0, 0)
WEDGE = [((0, 0, 0), UP, (0, 0)), ((0, 0, 2), UP, (0, 1)), ((1, 0, 2), UP, (1, 1)), ((1, 0, 0), UP, (1, 0)),
         ((1, 0, 0), EAST, (0, 1)), ((1, 0, 2), EAST, (1, 1)), ((1, 0.5, 2), EAST, (1, 0)), ((1, 0.5, 0), EAST, (0, 0))]
WEDGE_TRIANGLES = [(0, 1, 2), (0, 2, 3), (4, 6, 5), (4, 7, 6)]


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


class ModelTests(unittest.TestCase):
    def native(self, mesh):
        """Triangles as the editor holds them after ASE import: Y restored, faces reversed with it."""
        return [[[mesh['vertices'][i][0], -mesh['vertices'][i][1], mesh['vertices'][i][2]] for i in (a, c, b)] for (a, b, c), _, _, _ in mesh['faces']]

    def test_both_vertex_layouts(self):
        for version in (3, 7):
            with self.subTest(version=version):
                parsed = spark_model.parse(model(WEDGE, WEDGE_TRIANGLES, ('a.material', 'b.material'), [(0, 0, 2), (1, 2, 2)], version=version))
                self.assertEqual((parsed.version, len(parsed.positions), parsed.triangles[3], parsed.materials, parsed.skinned), (version, 8, (4, 7, 6), ['a.material', 'b.material'], False))
                self.assertEqual((parsed.positions[6], parsed.normals[6], parsed.uvs[6]), ((1.0, 0.5, 2.0), (1.0, 0.0, 0.0), (1.0, 0.0)))
                self.assertEqual([(f.material, f.first, f.count) for f in parsed.face_sets], [(0, 0, 2), (1, 2, 2)])
                self.assertEqual(parsed.bounds, ((0.0, 0.0, 0.0), (1.0, 1.0, 1.0)))

    def test_unknown_layouts_are_refused(self):
        good = model(WEDGE, WEDGE_TRIANGLES)
        with self.assertRaisesRegex(spark_level.FormatError, 'MDL'):
            spark_model.parse(b'LVL\x04' + good[4:])
        with self.assertRaisesRegex(spark_level.FormatError, 'known layout'):
            spark_model.parse(b'MDL\x09' + chunk(1, struct.pack('<I', 2) + b'\0' * 200) + good[4 + 8 + 4 + 8 * 92:])
        with self.assertRaisesRegex(spark_level.FormatError, 'does not have'):
            spark_model.parse(model(WEDGE, [(0, 1, 99)]))
        with self.assertRaisesRegex(spark_level.FormatError, 'reaches past'):
            spark_model.parse(model(WEDGE, WEDGE_TRIANGLES, sets=[(0, 2, 5)]))
        with self.assertRaisesRegex(spark_level.FormatError, 'no Indices'):
            spark_model.parse(b'MDL\x07' + chunk(1, struct.pack('<I', 0)))

    def test_mesh_faces_the_way_its_normals_do(self):
        parsed = spark_model.parse(model(WEDGE, WEDGE_TRIANGLES))
        for mirror, signs in ((False, (1, 1, 1)), (False, (-1, 1, 1)), (False, (1, -1, -1)), (True, (1, 1, 1)), (True, (1, 1, -1))):
            with self.subTest(mirror=mirror, signs=signs):
                rows, dropped = build_meshes.model_rows(parsed, options(mirror=mirror), {0: 5}, signs)
                self.assertEqual((len(rows), dropped, {r[0] for r in rows}, {r[1] for r in rows}), (4, 0, {'prop'}, {5}))
                mesh = build_meshes.build_mesh(rows, [0, 0, 0], pivot=[0, 0, 0])
                self.assertEqual(mesh['pivot'], [0, 0, 0])
                east = -1 if (signs[0] < 0) != mirror else 1
                for triangle, want in zip(self.native(mesh), [(0, 0, signs[1])] * 2 + [(east, 0, 0)] * 2):
                    self.assertGreater(sum(n * w for n, w in zip(cross(*triangle), want)), 0)
        rows, _ = build_meshes.model_rows(parsed, options(), {0: 0})
        self.assertEqual(build_meshes.bounds(rows), [[0, 0, 0], [100, 200, 50]])  # Spark x, z, y in Unreal units
        self.assertEqual([uv for _, uv in rows[2][3]], [(0, 0.0), (1, 1.0), (1, 0.0)])  # V turned up for ASE

    def test_smoothing_follows_split_normals(self):
        parsed = spark_model.parse(model(WEDGE, WEDGE_TRIANGLES))
        groups, crowded = build_meshes.model_smoothing(parsed)
        self.assertEqual((groups[0], groups[2], crowded), (groups[1], groups[3], 0))
        self.assertNotEqual(groups[0], groups[2])

    def test_skeleton_and_animations_in_both_layouts(self):
        for version in (3, 7):
            with self.subTest(version=version):
                parsed = spark_model.parse(flag(version))
                self.assertEqual(parsed.warnings, [])
                self.assertEqual([(b.name, b.parent) for b in parsed.bones], [('base', -1), ('tip', 0)])
                self.assertEqual(parsed.weights, [((1.0, 0),), ((1.0, 0),), ((1.0, 1),), ((1.0, 1),)])   # slots resolved through the face set's list
                self.assertEqual([(a.flags, a.frames, a.rate, sorted(a.tracks), a.tags) for a in parsed.animations][:2], [(1, 1, 30.0, [1], [(0, 'start')]), (2, 3, 30.0, [1], [(0, 'start')])])
                self.assertEqual([(n.kind, n.flags, n.animation, n.parameter, n.high, n.children) for n in parsed.nodes][4:], [(1, 0, 4, -1, 0.0, ()), (2, 0, -1, 0, 360.0, (0, 2)), (3, 0, -1, -1, 0.0, (1, 5)), (2, 0, -1, 1, 1.0, (4, 3)), (2, 1, -1, 1, 1.0, (4, 3))])
                self.assertEqual((parsed.sequences[0][:2], parsed.blend_parameters, parsed.solids[0].name, parsed.solids[0].bone), (('spin', 1), ['aim_angle', 'turn'], 'lid', 1))
        # A skeleton that does not read leaves a usable static model.
        broken = spark_model.parse(model(FLAG, FLAG_TRIANGLES, sets=[(0, 0, 2, (5, 0))], bones=FLAG_BONES))
        self.assertEqual((broken.bones, broken.weights[0], len(broken.triangles)), ([], (), 2))
        self.assertIn('not read', broken.warnings[0])

    def test_pose_turns_what_the_bone_carries(self):
        parsed = spark_model.parse(flag())
        still, _ = spark_pose.pose(parsed, parsed.animations[1], 0)
        turned, normals = spark_pose.pose(parsed, parsed.animations[1], 1)
        for got, want in zip(still, parsed.positions):
            self.assertAlmostEqual(math.dist(got, want), 0, places=6)
        for got, want in zip(turned, [(0, 0, 0), (1, 0, 0), (0, 1, 0), (0, 2, 0)]):   # the far upper corner swings up over the post
            self.assertAlmostEqual(math.dist(got, want), 0, places=6)
        self.assertAlmostEqual(math.dist(normals[3], (0, 0, 1)), 0, places=6)
        self.assertEqual((spark_pose.find_sequence(parsed, 'SPIN'), spark_pose.find_sequence(parsed, 'aim'), spark_pose.find_sequence(parsed, 'missing')), (('spin', 1), ('aim', 6), None))
        # Scale rides down the chain: a base twice as wide carries the tip's corner twice as far.
        wide = spark_model.parse(flag(animations=[OFFSET, (2, 1, 30.0, {0: [parts(scale=(2, 1, 1))]}), RAISE, QUARTER, UPRIGHT]))
        self.assertAlmostEqual(math.dist(spark_pose.pose(wide, wide.animations[1], 0)[0][3], (2, 1, 0)), 0, places=6)

    def corner(self, parsed, clip, frame=0):
        """Where the flag's far upper corner is in a frame of a baked sequence."""
        return spark_pose.pose_parts(parsed, clip.frames[frame])[0][3]

    def test_layers_and_blends_are_played_into_keyframes(self):
        parsed = spark_model.parse(flag())
        spin = spark_pose.bake(parsed, 1)
        self.assertEqual((len(spin.frames), spin.rate, spin.looping, spin.notes, spin.animations), (3, 30.0, True, [], [1]))
        # The layer: the spin, with the relative blend on top. At aim_angle 0 the blend adds nothing.
        still = spark_pose.bake(parsed, 6)
        self.assertEqual((still.frames, still.looping, still.animations), (spin.frames, True, [1, 0]))
        self.assertIn("'aim_angle' is held at 0 (range 0 to 360)", still.notes[0])
        half = spark_pose.bake(parsed, 6, {'aim_angle': 180})   # half way to "raised": the tip half a metre up, still spinning
        self.assertEqual((len(half.frames), half.animations), (3, [1, 0, 2]))
        for frame, want in enumerate([(1, 1.5, 0), (0, 2.5, 0), (-1, 1.5, 0)]):
            self.assertAlmostEqual(math.dist(self.corner(parsed, half, frame), want), 0, places=6)
        self.assertAlmostEqual(math.dist(self.corner(parsed, spark_pose.bake(parsed, 6, {'aim_angle': 999}), 1), (0, 3, 0)), 0, places=6)   # held inside the range
        # A lone relative animation plays on the bind pose.
        alone = spark_pose.bake(parsed, 2)
        self.assertEqual(len(alone.frames), 1)
        self.assertAlmostEqual(math.dist(self.corner(parsed, alone), (1, 2, 0)), 0, places=6)
        # A blend of two poses turns the short way between them, at an even rate.
        for value, angle in ((0, 0), (0.5, 45), (1, 90), (-3, 0)):
            turned = spark_pose.bake(parsed, 7, {'turn': value})
            want = (math.cos(math.radians(angle)), 1 + math.sin(math.radians(angle)), 0)
            self.assertAlmostEqual(math.dist(self.corner(parsed, turned), want), 0, places=6)
        # A wrapping blend spreads its children round the range: the last leads back to the first.
        for value, angle in ((0, 0), (0.25, 45), (0.5, 90), (0.75, 45), (1.25, 45), (-0.25, 45)):
            swung = spark_pose.bake(parsed, 8, {'turn': value})
            want = (math.cos(math.radians(angle)), 1 + math.sin(math.radians(angle)), 0)
            self.assertAlmostEqual(math.dist(self.corner(parsed, swung), want), 0, places=6)
        self.assertEqual(spark_pose.blend_ranges(parsed), {'aim_angle': (0.0, 360.0), 'turn': (0.0, 1.0)})

    def test_layers_replace_bones_and_lengths_follow_the_lead(self):
        # A layer whose second child is a pose of its own takes over the bones that child moves; a blend of a
        # long and a short animation runs for the heavier one.
        slow = (0, 5, 10.0, {1: [parts((0, 1, 0), about_z(a * math.pi / 8)) for a in range(5)]})
        parsed = spark_model.parse(flag(animations=[OFFSET, SPIN, RAISE, QUARTER, slow], nodes=[(1, 0, 1), (1, 0, 3), (3, 0, 2, 0, 1), (1, 0, 4), (2, 0, 1, 0.0, 1.0, 2, 0, 3)],
                                        sequences=[('held', 2, 0.0), ('mixed', 4, 0.0)]))
        held = spark_pose.bake(parsed, 2)   # the spin's only moving bone is taken over, so nothing moves: one pose
        self.assertEqual((len(held.frames), held.looping), (1, False))
        self.assertAlmostEqual(math.dist(self.corner(parsed, held), (0, 2, 0)), 0, places=6)
        near, far = spark_pose.bake(parsed, 4, {'turn': 0.25}), spark_pose.bake(parsed, 4, {'turn': 0.75})
        self.assertEqual((len(near.frames), near.rate, near.looping, len(far.frames), far.rate, far.looping), (3, 30.0, True, 5, 10.0, False))
        self.assertIn('differ in length', near.notes[1])
        # A tenth of a second in, the spin has wrapped round to its quarter turn and the slow turn is at a
        # sixteenth; the blend stands three quarters of the way to the slow one.
        angle = math.radians(90 * 0.25 + 22.5 * 0.75)
        self.assertAlmostEqual(math.dist(self.corner(parsed, far, 1), (math.cos(angle), 1 + math.sin(angle), 0)), 0, places=6)

    def test_compressed_curves_are_sampled(self):
        curves = {0: [((), ())] * 5, 1: [((0.0,), ((0, 1, 0),)), ((), ()), ((), ()), ((0.0, 1 / 30), (about_z(0), about_z(math.pi / 2))), ((), ())]}
        parsed = spark_model.parse(flag(animations=[OFFSET, (2, 2, 30.0, {}, curves)]))
        self.assertEqual((parsed.warnings, sorted(parsed.animations[1].curves), parsed.animations[1].tracks), ([], [0, 1], {}))
        self.assertAlmostEqual(math.dist(spark_pose.pose(parsed, parsed.animations[1], 1)[0][3], (0, 2, 0)), 0, places=5)

    def test_solids_ride_their_bones(self):
        parsed = spark_model.parse(flag())
        worlds = spark_pose.world(parsed.bones, spark_pose.bind_locals(parsed))
        rows = build_meshes.solid_rows(parsed, options(), 0, (1, 1, 1), worlds)
        self.assertEqual(([c[0] for c in rows[0][3]], rows[0][0]), ([(0.0, 0.0, 100.0), (100.0, 0.0, 100.0), (0.0, 100.0, 100.0)], 'collision'))

    def native_pose(self, parsed, chosen, signs, frame):
        positions, _ = spark_pose.pose_parts(parsed, spark_pose.bake(parsed, 6, {'aim_angle': 90}).frames[frame])
        return [build_meshes.to_unreal(tuple(p[k] * signs[k] for k in range(3)), chosen) for p in positions]

    def test_skeletal_files_pose_as_spark_does(self):
        parsed = spark_model.parse(flag())
        for mirror, signs in ((False, (1, 1, 1)), (False, (-1, 1, 1)), (True, (1, 1, -1))):
            with self.subTest(mirror=mirror, signs=signs):
                chosen = options(mirror=mirror)
                built = spark_skeletal.build(parsed, chosen, signs, ['SPM0007'], [('spin', spark_pose.bake(parsed, 6, {'aim_angle': 90}))])
                mesh, moves = spark_skeletal.psk(built), spark_skeletal.psa(built)
                self.assertEqual([b[0] for b in built['bones']], ['SparkRoot', 'base', 'tip'])
                self.assertEqual([(b[1], b[2]) for b in built['bones']], [(1, 0), (1, 0), (0, 1)])   # children, parent
                self.assertEqual((built['materials'], built['notes'], built['animations'][0]['looping']), (['SPM0007'], [], True))
                chunks = spark_skeletal.read_chunks(mesh)
                self.assertEqual({k: v[1:] for k, v in chunks.items()}, {'ACTRHEAD': (0, 0), 'PNTS0000': (12, 4), 'VTXW0000': (16, 4), 'FACE0000': (12, 2),
                                                                         'MATT0000': (88, 1), 'REFSKELT': (120, 3), 'RAWWEIGHTS': (12, 4)})
                self.assertEqual({k: v[1:] for k, v in spark_skeletal.read_chunks(moves).items()}, {'ANIMHEAD': (0, 0), 'BONENAMES': (120, 3), 'ANIMINFO': (168, 1), 'ANIMKEYS': (32, 9)})
                points, faces = spark_skeletal.engine_pose(mesh)
                for got, want in zip(points, [build_meshes.to_unreal(tuple(p[k] * signs[k] for k in range(3)), chosen) for p in parsed.positions]):
                    self.assertAlmostEqual(math.dist(got, want), 0, places=3)
                # In Unreal axes a face's corners turn so that their cross product points out of it.
                out = build_meshes.to_unreal(tuple(BACK[k] * signs[k] for k in range(3)), chosen)
                for face in faces:
                    self.assertGreater(sum(n * o for n, o in zip(cross(*(points[i] for i in face)), out)), 0)
                for frame in range(3):
                    posed, _ = spark_skeletal.engine_pose(mesh, moves, 'spin', frame)
                    for got, want in zip(posed, self.native_pose(parsed, chosen, signs, frame)):
                        self.assertAlmostEqual(math.dist(got, want), 0, places=3)
        self.assertEqual(struct.unpack_from('<2f', mesh, spark_skeletal.read_chunks(mesh)['VTXW0000'][0] + 4), (0.0, 1.0))   # V as Spark stores it
        with self.assertRaisesRegex(ValueError, 'no bones'):
            spark_skeletal.build(spark_model.parse(model(WEDGE, WEDGE_TRIANGLES)), options(), (1, 1, 1), ['S'], [])
        stretched = spark_model.parse(flag(animations=[OFFSET, (2, 1, 30.0, {0: [parts(scale=(2, 1, 1))]}), RAISE, QUARTER, UPRIGHT]))
        self.assertIn('scale', spark_skeletal.build(stretched, options(), (1, 1, 1), ['S'], [('spin', spark_pose.bake(stretched, 1))])['notes'][0])

    def test_real_models(self):
        folder = os.environ.get('SPARK_TEST_MODELS')
        if not folder:
            self.skipTest('SPARK_TEST_MODELS is not set')
        for file in sorted(Path(folder).rglob('*.model')):
            with self.subTest(model=file.name):
                parsed = spark_model.load(file)
                rows, dropped = build_meshes.model_rows(parsed, options(), {i: i for i in range(len(parsed.materials))})
                self.assertGreater(len(rows), 0)
                self.assertLess(dropped, len(parsed.triangles) * 0.05)
                agree = 0
                for a, b, c in parsed.triangles:
                    normal = cross(*(parsed.positions[i] for i in (a, b, c)))
                    agree += sum(n * sum(parsed.normals[i][k] for i in (a, b, c)) for k, n in enumerate(normal)) > 0
                self.assertGreater(agree, len(parsed.triangles) * 0.9)  # stored winding is the visible side
                self.assertIn('*MESH_NUMFACES %d' % len(rows), build_meshes.ase('P', build_meshes.build_mesh(rows, [0, 0, 0], pivot=[0, 0, 0]), ['S'] * len(parsed.materials)))
                self.assertEqual(parsed.warnings, [])
                whole = [(name, spark_pose.bake(parsed, node, {name: (low + high) / 2 for name, (low, high) in spark_pose.blend_ranges(parsed).items()}))
                         for name, node, _ in parsed.sequences[:3]]
                if not whole:
                    continue
                built = spark_skeletal.build(parsed, options(), (1, 1, 1), ['S'] * len(parsed.materials), whole)
                mesh, moves = spark_skeletal.psk(built), spark_skeletal.psa(built)
                for name, clip in whole:
                    frame = len(clip.frames) // 2
                    posed, _ = spark_skeletal.engine_pose(mesh, moves, name, frame)
                    want = [build_meshes.to_unreal(p, options()) for p in spark_pose.pose_parts(parsed, clip.frames[frame])[0]]
                    if not built['notes']:   # with no bone scale in play, the files pose exactly as Spark does
                        self.assertLess(max(math.dist(a, b) for a, b in zip(posed, want)), 0.05)


class MaterialTests(unittest.TestCase):
    def test_early_xml_material(self):
        fields = spark_materials.parse_material('<material>\n <maps>\n  <map type="texture" value="models/a/a.dds" />\n  <map type="bump" value="models/a/a_bump.dds" />\n </maps>\n</material>')
        self.assertEqual(fields, {'albedoMap': 'models/a/a.dds', 'normalMap': 'models/a/a_bump.dds'})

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

    def test_prop_rotator_matches_the_spark_transform(self):
        # A point of the mesh, placed by the actor the converter writes, lands where Spark puts it.
        point, origin = (0.3, 1.1, -0.7), (2.0, 1.0, 3.0)
        for mirror in (False, True):
            for angles in ((0.0, 0.0, 0.0), (0.0, 0.0, 1.0), (0.0, 0.6, 0.0), (0.4, 0.0, 0.0), (0.5, -0.7, 2.2), (-1.2, 0.3, -2.9)):
                for scale in ((1.0, 1.0, 1.0), (2.0, 0.5, 3.0), (-1.0, 1.0, 2.0)):
                    with self.subTest(mirror=mirror, angles=angles, scale=scale):
                        chosen = options(mirror=mirror)
                        m = spark_entities._matrix(*angles)
                        scaled = [point[k] * scale[k] for k in range(3)]
                        want = build_meshes.to_unreal([origin[i] + sum(m[i][k] * scaled[k] for k in range(3)) for i in range(3)], chosen)
                        parsed = spark_level.parse(room(entities=[entity('prop_static', [prop('origin', 9, origin), prop('angles', 7, angles), prop('scale', 2, scale), prop('model', 4, 'a.model')])]))
                        signs = []
                        actors, _ = spark_entities.props(parsed, chosen, [0, 0, 0], {}, lambda name, s, animation: signs.append(s) or {'mesh': 'P.Props.A'})
                        local = build_meshes.to_unreal([point[k] * signs[0][k] for k in range(3)], chosen)
                        moved = spark_entities.transform_rows([('prop', 0, 1, [(local, (0, 0))])], actors[0]['properties'], [0, 0, 0])[0][3][0][0]
                        for got, expected in zip(moved, want):
                            self.assertAlmostEqual(got, expected, delta=0.05)  # rotators are 1/65536 of a turn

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

    def test_props_are_converted_and_placed(self):
        with tempfile.TemporaryDirectory() as directory:
            ns2 = Path(directory) / 'ns2'
            (ns2 / 'models/props').mkdir(parents=True)
            (ns2 / 'models/props/Crate.model').write_bytes(model(WEDGE, WEDGE_TRIANGLES, ('materials/dev/wall.material', 'models/props/crate.material'), [(0, 0, 2), (1, 2, 2)]))
            (ns2 / 'models/props/broken.model').write_bytes(b'MDL\x07' + chunk(1, struct.pack('<I', 1) + b'\0' * 10))
            crate = [prop('model', 4, 'models/props/crate.model'), prop('origin', 9, (2.0, 0.0, 2.0))]
            data = room(entities=[entity('prop_static', crate + [prop('angles', 7, (0.0, 0.0, math.pi / 2))]),
                                  entity('prop_static', crate + [prop('scale', 2, (2.0, 1.0, 1.0))]),
                                  entity('prop_dynamic', crate + [prop('scale', 2, (-1.0, 1.0, 1.0))]),
                                  entity('prop_static', [prop('model', 4, 'models/props/broken.model')]),
                                  entity('prop_static', [prop('model', 4, 'models/props/gone.model')]),
                                  entity('prop_static', [prop('model', 4, 'models/props/stock.model')])])
            (Path(directory) / 'map.json').write_text(json.dumps({'models/props/stock.model': {'mesh': 'Stock.Crates.CrateA', 'scale': 2}}))
            summary, work = self.convert(directory, data, ns2Roots=[str(ns2)], propMap=str(Path(directory) / 'map.json'))
            self.assertEqual((summary['meshes'], summary['triangles'], summary['props'], summary['propsPlaced'], summary['propMeshes'], summary['propTrianglesPlaced']), (3, 12, 6, 4, 2, 12))
            self.assertEqual(summary['materials'], 3)  # the wall is shared by the level and the crate
            self.assertEqual(set(summary['propModelsNotPlaced']), {'models/props/broken.model', 'models/props/gone.model'})
            self.assertIn('could not be read', summary['propModelsNotPlaced']['models/props/broken.model']['reason'])
            self.assertIn('not found', summary['propModelsNotPlaced']['models/props/gone.model']['reason'])
            build = json.loads((work / 'build-job.json').read_text())
            self.assertEqual([c.split(' NAME=')[1] for c in build['meshCommands'][1:]], ['P0000_crate PACKAGE=Room_STM GROUP=Props', 'P0001_crate_mnpp PACKAGE=Room_STM GROUP=Props'])
            self.assertEqual(build['expected'][1:], ['Room_STM.Props.P0000_crate', 'Room_STM.Props.P0001_crate_mnpp'])
            ase = (work / 'assets/ase/P0000_crate.ase').read_text()
            self.assertEqual(re.findall(r'\*BITMAP "(\w+)\.tga"', ase), ['SPM0001', 'SPM0002'])
            self.assertEqual(re.findall(r'\*MESH_VERTEX\s+5\s+(\S+)\s+(\S+)\s+(\S+)', ase), [('100', '0', '50')])
            job = json.loads((work / 'map-job.json').read_text())
            self.assertEqual(job['expected'], ['MyLevel.Spark_M0000'] + [f'MyLevel.SparkProp_000{i}' for i in range(4)])
            placed = (work / 'Placements.t3d').read_text()
            self.assertIn("Name=SparkProp_0000\n    Location=(X=8.0,Y=8.0,Z=-144.0)\n    Rotation=(Pitch=0,Yaw=49152,Roll=0)", placed)
            self.assertIn("DrawScale3D=(X=1.0,Y=1.0,Z=1.0)\n    StaticMesh=StaticMesh'Room_STM.Props.P0001_crate_mnpp'", placed)
            self.assertIn("DrawScale3D=(X=2.0,Y=2.0,Z=2.0)\n    StaticMesh=StaticMesh'Stock.Crates.CrateA'", placed)
            manifest = json.loads((work / 'props-manifest.json').read_text())
            self.assertEqual([row.get('via') for row in manifest], ['converted', 'converted', 'converted', None, None, 'propMap'])
            self.assertEqual(len(json.loads((work / 'placement-inventory.json').read_text())), 5)
            self.assertEqual((work / 'preview.obj').read_text().count('\nf '), 24)
            self.assertEqual(pipeline.inspect(Path(directory) / 'map.level', [ns2])['models'][0],
                             {'model': 'models/props/crate.model', 'placements': 3, 'found': True, 'formatVersion': 7, 'triangles': 4,
                              'materials': ['materials/dev/wall.material', 'models/props/crate.material'], 'bones': 0, 'sequences': [], 'collisionSolids': 0})
            summary, work = self.convert(directory, data, ns2Roots=[str(ns2)], props=False)
            self.assertEqual((summary['meshes'], summary['propsPlaced']), (1, 0))

    def test_animated_props(self):
        with tempfile.TemporaryDirectory() as directory:
            ns2 = Path(directory) / 'ns2'
            (ns2 / 'models/props').mkdir(parents=True)
            (ns2 / 'models/props/flag.model').write_bytes(flag())
            (ns2 / 'models/props/skin.model').write_bytes(model(FLAG, FLAG_TRIANGLES, sets=[(0, 0, 2, (1, 0))], bones=FLAG_BONES) + chunk(19, text('models/props/flag.model')))
            def dynamic(name, animation, *more):
                return entity('prop_dynamic', [prop('model', 4, f'models/props/{name}.model'), prop('origin', 9, (2.0, 0.0, 2.0)), prop('animation', 0, animation), *more])
            data = room(entities=[dynamic('flag', 'spin'), dynamic('flag', 'Spin', prop('scale', 2, (1.0, -1.0, 1.0)), prop('collidable', 1, (0,))),
                                  dynamic('flag', 'aim'), dynamic('flag', 'nothing'), dynamic('flag', ''), dynamic('skin', 'spin'),
                                  entity('prop_static', [prop('model', 4, 'models/props/flag.model'), prop('collidable', 1, (0,))])])
            summary, work = self.convert(directory, data, ns2Roots=[str(ns2)])
            self.assertEqual((summary['props'], summary['propsPlaced'], summary['propsAnimated'], summary['skeletalMeshes'], summary['propMeshes'], summary['propCollisionMeshes'], summary['animPackage']),
                             (7, 7, 4, 3, 1, 2, 'Room_ANM'))
            manifest = json.loads((work / 'props-manifest.json').read_text())
            self.assertEqual([row['via'] for row in manifest], ['skeletal', 'skeletal', 'skeletal', 'converted', 'converted', 'skeletal', 'converted'])
            self.assertEqual([row.get('native_mesh') for row in manifest][:4], ['Room_ANM.A0000_flag', 'Room_ANM.A0001_flag_mpnp', 'Room_ANM.A0000_flag', 'Room_STM.Props.P0000_flag'])
            self.assertTrue(any("'aim_angle' is held at 0" in note for note in manifest[2]['notes']) and any("no animation 'nothing'" in note for note in manifest[3]['notes']))
            self.assertEqual(('collision' in manifest[0], 'collision' in manifest[1], manifest[1]['collidable']), (True, False, False))
            skeletal = json.loads((work / 'skeletal-inventory.json').read_text())
            self.assertEqual([(m['name'], m['animation'], m['bones'], [q['name'] for q in m['sequences']], m['material_slots']) for m in skeletal],
                             [('A0000_flag', 'Room_ANM.A0000_flag_Anims', 3, ['spin', 'aim'], ['SPM0002']), ('A0001_flag_mpnp', 'Room_ANM.A0001_flag_mpnp_Anims', 3, ['spin'], ['SPM0002']),
                              ('A0002_skin', 'Room_ANM.A0002_skin_Anims', 3, ['spin'], ['SPM0002'])])
            job = json.loads((work / 'anim-job.json').read_text())
            self.assertTrue(job['commands'][0].startswith('OBJ LOAD FILE="') and job['commands'][0].endswith('Room_STM.usx"'))
            self.assertEqual(len(job['commands']), 1)
            self.assertTrue(job['animCommands'][0].endswith('A0000_flag.psk" PACKAGE="Room_ANM" NAME="A0000_flag" YAW=0 PITCH=0 ROLL=0'))
            self.assertTrue(job['animCommands'][3].endswith('A0000_flag.psa" PACKAGE="Room_ANM" NAME="A0000_flag_Anims" YAW=0 PITCH=0 ROLL=0'))
            self.assertEqual(job['defaultAnimations'][0], {'mesh': 'Room_ANM.A0000_flag', 'animation': 'Room_ANM.A0000_flag_Anims'})
            self.assertTrue(job['after'][0].startswith('OBJ SAVEPACKAGE PACKAGE=Room_ANM FILE="') and job['after'][0].endswith('Room_ANM.ukx"'))
            self.assertEqual(len(job['expected']), 6)
            posed, _ = spark_skeletal.engine_pose((work / 'assets/skeletal/A0000_flag.psk').read_bytes(), (work / 'assets/skeletal/A0000_flag.psa').read_bytes(), 'spin', 1)
            self.assertAlmostEqual(math.dist(posed[3], (0, 0, 200)), 0, places=3)
            map_job = json.loads((work / 'map-job.json').read_text())
            self.assertEqual([c.split(' FILE=')[0] for c in map_job['commands']], ['OBJ LOAD', 'OBJ LOAD', 'MAP IMPORTADD'])
            self.assertIn('MyLevel.SparkProp_0000_Collision', map_job['expected'])
            self.assertIn('Mesh', map_job['inspectFields'])
            reload = json.loads((work / 'reload-job.json').read_text())
            self.assertEqual([c.split(' FILE=')[0] for c in reload['commands']], ['OBJ LOAD', 'OBJ LOAD', 'MAP LOAD'])
            placed = (work / 'Placements.t3d').read_text()
            self.assertIn("Begin Actor Class=SBase.SAnimatedMesh Name=SparkProp_0000\n    Location=(X=8.0,Y=8.0,Z=-144.0)\n    Rotation=(Pitch=0,Yaw=0,Roll=0)\n    DrawScale=1\n"
                          "    DrawScale3D=(X=1.0,Y=1.0,Z=1.0)\n    Mesh=SkeletalMesh'Room_ANM.A0000_flag'\n    DrawType=DT_Mesh\n    bHidden=False\n"
                          "    Animations(0)=spin\n    LoopStatus_0forInfinite(0)=0\n    bAutoStart=True\nEnd Actor", placed)
            self.assertIn("Name=SparkProp_0000_Collision", placed)
            self.assertIn("StaticMesh=StaticMesh'Room_STM.Collision.PC0000_flag'\n    DrawType=DT_StaticMesh\n    bHidden=True", placed)
            self.assertNotIn('SparkProp_0001_Collision', placed)
            self.assertIn("StaticMesh=StaticMesh'Room_STM.Props.P0000_flag'\n    DrawType=DT_StaticMesh\n    bHidden=False\n    bCollideActors=False\n    bBlockActors=False\n    bBlockPlayers=False", placed)
            self.assertEqual((work / 'preview.obj').read_text().count('\nf '), 12 + 7 * 2)
            report = pipeline.inspect(Path(directory) / 'map.level', [ns2])['models']
            self.assertEqual((report[0]['bones'], report[0]['sequences'], report[0]['collisionSolids'], report[1]['animationModel']), (2, ['spin', 'aim', 'offset', 'turn', 'swing'], 1, 'models/props/flag.model'))
            self.assertEqual(report[0]['blendParameters'], {'aim_angle': [0.0, 360.0], 'turn': [0.0, 1.0]})
            # Blend parameters are chosen in the config, for every model or for one: here the layered sequence is
            # baked with the flag fully raised, a metre up in every frame, while the borrowing model keeps 0.
            summary, work = self.convert(directory, data, ns2Roots=[str(ns2)], blendParameters={'aim_angle': 0, 'Models/Props/flag.model': {'AIM_ANGLE': 360}})
            files = [(work / f'assets/skeletal/A0000_flag.{kind}').read_bytes() for kind in ('psk', 'psa')]
            self.assertAlmostEqual(math.dist(spark_skeletal.engine_pose(*files, 'aim', 1)[0][3], (0, 0, 300)), 0, places=3)
            self.assertAlmostEqual(math.dist(spark_skeletal.engine_pose(*files, 'spin', 1)[0][3], (0, 0, 200)), 0, places=3)
            self.assertTrue(any("'aim_angle' is held at 360" in note for note in json.loads((work / 'props-manifest.json').read_text())[2]['notes']))
            # Without skeletal meshes, an animated prop is a static mesh held in the sequence's first frame; props
            # whose poses are the same share a mesh, here everything that starts in the bind pose.
            summary, work = self.convert(directory, data, ns2Roots=[str(ns2)], animatedProps=False, blendParameters={'models/props/flag.model': {'aim_angle': 360}})
            self.assertEqual((summary['propsAnimated'], summary['skeletalMeshes'], summary['animPackage'], (work / 'anim-job.json').exists()), (0, 0, None, False))
            held = json.loads((work / 'delivery-inventory.json').read_text())[1:]
            self.assertEqual([m['name'] for m in held], ['P0000_flag', 'P0001_flag_mpnp', 'P0002_flag_aim', 'P0003_skin'])
            self.assertEqual((held[0]['bounds'][1][2], held[2]['bounds'][1][2], held[2]['heldAnimation']), (100.0, 200.0, 'aim'))
            with self.assertRaisesRegex(ValueError, 'animPackage'):
                self.convert(directory, data, ns2Roots=[str(ns2)], animPackage='Room_STM')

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

    def test_verify_reports_unlinked_skeletal_meshes(self):
        with tempfile.TemporaryDirectory() as directory:
            ns2 = Path(directory) / 'ns2'
            (ns2 / 'models').mkdir(parents=True)
            (ns2 / 'models/flag.model').write_bytes(flag())
            data = room(entities=[entity('prop_dynamic', [prop('model', 4, 'models/flag.model'), prop('animation', 0, 'spin')])])
            _, work = self.convert(directory, data, ns2Roots=[str(ns2)])
            rows = json.loads((work / 'placement-inventory.json').read_text())
            def held(r):
                q = r['native_properties']
                out = {'Location': {k: float(v) for k, v in q['Location'].items()}, 'Rotation': {'Pitch': 0, 'Yaw': 0, 'Roll': 0}, 'DrawScale': 1.0,
                       'DrawScale3D': {'X': 1.0, 'Y': 1.0, 'Z': 1.0}, 'bHidden': q['bHidden'] == 'True', 'StaticMesh': None, 'Mesh': None}
                out['Mesh' if 'Mesh' in q else 'StaticMesh'] = r['native_mesh']
                return out
            native = {r['actor']: held(r) for r in rows}
            self.assertEqual([r['source']['kind'] for r in rows], ['visible', 'animated prop', 'prop collision'])
            (work / 'native-created.json').write_text(json.dumps(native))
            (work / 'native-reloaded.json').write_text(json.dumps(native))
            (work / 'worker/System').mkdir(parents=True)
            meshes = json.loads((work / 'delivery-inventory.json').read_text())
            (work / 'worker/System/native-imported-properties.json').write_text(json.dumps({m['native']: {'Materials': [{'Material': 'Room_STM.' + s} for s in m['material_slots']]} for m in meshes}))
            result = verify.verify(work, 'Room_STM')   # a worker that links nothing: the run passes and says what to do by hand
            self.assertEqual((result['passed'], result['skeletalMeshesNotLinked']), (True, ['Room_ANM.A0000_flag']))
            self.assertIn('Use Current', result['action'])
            (work / 'worker/System/native-animation-links.json').write_text(json.dumps({'offset': 0, 'links': {'Room_ANM.A0000_flag': None}}))
            self.assertEqual(verify.verify(work, 'Room_STM')['skeletalMeshesNotLinked'], ['Room_ANM.A0000_flag'])
            (work / 'worker/System/native-animation-links.json').write_text(json.dumps({'offset': 400, 'links': {'room_anm.A0000_flag': 'Room_ANM.A0000_flag_Anims'}}))
            result = verify.verify(work, 'Room_STM')
            self.assertEqual((result['skeletalMeshes'], result['skeletalMeshesNotLinked'], 'action' in result), (1, [], False))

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
