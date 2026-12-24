"""Texture coordinates for Spark level faces.

Spark stores no UVs: each face has an angle, an offset and a scale, and the
editor projects the texture along the face normal (or along a mapping group's
normal, with the group's own angle, offset and scale). Unknown Worlds never
published the projection. This follows the one BeigeAlert worked out for the
Blender Spark tools (github.com/BeigeAlert/Blender_Spark_Tools,
ImportSparkClipboard.py), reduced algebraically: the stored scale is texture
repeats per metre, so the texture's pixel size cancels out. It is an
approximation of the editor's behaviour and needs a visual check on each map.

Returned V runs upwards (3ds Max and ASE convention).
"""
import math

from spark_level import NO_MAPPING_GROUP

FLAT = 0.00127  # BeigeAlert's measured tolerance for "straight up or down"


def newell(points):
    n = [0.0, 0.0, 0.0]
    for i, p in enumerate(points):
        q = points[(i + 1) % len(points)]
        n[0] += (p[1] - q[1]) * (p[2] + q[2])
        n[1] += (p[2] - q[2]) * (p[0] + q[0])
        n[2] += (p[0] - q[0]) * (p[1] + q[1])
    length = math.sqrt(sum(c * c for c in n))
    return tuple(c / length for c in n) if length > 1e-12 else None


def face_normal(level, face):
    """Unit normal of a face in Spark axes, from its border loop (None if degenerate)."""
    return newell([level.vertices[i] for i in level.loop_vertices(face.loops[0])])


def projector(normal, angle, offset, scale):
    """A function from a Spark position (metres, Y up) to (u, v)."""
    # The derivation works in a Z-up frame: (x, y, z) = Spark (z, x, y).
    nx, ny, nz = -normal[2], -normal[0], -normal[1]
    flat = abs(nx) < FLAT and abs(ny) < FLAT
    if flat:
        sign = 1.0 if nz >= -0.99873 else -1.0
        spin = tilt = None
    else:
        a = -(math.pi - math.atan2(nx, ny))
        spin = (math.cos(a), math.sin(a))
        b = -math.atan2(math.hypot(nx, ny), nz)
        tilt = (math.cos(b), math.sin(b))
    ca, sa = math.cos(angle), math.sin(angle)

    def project(position):
        x, y, z = position[2], position[0], position[1]
        if flat:
            x, y = sign * x, sign * y
        else:
            x, y = x * spin[0] - y * spin[1], x * spin[1] + y * spin[0]
            y = y * tilt[0] - z * tilt[1]
        x, y = x * ca - y * sa, x * sa + y * ca
        return x * scale[0] + offset[0], y * scale[1] - offset[1]
    return project


def face_projector(level, face):
    """The projector a face uses: its mapping group's when it has one, else its own."""
    group = level.mapping_groups.get(face.mapping_group) if face.mapping_group != NO_MAPPING_GROUP else None
    if group is not None:
        length = math.sqrt(sum(c * c for c in group.normal))
        if length > 1e-9:
            return projector(tuple(c / length for c in group.normal), group.angle, group.offset, group.scale)
    normal = face_normal(level, face)
    if normal is None:
        return None
    return projector(normal, face.angle, face.offset, face.scale)
