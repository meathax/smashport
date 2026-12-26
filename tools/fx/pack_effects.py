"""Packs the effect textures of the enhanced picture.

    python tools/fx/pack_effects.py DONOR [--films build/fx-films]

DONOR is the checkout that holds the in-house simulated blasts and blood (assets/fx). FILMS holds what
film_ground_fire.py (ground_a.npz, ground_b.npz), film_wall_blasts.py (wall_*.npz) and film_gibs.py (gibs.npz) wrote.

Writes assets/fx/effects.fxpack (a ZIP of block-compressed textures), assets/fx/provenance.json and the tables that go
with the sheets, src/host/fx_tables.hlsli. Everything in the pack is simulated or modelled in-house; no game content.

Texture entry: 'STVFXTEX', then DXGI format, width, height, layers, mips (u32 each), then per layer the mip chain. The game
reads entries of up to 16 MiB; the layers of a larger sheet go on in name+1, name+2 ...
"""
import argparse
import hashlib
import json
import struct
import sys
import zipfile
from pathlib import Path

import numpy as np

from film_wall_blasts import BLASTS as WALLED, ORDER as WALL_FILMS

ROOT = Path(__file__).resolve().parents[2]
BC5, BC7, BC7_SRGB = 83, 98, 99
ENTRY_LIMIT = 16 << 20
GIB_COLUMNS = 24
# How large a piece is drawn against the size of its particle: meat, organs, bones, steel.
GIB_SCALE = [1.0, 1.05, 1.0, 1.1, 0.95, 1.0, 0.95, 1.05, 1.2, 1.1, 1.1, 0.75, 1.05, 1.35, 0.85, 1.45, 1.05, 0.55, 1.35, 0.85,
             0.95, 1.1, 1.1, 1.25, 0.95, 1.2, 1.1, 1.05, 0.9, 0.95, 1.1, 0.95]


