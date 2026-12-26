"""Films tumbling pieces of meat, bone and steel as sprite sheets for the enhanced picture (pack_effects.py packs them).

    python tools/fx/film_gibs.py DONOR OUT.npz

DONOR is the checkout that holds the in-house gore and debris kits (assets/fx). The steel parts are built here.
Every piece is filmed in FRAMES steps of a full turn about the picture's x axis, square on, without light:
albedo (linear) with coverage, and the surface normal (x right, y down, z to the viewer). numpy and Pillow only.
"""
import math
import os
import sys

import numpy as np

CELL, FRAMES, SS = 80, 12, 4
MEAT = ['meat_00', 'meat_01', 'meat_02', 'meat_03', 'meat_04', 'meat_06', 'meat_07', 'meat_09', 'strip_00', 'strip_03', 'sinew_01', 'joint_00']
ORGANS = ['heart', 'liver', 'kidney', 'lung', 'brain_half', 'eye', 'bowel_pile', 'spleen']
BONES = [('meat', 'bone_00'), ('meat', 'rib_00'), ('organs', 'jaw'), ('organs', 'skull_half')]


def unit(v):
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-9)


def lin(c):
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def srgb(c):
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * np.maximum(c, 0) ** (1 / 2.4) - 0.055)


def turn(ax, a):
    x, y, z = unit(np.asarray(ax, float))
    c, s = math.cos(a), math.sin(a)
    return np.array([[c + x * x * (1 - c), x * y * (1 - c) - z * s, x * z * (1 - c) + y * s],
                     [y * x * (1 - c) + z * s, c + y * y * (1 - c), y * z * (1 - c) - x * s],
                     [z * x * (1 - c) - y * s, z * y * (1 - c) + x * s, c + z * z * (1 - c)]])


class Mesh:
    """Triangles with per-corner position, normal, tangent, uv and occlusion."""

    def __init__(self, pos, normal, tangent, uv, occlusion, sample):
        self.pos, self.normal, self.tangent, self.uv, self.occ, self.sample = pos, normal, tangent, uv, occlusion, sample
        self.radius = float(np.linalg.norm(pos.reshape(-1, 3), axis=1).max())


