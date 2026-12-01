"""Filling a navmesh's holes.

A room's navmesh is the game's, cut round the furniture and clutter the room had. Those are taken out of our rooms,
so the navmesh has holes where nothing stands any more, and people walking to a spot in one stop at its edge (the
Apothecary's nooks). Each enclosed hole is filled with triangles, joined to the ones round it, unless something kept
in the room stands in it (a pillar, a wall: a hole there is right). The navmesh's grid (which triangles are in each
square, for the game to find the one under a point) is made again with them in it.

Skyrim SE's NVNM, version 12: header, vertices, triangles (3 vertices, 3 neighbours, flags, cover flags), edge
links, door triangles, cover triangles, grid.
"""
import math
import struct


def parse(d):
    o = 0
    ver, crc, ws = struct.unpack_from("<III", d, o)
    o = 12
    loc = d[o:o + 4]
    o += 4
    nv = struct.unpack_from("<I", d, o)[0]
    o += 4
    verts = [list(struct.unpack_from("<3f", d, o + 12 * k)) for k in range(nv)]
    o += 12 * nv
    nt = struct.unpack_from("<I", d, o)[0]
    o += 4
    tris = [list(struct.unpack_from("<3h3h2H", d, o + 16 * k)) for k in range(nt)]
    o += 16 * nt
    ne = struct.unpack_from("<I", d, o)[0]
    o += 4
    elinks = [d[o + 10 * k:o + 10 * k + 10] for k in range(ne)]
    o += 10 * ne
    nd = struct.unpack_from("<I", d, o)[0]
    o += 4
    doors = [d[o + 10 * k:o + 10 * k + 10] for k in range(nd)]
    o += 10 * nd
    nc = struct.unpack_from("<I", d, o)[0]
    o += 4
    cover = [struct.unpack_from("<H", d, o + 2 * k)[0] for k in range(nc)]
    o += 2 * nc
    gdiv = struct.unpack_from("<I", d, o)[0]
    gx, gy = struct.unpack_from("<2f", d, o + 4)
    bmin = struct.unpack_from("<3f", d, o + 12)
    bmax = struct.unpack_from("<3f", d, o + 24)
    o += 36
    grid = []
    for _ in range(gdiv * gdiv):
        n = struct.unpack_from("<I", d, o)[0]
        o += 4
        grid.append(list(struct.unpack_from(f"<{n}H", d, o)))
        o += 2 * n
    if o != len(d):
        return None
    return dict(ver=ver, crc=crc, ws=ws, loc=loc, verts=verts, tris=tris, elinks=elinks, doors=doors, cover=cover,
                gdiv=gdiv, gx=gx, gy=gy, bmin=bmin, bmax=bmax, grid=grid)


def build(n):
    out = bytearray(struct.pack("<III", n["ver"], n["crc"], n["ws"]) + n["loc"])
    out += struct.pack("<I", len(n["verts"])) + b"".join(struct.pack("<3f", *v) for v in n["verts"])
    out += struct.pack("<I", len(n["tris"])) + b"".join(struct.pack("<3h3h2H", *t) for t in n["tris"])
    out += struct.pack("<I", len(n["elinks"])) + b"".join(n["elinks"])
    out += struct.pack("<I", len(n["doors"])) + b"".join(n["doors"])
    out += struct.pack("<I", len(n["cover"])) + b"".join(struct.pack("<H", c) for c in n["cover"])
    out += struct.pack("<I2f3f3f", n["gdiv"], n["gx"], n["gy"], *n["bmin"], *n["bmax"])
    for cell in n["grid"]:
        out += struct.pack("<I", len(cell)) + struct.pack(f"<{len(cell)}H", *cell)
    return bytes(out)


