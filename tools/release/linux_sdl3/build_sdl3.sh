#!/usr/bin/env bash
# Build the SDL3 shared library bundled with the ROM-free Linux x64 setup kit.
#
# End users then need no SDL3 package at all: the kit compiles against these
# headers and the built player loads libSDL3.so.0 from its own folder. Built on
# Ubuntu 20.04 (glibc 2.31) so the library runs on that and every newer glibc
# distribution. X11, Wayland, libdecor, KMS/DRM, EGL/GL/Vulkan, ALSA,
# PulseAudio, PipeWire, D-Bus and udev are all loaded at run time with dlopen,
# so a missing desktop component only disables that backend.
#
# From the repository root (Docker Desktop or any Docker engine):
#   docker run --rm -v "$PWD:/src" -w /src ubuntu:20.04 bash tools/release/linux_sdl3/build_sdl3.sh
# Output: build/platform-sdk/linux-x64/SDL3-<version>/{include,lib,LICENSE.txt,BUILDINFO.json}
set -euo pipefail

SDL_VERSION=3.2.24
SDL_SHA256=81cc0fc17e5bf2c1754eeca9af9c47a76789ac5efdd165b3b91cbbe4b90bfb76
LIBDECOR_VERSION=0.2.2
LIBDECOR_SHA256=40a1d8be07d8b1f66e8fb98a1f4a84549ca6bf992407198a5055952be80a8525
ROOT=$(pwd)
OUT=${1:-"$ROOT/build/platform-sdk/linux-x64/SDL3-$SDL_VERSION"}
WORK=$(mktemp -d)
trap 'rm -rf -- "$WORK"' EXIT

export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq --no-install-recommends \
    ca-certificates curl xz-utils build-essential cmake ninja-build pkg-config meson python3 file \
    libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev \
    libxtst-dev libxkbcommon-dev libwayland-dev libwayland-bin wayland-protocols \
    libegl1-mesa-dev libgl1-mesa-dev libgles2-mesa-dev libdrm-dev libgbm-dev \
    libasound2-dev libpulse-dev libdbus-1-dev libudev-dev libcairo2-dev libpango1.0-dev >/dev/null

fetch() { # url sha256 destination
    curl -fsSL --retry 3 -o "$3" "$1"
    if [[ $2 != PLACEHOLDER ]]; then echo "$2  $3" | sha256sum -c -; else sha256sum "$3"; fi
}

# libdecor: Wayland client-side decorations (GNOME). Only its headers and
# soname matter; SDL loads libdecor-0.so.0 from the user's system if present.
fetch "https://gitlab.freedesktop.org/libdecor/libdecor/-/archive/$LIBDECOR_VERSION/libdecor-$LIBDECOR_VERSION.tar.gz" \
    "$LIBDECOR_SHA256" "$WORK/libdecor.tar.gz"
tar -xzf "$WORK/libdecor.tar.gz" -C "$WORK"
meson setup "$WORK/libdecor-build" "$WORK/libdecor-$LIBDECOR_VERSION" --prefix=/usr/local \
    -Ddemo=false -Dinstall_demo=false -Dgtk=disabled -Ddbus=disabled >/dev/null
ninja -C "$WORK/libdecor-build" install >/dev/null

fetch "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VERSION/SDL3-$SDL_VERSION.tar.gz" \
    "$SDL_SHA256" "$WORK/SDL3.tar.gz"
tar -xzf "$WORK/SDL3.tar.gz" -C "$WORK"
cmake -S "$WORK/SDL3-$SDL_VERSION" -B "$WORK/sdl-build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$WORK/install" -DCMAKE_INSTALL_LIBDIR=lib \
    -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF \
    -DSDL_DEPS_SHARED=ON -DSDL_X11=ON -DSDL_WAYLAND=ON -DSDL_WAYLAND_LIBDECOR=ON -DSDL_KMSDRM=ON \
    -DSDL_ALSA=ON -DSDL_PULSEAUDIO=ON -DSDL_PIPEWIRE=ON -DSDL_JACK=OFF -DSDL_SNDIO=OFF \
    -DSDL_DBUS=ON -DSDL_IBUS=OFF -DSDL_LIBUDEV=ON -DSDL_HIDAPI_LIBUSB=OFF -DSDL_RPATH=OFF \
    -DSDL_VENDOR_INFO="smashport bundled build" | tee "$WORK/configure.log" >/dev/null
ninja -C "$WORK/sdl-build" install >/dev/null
strip --strip-unneeded "$WORK/install/lib/libSDL3.so.0."*

rm -rf -- "$OUT"
mkdir -p -- "$OUT/lib"
cp -a "$WORK/install/include" "$OUT/include"
cp -a "$WORK/install/lib/cmake" "$OUT/lib/cmake"
cp -a "$WORK/install/lib/libSDL3.so"* "$OUT/lib/"
cp "$WORK/SDL3-$SDL_VERSION/LICENSE.txt" "$OUT/LICENSE.txt"

so=$(readlink -f "$OUT/lib/libSDL3.so.0")
glibc_max=$(objdump -T "$so" | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1)
needed=$(objdump -p "$so" | awk '/NEEDED/ {print $2}' | paste -sd, -)
summary=$(grep -E '^-- +SDL_[A-Z0-9_]+ +\(Wanted: ' "$WORK/configure.log" | sed -E 's/^-- +//; s/ +/ /g')
python3 - "$OUT/BUILDINFO.json" "$SDL_VERSION" "$(sha256sum "$WORK/SDL3.tar.gz" | cut -d' ' -f1)" \
    "$LIBDECOR_VERSION" "$(sha256sum "$so" | cut -d' ' -f1)" "$glibc_max" "$needed" "$summary" <<'PY'
import json, platform, sys
out, version, source_sha, decor, so_sha, glibc, needed, summary = sys.argv[1:]
info = {
    "sdl_version": version,
    "source": f"https://github.com/libsdl-org/SDL/releases/download/release-{version}/SDL3-{version}.tar.gz",
    "source_sha256": source_sha,
    "libdecor_headers_version": decor,
    "build_image": "ubuntu:20.04",
    "machine": platform.machine(),
    "library": "lib/libSDL3.so.0",
    "library_sha256": so_sha,
    "max_glibc_symbol": glibc,
    "needed": needed.split(",") if needed else [],
    "configure_summary": summary.splitlines(),
    "license": "Zlib (LICENSE.txt)",
}
open(out, "w").write(json.dumps(info, indent=2) + "\n")
PY
cat "$OUT/BUILDINFO.json"
