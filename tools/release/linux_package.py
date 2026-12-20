"""Build the ROM-free Linux x64 release archive (.tar.gz) and audit report."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import re
import tarfile

ROOT = Path(__file__).resolve().parents[2]
PROFILE = ROOT / "recomplauncher.json"
SCHEMA = ROOT / "tools/release/recomplauncher.schema.json"
VERSION_PATTERN = re.compile(r"^\d+\.\d+\.\d+(?:-[A-Za-z0-9.-]+)?$")
DEFAULT_SDL3 = ROOT / "build/platform-sdk/linux-x64/SDL3-3.2.24"

GENERATOR_FILES = [
    "tools/player/prepare.py",
    "tools/player/l8_locations.json",
    "tools/gsp2cpp/compare.py",
    "tools/gsp2cpp/codemap.py",
    "tools/gsp2cpp/decode.py",
    "tools/gsp2cpp/retail_tables.py",
    "tools/gsp2cpp/emit.py",
    "tools/gsp2cpp/isa_table.json",
    "tools/m6809_aot/codemap6809.py",
    "tools/m6809_aot/decode6809.py",
    "tools/m6809_aot/emit6809.py",
    "docs/reference-rom-profile.json",
]

HOST_CXX_FILES = [
    "src/base.cpp",
    "src/zip.cpp",
    "src/gsp/machine.cpp",
    "src/gsp/gfx.cpp",
    "src/gsp/run.cpp",
    "src/gsp/enhanced.cpp",
    "src/gsp/state.cpp",
    "src/gsp/variants.cpp",
    "src/gsp/turrets.cpp",
    "src/gsp/companions.cpp",
    "src/gsp/extra_players.cpp",
    "src/snd/board.cpp",
    "src/snd/audio.cpp",
    "src/snd/hifi.cpp",
    "src/snd/voices.cpp",
    "src/game/cosched.cpp",
    "src/host/audio_fx.cpp",
    "src/host/sdl_main.cpp",
    "third_party/ymfm/ymfm_opm.cpp",
]

HOST_HEADERS_EXPLICIT = [
    "include/stv/base.hpp",
    "include/stv/zip.hpp",
    "include/stv/reference_timing.hpp",
    "include/stv/game/cosched.hpp",
    "include/stv/host/achievements.hpp",
    "include/stv/host/achievements_table.inc",
    "include/stv/host/recomp_achievements.hpp",
    "include/stv/host/sdl_pads.hpp",
    "include/stv/host/sdl_menu.hpp",
    "include/stv/host/pixel_font_data.hpp",
    "include/stv/host/audio_fx.hpp",
    "include/stv/host/display_sync.hpp",
    "include/stv/host/aim_crosshair.hpp",
    "include/stv/host/pad.hpp",
    "include/stv/host/characters.hpp",
    "include/stv/host/character_packs.inc",
    "include/stv/host/outfits.hpp",
    "include/stv/host/character_calls.hpp",
    "include/stv/host/bonus_skip.hpp",
    "include/stv/host/drop_player.hpp",
    "include/stv/host/operator_settings.hpp",
    "include/stv/host/scale.hpp",
    "src/gsp/sprite_shadows.hpp",
    "src/snd/ym_chip.hpp",
]

LAUNCHER_SCRIPT = """#!/bin/sh
# POSIX sh (not bash) so minimal distributions such as Alpine work too.
set -eu
SELF=$(readlink -f -- "$0" 2>/dev/null || printf '%s' "$0")
ROOT=$(CDPATH= cd -- "$(dirname -- "$SELF")" && pwd)
if [ -n "${PYTHON:-}" ]; then
    exec "$PYTHON" "$ROOT/kit/player_setup_linux.py" "$@"
fi
for candidate in python3 python3.13 python3.12 python3.11 python3.10 python3.9 python3.8 python; do
    if command -v "$candidate" >/dev/null 2>&1 &&
       "$candidate" -c 'import sys; sys.exit(sys.version_info < (3, 8))' 2>/dev/null; then
        exec "$candidate" "$ROOT/kit/player_setup_linux.py" "$@"
    fi
