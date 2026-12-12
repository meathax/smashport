# Linux and Steam Deck

The x86-64 AppImage and extracted Linux kit use the same player and save location. Both are ROM-free installers. First launch needs your retail L8 ZIP, Python 3 and a C++20 compiler. SDL3 is bundled for glibc systems. Your locally built game stays on your machine.

## AppImage

Run these commands in the folder containing the download, substituting your ZIP path.

```sh
chmod +x SmashTV-1.0.24-Linux-x64.AppImage
./SmashTV-1.0.24-Linux-x64.AppImage --rom="/path/to/smashtv.zip"
```

On later launches, open the AppImage directly. If FUSE mounting is unavailable, put `--appimage-extract-and-run` before the game options. For the tarball, extract it and use `./SmashTV` in place of the AppImage.

Both formats default to `~/.local/share/SmashTV` unless overridden by XDG or RecompLauncher. With `--portable`, an AppImage uses `SmashTV-data` beside the image and the unpacked version uses `data` beside its launcher. Keep this directory when updating.

## Steam Deck

In Desktop Mode, use the unpacked kit for the first build if SteamOS lacks a compiler. The following assumes Distrobox is available. Run from the extracted folder and keep your ZIP in a location accessible inside the container.

```sh
distrobox create --yes --name smashtv --image debian:12
distrobox enter smashtv -- sudo apt-get update
distrobox enter smashtv -- sudo apt-get install -y g++ python3
distrobox enter smashtv -- ./SmashTV --prepare --rom="/path/to/smashtv.zip" --data="$HOME/.local/share/SmashTV"
```

Add the matching AppImage or extracted launcher to Steam as a non-Steam game. Use native Linux mode and leave Proton off. Repeat preparation after changing kits. You can add `--steamdeck` to launch options if automatic detection misses the device.

First launch uses fullscreen, Widescreen, Nearest and Display Sync. Gaming Mode leaves presentation to Gamescope. For even scrolling, try a per-game 55 Hz display mode when available with no extra frame limiter. Otherwise the game uses arcade timing. Existing settings persist. In **Video → Filter**, choose **Nearest** for speed, **Balanced** to soften uneven pixel edges, or **Sharp** for a higher-resolution intermediate image.
