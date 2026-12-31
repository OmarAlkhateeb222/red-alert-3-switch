# Developing the Switch port

Use [BUILD.md](BUILD.md) for the Windows environment and supported Xbox 360 inputs. Keep generated code, test outputs and your private SD package outside version control.

## Source map

| Area | Start here |
| --- | --- |
| Windows build and staging | [build.py](build.py), [stage_game.py](tools/stage_game.py), [package_game.py](tests/package_game.py) |
| Game startup, settings and input | [ra3_app.h](ra3_nvk/src/ra3_app.h), [ra3_startup.h](ra3_nvk/switch/host/include/rex/ra3_startup.h), [ra3_menue.cpp](ra3_nvk/switch/host/ra3_menue.cpp) |
| Xbox draws, scene passes and frame timing | [deko3d_backend.cpp](ra3_nvk/src/gpu/deko3d_backend.cpp), [world_draw.h](ra3_nvk/src/gpu/world_draw.h) |
| Terrain, water and effects | [terrain_mesh.h](ra3_nvk/src/gpu/terrain_mesh.h), [shader sources](ra3_nvk/src/gpu/shaders) |
| HUD and movies | [ui_draw.h](ra3_nvk/src/gpu/ui_draw.h), [screen_draw.h](ra3_nvk/src/gpu/screen_draw.h), [movie_simd.py](tests/movie_simd.py) |
| ARM64 translation | [translate_game.py](tests/translate_game.py), [build_game_archive.py](tests/build_game_archive.py), [overrides.toml](ra3/overrides.toml) |
| SDK integration | [sdk-nvk.patch](sdk-nvk.patch), [switch_build.py](tests/switch_build.py), [check_runtime.py](tests/check_runtime.py) |

### Build sequence

1. Validate the input program pair and verify the staged directory. Build an analyzer and translate the private shader catalog from the owner's `system.big`.
2. Compile the deko3D backend, launcher and SDK runtime with temporary patched SDK files. Build the pinned FFmpeg fork and check that it includes the raw XMA decoder.
3. Run the PC code generator and apply direct-call optimizations. The ARM64 build tunes private copies of the movie and audio workers. It also caches registers in selected integer routines that make no guest calls. These steps leave the original generated files untouched.
4. Audit guest imports and dispatch entries, link the ELF, then package the NRO and verify its contents. See `<work>/first-boot.json` for the local build ID and file inventory. Keep the unstripped ELF for local debugging.

Two console services, `XeKeysConsolePrivateKeySign` and `XeKeysConsoleSignatureVerification`, return `X_STATUS_NOT_SUPPORTED`. Features that rely on those services may fail.

## Tests

From PowerShell at the repository root, use the same environment and work directory as the build.

```powershell
python tests/check_startup.py
python tests/check_host.py
python tests/test_public_build.py
python build.py test --work C:\RA3\work
```

The first three commands use synthetic fixtures. The last runs 88 checks with your built shader catalog and needs a desktop OpenGL driver, SDL2, FreeType and libpng. A passing desktop run cannot establish Switch performance.

For the additional HUD, terrain and effects tests, use the same private work directory as the build. These tests exercise the translated vertex and fragment shaders on desktop OpenGL. The small video test uses synthetic luma and chroma planes. It checks orientation, color, alpha and the pixels outside the video rectangle.

```powershell
$work = 'C:\RA3\work'
python tests/check_screen_draw.py "$work\owner\startup\switch\games\en-es" --effects "$work\owner" --terrain-gpu
python tests/renderer_coverage.py "$work\owner"
```

The coverage check follows the effect catalog to the compiled pixel programs and vertex layouts. The EN/ES build has 89 effect files, 99 vertex programs sharing 98 layouts and 126 pixel programs. A complete catalog does not guarantee that every pass renders. Add `--log PATH_TO_RA3_SCENE_LOG` to identify skipped shader pairs recorded in 0.26.0 or later. The renderer records the first example for up to 128 pairs. Some entries describe depth or offscreen passes that the Switch renderer replaces. Check the viewport, color mask and rejection reason before routing a pass to the visible scene.

To compare two private ARM64 builds, install `unicorn` and `pyelftools` into your Python environment. Run `python tests/check_movie_jobs.py OLD.elf NEW.elf C:\RA3\work\sd\switch\ra3-first-boot\game\default.xex`. This compares guest memory and registers across 768 synthetic jobs, including misaligned buffers, unusual strides, motion predictors and six-block VP6 macroblocks.

Use the same three arguments with `tests/check_leaf_jobs.py` to compare memory copies, table lookups, and floating-point edge cases. The script counts ARM64 instructions executed on its test inputs. Measure frame rate separately on hardware.

Run `python tests/check_cpu_jobs.py OLD.elf NEW.elf` with the previous executable and the new build. It compares registers, callbacks, memory, and floating-point mode on synthetic jobs. It checks the parallel copy helper's arguments against the previous build when both include the helper and simulates the copy. Run `python tests/check_block_jobs.py OLD.elf NEW.elf` for allocation lists and callback loops. The desktop host test runs the real worker with three concurrent callers. The Switch log records the first assisted CPU copy and subsequent powers of two.

