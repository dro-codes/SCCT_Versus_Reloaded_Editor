"""Skeletal export of a Spark model: an ActorX .psk (mesh, skeleton, weights)
and .psa (animations) for the SCCT editor's NEWANIM IMPORT.

Conventions, taken from what RE+ already imports (tools/models/hazmat):

- The importer mirrors Y on the way in (points, bone positions, rotations
  and with them the winding), so the file is written mirrored and arrives in
  Unreal axes. A rotation (x, y, z, w) mirrors to (-x, y, -z, w).
- A bone holds its transform relative to its parent. The engine reads the
  root's rotation as it is and every other bone's as the inverse, so those
  are written conjugated. The files here always start with an identity root
  bone of their own, which also gathers a Spark model's several roots.
- A face's corners run so that, in Unreal axes, their cross product points
  out of the surface: the reverse of the order an ASE file takes.
- Texture V runs downwards, as Spark stores it.

A PSK bone is a rotation and a position, with no scale. Bones are placed
from the model's true pose (scale included) and then made rigid, so a bone
sits and points where Spark has it; a pose keeps its shape as long as a
bone's scale in the animation is its scale in the bind pose, which the
converter checks and reports.
"""
import math
import struct

import spark_pose
from build_meshes import model_smoothing, to_unreal

TYPE_FLAG = 1999801
ROOT = 'SparkRoot'
LIMIT = 65535   # points and wedges are 16-bit in a PSK


def file_axes(options, signs=(1, 1, 1)):
    """(Q, k): a Spark vector v is k * Q v in the file's axes (Unreal's with Y mirrored). Q is rows."""
    columns = [to_unreal(tuple(float(signs[i]) if i == j else 0.0 for j in range(3)), options) for i in range(3)]
    k = math.sqrt(sum(c * c for c in columns[0]))
    return tuple(tuple(columns[j][i] / k * (-1.0 if i == 1 else 1.0) for j in range(3)) for i in range(3)), k


def _rigid(m):
    """A transform with its linear part made a rotation (Gram-Schmidt on the axes); (rows, origin, stretch)."""
    x, y = [m[0], m[4], m[8]], [m[1], m[5], m[9]]
    z = [m[2], m[6], m[10]]
    lengths = [math.sqrt(sum(c * c for c in axis)) or 1.0 for axis in (x, y, z)]
    x = [c / lengths[0] for c in x]
    d = sum(a * b for a, b in zip(x, y))
    y = [b - d * a for a, b in zip(x, y)]
    n = math.sqrt(sum(c * c for c in y)) or 1.0
    y = [c / n for c in y]
    cross = [x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0]]
    return ((x[0], y[0], cross[0]), (x[1], y[1], cross[1]), (x[2], y[2], cross[2])), (m[3], m[7], m[11]), lengths


def _in_file(rows, origin, axes, k):
    """A rigid model-space transform in the file's axes, as a 3x4."""
    r = tuple(tuple(sum(axes[i][a] * rows[a][b] * axes[j][b] for a in range(3) for b in range(3)) for j in range(3)) for i in range(3))
    t = tuple(k * sum(axes[i][a] * origin[a] for a in range(3)) for i in range(3))
    return (r[0][0], r[0][1], r[0][2], t[0], r[1][0], r[1][1], r[1][2], t[1], r[2][0], r[2][1], r[2][2], t[2])


def _locals(model, parts, axes, k):
    """Per Spark bone, its rigid transform relative to its parent in the file's axes, and its stretch."""
    worlds = spark_pose.world(model.bones, [spark_pose.parts_transform(p) for p in parts])
    rigid, stretch = [], []
    for m in worlds:
        rows, origin, lengths = _rigid(m)
        rigid.append(_in_file(rows, origin, axes, k))
        stretch.append(lengths)
    out = []
    for index, bone in enumerate(model.bones):
        out.append(rigid[index] if bone.parent < 0 else spark_pose.compose(spark_pose.inverse(rigid[bone.parent]), rigid[index]))
    return out, stretch


def _key(local):
    """(position, stored quaternion) of a non-root bone: the rotation is written inverted."""
    x, y, z, w = spark_pose.rows_quat(((local[0], local[1], local[2]), (local[4], local[5], local[6]), (local[8], local[9], local[10])))
    return (local[3], local[7], local[11]), (-x, -y, -z, w)


