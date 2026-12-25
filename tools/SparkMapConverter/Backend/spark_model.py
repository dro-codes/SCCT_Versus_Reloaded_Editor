"""Reader for compiled Spark models (.model), the props an NS2 map places.

Unknown Worlds never published the format. The layout here is the one
BeigeAlert's Blender exporter writes (github.com/BeigeAlert/
blender_spark_model_export, format 7) and was checked against real format
3, 5 and 7 files. The older files differ in two records: the vertex is 88
bytes, without the colour later versions carry, and an animation has no
compressed-curve block. Chunks are framed like a level's: a 32-bit id, a
32-bit length, then the payload.

Read: vertices with their bone weights, triangles, face sets (one material
each), material paths, bones, animations (full keyframes and compressed
curves), animation nodes, sequences, blend parameters, collision solids,
attach points and the bounding box. Cameras, joints and collision pairs are
skipped.

Positions are metres in Spark's frame (right-handed, Y up). Texture V runs
downwards, as in DDS. A bone's transform is relative to its parent; a
keyframe replaces it. Transforms are "affine parts": translation, rotation
(x, y, z, w), scale, scale rotation and flip, read as
T . flip . R . U . S . U^-1 on column vectors.
"""
import struct
from dataclasses import dataclass, field

from spark_level import FormatError, Reader

VERTEX_STRIDES = (88, 92)  # formats 3 to 5; format 7 adds a 32-bit colour after the texture coordinate
NO_BONE = 0xFFFFFFFF
NODE_ANIMATION, NODE_BLEND, NODE_LAYER = 1, 2, 3
IDENTITY = (0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0, 1.0, 1.0, 1.0, 0.0, 0.0, 0.0, 1.0, 1.0)


@dataclass
class FaceSet:
    material: int
    first: int      # first triangle
    count: int      # triangles
    bones: tuple = ()


@dataclass
class Bone:
    name: str
    parent: int     # -1 for a root
    parts: tuple    # 15 floats: the bind transform, relative to the parent


@dataclass
class Animation:
    flags: int
    frames: int
    rate: float
    tracks: dict = field(default_factory=dict)   # bone -> [15 floats] * frames
    curves: dict = field(default_factory=dict)   # compressed: bone -> five (times, values) curves
    tags: list = field(default_factory=list)     # (frame, name)


@dataclass
class Node:
    kind: int
    flags: int
    animation: int = -1          # NODE_ANIMATION
    parameter: int = -1          # NODE_BLEND
    low: float = 0.0
    high: float = 0.0
    children: tuple = ()         # NODE_BLEND and NODE_LAYER


@dataclass
class Solid:
    name: str
    bone: int       # -1: fixed to the model
    coords: tuple   # x axis, y axis, z axis, origin
    mass: float
    vertices: list
    triangles: list


@dataclass
class Model:
    version: int
    positions: list = field(default_factory=list)
    normals: list = field(default_factory=list)
    uvs: list = field(default_factory=list)
    weights: list = field(default_factory=list)     # per vertex: ((weight, bone), ...) with weight > 0
    triangles: list = field(default_factory=list)
    face_sets: list = field(default_factory=list)
    materials: list = field(default_factory=list)
    bones: list = field(default_factory=list)
    animations: list = field(default_factory=list)
    nodes: list = field(default_factory=list)
    sequences: list = field(default_factory=list)   # (name, node, length in seconds)
    blend_parameters: list = field(default_factory=list)
    solids: list = field(default_factory=list)
    attach_points: list = field(default_factory=list)   # (name, bone, coords)
    animation_model: str = ''   # another model this one takes its animations from
    bounds: tuple = None        # (origin, extents) when the file carries a bounding box
    warnings: list = field(default_factory=list)

    @property
    def skinned(self):
        return len(self.bones) > 0


def _index(value):
    return -1 if value == NO_BONE else value


def _vertices(r, model):
    count = r.u32()
    stride = r.left() // count if count else VERTEX_STRIDES[0]
    if count and (r.left() != count * stride or stride not in VERTEX_STRIDES):
        raise FormatError(f'Vertex records of {stride} bytes are not a known layout')
    for i in range(count):
        at = r.at + i * stride
        values = struct.unpack_from('<14f', r.data, at)
        model.positions.append(values[0:3])
        model.normals.append(values[3:6])
        model.uvs.append(values[12:14])
        pairs = struct.unpack_from('<fIfIfIfI', r.data, at + stride - 32)
        model.weights.append(tuple((pairs[k], pairs[k + 1]) for k in range(0, 8, 2) if pairs[k] > 0.0))


