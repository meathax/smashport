#!/usr/bin/env python3
"""Build and launch the native Linux Smash T.V. player from a user-selected L8 ROM."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import threading
import time

KIT = Path(__file__).resolve().parent
APP_ROOT = KIT.parent
sys.path.insert(0, str(KIT / "tools/player"))
from prepare import prepare, digest  # noqa: E402

HOST_CXX_SOURCES = [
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


def compile_workers():
    """Keep parallel compile memory bounded on desktop/handheld Linux PCs."""
    env_jobs = os.environ.get("STV_JOBS")
    if env_jobs and env_jobs.isdigit() and int(env_jobs) > 0:
        return int(env_jobs)
    return max(1, min(os.cpu_count() or 1, 6))


def new_uuid():
    raw = bytearray(os.urandom(16))
    raw[6] = (raw[6] & 15) | 0x40
    raw[8] = (raw[8] & 63) | 0x80
    text = raw.hex()
    return "-".join((text[:8], text[8:12], text[12:16], text[16:20], text[20:]))


def is_uuid(text):
    if len(text) != 36 or any(text[i] != "-" for i in (8, 13, 18, 23)):
        return False
    try:
        int(text.replace("-", ""), 16)
    except ValueError:
        return False
    return True


def parallel_map(function, items, workers):
    results = [None] * len(items)
    next_index = 0
    lock = threading.Lock()
    failure = []

    def worker():
        nonlocal next_index
        while True:
            with lock:
                if next_index >= len(items) or failure:
                    return
                index = next_index
                next_index += 1
            try:
                results[index] = function(items[index])
            except BaseException as error:
                with lock:
                    failure.append(error)
                return

    threads = [threading.Thread(target=worker) for _ in range(min(workers, len(items)))]
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join()
    if failure:
        raise failure[0]
    return results


# SDL3 shared library + headers shipped in the kit (zlib license), built on a
# glibc 2.31 baseline by tools/release/linux_sdl3/build_sdl3.sh. The built
# player loads it from its own folder, so no SDL3 package is needed.
BUNDLED_SDL = KIT / "third_party/SDL3-linux-x64"

# Packages for a compiler toolchain, by /etc/os-release ID or ID_LIKE.
STEAMOS_HINT = (
    "SteamOS (Steam Deck) has no compiler on its read-only system. In Desktop Mode, open Konsole in "
    "this folder and build once inside a distrobox container:\n"
    "  distrobox create --yes --name smashtv --image debian:12\n"
    "  distrobox enter smashtv -- sudo apt-get update\n"
    "  distrobox enter smashtv -- sudo apt-get install -y g++ python3\n"
    "  distrobox enter smashtv -- ./SmashTV --prepare --rom=/path/to/smashtv.zip "
    "--data=\"$HOME/.local/share/SmashTV\"\n"
    "Then start ./SmashTV normally (add it to Steam as a Non-Steam Game for Gaming Mode)."
)
TOOLCHAIN_HINTS = {
    "steamos": STEAMOS_HINT,
    "debian": "sudo apt install g++ python3",
    "ubuntu": "sudo apt install g++ python3",
    "fedora": "sudo dnf install gcc-c++ python3",
    "rhel": "sudo dnf install gcc-c++ python3",
    "arch": "sudo pacman -S --needed base-devel python",
    "suse": "sudo zypper install gcc-c++ python3",
    "opensuse": "sudo zypper install gcc-c++ python3",
    "alpine": "sudo apk add build-base python3 sdl3-dev",
    "void": "sudo xbps-install base-devel python3",
    "gentoo": "sudo emerge sys-devel/gcc dev-lang/python",
    "solus": "sudo eopkg install -c system.devel",
    "nixos": "nix-shell -p gcc python3 sdl3",
}
SDL_HINTS = {
    "debian": "sudo apt install libsdl3-dev pkg-config",
    "ubuntu": "sudo apt install libsdl3-dev pkg-config",
    "fedora": "sudo dnf install SDL3-devel pkgconf-pkg-config",
    "rhel": "sudo dnf install SDL3-devel pkgconf-pkg-config",
    "arch": "sudo pacman -S --needed sdl3 pkgconf",
    "suse": "sudo zypper install SDL3-devel pkg-config",
    "opensuse": "sudo zypper install SDL3-devel pkg-config",
    "alpine": "sudo apk add sdl3-dev pkgconf",
    "void": "sudo xbps-install SDL3-devel pkg-config",
    "nixos": "nix-shell -p sdl3 pkg-config",
}

# Must accept the C++20 the host and translated sources use.
CXX20_PROBE = """#include <bit>
#include <charconv>
#include <span>
#include <string>
int main() { std::string s = "--rom=x"; std::span<char> v(s.data(), s.size());
  return s.starts_with("--") && std::popcount(unsigned(v.size())) ? 0 : 1; }