def build(model, options, signs, slots, sequences):
    """Everything the two files hold, for one model mirrored by signs.

    slots: the material name for each of the model's materials. sequences:
    (name, animation index) pairs to write. Returns a dict with points,
    wedges, faces, materials, bones, influences, animations and notes;
    raises ValueError when the model cannot be a PSK."""
    if not model.bones:
        raise ValueError('The model has no bones.')
    if len(model.positions) > LIMIT:
        raise ValueError(f'The model has {len(model.positions)} vertices; a PSK holds {LIMIT}.')
    axes, k = file_axes(options, signs)
    order = spark_pose.order(model.bones)
    place = {bone: at + 1 for at, bone in enumerate(order)}   # Spark bone -> file bone; 0 is the root added here
    names, seen = [ROOT], {ROOT.lower()}
    for bone in order:
        name = ''.join(c if c.isalnum() or c in '_- ' else '_' for c in model.bones[bone].name)[:60] or 'Bone'
        while name.lower() in seen:
            name = name[:56] + f'_{len(names)}'
        seen.add(name.lower())
        names.append(name)
    parents = [0] + [place.get(model.bones[bone].parent, 0) for bone in order]
    bind, bind_stretch = _locals(model, [b.parts for b in model.bones], axes, k)
    bones = [(ROOT, sum(p == 0 for p in parents[1:]), 0, (0.0, 0.0, 0.0), (0.0, 0.0, 0.0, 1.0))]
    for at, bone in enumerate(order, 1):
        position, quat = _key(bind[bone])
        bones.append((names[at], sum(p == at for p in parents), parents[at], position, quat))

    points = [tuple(k * sum(axes[i][a] * p[a] for a in range(3)) for i in range(3)) for p in model.positions]
    influences = []
    for vertex, pairs in enumerate(model.weights):
        total = sum(w for w, _ in pairs)
        if total <= 0:
            influences.append((1.0, vertex, 0))
        else:
            influences.extend((w / total, vertex, place[bone]) for w, bone in pairs)

    smoothing, _ = model_smoothing(model)
    turned = (bool(options.get('mirror')) != bool(options.get('flipSkeletalWinding'))) != (sum(s < 0 for s in signs) % 2 == 1)
    used = sorted({face_set.material for face_set in model.face_sets})
    wedges, wedge_at, faces = [], {}, []
    for face_set in model.face_sets:
        material = used.index(face_set.material)
        for index in range(face_set.first, face_set.first + face_set.count):
            a, b, c = model.triangles[index]
            corners = []
            for vertex in ((a, b, c) if turned else (a, c, b)):
                key = (vertex, material)
                if key not in wedge_at:
                    wedge_at[key] = len(wedges)
                    wedges.append((vertex, model.uvs[vertex][0], model.uvs[vertex][1], material))
                corners.append(wedge_at[key])
            faces.append((corners, material, smoothing[index]))
    if len(wedges) > LIMIT:
        raise ValueError(f'The model needs {len(wedges)} wedges; a PSK holds {LIMIT}.')

    notes, animations, worst = [], [], 0.0
    for name, index in sequences:
        animation = model.animations[index]
        keys = []
        for frame in range(max(animation.frames, 1)):
            local, stretch = _locals(model, spark_pose.frame_parts(model, animation, frame), axes, k)
            worst = max([worst] + [abs(stretch[b][i] / bind_stretch[b][i] - 1.0) for b in range(len(model.bones)) for i in range(3)])
            keys.append([((0.0, 0.0, 0.0), (0.0, 0.0, 0.0, 1.0))] + [_key(local[bone]) for bone in order])
        animations.append({'name': name, 'rate': animation.rate, 'keys': keys, 'looping': bool(animation.flags & spark_pose.LOOPING)})
    if worst > 0.02:
        notes.append(f'Bones change scale by up to {worst * 100:.0f}% in the animation; a skeletal mesh has no bone scale, so that part of the motion is lost.')
    return {'points': points, 'wedges': wedges, 'faces': faces, 'materials': [slots[i] for i in used], 'bones': bones,
            'influences': influences, 'animations': animations, 'notes': notes}


def _chunk(name, size, count, data=b''):
    return struct.pack('<20sIii', name.encode('ascii'), TYPE_FLAG, size, count) + data


def _bone_records(bones):
    return b''.join(struct.pack('<64sIii4f3ff3f', name.encode('ascii', 'replace'), 0, children, parent, *quat, *position, 1.0, 1.0, 1.0, 1.0)
                    for name, children, parent, position, quat in bones)


def psk(built):
    out = [_chunk('ACTRHEAD', 0, 0)]
    out.append(_chunk('PNTS0000', 12, len(built['points']), b''.join(struct.pack('<3f', *p) for p in built['points'])))
    out.append(_chunk('VTXW0000', 16, len(built['wedges']), b''.join(struct.pack('<HHffBBH', point, 0, u, v, material, 0, 0) for point, u, v, material in built['wedges'])))
    out.append(_chunk('FACE0000', 12, len(built['faces']), b''.join(struct.pack('<3HBBI', *corners, material, 0, group) for corners, material, group in built['faces'])))
    out.append(_chunk('MATT0000', 88, len(built['materials']), b''.join(struct.pack('<64siIiIii', name.encode('ascii'), i, 0, 0, 0, 0, 0) for i, name in enumerate(built['materials']))))
    out.append(_chunk('REFSKELT', 120, len(built['bones']), _bone_records(built['bones'])))
    out.append(_chunk('RAWWEIGHTS', 12, len(built['influences']), b''.join(struct.pack('<fii', *row) for row in built['influences'])))
    return b''.join(out)


