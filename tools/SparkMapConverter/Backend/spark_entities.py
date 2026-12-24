"""Spark entities as SCCT actors, and as notes where SCCT has no counterpart.

Lights become Engine.Light actors with the properties the level-spec compiler
writes (LightRadius = range / 25, EchelonRange, LightBrightness, LightHue,
LightSaturation with 255 as white, LE_Spotlight for spots). Props are
.model files, a format nobody has published a reader for: they are listed
with their transforms in props-manifest.json and placed only when a prop map
names an SCCT mesh for the model. Everything else NS2 plays with (tech
points, resource points, spawns, locations, doors, ladders) has no SvM
equivalent and goes to gameplay-hints.json in Unreal coordinates, for the
person or agent who lays out spawns and objectives.

Angles. A Spark Angle property holds roll, pitch, yaw in radians; the
orientation is yaw about Y, then pitch about X, then roll about Z, with +Z
forward and positive pitch looking down. That order is the engine's usual
one but is not confirmed for every entity; lights and mapped props are worth
a look in the editor.
"""
import colorsys
import math

from build_meshes import to_unreal

LIGHT_CLASSES = {'light_point': 'point', 'light_spot': 'spot', 'light_ambient': 'ambient'}
PROP_CLASSES = {'prop_static', 'prop_dynamic'}


def _matrix(roll, pitch, yaw):
    """Spark rotation matrix, as rows; columns are the entity's x, y, z axes."""
    cy, sy, cp, sp, cr, sr = math.cos(yaw), math.sin(yaw), math.cos(pitch), math.sin(pitch), math.cos(roll), math.sin(roll)
    ry = [[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]]
    rx = [[1, 0, 0], [0, cp, -sp], [0, sp, cp]]
    rz = [[cr, -sr, 0], [sr, cr, 0], [0, 0, 1]]

    def mul(a, b):
        return [[sum(a[i][k] * b[k][j] for k in range(3)) for j in range(3)] for i in range(3)]
    return mul(ry, mul(rx, rz))


def _axes(vector, mirror):
    """A Spark direction in Unreal axes."""
    return (-vector[0] if mirror else vector[0], vector[2], vector[1])


def direction_rotator(angles, mirror=False):
    """Unreal (Pitch, Yaw, Roll) units for a thing that points along its Spark +Z."""
    m = _matrix(*angles)
    d = _axes((m[0][2], m[1][2], m[2][2]), mirror)
    flat = math.hypot(d[0], d[1])
    yaw = math.atan2(d[1], d[0]) if flat > 1e-6 else 0.0  # straight up or down has no heading
    pitch = math.atan2(d[2], flat)
    return (round(pitch * 32768 / math.pi) % 65536, round(yaw * 32768 / math.pi) % 65536, 0)


def prop_rotator(angles, mirror=False):
    """Unreal rotator for a mesh whose local x, y, z are the model's x, z, y."""
    m = _matrix(*angles)
    # Conjugate by the axis change T (x, z, y; x negated when mirrored): U = T M T^-1.
    order = (0, 2, 1)
    sign = (-1.0 if mirror else 1.0, 1.0, 1.0)
    u = [[sign[i] * m[order[i]][order[j]] * sign[j] for j in range(3)] for i in range(3)]
    pitch = math.asin(max(-1.0, min(1.0, u[2][0])))
    yaw = math.atan2(u[1][0], u[0][0])
    roll = math.atan2(-u[2][1], u[2][2])
    return tuple(round(a * 32768 / math.pi) % 65536 for a in (pitch, yaw, roll))


def place(entity, options, offset):
    p = to_unreal(entity.vector('origin'), options)
    return [round(p[k] + offset[k], 3) for k in range(3)]


