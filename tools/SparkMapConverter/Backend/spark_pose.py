"""Skeleton maths for Spark models: bone transforms, poses and skinning.

A transform is twelve floats, a 3x4 matrix in rows, applied to column
vectors: the point p goes to M[:, :3] p + M[:, 3]. A bone's "affine parts"
(translation, rotation, scale, scale rotation, flip) are relative to its
parent and compose as T . flip . R . U . S . U^-1, Shoemake's decomposition.
Quaternions are x, y, z, w.

A sequence names an animation node: one animation, a blend of its children
along a blend parameter, or a layer of them. bake() plays a node into plain
keyframes, which is all a skeletal mesh's animation can hold.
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


RELATIVE, LOOPING = 1, 2   # animation flags
ANIMATION, BLEND, LAYER = 1, 2, 3   # node kinds
NEUTRAL = (0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0, 1.0, 1.0, 1.0, 0.0, 0.0, 0.0, 1.0, 1.0)   # a relative key that changes nothing


def _qmul(a, b):
    """The quaternion of rotation a after rotation b (x, y, z, w)."""
    return (a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
            a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2])


def _slerp(a, b, t):
    d = sum(x * y for x, y in zip(a, b))
    if d < 0:
        b, d = tuple(-y for y in b), -d
    if d > 0.9995:
        return _lerp(a, b, t)
    angle = math.acos(min(d, 1.0))
    return tuple((math.sin((1 - t) * angle) * x + math.sin(t * angle) * y) / math.sin(angle) for x, y in zip(a, b))


def _mix(a, b, t):
    """Affine parts a share t of the way to b."""
    return _lerp(a[0:3], b[0:3], t) + _slerp(a[3:7], b[3:7], t) + _lerp(a[7:10], b[7:10], t) + _slerp(a[10:14], b[10:14], t) + (a[14] if t < 0.5 else b[14],)


def _plain(scale):
    return all(abs(c - 1.0) < 1e-4 for c in scale)


def _add(base, delta):
    """Relative parts applied to a base: the translation added, the rotation
    turned further, the scale multiplied. The stretch axes of whichever side
    actually stretches are kept; with both stretching along different axes
    the base's are, which is close but not exact."""
    scale, axes = base[7:10], base[10:14]
    if not _plain(delta[7:10]):
        axes = delta[10:14] if _plain(scale) else axes
        scale = tuple(x * y for x, y in zip(scale, delta[7:10]))
    return (tuple(x + y for x, y in zip(base[0:3], delta[0:3])) + _qmul(base[3:7], delta[3:7]) + tuple(scale) + tuple(axes) + (base[14] * delta[14],))


def animation_parts(model, animation, time):
    """{bone: affine parts} at a time in seconds, for the bones the animation moves. A looping animation wraps
    (its last frame repeats its first); any other holds its last frame."""
    last = max(animation.frames - 1, 0)
    at = max(time, 0.0) * animation.rate
    if last and animation.flags & LOOPING and at > last:
        at = math.fmod(at, last)
    at = min(at, float(last))
    low = int(at)
    share = at - low
    out = {}
    for index, bone in enumerate(model.bones):
        track = animation.tracks.get(index)
        if track:
            a = track[min(low, len(track) - 1)]
            out[index] = a if share < 1e-6 else _mix(a, track[min(low + 1, len(track) - 1)], share)
        elif index in animation.curves:
            position, scale, flip, rotation, stretch = animation.curves[index]
            seconds = at / animation.rate
            keys = (_curve(position, seconds, _lerp), _curve(rotation, seconds, _nlerp), _curve(scale, seconds, _lerp), _curve(stretch, seconds, _nlerp), _curve(flip, seconds, _lerp))
            base = NEUTRAL if animation.flags & RELATIVE else bone.parts
            out[index] = tuple(keys[0] or base[0:3]) + tuple(keys[1] or base[3:7]) + tuple(keys[2] or base[7:10]) + tuple(keys[3] or base[10:14]) + tuple(keys[4] or base[14:15])
    return out