def make_grid(n, x_major):
    """Each grid square's triangles: those whose box touches it."""
    g = n["gdiv"]
    grid = [[] for _ in range(g * g)]
    for t, tri in enumerate(n["tris"]):
        ps = [n["verts"][tri[k]] for k in range(3)]
        x0 = min(p[0] for p in ps); x1 = max(p[0] for p in ps)
        y0 = min(p[1] for p in ps); y1 = max(p[1] for p in ps)
        c0 = max(0, min(g - 1, int((x0 - n["bmin"][0]) / n["gx"])))
        c1 = max(0, min(g - 1, int((x1 - n["bmin"][0]) / n["gx"])))
        r0 = max(0, min(g - 1, int((y0 - n["bmin"][1]) / n["gy"])))
        r1 = max(0, min(g - 1, int((y1 - n["bmin"][1]) / n["gy"])))
        for r in range(r0, r1 + 1):
            for c in range(c0, c1 + 1):
                sx0 = n["bmin"][0] + c * n["gx"]
                sy0 = n["bmin"][1] + r * n["gy"]
                if tri_meets_square(ps, sx0, sy0, sx0 + n["gx"], sy0 + n["gy"]):
                    grid[(r * g + c) if x_major else (c * g + r)].append(t)
    return grid


def tri_meets_square(ps, x0, y0, x1, y1, eps=0.0):
    """A triangle (its x, y) and a square overlap: no line between them (the corners' boxes, the triangle's sides)."""
    tx = [p[0] for p in ps]
    ty = [p[1] for p in ps]
    if max(tx) < x0 - eps or min(tx) > x1 + eps or max(ty) < y0 - eps or min(ty) > y1 + eps:
        return False
    corners = [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]
    for i in range(3):
        ax, ay = ps[i][0], ps[i][1]
        bx, by = ps[(i + 1) % 3][0], ps[(i + 1) % 3][1]
        nx, ny = by - ay, ax - bx  # (the side's normal)
        tri_side = nx * (ps[(i + 2) % 3][0] - ax) + ny * (ps[(i + 2) % 3][1] - ay)
        vals = [nx * (cx - ax) + ny * (cy - ay) for cx, cy in corners]
        if tri_side >= 0 and all(v < -eps for v in vals):
            return False
        if tri_side < 0 and all(v > eps for v in vals):
            return False
    return True


def area2(pts):
    return sum(pts[i][0] * pts[(i + 1) % len(pts)][1] - pts[(i + 1) % len(pts)][0] * pts[i][1] for i in range(len(pts)))


def ear_clip(loop, verts, sign):
    """Triangles over a simple polygon (vertex indices, in order), each wound as sign says."""
    idx = list(loop)
    out = []
    guard = 0
    def pt(i):
        return verts[i][0], verts[i][1]
    def inside(p, a, b, c):
        def s(p1, p2, p3):
            return (p1[0] - p3[0]) * (p2[1] - p3[1]) - (p2[0] - p3[0]) * (p1[1] - p3[1])
        d1, d2, d3 = s(p, a, b), s(p, b, c), s(p, c, a)
        return not ((d1 < 0 or d2 < 0 or d3 < 0) and (d1 > 0 or d2 > 0 or d3 > 0))
    while len(idx) > 3 and guard < 10000:
        guard += 1
        clipped = False
        for k in range(len(idx)):
            i0, i1, i2 = idx[k - 1], idx[k], idx[(k + 1) % len(idx)]
            a, b, c = pt(i0), pt(i1), pt(i2)
            cross = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
            if cross * sign <= 1e-6:
                continue  # (a reflex corner, or none at all)
            if any(inside(pt(j), a, b, c) for j in idx if j not in (i0, i1, i2)):
                continue
            out.append((i0, i1, i2))
            idx.pop(k)
            clipped = True
            break
        if not clipped:
            return None  # (not a simple polygon: left as it is)
    if len(idx) == 3:
        out.append(tuple(idx))
    return out


