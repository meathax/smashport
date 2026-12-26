"""Build the D3D11 shaders embedded in both Windows player build paths."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

SOURCE = Path(__file__).resolve().parents[3] / "src/host"
COMPUTE = ("integrate", "spawn", "binParticles", "composite", "markHud",
           "markReceiver", "stepSmoke", "stampBodies", "giScene", "giCascade", "emitSpawns",
           "dilateTagsH", "dilateTagsV", "stampCorpse", "buildSurface", "denoiseDxr", "stepRipples",
           "lightPools")


PARTICLES = ("emitFine", "buildWind", "stepFine", "shadeMist", "splatFine", "resolveFine", "countFine")


def with_includes(name):
    """The text of a shader file and of everything it includes."""
    text = (SOURCE / name).read_text(encoding="utf-8")
    return text + "".join(with_includes(other) for other in re.findall(r'^#include "([^"]+)"', text, re.M))


def compile_shaders(fxc, output, particles=False):
    entries = PARTICLES if particles else COMPUTE
    namespace = "particle_shader" if particles else "resident_shader"
    header = ["#pragma once", "#include <cstddef>", "namespace " + namespace + " {"]
    stages = [(entry, "cs", "particles" if particles else "effects") for entry in entries]
    if not particles:
        stages.extend([("vs", "vs", "display"), ("ps", "ps", "display"),
                   ("bloomDownPS", "ps", "display"), ("bloomUpPS", "ps", "display"),
                   ("anamorphicPS", "ps", "display"),
                   ("overlayPS", "ps", "display"), ("showOverlayPS", "ps", "display"),
                   ("replayPS", "ps", "display"),
                   ("menuScenePS", "ps", "menu"), ("menuBlitPS", "ps", "menu"),
                   ("menuGlowPS", "ps", "menu"), ("menuPosterPS", "ps", "menu"),
                   ("fxVS", "vs", "fx"), ("fxPS", "ps", "fx"),
                   ("fxMarkVS", "vs", "fx"), ("fxMarkPS", "ps", "fx"),
                   ("fxFullVS", "vs", "fx"), ("fxSettlePS", "ps", "fx"),
                   ("roomVS", "vs", "room"), ("roomGuidePS", "ps", "room"), ("roomWearPS", "ps", "room"),
                   ("roomSurfacePS", "ps", "room"), ("roomLightPS", "ps", "room")])
    # An entry whose sources, compiler and options are unchanged is not compiled again: the big ones take minutes.
    found = shutil.which(str(fxc))
    compiler = hashlib.sha256(Path(found).read_bytes()).hexdigest() if found else str(fxc)
    texts = {source: with_includes(f"resident_{source}.hlsl") for source in {row[2] for row in stages}}
    cache = output.parent / "shader-cache"
    cache.mkdir(exist_ok=True)
    kept = set()
    with tempfile.TemporaryDirectory() as scratch:
        scratch_dir = Path(scratch)
        def build_one(item):
            idx, (entry, stage, source) = item
            level = "/Od" if os.environ.get("STV_SHADER_DRAFT") and entry in ("composite", "ps") else "/O3"
            key = hashlib.sha256("\0".join((compiler, stage, entry, texts[source]) + ((level,) if level != "/O3" else ())).encode()).hexdigest()
            stored = cache / f"{namespace}-{entry}-{key[:24]}.cso"
            kept.add(stored.name)
            if stored.is_file():
                return entry, stored.read_bytes()
            blob = scratch_dir / f"{idx}_{entry}.cso"
            subprocess.run([fxc, "/nologo", level, "/T", stage + "_5_0",
                            "/E", entry, "/Fo", blob, SOURCE / f"resident_{source}.hlsl"],
                           check=True)
            data = blob.read_bytes()
            fresh = stored.with_suffix(".new")
            fresh.write_bytes(data)
            fresh.replace(stored)
            return entry, data
        with ThreadPoolExecutor() as pool:
            compiled = list(pool.map(build_one, enumerate(stages)))
        for entry, data in compiled:
            header.append(f"inline constexpr unsigned char {entry}[] = {{")
            for pos in range(0, len(data), 24):
                header.append(",".join(map(str, data[pos:pos+24])) + ",")
            header.append("};")
    for old in cache.glob(namespace + "-*.cso"):
        if old.name not in kept:
            old.unlink()
    header.extend(["struct Code { const void* data; std::size_t size; const char* name; };",
                   "inline constexpr Code compute[] = {"])
    header.extend(f'{{{entry}, sizeof({entry}), "{entry}"}},' for entry in entries)
    header.extend(["};", "}"])
    output.write_text("\n".join(header) + "\n", encoding="ascii")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fxc", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--particles", action="store_true")
    args = parser.parse_args()
    compile_shaders(args.fxc, args.output, args.particles)