done
echo "Smash T.V. setup needs Python 3.8 or newer (python3). Install it with your package manager." >&2
exit 69
"""

README_LINUX = """Smash T.V. Enhanced - Linux x64 (ROM-free setup package)
========================================================

This package contains NO ROMs, game art, audio, or prebuilt game executable.
On first run, it validates your own retail Smash T.V. revision L8 MAME ROM set
(merged, split, non-merged ZIP, or folder), translates the main and sound
programs to native C++, and builds a private native SmashTV binary locally.

Prerequisites
-------------
- Python 3.8+
- C++20 compiler (GCC 10+ or Clang 12+) and C compiler; newer versioned
  compilers such as g++-12 are picked up automatically on older distributions:
    Ubuntu/Debian/Mint/Pop!_OS:  sudo apt install g++ python3
    Fedora/RHEL/Rocky/Alma:      sudo dnf install gcc-c++ python3
    Arch/Manjaro/EndeavourOS:    sudo pacman -S --needed base-devel python
    openSUSE:                    sudo zypper install gcc-c++ python3
- Steam Deck / SteamOS has no compiler on its read-only system. Build once in
  Desktop Mode (Konsole, in this folder) inside a distrobox container; the
  built player then runs directly on SteamOS, including Gaming Mode:
    distrobox create --yes --name smashtv --image debian:12
    distrobox enter smashtv -- sudo apt-get update
    distrobox enter smashtv -- sudo apt-get install -y g++ python3
    distrobox enter smashtv -- ./SmashTV --prepare --rom=/path/to/smashtv.zip --data="$HOME/.local/share/SmashTV"
  Then add ./SmashTV to Steam as a Non-Steam Game. A package update needs
  the --prepare step again.
- SDL3 is NOT required: the package bundles SDL3 3.2 (zlib license) for x86_64
  glibc 2.29+ systems (Ubuntu 20.04+, Debian 11+, Fedora 32+, RHEL 9, Arch,
  openSUSE, SteamOS and similar). X11, Wayland, PipeWire/PulseAudio/ALSA and
  gamepads are detected at run time.
- Musl-based systems (Alpine, Void musl) and non-x86_64 machines use the
  system SDL3 3.2+ development package instead (e.g. apk add sdl3-dev).
  Set STV_SDL=system to prefer the system SDL3 anywhere, or STV_SDL=bundled
  to require the bundled one.

Quick Start
-----------
1. Extract this archive anywhere you have write access.
2. Run:
     ./SmashTV --rom=/path/to/smashtv.zip
   (Or run ./SmashTV directly to pick your ROM ZIP, or use RecompLauncher Easy Setup.)
3. Later launches reuse the built player immediately:
     ./SmashTV                # Widescreen 16:9 (default)
     ./SmashTV --classic      # Arcade Original 4:3
     ./SmashTV --portable     # Keep saves/build in ./data beside SmashTV

Controls (SDL3 player)
----------------------
- Move: W/A/S/D or Left Stick (P2: I/J/K/L or Pad 2)
- Fire: Arrow Keys or Right Stick (P2: Numpad 8/4/5/6 or Pad 2)
- Coin: 5 (P1) / 6 (P2)   |   Start: 1 (P1) / 2 (P2) / Pad A
- Fullscreen: F11 / Alt+Enter   |   In-Game Menu: Esc / F1 / P / Pad Start
- Service / Operator Menu: F2 (Test) / 9 (Service Credit), or via the Pause Menu
- In-Game Menu includes Game (Widescreen 16:9 / Classic 4:3, Weapon Variants,
  Aim Crosshair, Bonus Skip), Controls (Keyboard/Gamepad remapping, Pad Swap,
  Stick Deadzone), Video (Fullscreen, Scaling, Filter, VSync, CRT Scanlines,
  Show FPS), and Audio (Master Volume, Mute, Hi-Fi, Stereo Wide, Reverb).
- Controls & settings are saved automatically to ~/.local/share/SmashTV/keys.cfg
  and sdl-settings.cfg. Portable mode uses ./data for the unpacked kit
  and SmashTV-data beside the AppImage for the mounted kit.
- Steam Deck / SteamOS: automatically applies handheld first-run defaults
  (1280x800 fullscreen, single-pass Nearest filter, Widescreen 16:9,
  aiming crosshair, 10000 stick deadzone).
  In Gaming Mode the player's own VSync is off because gamescope already
  presents tear-free; this removes a frame of input latency and keeps full
  game speed when the Deck refresh rate is set below 55 Hz.