def overlaps_any(new, tris, verts, skip=()):
    """Any of the new triangles (corner triples) over floor an existing triangle (on its level) has already: more than
    a hair of it (the filling put down where triangles not joined to their neighbours lay already, the navmesh two
    deep there; the game walks that badly and Hearthshop's cutting round furniture can't cut it)"""
    def ar(a, b, c):
        return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
    def clip(poly, a, b, s):
        out = []
        for i in range(len(poly)):
            p, q = poly[i], poly[(i + 1) % len(poly)]
            sp, sq = ar(a, b, p) * s, ar(a, b, q) * s
            if sp >= 0:
                out.append(p)
            if (sp > 0 and sq < 0) or (sp < 0 and sq > 0):
                t = sp / (sp - sq)
                out.append((p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t))
        return out
    def inter(t1, t2):
        s = 1 if ar(*t2) > 0 else -1
        poly = list(t1)
        for i in range(3):
            poly = clip(poly, t2[i], t2[(i + 1) % 3], s)
            if len(poly) < 3:
                return 0.0
        return abs(sum(poly[i][0] * poly[(i + 1) % len(poly)][1] - poly[(i + 1) % len(poly)][0] * poly[i][1] for i in range(len(poly)))) / 2
    olds = []
    for ti, t in enumerate(tris):
        if ti in skip:
            continue
        P = [verts[t[k]] for k in range(3)]
        if abs(ar(*P)) < 1e-6:
            continue
        olds.append((P, min(p[0] for p in P), max(p[0] for p in P), min(p[1] for p in P), max(p[1] for p in P), sum(p[2] for p in P) / 3))
    for i, (i0, i1, i2) in enumerate(new):
        P = [verts[i0], verts[i1], verts[i2]]
        if abs(ar(*P)) < 1e-6:
            continue
        x0, x1 = min(p[0] for p in P), max(p[0] for p in P)
        y0, y1 = min(p[1] for p in P), max(p[1] for p in P)
        z = sum(p[2] for p in P) / 3
        cands = [o for o in olds if o[1] < x1 and o[2] > x0 and o[3] < y1 and o[4] > y0 and abs(o[5] - z) < 60]
        # (and the new ones over each other)
        for j, (j0, j1, j2) in enumerate(new):
            if j != i:
                Q = [verts[j0], verts[j1], verts[j2]]
                if abs(ar(*Q)) >= 1e-6:
                    cands.append((Q,))
        for o in cands:
            if inter([(p[0], p[1]) for p in P], [(p[0], p[1]) for p in o[0]]) > 1.0:
                return True
    return False