def _animations(r, compressed_block):
    """The animation chunk in one of its two layouts; raises if it does not fit."""
    animations = []
    for _ in range(r.u32()):
        flags, frames = r.take('<2I')
        rate = r.take('<f')[0]
        if frames > 1000000 or not 0.0 < rate < 100000.0:
            raise FormatError('Implausible animation header')
        animation = Animation(flags, frames, rate)
        if compressed_block and r.u32():
            for bone in range(r.u32()):
                curves = []
                for width in (3, 3, 1, 4, 4):   # position, scale, flip, rotation, scale rotation
                    keys = r.u32()
                    if keys > 10000000:
                        raise FormatError('Implausible curve length')
                    times = r.take(f'<{keys}f')
                    flat = r.take(f'<{keys * width}f')
                    curves.append((times, [flat[i:i + width] for i in range(0, keys * width, width)]))
                animation.curves[bone] = curves
        for _ in range(r.u32()):
            bone = r.u32()
            flat = r.take(f'<{frames * 15}f')
            animation.tracks[bone] = [flat[i:i + 15] for i in range(0, frames * 15, 15)]
        for _ in range(r.u32()):
            frame = r.u32()
            animation.tags.append((frame, r.string()))
        animations.append(animation)
    if r.left():
        raise FormatError('Animation chunk has trailing bytes')
    return animations


def _nodes(r):
    nodes = []
    for _ in range(r.u32()):
        kind, flags = r.take('<2I')
        if kind == NODE_ANIMATION:
            nodes.append(Node(kind, flags, animation=r.u32()))
        elif kind == NODE_BLEND:
            parameter = r.u32()
            low, high = r.take('<2f')
            nodes.append(Node(kind, flags, parameter=parameter, low=low, high=high, children=r.take(f'<{r.u32()}I')))
        elif kind == NODE_LAYER:
            nodes.append(Node(kind, flags, children=r.take(f'<{r.u32()}I')))
        else:
            raise FormatError(f'Animation node type {kind} is not known')
    return nodes


def _solids(r):
    solids = []
    for _ in range(r.u32()):
        name = r.string()
        bone = _index(r.u32())
        coords = r.take('<12f')
        mass = r.take('<f')[0]
        count = r.u32()
        flat = r.take(f'<{count * 3}f')
        vertices = [flat[i:i + 3] for i in range(0, count * 3, 3)]
        count = r.u32()
        flat = r.take(f'<{count * 3}I')
        if flat and max(flat) >= len(vertices):
            raise FormatError('A collision solid names a vertex it does not have')
        solids.append(Solid(name, bone, coords, mass, vertices, [flat[i:i + 3] for i in range(0, count * 3, 3)]))
    return solids


def _resolve_weights(model):
    """A vertex names its bones by their place in its face set's bone list; this turns them into bone indices."""
    if not model.bones:
        model.weights = [()] * len(model.weights)
        return
    resolved, clash = {}, 0
    for face_set in model.face_sets:
        for triangle in model.triangles[face_set.first:face_set.first + face_set.count]:
            for vertex in triangle:
                pairs = []
                for weight, slot in model.weights[vertex]:
                    bone = face_set.bones[slot] if slot < len(face_set.bones) else (slot if not face_set.bones else None)
                    if bone is None or bone >= len(model.bones):
                        raise FormatError('A vertex is weighted to a bone the model does not have')
                    pairs.append((weight, bone))
                pairs = tuple(pairs)
                if resolved.setdefault(vertex, pairs) != pairs:
                    clash += 1
    if clash:
        model.warnings.append(f'{clash} vertices are shared by face sets with different bone lists; the first was used.')
    model.weights = [resolved.get(vertex, ()) for vertex in range(len(model.weights))]


