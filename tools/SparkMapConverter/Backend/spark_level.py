"""Reader for Natural Selection 2 Spark editor maps (.level).

The layout follows the community "Map format documentation" notes (MurphyIdiot,
Unknown Worlds forums, 2013) and was checked against real files of format
version 4. Later versions add fields (vertex and edge smoothing flags, ghost
vertices, smoothed normals, layer data on entities); those are recognised by
record size or by trying each known layout and keeping the one that consumes
its chunk exactly, so nothing is guessed silently: a chunk that fits no layout
is reported in Level.warnings (or raises, for the chunks a conversion needs).

No game files are modified. Standard library only.
"""
import struct
from dataclasses import dataclass, field

NO_MAPPING_GROUP = 0xFFFFFFFF
PROPERTY_TYPES = {0: 'String', 1: 'Bool', 2: 'Real', 3: 'Integer', 4: 'FileName', 5: 'Color', 6: 'Percentage',
                  7: 'Angle', 8: 'Time', 9: 'Distance', 10: 'Choice'}
INTEGER_TYPES = {1, 3, 10}
STRING_TYPES = {0, 4}


class FormatError(ValueError):
    pass


class Reader:
    def __init__(self, data, start=0, end=None):
        self.data, self.at, self.end = data, start, len(data) if end is None else end

    def left(self):
        return self.end - self.at

    def take(self, fmt):
        size = struct.calcsize(fmt)
        if self.at + size > self.end:
            raise FormatError('Read past the end of a chunk')
        values = struct.unpack_from(fmt, self.data, self.at)
        self.at += size
        return values

    def u32(self):
        return self.take('<I')[0]

    def chunk(self):
        """A (chunk id, Reader over its payload) pair; the outer reader moves past it."""
        ident, length = self.take('<II')
        if self.at + length > self.end:
            raise FormatError(f'Chunk {ident} runs past the end of its parent')
        inner = Reader(self.data, self.at, self.at + length)
        self.at += length
        return ident, inner

    def string(self, wide=False):
        length = self.u32()
        size = length * (2 if wide else 1)
        if length > 65536 or self.at + size > self.end:
            raise FormatError('Implausible string length')
        raw = self.data[self.at:self.at + size]
        self.at += size
        return raw.decode('utf-16-le' if wide else 'latin-1')


@dataclass
class Face:
    angle: float
    offset: tuple
    scale: tuple
    mapping_group: int
    material: int
    loops: list            # [[(flipped, edge index)]]; the border loop first, then holes
    triangles: list = None  # [(i, j, k)] vertex indices from the level's own triangulation


@dataclass
class MappingGroup:
    ident: int
    angle: float
    scale: tuple
    offset: tuple
    normal: tuple


@dataclass
class Property:
    name: str
    type: int
    values: object          # a str for String/FileName, else a tuple of numbers
    animated: bool = False


@dataclass
class Entity:
    class_name: str
    group: int = 0
    layers: tuple = ()
    properties: dict = field(default_factory=dict)

    def get(self, name, default=None):
        prop = self.properties.get(name)
        return default if prop is None else prop.values

    def vector(self, name, default=(0.0, 0.0, 0.0)):
        value = self.get(name)
        if isinstance(value, tuple) and len(value) >= 3:
            return tuple(float(v) for v in value[:3])
        return default

    def number(self, name, default=0.0):
        value = self.get(name)
        if isinstance(value, tuple) and value:
            return float(value[0])
        return default

    def text(self, name, default=''):
        value = self.get(name)
        return value if isinstance(value, str) else default


@dataclass
class Level:
    version: int
    vertices: list = field(default_factory=list)       # [(x, y, z)] metres, Y up; ghost vertices appended
    vertex_count: int = 0                              # editable vertices, before the ghosts
    edges: list = field(default_factory=list)          # [(a, b, smooth)]
    faces: list = field(default_factory=list)
    materials: list = field(default_factory=list)
    mapping_groups: dict = field(default_factory=dict)
    groups: dict = field(default_factory=dict)         # group id -> name
    layers: dict = field(default_factory=dict)         # layer id -> name
    face_groups: dict = field(default_factory=dict)    # group id -> [face index]
    entities: list = field(default_factory=list)
    warnings: list = field(default_factory=list)
    has_triangles: bool = False

    def loop_vertices(self, loop):
        """The vertex ring of one edge loop, in the loop's own direction."""
        ring = []
        for flipped, index in loop:
            a, b, _ = self.edges[index]
            ring.append(b if flipped else a)
        return ring


