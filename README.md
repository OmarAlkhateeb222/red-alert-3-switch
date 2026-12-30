# Command & Conquer: Red Alert 3 on Nintendo Switch

**Community port · 0.26.0 test build · Xbox 360 EN/ES · 720p**

[Install](#installation) · [Build on Windows](BUILD.md) · [Known issues](#known-issues) · [Contribute](CONTRIBUTING.md) · [Credits](THIRD_PARTY.md)

I finally got Red Alert 3 running on my Switch! I used GPT-6.3 Astra with extra-high reasoning to help build and debug this fork. It cost me a lot, lol. Watching the tanks roll across the tutorial map made it worth it.

**Campaign update** — I finished the first Soviet mission on my Switch and played the second, Krasna-45. The commander video appears beside the minimap. In my 0.25.0 playtest, full-screen dialogue stayed in sync.

The main gameplay stretch in that second mission averaged **24.90 FPS** at 1280×720 across 11,760 frames. Only 11 of 196 complete 60-frame intervals reached 29 FPS. Earlier play reached 25–30 FPS in lighter scenes. Performance varies by map, camera position and army size.

**What to test in 0.26.0**

- In the Krasna-45 briefing, watch the map move. It should stay inside the left panel and leave the objectives and co-commander text readable. The renderer now processes the game's UI stencil masks.
- Fire a Tesla Trooper at an enemy and use Natasha's air strike. Look for an electrical arc and a targeting line. The renderer now uses the game's translated lightning, laser and line programs. Also check formation previews when ordering units to move.
- Look for moving foam along shallow shores. This effect uses water depth and the foam texture already available to the Switch water shader.
- Replay a fight at the same camera angle and army size. The CPU can prepare the next frame while the GPU finishes the current one. Texture comparisons still check every byte. Movie and audio timing are unchanged.

These changes await a Switch playtest. The figures above describe the previous build.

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
| Compare combat performance | Open the overlay, press **R** twice from the first tab, then choose **Scene layers → No shadows**. Return to the default after testing. |
| Fix a launch failure | Use full-memory mode, check the folder layout above and confirm that the private build finished successfully. |
| Report a problem | Save relevant log excerpts from `/switch/ra3-first-boot/logs/rex/` before restarting. Follow the [reporting guide](CONTRIBUTING.md#reporting-a-bug). |

## Known issues

- Frame rate sometimes drops during fights.
- The briefing map, weapon effects and formation previews need checking on hardware. Some effects still depend on offscreen passes the renderer skips.
- Selection borders need checking across unit types and factions.
- Some text colors are wrong or difficult to read.
- Water, surf and reflections are approximations. Full campaign completion and every map remain unverified.

## For developers

Start with the [Windows build and input checks](BUILD.md) and [source map and tests](CONTRIBUTING.md). The [upstream changelog](CHANGELOG.md) and German build notes describe the original project.

Unofficial fan project. Command & Conquer and Red Alert are trademarks of Electronic Arts. This project is independent of EA, Microsoft and Nintendo. See [third-party sources and license notices](THIRD_PARTY.md).
