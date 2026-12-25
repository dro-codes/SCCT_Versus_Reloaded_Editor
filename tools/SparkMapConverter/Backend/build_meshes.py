"""Spark level geometry as SCCT static meshes.

Spark geometry is a soup of textured faces, not CSG solids, so it cannot
become BSP brushes. It is cut into static meshes on a grid instead (the same
delivery the R6V converter uses), each written as an ASE file for
STATICMESH IMPORT and placed by a StaticMeshActor at its pivot.

Axes. Spark is right-handed, Y up, in metres. Unreal X, Y, Z are Spark
x, z, y times uuPerMetre (the convention the OBJ importer uses for Y-up
files). SCCT's ASE importer flips Y, so an ASE file holds (x, -z, y): a
rotation of the Spark frame, which keeps Spark's triangle order (its normal
points at the visible side) as the counter-clockwise front face a 3ds Max
ASE has.
"""
import math
from collections import defaultdict

import spark_uv
import triangulate

HIDDEN_GROUPS = {'occlusiongeometry': 'occlusion', 'collisiongeometry': 'collision', 'pathinglayer': 'pathing',
                 'autopathing': 'pathing', 'seasons': None}


def to_unreal(position, options):
    """A Spark position (metres) in Unreal units, before the map offset."""
    k = options['uuPerMetre']
    x = -position[0] if options.get('mirror') else position[0]
    return (x * k, position[2] * k, position[1] * k)


def classify_faces(level):
    """Per face: 'visible', 'collision' (invisible blocker) or a reason it is left out."""
    kinds = ['visible'] * len(level.faces)
    for ident, faces in level.face_groups.items():
        name = level.groups.get(ident, '').replace(' ', '').lower()
        kind = HIDDEN_GROUPS.get(name)
        if kind:
            for index in faces:
                if index < len(kinds):
                    kinds[index] = kind
    return kinds


def smoothing_groups(level):
    """A smoothing bit per face: faces joined by smooth edges share one, and
    faces that merely touch get different ones, so flat geometry stays faceted
    whichever way the importer reads group 0."""
    parent = list(range(len(level.faces)))

    def find(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i
    by_edge = defaultdict(list)
    by_vertex = defaultdict(set)
    for index, face in enumerate(level.faces):
        for loop in face.loops:
            for _, edge in loop:
                by_edge[edge].append(index)
                by_vertex[level.edges[edge][0]].add(index)
                by_vertex[level.edges[edge][1]].add(index)
    for edge, faces in by_edge.items():
        if level.edges[edge][2]:
            for other in faces[1:]:
                parent[find(other)] = find(faces[0])
    neighbours = defaultdict(set)
    for faces in by_vertex.values():
        roots = {find(i) for i in faces}
        for r in roots:
            neighbours[r] |= roots - {r}
    return _colour(parent, neighbours, len(level.faces))


def collect(level, options):
    """Triangles in Unreal space: (kind, material, smoothing, [(position, uv) x3])."""
    kinds = classify_faces(level)
    smoothing, crowded = smoothing_groups(level)
    report = defaultdict(int)
    if crowded:
        report['smoothing_conflicts'] = crowded
    rows = []
    flip = bool(options.get('mirror')) != bool(options.get('flipWinding'))
    for index, face in enumerate(level.faces):
        kind = kinds[index]
        if kind not in ('visible', 'collision'):
            report['faces_left_out_' + kind] += 1
            continue
        triangles = face.triangles if face.triangles is not None else triangulate.triangulate(level, face)
        project = spark_uv.face_projector(level, face)
        if project is None or not triangles:
            report['degenerate_faces'] += 1
            continue
        corners = sorted({i for t in triangles for i in t})
        uvs = {i: project(level.vertices[i]) for i in corners}
        # Whole repeats are dropped per face: textures tile, and small numbers keep their precision.
        du, dv = math.floor(min(u for u, _ in uvs.values())), math.floor(min(v for _, v in uvs.values()))
        for a, b, c in triangles:
            if flip:
                b, c = c, b
            points = [to_unreal(level.vertices[i], options) for i in (a, b, c)]
            e1 = [points[1][k] - points[0][k] for k in range(3)]
            e2 = [points[2][k] - points[0][k] for k in range(3)]
            n = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0])
            if n[0] * n[0] + n[1] * n[1] + n[2] * n[2] < 1e-6:
                report['degenerate_triangles'] += 1
                continue
            rows.append((kind, face.material, smoothing[index], [(points[k], (uvs[i][0] - du, uvs[i][1] - dv)) for k, i in enumerate((a, b, c))]))
    return rows, dict(report)


