"""Build a per-user offline Windows installer from a fresh, explicitly selected payload."""
import argparse
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[3]
HERE = Path(__file__).resolve().parent
HOST = """base zip gsp/machine gsp/gfx gsp/run gsp/state gsp/variants gsp/companions gsp/extra_players gsp/turrets snd/board snd/audio snd/hifi snd/voices game/cosched
net/rollback net/udp net/lobby host/pc_menu host/pc_settings host/variant_toast host/video_filter
host/enhance host/gpu_effects host/ray_scene host/room_lighting host/gpu_resident host/dxr_lighting host/gpu_filter
host/win_main host/wasapi host/update_check host/audio_fx""".split()
GENERATOR = """tools/player/prepare.py tools/player/l8_locations.json tools/gsp2cpp/compare.py
tools/gsp2cpp/codemap.py tools/gsp2cpp/decode.py tools/gsp2cpp/retail_tables.py
tools/gsp2cpp/emit.py tools/gsp2cpp/isa_table.json
tools/m6809_aot/codemap6809.py tools/m6809_aot/decode6809.py tools/m6809_aot/emit6809.py
docs/reference-rom-profile.json src/gsp/enhanced.cpp src/net/handshake.cpp""".split()
GRAPHICS = ROOT / "third_party/graphics"
LEADERBOARD = ROOT / "third_party/recomp_leaderboard"
# Keep in step with CMakeLists.txt STV_LEADERBOARD_URL (STV_LEADERBOARD_URL env overrides at run time).
LEADERBOARD_URL = "https://recomp-leaderboard.meathax.workers.dev"
# SDL3 gamepad input (PlayStation, Switch and generic DirectInput pads; XInput
# alone only sees Xbox-style pads). Keep in step with dependencies.lock.json.
SDL_DEFAULT = ROOT / "build/platform-sdk/SDL3-3.2.24"
SDL_DLL_SHA256 = "2b026f93eb4077f94dba99be291fcc0a25c383e36448568ded02755c0c8e94c2"


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def copy(src, dst):
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(src, dst)


def write(path, content):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content, encoding="utf8")


def project_metadata(stage):
    def sanitize(row):
        if isinstance(row, list):
            return [sanitize(v) for v in row]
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
                out[k] = sanitize(v)
        return out
    for stem in ("stage_balance", "data_roots", "patchpoints", "balance", "scene_writes"):
        name = Path("data") / ("enhanced_" + stem + ".json")
        write(stage / name, json.dumps(sanitize(json.loads((ROOT / name).read_bytes()))))