def psa(built):
    bones = len(built['bones'])
    info, keys, first = b'', b'', 0
    for animation in built['animations']:
        frames = len(animation['keys'])
        info += struct.pack('<64s64s4i3f3i', animation['name'].encode('ascii'), b'None', bones, 0, 0, frames * bones, 1.0, float(frames), animation['rate'], 0, first, frames)
        keys += b''.join(struct.pack('<3f4ff', *position, *quat, 1.0) for frame in animation['keys'] for position, quat in frame)
        first += frames
    return b''.join([_chunk('ANIMHEAD', 0, 0), _chunk('BONENAMES', 120, bones, _bone_records(built['bones'])),
                     _chunk('ANIMINFO', 168, len(built['animations']), info), _chunk('ANIMKEYS', 32, first * bones, keys)])


# ---- reading the files back the way the engine holds them, to check a conversion without the editor ----

def read_chunks(data):
    at, out = 0, {}
    while at < len(data):
        name, _, size, count = struct.unpack_from('<20sIii', data, at)
        at += 32
        out[name.rstrip(b'\0').decode('ascii')] = (at, size, count)
        at += size * count
    if at != len(data):
        raise ValueError('The file does not end on a chunk boundary')
    return out


def _mirrored(position, quat):
    return (position[0], -position[1], position[2]), (-quat[0], quat[1], -quat[2], quat[3])


def _globals(parents, keys):
    """Unreal-space bone transforms from imported keys: the root's rotation as stored, the others inverted."""
    out = []
    for index, (position, quat) in enumerate(keys):
        position, quat = _mirrored(position, quat)
        r = spark_pose.quat_rows(quat if index == 0 else (-quat[0], -quat[1], -quat[2], quat[3]))
        local = (r[0][0], r[0][1], r[0][2], position[0], r[1][0], r[1][1], r[1][2], position[1], r[2][0], r[2][1], r[2][2], position[2])
        out.append(local if index == 0 else spark_pose.compose(out[parents[index]], local))
    return out


def engine_pose(psk_data, psa_data=None, sequence=None, frame=0):
    """(points, faces) in Unreal axes after import: the reference pose, or a
    frame of a sequence. Faces are point triples in the file's corner order."""
    chunks = read_chunks(psk_data)
    at, _, count = chunks['PNTS0000']
    points = [struct.unpack_from('<3f', psk_data, at + 12 * i) for i in range(count)]
    points = [(p[0], -p[1], p[2]) for p in points]
    at, _, count = chunks['VTXW0000']
    wedges = [struct.unpack_from('<H', psk_data, at + 16 * i)[0] for i in range(count)]
    at, _, count = chunks['FACE0000']
    faces = [tuple(wedges[w] for w in struct.unpack_from('<3H', psk_data, at + 12 * i)) for i in range(count)]
    at, _, count = chunks['REFSKELT']
    records = [struct.unpack_from('<64sIii4f3f', psk_data, at + 120 * i) for i in range(count)]
    parents = [r[3] for r in records]
    reference = _globals(parents, [(r[8:11], r[4:8]) for r in records])
    if psa_data is None:
        return points, faces
    anim = read_chunks(psa_data)
    at, _, count = anim['ANIMINFO']
    first = frames = None
    for i in range(count):
        row = struct.unpack_from('<64s64s4i3f3i', psa_data, at + 168 * i)
        if row[0].rstrip(b'\0').decode('ascii').lower() == sequence.lower():
            first, frames = row[10], row[11]
    if first is None:
        raise ValueError(f'No sequence {sequence}')
    at, _, _ = anim['ANIMKEYS']
    start = at + 32 * len(records) * (first + min(frame, frames - 1))
    keys = [struct.unpack_from('<3f4f', psa_data, start + 32 * b) for b in range(len(records))]
    posed = _globals(parents, [(k[0:3], k[3:7]) for k in keys])
    skins = [spark_pose.compose(posed[b], spark_pose.inverse(reference[b])) for b in range(len(records))]
    at, _, count = chunks['RAWWEIGHTS']
    moved = [[0.0, 0.0, 0.0] for _ in points]
    for i in range(count):
        weight, point, bone = struct.unpack_from('<fii', psk_data, at + 12 * i)
        p = spark_pose.apply(skins[bone], points[point])
        for axis in range(3):
            moved[point][axis] += weight * p[axis]
    return [tuple(p) for p in moved], faces
