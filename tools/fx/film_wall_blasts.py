"""Films blasts that go off beside the walls of a room (pack_effects.py packs them).

    python tools/fx/film_wall_blasts.py DONOR OUT_DIR NAME... [--cell 0.0145] [--res 256] [--sheet PREVIEW.png]

DONOR is the checkout that holds the in-house gas solver (art_sources/explosion). This adds solid walls to it, so gas that
meets one is turned along it and nothing is pressed or cut afterwards. The left and the rear wall are mirror planes of the
pressure solve, like the solver's own floor. The front wall is a low block the gas can roll over: the game shows only its
ledge. Needs torch; PYRO_DEVICE picks the device (cpu, cuda), FILM_THREADS the processor threads and
FILM_MEMORY limits the graphics memory (MiB).

Lengths are in fireball radii, time in seconds; the ground below the blast is the origin, x right, y up, z to the viewer.
The picture is that of the free blasts (camera 35 degrees down), sheared so that a side wall leans outward as the game
draws it. Writes OUT_DIR/wall_<name>.npz: alpha, fire, lit from the left, right, above and the front, the motion of the gas,
and for every frame its time and the centre and half size of the picture.
"""
import math
import os
import sys
import time
from pathlib import Path

import numpy as np

# left, rear, front: how far away that wall is (None: open). kin: which free blast it is like. seed: its own shape.
BLASTS = {
    'side_a': dict(left=.22, kin='a', seed=101),
    'side_b': dict(left=.55, kin='b', seed=17),
    'side_c': dict(left=.95, kin='a', seed=303),
    'rear_a': dict(rear=.45, kin='b', seed=71),
    'rear_b': dict(rear=.90, kin='a', seed=59),
    'front': dict(front=.40, kin='a', seed=83),
    'corner_rear': dict(left=.35, rear=.55, kin='a', seed=29),
    'corner_front': dict(left=.35, front=.40, kin='b', seed=47),
}
ORDER = list(BLASTS)
PITCH = math.radians(35)
LEAN = .47 * math.cos(PITCH) / 1.2        # a side wall on the page: .47 outward for 1 up, and a page pixel is 1.2 times as tall as wide
FRAMES, LAST, START = 36, 1.30, .45       # as the free blasts
CURB = .42                                # height of the front wall


def frame_time(i):
    return 0.008 + (LAST - 0.008) * (i / (FRAMES - 1)) ** 1.55


def smooth_size(n):
    """The next size the transform is quick with."""
    n = int(math.ceil(n / 2) * 2)
    while True:
        m = n
        for p in (2, 3, 5):
            while m % p == 0:
                m //= p
        if m == 1:
            return n
        n += 2