def host_objects(stage, temp, tc, eos, dxc, sdl, shader_cache=None):
    cpp = tc / "bin/clang++.exe"
    gen = temp / "shaders"
    gen.mkdir()
    # Seed a private copy. compile_shaders verifies the compiler, included
    # sources, entry point and optimisation key and prunes its own directory.
    if shader_cache:
        cache = gen / "shader-cache"
        cache.mkdir()
        for blob in shader_cache.glob("*.cso"):
            copy(blob, cache / blob.name)
    fxc = dxc.with_name("fxc.exe")
    subprocess.run([sys.executable, HERE / "compile_shaders.py",
                    fxc if fxc.is_file() else "fxc.exe", gen / "resident_bytecode.hpp"], check=True)
    subprocess.run([sys.executable, HERE / "compile_shaders.py",
                    fxc if fxc.is_file() else "fxc.exe", gen / "particle_bytecode.hpp", "--particles"], check=True)
    subprocess.run([dxc, "-T", "cs_6_5", "-E", "main", "-O3", "-Fh", gen / "dxr_shader.hpp",
                    "-Vn", "stv_dxr_shader", ROOT / "src/host/dxr_lighting.hlsl"], check=True)
    includes = [ROOT / "include", ROOT / "third_party/ymfm", GRAPHICS / "runtime/post",
                GRAPHICS / "third_party/librashader/include", gen]
    achievements = ROOT / "third_party/recomp_achievements"
    includes.append(achievements / "include")
    includes.append(LEADERBOARD / "include")
    if sdl:
        includes.append(sdl / "include")
    if eos:
        includes.append(eos / "SDK/Include")
    # The MinGW Windows headers stop before D3D11.4 even though current Windows
    # DXR hosts use ID3D11Device5 fencing. Prefer MinGW's compatible base
    # declarations, then fall through to the installed SDK for newer headers.
    sdk_after = []
    resolved_dxc = dxc.resolve()
    if (resolved_dxc.name.lower() == "dxc.exe" and
            len(resolved_dxc.parents) >= 4 and
            resolved_dxc.parents[0].name.lower() in ("x64", "x86", "arm64")):
        sdk_root = resolved_dxc.parents[3] / "Include" / resolved_dxc.parents[1].name
        sdk_after = [sdk_root / name for name in ("um", "shared") if (sdk_root / name).is_dir()]
    path_map = "-ffile-prefix-map=" + str(ROOT) + "=."
    flags = ["-std=c++20", "-O2", path_map, "-DNDEBUG", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN", "-DUNICODE",
             "-D_UNICODE", "-DWINVER=0x0a00", "-D_WIN32_WINNT=0x0a00",
             "-DSTV_HAS_EOS=" + ("1" if eos else "0"), "-DSTV_PLAYER_RELEASE=1",
             "-DSTV_RECOMP_ACHIEVEMENTS", "-DSTV_LEADERBOARD_URL=L\"" + LEADERBOARD_URL + "\""]
    if sdl:
        flags.append("-DSTV_SDL_PADS")
    owners = HOST + (["net/epic_rooms"] if eos else [])
    sources = [ROOT / "src" / (n + ".cpp") for n in owners] + [
        ROOT / "third_party/ymfm/ymfm_opm.cpp", GRAPHICS / "runtime/post/post_chain.cpp",
        LEADERBOARD / "src/rl_leaderboard.cpp"]
    (stage / "host").mkdir()
    def compile_one(src):
        subprocess.run([cpp, *flags, *["-I" + str(p) for p in includes],
                        *["-idirafter" + str(p) for p in sdk_after], "-c", src,
                        "-o", stage / "host" / (src.stem + ".o")], check=True)
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        list(pool.map(compile_one, sources))
    rc = achievements / "third_party/rcheevos"
    cjson = achievements / "third_party/cjson"
    c_sources = [achievements / "src/rl_achievements.c", cjson / "cJSON.c",
                 *sorted((rc / "src/runtime").glob("*.c")), *sorted((rc / "src/util").glob("*.c"))]
    for source in c_sources:
        subprocess.run([cpp, "-x", "c", "-std=gnu99",
                        "-O2", path_map, "-DRC_DISABLE_LUA", "-I", achievements / "include",
                        "-I", rc / "include", "-I", rc / "src", "-I", cjson,
                        "-c", source, "-o", stage / "host" / ("ach_" + source.stem + ".o")], check=True)
    copy(achievements / "LICENSE", stage / "runtime/licenses/RecompAchievements.txt")
    copy(rc / "LICENSE", stage / "runtime/licenses/rcheevos.txt")
    copy(cjson / "LICENSE", stage / "runtime/licenses/cJSON.txt")
    if sdl:
        if (sdl / "lib/libSDL3.dll.a").is_file():
            import_library, dll = sdl / "lib/libSDL3.dll.a", sdl / "bin/SDL3.dll"
        else:
            import_library, dll = sdl / "lib/x64/SDL3.lib", sdl / "lib/x64/SDL3.dll"
        if sha(dll) != SDL_DLL_SHA256:
            raise ValueError("SDL3.dll does not match the pinned 3.2.24 release: " + str(dll))
        copy(import_library, stage / "host/sdl.lib")
        copy(dll, stage / "runtime/SDL3.dll")
        sdl_license = sdl / "LICENSE.txt"
        if not sdl_license.is_file():
            sdl_license = sdl.parent / "LICENSE.txt"
        copy(sdl_license, stage / "runtime/licenses/SDL3.txt")
    if eos:
        copy(eos / "SDK/Lib/EOSSDK-Win64-Shipping.lib", stage / "host/eos.lib")