def blocks(w, h):
    return max(1, (w + 3) // 4) * max(1, (h + 3) // 4) * 16


def donor_mips(path, first, count):
    """Block-compressed mips first .. first + count of a donor texture, untouched."""
    d = path.read_bytes()
    assert d[:8] == b'GDLGTEX1', path
    w, h, n, fmt = struct.unpack_from('<4I', d, 8)
    assert first + count <= n, (path.name, n)
    at, out = 24, []
    for m in range(first + count):
        size = blocks(w >> m, h >> m)
        if m >= first:
            out.append(d[at:at + size])
        at += size
    return fmt, w >> first, h >> first, b''.join(out)


def entry(fmt, w, h, mips, layers):
    data = b''.join(layers)
    assert len(data) == len(layers) * sum(blocks(w >> m, h >> m) for m in range(mips))
    return b'STVFXTEX' + struct.pack('<5I', fmt, w, h, len(layers), mips) + data


def spread(name, fmt, w, h, mips, layers):
    """The entries of a sheet, as many as its layers need."""
    each = (ENTRY_LIMIT - 28) // len(layers[0])
    return {name + (f'+{i // each}' if i else ''): entry(fmt, w, h, mips, layers[i:i + each]) for i in range(0, len(layers), each)}


def encode(gkit, img, kind, mips, normal=False, srgb=()):
    chain = gkit.mips(img, normal, srgb)[:mips]
    assert len(chain) == mips, (img.shape, mips, len(chain))
    enc = gkit._bc7_mode6 if kind == 'bc7' else gkit._bc5
    return b''.join(enc(np.round(np.clip(m, 0, 1) * 255).astype(np.uint8)) for m in chain)


def grid(cells, columns):
    n, h, w = cells.shape[:3]
    rows = n // columns
    s = cells.reshape(rows, columns, h, w, *cells.shape[3:])
    return np.moveaxis(s, 2, 1).reshape(rows * h, columns * w, *cells.shape[3:])


def rows4(values, per_line=4):
    text = ['float4(' + ','.join(f'{x:.5g}' for x in v) + ')' for v in values]
    return ',\n '.join(','.join(text[i:i + per_line]) for i in range(0, len(text), per_line))


def wall_film(gkit, book, z, times):
    """One film of film_wall_blasts.py, coded like the donor's (book_pack.py there)."""
    t, across, up, half = z['book'].T
    assert len(t) == 36 and np.abs(t - times).max() < 2e-3, 'the films run on one clock'
    alpha = np.clip(z['alpha'].astype(np.float32), 0, 1)
    glow = np.clip(np.log2(1 + 16 * np.maximum(z['fire'].astype(np.float32), 0)) / 5, 0, 1)
    res = alpha.shape[-1]
    assert res == 256
    e = np.minimum(np.arange(res) + 0.5, res - np.arange(res) - 0.5) / (res * 0.02)
    rim = np.clip(np.minimum(e[:, None], e[None, :]), 0, 1).astype(np.float32)
    alpha, glow = alpha * rim, glow * rim
    small = book.halve(alpha)
    lit = [np.clip(book.fill(book.halve(z[k].astype(np.float32)), small), 0, 1) for k in ('left', 'right', 'top', 'front')]
    quarter = book.halve(small)
    step = np.append(np.diff(t), t[-1] - t[-2])
    m = np.stack([book.fill(z[k].astype(np.float32) * (step / half)[:, None, None].astype(np.float32), quarter) for k in ('vx', 'vy')], -1)
    scale = np.maximum(np.abs(m).reshape(36, -1).max(1), 1e-3)
    return {'frames': np.stack([across, up, half, scale], -1).tolist(),
            'fire': encode(gkit, book.sheet(np.stack([alpha, glow], -1)), 'bc5', 3),
            'light': encode(gkit, book.sheet(np.stack(lit, -1)), 'bc7', 2),
            'motion': encode(gkit, book.sheet(m / scale[:, None, None, None] * 0.5 + 0.5), 'bc5', 1)}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('donor', type=Path)
    ap.add_argument('--films', type=Path, default=ROOT / 'build/fx-films')
    a = ap.parse_args()
    fx = a.donor / 'assets/fx'
    sys.path.insert(0, str(a.donor / 'art_sources/gore'))
    sys.path.insert(0, str(a.donor / 'art_sources/explosion'))
    import book_pack
    import gkit
    used, pack = [], {}

    def src(p):
        used.append(p)
        return p

    # ---- blasts: 6 x 6 frames a sheet, one layer a film: three in the open, then those beside walls
    table = src(fx / 'explosion/blasts.txt').read_text().split('\n')
    rows = [[float(x) for x in line.split()] for line in table[1:] if len(line.split()) == 4]
    assert table[0] == 'GDLBLAST1 3 6' and len(rows) == 108
    times = [r[0] for r in rows[:36]]
    frames = [[0.0] + r[1:] for r in rows]                    # these stand on the axis of the blast
    walled = [wall_film(gkit, book_pack, np.load(src(a.films / f'wall_{n}.npz')), times) for n in WALL_FILMS]
    for w in walled:
        frames += w['frames']
    for key, first, count in (('fire', 1, 3), ('light', 1, 2), ('motion', 1, 1)):
        got = [donor_mips(src(fx / f'explosion/blast_{n}_{key}.gtex'), first, count) for n in 'abc']
        pack |= spread('blast_' + key, *got[0][:3], count, [g[3] for g in got] + [w[key] for w in walled])
    far = lambda n, k: WALLED[n].get(k) or 0

    # ---- bloodstains
    f, w, h, d = donor_mips(src(fx / 'gore/splats_edge.gtex'), 1, 5)
    pack['blood_edge'] = entry(f, w, h, 5, [d])
    f, w, h, d = donor_mips(src(fx / 'gore/splats_shape.gtex'), 2, 4)
    pack['blood_shape'] = entry(f, w, h, 4, [d])
    splats = json.loads(src(fx / 'gore/splats.json').read_bytes())
    kinds = {}
    rect, meta = [], []
    for k in ('pool', 'spatter', 'gush', 'drip', 'smear', 'run', 'cast', 'print'):
        cells = [c for c in splats['cells'] if c['kind'] == k]
        kinds[k] = (len(rect), len(cells))
        for c in cells:
            x, y, w, h = c['rect']
            rect.append([v / splats['atlas'] for v in (x, y, w, h)])
            meta.append([(c['centre'][0] - x) / w, (c['centre'][1] - y) / h, c['size_cm'][0], c['thickness_mm']])

    # ---- meat, bone and steel
    g = np.load(src(a.films / 'gibs.npz'))
    colour, normal = g['colour'].astype(np.float32) / 255, g['normal'].astype(np.float32) / 255
    pieces, turns, cell = colour.shape[:3]
    assert pieces == len(GIB_SCALE) and (pieces * turns) % GIB_COLUMNS == 0
    colour, normal = (grid(x.reshape(pieces * turns, cell, cell, -1), GIB_COLUMNS) for x in (colour, normal))
    pack['gib_colour'] = entry(BC7_SRGB, colour.shape[1], colour.shape[0], 3, [encode(gkit, colour, 'bc7', 3, srgb=(0, 1, 2))])
    pack['gib_normal'] = entry(BC5, normal.shape[1], normal.shape[0], 3, [encode(gkit, normal, 'bc5', 3, normal=True)])

    # ---- burning patches: 8 x 4 frames a sheet, one layer a loop; coded like the blasts
    fire, motion, scale = [], [], []
    for n in 'ab':
        z = np.load(src(a.films / f'ground_{n}.npz'))
        alpha = np.clip(z['alpha'].astype(np.float32), 0, 1)
        res = alpha.shape[-1]
        e = np.minimum(np.arange(res) + 0.5, res - np.arange(res) - 0.5) / (res * 0.05)
        rim = np.clip(np.minimum(e[:, None], e[None, :]), 0, 1).astype(np.float32)
        glow = np.clip(np.log2(1 + 16 * np.maximum(z['fire'].astype(np.float32), 0)) / 5, 0, 1)
        fire.append(encode(gkit, grid(np.stack([alpha * rim, glow * rim], -1), 8), 'bc5', 3))
        m = np.stack([z['vx'], z['vy']], -1).astype(np.float32)
        m = m.reshape(32, res // 4, -1, 2) if m.shape[1] == res // 4 else m
        s = max(float(np.abs(m).max()), 1e-3)
        scale.append(s)
        motion.append(encode(gkit, grid(m / s * 0.5 + 0.5, 8), 'bc5', 1))
        ground = [float(z['centre']), float(z['half']), float(z['step'])]
    pack['ground_fire'] = entry(BC5, res * 8, res * 4, 3, fire)
    pack['ground_motion'] = entry(BC5, res // 4 * 8, res // 4 * 4, 1, motion)

    out = ROOT / 'assets/fx'
    out.mkdir(parents=True, exist_ok=True)
    target = out / 'effects.fxpack'
    with zipfile.ZipFile(target, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for name, data in pack.items():
            info = zipfile.ZipInfo(name + '.tex', (2026, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(info, data)
    lines = ['// Generated by tools/fx/pack_effects.py with assets/fx/effects.fxpack. Do not edit.',
             'static const float blastTime[36]={' + ','.join(f'{x:.4f}' for x in times) + '}; // seconds of every frame of a blast film',
             '// blast films: middle of the card across and up, half size, scale of the motion (in fireball radii), 36 frames a film',
             f'static const float4 blastFrame[{len(frames)}]={{\n ' + rows4(frames) + '};',
             '// the films beside walls: how far the side, the rear and the front wall are from the blast (radii, 0: none)',
             'static const uint ' + ','.join(f'Film{"".join(w.capitalize() for w in n.split("_"))}={3 + i}' for i, n in enumerate(WALL_FILMS)) + ';',
             f'static const float3 filmWalls[{len(WALL_FILMS)}]={{' + ','.join(f'float3({far(n, "left"):g},{far(n, "rear"):g},{far(n, "front"):g})' for n in WALL_FILMS) + '};',
             '// bloodstains: place in the sheet (u, v, width, height)',
             f'static const float4 splatRect[{len(rect)}]={{\n ' + rows4(rect) + '};',
             '// origin inside the cell, true width (cm), film thickness of 1 (mm)',
             f'static const float4 splatMeta[{len(meta)}]={{\n ' + rows4(meta) + '};']
    lines += [f'static const uint Splat{k.capitalize()}={v[0]},Splat{k.capitalize()}Count={v[1]};' for k, v in kinds.items()]
    lines += [f'static const float SplatEdgePixels={splats["edge_px"] / 2:g}; // reach of the coded distance, pixels of the {splats["atlas"] // 2} sheet',
              f'static const uint GibPieces={pieces},GibTurns={turns},GibColumns={GIB_COLUMNS},GibRows={pieces * turns // GIB_COLUMNS};',
              f'static const uint GibOrganic={int(g["organic"])},GibBones={int(g["bones"])},GibSteel={pieces - int(g["organic"])};',
              f'static const float gibScale[{pieces}]={{' + ','.join(f'{x:g}' for x in GIB_SCALE) + '};',
              f'static const float3 GroundFilm=float3({ground[0]:.4f},{ground[1]:.4f},{ground[2]:.5f}); // card centre, half size, seconds a frame',
              f'static const float2 groundMotion=float2({scale[0]:.5f},{scale[1]:.5f});', '']
    (ROOT / 'src/host/fx_tables.hlsli').write_text('\n'.join(lines), encoding='ascii', newline='\n')
    sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
    (out / 'provenance.json').write_text(json.dumps({
        'file': 'effects.fxpack', 'sha256': sha(target), 'bytes': target.stat().st_size,
        'origin': 'In-house gas and fluid simulations, bloodstain models and meat, bone and steel models. No third-party '
                  'material and no original game content.',
        'built_by': ['tools/fx/film_ground_fire.py', 'tools/fx/film_wall_blasts.py', 'tools/fx/film_gibs.py', 'tools/fx/pack_effects.py'],
        'textures': {k: len(v) for k, v in pack.items()},
        'inputs': [{'file': p.name, 'sha256': sha(p)} for p in used]}, indent=1) + '\n', encoding='utf8', newline='\n')
    print({k: len(v) for k, v in pack.items()}, 'raw', sum(map(len, pack.values())), 'packed', target.stat().st_size)


if __name__ == '__main__':
    main()