"""


def os_release():
    for path in ("/etc/os-release", "/usr/lib/os-release"):
        try:
            rows = Path(path).read_text(encoding="utf-8", errors="replace").splitlines()
        except OSError:
            continue
        info = {}
        for row in rows:
            key, sep, value = row.partition("=")
            if sep:
                info[key.strip()] = value.strip().strip('"')
        return info
    return {}


def install_hint(table):
    info = os_release()
    for key in [info.get("ID", ""), *info.get("ID_LIKE", "").split()]:
        if key in table:
            return table[key]
    return None


def compiler_candidates(env_name, names, versioned):
    seen = []
    chosen = os.environ.get(env_name)
    if chosen:
        return [chosen]
    for name in [*names, *versioned]:
        path = shutil.which(name)
        if path and path not in seen:
            seen.append(path)
    return seen


def accepts_cxx20(cxx):
    with tempfile.TemporaryDirectory() as scratch:
        probe = Path(scratch) / "cxx20_probe.cpp"
        probe.write_text(CXX20_PROBE, encoding="utf-8")
        try:
            result = subprocess.run([cxx, "-std=c++20", "-fsyntax-only", str(probe)],
                                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        except OSError:
            return False
    return result.returncode == 0


def find_compilers():
    """Pick a C++20-capable C++ compiler (newer versioned ones on older distros) and a C compiler."""
    versions = range(20, 9, -1)
    cxx_list = compiler_candidates("CXX", ["g++", "clang++", "c++"],
                                   [f"g++-{v}" for v in versions] + [f"clang++-{v}" for v in versions])
    cxx = next((c for c in cxx_list if accepts_cxx20(c)), None)
    cc_list = compiler_candidates("CC", ["gcc", "clang", "cc"], [])
    cc = cc_list[0] if cc_list else None
    if cxx and not os.environ.get("CC"):
        # Pair the C compiler with the chosen C++ compiler when one exists (g++-12 -> gcc-12).
        name = Path(cxx).name
        partner = shutil.which(name.replace("clang++", "clang").replace("g++", "gcc").replace("c++", "cc"))
        cc = partner or cc
    if not cxx or not cc:
        found = ", ".join(cxx_list) or "none"
        hint = install_hint(TOOLCHAIN_HINTS) or "install GCC 10+ or Clang 12+ with your package manager"
        raise RuntimeError(
            "A C++20 compiler (GCC 10+ or Clang 12+) and a C compiler are required to build Smash T.V. "
            f"from your ROM (C++ compilers found: {found}). Try: {hint}"
        )
    return cc, cxx


def bundled_sdl_status():
    """Return (usable, reason) for the kit's own SDL3 build on this machine."""
    library = BUNDLED_SDL / "lib/libSDL3.so.0"
    if not library.is_file() or not (BUNDLED_SDL / "include/SDL3/SDL.h").is_file():
        return False, "this kit has no bundled SDL3"
    if platform.machine().lower() not in ("x86_64", "amd64"):
        return False, f"the bundled SDL3 is x86_64 only (this machine is {platform.machine()})"
    libc, version = platform.libc_ver()
    if libc != "glibc":
        return False, "the bundled SDL3 needs glibc (this system uses another C library, e.g. musl)"
    try:
        needed = json.loads((BUNDLED_SDL / "BUILDINFO.json").read_bytes())["max_glibc_symbol"]
        need = tuple(int(p) for p in needed.split("_", 1)[1].split("."))
        have = tuple(int(p) for p in version.split(".")[:2])
        if have < need:
            return False, f"the bundled SDL3 needs glibc {needed[6:]} or newer (this system has {version})"
    except (OSError, KeyError, ValueError, IndexError):
        pass
    return True, ""