def _printable(text):
    return bool(text) and all(32 <= ord(c) < 127 for c in text)


def _strings(reader, count):
    """count strings filling the reader exactly, as 1-byte or 2-byte characters."""
    for wide in (False, True):
        trial = Reader(reader.data, reader.at, reader.end)
        try:
            values = [trial.string(wide) for _ in range(count)]
        except FormatError:
            continue
        if trial.left() == 0 and all(_printable(v) or v == '' for v in values):
            return values
    raise FormatError('String list fits neither 1-byte nor 2-byte characters')


def _vertices(reader, level):
    count = reader.u32()
    stride = reader.left() // count if count else 12
    if count and (reader.left() != count * stride or stride not in (12, 13)):
        raise FormatError(f'Vertex records of {stride} bytes are not a known layout')
    for _ in range(count):
        level.vertices.append(reader.take('<3f'))
        if stride == 13:
            reader.take('<B')
    level.vertex_count = count


def _edges(reader, level):
    count = reader.u32()
    stride = reader.left() // count if count else 8
    if count and (reader.left() != count * stride or stride not in (8, 9)):
        raise FormatError(f'Edge records of {stride} bytes are not a known layout')
    for _ in range(count):
        a, b = reader.take('<2I')
        level.edges.append((a, b, bool(reader.take('<B')[0]) if stride == 9 else False))


def _faces(reader, level):
    def loop():
        return [(bool(flipped), edge) for flipped, edge in (reader.take('<2I') for _ in range(reader.u32()))]
    for _ in range(reader.u32()):
        angle, ox, oy, sx, sy, group, material, holes = reader.take('<5f3I')
        if holes > 4096:
            raise FormatError('Implausible hole count on a face')
        level.faces.append(Face(angle, (ox, oy), (sx, sy), group, material, [loop() for _ in range(holes + 1)]))
    if reader.left():
        raise FormatError('Face chunk has trailing bytes: unknown face layout')


def _triangles(reader, level):
    """The level's own triangulation. Three layouts are known; the one that fits exactly is used."""
    faces = len(level.faces)

    def attempt(ghosts, normals, corner):
        r = Reader(reader.data, reader.at, reader.end)
        extra = [r.take('<3f') for _ in range(r.u32())] if ghosts else []
        if normals:
            r.take(f'<{3 * r.u32()}f')
        face_count, total = r.take('<2I')
        if face_count != faces:
            raise FormatError('Triangle face count differs')
        limit = level.vertex_count + len(extra)
        result, seen = [], 0
        for _ in range(face_count):
            rows = []
            for _ in range(r.u32()):
                values = r.take(f'<{corner}I')
                if max(values[:3]) >= limit:
                    raise FormatError('Triangle index out of range')
                rows.append(tuple(values[:3]))
            seen += len(rows)
            result.append(rows)
        if r.left() or seen != total:
            raise FormatError('Triangle chunk size differs')
        return extra, result

    for layout in ((True, True, 6), (True, False, 3), (False, False, 3)):
        try:
            extra, result = attempt(*layout)
        except (FormatError, struct.error):
            continue
        level.vertices = level.vertices[:level.vertex_count] + extra
        for face, rows in zip(level.faces, result):
            face.triangles = rows
        level.has_triangles = True
        return
    level.warnings.append('The Triangles chunk fits no known layout; faces are triangulated from their edge loops instead.')


def _mapping_groups(reader, level):
    for _ in range(reader.u32()):
        ident, angle, sx, sy, ox, oy, nx, ny, nz = reader.take('<I8f')
        level.mapping_groups[ident] = MappingGroup(ident, angle, (sx, sy), (ox, oy), (nx, ny, nz))


def _geometry_groups(reader, level):
    lists = []
    for _ in range(3):  # vertex groups, edge groups, face groups
        entries = {}
        for _ in range(reader.u32()):
            ident, count = reader.take('<2I')
            entries[ident] = list(reader.take(f'<{count}I'))
        lists.append(entries)
    level.face_groups = lists[2]


def _named(reader, target):
    """Groups and Layers chunks: name, visible, colour, id."""
    count = reader.u32()
    for wide in (True, False):
        trial = Reader(reader.data, reader.at, reader.end)
        try:
            found = {}
            for _ in range(count):
                name = trial.string(wide)
                _, _, ident = trial.take('<I4sI')
                found[ident] = name
        except FormatError:
            continue
        if trial.left() == 0 and all(_printable(n) or n == '' for n in found.values()):
            target.update(found)
            return
    raise FormatError('Group or layer list fits no known layout')


