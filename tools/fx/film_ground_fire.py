"""Films small burning patches as looping flip-books for the enhanced picture (pack_effects.py packs them).

    python tools/fx/film_ground_fire.py DONOR OUT.npz SEED [FRAMES]

DONOR is the checkout that holds the gas solver (art_sources/explosion). Runs on the CPU unless PYRO_DEVICE says otherwise.
Writes alpha, fire (linear, 0 .. ~1.9) and the motion of the gas in half sizes per frame, [frame, y, x], already looped.
"""
import math
import os
import sys
import time

os.environ.setdefault('PYRO_DEVICE', 'cpu')
donor, out, seed = sys.argv[1], sys.argv[2], int(sys.argv[3])
frames = int(sys.argv[4]) if len(sys.argv) > 4 else 32
sys.path.insert(0, os.path.join(donor, 'art_sources', 'explosion'))
import numpy as np  # noqa: E402
import torch  # noqa: E402
from pyro_render import Look, render  # noqa: E402
from pyro_sim import Pyro  # noqa: E402

torch.set_num_threads(int(os.environ.get('FILM_THREADS', '6')))
STEP = 1 / 26.0                   # seconds between frames
WARM = 0.9                        # the fire takes this long to look settled
PITCH, RES = math.radians(38), 160
CENTRE, HALF = (0.0, 0.60, 0.0), 0.80

rng = np.random.default_rng(seed)
TUNE = dict(n=72, size=2.2, burn=8.0, heat=2.6, soot=0.07, cool=5.0, cool4=5.5, shield=0.25, buoy=23.0, lift=3.0, grow=0.2,
            shake=20.0, shake_first=20.0, shake_cells=6, cells_first=6, cells_late=6, swirl=0.5, drag=0.8, dt_max=1 / 80.0, cfl=3.0)
FEED = dict(fuel=0.8, soot=0.04, rise=2.4, small=0.05, big=0.10, spots=14, spread=0.44)
LOOK = dict(smoke=44.0, edge=(0.004, 0.07), hot=0.85, fire_power=1.7)
if os.environ.get('FILM_TUNE'):   # trials only
    import json
    extra = json.loads(os.environ['FILM_TUNE'])
    TUNE.update(extra.get('sim', {})); FEED.update(extra.get('feed', {})); LOOK.update(extra.get('look', {})); WARM = extra.get('warm', WARM)
sim = Pyro(seed=seed, **TUNE)
spots = [(FEED['spread'] * rng.uniform() ** 0.6 if k else 0.0, rng.uniform(0, 6.283), rng.uniform(FEED['small'], FEED['big']), rng.uniform(1.6, 4.2), rng.uniform(0, 6.283)) for k in range(FEED['spots'])]


def feed(s, t, dt):
    for k, (d, a, r, f, ph) in enumerate(spots):
        beat = 0.62 + 0.38 * math.sin(f * 6.283 * t + ph + 1.3 * math.sin(2.1 * t + k))
        s.add_ball((d * math.cos(a), 0.03, d * math.sin(a)), r * (0.75 + 0.35 * beat), vel=(0, FEED['rise'] * (0.5 + 0.7 * beat), 0), fuel=FEED['fuel'] * beat, heat=0.95, soot=FEED['soot'],
                   seed=seed * 1000 + k * 97 + int(t * 18), rough=0.8, cells=5, pocket=0.5, kick=0.8)


sim.sources.append(feed)
look = Look(thin=(99.0, 1.0, 1.0), erode=((0.0, 0.0), (99.0, 0.0)), **LOOK)
keep = {k: [] for k in ('alpha', 'fire', 'vx', 'vy')}
t0 = time.time()
total = frames + frames // 3      # the tail is blended into the head
for i in range(total):
    sim.run_to(WARM + i * STEP)
    o = render(sim, look, PITCH, RES, 96, CENTRE, HALF)
    for k in keep:
        keep[k].append(o[k].float().numpy())
    if i % 8 == 0:
        print(f'seed {seed} frame {i}/{total} steps {sim.steps} {time.time() - t0:.0f} s', flush=True)
film = {k: np.stack(v) for k, v in keep.items()}
tail = total - frames
w = (np.arange(tail) + 0.5)[:, None, None] / tail
for k, v in film.items():
    v[:tail] = v[:tail] * w + v[frames:frames + tail] * (1 - w)
    film[k] = v[:frames]
film['vx'] *= STEP / HALF
film['vy'] *= STEP / HALF
np.savez_compressed(out, centre=CENTRE[1] * math.cos(PITCH), half=HALF, step=STEP, **{k: v.astype(np.float16) for k, v in film.items()})
print(out, 'filmed in', round(time.time() - t0), 's')