def frame_parts(model, animation, frame):
    """Every bone's affine parts at a whole frame of one animation; a bone it does not move keeps its bind transform."""
    moved = animation_parts(model, animation, max(0, min(int(frame), max(animation.frames - 1, 0))) / animation.rate if animation.rate > 0 else 0.0)
    return [moved.get(index, bone.parts) for index, bone in enumerate(model.bones)]


WRAP = 1   # blend node flag


def _blend_position(model, node, parameters):
    """(child, next child, share of the next, parameter name, value used) for a blend node. Its children are
    spread evenly from the low end of the parameter's range to the high end and the value is held inside the
    range; a blend marked as wrapping spreads them round the range instead, the last leading back to the first."""
    name = model.blend_parameters[node.parameter] if 0 <= node.parameter < len(model.blend_parameters) else ''
    low, high = min(node.low, node.high), max(node.low, node.high)
    value = float(parameters.get(name.lower(), 0.0))
    count = len(node.children)
    if count < 2 or high <= low:
        return 0, 0, 0.0, name, max(low, min(high, value))
    if node.flags & WRAP:
        value = low + math.fmod(math.fmod(value - low, high - low) + (high - low), high - low)
        at = (value - node.low) / (node.high - node.low) * count
        at = math.fmod(at + count, count)
        first = min(int(at), count - 1)
        return first, (first + 1) % count, at - first, name, value
    value = max(low, min(high, value))
    at = (value - node.low) / (node.high - node.low) * (count - 1)
    first = min(int(at), count - 2)
    return first, first + 1, at - first, name, value


def _leaves(model, index, parameters, weight=1.0, depth=0, out=None, used=None):
    """([(animation index, weight)], {parameter: (value, low, high)}) for the animations a node plays at these
    parameter values, in the node's own order."""
    out, used = ([] if out is None else out), ({} if used is None else used)
    if not 0 <= index < len(model.nodes) or depth > len(model.nodes):
        return out, used
    node = model.nodes[index]
    if node.kind == ANIMATION:
        if 0 <= node.animation < len(model.animations):
            out.append((node.animation, weight))
    elif node.kind == BLEND and node.children:
        first, second, share, name, value = _blend_position(model, node, parameters)
        used[name] = (value, node.low, node.high)
        if share < 1 - 1e-6:
            _leaves(model, node.children[first], parameters, weight * (1 - share), depth + 1, out, used)
        if share > 1e-6:
            _leaves(model, node.children[second], parameters, weight * share, depth + 1, out, used)
    else:
        for child in node.children:
            _leaves(model, child, parameters, weight, depth + 1, out, used)
    return out, used


def _evaluate(model, index, time, parameters, depth=0):
    """({bone: affine parts}, relative) for a node at a time. Relative parts are changes to apply to a pose."""
    if not 0 <= index < len(model.nodes) or depth > len(model.nodes):
        return {}, False
    node = model.nodes[index]
    if node.kind == ANIMATION:
        if not 0 <= node.animation < len(model.animations):
            return {}, False
        animation = model.animations[node.animation]
        return animation_parts(model, animation, time), bool(animation.flags & RELATIVE)
    if not node.children:
        return {}, False
    if node.kind == BLEND:
        first, second, share, _, _ = _blend_position(model, node, parameters)
        if share <= 1e-6:
            return _evaluate(model, node.children[first], time, parameters, depth + 1)
        if share >= 1 - 1e-6:
            return _evaluate(model, node.children[second], time, parameters, depth + 1)
        a, relative = _evaluate(model, node.children[first], time, parameters, depth + 1)
        b, other = _evaluate(model, node.children[second], time, parameters, depth + 1)

        def rest(bone, own):   # what a side that does not move the bone holds it at
            return NEUTRAL if own else model.bones[bone].parts

        def absolute(parts, bone, own):   # mixed kinds meet as poses
            return _add(model.bones[bone].parts, parts) if own and relative != other else parts
        mixed = {bone: _mix(absolute(a.get(bone, rest(bone, relative)), bone, relative), absolute(b.get(bone, rest(bone, other)), bone, other), share) for bone in set(a) | set(b)}
        return mixed, relative and other
    # A layer: its first child is the pose; each later child goes on top, adding where it is relative
    # and replacing the bones it moves where it is not.
    result, relative = _evaluate(model, node.children[0], time, parameters, depth + 1)
    result = dict(result)
    for child in node.children[1:]:
        over, added = _evaluate(model, child, time, parameters, depth + 1)
        for bone, parts in over.items():
            result[bone] = _add(result.get(bone, NEUTRAL if relative else model.bones[bone].parts), parts) if added else parts
        relative = relative and added
    return result, relative


