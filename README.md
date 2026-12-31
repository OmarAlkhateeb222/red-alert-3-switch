# Command & Conquer: Red Alert 3 on Nintendo Switch

**Playable on Nintendo Switch · Xbox 360 EN/ES · 720p**

[Install](#installation) · [Performance](#switch-performance) · [Build on Windows](BUILD.md) · [Known issues](#known-issues) · [Contribute](CONTRIBUTING.md) · [Credits](THIRD_PARTY.md)

I finally got Red Alert 3 running on my Switch! I used GPT-6.3 Astra with extra-high reasoning to help build and debug this fork. It cost me a lot, lol. Watching the tanks roll across the tutorial map made it worth it.

The campaign is playable on Switch, with the original Xbox 360 mission progression.

## Switch performance

**28.56 FPS** on average in handheld mode at 720p with [0.26.10](https://github.com/OmarAlkhateeb222/red-alert-3-switch/tree/5e8adfd58bb2a204fa324f43d04ee97e8f1bf12c42cc1dd3254c41046f5ef5a1).

This project builds on [Fishnoop/ra3-nx](https://github.com/Fishnoop/ra3-nx). It translates Xbox 360 PowerPC code to ARM64 ahead of time using ReXGlue and renders with deko3D. This fork adds its own renderer, settings overlay, Windows build tools and tests. Its version numbers are independent of upstream.

> [!IMPORTANT]
> **Bring your own game.** This repository contains source code only. You need the original English/Spanish Xbox 360 release and its matching plain program files. The built NRO contains translated game code and shaders, so each player builds it locally. Please keep your NRO, game data and generated files private.

## Installation

1. **Check your edition.** Use the full Xbox 360 release of *Command & Conquer: Red Alert 3* (USA/Europe, English/Spanish). The PC version, *Commander's Challenge* and other regional programs are incompatible with this build.
2. **Build on Windows.** Follow the [build guide](BUILD.md) to verify your inputs and create the SD folder. You need a PC with the listed tools. Downloading the GitHub source ZIP alone won't give you a playable app.
3. **Copy the folder.** With the game closed, copy the entire `ra3-first-boot` directory from `<work>/sd/switch/` into `/switch/` on the SD card. Allow at least 7 GB free. Avoid nesting the folder twice.
4. **Launch with full memory.** On a Switch already set up for homebrew, hold **R** while launching an installed game and keep holding through profile selection until the Homebrew Menu opens. Choose **Command & Conquer: Red Alert 3**. Album mode has insufficient memory.
5. **Try the tutorial.** Check camera movement, infantry and combat. Tutorial 2 is useful for checking water and tank tracks.

```text
SD card
└── switch/
    └── ra3-first-boot/
        ├── ra3-first-boot.nro
        └── game/
            ├── default.xex
            ├── filesystem.cfg
            ├── english.cfg
            ├── spanish.cfg
            └── Data/
                ├── movies/
                └── … remaining files from the build
```

Use the **packaged** `game/default.xex` from the local build. Replacing it with the original disc executable will fail the program check.

**Optional HOME shortcut.** If you already use Sphaira, highlight the installed NRO, press **X** and choose **Install Forwarder → Create Forwarder**. Keep the folder and filename unchanged afterward. The build guide explains how to include your own icon.

**Updating.** Back up saves and settings first. Fetch the source update and rebuild locally. If the game inventory is unchanged, replace only `ra3-first-boot.nro`. Keep the existing `game/`, settings and save directories.

## Controls and troubleshooting

| What you want to do | How |
| --- | --- |
| Open the port settings | Hold **Minus + Plus** together for half a second |
| Change a setting | **L/R** change tabs, the **D-pad** selects and adjusts, **B** closes the overlay |
| Toggle Short shaders | Press **R** twice from the first tab. Since 0.26.20 this defaults to **On**. It skips an unused alpha test on eligible draws and keeps the same resolution. An explicit **Off** is respected. |
| Compare combat performance | Open the overlay, press **R** twice from the first tab, then choose **Scene layers → No shadows**. Return to the default after testing. |
| Fix a launch failure | Use full-memory mode, check the folder layout above and confirm that the private build finished successfully. |
| Report a problem | Save relevant log excerpts from `/switch/ra3-first-boot/logs/rex/` before restarting. Follow the [reporting guide](CONTRIBUTING.md#reporting-a-bug). |

## Testing notes

I finished the first three Soviet missions and started mission 4 on Switch. These are my personal playtest results. Later missions are available as you progress through the campaign. I haven't verified every mission yet.

The tutorials are playable, the commander video appears beside the minimap, and the cages around Natasha and the War Bears are visible. The cutscene after mission 2 played in sync in my 0.26.2 test.

## Known issues

- In Vladivostok the allied MCV appeared to deploy near the center after I built on the east side. The mission has separate deployment zones and shared income. The ally can build on an open ore node. The exact MCV position still needs checking. The port leaves the deployment script and AI unchanged.
- Frame rate sometimes drops during fights.
- In an earlier build Natasha sometimes stayed in the enclosure while other allied units moved. The cage fix affects rendering only. Reports should mention whether the gate opened and which units were still inside.
- The briefing map, weapon effects and formation previews need checking on hardware. Some effects still depend on offscreen passes the renderer skips.
- The yellow outline around selected units can be missing. This is a lower-priority visual issue.

## For developers

Start with the [Windows build and input checks](BUILD.md) and [source map and tests](CONTRIBUTING.md). The [upstream changelog](CHANGELOG.md) and German build notes describe the original project.

Unofficial fan project. Command & Conquer and Red Alert are trademarks of Electronic Arts. This project is independent of EA, Microsoft and Nintendo. See [third-party sources and license notices](THIRD_PARTY.md).