def kit_mesh(part, tex):
    v, f = part['vertices'], part['lods'][0].astype(int)
    pos = v['pos'].astype(np.float64)
    pos = pos - 0.5 * (pos.max(0) + pos.min(0))
    n, t = unit(v['normal'][:, :3].astype(float)), v['tangent'].astype(float) / 127
    alb, nrm = tex
    h, w = alb.shape[:2]

    def sample(uv, N, T, sign, occ):
        x = np.clip((uv[:, 0] * w).astype(int), 0, w - 1); y = np.clip((uv[:, 1] * h).astype(int), 0, h - 1)
        a = alb[y, x]
        xy = nrm[np.clip(y * nrm.shape[0] // h, 0, nrm.shape[0] - 1), np.clip(x * nrm.shape[1] // w, 0, nrm.shape[1] - 1)] * 2 - 1
        z = np.sqrt(np.clip(1 - (xy * xy).sum(1), 0, 1))
        B = np.cross(N, T) * sign[:, None]
        return a[:, :3] * (a[:, 3:4] ** 0.8) * (0.35 + 0.65 * occ[:, None]), unit(T * xy[:, :1] + B * xy[:, 1:2] + N * z[:, None])
    return Mesh(pos[f], n[f], t[f], v['uv'][f] / 65535.0, v['mask'][f][:, :, 0] / 255.0, sample)


# ---- steel parts ---------------------------------------------------------------------------------------------------------
def hash2(x, y):
    return np.modf(np.abs(np.sin(x * 127.1 + y * 311.7) * 43758.5453))[0]


def noise2(x, y):
    i, j = np.floor(x), np.floor(y)
    u, v = x - i, y - j
    u, v = u * u * (3 - 2 * u), v * v * (3 - 2 * v)
    return (hash2(i, j) * (1 - u) + hash2(i + 1, j) * u) * (1 - v) + (hash2(i, j + 1) * (1 - u) + hash2(i + 1, j + 1) * u) * v


def steel(tone, paint=None, stripe=0.0):
    def sample(uv, N, T, sign, occ):
        x, y = uv[:, 0] * 9, uv[:, 1] * 9
        g = 0.55 * noise2(x, y) + 0.30 * noise2(x * 3.1, y * 3.1) + 0.15 * noise2(x * 9.7, y * 9.7)
        scratch = np.maximum(0, noise2(x * 1.3 + y * 0.2, y * 34) - 0.74) * 2.4
        c = np.array(tone)[None] * (0.55 + 0.75 * g + scratch)[:, None]
        if paint is not None:
            worn = np.clip((g - 0.42) * 7, 0, 1)[:, None]
            c = c * worn + np.array(paint)[None] * (0.75 + 0.5 * g)[:, None] * (1 - worn)
        soot = np.clip((noise2(x * 0.7 + 3, y * 0.7) - 0.45) * 3, 0, 0.75)[:, None]
        c = c * (1 - soot) + 0.012 * soot
        k = np.stack([noise2(x * 4 + 5, y * 4) - 0.5, noise2(x * 4, y * 4 + 9) - 0.5], 1) * 0.35
        B = np.cross(N, T) * sign[:, None]
        return np.clip(c, 0, 1) * (0.4 + 0.6 * occ[:, None]), unit(N + T * k[:, :1] + B * k[:, 1:])
    return sample


def flat_mesh(tris, sample, smooth=None):
    p = np.asarray(tris, float)
    p = p - 0.5 * (p.reshape(-1, 3).max(0) + p.reshape(-1, 3).min(0))
    n = unit(np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0]))[:, None].repeat(3, 1)
    if smooth is not None:
        n = np.asarray(smooth, float)
    ref = np.where(np.abs(n[..., 2:]) < 0.9, np.array([0.0, 0, 1]), np.array([1.0, 0, 0]))
    t = unit(np.cross(ref, n))
    b = np.cross(n, t)
    uv = np.stack([(p * t).sum(-1), (p * b).sum(-1)], -1) * 0.35 + 0.5
    return Mesh(p, n, np.concatenate([t, np.ones(t.shape[:-1] + (1,))], -1), uv, np.ones(p.shape[:2]), sample)


def quad(a, b, c, d):
    return [[a, b, c], [a, c, d]]


def extrude(outline, hole, depth):
    """A flat ring with walls; outline and hole have as many points as each other, counter-clockwise."""
    out, n = [], len(outline)
    o, h = np.asarray(outline, float), np.asarray(hole, float)
    P = lambda q, z: np.array([q[0], q[1], z])
    for i in range(n):
        j = (i + 1) % n
        out += quad(P(o[i], depth), P(o[j], depth), P(h[j], depth), P(h[i], depth))
        out += quad(P(h[i], -depth), P(h[j], -depth), P(o[j], -depth), P(o[i], -depth))
        out += quad(P(o[i], -depth), P(o[j], -depth), P(o[j], depth), P(o[i], depth))
        out += quad(P(h[i], depth), P(h[j], depth), P(h[j], -depth), P(h[i], -depth))
    return out


