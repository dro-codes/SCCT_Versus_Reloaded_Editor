"""Triangulation of a Spark face from its edge loops, for levels whose own
Triangles chunk is missing or unreadable. Ear clipping, with holes bridged
into the border first. Standard library only."""
from spark_uv import newell


def _area(ring):
    return 0.5 * sum(ring[i][0] * ring[(i + 1) % len(ring)][1] - ring[(i + 1) % len(ring)][0] * ring[i][1] for i in range(len(ring)))


def _cross(o, a, b):
    return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0])


def _intersects(p, q, a, b):
    if a in (p, q) or b in (p, q):
        return False
    d1, d2, d3, d4 = _cross(p, q, a), _cross(p, q, b), _cross(a, b, p), _cross(a, b, q)
    return ((d1 > 0) != (d2 > 0)) and ((d3 > 0) != (d4 > 0)) and d1 != 0 and d2 != 0 and d3 != 0 and d4 != 0


def _inside(p, a, b, c):
    return _cross(a, b, p) >= 0 and _cross(b, c, p) >= 0 and _cross(c, a, p) >= 0


def triangulate(level, face):
    """[(i, j, k)] vertex indices, wound like the face's border loop."""
    rings = [level.loop_vertices(loop) for loop in face.loops]
    rings = [r for r in rings if len(r) >= 3]
    if not rings:
        return []
    normal = newell([level.vertices[i] for i in rings[0]])
    if normal is None:
        return []
    # Drop the normal's dominant axis, keeping the loop's sense of rotation.
    axis = max(range(3), key=lambda k: abs(normal[k]))
    u, v = ((1, 2), (2, 0), (0, 1))[axis]
    flip = normal[axis] < 0

    def flat(index):
        p = level.vertices[index]
        return (p[v], p[u]) if flip else (p[u], p[v])
    points = {i: flat(i) for ring in rings for i in ring}
    outer = list(rings[0])
    if _area([points[i] for i in outer]) < 0:
        outer.reverse()
        reverse_result = True
    else:
        reverse_result = False
    holes = []
    for ring in rings[1:]:
        ring = list(ring)
        if _area([points[i] for i in ring]) > 0:
            ring.reverse()
        holes.append(ring)
    # Bridge the rightmost hole first, to a border vertex it can see.
    holes.sort(key=lambda ring: -max(points[i][0] for i in ring))
    for hole in holes:
        start = max(range(len(hole)), key=lambda k: points[hole[k]][0])
        hp = points[hole[start]]
        segments = [(points[outer[i]], points[outer[(i + 1) % len(outer)]]) for i in range(len(outer))]
        segments += [(points[h[i]], points[h[(i + 1) % len(h)]]) for h in holes for i in range(len(h))]
        best = None
        for k in sorted(range(len(outer)), key=lambda k: (points[outer[k]][0] - hp[0]) ** 2 + (points[outer[k]][1] - hp[1]) ** 2):
            op = points[outer[k]]
            if not any(_intersects(hp, op, a, b) for a, b in segments):
                best = k
                break
        if best is None:
            continue  # leave the hole filled rather than fail the face
        outer = outer[:best + 1] + hole[start:] + hole[:start + 1] + outer[best:]
    result = []
    ring = outer
    guard = len(ring) * len(ring) + 16
    while len(ring) > 3 and guard:
        guard -= 1
        clipped = False
        for i in range(len(ring)):
            a, b, c = ring[i - 1], ring[i], ring[(i + 1) % len(ring)]
            pa, pb, pc = points[a], points[b], points[c]
            if _cross(pa, pb, pc) <= 1e-12:
                continue
            if any(_inside(points[o], pa, pb, pc) for o in ring if o not in (a, b, c) and points[o] not in (pa, pb, pc)):
                continue
            result.append((a, b, c))
            del ring[i]
            clipped = True
            break
        if not clipped:
            # Collinear or self-touching remainder: drop a zero-area corner and go on.
            worst = min(range(len(ring)), key=lambda i: abs(_cross(points[ring[i - 1]], points[ring[i]], points[ring[(i + 1) % len(ring)]])))
            del ring[worst]
    if len(ring) == 3 and abs(_cross(points[ring[0]], points[ring[1]], points[ring[2]])) > 1e-12:
        result.append(tuple(ring))
    result = [t for t in result if len(set(t)) == 3]
    return [(a, c, b) for a, b, c in result] if reverse_result else result
