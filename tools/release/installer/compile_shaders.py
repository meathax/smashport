"""Build the D3D11 shaders embedded in both Windows player build paths."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
import tempfile

SOURCE = Path(__file__).resolve().parents[3] / "src/host"
COMPUTE = ("integrate", "spawn", "binParticles", "composite", "markHud",
           "markReceiver", "stepSmoke", "stampBodies", "giScene", "giCascade", "emitSpawns",
           "dilateTagsH", "dilateTagsV", "stampCorpse", "buildSurface", "denoiseDxr", "stepRipples")


PARTICLES = ("emitFine", "buildWind", "stepFine", "shadeMist", "splatFine", "resolveFine", "countFine")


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
                   ("menuGlowPS", "ps", "menu"), ("menuPosterPS", "ps", "menu")])
    with tempfile.TemporaryDirectory() as scratch:
        scratch_dir = Path(scratch)
        def build_one(item):
            idx, (entry, stage, source) = item
            blob = scratch_dir / f"{idx}_{entry}.cso"
            subprocess.run([fxc, "/nologo", "/O3", "/T", stage + "_5_0",
                            "/E", entry, "/Fo", blob, SOURCE / f"resident_{source}.hlsl"],
                           check=True)
            return entry, blob.read_bytes()
        with ThreadPoolExecutor() as pool:
            compiled = list(pool.map(build_one, enumerate(stages)))
        for entry, data in compiled:
            header.append(f"inline constexpr unsigned char {entry}[] = {{")
            for pos in range(0, len(data), 24):
                header.append(",".join(map(str, data[pos:pos+24])) + ",")
            header.append("};")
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