def main():
    opt = {'cell': '0.0145', 'res': '256', 'sheet': '', 'frames': '0'}
    words, args = sys.argv[1:], []
    while words:
        w = words.pop(0)
        if w.startswith('--'):
            opt[w[2:]] = words.pop(0)
        else:
            args.append(w)
    donor, out, names = args[0], Path(args[1]), args[2:] or ORDER
    sys.path.insert(0, os.path.join(donor, 'art_sources', 'explosion'))
    import torch
    import torch.nn.functional as F
    import blasts
    import pyro_render
    import pyro_sim
    from pyro_sim import DEV, Pyro
    torch.set_num_threads(int(os.environ.get('FILM_THREADS', '4')))
    if DEV == 'cuda' and os.environ.get('FILM_MEMORY'):
        torch.cuda.set_per_process_memory_fraction(min(1.0, int(os.environ['FILM_MEMORY']) * 2 ** 20 / torch.cuda.mem_get_info()[1]))

    def noise3(shape, cells, seed, octaves=3, gain=0.55, channels=1, dev=DEV):
        """The solver's own noise for boxes that are not cubes: `cells` to the longest side, as large in every direction."""
        g = torch.Generator(device=dev).manual_seed(int(seed))
        noise = torch.zeros((channels,) + tuple(shape), device=dev)
        amp, total = 1.0, 0.0
        for o in range(octaves):
            c = [max(2, int(round(cells * 2 ** o * n / max(shape)))) for n in shape]
            lo = torch.randn([1, channels] + [k + 3 for k in c], device=dev, generator=g)
            up = F.interpolate(lo, size=tuple(int(n * (k + 3) / k) for n, k in zip(shape, c)), mode='trilinear', align_corners=False)
            noise += amp * up[0, :, :shape[0], :shape[1], :shape[2]]
            total += amp * amp
            amp *= gain
        return noise / math.sqrt(total)

    pyro_sim.noise3 = noise3

    class Walled(Pyro):
        """The solver in a box that ends at the walls."""

        def __init__(self, cell, seed, left=None, rear=None, front=None, **kw):
            super().__init__(n=8, size=8 * cell, seed=seed, **kw)          # parameters and defaults
            self.h = h = cell
            self.left, self.rear, self.front = left, rear, front
            far = 1.95
            x0 = -left if left is not None else -far
            nx = smooth_size((far - x0) / h)
            ny = smooth_size(3.3 / h)
            z0 = -rear if rear is not None else -(far if front is None else 1.8)
            z1 = front + 1.15 if front is not None else far
            nz = smooth_size((z1 - z0) / h)
            self.shape = (nz, ny, nx)
            self.low = (x0, 0.0, z0)
            self.span = (nx * h, ny * h, nz * h)
            self.size = max(self.span)
            self.mirror = (left is not None, True, rear is not None)              # x, y, z
            self.u = torch.zeros((3,) + self.shape, device=DEV)
            self.q = torch.zeros((4,) + self.shape, device=DEV)
            self.q[3] = noise3(self.shape, 3.2 * self.size, seed * 61 + 5, 3, 0.6)[0].mul_(0.33).add_(0.5).clamp_(0, 1)
            c = [(torch.arange(n, device=DEV, dtype=torch.float32) + 0.5) * h + lo for n, lo in zip((nx, ny, nz), self.low)]
            self.cx, self.cy, self.cz = c[0][None, None, :], c[1][None, :, None], c[2][:, None, None]
            self.host = [v.cpu() for v in (self.cx, self.cy, self.cz)]
            full = [n * (2 if m else 1) for n, m in zip((nx, ny, nz), self.mirror)]
            k = [torch.fft.rfftfreq(full[0], d=h, device=DEV), torch.fft.fftfreq(full[1], d=h, device=DEV), torch.fft.fftfreq(full[2], d=h, device=DEV)]
            k = [v * 2 * math.pi for v in k]
            k[0][-1] = 0
            k[1][full[1] // 2] = 0
            k[2][full[2] // 2] = 0
            self.kx, self.ky, self.kz = k[0][None, None, :], k[1][None, :, None], k[2][:, None, None]
            self.full = (full[2], full[1], full[0])
            self.inside = None
            if front is not None:
                # Cells inside the front wall, and for each the cell across the nearer face whose gas it mirrors.
                kf, jc = int(round((front - z0) / h)), int(round(CURB / h))
                k, j, i = torch.meshgrid(torch.arange(kf, nz, device=DEV), torch.arange(jc, device=DEV), torch.arange(nx, device=DEV), indexing='ij')
                top = (jc - j) < (k - kf + 1)
                k2 = torch.where(top, k, (2 * kf - 1 - k).clamp(min=0))
                j2 = torch.where(top, 2 * jc - 1 - j, j)
                at = lambda a, b: (a * (ny * nx) + b * nx + i).reshape(-1)
                self.inside, self.across = at(k, j), at(k2, j2)
                top = top.reshape(-1)
                one = torch.ones(top.shape, device=DEV)
                self.turn = (one, torch.where(top, -one, one), torch.where(top, one, -one))

        def fill(self, a, turn=False):
            """Gives the cells inside the front wall the gas (or, turned, the wind) in front of it."""
            if self.inside is not None:
                for i in range(a.shape[0]):
                    f = a[i].reshape(-1)
                    got = f[self.across]
                    f[self.inside] = got * self.turn[i] if turn else got

        def clear(self, a):
            if self.inside is not None:
                for i in range(a.shape[0]):
                    a[i].reshape(-1)[self.inside] = 0

        def _fwd(self, a, odd):
            """odd: the axis (0 x, 1 y, 2 z) on which the field changes its sign behind a wall."""
            for axis, dim in ((0, 2), (1, 1), (2, 0)):
                if self.mirror[axis]:
                    b = a.flip(dim)
                    a = torch.cat([a, -b if odd == axis else b], dim)
            return torch.fft.rfftn(a)

        def _inv(self, a):
            nz, ny, nx = self.shape
            return torch.fft.irfftn(a, s=self.full)[:nz, :ny, :nx].contiguous()

        def project(self, div):
            for _ in range(1 if self.inside is None else 2):
                self.fill(self.u, True)
                self.fill(div[None])
                self.solve(div)

        def solve(self, div):
            f = [self._fwd(self.u[i], i) for i in range(3)]
            k2 = self.kx ** 2 + self.ky ** 2 + self.kz ** 2
            k2[k2 == 0] = 1e30
            c = self.kx * f[0]
            c += self.ky * f[1]
            c += self.kz * f[2]
            c += 1j * self._fwd(div, 3)
            c /= k2
            damp = torch.exp(-((k2 / (math.pi / self.h) ** 2).clamp(max=4.0) / 0.92) ** 8)
            del k2
            for i, k in enumerate((self.kx, self.ky, self.kz)):
                a = (f[i] - k * c) * damp
                f[i] = None
                self.u[i] = self._inv(a)
                del a

        def _grid(self, u, dt):
            g = torch.empty(self.shape + (3,), device=DEV)
            for i, c in enumerate((self.cx, self.cy, self.cz)):
                p = c - u[i] * dt
                if self.mirror[i]:
                    p = p.clamp_(min=self.low[i] + 0.5 * self.h, max=self.low[i] + self.span[i] - 0.5 * self.h)
                g[..., i] = (p - self.low[i]) * (2.0 / self.span[i]) - 1.0
            return g

        def advect(self, dt):
            self.fill(self.u, True)
            self.fill(self.q)
            g = self._grid(self.u, 0.5 * dt)
            um = self._sample(self.u, g)
            del g
            back = self._grid(um, dt)
            ahead = self._grid(um, -dt)
            del um
            done = []
            for whole in (self.u, self.q):
                new = torch.empty_like(whole)
                for i in range(whole.shape[0]):                             # one field at a time: less memory
                    f = whole[i:i + 1]
                    one = self._sample(f, back)
                    fix = f + 0.5 * (f - self._sample(one, ahead))
                    got = self._sample(fix, back)
                    del fix
                    lo = self._sample(-F.max_pool3d(-f[None], 3, 1, 1)[0], back, mode='nearest')
                    hi = self._sample(F.max_pool3d(f[None], 3, 1, 1)[0], back, mode='nearest')
                    new[i:i + 1] = torch.where((got < lo) | (got > hi), one, got)
                    del lo, hi, one, got
                done.append(new)
            self.u, self.q = done
            self.q.clamp_(min=0.0)
            self.clear(self.u)
            self.clear(self.q)

        def bumps(self, dt):
            """Ribs, pipes and doors of the walls: they trip the gas that runs along them."""
            for dim, wall in ((2, self.left), (0, self.rear)):
                if wall is None:
                    continue
                n = max(4, int(0.16 / self.h))
                q, u = self.q.narrow(dim + 1, 0, n), self.u.narrow(dim + 1, 0, n)
                act = (q[0] + q[1]).clamp(max=1.0)
                shape = [n if k == dim else v for k, v in enumerate(self.shape)]
                lumps = noise3(shape, 7 * self.size, self.seed * 53 + dim + 1000 * (self.steps // 5), 2, 0.7, 3)
                u += lumps * act * (42.0 * dt * math.exp(-self.time / 0.35))

        def add_balls(self, balls):
            """The solver's add_ball for many ragged balls of burning fuel at once. They are worked out on the processor and
            handed over in one piece: a busy graphics card makes a thousand small steps wait."""
            counts = (self.shape[2], self.shape[1], self.shape[0])
            todo = []
            for b in balls:
                lo = [max(0, int((p - o - 1.7 * b['r']) / self.h)) for p, o in zip(b['pos'], self.low)]
                hi = [min(n, int((p - o + 1.7 * b['r']) / self.h) + 2) for p, o, n in zip(b['pos'], self.low, counts)]
                if all(v - a >= 3 for a, v in zip(lo, hi)):
                    todo.append((b, lo, hi))
            if not todo:
                return
            LO = [min(t[1][i] for t in todo) for i in range(3)]
            HI = [max(t[2][i] for t in todo) for i in range(3)]
            size = tuple(HI[i] - LO[i] for i in (2, 1, 0))
            most = torch.zeros((3,) + size)                       # heat, soot, fuel: the most any ball brings
            stay, push = torch.ones(size), torch.zeros((3,) + size)    # wind = wind * stay + push
            cx, cy, cz = self.host
            for b, lo, hi in todo:
                X, Y, Z = (slice(a - o, v - o) for a, v, o in zip(lo, hi, LO))
                pos, r, vel = b['pos'], b['r'], b['vel']
                dx = cx[..., lo[0]:hi[0]] - pos[0]
                dy = cy[:, lo[1]:hi[1]] - pos[1]
                dz = cz[lo[2]:hi[2]] - pos[2]
                d = torch.sqrt(dx * dx + dy * dy + dz * dz)
                nz = noise3(d.shape, b['cells'], b['seed'], 3, dev='cpu')[0]
                m = torch.sigmoid((1.0 - d / r + b['rough'] * nz) * 9.0)
                fine = max(3, 26.0 * 3.4 * r)
                rich = (1.0 + 0.25 * nz) * torch.exp(b['pocket'] * noise3(d.shape, fine, b['seed'] + 7, 3, 0.7, dev='cpu')[0]).clamp(0.05, 3.0)
                here = most[:, Z, Y, X]
                here[0] = torch.maximum(here[0], m * b['heat'])
                here[1] = torch.maximum(here[1], m * b['soot'] * rich)
                here[2] = torch.maximum(here[2], m * b['fuel'] * rich)
                rnd = noise3(d.shape, fine, b['seed'] + 13, 3, 0.8, 3, dev='cpu') * b['kick']
                keep = 1.0 - 0.85 * m
                stay[Z, Y, X] *= keep
                w = push[:, Z, Y, X]
                for k, away in enumerate((dx, dy, dz)):
                    w[k] = w[k] * keep + m * (0.85 * vel[k] + b['push'] * (away / r) * (1.0 + 0.9 * nz) + rnd[k])
            X, Y, Z = (slice(a, b) for a, b in zip(LO, HI))
            most, stay, push = most.to(DEV), stay.to(DEV), push.to(DEV)
            q, u = self.q[:3, Z, Y, X], self.u[:, Z, Y, X]
            torch.maximum(q, most, out=q)
            u.mul_(stay).add_(push)

        def rebound(self, q):
            """A burning lump that meets a wall: most of its speed is lost, some goes along the wall, some comes back."""
            for i, wall, way in ((0, self.left, 1), (2, self.rear, 1), (2, self.front, -1)):
                if wall is None or (i == 2 and way < 0 and (q['p'][1] > CURB or q['p'][2] > wall + 0.1)):
                    continue
                gap = (q['p'][i] + wall) if way > 0 else (wall - q['p'][i])
                if gap < 0.05 and q['v'][i] * way < 0:
                    hit = abs(q['v'][i])
                    q['p'][i] = (-wall + 0.05) if way > 0 else wall - 0.05
                    q['v'][i] = way * hit * 0.30
                    along = q['turn']
                    q['v'][1] += hit * 0.40 * along[0]
                    q['v'][2 - i] += hit * 0.40 * along[1]

    def make(name, cell):
        own = dict(BLASTS[name])
        kin, seed = own.pop('kin'), own.pop('seed')
        b = blasts.BLASTS[kin]
        rng = np.random.default_rng(seed)
        s = Walled(cell, seed, **own, **b['sim'])
        base = np.array([0.0, START, 0.0])
        s.add_balls([dict(pos=base, r=b['core_r'], vel=(0, 0, 0), fuel=1.6, heat=1.1, soot=0.5, seed=seed * 31, push=b['core_push'], rough=0.9, cells=7,
                          pocket=0.85, kick=4)])

        def way(up):
            d = rng.normal(size=3)
            d[1] = abs(d[1]) * 0.9 + up
            return d / np.linalg.norm(d)
        parts = []
        for k in range(b['arms']):
            d = way(b['up'] + 0.12)
            parts.append(dict(p=base + d * 0.12, v=d * rng.uniform(*b['arm_v']), r=rng.uniform(*b['arm_r']), life=rng.uniform(0.04, 0.09), k=k, drag=8.0, fall=0.0, fuel=1.35, cells=5))
        for k in range(b['gobs']):
            d = way(b['up'])
            parts.append(dict(p=base + d * rng.uniform(0.05, 0.16), v=d * rng.uniform(*b['gob_v']), r=0.018 + 0.045 * rng.uniform() ** 2.0,
                              life=rng.uniform(0.04, 0.10) + rng.uniform(0, 0.18) * rng.uniform(), k=50 + k, drag=rng.uniform(4, 9), fall=6.0, fuel=1.25, cells=4))
        for q in parts:
            q['turn'] = (rng.uniform(-0.3, 1.0), rng.uniform(-1.0, 1.0))
            s.rebound(q)

        def feed(sim, t, dt):
            sim.bumps(dt)
            balls = []
            for q in parts:
                if t > q['life']:
                    continue
                left = 1.0 - t / q['life']
                if q['k'] >= 50 and blasts._flicker(q['k'], t) < 0.25:
                    left *= 0.2
                balls.append(dict(pos=q['p'], r=q['r'] * (0.75 + 2.0 * min(t, 0.12)) * (0.5 + 0.5 * left), vel=q['v'].copy(), fuel=q['fuel'] * (0.4 + 0.6 * left),
                                  heat=1.05, soot=0.5, seed=seed * 100 + q['k'], rough=1.0, cells=q['cells'], push=0.8, pocket=0.85, kick=2.0))
                q['p'] = q['p'] + q['v'] * dt
                q['v'] = q['v'] * math.exp(-q['drag'] * dt)
                q['v'][1] -= q['fall'] * dt
                if q['p'][1] < 0.05:
                    q['p'][1] = 0.05
                    q['v'][1] = abs(q['v'][1]) * 0.3
                sim.rebound(q)
            sim.add_balls(balls)
        s.sources.append(feed)
        return s, pyro_render.Look(**b['look'])

    # ---- the camera -----------------------------------------------------------------------------------------------------
    lean = [0.0]

    def axes(pitch):
        c, s = math.cos(pitch), math.sin(pitch)
        return (1.0, 0.0, 0.0), (lean[0] * c, c, -s), (lean[0] * s, s, c)

    def box(sim, field, centre, half, pitch, res, depth, deep=1.3):
        X, U, N = axes(pitch)
        a = ((torch.arange(res, device=DEV) + 0.5) / res * 2 - 1) * half
        c = (1 - (torch.arange(depth, device=DEV) + 0.5) / depth * 2) * half * deep
        A, B, C = a[None, None, :], -a[None, :, None], c[:, None, None]
        g = torch.empty((depth, res, res, 3), device=DEV)
        for i in range(3):
            g[..., i] = (centre[i] + A * X[i] + B * U[i] + C * N[i] - sim.low[i]) * (2.0 / sim.span[i]) - 1.0
        got = torch.cat([F.grid_sample(field[i:i + 1][None], g[None], mode='bilinear', padding_mode='zeros', align_corners=False)[0] for i in range(field.shape[0])])
        if field is sim.u:
            got[0] -= lean[0] * got[1]                                      # how the lean moves what rises
        return got

    pyro_render.axes, pyro_render.box = axes, box

    def extent(sim, look, wide=2.15):
        """Middle and half size of the picture that holds the visible gas, on the page from the ground point."""
        up = 1.45
        centre = lambda x, y: (x + lean[0] * y / math.cos(PITCH), y / math.cos(PITCH), 0.0)
        q = box(sim, sim.q, centre(0, up), wide, PITCH, 192, 96, 1.2)
        sig = pyro_render.density(q, look, sim.time, pyro_render.threshold(sim, look))
        a = 1 - torch.exp(-sig.sum(0) * (2 * wide * 1.2 / 96))
        ys, xs = torch.nonzero(a > 0.012, as_tuple=True)
        if len(ys) == 0:
            return 0.0, 0.4, 0.4, centre(0, 0.4)
        to = lambda i: ((float(i) + 0.5) / 192 * 2 - 1) * wide
        x0, x1, y0, y1 = to(xs.min()), to(xs.max()), up - to(ys.max()), up - to(ys.min())
        half = max(x1 - x0, y1 - y0) * 0.5 * 1.035 + 1.5 * wide / 96
        x, y = (x0 + x1) * 0.5, (y0 + y1) * 0.5
        return x, y, half, centre(x, y)

    def film(name, cell, res):
        lean[0] = LEAN if BLASTS[name].get('left') is not None else 0.0
        s, look = make(name, cell)
        keep = {k: [] for k in ('alpha', 'fire', 'left', 'right', 'top', 'front', 'vx', 'vy')}
        book, t0 = [], time.time()
        print(name, 'cells', s.shape, 'box', [round(v, 2) for v in s.span], flush=True)
        for i in range(int(opt['frames']) or FRAMES):
            s.run_to(frame_time(i))
            x, y, half, centre = extent(s, look)
            o = pyro_render.render(s, look, PITCH, res, res * 3 // 4, centre, half)
            for k in keep:
                keep[k].append(o[k].half().cpu().numpy())
            book.append((s.time, x, y, half))
            if i % 6 == 0:
                print(f'{name} frame {i:2d} t {s.time:.3f} middle {x:.2f} {y:.2f} half {half:.2f} steps {s.steps} {time.time() - t0:.0f} s', flush=True)
            if DEV == 'cuda':
                torch.cuda.empty_cache()
        out.mkdir(parents=True, exist_ok=True)
        np.savez_compressed(out / f'wall_{name}.npz', book=np.array(book, np.float64), **{k: np.stack(v) for k, v in keep.items()})
        peak = torch.cuda.max_memory_allocated() >> 20 if DEV == 'cuda' else 0
        print(name, 'filmed in', round(time.time() - t0), 's, graphics memory', peak, 'MiB', flush=True)

    for name in names:
        film(name, float(opt['cell']), int(opt['res']))


if __name__ == '__main__':
    main()