def _colour(parent, neighbours, count):
    """A smoothing bit per item: one per joined set, different from the sets it touches."""
    def find(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i
    colour, crowded = {}, 0
    for root in sorted({find(i) for i in range(count)}):
        used = {colour[n] for n in neighbours.get(root, ()) if n in colour}
        free = next((c for c in range(32) if c not in used), None)
        if free is None:
            free, crowded = root % 32, crowded + 1
        colour[root] = free
    return [1 << colour[find(i)] for i in range(count)], crowded


def model_smoothing(model):
    """A smoothing bit per triangle of a model. A model splits a vertex where
    its normals differ, so triangles that share a position and a normal are
    smooth with each other, and triangles that share only the position are
    not (a texture seam shares both, and stays smooth)."""
    parent = list(range(len(model.triangles)))

    def find(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i
    smooth, place = defaultdict(list), defaultdict(set)
    for index, triangle in enumerate(model.triangles):
        for vertex in triangle:
            position = tuple(round(c, 4) for c in model.positions[vertex])
            smooth[position + tuple(round(c, 2) for c in model.normals[vertex])].append(index)
            place[position].add(index)
    for members in smooth.values():
        for other in members[1:]:
            parent[find(other)] = find(members[0])
    neighbours = defaultdict(set)
    for members in place.values():
        roots = {find(i) for i in members}
        for r in roots:
            neighbours[r] |= roots - {r}
    return _colour(parent, neighbours, len(model.triangles))


def model_rows(model, options, material_index, signs=(1, 1, 1), positions=None):
    """A model's triangles as rows for build_mesh, in Unreal axes about the
    model's origin. material_index maps a model material number to the
    converter's; signs mirrors the model along its Spark axes, for props
    placed with a negative scale; positions replaces the model's vertex
    positions, for a posed model."""
    positions = model.positions if positions is None else positions
    smoothing, _ = model_smoothing(model)
    flip = (bool(options.get('mirror')) != bool(options.get('flipWinding'))) != (sum(s < 0 for s in signs) % 2 == 1)
    by_triangle = {}
    for face_set in model.face_sets:
        for index in range(face_set.first, face_set.first + face_set.count):
            by_triangle[index] = face_set.material
    rows, dropped = [], 0
    for index, (a, b, c) in enumerate(model.triangles):
        if index not in by_triangle:
            dropped += 1
            continue
        if flip:
            b, c = c, b
        corners = []
        for vertex in (a, b, c):
            p = positions[vertex]
            u, v = model.uvs[vertex]
            corners.append((to_unreal((p[0] * signs[0], p[1] * signs[1], p[2] * signs[2]), options), (u, 1.0 - v)))
        e1 = [corners[1][0][k] - corners[0][0][k] for k in range(3)]
        e2 = [corners[2][0][k] - corners[0][0][k] for k in range(3)]
        n = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0])
        if n[0] * n[0] + n[1] * n[1] + n[2] * n[2] < 1e-8:
            dropped += 1
            continue
        rows.append(('prop', material_index[by_triangle[index]], smoothing[index], corners))
    return rows, dropped