def node_parts(model, node, time, parameters=None):
    """Every bone's affine parts for an animation node at a time in seconds, with blends taken at the given
    blend parameter values ({lower-case name: value}; a parameter left out is 0)."""
    moved, relative = _evaluate(model, node, time, parameters or {})
    return [(_add(bone.parts, moved[index]) if relative else moved[index]) if index in moved else bone.parts for index, bone in enumerate(model.bones)]


class Clip:
    """One sequence flattened to keyframes: frames[i][bone] are affine parts."""
    def __init__(self, frames, rate, looping, notes, animations):
        self.frames, self.rate, self.looping, self.notes, self.animations = frames, rate, looping, notes, animations


def bake(model, node, parameters=None):
    """A sequence's node played into a Clip. Its length, rate and looping are those of the animation that
    leads it: the heaviest multi-frame animation that is a pose of its own, the first such on a tie."""
    parameters = parameters or {}
    leaves, used = _leaves(model, node, parameters)
    moving = [(index, weight) for index, weight in leaves if model.animations[index].frames > 1]
    own = [(index, weight) for index, weight in moving if not model.animations[index].flags & RELATIVE] or moving
    notes = [f"Blend parameter '{name}' is held at {value:g} (range {low:g} to {high:g}); set blendParameters to choose another value." for name, (value, low, high) in used.items()]
    if not own:
        return Clip([node_parts(model, node, 0.0, parameters)], 30.0, False, notes, [index for index, _ in leaves])
    lead = model.animations[max(own, key=lambda pair: pair[1])[0]]
    spans = {round((model.animations[index].frames - 1) / model.animations[index].rate, 4) for index, _ in moving if model.animations[index].rate > 0}
    if len(spans) > 1:
        notes.append('Its animations differ in length; the sequence runs for the leading one and the others wrap or hold their last frame.')
    rate = lead.rate if lead.rate > 0 else 30.0
    frames = [node_parts(model, node, frame / rate, parameters) for frame in range(lead.frames)]
    if all(abs(x - y) < 1e-4 for frame in frames[1:] for a, b in zip(frame, frames[0]) for x, y in zip(a, b)):
        frames = frames[:1]   # nothing moves: a pose
    return Clip(frames, rate, bool(lead.flags & LOOPING) and len(frames) > 1, notes, [index for index, _ in leaves])


def find_sequence(model, name):
    """(sequence name, node index) for a sequence name, case-insensitive; None when the model has no such sequence."""
    for sequence, node, _ in model.sequences:
        if sequence.lower() == name.lower() and 0 <= node < len(model.nodes):
            return sequence, node
    return None


def blend_ranges(model):
    """{blend parameter name: (low, high)} over the model's blend nodes."""
    out = {}
    for node in model.nodes:
        if node.kind == BLEND and 0 <= node.parameter < len(model.blend_parameters):
            name = model.blend_parameters[node.parameter]
            low, high = out.get(name, (node.low, node.high))
            out[name] = (min(low, node.low, node.high), max(high, node.low, node.high))
    return out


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


def pose_parts(model, parts):
    """(positions, normals) with every bone at the given affine parts."""
    return skin(model, world(model.bones, [parts_transform(p) for p in parts]))


def pose(model, animation, frame):
    """(positions, normals) at a frame of one of the model's animations."""
    return pose_parts(model, frame_parts(model, animation, frame))