def system_sdl3_flags():
    pkg = shutil.which("pkg-config") or shutil.which("pkgconf")
    if pkg:
        ok = subprocess.run([pkg, "--atleast-version=3.2", "sdl3"], capture_output=True).returncode == 0
        cflags = subprocess.run([pkg, "--cflags", "sdl3"], capture_output=True, text=True)
        libs = subprocess.run([pkg, "--libs", "sdl3"], capture_output=True, text=True)
        if ok and cflags.returncode == 0 and libs.returncode == 0:
            return shlex.split(cflags.stdout), shlex.split(libs.stdout)
    for prefix in ("/usr", "/usr/local"):
        if (Path(prefix) / "include/SDL3/SDL.h").is_file():
            return ([f"-I{prefix}/include"] if prefix != "/usr" else []), ["-lSDL3"]
    return None


def find_sdl3():
    """Return (cflags, link args, files to place beside the player, description).

    STV_SDL=auto (default) uses the bundled SDL3 and falls back to the system
    package where the bundled build cannot run; STV_SDL=system or =bundled forces one.
    """
    choice = os.environ.get("STV_SDL", "auto").strip().lower() or "auto"
    if choice not in ("auto", "bundled", "system"):
        raise RuntimeError(f"STV_SDL must be auto, bundled or system (got {choice!r})")
    usable, reason = bundled_sdl_status()
    if choice != "system" and usable:
        library = BUNDLED_SDL / "lib/libSDL3.so.0"
        # Literal $ORIGIN (no shell): the player finds libSDL3.so.0 in its own folder.
        return ([f"-I{BUNDLED_SDL / 'include'}"], [str(library), "-Wl,-rpath,$ORIGIN"],
                [library], "bundled SDL3")
    if choice == "bundled":
        raise RuntimeError(f"STV_SDL=bundled was requested but {reason}.")
    system = system_sdl3_flags()
    if system:
        return system[0], system[1], [], "system SDL3"
    why = f"{reason[0].upper()}{reason[1:]}, and " if reason and choice == "auto" else ""
    hint = install_hint(SDL_HINTS) or "install the SDL3 development package (3.2 or newer)"
    raise RuntimeError(f"{why}SDL3 3.2+ development files were not found. Try: {hint}")


def default_data_dir(portable=False):
    if portable or (APP_ROOT / "portable.txt").is_file():
        # An AppImage mount is temporary and read-only. Keep portable data
        # beside the image, including when running with --appimage-extract-and-run.
        if os.environ.get("APPIMAGE") and (APP_ROOT / "AppRun").is_file():
            return Path(os.environ["APPIMAGE"]).resolve().parent / "SmashTV-data"
        return APP_ROOT / "data"
    env_data = os.environ.get("RECOMPLAUNCHER_DATA")
    if env_data:
        return Path(env_data)
    xdg = os.environ.get("XDG_DATA_HOME")
    base = Path(xdg) if xdg else Path.home() / ".local/share"
    return base / "SmashTV"


def pick_rom_interactive():
    if shutil.which("zenity"):
        res = subprocess.run(
            ["zenity", "--file-selection", "--title=Select your Smash T.V. retail L8 ROM ZIP",
             "--file-filter=ROM archives (*.zip) | *.zip", "--file-filter=All files | *"],
            capture_output=True, text=True,
        )
        if res.returncode == 0 and res.stdout.strip():
            return Path(res.stdout.strip())
        return None
    if shutil.which("kdialog"):
        res = subprocess.run(
            ["kdialog", "--getopenfilename", str(Path.home()), "*.zip|ROM archives (*.zip)"],
            capture_output=True, text=True,
        )
        if res.returncode == 0 and res.stdout.strip():
            return Path(res.stdout.strip())
        return None
    if sys.stdin.isatty():
        answer = input("Path to your Smash T.V. retail L8 ROM ZIP (or folder): ").strip()
        return Path(answer).expanduser() if answer else None
    return None


