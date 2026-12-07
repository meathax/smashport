#!/usr/bin/env python3
"""Build and launch the native Linux Smash T.V. player from a user-selected L8 ROM."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import threading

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
    "src/snd/board.cpp",
    "src/snd/audio.cpp",
    "src/snd/hifi.cpp",
    "src/snd/voices.cpp",
    "src/game/cosched.cpp",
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


def find_compilers():
    cxx = os.environ.get("CXX") or shutil.which("g++") or shutil.which("clang++") or shutil.which("c++")
    cc = os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang") or shutil.which("cc")
    if not cxx or not cc:
        raise RuntimeError(
            "A C++20 compiler (g++ or clang++) and C compiler (gcc or clang) are required to build "
            "Smash T.V. from your ROM. Install build-essential / gcc-c++ / base-devel and retry."
        )
    return cc, cxx


def find_sdl3_flags():
    pkg = shutil.which("pkg-config")
    if pkg:
        cflags = subprocess.run([pkg, "--cflags", "sdl3"], capture_output=True, text=True)
        libs = subprocess.run([pkg, "--libs", "sdl3"], capture_output=True, text=True)
        if cflags.returncode == 0 and libs.returncode == 0:
            return shlex.split(cflags.stdout), shlex.split(libs.stdout)
    for prefix in ("/usr", "/usr/local"):
        if (Path(prefix) / "include/SDL3/SDL.h").is_file():
            return ([f"-I{prefix}/include"] if prefix != "/usr" else []), ["-lSDL3"]
    raise RuntimeError(
        "SDL3 development headers (SDL3 >= 3.2) were not found. "
        "Install libsdl3-dev (Ubuntu/Debian), sdl3-devel (Fedora), or sdl3 (Arch) and retry."
    )


def default_data_dir(portable=False):
    if portable or (APP_ROOT / "portable.txt").is_file():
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
    sdl_cflags, sdl_libs = find_sdl3_flags()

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
        jobs.append((cxx_flags, src, obj_dir / f"host_{idx:03d}_{src.stem}.o"))
    for idx, src in enumerate(generated_sources):
        jobs.append((cxx_flags, src, obj_dir / f"gen_{idx:03d}_{src.stem}.o"))

    def compile_one(job):
        flags, src, obj = job
        run_logged([*flags, "-c", str(src), "-o", str(obj)])
        return obj

    objects = parallel_map(compile_one, jobs, compile_workers())

    print("progress 0.85 Linking the private native player", flush=True)
    exe = work / "SmashTV"
    run_logged([cxx, *[str(o) for o in objects], *sdl_libs, "-lpthread", "-o", str(exe)])
    os.chmod(exe, 0o755)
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
            record = dict(kit=kit_identity, generation=generation, exe=digest(exe), rom=digest(cached_rom))
            (temp / "player.json").write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
            target.rename(state / generation)
            os.replace(temp / "player.json", marker)
    for child in state.iterdir():
        if child.is_dir() and is_uuid(child.name) and child.name != generation:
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

    data_dir = args.data.expanduser().resolve() if args.data else default_data_dir(args.portable).resolve()
    state = data_dir / "native-player"
    logs_dir = data_dir / "logs"
    kit_identity = digest(KIT / "manifest.json")

    if args.prepare:
        if not args.rom or not args.data:
            print("Usage: SmashTV --prepare --rom=<retail L8 ZIP> --data=<dir>", file=sys.stderr)
            return 64
        try:
            build_into_state(args.rom, state, logs_dir, kit_identity)
        except Exception as error:
            print(f"Setup failed: {error}", file=sys.stderr)
            print(f"See {logs_dir / 'setup.log'} for details.", file=sys.stderr)
            return 65
        return 0

    exe, rom, status = load_valid_player(state, kit_identity)

    if args.play:
        if not args.data:
            print("Usage: SmashTV --play --data=<dir>", file=sys.stderr)
            return 64
        if status == "stale" and rom is not None:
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
        if args.rom or status != "ok":
            selected_rom = args.rom if args.rom else (rom if status == "stale" else pick_rom_interactive())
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
        proc = subprocess.run(cmd, cwd=exe.parent)
        return proc.returncode
    except OSError as error:
        print(f"Could not start prepared player: {error}", file=sys.stderr)
        return 67


if __name__ == "__main__":
    raise SystemExit(main())