def toolchain(stage, tc):
    llvm = stage / "llvm"
    # The .cfg files select libc++, compiler-rt, libunwind and lld for the
    # MinGW target. Without them clang searches for GNU libstdc++ headers and
    # the end user's first setup cannot compile the translated game.
    for name in ("clang++.exe", "clang-22.exe", "ld.lld.exe", "libLLVM-22.dll", "libclang-cpp.dll",
                 "libc++.dll", "libunwind.dll",
                 "x86_64-w64-windows-gnu.cfg", "mingw32-common.cfg"):
        copy(tc / "bin" / name, llvm / "bin" / name)
    pthread = tc / "bin/libwinpthread-1.dll"
    if pthread.is_file():
        copy(pthread, llvm / "bin/libwinpthread-1.dll")
    for name in ("include", "lib/clang/22/include", "lib/clang/22/lib/windows",
                 "x86_64-w64-mingw32/lib", "x86_64-w64-mingw32/share/mingw32"):
        shutil.copytree(tc / name, llvm / name)
    copy(tc / "LICENSE.TXT", llvm / "LICENSE.TXT")
    py = tc / "python"
    for name in ("python.exe", "python312.dll", "python3.dll", "vcruntime140.dll",
                 "vcruntime140_1.dll", "LICENSE.txt"):
        source = py / name
        if not source.is_file() and name in ("python3.dll", "vcruntime140_1.dll"):
            continue
        copy(source, stage / "python" / name)
    for name in ("libcrypto-3-x64.dll", "_hashlib.pyd", "_bz2.pyd", "_lzma.pyd", "select.pyd", "_socket.pyd"):
        source = py / "DLLs" / name
        if source.is_file():
            copy(source, stage / "DLLs" / name)
    for src in (py / "Lib").rglob("*.py"):
        rel = src.relative_to(py)
        if not set(rel.parts) & {"site-packages", "__pycache__", "test", "tests", "idlelib", "tkinter", "ensurepip", "venv"}:
            copy(src, stage / rel)


def runtime(stage, eos, config):
    rt = stage / "runtime"
    licenses = {"librashader-MPL.txt":"third_party/librashader/LICENSE.md",
                "librashader-GPL.txt":"third_party/librashader/LICENSE-GPL.md",
                "blurbusters-MIT.txt":"runtime/post/blurbusters/LICENSE",
                "PINS_crt.md":"third_party/PINS_crt.md", "PROVENANCE.json":"PROVENANCE.json",
                "LICENSE-LLVM.txt":"third_party/librashader/dxc/LICENSE-LLVM.txt",
                "LICENSE-MS.txt":"third_party/librashader/dxc/LICENSE-MS.txt",
                "LICENCE-MIT.txt":"third_party/librashader/dxc/LICENCE-MIT.txt",
                "librashader-d3d11-PROVENANCE.json":"librashader-d3d11/PROVENANCE.json"}
    binaries = {"librashader_d3d11.dll":"librashader-d3d11/librashader_d3d11.dll",
                "librashader.dll":"third_party/librashader/bin/librashader.dll",
                "dxcompiler.dll":"third_party/librashader/dxc/dxcompiler.dll"}
    for row in json.loads((ROOT / "tools/release/graphics-files.json").read_bytes())["files"]:
        n = row["path"]
        src = GRAPHICS / (licenses[Path(n).name] if n.startswith("licenses/") else binaries.get(n,n))
        if sha(src) != row["sha256"]:
            raise ValueError("Graphics inventory mismatch: " + n)
        copy(src, rt / n)
    if eos:
        keys = dict(line.split("=", 1) for line in config.read_text().splitlines() if "=" in line)
        required = {"ProductId", "SandboxId", "DeploymentId", "ClientId", "ClientSecret"}
        if set(keys) != required or not all(v and not any(c.isspace() for c in v) for v in keys.values()):
            raise ValueError("Expected only the five EOS game-client settings")
        copy(config, rt / "eos-client.ini")
        copy(eos / "SDK/Bin/EOSSDK-Win64-Shipping.dll", rt / "EOSSDK-Win64-Shipping.dll")
        copy(eos / "ThirdPartyNotices/ThirdPartySoftwareNotice.txt", rt / "licenses/EOS.txt")
    for lib in ("ymfm", "tmnt-port", "arcade-lan-lobby"):
        copy(ROOT / "third_party" / lib / "LICENSE", rt / "licenses" / (lib + ".txt"))
    copy(ROOT / "third_party/fonts/pressstart2p/OFL.txt", rt / "licenses/PressStart2P-OFL.txt")
    copy(ROOT / "THIRD_PARTY_NOTICES.md", rt / "licenses/THIRD_PARTY_NOTICES.md")
    copy(ROOT / "assets/fx/effects.fxpack", rt / "effects.fxpack")   # filmed effects, own work: no game content