def gear(teeth=13, bite=0.62):
    n = teeth * 4
    a = np.arange(n) / n * 2 * math.pi
    r = np.where((np.arange(n) % 4) < 2, 1.0, 0.80)
    o = np.stack([r * np.cos(a), r * np.sin(a)], 1)
    h = np.stack([0.36 * np.cos(a), 0.36 * np.sin(a)], 1)
    keep = int(n * bite)                          # blown apart: a sector is gone
    tris = []
    P = lambda q, z: np.array([q[0], q[1], z])
    for i in range(keep):
        j = i + 1
        tris += quad(P(o[i], .16), P(o[j], .16), P(h[j], .16), P(h[i], .16)) + quad(P(h[i], -.16), P(h[j], -.16), P(o[j], -.16), P(o[i], -.16))
        tris += quad(P(o[i], -.16), P(o[j], -.16), P(o[j], .16), P(o[i], .16)) + quad(P(h[i], .16), P(h[j], .16), P(h[j], -.16), P(h[i], -.16))
    for i, s in ((0, 1), (keep, -1)):
        q = quad(P(h[i], -.16), P(o[i], -.16), P(o[i], .16), P(h[i], .16))
        tris += q if s > 0 else [t[::-1] for t in q]
    return tris


def plate(seed, nx=18, ny=14, bend=1.5):
    """Torn, buckled sheet; both faces."""
    rng = np.random.default_rng(seed)
    x, y = np.meshgrid(np.linspace(-1, 1, nx), np.linspace(-0.72, 0.72, ny))
    edge = 1 - 0.30 * noise2(np.arctan2(y, x) * 2.7 + seed, np.zeros_like(x) + seed)
    x, y = x * edge, y * edge
    z = 0.30 * np.sin(x * bend + seed) + 0.22 * np.sin(y * 2.6 + x * 1.7 + seed) + 0.10 * (rng.uniform(size=x.shape) - 0.5)
    p = np.stack([x, y, z], -1)
    tris = []
    for j in range(ny - 1):
        for i in range(nx - 1):
            tris += quad(p[j, i], p[j, i + 1], p[j + 1, i + 1], p[j + 1, i])
    back = [[c - [0, 0, 0.05], b - [0, 0, 0.05], a - [0, 0, 0.05]] for a, b, c in tris]
    return tris + back


def tube(path, r, sides=12, taper=None):
    path = np.asarray(path, float)
    d = unit(np.gradient(path, axis=0))
    ref = np.array([0.13, 0.31, 0.94])
    u = unit(np.cross(d, ref)); v = np.cross(d, u)
    a = np.arange(sides) / sides * 2 * math.pi
    rr = np.full(len(path), r) if taper is None else r * np.asarray(taper)
    ring = path[:, None] + (u[:, None] * np.cos(a)[None, :, None] + v[:, None] * np.sin(a)[None, :, None]) * rr[:, None, None]
    tris = []
    for i in range(len(path) - 1):
        for k in range(sides):
            m = (k + 1) % sides
            tris += quad(ring[i, k], ring[i, m], ring[i + 1, m], ring[i + 1, k])
    for i, s in ((0, -1), (len(path) - 1, 1)):
        for k in range(sides):
            m = (k + 1) % sides
            t = [path[i], ring[i, k], ring[i, m]]
            tris.append(t if s > 0 else t[::-1])
    return tris


def boxes(rows):
    tris = []
    for (cx, cy, cz), (sx, sy, sz) in rows:
        c = np.array([[(i & 1) * 2 - 1, (i >> 1 & 1) * 2 - 1, (i >> 2 & 1) * 2 - 1] for i in range(8)], float) * [sx, sy, sz] + [cx, cy, cz]
        for a, b, d, e in ((1, 3, 7, 5), (2, 0, 4, 6), (3, 2, 6, 7), (0, 1, 5, 4), (4, 5, 7, 6), (2, 3, 1, 0)):
            tris += quad(c[a], c[b], c[d], c[e])
    return tris