def fill_holes(d, blocked, log=print, name=""):
    """d: NVNM bytes. blocked(x, y, z): something kept stands there (a hole round it is right). The NVNM again, with
    its open holes filled."""
    n = parse(d)
    if not n or not n["tris"]:
        return d
    verts, tris = n["verts"], n["tris"]
    # (its grid is kept as it is, the new triangles added to the squares they're in: the game's own grid takes in a
    # few triangles just beyond a square too, so made again from nothing it wouldn't be quite the same. Squares go
    # along x first: checked against what it has)
    first_new = len(n["tris"])
    # the triangles' winding (all one way)
    def tri_area(t):
        return area2([verts[t[0]], verts[t[1]], verts[t[2]]])
    sign = 1.0 if sum(1 for t in tris if tri_area(t) > 0) >= len(tris) / 2 else -1.0
    # boundary edges: a side with no neighbour, as its triangle goes (a -> b)
    nxt = {}
    owner = {}
    for ti, t in enumerate(tris):
        for k in range(3):
            if t[3 + k] == -1:
                a, b = t[k], t[(k + 1) % 3]
                nxt.setdefault(a, []).append(b)
                owner[(a, b)] = (ti, k)
    # chained into loops
    used = set()
    loops = []
    for (a, b) in list(owner):
        if (a, b) in used:
            continue
        loop = [a]
        cur = (a, b)
        ok = True
        while True:
            used.add(cur)
            loop.append(cur[1])
            if cur[1] == loop[0]:
                break
            cands = [c for c in nxt.get(cur[1], []) if (cur[1], c) not in used]
            if len(cands) != 1:
                ok = False  # (a vertex the boundary passes twice: not one plain loop)
                break
            cur = (cur[1], cands[0])
        if ok and len(loop) >= 4:
            loops.append(loop[:-1])
    filled = 0
    for loop in loops:
        pts = [verts[i] for i in loop]
        a = area2(pts)
        if a * sign >= 0:
            continue  # (wound as the triangles are: the outside edge, not a hole)
        # a hole: open, or something kept standing in it?
        cx = sum(p[0] for p in pts) / len(pts)
        cy = sum(p[1] for p in pts) / len(pts)
        cz = sum(p[2] for p in pts) / len(pts)
        probes = [(cx, cy)] + [(p[0] * 0.6 + cx * 0.4, p[1] * 0.6 + cy * 0.4) for p in pts]
        hits = sum(1 for (x, y) in probes if blocked(x, y, cz))
        if hits * 2 > len(probes):
            continue
        if max(p[2] for p in pts) - min(p[2] for p in pts) > 60:
            continue  # (round a stair or a slope: left as it is)
        # (a floor in it already: triangles there not joined to those round them, so their sides look like a hole's
        # edge. Filled, the new triangles lay over them: the navmesh two deep there)
        def covered(px, py):
            for t in tris:
                A, B, C = verts[t[0]], verts[t[1]], verts[t[2]]
                if abs(sum(verts[t[k]][2] for k in range(3)) / 3 - cz) > 60:
                    continue
                d1 = (px - B[0]) * (A[1] - B[1]) - (A[0] - B[0]) * (py - B[1])
                d2 = (px - C[0]) * (B[1] - C[1]) - (B[0] - C[0]) * (py - C[1])
                d3 = (px - A[0]) * (C[1] - A[1]) - (C[0] - A[0]) * (py - A[1])
                if not ((d1 < 0 or d2 < 0 or d3 < 0) and (d1 > 0 or d2 > 0 or d3 > 0)):
                    return True
            return False
        if sum(1 for (x, y) in probes if covered(x, y)) * 2 > len(probes):
            log(f"   {name}: a hole's edge round floor already there (triangles not joined): left as it is")
            continue
        new = ear_clip(list(reversed(loop)), verts, sign)
        if not new:
            continue
        if overlaps_any(new, tris, verts):
            log(f"   {name}: a hole left as it is (filled, it would lie over floor there already)")
            continue
        first = len(tris)
        for (i0, i1, i2) in new:
            tris.append([i0, i1, i2, -1, -1, -1, 0, 0])
        # neighbours: each new side to the triangle across it (old or new), both ways
        edge_at = {}
        for ti in range(len(tris)):
            t = tris[ti]
            for k in range(3):
                edge_at[(t[k], t[(k + 1) % 3])] = (ti, k)
        for ti in range(first, len(tris)):
            t = tris[ti]
            for k in range(3):
                other = edge_at.get((t[(k + 1) % 3], t[k]))
                if other:
                    oi, ok_ = other
                    t[3 + k] = oi
                    tris[oi][3 + ok_] = ti
        filled += 1
        hole_area = abs(a) / 2
        log(f"   {name}: a hole filled ({hole_area / 4900:.1f} m2 by {len(loop)} edges, {len(new)} triangles)")
    # ---- notches in the outside edge: a stretch of edge that goes in and comes back out (a nook where a table or a
    # cupboard stood against the wall), closed across where nothing kept stands in it and no triangle's there
    def in_tri(px, py, t):
        a, b, c = verts[t[0]], verts[t[1]], verts[t[2]]
        def s(p1, p2):
            return (px - p2[0]) * (p1[1] - p2[1]) - (p1[0] - p2[0]) * (py - p2[1])
        d1, d2, d3 = s(a, b), s(b, c), s(c, a)
        return not ((d1 < 0 or d2 < 0 or d3 < 0) and (d1 > 0 or d2 > 0 or d3 > 0))
    def on_mesh(px, py, pz):
        return any(in_tri(px, py, tt) and abs(sum(verts[tt[k]][2] for k in range(3)) / 3 - pz) < 60 for tt in tris)
    def pocket_ok(poly):
        zs = [verts[i][2] for i in poly]
        if max(zs) - min(zs) > 30:
            return False
        pz = sum(zs) / len(zs)
        pts = [verts[i] for i in poly]
        x0 = min(p[0] for p in pts); x1 = max(p[0] for p in pts)
        y0 = min(p[1] for p in pts); y1 = max(p[1] for p in pts)
        def inside_poly(px, py):
            c = False
            for k in range(len(pts)):
                ax, ay = pts[k][0], pts[k][1]
                bx, by = pts[k - 1][0], pts[k - 1][1]
                if (ay > py) != (by > py) and px < (bx - ax) * (py - ay) / (by - ay) + ax:
                    c = not c
            return c
        step = 16.0
        y = y0 + step / 2
        n_in = 0
        while y < y1:
            x = x0 + step / 2
            while x < x1:
                if inside_poly(x, y):
                    n_in += 1
                    if blocked(x, y, pz) or on_mesh(x, y, pz):
                        return False
                x += step
            y += step
        return n_in > 0
    for loop in [l for l in loops if area2([verts[i] for i in l]) * sign > 0]:
        L = list(loop)
        i = 0
        guard = 0
        while i < len(L) and guard < 2000:
            guard += 1
            best = None
            for k in range(2, min(14, len(L) - 1)):
                j = (i + k) % len(L)
                vi, vj = verts[L[i]], verts[L[j]]
                if math.hypot(vi[0] - vj[0], vi[1] - vj[1]) > 260:
                    continue
                poly = [L[(i + q) % len(L)] for q in range(k + 1)]
                pa = area2([verts[q] for q in poly])
                if pa * sign >= 0 or abs(pa) / 2 > 6.0 * 4900 or abs(pa) / 2 < 0.4 * 4900:
                    continue  # (not a notch in: the mesh bulging out; too big a gap to be a nook; or a sliver along a
                    # wall, the room the game leaves people from it)
                if not pocket_ok(poly):
                    continue
                best = (k, poly)
            if not best:
                i += 1
                continue
            k, poly = best
            new = ear_clip(list(reversed(poly)), verts, sign)
            if not new or overlaps_any(new, tris, verts):
                i += 1
                continue
            first2 = len(tris)
            for (i0, i1, i2) in new:
                tris.append([i0, i1, i2, -1, -1, -1, 0, 0])
            edge_at = {}
            for ti in range(len(tris)):
                tt = tris[ti]
                for q in range(3):
                    edge_at[(tt[q], tt[(q + 1) % 3])] = (ti, q)
            for ti in range(first2, len(tris)):
                tt = tris[ti]
                for q in range(3):
                    other = edge_at.get((tt[(q + 1) % 3], tt[q]))
                    if other:
                        oi, oq = other
                        tt[3 + q] = oi
                        tris[oi][3 + oq] = ti
            filled += 1
            log(f"   {name}: a nook closed ({abs(area2([verts[q] for q in poly])) / 2 / 4900:.1f} m2, {len(new)} triangles)")
            # the edge goes straight across it now
            drop = {(i + q) % len(L) for q in range(1, k)}
            L = [v for idx, v in enumerate(L) if idx not in drop]
            i = (i if i < len(L) else 0) + 1
    if not filled:
        return d
    if len(tris) > 32767:
        return d
    g = n["gdiv"]
    for ti in range(first_new, len(tris)):
        ps = [verts[tris[ti][k]] for k in range(3)]
        for r in range(g):
            for c in range(g):
                sx0 = n["bmin"][0] + c * n["gx"]
                sy0 = n["bmin"][1] + r * n["gy"]
                if tri_meets_square(ps, sx0, sy0, sx0 + n["gx"], sy0 + n["gy"]):
                    n["grid"][r * g + c].append(ti)
    return build(n)