def check_host_sources(eos):
    """Every player host/net/gsp/snd/game source must be precompiled into the kit; a new file
    left out of HOST would only fail at the end user's first-run link."""
    compiled = set(HOST) | {"net/handshake", "gsp/enhanced"}  # both are compiled during setup
    if eos:
        compiled.add("net/epic_rooms")
    present = {p.relative_to(ROOT / "src").with_suffix("").as_posix()
               for d in ("host", "net", "gsp", "snd", "game") for p in (ROOT / "src" / d).glob("*.cpp")}
    if not eos:
        present.discard("net/epic_rooms")
    # The Windows kit always uses win_main. SDL can supply pad input there.
    present.discard("host/sdl_main")
    missing = sorted(present - compiled)
    if missing:
        raise ValueError("Installer HOST list is missing player sources: " + ", ".join(missing))


sys.path.insert(0, str(HERE.parent))
from launcher_package import authenticode_size  # noqa: E402


def signer(args):
    """Authenticode signing: Windows Smart App Control blocks an unsigned
    downloaded SmashTV.exe ("could not verify its publisher"), and SmartScreen
    warns on it. Only a publicly trusted code-signing certificate fixes that
    (Azure Artifact Signing, or an OV/EV certificate); self-signed does not.

    STV_SIGN_ARGS selects the certificate, e.g.
      /dlib C:\\...\\Azure.CodeSigning.Dlib.dll /dmdf C:\\...\\metadata.json
      /sha1 <thumbprint of a certificate in the user store>
    STV_SIGNTOOL overrides signtool.exe; STV_SIGN_TIMESTAMP the RFC 3161 server.
    """
    if not args.sign:
        return None
    select = os.environ.get("STV_SIGN_ARGS", "").split()
    if not select:
        raise ValueError("--sign needs STV_SIGN_ARGS (certificate selection for signtool)")
    tool = os.environ.get("STV_SIGNTOOL") or shutil.which("signtool.exe")
    if not tool:
        raise ValueError("--sign needs signtool.exe on PATH or STV_SIGNTOOL")
    stamp = os.environ.get("STV_SIGN_TIMESTAMP", "http://timestamp.acs.microsoft.com")
    def sign(paths):
        paths = [p for p in paths if authenticode_size(p.read_bytes()) == 0]
        for i in range(0, len(paths), 50):
            subprocess.run([tool, "sign", "/fd", "SHA256", "/tr", stamp, "/td", "SHA256", *select,
                            *map(str, paths[i:i + 50])], check=True)
        for p in paths:
            if authenticode_size(p.read_bytes()) == 0:
                raise RuntimeError("signtool left " + str(p) + " unsigned")
    return sign