def steel_parts():
    grey, dark, warm = (0.46, 0.48, 0.52), (0.20, 0.21, 0.24), (0.50, 0.42, 0.33)
    s = np.linspace(0, 1, 60)
    spring = np.stack([0.42 * np.cos(s * 6 * 2 * math.pi), 0.42 * np.sin(s * 6 * 2 * math.pi), (s - 0.5) * 2.0], 1)
    bent = np.stack([np.linspace(-1, 1, 14), 0.42 * np.sin(np.linspace(-0.4, 2.0, 14)), 0.15 * np.cos(np.linspace(0, 3, 14))], 1)
    rod = [[x, 0, 0] for x in (-1.0, -0.98, -0.35, -0.34, 0.30, 0.31, 0.98, 1.0)]
    beam = boxes([((0, 0, 0), (1.0, 0.07, 0.26)), ((0, 0.24, 0), (0.96, 0.05, 0.30)), ((0, -0.24, 0), (0.90, 0.05, 0.30))])
    board = boxes([((0, 0, 0), (0.9, 0.62, 0.05)), ((0.3, 0.15, 0.12), (0.26, 0.20, 0.08)), ((-0.4, -0.2, 0.12), (0.16, 0.26, 0.07)),
                   ((-0.25, 0.35, 0.14), (0.10, 0.10, 0.12)), ((0.5, -0.35, 0.10), (0.22, 0.06, 0.05)), ((0.05, -0.38, 0.10), (0.07, 0.07, 0.06))])
    return [flat_mesh(gear(), steel(grey)), flat_mesh(plate(3), steel(grey, (0.05, 0.10, 0.22))), flat_mesh(plate(8, bend=2.6), steel(warm, (0.30, 0.03, 0.02))),
            flat_mesh(tube(bent, 0.24, 14), steel(dark)), flat_mesh(tube(spring, 0.10, 8), steel(grey)),
            flat_mesh(tube(rod, 0.34, 16, [0.4, 0.42, 0.42, 1.0, 1.0, 0.55, 0.55, 0.5]), steel(grey)),
            flat_mesh(beam, steel(dark, (0.42, 0.24, 0.02))), flat_mesh(board, steel((0.06, 0.20, 0.09)))]


# ---- camera --------------------------------------------------------------------------------------------------------------
def film(mesh, R, scale):
    """One picture, CELL * SS square: albedo, normal, coverage of the nearest surface."""
    W = CELL * SS
    p = mesh.pos @ R.T
    s = p * scale * W * 0.5
    e1, e2 = s[:, 1] - s[:, 0], s[:, 2] - s[:, 0]
    area = 0.5 * np.abs(e1[:, 0] * e2[:, 1] - e1[:, 1] * e2[:, 0])
    face = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])[:, 2]
    keep = np.nonzero((face > 0) & (area > 0.01))[0]
    count = np.ceil(area[keep] * 5 + 6).astype(int)
    tri = np.repeat(keep, count)
    rng = np.random.default_rng(7)
    a, b = rng.random(len(tri)), rng.random(len(tri))
    flip = a + b > 1
    a, b = np.where(flip, 1 - a, a), np.where(flip, 1 - b, b)
    w = np.stack([1 - a - b, a, b], 1)
    mix = lambda q: (q[tri] * (w[..., None] if q.ndim == 3 else w)).sum(1)
    q = mix(s)
    x, y = np.floor(q[:, 0] + W / 2).astype(int), np.floor(W / 2 - q[:, 1]).astype(int)
    ok = (x >= 0) & (x < W) & (y >= 0) & (y < W)
    order = np.argsort(q[:, 2], kind='stable'); order = order[ok[order]]
    at = np.full(W * W, -1); at[y[order] * W + x[order]] = order
    hit = np.nonzero(at >= 0)[0]
    i = at[hit]
    pick = lambda c: (c[tri[i]] * w[i][..., None]).sum(1)
    T = mesh.tangent[tri[i], 0]
    alb, n = mesh.sample(pick(mesh.uv), unit(pick(mesh.normal)), unit(T[:, :3]), np.where(T[:, 3] < 0, -1.0, 1.0), (mesh.occ[tri[i]] * w[i]).sum(1))
    n = n @ R.T
    A, N, C = np.zeros((W * W, 3)), np.zeros((W * W, 3)), np.zeros(W * W)
    A[hit], N[hit], C[hit] = alb, n * [1, -1, 1], 1
    A, N, C = A.reshape(W, W, 3), N.reshape(W, W, 3), C.reshape(W, W)
    # pinholes between samples
    for _ in range(2):
        near = sum(np.roll(C, d, ax) for d, ax in ((1, 0), (-1, 0), (1, 1), (-1, 1)))
        fill = (C == 0) & (near >= 3)
        for M in (A, N):
            M[fill] = (sum(np.roll(M, d, ax) for d, ax in ((1, 0), (-1, 0), (1, 1), (-1, 1))) / np.maximum(near, 1)[..., None])[fill]
        C[fill] = 1
    f = lambda M: M.reshape(CELL, SS, CELL, SS, -1).mean((1, 3))
    c = f(C)[..., 0]
    return f(A) / np.maximum(c, 1e-3)[..., None], unit(f(N) + [0, 0, 1e-6]), c