def _property(reader):
    name = reader.string()
    if not _printable(name):
        raise FormatError('Property name is not text')
    kind, components, animated = reader.take('<3I')
    if kind in STRING_TYPES:
        length = struct.unpack_from('<I', reader.data, reader.at)[0] if reader.left() >= 4 else -1
        if reader.left() == 4 + 2 * length:
            value = reader.string(True)
        elif reader.left() == 4 + length:
            value = reader.string(False)
        else:
            raise FormatError(f'String property {name} has an unknown encoding')
        return Property(name, kind, value, bool(animated))
    if components > 16 or reader.left() < 4 * components:
        raise FormatError(f'Property {name} is shorter than its component count')
    values = reader.take(f"<{components}{'i' if kind in INTEGER_TYPES else 'f'}")
    return Property(name, kind, values, bool(animated))


def _entity(reader, level):
    """One Object chunk. The header changed between versions; each known form is tried."""
    def header(form, r):
        layers = ()
        if form == 'layers-if-flagged':
            if r.u32():
                _, count = r.take('<2I')
                layers = r.take(f'<{count}I')
            return r.u32(), layers
        if form == 'layers-always':
            _, _, count = r.take('<3I')
            if count > 64:
                raise FormatError('Implausible layer count')
            layers = r.take(f'<{count}I')
            return r.u32(), layers
        if form == 'group-only':
            return r.u32(), layers
        return 0, layers

    for form in ('layers-if-flagged', 'layers-always', 'group-only', 'bare'):
        r = Reader(reader.data, reader.at, reader.end)
        try:
            group, layers = header(form, r)
            name = r.string()
            if not _printable(name) or len(name) > 128 or not name.replace('_', '').isalnum():
                raise FormatError('Entity class is not a name')
            entity = Entity(name, group, tuple(layers))
            while r.left():
                ident, inner = r.chunk()
                if ident not in (1, 2):
                    raise FormatError('Unknown entity sub-chunk')
                prop = _property(inner)
                entity.properties[prop.name] = prop
        except (FormatError, struct.error, UnicodeDecodeError):
            continue
        level.entities.append(entity)
        return
    level.warnings.append('An entity chunk fits no known layout and was left out.')


def parse(data):
    if data[:3] != b'LVL':
        raise FormatError('Not a Spark level: the file does not start with LVL')
    level = Level(version=data[3])
    top = Reader(data, 4)
    meshes = []
    objects = []
    while top.left():
        ident, inner = top.chunk()
        if ident == 1:
            objects.append(inner)
        elif ident == 2:
            meshes.append(inner)
        elif ident in (3, 5):
            try:
                _named(inner, level.layers if ident == 3 else level.groups)
            except (FormatError, struct.error):
                level.warnings.append(('Layer' if ident == 3 else 'Group') + ' names could not be read; special groups such as CollisionGeometry are treated as ordinary geometry.')
        # 4 Viewports, 6 CustomColors, 7 EditorSettings: editor only.
    if len(meshes) != 1:
        raise FormatError(f'Expected one Mesh chunk, found {len(meshes)}')
    parts = {}
    while meshes[0].left():
        ident, inner = meshes[0].chunk()
        parts[ident] = inner
    for ident, name in ((1, 'Vertices'), (2, 'Edges'), (3, 'Faces'), (4, 'Materials')):
        if ident not in parts:
            raise FormatError(f'The Mesh chunk has no {name}')
    _vertices(parts[1], level)
    _edges(parts[2], level)
    count = parts[4].u32()
    level.materials = _strings(parts[4], count)
    _faces(parts[3], level)
    for face in level.faces:
        if face.material >= len(level.materials) and level.materials:
            raise FormatError('A face names a material the level does not list')
        for loop in face.loops:
            if any(edge >= len(level.edges) for _, edge in loop):
                raise FormatError('A face names an edge the level does not have')
    if any(max(a, b) >= level.vertex_count for a, b, _ in level.edges):
        raise FormatError('An edge names a vertex the level does not have')
    if 5 in parts:
        _triangles(parts[5], level)
    else:
        level.warnings.append('The level has no Triangles chunk; faces are triangulated from their edge loops instead.')
    for ident, reader, name in ((7, _mapping_groups, 'Mapping groups'), (8, _geometry_groups, 'Geometry groups')):
        if ident in parts:
            try:
                reader(parts[ident], level)
            except (FormatError, struct.error):
                level.warnings.append(name + ' could not be read and are ignored.')
    for inner in objects:
        _entity(inner, level)
    return level


def load(path):
    with open(path, 'rb') as handle:
        return parse(handle.read())