def assemble(args):
    if not args.eos or not args.config:
        raise ValueError("The shipping player requires the EOS SDK and game-client configuration")
    if not args.sdl or not (args.sdl / "include/SDL3/SDL.h").is_file():
        raise ValueError("The shipping player requires the SDL3 3.2.24 SDK (--sdl) for non-XInput controllers")
    check_host_sources(args.eos is not None)
    out = args.output.resolve()
    if out.is_relative_to(ROOT):
        raise ValueError("Installer output must be outside the private checkout")
    out.parent.mkdir(parents=True, exist_ok=True)
    csc = Path(os.environ["WINDIR"]) / "Microsoft.NET/Framework64/v4.0.30319/csc.exe"
    def build_cs(dest, options):
        # csc.exe reads forward slashes in a source path as option switches and
        # then looks for the bare file name in the working directory. Run it
        # from the installer folder and pass Windows-separated paths.
        win = lambda path: str(path).replace("/", "\\")
        options = [o.split(":", 1)[0] + ":" + win(o.split(":", 1)[1]) if o.startswith("/resource:") else o
                   for o in options]
        subprocess.run([csc, "/nologo", "/optimize+", "/platform:x64", "/r:System.Windows.Forms.dll",
                        "/r:System.Drawing.dll", "/r:Microsoft.CSharp.dll", "/r:System.Core.dll",
                        "/r:System.IO.Compression.dll", "/r:System.IO.Compression.FileSystem.dll",
                        "/win32icon:" + win(ROOT / "src/host/resources/smash.ico"),
                        "/out:" + win(dest), *options, "PlayerSetup.cs"], check=True, cwd=HERE)
    with tempfile.TemporaryDirectory(dir=out.parent) as scratch:
        temp = Path(scratch)
        stage = temp / "kit"
        stage.mkdir()
        for name in GENERATOR:
            copy(ROOT / name, stage / name)
        for src in [*(ROOT / "include/stv/gsp").glob("*.hpp"), *(ROOT / "include/stv/gsp").glob("*.inc"), *(ROOT / "include/stv/snd").glob("*.hpp"),
                    ROOT / "include/stv/net/rollback.hpp", ROOT / "include/stv/net/handshake.hpp", ROOT / "include/stv/base.hpp", ROOT / "include/stv/zip.hpp",
                    ROOT / "include/stv/reference_timing.hpp"]:
            copy(src, stage / src.relative_to(ROOT))
        project_metadata(stage)
        runtime(stage,args.eos,args.config)
        host_objects(stage,temp,args.llvm,args.eos,args.dxc,args.sdl,args.shader_cache)
        toolchain(stage,args.llvm)
        copy(HERE / "player_setup.py", stage / "player_setup.py")
        sign = signer(args)
        if sign:
            # Kit tools (clang, lld, python, DLLs) run on the user's PC too; sign any
            # that arrive unsigned before the manifest hashes them.
            sign(sorted(p for p in stage.rglob("*") if p.suffix.lower() in (".exe", ".dll")))
        files = sorted(p for p in stage.rglob("*") if p.is_file())
        manifest = {p.relative_to(stage).as_posix():sha(p) for p in files}
        write(stage / "manifest.json", json.dumps(manifest, sort_keys=True))
        with zipfile.ZipFile(temp / "kit.zip", "w", zipfile.ZIP_DEFLATED, compresslevel=3) as z:
            for p in [*files,stage / "manifest.json"]:
                z.write(p,p.relative_to(stage).as_posix())
        # One distributed file: SmashTV.exe installs, prompts for the ROM, builds and launches.
        build_cs(temp / "SmashTV.exe", ["/target:winexe", "/resource:" + str(temp / "kit.zip") + ",player.zip"])
        if sign:
            sign([temp / "SmashTV.exe"])
        else:
            print("warning: SmashTV.exe is unsigned; Smart App Control will block it (use --sign for releases)",
                  file=sys.stderr, flush=True)
        os.replace(temp / "SmashTV.exe", out)
        print(out, sha(out), flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for opt in ("output", "llvm", "dxc"):
        parser.add_argument("--" + opt, type=Path, required=True)
    parser.add_argument("--eos", type=Path, default=ROOT / "build/dependencies/eos/1.19.2.1")
    parser.add_argument("--config", type=Path, default=ROOT / "build/dependencies/eos/eos-client.ini")
    parser.add_argument("--sdl", type=Path, default=SDL_DEFAULT)
    parser.add_argument("--shader-cache", type=Path, help="Seed from a trusted local CMake shader-cache directory")
    parser.add_argument("--sign", action="store_true",
                        help="Authenticode-sign SmashTV.exe and unsigned kit binaries (see signer())")
    assemble(parser.parse_args())