def solid_rows(model, options, material, signs=(1, 1, 1), worlds=None):
    """A model's collision solids as rows, in Unreal axes about the model's
    origin. A solid rides a bone: worlds are the bones' model-space
    transforms (spark_pose.world), needed when any solid names one."""
    import spark_pose
    flip = (bool(options.get('mirror')) != bool(options.get('flipWinding'))) != (sum(s < 0 for s in signs) % 2 == 1)
    rows = []
    for solid in model.solids:
        c = solid.coords
        place = (c[0], c[3], c[6], c[9], c[1], c[4], c[7], c[10], c[2], c[5], c[8], c[11])   # axes are the columns
        if solid.bone >= 0 and worlds and solid.bone < len(worlds):
            place = spark_pose.compose(worlds[solid.bone], place)
        points = [spark_pose.apply(place, v) for v in solid.vertices]
        for a, b, c2 in solid.triangles:
            if flip:
                b, c2 = c2, b
            corners = [(to_unreal((points[i][0] * signs[0], points[i][1] * signs[1], points[i][2] * signs[2]), options), (0.0, 0.0)) for i in (a, b, c2)]
            e1 = [corners[1][0][k] - corners[0][0][k] for k in range(3)]
            e2 = [corners[2][0][k] - corners[0][0][k] for k in range(3)]
            n = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0])
            if n[0] * n[0] + n[1] * n[1] + n[2] * n[2] >= 1e-8:
                rows.append(('collision', material, 1, corners))
    return rows


def chunks(rows, options):
    """Split triangles into lists a mesh can hold: halved along the longest
    axis until each has at most maxTriangles and spans at most meshSpan units,
    so a sparse level makes few meshes and a dense one stays cullable."""
    span, limit = options['meshSpan'], options['maxTriangles']
    out = []

    def split(kind, part):
        centres = [[sum(corner[0][k] for corner in row[3]) / 3 for k in range(3)] for row in part]
        sizes = [max(c[k] for c in centres) - min(c[k] for c in centres) for k in range(3)]
        axis = max(range(3), key=lambda k: sizes[k])
        if len(part) <= limit and sizes[axis] <= span or len(part) < 2:
            out.append((kind, part))
            return
        if sizes[axis] <= 0:  # coincident triangles: cut by count alone
            order = list(range(len(part)))
            half = len(order) // 2
        else:
            order = sorted(range(len(part)), key=lambda i: centres[i][axis])
            half = len(order) // 2
            if sizes[axis] > span:  # cut in the middle of the span, not of the count
                middle = (max(c[axis] for c in centres) + min(c[axis] for c in centres)) / 2
                half = max(1, min(len(order) - 1, sum(centres[i][axis] < middle for i in order)))
        split(kind, [part[i] for i in order[:half]])
        split(kind, [part[i] for i in order[half:]])
    for kind in ('visible', 'collision'):
        part = [row for row in rows if row[0] == kind]
        if part:
            split(kind, part)
    return out


def build_mesh(part, offset, pivot=None):
    """One chunk as vertex, UV and face tables around a pivot (the middle of
    the chunk, or the given point: a prop keeps its model origin).

    Returns a dict with pivot (Unreal units, offset applied), vertices in ASE
    axes relative to the pivot, tverts, faces (vertex triple, tvert triple,
    slot, smoothing), slots (level material indices) and bounds (Unreal)."""
    positions = [corner[0] for row in part for corner in row[3]]
    lo = [min(p[k] for p in positions) for k in range(3)]
    hi = [max(p[k] for p in positions) for k in range(3)]
    if pivot is None:
        pivot = [round((lo[k] + hi[k]) / 2 / 16) * 16 for k in range(3)]
    vertices, vertex_index = [], {}
    tverts, tvert_index = [], {}
    slots, faces = [], []
    for _, material, smoothing, corners in part:
        if material not in slots:
            slots.append(material)
        vs, ts = [], []
        for position, uv in corners:
            local = (round(position[0] - pivot[0], 3), round(-(position[1] - pivot[1]), 3), round(position[2] - pivot[2], 3))
            if local not in vertex_index:
                vertex_index[local] = len(vertices)
                vertices.append(local)
            vs.append(vertex_index[local])
            key = (round(uv[0], 5), round(uv[1], 5))
            if key not in tvert_index:
                tvert_index[key] = len(tverts)
                tverts.append(key)
            ts.append(tvert_index[key])
        if len(set(vs)) == 3:
            faces.append((tuple(vs), tuple(ts), slots.index(material), smoothing))
    return {'pivot': [pivot[k] + offset[k] for k in range(3)], 'vertices': vertices, 'tverts': tverts, 'faces': faces, 'slots': slots,
            'bounds': [[lo[k] + offset[k] for k in range(3)], [hi[k] + offset[k] for k in range(3)]]}


