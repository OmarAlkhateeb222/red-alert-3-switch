# Command & Conquer: Red Alert 3 on Nintendo Switch

**Playable on Nintendo Switch · Xbox 360 EN/ES · 720p**

[Install](#installation) · [Performance](#switch-performance) · [Build on Windows](BUILD.md) · [Known issues](#known-issues) · [Contribute](CONTRIBUTING.md) · [Credits](THIRD_PARTY.md)

I finally got Red Alert 3 running on my Switch! I used GPT-6.3 Astra with extra-high reasoning to help build and debug this fork. It cost me a lot, lol. Watching the tanks roll across the tutorial map made it worth it.

The campaign is playable on Switch, with the original Xbox 360 mission progression. My [latest handheld run](#switch-performance) averaged **26.77 FPS** at 720p on 0.26.9. Combat can still drop below the 30 FPS target.

The main branch builds **0.26.10**. The renderer now keeps terrain vertices and triangle indices on the GPU for reuse while the camera moves. It also compares large texture and mesh buffers in larger blocks on ARM64. Resolution, shadow sizes and effects are unchanged. Switch performance for this build still needs testing.

In 0.26.9, repeated models gained GPU index reuse after an exact comparison with the Xbox data. The renderer also reuses identical shader code and skips redundant vertex and uniform bindings.

In 0.26.8 the renderer started reusing textures when only filtering or wrapping changed. It also recycles image memory after the GPU finishes with it, converts common Xbox texture layouts in larger blocks and copies eligible vertex data directly into the upload buffer. Resolution stays at 1280×720. Moving units and scenery each have a 1024×1024 shadow map.

On [0.26.7](https://github.com/OmarAlkhateeb222/red-alert-3-switch/tree/8205b0ebd8e96bca23d7447ef8b4f889afcf5d58a249f22b7fa672da6ca930be), moving shadows increased from 512×512 to 1024×1024 and still updated every frame with moving casters. The renderer could start a large shadow pass while the CPU prepared the main scene.

On [0.26.6](https://github.com/OmarAlkhateeb222/red-alert-3-switch/tree/206168257f60453e399aaa0b7804a760d36f7b8d1efbfb5a90ebffc8bcf3b46b), the separate moving shadow map received draws on 12,472 of 12,540 measured gameplay frames. The game now shades submerged vehicle pixels separately from beach foam. The submarine's appearance still needs visual confirmation.

On [0.26.5](https://github.com/OmarAlkhateeb222/red-alert-3-switch/tree/9556e11233462aff981159fb3c9e3eea33f52e68729b6b80bdee52c265b3212f), I could see water reflections in handheld mode. Shadows trailed moving vehicles and a small Japanese submarine turned white in the water.

On [0.26.4](https://github.com/OmarAlkhateeb222/red-alert-3-switch/tree/0974c08e78bb9c56ac0ab36e509f733619c946cd153d7d4ef0d878a8beb2d8b5), fog of war darkened the map correctly. I still couldn't see reflections, even though the renderer supplied a reflection texture for 12,352 of 12,960 water draws in the measured intervals.

On [0.26.3](https://github.com/OmarAlkhateeb222/red-alert-3-switch/tree/c672613f72cec34a3aac25a6c83d39111af39af0fa139d9062408455bca1515f) the shoreline looked right, but I couldn't see local reflections or ship wakes. Some explosions had black squares. Fog of war hid units without darkening the ground.

## Switch performance

I measured [0.26.9](https://github.com/OmarAlkhateeb222/red-alert-3-switch/tree/3b4b0871da6894a4b78c2c1aaa6412810eea2c038259a5e7c982eafed9d5286d) over 5 minutes and 34 seconds of handheld gameplay. Of the 149 intervals, 44 reached 29 FPS. Frame gaps of at least 50 ms accounted for 384 of 8,940 frames (4.30%). All 42 clock samples showed 1,326 MHz CPU, 460.8 MHz GPU and 1,600 MHz memory. The run used 1280×720 and two 1024×1024 shadow maps.

I measured [0.26.8](https://github.com/OmarAlkhateeb222/red-alert-3-switch/tree/d7723d5fb5951353ebdeaca7c0fcec7cb85e53ca0d0b983a389a05d6ea142cb6) in handheld mode at 1280×720 over 11 minutes and 28 seconds of gameplay. The first minute of the resumed battle averaged 19.23 FPS. The next mission opened at 27.92 FPS.

| Scene | Average FPS | Sample |
| --- | ---: | ---: |
| **Handheld gameplay, 0.26.9** | **26.77** | **8,940 frames** |
| Electrical attacks, 0.26.9 | 24.85 | 900 frames within the same run |
| Infantry, 0.26.9 | 26.39 | 7,080 frames within the same run |
| Handheld gameplay, 0.26.8 | 26.93 | 18,540 frames across two missions |
| Vladivostok, resumed through completion | 26.79 | 16,140 frames |
| Vladivostok, first 59 seconds after resuming | 19.23 | 1,140 frames |
| Vladivostok, electrical attacks | 24.90 | 4,500 frames |
| Vladivostok, infantry | 25.56 | 9,720 frames |
| Soviet mission 4, opening | 27.92 | 2,400 frames |
| Handheld gameplay, 0.26.7 | 24.83 | 10,080 gameplay frames |
| Infantry, same run | 23.61 | 5,040 frames |
| Electrical attacks, same run | 21.66 | 2,400 frames |
| Handheld gameplay, 0.26.6 | 24.42 | 12,540 gameplay frames |
| Infantry, same run | 23.87 | 7,500 frames |
| Electrical attacks, same run | 21.30 | 1,620 frames |
| Vladivostok, 0.26.5, second handheld run | 23.08 | 9,900 gameplay frames, clocks changed mid-run |
| Electrical attacks, same run | 22.33 | 840 frames after the change |
| Vladivostok, 0.26.5, first handheld run | 20.78 | 8,160 gameplay frames |
| Electrical attacks, first run | 17.64 | 1,680 frames |
| Vladivostok, 0.26.4 | 21.78 | 3,240 gameplay frames |
| Vladivostok with infantry, 0.26.4 | 21.60 | 3,000 frames within the same run |
| Vladivostok with electrical bolts, 0.26.4 | 17.82 | 600 frames within the same run |
| Vladivostok, 0.26.3 | 22.16 | 7,080 gameplay frames |
| Vladivostok with infantry, 0.26.3 | 21.74 | 6,300 frames within the same run |
| Vladivostok with electrical bolts, 0.26.3 | 20.81 | 2,700 frames within the same run |
| Vladivostok, 0.26.2 | 24.13 | 9,360 gameplay frames |
| Vladivostok with infantry, 0.26.2 | 22.88 | 6,060 frames within the same run |
| Vladivostok with electrical bolts, 0.26.2 | 21.66 | 1,800 frames within the same run |
| Main menu, 0.26.1 | 29.83 | 180 frames before the mission |
| Krasna-45, 0.26.1 | 24.27 | 15,000 gameplay frames |
| Krasna-45, 0.26.0 | 28.55 | 4,680 gameplay frames |
| Krasna-45, 0.25.0 | 24.90 | 11,760 gameplay frames |

In 0.26.8, 137 of 309 intervals (44.3%) reached 29 FPS. Each interval covers 60 consecutive gameplay frames. The average uses total frames divided by elapsed gameplay time, excluding menus, loading and movies. Of the 18,540 frame gaps, 1,220 took at least 50 ms (6.58%). All 87 handheld samples showed 1,326 MHz CPU, 460.8 MHz GPU and 1,600 MHz memory. The run used 720p and two 1024×1024 shadow maps.

In 0.26.7, 27 of 168 gameplay intervals reached 29 FPS. The last 480 frames of combat averaged 17.69 FPS. All 49 clock samples showed 1,326 MHz CPU, 460.8 MHz GPU and 1,600 MHz memory. Combat intensity varied between runs, so the averages alone cannot tell us how much a code change helped.

The 0.26.6 run used the same clocks in all 59 samples (1,326 MHz CPU, 460.8 MHz GPU, 1,600 MHz memory). Six of 209 gameplay intervals reached 29 FPS. During electrical attacks the game averaged 202 model draws and 498 shadow draws per frame. About a third of those frames took at least 50 ms. A steady 30 FPS remains a goal.

In the second 0.26.5 run, sampled CPU and memory clocks changed from 1,020/1,331.2 MHz to 1,326/1,600 MHz. The GPU stayed at 460.8 MHz. These are observations from one console. Changing clocks is optional. Only one of 165 intervals of 60 frames reached 29 FPS. Frames that updated shadows averaged 56.06 ms and frames that reused them averaged 40.14 ms. The budget for 30 FPS is 33.33 ms.

Infantry and electrical attack samples count intervals with at least one matching draw and can overlap. The battles differed between runs, so the table can't isolate the effect of clocks or code changes.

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

## Testing notes

I finished the first three Soviet missions and started mission 4 on Switch. These are my personal playtest results. Later missions are available as you progress through the campaign. I haven't verified every mission yet.

The tutorials are playable, the commander video appears beside the minimap, and the cages around Natasha and the War Bears are visible. The cutscene after mission 2 played in sync in my 0.26.2 test.

## Known issues

- In Vladivostok the allied MCV appeared to deploy near the center after I built on the east side. The mission has separate deployment zones and shared income. The ally can build on an open ore node. The exact MCV position still needs checking. The port leaves the deployment script and AI unchanged.
- Frame rate sometimes drops during fights.
- In an earlier build Natasha sometimes stayed in the enclosure while other allied units moved. The cage fix affects rendering only. Reports should mention whether the gate opened and which units were still inside.
- The briefing map, weapon effects and formation previews need checking on hardware. Some effects still depend on offscreen passes the renderer skips.
- The yellow outline around selected units can be missing. This is a lower-priority visual issue.
- Some text colors are wrong or difficult to read.
- Water, surf and reflections are approximations. Full campaign completion and every map remain unverified.

## For developers

Start with the [Windows build and input checks](BUILD.md) and [source map and tests](CONTRIBUTING.md). The [upstream changelog](CHANGELOG.md) and German build notes describe the original project.

Unofficial fan project. Command & Conquer and Red Alert are trademarks of Electronic Arts. This project is independent of EA, Microsoft and Nintendo. See [third-party sources and license notices](THIRD_PARTY.md).
