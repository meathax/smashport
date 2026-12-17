# Source provenance and third-party notices

## Supplied historical Williams source and graphics

The original source includes: **COPYRIGHT (C) 1989 WILLIAMS ELECTRONICS GAMES, INC.** Original headers and files remain unchanged in `original/archive/smashtv-main`. The uploaded ZIP is identified by SHA-256 in `SOURCE_AUDIT.md`.

Native gameplay, process/object/animation routines and compiled data tables in this checkpoint are derived from supplied original game source. `data/source.stva`, diagnostic renders and generated animation tables contain or derive from supplied original graphics/game data. Public repository availability or possession of this upload is not treated as a redistribution licence. Exact copyright/licensing permissions have not been established. This is a private development handoff to the supplying user, not an authorised commercial release. No repository publication or public release was performed.

Historical repository attribution: https://github.com/historicalsource/smashtv . No exact Git commit is asserted from this archive.

## MAME 0.289 (reference behaviour, BSD-3-Clause)

MAME 0.289 is the reference model (PLAN D4). It is never bundled, linked or invoked by `SmashTV.exe`; it runs only in development tools (`tools/mame_run.ps1`, `tools/lockstep/*.lua`). Native code reproduces the behaviour of these MAME source files, which are licensed BSD-3-Clause:

- `src/devices/cpu/tms34010/*` (Alex Pasadyn, Zsolt Vasvari) and `src/mame/midway/midyunit*` (Alex Pasadyn, Zsolt Vasvari, Ernesto Corvi, Aaron Giles): main CPU cycle rules, Y-unit video, DMA and I/O.
- `src/devices/cpu/m6809/m6809.lst`, `base6x09.lst`, `m6809.cpp`, `m6809make.py` (Nathan Woods): sound CPU microcode order, cycles and suspend points, translated per instruction by `tools/m6809_aot/emit6809.py`.
- `src/devices/machine/6821pia.cpp` (Aaron Giles, Nathan Woods), `src/devices/sound/hc55516.cpp` (Aaron Giles, Jonathan Gevaryahu), `src/devices/sound/dac.cpp` (smf), `src/mame/shared/williamssound.cpp` and `src/devices/sound/ymfm_mame.h` (Aaron Giles), `src/emu/schedule.cpp`, `diexec.cpp` and `sound.cpp` (Aaron Giles): sound board devices and scheduler semantics in `src/snd/*` and `src/game/cosched.cpp`.

BSD-3-Clause terms: redistribution in source or binary form must retain the copyright notice, the licence conditions and the disclaimer; contributors' names may not be used to endorse derived products without permission. The software is provided "as is", without warranty.

## ymfm (vendored, BSD-3-Clause)

`third_party/ymfm` is a copy of ymfm from MAME 0.289 (`3rdparty/ymfm`), Copyright (c) 2021, Aaron Giles, with one documented local change (`ymfm_fm.ipp`: saving state no longer invalidates the engine caches). Its licence is in `third_party/ymfm/LICENSE` and must accompany any binary that contains it (`SmashTV.exe` does). Provenance and file hashes: `third_party/ymfm/PROVENANCE.md`.

## Build and runtime dependencies

`SmashTV.exe` imports kernel32.dll, user32.dll, gdi32.dll, comdlg32.dll, ole32.dll, shell32.dll ws2_32.dll, d3d12.dll, dxgi.dll and d3dcompiler_47.dll, uses the Windows audio endpoint (WASAPI) through COM, and optionally loads xinput1_4.dll from the Windows system directory. These operating-system DLLs are not redistributed. The player also imports the bundled SDL3.dll (3.2.24, zlib license) for gamepad input only. MSVC, CMake, Ninja and Python are development tools, not player requirements. No emulator, interpreter or Python runtime is bundled with the player.

ZIP/DEFLATE/hash helpers are checkpoint implementations; independent development tests use Python's standard library. Synthetic importer fixtures are not original game ROMs. Original source graphics remain segregated in the data directory and unchanged original tree. Any future distribution must address original-source, generated-data, graphics and sound rights separately.

## TMNT native port frontend (adapted, BSD-3-Clause)