def spread(img, cover, steps=6):
    """Carries the colour of the rim out over the empty part of a cell, so filtering at the edge finds no black."""
    img, k = img.copy(), (cover > 0.02).astype(float)
    img *= k[..., None]
    for _ in range(steps):
        n = sum(np.roll(k, d, ax) for d, ax in ((1, 0), (-1, 0), (1, 1), (-1, 1)))
        s = sum(np.roll(img, d, ax) for d, ax in ((1, 0), (-1, 0), (1, 1), (-1, 1)))
        m = (k == 0) & (n > 0)
        img[m] = s[m] / n[m][..., None]
        k[m] = 1
    return img


def main():
    donor, out = sys.argv[1], sys.argv[2]
    sys.path.insert(0, os.path.join(donor, 'art_sources', 'gore'))
    import gkit
    fx = os.path.join(donor, 'assets', 'fx')
    kits = {}
    for name in ('meat', 'organs'):
        parts, _ = gkit.read_kit(f'{fx}/gore/{name}.gkit')
        a = gkit.read_texture(f'{fx}/gore/{name}_albedo.gtex').astype(np.float32) / 255
        a[..., :3] = lin(a[..., :3])
        kits[name] = ({p['name']: p for p in parts}, (a, gkit.read_texture(f'{fx}/gore/{name}_normal.gtex').astype(np.float32) / 255))
    wanted = [('meat', n) for n in MEAT] + [('organs', n) for n in ORGANS] + BONES
    meshes = [kit_mesh(kits[k][0][n], kits[k][1]) for k, n in wanted]
    names = [n for _, n in wanted]
    steel_set = steel_parts()
    meshes += steel_set
    names += ['gear', 'plate_blue', 'plate_red', 'pipe', 'spring', 'piston', 'beam', 'board']
    rng = np.random.default_rng(12)
    colour = np.zeros((len(meshes), FRAMES, CELL, CELL, 4), np.float32)
    normal = np.zeros((len(meshes), FRAMES, CELL, CELL, 2), np.float32)
    for m, mesh in enumerate(meshes):
        start = turn(rng.normal(size=3), rng.uniform(0, 6.283))
        lean = turn((0, 0, 1), rng.uniform(-0.5, 0.5))
        fit = 0.94 / mesh.radius
        for f in range(FRAMES):
            a, n, c = film(mesh, lean @ turn((1, 0, 0), f / FRAMES * 2 * math.pi) @ start, fit)
            colour[m, f, ..., :3], colour[m, f, ..., 3] = srgb(np.clip(spread(a, c), 0, 1)), c
            normal[m, f] = spread(n, c)[..., :2]
        print(names[m], 'radius %.2f' % mesh.radius, flush=True)
    np.savez_compressed(out, names=np.array(names), radius=np.array([m.radius for m in meshes]), organic=len(wanted), bones=len(BONES),
                        colour=(colour * 255 + 0.5).astype(np.uint8), normal=((normal * 0.5 + 0.5) * 255 + 0.5).astype(np.uint8))


if __name__ == '__main__':
    main()