- Smoothest scrolling on a Steam Deck: in the Quick Access Menu > Performance
  set the Refresh Rate to 55 Hz for this game and leave the frame limiter
  off. The arcade board draws 54.7 pictures a second, so a 60 Hz panel must
  repeat one about five times a second (visible scroll judder). At 55 Hz
  Display Sync (default on for the Deck) advances exactly one game frame per
  refresh: every picture is held for the same time, nothing is blended or
  interpolated, and the game and sound run 0.54% faster than the board.
  At any other refresh rate the game keeps the exact 54.7 Hz arcade timing.
  Untouched older handheld defaults are upgraded once on the next start.
- Video > Display Sync (default off on desktops): the same lock on 55, 110,
  165 or 220 Hz displays. It turns itself off if the display does not
  actually pace at that rate. A variable-refresh display with VSync off
  already shows exact 54.7 Hz without it.
- Sound output now follows the game clock with a small resampling ratio
  (at most 0.5%) and a 30 ms cushion instead of dropping or starving.
- Video > Filter offers Nearest, Linear, Sharp and Balanced. Balanced limits
  the intermediate image to 2x on GPUs and uses Nearest on software renderers.
  Existing choices are preserved. Choose Nearest for speed or Balanced for
  softer pixel edges on an older install.
- Repeating --rom with the same ZIP reuses the verified local player.
- CLI overrides: --classic, --widescreen, --fullscreen, --windowed, --steamdeck,
  --swap-pads, --deadzone=4000..24000
- --frames=N --benchmark runs N unpaced frames and prints the time per frame.

Notes
-----
- Public beta: fidelity and release qualification gates (C1-C9) remain open.
- The Linux SDL3 player runs the full translated L8 game (Classic 4:3 and
  Widescreen 16:9 with all 325 weapons/turrets, companions, and achievements).
  Windows-only D3D11/DXR ray tracing, EOS online rooms, and Win32 TV-studio
  menus are not included in this SDL3 build.
