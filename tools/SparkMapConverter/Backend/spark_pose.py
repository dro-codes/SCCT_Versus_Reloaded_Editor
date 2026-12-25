"""Skeleton maths for Spark models: bone transforms, poses and skinning.

A transform is twelve floats, a 3x4 matrix in rows, applied to column
vectors: the point p goes to M[:, :3] p + M[:, 3]. A bone's "affine parts"
(translation, rotation, scale, scale rotation, flip) are relative to its
parent and compose as T . flip . R . U . S . U^-1, Shoemake's decomposition.
Quaternions are x, y, z, w.
"""
import math

IDENTITY = (1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0)


def quat_rows(q):
    x, y, z, w = q
    n = math.sqrt(x * x + y * y + z * z + w * w) or 1.0
    x, y, z, w = x / n, y / n, z / n, w / n
    return ((1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)),
            (2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)),
            (2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)))


def rows_quat(m):
    """The unit quaternion (x, y, z, w) of a rotation matrix given as rows."""
    trace = m[0][0] + m[1][1] + m[2][2]
    if trace > 0:
        s = math.sqrt(trace + 1.0) * 2
        q = ((m[2][1] - m[1][2]) / s, (m[0][2] - m[2][0]) / s, (m[1][0] - m[0][1]) / s, s / 4)
    elif m[0][0] > m[1][1] and m[0][0] > m[2][2]:
        s = math.sqrt(1.0 + m[0][0] - m[1][1] - m[2][2]) * 2
        q = (s / 4, (m[0][1] + m[1][0]) / s, (m[0][2] + m[2][0]) / s, (m[2][1] - m[1][2]) / s)
    elif m[1][1] > m[2][2]:
        s = math.sqrt(1.0 + m[1][1] - m[0][0] - m[2][2]) * 2
        q = ((m[0][1] + m[1][0]) / s, s / 4, (m[1][2] + m[2][1]) / s, (m[0][2] - m[2][0]) / s)
    else:
        s = math.sqrt(1.0 + m[2][2] - m[0][0] - m[1][1]) * 2
        q = ((m[0][2] + m[2][0]) / s, (m[1][2] + m[2][1]) / s, s / 4, (m[1][0] - m[0][1]) / s)
    n = math.sqrt(sum(c * c for c in q)) or 1.0
    return tuple(c / n for c in q)


def _mul3(a, b):
    return tuple(tuple(sum(a[i][k] * b[k][j] for k in range(3)) for j in range(3)) for i in range(3))


def parts_transform(parts, rigid=False):
    """The 3x4 transform of fifteen affine-part floats. rigid drops scale and flip."""
    r = quat_rows(parts[3:7])
    if not rigid:
        scale, flip = parts[7:10], parts[14]
        if abs(scale[0] - 1) > 1e-6 or abs(scale[1] - 1) > 1e-6 or abs(scale[2] - 1) > 1e-6:
            u = quat_rows(parts[10:14])
            stretch = tuple(tuple(sum(u[i][k] * scale[k] * u[j][k] for k in range(3)) for j in range(3)) for i in range(3))
            r = _mul3(r, stretch)
        if flip < 0:
            r = tuple(tuple(-c for c in row) for row in r)
    return (r[0][0], r[0][1], r[0][2], parts[0], r[1][0], r[1][1], r[1][2], parts[1], r[2][0], r[2][1], r[2][2], parts[2])


def compose(a, b):
    """a after b."""
    return (a[0] * b[0] + a[1] * b[4] + a[2] * b[8], a[0] * b[1] + a[1] * b[5] + a[2] * b[9], a[0] * b[2] + a[1] * b[6] + a[2] * b[10], a[0] * b[3] + a[1] * b[7] + a[2] * b[11] + a[3],
            a[4] * b[0] + a[5] * b[4] + a[6] * b[8], a[4] * b[1] + a[5] * b[5] + a[6] * b[9], a[4] * b[2] + a[5] * b[6] + a[6] * b[10], a[4] * b[3] + a[5] * b[7] + a[6] * b[11] + a[7],
            a[8] * b[0] + a[9] * b[4] + a[10] * b[8], a[8] * b[1] + a[9] * b[5] + a[10] * b[9], a[8] * b[2] + a[9] * b[6] + a[10] * b[10], a[8] * b[3] + a[9] * b[7] + a[10] * b[11] + a[11])