def lights(level, options, offset):
    """(T3D actor rows, report rows) for the level's lights."""
    actors, report = [], []
    gain = options.get('lightGain', 16.0)
    for entity in level.entities:
        kind = LIGHT_CLASSES.get(entity.class_name)
        if kind is None:
            continue
        colour = entity.get('color', (1.0, 1.0, 1.0))
        colour = tuple(max(0.0, float(c)) for c in colour[:3]) if isinstance(colour, tuple) and len(colour) >= 3 else (1.0, 1.0, 1.0)
        peak = max(colour) or 1.0
        hue, saturation, _ = colorsys.rgb_to_hsv(*(c / peak for c in colour))
        intensity = entity.number('intensity', 1.0)
        row = {'class': entity.class_name, 'at': place(entity, options, offset), 'colour': colour, 'intensity': intensity,
               'distanceMetres': entity.number('distance', 0.0)}
        if kind == 'ambient':
            row['note'] = 'Ambient light has no actor in SCCT: set the zone ambient (ZoneInfo AmbientBrightness, AmbientHue, AmbientSaturation) by hand.'
            report.append(row)
            continue
        radius = max(25.0, entity.number('distance', 4.0) * options['uuPerMetre'])
        props = {'Location': dict(zip('XYZ', (str(v) for v in row['at']))),
                 'LightRadius': str(round(radius / 25, 3)), 'EchelonRange': str(round(radius, 1)),
                 'LightBrightness': str(round(max(0.0, min(255.0, intensity * min(peak, 1.0) * gain)), 1)),
                 'LightHue': str(round(hue * 255)), 'LightSaturation': str(round((1 - saturation) * 255)),
                 'LightEffect': 'LE_Spotlight' if kind == 'spot' else 'LE_None'}
        if kind == 'spot':
            pitch, yaw, roll = direction_rotator(_angles(entity), options.get('mirror', False))
            props['Rotation'] = {'Pitch': str(pitch), 'Yaw': str(yaw), 'Roll': str(roll)}
            row['innerAngle'], row['outerAngle'] = entity.number('innerAngle', 0.0), entity.number('outerAngle', 0.0)
            row['note'] = 'LightCone is left at the class default; set it from outerAngle by eye.'
        name = f'SparkLight_{len(actors):04d}'
        row['actor'] = 'MyLevel.' + name
        row['properties'] = props
        actors.append({'id': name, 'class': 'Engine.Light', 'properties': props})
        report.append(row)
    return actors, report


def _angles(entity):
    value = entity.get('angles')
    if isinstance(value, tuple) and len(value) >= 3:
        return tuple(float(v) for v in value[:3])
    return (0.0, 0.0, 0.0)


def props(level, options, offset, prop_map):
    """(T3D actor rows for mapped models, manifest rows for every prop)."""
    actors, manifest = [], []
    for entity in level.entities:
        if entity.class_name not in PROP_CLASSES:
            continue
        model = entity.text('model').replace('\\', '/')
        scale = entity.vector('scale', (1.0, 1.0, 1.0))
        angles = _angles(entity)
        row = {'class': entity.class_name, 'model': model, 'at': place(entity, options, offset), 'sparkAngles': angles, 'scale': scale}
        target = prop_map.get(model) or prop_map.get(model.lower())
        if target:
            mesh = target if isinstance(target, str) else target['mesh']
            factor = 1.0 if isinstance(target, str) else float(target.get('scale', 1.0))
            pitch, yaw, roll = prop_rotator(angles, options.get('mirror', False))
            name = f'SparkProp_{len(actors):04d}'
            properties = {'Location': dict(zip('XYZ', (str(v) for v in row['at']))),
                          'Rotation': {'Pitch': str(pitch), 'Yaw': str(yaw), 'Roll': str(roll)}, 'DrawScale': '1',
                          'DrawScale3D': {'X': str(abs(scale[0]) * factor), 'Y': str(abs(scale[2]) * factor), 'Z': str(abs(scale[1]) * factor)},
                          'StaticMesh': "StaticMesh'" + mesh + "'", 'DrawType': 'DT_StaticMesh'}
            actors.append({'id': name, 'class': 'Engine.StaticMeshActor', 'properties': properties})
            row.update(actor='MyLevel.' + name, native_mesh=mesh, native_properties=properties)
        manifest.append(row)
    return actors, manifest


def hints(level, options, offset):
    """Every other entity, for laying out SvM gameplay by hand."""
    rows = []
    for entity in level.entities:
        if entity.class_name in LIGHT_CLASSES or entity.class_name in PROP_CLASSES:
            continue
        _, yaw, _ = direction_rotator(_angles(entity), options.get('mirror', False))
        row = {'class': entity.class_name, 'at': place(entity, options, offset), 'yaw': round(yaw * 360 / 65536, 1)}
        extra = {}
        for name, prop in entity.properties.items():
            if name in ('origin', 'angles'):
                continue
            value = prop.values
            if isinstance(value, tuple):
                value = value[0] if len(value) == 1 else list(value)
            if prop.type == 9:  # Distance: metres
                value = [round(v * options['uuPerMetre'], 2) for v in value] if isinstance(value, list) else round(value * options['uuPerMetre'], 2)
            extra[name] = value
        if extra:
            row['properties'] = extra
        rows.append(row)
    return rows


def t3d(actors):
    def value(v):
        return '(' + ','.join(k + '=' + str(n) for k, n in v.items()) + ')' if isinstance(v, dict) else str(v)
    lines = ['Begin Map']
    for actor in actors:
        lines.append('Begin Actor Class=' + actor['class'] + ' Name=' + actor['id'])
        for key, v in actor['properties'].items():
            if isinstance(v, list):
                lines.extend(f'    {key}({i})={value(x)}' for i, x in enumerate(v))
            else:
                lines.append('    ' + key + '=' + value(v))
        lines.append('End Actor')
    lines.append('End Map')
    return '\n'.join(lines)
