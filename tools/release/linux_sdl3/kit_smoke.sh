#!/bin/sh
# Smoke-test the ROM-free Linux kit on a clean distribution image.
#
# Run inside a container that has only a compiler and Python installed (no
# SDL3 package), with the release archive at /pkg and the user's own L8 ROM
# ZIP at /rom/smashtv.zip. Builds the private player, checks which SDL3 it
# loads, then runs a fixed number of frames headless (and under Xvfb when
# xvfb-run is available, exercising the real X11 backend).
#   kit_smoke.sh <expect: bundled|system>
set -eu
expect=${1:-bundled}
work=/tmp/stv-smoke
rm -rf "$work"
mkdir -p "$work/app"
tar -xzf /pkg/SmashTV-*-Linux-x64.tar.gz -C "$work/app"

if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists sdl3; then
    echo "system SDL3: $(pkg-config --modversion sdl3)"
else
    echo "system SDL3: none"
fi
python3 --version

if ! STV_JOBS=${STV_JOBS:-4} "$work/app/SmashTV" --prepare --rom=/rom/smashtv.zip --data="$work/data"; then
    tail -n 40 "$work/data/logs/setup.log" || true
    exit 1
fi
head -n 1 "$work/data/logs/setup.log"
exe=$(ls "$work"/data/native-player/*/SmashTV)
dir=$(dirname "$exe")
sdl=$(ldd "$exe" | grep -i 'libSDL3' || true)
echo "ldd: $sdl"
case "$expect" in
    bundled) echo "$sdl" | grep -q "$dir/libSDL3.so.0" || { echo "FAIL: bundled SDL3 not used"; exit 1; } ;;
    system) [ ! -e "$dir/libSDL3.so.0" ] && [ -n "$sdl" ] || { echo "FAIL: system SDL3 not used"; exit 1; } ;;
esac

out=$(SDL_VIDEO_DRIVER=dummy SDL_AUDIO_DRIVER=dummy "$work/app/SmashTV" --play --data="$work/data" --frames=600 2>&1)
echo "$out" | tail -n 3
echo "$out" | grep -q 'Native SDL frames: 600' || { echo "FAIL: dummy run"; exit 1; }

if command -v xvfb-run >/dev/null 2>&1; then
    out=$(SDL_VIDEO_DRIVER=x11 SDL_AUDIO_DRIVER=dummy xvfb-run -a "$work/app/SmashTV" --play --data="$work/data" --frames=300 2>&1)
    echo "$out" | tail -n 2
    echo "$out" | grep -q 'Native SDL frames: 300' || { echo "FAIL: X11 run"; exit 1; }
    echo "X11 backend: PASS"
fi
echo "SMOKE PASS ($expect SDL3)"