With the same dependencies, run `python tests/check_equal_bytes.py NEW.elf` on an unstripped build. This checks the linked ARM64 texture and mesh comparison routine against synthetic buffers, including single-byte changes and reads next to unmapped pages.

The 0.26.1 and 0.26.2 local builds produced identical outputs on these jobs. The macroblock tests executed 1,401,264 ARM64 instructions on 0.26.1 and 1,200,240 on 0.26.2. These counts depend on the compiler and test inputs. Confirm playback on hardware by watching the full-screen dialogue after Krasna-45, especially after the first 15 seconds.

## Measuring GPU load and memory

On 0.26.19 or newer, copy `rex_stderr.log` before restarting. Run `python tests/scene_perf.py --resources PATH_TO_REX_STDERR_LOG`. Use `--segments` separately to measure gameplay FPS.

From 0.26.20, `--segments` also groups gameplay by the Short shaders setting. The renderer checks the option once per frame. An options entry at swap N applies from the next frame. A 60-frame interval spanning a change is labeled mixed and contributes to the overall result. Compare the same save, camera, units and clocks.

For normal play, 0.26.20 keeps FPS and resource counters active without pausing game threads to read their stacks. For detailed CPU diagnostics, create an empty `perfil_pilas.flag` in `/switch/ra3-first-boot/logs/rex/` before launching. This enables invasive stack sampling in `rex_perfil.log` and can affect timings. Remove the flag before benchmarking.

During gameplay the renderer samples GPU load every seven swaps. An unsupported query disables sampling for that session. The mean and peak reflect valid samples only. A missing counter is reported as unavailable.

Every 240 swaps during gameplay the log records heap usage and renderer allocations. The Switch uses shared memory. Renderer blocks are part of the heap, and active texture blocks are part of the renderer total. Do not add these figures together. The estimate excludes driver-private graphics allocations and cannot tell you the largest contiguous allocation available.

## Reporting a bug