def _number(value):
    text = f'{value:.5f}'.rstrip('0').rstrip('.')
    return '0' if text in ('-0', '') else text


def ase(name, mesh, slot_names):
    """ASE text. slot_names are the SCCT material names per slot: the importer
    finds each submaterial by its bitmap's leaf file name."""
    a = ['*3DSMAX_ASCIIEXPORT 200', '*COMMENT "Spark level conversion"', '*MATERIAL_LIST {', ' *MATERIAL_COUNT 1', ' *MATERIAL 0 {',
         f'  *MATERIAL_NAME "{name}"', '  *MATERIAL_CLASS "Multi/Sub-Object"', f'  *NUMSUBMTLS {len(slot_names)}']
    for i, material in enumerate(slot_names):
        a += [f'  *SUBMATERIAL {i} {{', f'   *MATERIAL_NAME "{material}"', '   *MATERIAL_CLASS "Standard"', '   *MATERIAL_DIFFUSE 0.7 0.7 0.7',
              '   *MAP_DIFFUSE {', f'    *BITMAP "{material}.tga"', '    *UVW_U_TILING 1.0', '    *UVW_V_TILING 1.0', '   }', '  }']
    a += [' }', '}', '*GEOMOBJECT {', f' *NODE_NAME "{name}"', ' *MESH {', '  *TIMEVALUE 0', f"  *MESH_NUMVERTEX {len(mesh['vertices'])}",
          f"  *MESH_NUMFACES {len(mesh['faces'])}", '  *MESH_VERTEX_LIST {']
    a += [f'   *MESH_VERTEX {i} ' + ' '.join(_number(c) for c in v) for i, v in enumerate(mesh['vertices'])]
    a += ['  }', '  *MESH_FACE_LIST {']
    a += [f'   *MESH_FACE {i}: A: {v[0]} B: {v[1]} C: {v[2]} AB: 1 BC: 1 CA: 1 *MESH_SMOOTHING {_smoothing(s)} *MESH_MTLID {slot}'
          for i, (v, _, slot, s) in enumerate(mesh['faces'])]
    a += ['  }', f"  *MESH_NUMTVERTEX {len(mesh['tverts'])}", '  *MESH_TVERTLIST {']
    a += [f'   *MESH_TVERT {i} {_number(u)} {_number(v)} 0' for i, (u, v) in enumerate(mesh['tverts'])]
    a += ['  }', f"  *MESH_NUMTVFACES {len(mesh['faces'])}", '  *MESH_TFACELIST {']
    a += [f'   *MESH_TFACE {i} {t[0]} {t[1]} {t[2]}' for i, (_, t, _, _) in enumerate(mesh['faces'])]
    a += ['  }', ' }', ' *MATERIAL_REF 0', '}']
    return '\n'.join('\t' * (len(line) - len(line.lstrip(' '))) + line.lstrip(' ') for line in a) + '\n'


def _smoothing(mask):
    # ASE lists smoothing groups by number, 1 to 32.
    return mask.bit_length() if mask else 0


def bounds(rows):
    positions = [corner[0] for row in rows for corner in row[3]]
    return [[min(p[k] for p in positions) for k in range(3)], [max(p[k] for p in positions) for k in range(3)]]


def obj(rows, offset, slot_name):
    """The whole level as one Wavefront OBJ (Y up, right-handed, Unreal units),
    for a look in Blender before any editor run. slot_name maps a level
    material index to its SCCT material name."""
    lines = ['# Spark level conversion preview: x, y, z are Unreal X, Z, Y.', 'mtllib preview.mtl']
    current = None
    count = 0
    for _, material, _, corners in sorted(rows, key=lambda row: row[1]):
        if material != current:
            current = material
            lines.append('usemtl ' + slot_name(material))
        for position, uv in corners:
            lines.append(f'v {_number(position[0] + offset[0])} {_number(position[2] + offset[2])} {_number(position[1] + offset[1])}')
            lines.append(f'vt {_number(uv[0])} {_number(uv[1])}')
        lines.append('f ' + ' '.join(f'{count + k}/{count + k}' for k in (1, 2, 3)))
        count += 3
    return '\n'.join(lines) + '\n'