The native Windows PC frontend adapts generic menu navigation, local preferences,
bounded player-name editing, presentation-filter ideas/constants and output-side
volume handling from [cheviman/tmnt-port](https://github.com/cheviman/tmnt-port) at
commit `401c3694e5f89fa5844c384cfd82512803202cf9`, Copyright (c) 2026, Sebastian
Toyos. Exact upstream files, hashes and adaptation scope are recorded in
`third_party/tmnt-port/PROVENANCE.json`. The complete unmodified BSD-3-Clause
license is retained in `third_party/tmnt-port/LICENSE` and accompanies the binary
as `licenses/tmnt-port-LICENSE.txt`.

The adaptation uses the existing Win32/XInput/WASAPI host; SDL3 supplies only gamepad input.
It preserves Smash TV's two-player model, original arcade menus and fixed shared
16:9 player profile. TMNT game data, ROMs, assets, game-specific addresses and
gameplay networking were not imported.

## arcade-lan room discovery (adapted, BSD-3-Clause)

The separate two-player room discovery, bounded names, membership lifecycle and
reliable start-handoff module adapts
[cheviman/arcade-lan](https://github.com/cheviman/arcade-lan) at commit
`a7a15483521d59fec74177d26f6bd438ac8dcaa4`, the submodule pinned by the TMNT
commit above, Copyright (c) 2026, Sebastian Toyos. Exact upstream file identities
and the local adaptation are recorded in
`third_party/arcade-lan-lobby/PROVENANCE.json`. The complete unmodified
BSD-3-Clause license is retained in `third_party/arcade-lan-lobby/LICENSE` and
accompanies the binary as `licenses/arcade-lan-lobby-LICENSE.txt`.

This lobby controls discovery and connection handoff around Smash TV's existing
authoritative handshake, input transport and rollback ownership. It does not
replace the game protocol or import the donor's four-player gameplay model.


## Optional GPU picture processing (11 November 2026)

The private GDL DECOMP standalone post-processing donor is recorded byte-for-byte
in `third_party/graphics/PROVENANCE.json`. Its upstream dependencies are
librashader 0.12.0 (MPL-2.0; C headers MIT), DirectX Shader Compiler v1.9.2609
(LLVM/NCSA and MIT), CRT Guest Advanced and CRT Royale (GPL-2.0-or-later), and
CRT Lottes (public domain). The copied post-chain contains an AMD CAS-inspired
formula.
Full runtime, shader and donor notices and source/build pins are retained in
`third_party/graphics/` and copied to the staged `licenses/` and `shaders/` trees.
The shader subset is pinned to slang-shaders commit
`2345ee91602a7404d3a1a6a5df6108d7305fdad4`. No source ROM or gameplay code comes
from that donor. This remains a private build, not a redistribution approval.

On 8 December 2026 six more CRT presets were added from slang-shaders commit
`04d615b86b236e391a12306cb5feefc68d408e3c`, unmodified: CRT Hyllian, CRT Yah and
CRT Beans (MIT), CRT Easymode Halation (GPL), CRT Cyclon and ZFast CRT
(GPL-2.0-or-later). The player's own presets in `shaders/smash/` only reference
them with curvature, corners, borders and vignette off; the table of presets,
authors and licences is `third_party/graphics/shaders/smash/README.md`.

## SDL3 and Recomp Achievements

The ROM-free Linux x64 kit bundles SDL3 3.2.24 headers and `libSDL3.so.0` in `kit/third_party/SDL3-linux-x64/` (with `LICENSE.txt` and `BUILDINFO.json` recording the pinned source SHA-256 and build options), built by `tools/release/linux_sdl3/build_sdl3.sh` on an Ubuntu 20.04 baseline; desktop backends (X11, Wayland, libdecor, ALSA, PulseAudio, D-Bus, udev) are loaded from the user's system at run time and are not redistributed. The SDL player and Windows gamepad backend (bundled as SDL3.dll) use SDL3 under its zlib
license. Recomp Achievements is pinned in
`third_party/recomp_achievements/UPSTREAM.txt`. That directory retains the
SDK license and the notices for its cJSON and rcheevos dependencies.

## Press Start 2P pixel font (26 November 2026)

The weapon-variant pickup notification draws its text with glyphs from
**Press Start 2P**, copyright 2012 The Press Start 2P Project Authors
(cody@zone38.net), Reserved Font Name "Press Start 2P", licensed under the SIL
Open Font License 1.1. Source:
`https://github.com/google/fonts/tree/main/ofl/pressstart2p`
(`PressStart2P-Regular.ttf`, SHA-256
`034c77f1f05ec89421e4a63f0e3a4ca1ecf852cc6d2bf611f126f275728e017d`).
The unmodified TTF and `OFL.txt` are kept in `third_party/fonts/pressstart2p/`;
`tools/fonts/bake_pixel_font.py` rasterises printable ASCII at the native 8px
grid into `include/stv/host/pixel_font_data.hpp` (a 1-bit bitmap table; the
player carries no font file). The license is staged as
`licenses/PressStart2P-OFL.txt`. The font is not sold on its own.