def refine(d, max_edge=36.0, min_area=200.0, log=print, name=""):
    """d: NVNM bytes. The NVNM again with its triangles split until no side is longer than max_edge (each long side cut
    in two, in both the triangles along it), over the same floor. Small triangles let the DLL take out just the ones
    under a piece of furniture put down in the shop (Customers.cpp, CutNavmesh), so the game's own pathing goes round
    it. Every triangle keeps its number (the ones split keep one half, the other half is added at the end), so the
    door, edge links and cover lists still find theirs; a triangle with a door or a link to another navmesh is never
    split, and a side linked to another navmesh never moves. A triangle smaller than min_area isn't cut for itself (a
    sliver along a wall), only with the one beside it."""
    n = parse(d)
    if not n or not n["tris"]:
        return d
    verts, tris = n["verts"], n["tris"]
    LINK = 7
    door_tris = {struct.unpack_from("<H", b, 0)[0] for b in n["doors"]}
    # every side with a neighbour in this mesh has it back, along the same two vertices: else left as it is
    for ti, t in enumerate(tris):
        for k in range(3):
            o = t[3 + k]
            if t[6] & (1 << k) or o < 0:
                continue
            a, b = t[k], t[(k + 1) % 3]
            if o >= len(tris) or not any(tris[o][j] == b and tris[o][(j + 1) % 3] == a for j in range(3)):
                log(f"   {name}: not refined (a neighbour that doesn't share its side)")
                return d
    def length(a, b):
        return math.hypot(verts[a][0] - verts[b][0], verts[a][1] - verts[b][1])
    def splittable(ti, k):
        """this side, and the next one round, of triangle ti can be cut (not linked out, no door on it)"""
        t = tris[ti]
        return ti not in door_tris and not (t[6] & (1 << k)) and not (t[6] & (1 << ((k + 1) % 3)))
    def split_half(ti, k, m):
        """triangle ti's side k (its vertices k, k+1) cut at vertex m: ti keeps (k, m, k+2); the other half added"""
        t = tris[ti]
        a, b, c = t[k], t[(k + 1) % 3], t[(k + 2) % 3]
        t[(k + 1) % 3] = m
        t[7] = 0  # (its cover marks no longer fit its sides)
        tris.append([m, b, c, -1, -1, -1, t[6] & ~LINK, 0])
    import heapq
    # each side (a -> b) to its triangle and place in it: the one across a side is the one with (b -> a)
    edge_at = {}
    for x, tt in enumerate(tris):
        for q in range(3):
            edge_at[(tt[q], tt[(q + 1) % 3])] = (x, q)
    heap = []
    def area(x):
        p0, p1, p2 = (verts[tris[x][q]] for q in range(3))
        return abs((p1[0] - p0[0]) * (p2[1] - p0[1]) - (p2[0] - p0[0]) * (p1[1] - p0[1])) / 2
    def push(x):
        tt = tris[x]
        if area(x) < min_area:
            return  # (a sliver along a wall: cut no smaller)
        for q in range(3):
            L = length(tt[q], tt[(q + 1) % 3])
            if L > max_edge:
                heapq.heappush(heap, (-L, x, q, tt[q], tt[(q + 1) % 3]))
    for x in range(len(tris)):
        push(x)
    splits = 0
    while heap:
        _, ti, k, a, b = heapq.heappop(heap)
        t = tris[ti]
        if t[k] != a or t[(k + 1) % 3] != b or not splittable(ti, k):
            continue  # (that side's been cut since, or can't be)
        other = edge_at.get((b, a))
        if other and not splittable(*other):
            continue
        if len(tris) + 2 > 32000 or len(verts) + 1 > 32000:
            log(f"   {name}: refining stopped at {len(tris)} triangles (the most a navmesh takes)")
            break
        verts.append([(verts[a][0] + verts[b][0]) / 2, (verts[a][1] + verts[b][1]) / 2, (verts[a][2] + verts[b][2]) / 2])
        m = len(verts) - 1
        touched = [ti] + ([other[0]] if other else [])
        for x in touched:
            tt = tris[x]
            for q in range(3):
                edge_at.pop((tt[q], tt[(q + 1) % 3]), None)
        split_half(ti, k, m)
        touched.append(len(tris) - 1)
        if other:
            split_half(other[0], other[1], m)
            touched.append(len(tris) - 1)
        for x in touched:
            tt = tris[x]
            for q in range(3):
                edge_at[(tt[q], tt[(q + 1) % 3])] = (x, q)
            push(x)
        splits += 1
    # the neighbours outside the split ones still point at the triangle that had that side: set them all again by
    # shared sides (links out kept), now nothing's moving
    edge_at = {}
    for x, tt in enumerate(tris):
        for q in range(3):
            edge_at[(tt[q], tt[(q + 1) % 3])] = (x, q)
    for x, tt in enumerate(tris):
        for q in range(3):
            if tt[6] & (1 << q):
                continue
            other = edge_at.get((tt[(q + 1) % 3], tt[q]))
            tt[3 + q] = other[0] if other else -1
    if not splits:
        return d
    n["grid"] = make_grid(n, True)
    log(f"   {name}: refined to {len(tris)} triangles ({splits} sides cut)")
    return build(n)
