# Building 0.26.3 on Windows

The supported path for this fork is [build.py](build.py). Run it from the repository root in **PowerShell**. It builds a private NRO and matching data folder. Nothing is uploaded or written to your Switch.

## Before you start

You need **both** of the following from the same original English/Spanish Xbox 360 release.

- The unmodified disc image, or an extracted disc folder containing `default.xex`, `english.cfg`, `spanish.cfg`, `filesystem.cfg` and the complete `Data` directory. Preserve file names, capitalization and contents. The builder checks all 1,106 files. Keep any updates separate.
- A matching, already plain PowerPC program pair you are authorized to use. Place `default_decrypted.exe` (the mapped PE) and `default_decrypted.xex` (the matching uncompressed container) together in a separate folder. These are build inputs. Do not run the PE on Windows. The build does not decrypt retail executables or supply these files. An ISO alone is insufficient.

Check the pair with `Get-FileHash C:\RA3\plain\default_decrypted.* -Algorithm SHA256` if needed.

| Input | Expected SHA-256 |
| --- | --- |
| Mapped PE | `570011ece79372fa12c52c7c32c75cc0b078d8485247bd1ea404f0e39853e743` |
| Plain container | `fef867d5f6c0f02188aa29df563aea952983a73d27478fb12c9b728baa003462` |

Allow roughly **25 GB free on the PC**, in addition to your originals, and at least **7 GB free on the SD card**. Use short paths on an NTFS volume. The examples assume this layout.

```text
C:\RA3\src       Git checkout
C:\RA3\disc      Original extracted game, or use an ISO elsewhere
C:\RA3\plain     Two matching plain files
C:\RA3\work      Private SDK, generated code, intermediate files and SD package
```

## 1. Install tools

- [Git for Windows](https://git-scm.com/downloads/win) and 64-bit [Python](https://www.python.org/downloads/windows/) 3.11 or newer, with `git` and `python` on PATH. The development PC used Python 3.14.
- [MSYS2](https://www.msys2.org/) UCRT64 with a recent GCC supporting C++23, OpenSSL headers and libraries. The desktop tests also use SDL2, FreeType and libpng. In the **MSYS2 UCRT64** terminal install the packages below.

```sh
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-openssl mingw-w64-ucrt-x86_64-SDL2 mingw-w64-ucrt-x86_64-freetype mingw-w64-ucrt-x86_64-libpng
```

- [devkitPro](https://devkitpro.org/wiki/Getting_Started) for Windows, including the Switch toolchain, libnx, deko3D, uam, Switch tools and the Switch portlibs. Use the **devkitPro MSYS2** terminal for these packages.

```sh
pacman -S --needed switch-dev deko3d uam switch-freetype switch-harfbuzz switch-libpng switch-bzip2 switch-zlib
```

The local build used devkitA64 GCC 16.2.0, libnx 4.12.0, deko3D 0.5.0, uam 1.1.0 and switch-tools 1.13.1. Other versions have not been validated. The build compiles the SDK's FFmpeg fork for raw XMA playback.

## 2. Prepare the build folder

The commands below build the 0.26.3 water and model rendering test. To build the version tested in Vladivostok, run `git switch --detach a266c7f` inside the freshly cloned repository before setup.

In PowerShell, adjust paths as needed. Keep all original inputs and the work folder outside the Git checkout. Use a **dedicated, initially empty** work folder.

```powershell
git clone https://github.com/OmarAlkhateeb222/red-alert-3-switch.git C:\RA3\src
Set-Location C:\RA3\src
$env:DEVKITPRO = 'C:\devkitPro'
$env:UCRT64 = 'C:\msys64\ucrt64'
$work = 'C:\RA3\work'
$plain = 'C:\RA3\plain'
$game = 'C:\RA3\disc'
python build.py setup --work $work
```

Setup fetches the [pinned SDK](https://github.com/nx-mod/rexglue-sdk-nx/tree/678f3ff20ef4229b2653410da7e8328973b2f081), its required submodules and two [external shader tools](https://github.com/surblazer/legobatman-recomp/tree/1f08fa20099f9bbe287e184ab2821af5afa43ee8/tools/scripts). The Python modules are checked against pinned hashes. You can inspect them under `$work\translator`. These dependencies are separate from the game's files.

## 3. Check inputs and compile

Set `$game` to the **root folder** of the extracted game or the path of the original ISO. Close any other build in the same checkout. Run each command after the previous one succeeds.

```powershell
python build.py check --work $work --game $game --plain $plain
python build.py build --work $work --plain $plain
```

The first command stages a private copy and verifies its contents and startup layout. Supply `--game` only when staging for the first time. Later commands use the verified copy. The second command builds the shaders, runtime, audio support, code generator, game archive and launcher. The first compilation can take a while. Use `--jobs 2` for the code generator and game archive on a PC with limited RAM.

**Optional icon** · Before compiling, put your own 256×256 baseline JPEG of up to 128 KiB at `$work\ra3-icon.jpg`. Without it, the packaged launcher uses the toolchain default. Do not commit artwork.

A successful build prints the package path and writes a private manifest at `$work\first-boot.json`. The deployable directory is **`$work\sd\switch\ra3-first-boot`**. Copy only that directory as described in [Installation](README.md#installation).

## 4. Rebuild or troubleshoot

- **Source update** · Run `git pull --ff-only` and repeat the build command. Reuse the same work folder for the same supported game. When changing the SDK or shader translator, use a fresh workspace and repeat setup and staging.
- **Unexpected input hash** · Verify the edition and file sizes. A renamed retail XEX will not pass the checks. Keep the original input separate from the packaged copy.
- **Missing tools** · Confirm that `$env:DEVKITPRO` contains `devkitA64`, `libnx`, `portlibs` and `tools`. Check that `$env:UCRT64\bin\g++.exe` exists. Use Windows Python in PowerShell.
- **Interrupted build** · Rerun the failed command. If staging completed, omit `--game`. If a cached input is incomplete or belongs to another release, use a new work directory. The builder preserves existing game directories.
- **Compiler error** · Look for the first error and see the logs in `out/runtime-obj`, `$work\host` or `$work\arm64`. See [Contributing](CONTRIBUTING.md) for tests and privacy guidance.

The older Linux scripts, Mesa patches and upstream notes are retained for reference. The Windows build uses deko3D directly.