Open an [issue](https://github.com/OmarAlkhateeb222/red-alert-3-switch/issues) with the commit, map or mission, handheld or docked mode, steps, expected behavior and what you saw. Indicate whether it happens with default settings.

- **Combat drops** · Note army size and whether disabling shadows changes the slowdown. Copy `ra3-scene.log` before restarting and run `python tests/scene_perf.py --segments PATH_TO_LOG` locally. The renderer saves groups of five 60-swap intervals for up to 600 samples. A forced exit may lose the last group. Use `rex_stderr.log` for longer sessions or earlier builds.
- **Moving shadows** · Follow a vehicle with the camera still and then pan. Since 0.26.7, both maps are 1024×1024. Check edges where moving shadows cross scenery. `moving_casters` counts draws into the moving map and `moving_frames` counts frames with at least one such draw. The `lights` counter tracks updates to the scenery map. Full shadows puts all casters on one map every frame.
- **GPU work** · Since 0.26.7, `splits` counts early submissions using a spare command buffer, `kept_images` counts texture releases deferred until a fence, and `reused_states` counts consecutive draws sharing shaders and raster state. Compare frame times on the same save, in the same view and with the same clock profile. More batches can mean less waiting if the CPU and GPU overlap.
- **Terrain** · In 0.26.10, pan across the map and back, rotate the camera and look for missing or flickering tiles. The renderer keeps up to 96 patches in 4.78 MiB of GPU memory. `grid_hits` measures CPU reuse. `grid_reuses`, `grid_uploads` and `grid_bypasses` count GPU reuse, new uploads and draws that used the temporary buffer because a slot was busy or storage was unavailable. `grid_kib` measures vertex and index copies avoided in KiB.
- **Repeated models** · With 0.26.9, use `index_hits` and `index_kib` to measure reused index lists and bytes saved in KiB. The renderer checks every byte before reuse. `index_misses` counts submitted draws decoded into new cache entries. `index_bypass` counts lookups sent through the transient buffer to avoid displacing a recent entry. Small lists, restart strips and 32-bit indices use the original path. Pan across repeated units, then check the same units in motion, reflections and shadows.
- **Draw state** · `layout_hits` counts skipped vertex layout and fetch bindings. `system_hits` counts identical system constants reused across consecutive draws. `shader_hits` and `shader_misses` track full shader lookups across both stages. Compare timings and counts over similar battles. A high hit rate by itself says little about FPS.
- **Uploads** · Starting with 0.26.8, `sampler_reuses` counts sampler changes that avoided a texture upload, `image_reuses` counts retired allocations used again, and `direct_kib` measures vertex data copied directly to the upload buffer. Compare the same stretch of combat and check for flickering textures, missing models or stale HUD images.
- **Submerged models** · Compare the same vessel at the surface and underwater. Look for white patches over the hull and verify surf still breaks on the sand. `hull_draws` counts eligible opaque model draws, including land units. It cannot identify a particular ship.
- **Texture changes** · After four consecutive matches, large compressed world textures get three fixed spot checks plus one rotating quarter per frame. A change outside those checks can take up to three extra frames to appear. Report persistent stale textures with the unit, faction and map.
- **Missing commander video** · Include the mission and dialogue cue, and whether the voice plays. Compare the `insets` and `inset_miss` counts for that segment. They count submitted and rejected small video draws. A submission alone cannot verify what was visible on the screen.
- **Full-screen dialogue** · Note when sync starts drifting and which comes first. Run `python tests/scene_perf.py --movies PATH_TO_LOG` on a 0.25.0 or newer log to measure changes in displayed images. Static shots and repeated frames can lower this count. The log cannot measure lip sync directly.
- **Selection and water** · The gameplay summary counts marked model draws, highlight tests, outline passes and sky textures supplied to water draws. Include the map, unit type and whether the outline disappears after deselection.
- **Water reflections and wakes** · Rotate near a dock, then move a ship away from shore. On 0.26.4, `mirror` and `wakes` count draws to separate 256×256 targets. `water_mirror` and `water_wakes` count sky-enabled ocean draws supplied with those transforms. `underwater` counts underwater sprite draws. Confirm the image on screen even if the counters are positive.
- **Fog of war** · Move away from an explored area. Check whether the ground darkens as units lose vision, clears when they return and leaves the HUD unchanged. `fog` counts composites with a visibility map. If it stays at zero, include the `[RA3 fog]` lines from the renderer log.
- **Explosions and combat** · Check for square edges around impacts and smoke. The electrical bolt summary includes every 60-frame interval with one or more lightning draws. Compare similar fights. Shadow refreshes can take longer than other frames, especially during combat.
- **Model reuse** · In 0.26.3 and later, `mesh_hits` counts verified vertex stream matches. `large_hits` is the subset above 32 KiB. `mesh_misses` counts streams the cache had to repack. Compare the same camera position, units and shadow settings when reporting FPS.
- **GPU uploads** · In 0.26.5, `resident_kib` counts the volume of vertex data served from persistent GPU memory, including repeated draws within a batch. It measures reuse. It cannot tell you how much faster a frame ran. The renderer reserves up to 6 MiB and falls back to the upload buffer when a slot is still in use.
- **Reflection coverage** · In 0.26.5, check `[RA3 sky]` and `[RA3 mirror]` in the private `rex_stderr.log`. Two small GPU readbacks after world frames 320 and 1,500 count lit and covered pixels during mirror refreshes. These checks can briefly affect timing. An image with lit pixels may still be projected incorrectly. Compare the shoreline and a ship as you rotate the camera.
- **Menu speed** · Run `python tests/scene_perf.py --ui PATH_TO_LOG`. Each row covers 60 swaps without world or movie frames. These can include loading screens. Compare the same menu and similar draws per frame. The two published menu samples used at least 90 draws per frame on average.
- **Missing scenery** · From 0.26.1, `props` and `cliffs` count draws using the NormalMapped and ObjectsTerrain materials. These cumulative counts include other models using the same materials. They cannot identify a particular cage. Include the mission and whether the door, walls and units were visible.
- **Weapon effects** · From 0.26.0, `bolts`, `lasers` and `lines` count submitted draws. `beam_fallback` counts submissions missing an auxiliary texture. In 0.26.1, `beam_miss` counts rejected triangle draws with a beam shader and a full-size window scissor. Earlier versions also counted offscreen passes and resolves. Include which unit fired and what appeared.
- **Briefing** · Check the map as it pans and after switching panels. Look for changes in `clip_writes` and `clip_tests` in the raw log because the gameplay summary excludes briefings. UI clipping uses a separate stencil buffer from world selection.
- **Frame timing** · `pipelined` counts frames using the second recording buffer. The renderer can fall back to serial submission if the extra 19 MiB allocation fails. Compare the same mission, camera and scene settings.
- **Text colors** · Identify the menu, faction and exact text affected. Mention whether the text remains readable.
- **Intro playback** · Let the opening movie run for 30 seconds and stay at the menu for a few seconds. The local `ra3-intro.log` records changed images and submissions for up to 90 seconds. Still images may legitimately repeat.

Logs are in `/switch/ra3-first-boot/logs/rex/`. Review excerpts for personal information. Do not post full logs, dumps, game files, build outputs, translated shaders, private artwork or saved games.

## Sending changes

Create a branch from `main`, keep the change focused and describe what you tested. Include remaining hardware limitations in the pull request. You can enable the local source check with `git config --local core.hooksPath .githooks` if you have no other hooks configured.

Before committing, review `git diff --cached --stat` and run `python tools/check_public.py --index`. Run `python tools/check_public.py` after committing. The pre-push hook checks the proposed history and a 500,000,000-byte uncompressed Git object limit. These checks supplement manual review. They cannot establish the origin of arbitrary source text.