"""


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sanitize_metadata(row):
    if isinstance(row, list):
        return [sanitize_metadata(v) for v in row]
    if not isinstance(row, dict):
        return row
    out = {}
    for k, v in row.items():
        if k in ("original", "source", "purpose", "note", "role", "description"):
            continue
        if k in ("instruction", "operands"):
            out[k + "_sha256"] = hashlib.sha256(json.dumps(v, separators=(",", ":")).encode()).hexdigest()
        elif k == "budget" and v == row.get("original", [None, None])[1]:
            out[k] = None
        else:
            out[k] = sanitize_metadata(v)
    return out


def linux_profile_for(version: str) -> dict:
    if not VERSION_PATTERN.fullmatch(version):
        raise ValueError("Version must be semver, for example 1.0.16")
    base = json.loads(PROFILE.read_bytes())
    profile = {
        "$schema": base["$schema"],
        "format": base["format"],
        "name": base["name"],
        "repo": base["repo"],
        "min": base["min"],
        "inputs": base["inputs"],
        "prepare": {
            "program": ["SmashTV"],
            "args": ["--prepare", "--rom={input:game}", "--data={data}"],
            "label": base["prepare"]["label"],
            "timeout": base["prepare"]["timeout"],
            "keeps_copy": True,
            "done": ["{data}/native-player/player.json"],
            "version": version,
        },
        "start": {
            "program": ["SmashTV"],
            "args": ["--play", "--data={data}"],
        },
        "settings": [s for s in base["settings"] if s["id"] == "profile"],
        "groups": [{"id": "Game"}],
        "folders": base["folders"],
        "actions": base["actions"],
        "saves": [
            "{data}/cmos-l8.bin",
            "{data}/cmos-l8-16x9.bin",
            "{data}/keys.cfg",
            "{data}/sdl-settings.cfg",
            "{data}/achievements.txt",
        ],
        "looks": base["looks"],
        "exit_codes": base["exit_codes"],
    }
    try:
        import jsonschema
        schema = json.loads(SCHEMA.read_bytes())
        errors = sorted(jsonschema.Draft7Validator(schema).iter_errors(profile), key=lambda e: list(e.path))
        if errors:
            raise ValueError("Linux recomplauncher.json failed schema validation: " +
                             "; ".join(f"{list(e.path)}: {e.message}" for e in errors))
    except ImportError:
        pass
    return profile


def collect_kit_files(sdl3_dir: Path | None) -> dict[str, bytes]:
    kit: dict[str, bytes] = {}

    def add_file(rel_dst: str, src: Path):
        if not src.is_file():
            raise FileNotFoundError(src)
        kit[rel_dst] = src.read_bytes()

    add_file("player_setup_linux.py", ROOT / "tools/release/installer/player_setup_linux.py")
    kit["player_setup_linux.py"] = kit["player_setup_linux.py"].replace(b"\r\n", b"\n")

    for rel in GENERATOR_FILES + HOST_CXX_FILES + HOST_HEADERS_EXPLICIT:
        add_file(rel, ROOT / rel)

    for folder in ("include/stv/gsp", "include/stv/snd"):
        for src in sorted((ROOT / folder).iterdir()):
            if src.is_file() and src.suffix in (".hpp", ".inc"):
                add_file(src.relative_to(ROOT).as_posix(), src)

    for src in sorted((ROOT / "third_party/ymfm").iterdir()):
        if src.is_file() and src.suffix in (".h", ".hpp", ".ipp", ".cpp", "") and src.name != ".git":
            add_file(src.relative_to(ROOT).as_posix(), src)

    ach_root = ROOT / "third_party/recomp_achievements"
    for src in sorted(ach_root.rglob("*")):
        if not src.is_file():
            continue
        rel = src.relative_to(ROOT).as_posix()
        if any(part in ("tests", "test", "__pycache__", ".git") for part in src.relative_to(ach_root).parts):
            continue
        if src.suffix in (".c", ".h", ".txt") or src.name in ("LICENSE", "VERSION", "UPSTREAM.txt"):
            add_file(rel, src)

    for stem in ("stage_balance", "data_roots", "patchpoints", "balance", "scene_writes"):
        rel = f"data/enhanced_{stem}.json"
        sanitized = sanitize_metadata(json.loads((ROOT / rel).read_bytes()))
        kit[rel] = json.dumps(sanitized, separators=(",", ":")).encode("utf-8")

    # Licenses
    for lib in ("ymfm", "tmnt-port", "arcade-lan-lobby"):
        add_file(f"licenses/{lib}.txt", ROOT / "third_party" / lib / "LICENSE")
    add_file("licenses/RecompAchievements.txt", ach_root / "LICENSE")
    add_file("licenses/rcheevos.txt", ach_root / "third_party/rcheevos/LICENSE")
    add_file("licenses/cJSON.txt", ach_root / "third_party/cjson/LICENSE")
    add_file("licenses/PressStart2P-OFL.txt", ROOT / "third_party/fonts/pressstart2p/OFL.txt")
    add_file("licenses/THIRD_PARTY_NOTICES.md", ROOT / "THIRD_PARTY_NOTICES.md")

    # Bundled SDL3 (headers + glibc 2.31 shared library) so users need no SDL3 package.
    if sdl3_dir is not None:
        info = json.loads((sdl3_dir / "BUILDINFO.json").read_bytes())
        # The real file, not the libSDL3.so.0 symlink (unreadable from Windows checkouts).
        library = max(p for p in (sdl3_dir / "lib").glob("libSDL3.so.0.*") if p.is_file() and not p.is_symlink())
        if digest(library.read_bytes()) != info["library_sha256"]:
            raise ValueError(f"Bundled SDL3 library does not match {sdl3_dir / 'BUILDINFO.json'}")
        bundle = "third_party/SDL3-linux-x64"
        add_file(f"{bundle}/lib/libSDL3.so.0", library)
        add_file(f"{bundle}/BUILDINFO.json", sdl3_dir / "BUILDINFO.json")
        add_file(f"{bundle}/LICENSE.txt", sdl3_dir / "LICENSE.txt")
        add_file("licenses/SDL3.txt", sdl3_dir / "LICENSE.txt")
        for src in sorted((sdl3_dir / "include/SDL3").iterdir()):
            if src.is_file() and src.suffix == ".h":
                add_file(f"{bundle}/include/SDL3/{src.name}", src)

    # Sanity audit: ensure no ROM or ROM-derived files ever enter the kit.
    forbidden = ("generated/private", "smashtv.zip", "selected-l8.zip", "l8_chunk_", "l8_dispatch", "snd_code.cpp", "original/")
    for path in kit:
        if any(token in path for token in forbidden):
            raise ValueError(f"Forbidden file in Linux kit: {path}")

    manifest = {path: digest(data) for path, data in sorted(kit.items())}
    kit["manifest.json"] = (json.dumps(manifest, indent=2, sort_keys=True) + "\n").encode("utf-8")
    return kit


def package(out_dir: Path, version: str, sdl3_dir: Path | None = DEFAULT_SDL3):
    out_dir = out_dir.resolve()
    if out_dir.is_relative_to(ROOT):
        raise ValueError("Linux release package output must be outside the checkout")
    out_dir.mkdir(parents=True, exist_ok=True)

    name = f"SmashTV-{version}-Linux-x64.tar.gz"
    destination = out_dir / name
    if destination.exists():
        raise FileExistsError(destination)

    profile = json.dumps(linux_profile_for(version), indent=2, ensure_ascii=True) + "\n"
    notices = (ROOT / "THIRD_PARTY_NOTICES.md").read_bytes()
    kit_files = collect_kit_files(sdl3_dir)

    members: list[tuple[str, bytes, int]] = [
        ("SmashTV", LAUNCHER_SCRIPT.encode("utf-8"), 0o755),
        ("recomplauncher.json", profile.encode("utf-8"), 0o644),
        ("THIRD_PARTY_NOTICES.md", notices, 0o644),
        ("README-LINUX.txt", README_LINUX.encode("utf-8"), 0o644),
    ]
    for rel, data in sorted(kit_files.items()):
        mode = 0o755 if rel == "player_setup_linux.py" else 0o644
        members.append((f"kit/{rel}", data, mode))

    with tarfile.open(destination, "w:gz", compresslevel=9) as tar:
        for arcname, data, mode in members:
            info = tarfile.TarInfo(name=arcname)
            info.size = len(data)
            info.mode = mode
            info.mtime = 0
            info.uid = 0
            info.gid = 0
            info.uname = ""
            info.gname = ""
            tar.addfile(info, io.BytesIO(data))

    inventory = [
        {"path": path, "bytes": len(data), "mode": oct(mode), "sha256": digest(data)}
        for path, data, mode in members
    ]
    audit = {
        "result": "PASS_RECOMPLAUNCHER_LINUX_PACKAGE",
        "archive": str(destination),
        "archive_sha256": digest(destination.read_bytes()),
        "archive_bytes": destination.stat().st_size,
        "version": version,
        "bundled_sdl3": None if sdl3_dir is None else json.loads((sdl3_dir / "BUILDINFO.json").read_bytes()),
        "file_count": len(inventory),
        "files": inventory,
        "scope": "Clean ROM-free Linux setup kit and metadata only; no ROM, ROM-derived executable, cache, art or game data",
    }
    audit_path = out_dir / (name + ".audit.json")
    audit_path.write_text(json.dumps(audit, indent=2) + "\n", encoding="utf-8")
    return destination, audit_path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--version", default="1.0.27")
    parser.add_argument("--sdl3-dir", type=Path, default=DEFAULT_SDL3,
                        help="Output of tools/release/linux_sdl3/build_sdl3.sh")
    parser.add_argument("--no-bundled-sdl", action="store_true",
                        help="Development only: users then need a system SDL3 3.2+ package")
    args = parser.parse_args()
    sdl3_dir = None if args.no_bundled_sdl else args.sdl3_dir.resolve()
    if sdl3_dir is not None and not (sdl3_dir / "BUILDINFO.json").is_file():
        parser.error(f"{sdl3_dir} has no bundled SDL3 build; run tools/release/linux_sdl3/build_sdl3.sh")
    archive_path, audit_path = package(args.out_dir, args.version, sdl3_dir)
    print(archive_path)
    print(audit_path)


if __name__ == "__main__":
    main()
