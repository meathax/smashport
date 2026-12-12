"""Make a Linux x86-64 Type 2 AppImage from the ROM-free setup kit."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile

from linux_package import ROOT, package

# AppImage/type2-runtime, GitHub release 417724209, asset runtime-x86_64.
# The upstream runtime includes its license and dependency notices.
RUNTIME_SHA256 = "617aa77314d57c8b8e4fae9c3f0b35af7b30d5529cb69e98f64f92510ed98a46"
DESKTOP = """[Desktop Entry]
Type=Application
Name=Smash T.V.
Exec=SmashTV
Icon=smashtv
Categories=Game;ArcadeGame;
Terminal=false
"""
ICON = """<svg xmlns="http://www.w3.org/2000/svg" width="128" height="128" viewBox="0 0 128 128">
<rect width="128" height="128" rx="25" fill="#161933"/>
<rect x="12" y="23" width="104" height="82" rx="15" fill="#ec4466"/>
<rect x="20" y="31" width="88" height="66" rx="10" fill="#101429"/>
<path fill="#ffda57" d="M31 44h66v10H70v30H58V54H31z"/>
</svg>
"""


def build(out, version, runtime):
    out = out.resolve()
    if out.is_relative_to(ROOT):
        raise ValueError("Place local packages outside the checkout")
    header = runtime.read_bytes()
    if hashlib.sha256(header).hexdigest() != RUNTIME_SHA256:
        raise ValueError("Expected the pinned AppImage type2-runtime x86-64 asset")
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        tmp = Path(tmp)
        archive, audit = package(tmp, version)
        dest = out / archive.name.replace(".tar.gz", ".AppImage")
        report = out / (dest.name + ".audit.json")
        if dest.exists() or report.exists():
            raise FileExistsError(dest)
        app = tmp / "AppDir"
        app.mkdir()
        # Only the package builder's allowlisted regular files enter the image.
        inventory = {r["path"]: r for r in json.loads(audit.read_bytes())["files"]}
        with tarfile.open(archive, "r:gz") as src:
            for member in src:
                path = app / member.name
                item = inventory.pop(member.name)
                if not member.isfile() or not path.resolve().is_relative_to(app):
                    raise ValueError(member.name)
                data = src.extractfile(member).read()
                if hashlib.sha256(data).hexdigest() != item["sha256"]:
                    raise ValueError(member.name)
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
                path.chmod(member.mode)
        if inventory:
            raise ValueError("Incomplete kit")
        (app / "AppRun").symlink_to("SmashTV")
        (app / "smashtv.desktop").write_text(DESKTOP)
        (app / "smashtv.svg").write_text(ICON)
        (app / ".DirIcon").symlink_to("smashtv.svg")
        squash = tmp / "kit.squashfs"
        subprocess.run(["mksquashfs", str(app), str(squash), "-noappend", "-all-root",
                        "-no-xattrs", "-comp", "zstd", "-b", "131072", "-no-progress"], check=True)
        image = tmp / dest.name
        with image.open("wb") as stream, squash.open("rb") as payload:
            stream.write(header)
            shutil.copyfileobj(payload, stream)
        image.chmod(0o755)
        metadata = dict(version=version, runtime_sha256=RUNTIME_SHA256,
                        image_sha256=hashlib.sha256(image.read_bytes()).hexdigest(),
                        kit_manifest_sha256=hashlib.sha256((app / "kit/manifest.json").read_bytes()).hexdigest(),
                        scope="ROM-free setup kit, local development build")
        image.rename(dest)
        report.write_text(json.dumps(metadata, indent=2) + "\n")
        print(dest)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--version", required=True)
    parser.add_argument("--runtime", type=Path, required=True)
    args = parser.parse_args()
    build(args.out_dir, args.version, args.runtime)
