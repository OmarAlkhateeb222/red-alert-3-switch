# Third-party code

This fork is based on [Fishnoop/ra3-nx 1.1.0](https://github.com/Fishnoop/ra3-nx/tree/6f1c72001a2a1050e44abb57d99b88df3b2b593560f9732d1043409440bc1516). The original project history and notices are preserved below. The Windows build uses the [ReXGlue Switch SDK](https://github.com/nx-mod/rexglue-sdk-nx/tree/678f3ff20ef4229b2653410da7e8328973b2f081) and its pinned submodules, including FFmpeg and Inja. The author of each dependency retains its respective rights. Consult the individual notices in the checkouts.

| Source | Used for | Licence |
|---|---|---|
| [nx-mod/xbox360-nx](https://github.com/nx-mod/xbox360-nx) | Project template, `ra3`, build scripts, `aenderungen.patch` | GPL-3.0 |
| [nx-mod/rexglue-sdk-nx](https://github.com/nx-mod/rexglue-sdk-nx) (based on Xenia) | SDK, `sdk-nvk.patch` | See `licenses/rexglue-sdk-nx.txt` |
| [StevensND/nfsmw-nx](https://github.com/StevensND/nfsmw-nx) | Vulkan parts in `sdk-nvk.patch` | GPL-3.0 |
| [barbaruiva25/fc3-nx](https://github.com/barbaruiva25/fc3-nx) | `tools/pointer_fixpoint.py` | GPL-3.0 |
| [KazekiKitten/fh1-nx](https://github.com/KazekiKitten/fh1-nx) | Tools run on the generated code (not included, see `BAUEN.txt`) | GPL-3.0 |
| [danfromtico/mesa-switch](https://github.com/danfromtico/mesa-switch) | `mesa-switch.patch` | MIT, matching Mesa |

The GPL-3.0 text is in `licenses/GPL-3.0.txt`.

## Upstream omissions and this fork

The upstream release omitted the following implementations. This fork supplies its own backend and menu in the same directories. The original implementations remain excluded. The build uses two external Python modules from [surblazer/legobatman-recomp](https://github.com/surblazer/legobatman-recomp/tree/1f08fa20099f9bbe287e184ab2821af5afa43ee8/tools/scripts) in a private tools directory. The setup command verifies their hashes. No game code generated from a player's copy, original art, game audio, movies or translated game shader binaries are distributed here.

| Missing files | Original |
|---|---|
| `ra3_nvk/src/gpu/` (except `shaders/menu.frag`), `ra3_nvk/switch/host/` (except `include/rex/ra3_*.h`) | [rashevskyv/cvhd-recomp](https://github.com/rashevskyv/cvhd-recomp), commit c15926f, `src/gpu` and `switch/host`, partly with changes from [surblazer/legobatman-recomp](https://github.com/surblazer/legobatman-recomp) |
| `tools/shader/xenos2glsl.py`, `tools/shader/vs_generic_key.py` | `tools/xenos2glsl.py` in cvhd-recomp, and legobatman-recomp |