def inverse(m):
    a, b, c, d, e, f, g, h, i = m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10]
    det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g)
    if abs(det) < 1e-12:
        raise ValueError('A bone transform cannot be inverted')
    r = ((e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det,
         (f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det,
         (d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det)
    t = (m[3], m[7], m[11])
    return (r[0], r[1], r[2], -(r[0] * t[0] + r[1] * t[1] + r[2] * t[2]),
            r[3], r[4], r[5], -(r[3] * t[0] + r[4] * t[1] + r[5] * t[2]),
            r[6], r[7], r[8], -(r[6] * t[0] + r[7] * t[1] + r[8] * t[2]))


def apply(m, p):
    return (m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3], m[4] * p[0] + m[5] * p[1] + m[6] * p[2] + m[7], m[8] * p[0] + m[9] * p[1] + m[10] * p[2] + m[11])


def turn(m, n):
    """A direction through the matrix's linear part, unit length."""
    v = (m[0] * n[0] + m[1] * n[1] + m[2] * n[2], m[4] * n[0] + m[5] * n[1] + m[6] * n[2], m[8] * n[0] + m[9] * n[1] + m[10] * n[2])
    length = math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) or 1.0
    return (v[0] / length, v[1] / length, v[2] / length)


def order(bones):
    """Bone indices with every parent before its children."""
    done, out = set(), []

    def visit(i, depth=0):
        if i in done or depth > len(bones):
            return
        if bones[i].parent >= 0:
            visit(bones[i].parent, depth + 1)
        done.add(i)
        out.append(i)
    for i in range(len(bones)):
        visit(i)
    return out


def world(bones, locals_):
    """Model-space transforms from parent-relative ones."""
    out = [None] * len(bones)
    for i in order(bones):
        parent = bones[i].parent
        out[i] = locals_[i] if parent < 0 or out[parent] is None else compose(out[parent], locals_[i])
    return out


def bind_locals(model, rigid=False):
    return [parts_transform(bone.parts, rigid) for bone in model.bones]


def _lerp(a, b, t):
    return tuple(x + (y - x) * t for x, y in zip(a, b))


def _nlerp(a, b, t):
    if sum(x * y for x, y in zip(a, b)) < 0:
        b = tuple(-y for y in b)
    return _lerp(a, b, t)


def _curve(curve, time, blend):
    times, values = curve
    if not values:
        return None
    if time <= times[0] or len(values) == 1:
        return values[0]
    if time >= times[-1]:
        return values[-1]
    lo, hi = 0, len(times) - 1
    while hi - lo > 1:
        mid = (lo + hi) // 2
        lo, hi = (mid, hi) if times[mid] <= time else (lo, mid)
    span = times[hi] - times[lo]
    return blend(values[lo], values[hi], (time - times[lo]) / span if span > 0 else 0.0)


def frame_parts(model, animation, frame):
    """Each bone's affine parts at a frame: its keyframe, its compressed curves, or its bind transform."""
    frame = max(0, min(int(frame), max(animation.frames - 1, 0)))
    out = []
    for index, bone in enumerate(model.bones):
        track = animation.tracks.get(index)
        if track:
            out.append(track[min(frame, len(track) - 1)])
        elif index in animation.curves:
            position, scale, flip, rotation, stretch = animation.curves[index]
            time = frame / animation.rate
            keys = (_curve(position, time, _lerp), _curve(rotation, time, _nlerp), _curve(scale, time, _lerp), _curve(stretch, time, _nlerp), _curve(flip, time, _lerp))
            base = bone.parts
            out.append(tuple(keys[0] or base[0:3]) + tuple(keys[1] or base[3:7]) + tuple(keys[2] or base[7:10]) + tuple(keys[3] or base[10:14]) + tuple(keys[4] or base[14:15]))
        else:
            out.append(bone.parts)
    return out


RELATIVE, LOOPING = 1, 2   # animation flags


def leaf_animation(model, node, depth=0):
    """The animation a sequence's node plays: the first one under it that
    stands on its own. A relative animation holds offsets from its own first
    frame, to be added to another, and is passed over."""
    if node < 0 or node >= len(model.nodes) or depth > len(model.nodes):
        return None
    entry = model.nodes[node]
    if entry.kind == 1:
        usable = 0 <= entry.animation < len(model.animations) and not model.animations[entry.animation].flags & RELATIVE
        return entry.animation if usable else None
    for child in entry.children:
        found = leaf_animation(model, child, depth + 1)
        if found is not None:
            return found
    return None


def find_sequence(model, name):
    """(sequence name, animation index, blended) for a sequence name, case-insensitive; None when absent."""
    for sequence, node, _ in model.sequences:
        if sequence.lower() == name.lower():
            animation = leaf_animation(model, node)
            if animation is None:
                return None
            return sequence, animation, model.nodes[node].kind != 1
    return None


def skin(model, worlds):
    """(positions, normals) of the model with its bones at the given model-space transforms."""
    binds = world(model.bones, bind_locals(model))
    skins = [compose(worlds[i], inverse(binds[i])) for i in range(len(model.bones))]
    positions, normals = [], []
    for position, normal, pairs in zip(model.positions, model.normals, model.weights):
        if not pairs:
            positions.append(position)
            normals.append(normal)
            continue
        total = sum(w for w, _ in pairs)
        p, n = [0.0, 0.0, 0.0], [0.0, 0.0, 0.0]
        for weight, bone in pairs:
            moved, turned = apply(skins[bone], position), turn(skins[bone], normal)
            for k in range(3):
                p[k] += moved[k] * weight / total
                n[k] += turned[k] * weight
        length = math.sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) or 1.0
        positions.append(tuple(p))
        normals.append((n[0] / length, n[1] / length, n[2] / length))
    return positions, normals


def pose(model, animation, frame):
    """(positions, normals) at a frame of one of the model's animations."""
    return skin(model, world(model.bones, [parts_transform(p) for p in frame_parts(model, animation, frame)]))
