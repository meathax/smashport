# Smash T.V. Enhanced

[![Smash T.V. Enhanced video](https://img.youtube.com/vi/_vC6bwNYwsY/maxresdefault.jpg)](https://youtu.be/_vC6bwNYwsY)

> Visit [my Patreon](https://www.patreon.com/cw/Meathax) for development updates and previews of what's coming next! Your support keeps these ports coming!

[![Get it on RecompLauncher](screenshots/recomplauncher-badge.svg)](https://recomplauncher.com/)

An enhanced native PC port of the Smash T.V. arcade game: play the arcade-exact 4:3 original or a rebuilt 16:9 widescreen campaign with 300 new weapons, 39 new playable characters, online play, ray tracing and unlocked frame rates.

| | |
| --- | --- |
| ![Doomguy and Duke Nukem fighting side by side in the widescreen arena](screenshots/characters.jpg) | ![A live TOTAL CARNAGE! call-out under the player mid-fight](screenshots/callout.jpg) |
| ![Pick-your-contestant character select: the whole 40-strong cast in one portrait grid](screenshots/character-select.jpg) | ![The Compendium of all 300 weapons, items and power-ups](screenshots/compendium.jpg) |
| ![Achievements board, 106 achievements worth 1000 points](screenshots/achievements.jpg) | ![Multiplayer menu: browse or host public games, LAN and direct connections](screenshots/multiplayer.jpg) |
| ![Live TV-studio main menu on a wall of monitors](screenshots/main-menu.jpg) | ![The monitor wall turning into giant eyes behind the menu](screenshots/menu-wall.jpg) |
| ![Widescreen 16:9 arena with the spread gun](screenshots/widescreen.jpg) | ![Arena floor soaked in persistent blood and gibs](screenshots/gore.jpg) |
| ![Tank fight in a blood-covered widescreen arena](screenshots/gore-tank.jpg) | ![Global online leaderboard](screenshots/leaderboard.jpg) |

> [!IMPORTANT]
> Bring your own **Smash T.V. retail L8 arcade ROM set**. Setup builds the native player on your PC from your ROMs. No game data is included with this release — no ROMs, game art, audio or prebuilt game executable — so you must provide your own legally obtained copy.

## New characters!

39 new playable contestants, each with their own catchphrase, plus the original contestant with outfits:

**Doomguy** · **Duke Nukem** · **Rambo** · **Dutch** · **Terminator** · **Sarah Connor** · **Robocop** · **Judge Dredd** · **Ellen Ripley** · **Boba Fett** · **Han Solo** · **Chewbacca** · **Deadpool** · **Wolverine** · **Homer Simpson** · **Ned Flanders** · **Walter White** · **The Joker** · **Rick Sanchez** · **Ghostbuster** · **Mad Max** · **Snake Plissken** · **The Punisher** · **Spawn** · **Aragorn** · **Gandalf** · **Iron Man** · **Lara Croft** · **Master Chief** · **Samus Aran** · **Stormtrooper** · **Doc Brown** · **Marty McFly** · **Running Man** · **Richard Simmons** · **Donald Trump** · **Joe Biden** · **The Announcer** · **The Hostess**

## Key features

- **300 new weapons, items and power-ups** - tiered drops up to Ultra, each named on pickup, from Ricochet Rounds to Meteor-Storm Nukes. Browse every one in the new **Compendium**.
- **Huge widescreen overhaul** - the 16:9 campaign is rebalanced around the new arsenal: bigger, faster waves, armoured bosses, Double Money rooms, kill chains and room bonuses, on its own leaderboard ruleset. Classic 4:3 stays arcade-exact.
- **39 new playable characters** - pick your contestant from a fighting-game style portrait grid, every character on one screen (full list above).
- **Live call-outs** - catchphrases like GODLIKE!, WICKED SICK! and TOTAL CARNAGE! pop up right under your character.
- **106 achievements** - 1000 points to earn, unlocked live mid-game.
- **Post-round slo-mo replay** - relive your biggest kill streak after each room.
- **3D TV-studio menus** - a live broadcast booth with animated monitors, game-show menus, Quick Join and Xbox/PlayStation/keyboard button prompts.
- **Online and LAN multiplayer** - browse or host public games, drop-in partners, direct IP, LAN and couch co-op.
- **Global leaderboards** - all-time, 7-day and 24-hour boards per mode, replay-verified, with in-game rank pop-ups.
- **Unlocked frame rates** - display-rate presentation, VRR/exclusive fullscreen and optional run-ahead.
- **Ray tracing and effects** - optional DXR ray tracing, per-room lighting, persistent gore and a toggle for every effect.
- **Hi-res audio** - chip-exact sound with extra channels so the announcer never cuts gunfire; optional stereo and reverb, or the original mono mix.
- **Twin-stick controls** - analog move and aim, fully remappable keyboard and controller.
- **Native code** - main and sound programs statically recompiled; no emulator, no interpreter.

## Play

Get it from **[RecompLauncher](https://recomplauncher.com)** or **[Quiver Launcher](https://quiverlauncher.com)**.

Launcher catalogs and release pages can take time to sync, so check that you have the latest version — if a new release does not appear yet, refresh the launcher or check back shortly.

Windows x64: extract the release ZIP, then use Easy Setup in RecompLauncher or run `SmashTV.exe` and pick your L8 ROM ZIP. Merged, non-merged and split sets work under any file name. Later releases rebuild in place from the ROM copy kept by your first setup.

**Portable mode:** put an empty `portable.txt` next to `SmashTV.exe` (or run `SmashTV.exe --portable`). Everything then lives in a `data` folder beside the exe. Don't use it under Program Files.

## Build from source

`.\build.ps1 -Mode MSVC -Rom "C:\path\to\your-L8.zip"` with Visual Studio C++ tools, Windows SDK, CMake, Ninja and Python. Source-only checkouts also need the pinned [graphics dependencies](tools/release/graphics-files.json), the EOS C SDK 1.19.2.1 in `build/dependencies/eos/1.19.2.1/SDK` with `build/dependencies/eos/eos-client.ini`, and SDL3 3.2.24 in `build/platform-sdk/SDL3-3.2.24` (or `SDL3_DIR`) for gamepads; without it the build uses XInput only.

## Credits and license

Smash T.V. is by Williams Electronics Games, Inc. This is an unofficial port built with AI-assisted coding, automated tests and MAME 0.289 as the behavior reference. Thanks to Aaron Giles (**ymfm**) and Sebastian Toyos (**tmnt-port**, **arcade-lan**). Online lobbies use Epic Online Services.

No game data is included with this release: no ROMs, game art, sound or prebuilt game executable are distributed. You must provide your own legally obtained Smash T.V. L8 arcade ROM set to build or play it.

The original code, art and audio belong to their rights holders; this source grants no right to redistribute them or the player built from them. Third-party components keep their own licenses: [notices](THIRD_PARTY_NOTICES.md).