def compile_player(rom, work, log_file):
    cc, cxx = find_compilers()
    sdl_cflags, sdl_libs, sdl_runtime, sdl_name = find_sdl3()
    log_file.write(f"Compilers: {cc} / {cxx}; using {sdl_name}\n")
    log_file.flush()

    def run_logged(cmd):
        proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if proc.stdout:
            log_file.write(proc.stdout)
            log_file.flush()
        if proc.returncode != 0:
            raise RuntimeError(f"Command failed ({proc.returncode}): {' '.join(map(str, cmd))}")

    print("progress 0.10 Validating the selected ROM", flush=True)
    cache = work / "selected-l8.zip"
    generated = prepare(rom, cache, work / "generated")
    print("progress 0.30 Translating and compiling native player", flush=True)

    obj_dir = work / "obj"
    obj_dir.mkdir(parents=True, exist_ok=True)

    ach = KIT / "third_party/recomp_achievements"
    rc = ach / "third_party/rcheevos"
    cjson = ach / "third_party/cjson"
    c_sources = [
        ach / "src/rl_achievements.c",
        cjson / "cJSON.c",
        *sorted((rc / "src/runtime").glob("*.c")),
        *sorted((rc / "src/util").glob("*.c")),
    ]
    c_flags = [
        cc, "-std=gnu99", "-O2", "-DNDEBUG", "-DRC_DISABLE_LUA", "-w",
        f"-I{ach / 'include'}", f"-I{rc / 'include'}", f"-I{rc / 'src'}", f"-I{cjson}",
    ]

    cxx_flags = [
        cxx, "-std=c++20", "-O2", "-DNDEBUG", "-DSTV_RECOMP_ACHIEVEMENTS", "-w",
        f"-I{KIT / 'include'}", f"-I{KIT / 'third_party/ymfm'}",
        f"-I{ach / 'include'}", f"-I{generated / 'l8'}",
        *sdl_cflags,
    ]

    generated_sources = [*sorted((generated / "l8").glob("l8_*.cpp")), generated / "snd/snd_code.cpp"]
    host_sources = [KIT / rel for rel in HOST_CXX_SOURCES]

    jobs = []
    for idx, src in enumerate(c_sources):
        jobs.append((c_flags, src, obj_dir / f"c_{idx:03d}_{src.stem}.o"))
    for idx, src in enumerate(host_sources):
        # Optimize the pixel loops without changing the portable CPU baseline
        # or spending extra RAM compiling the large translated program.
        flags = cxx_flags + ["-O3"] if src.name in ("gfx.cpp", "sdl_main.cpp") else cxx_flags
        jobs.append((flags, src, obj_dir / f"host_{idx:03d}_{src.stem}.o"))
    for idx, src in enumerate(generated_sources):
        jobs.append((cxx_flags, src, obj_dir / f"gen_{idx:03d}_{src.stem}.o"))

    def compile_one(job):
        flags, src, obj = job
        run_logged([*flags, "-c", str(src), "-o", str(obj)])
        return obj

    objects = parallel_map(compile_one, jobs, compile_workers())

    print("progress 0.85 Linking the private native player", flush=True)
    exe = work / "SmashTV"
    link = [cxx, *[str(o) for o in objects], *sdl_libs, "-lpthread", "-o", str(exe)]
    try:
        # Prefer a self-contained C++ runtime: the player then survives distro
        # upgrades and runs on the host when built in a container (SteamOS).
        run_logged([*link, "-static-libstdc++", "-static-libgcc"])
    except RuntimeError:
        log_file.write("Static C++ runtime unavailable; linking the shared one.\n")
        run_logged(link)
    os.chmod(exe, 0o755)
    for runtime in sdl_runtime:
        shutil.copyfile(runtime, work / runtime.name)
    return exe, cache


def load_valid_player(state, kit_identity):
    marker = state / "player.json"
    if not marker.is_file():
        return None, None, None
    try:
        saved = json.loads(marker.read_bytes())
        gen = saved["generation"]
        if not is_uuid(gen):
            return None, None, None
        folder = state / gen
        exe = folder / "SmashTV"
        rom = folder / "selected-l8.zip"
        if not exe.is_file() or not rom.is_file():
            return None, None, None
        if digest(rom) != saved["rom"]:
            return None, None, None
        if saved["kit"] != kit_identity:
            # Kit was updated: return the saved ROM so caller can rebuild in place.
            return None, rom, "stale"
        if digest(exe) != saved["exe"]:
            return None, rom, "corrupt"
        for name, expected in saved.get("runtime", {}).items():
            if not (folder / name).is_file() or digest(folder / name) != expected:
                return None, rom, "corrupt"
        return exe, rom, "ok"
    except (OSError, KeyError, ValueError):
        return None, None, None