def parse(data):
    if data[:3] != b'MDL':
        raise FormatError('Not a Spark model: the file does not start with MDL')
    model = Model(version=data[3])
    top = Reader(data, 4)
    parts = {}
    while top.left():
        ident, inner = top.chunk()
        parts[ident] = inner
    for ident, name in ((1, 'Vertices'), (2, 'Indices'), (3, 'FaceSets'), (4, 'Materials')):
        if ident not in parts:
            raise FormatError(f'The model has no {name} chunk')
    _vertices(parts[1], model)
    r = parts[2]
    count = r.u32()
    if r.left() != count * 4 or count % 3:
        raise FormatError('Index chunk is not a list of 32-bit triangles')
    indices = r.take(f'<{count}I')
    if indices and max(indices) >= len(model.positions):
        raise FormatError('A triangle names a vertex the model does not have')
    model.triangles = [indices[i:i + 3] for i in range(0, count, 3)]
    r = parts[4]
    model.materials = [r.string() for _ in range(r.u32())]
    r = parts[3]
    for _ in range(r.u32()):
        material, first, faces, bones = r.take('<4I')
        if bones > 256:
            raise FormatError('Implausible bone count on a face set')
        model.face_sets.append(FaceSet(material, first, faces, r.take(f'<{bones}I')))
    if r.left():
        raise FormatError('FaceSets chunk has trailing bytes: unknown layout')
    for face_set in model.face_sets:
        if face_set.first + face_set.count > len(model.triangles) or (model.materials and face_set.material >= len(model.materials)):
            raise FormatError('A face set reaches past the triangles or materials the model has')

    # The skeleton and what moves it. A model is still a good static mesh when this part does not read.
    try:
        if 6 in parts:
            r = parts[6]
            for _ in range(r.u32()):
                name = r.string()
                parent = _index(r.u32())
                model.bones.append(Bone(name, parent, r.take('<15f')))
            if r.left() or any(b.parent >= len(model.bones) for b in model.bones):
                raise FormatError('Bone chunk does not fit the known layout')
        bones = len(model.bones)
        _resolve_weights(model)
        if 7 in parts:
            start, error = parts[7].at, None
            for compressed_block in ((True, False) if model.version >= 6 else (False, True)):
                parts[7].at = start
                try:
                    model.animations = _animations(parts[7], compressed_block)
                    error = None
                    break
                except (FormatError, struct.error) as problem:
                    error = problem
            if error:
                raise FormatError(f'Animation chunk fits no known layout ({error})')
            for animation in model.animations:
                if any(bone >= bones for bone in list(animation.tracks) + list(animation.curves)):
                    raise FormatError('An animation moves a bone the model does not have')
        if 8 in parts:
            model.nodes = _nodes(parts[8])
        if 9 in parts:
            r = parts[9]
            for _ in range(r.u32()):
                name = r.string()
                node = r.u32()
                model.sequences.append((name, node, r.take('<f')[0]))
        if 10 in parts:
            r = parts[10]
            model.blend_parameters = [r.string() for _ in range(r.u32())]
        if 19 in parts:
            model.animation_model = parts[19].string()
    except (FormatError, struct.error) as problem:
        model.warnings.append(f'Skeleton or animations not read: {problem}')
        model.bones, model.animations, model.nodes, model.sequences = [], [], [], []
        model.weights = [()] * len(model.weights)
    for ident, name, read in ((5, 'Collision solids', _solids),):
        if ident in parts:
            try:
                model.solids = read(parts[ident])
            except (FormatError, struct.error) as problem:
                model.warnings.append(f'{name} not read: {problem}')
    if 13 in parts:
        try:
            r = parts[13]
            for _ in range(r.u32()):
                name = r.string()
                bone = _index(r.u32())
                model.attach_points.append((name, bone, r.take('<12f')))
        except (FormatError, struct.error) as problem:
            model.warnings.append(f'Attach points not read: {problem}')
    if 17 in parts and parts[17].left() >= 24:
        values = parts[17].take('<6f')
        model.bounds = (values[0:3], values[3:6])
    return model


def borrow_animations(model, donor):
    """Give a model the animations of the model it names as its animation model; bones are matched by name."""
    index = {bone.name.lower(): i for i, bone in enumerate(model.bones)}
    remap = {i: index[bone.name.lower()] for i, bone in enumerate(donor.bones) if bone.name.lower() in index}
    if not remap:
        model.warnings.append('The animation model shares no bone names with this model; its animations were not used.')
        return
    model.animations = [Animation(a.flags, a.frames, a.rate, {remap[b]: t for b, t in a.tracks.items() if b in remap},
                                  {remap[b]: c for b, c in a.curves.items() if b in remap}, a.tags) for a in donor.animations]
    model.nodes, model.sequences, model.blend_parameters = donor.nodes, donor.sequences, donor.blend_parameters


def load(path):
    with open(path, 'rb') as handle:
        return parse(handle.read())
