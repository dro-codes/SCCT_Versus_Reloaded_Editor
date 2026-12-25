"""Reader for compiled Spark models (.model), the props an NS2 map places.

Unknown Worlds never published the format. The layout here is the one
BeigeAlert's Blender exporter writes (github.com/BeigeAlert/
blender_spark_model_export, format version 7) and was checked against real
version 3 files, which differ only in the vertex record (88 bytes, without
the colour that later versions carry). Chunks are framed like a level's:
a 32-bit id, a 32-bit length, then the payload.

Only what a static mesh needs is read: vertices, triangles, face sets (one
material each) and material paths. Bones and animations are skipped, so a
skinned or animated model is taken in its bind pose.

Positions are metres in Spark's frame (right-handed, Y up). Texture V runs
downwards, as in DDS.
"""
import struct
from dataclasses import dataclass, field

from spark_level import FormatError, Reader

VERTEX_STRIDES = (88, 92)  # version 3; version 7 adds a 32-bit colour after the texture coordinate


@dataclass
class FaceSet:
    material: int
    first: int      # first triangle
    count: int      # triangles
    bones: tuple = ()


@dataclass
class Model:
    version: int
    positions: list = field(default_factory=list)
    normals: list = field(default_factory=list)
    uvs: list = field(default_factory=list)
    triangles: list = field(default_factory=list)
    face_sets: list = field(default_factory=list)
    materials: list = field(default_factory=list)
    bones: int = 0
    animations: int = 0
    bounds: tuple = None   # (origin, extents) when the file carries a bounding box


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
    r = parts[1]
    count = r.u32()
    stride = r.left() // count if count else VERTEX_STRIDES[0]
    if count and (r.left() != count * stride or stride not in VERTEX_STRIDES):
        raise FormatError(f'Vertex records of {stride} bytes are not a known layout')
    for i in range(count):
        values = struct.unpack_from('<14f', r.data, r.at + i * stride)
        model.positions.append(values[0:3])
        model.normals.append(values[3:6])
        model.uvs.append(values[12:14])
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
    for ident, name in ((6, 'bones'), (7, 'animations')):
        if ident in parts and parts[ident].left() >= 4:
            setattr(model, name, parts[ident].u32())
    if 17 in parts and parts[17].left() >= 24:
        values = parts[17].take('<6f')
        model.bounds = (values[0:3], values[3:6])
    return model


def load(path):
    with open(path, 'rb') as handle:
        return parse(handle.read())