def build_into_state(rom, state, logs_dir, kit_identity):
    state.mkdir(parents=True, exist_ok=True)
    logs_dir.mkdir(parents=True, exist_ok=True)
    log_path = logs_dir / "setup.log"
    marker = state / "player.json"
    print("progress 0.05 Preparing the private native player", flush=True)
    generation = new_uuid()
    with log_path.open("w", encoding="utf-8") as log_file:
        with tempfile.TemporaryDirectory(dir=state) as td:
            temp = Path(td)
            target = temp / generation
            target.mkdir()
            exe, cached_rom = compile_player(rom.resolve(), target, log_file)
            shutil.rmtree(target / "generated", ignore_errors=True)
            shutil.rmtree(target / "obj", ignore_errors=True)
            runtime = {p.name: digest(p) for p in target.glob("*.so*")}
            record = dict(kit=kit_identity, generation=generation, exe=digest(exe), rom=digest(cached_rom),
                          source=digest(rom) if rom.is_file() else None,
                          runtime=runtime)
            (temp / "player.json").write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
            target.rename(state / generation)
            os.replace(temp / "player.json", marker)
    for child in state.iterdir():
        # Older players, and the work folders of setups that were killed (a day old: none still runs).
        if child.is_dir() and ((is_uuid(child.name) and child.name != generation) or
                               (re.fullmatch("tmp[a-z0-9_]{8}", child.name) and
                                time.time() - child.stat().st_mtime > 86400)):
            shutil.rmtree(child, ignore_errors=True)
    print("progress 1.00 Ready", flush=True)
    return state / generation / "SmashTV", state / generation / "selected-l8.zip"


def main():
    parser = argparse.ArgumentParser(add_help=True)
    parser.add_argument("--prepare", action="store_true")
    parser.add_argument("--play", action="store_true")
    parser.add_argument("--portable", action="store_true")
    parser.add_argument("--rom", type=Path)
    parser.add_argument("--data", type=Path)
    args, passthrough = parser.parse_known_args()

    if args.rom:
        args.rom = args.rom.expanduser()
    data_dir = args.data.expanduser().resolve() if args.data else default_data_dir(args.portable).resolve()
    state = data_dir / "native-player"
    logs_dir = data_dir / "logs"
    kit_identity = digest(KIT / "manifest.json")
    exe, rom, status = load_valid_player(state, kit_identity)
    # Steam shortcuts can pass the same original ZIP on every start. Its hash
    # may differ from the normalized ZIP. Validate the installed kit first.
    reuse = False
    if args.rom and status == "ok" and args.rom.is_file():
        installed = json.loads((state / "player.json").read_bytes())
        reuse = digest(args.rom) in (installed.get("source"), installed["rom"])

    if args.prepare:
        # prepare.keeps_copy: the launcher reruns this step without the ROM once
        # the player keeps its own copy. Rebuild from that one.
        selected_rom = args.rom or (rom if args.data and status in ("ok", "stale", "corrupt") else None)
        if not selected_rom or not args.data:
            print("Usage: SmashTV --prepare --rom=<retail L8 ZIP> --data=<dir>", file=sys.stderr)
            return 64
        if reuse or (not args.rom and status == "ok"):
            print("progress 1.00 Ready (existing player verified)", flush=True)
            return 0
        try:
            build_into_state(selected_rom, state, logs_dir, kit_identity)
        except Exception as error:
            print(f"Setup failed: {error}", file=sys.stderr)
            print(f"See {logs_dir / 'setup.log'} for details.", file=sys.stderr)
            return 65
        return 0

    if args.play:
        if not args.data:
            print("Usage: SmashTV --play --data=<dir>", file=sys.stderr)
            return 64
        if status in ("stale", "corrupt") and rom is not None:
            try:
                exe, rom = build_into_state(rom, state, logs_dir, kit_identity)
                status = "ok"
            except Exception as error:
                print(f"In-place rebuild failed: {error}", file=sys.stderr)
                return 65
        if status != "ok" or not exe or not rom:
            print("The prepared player is missing or incomplete. Run setup again.", file=sys.stderr)
            return 66
    else:
        if (args.rom and not reuse) or status != "ok":
            selected_rom = args.rom if args.rom else (rom if status in ("stale", "corrupt") else pick_rom_interactive())
            if not selected_rom:
                print("No retail L8 ROM ZIP selected.", file=sys.stderr)
                return 64
            try:
                exe, rom = build_into_state(selected_rom, state, logs_dir, kit_identity)
            except Exception as error:
                print(f"Setup failed: {error}", file=sys.stderr)
                print(f"See {logs_dir / 'setup.log'} for details.", file=sys.stderr)
                return 65

    cmd = [str(exe), f"--rom={rom}", f"--data={data_dir}", *passthrough]
    try:
        os.chdir(exe.parent)
        os.execv(exe, cmd)
    except OSError as error:
        print(f"Could not start prepared player: {error}", file=sys.stderr)
        return 67


if __name__ == "__main__":
    raise SystemExit(main())
