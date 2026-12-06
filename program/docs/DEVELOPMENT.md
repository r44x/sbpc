# Developing SBPC

How to build SBPC, run it from the command line and find your way around the code. How each part works, what the discs showed and what's next are in [DESIGN.md](DESIGN.md).

## Build

**Windows.** Install the tools once, from PowerShell:

```powershell
winget install --id Git.Git -e
winget install --id Microsoft.VisualStudio.2022.BuildTools -e --override "--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --add Microsoft.VisualStudio.Component.VC.CMake.Project --includeRecommended"
```

Then run `program\scripts\bootstrap.bat` once (it fetches SDL3 and TinyCC) and double-click **`rebuild.bat`**: it finds Visual Studio, builds, runs the tests and starts SBPC. By hand, in **Developer PowerShell for VS 2022**:

```powershell
cd program
cmake --preset windows-msvc
cmake --build --preset windows-msvc
```

**Linux.** You need `git cmake ninja-build gcc` and SDL3's usual development packages (the list is in [.github/workflows/ci.yml](../../.github/workflows/ci.yml)).

```sh
./program/scripts/bootstrap.sh        # first time only
cd program
cmake --preset linux-release
cmake --build --preset linux-release
```

The build puts `sbpc` (`sbpc.exe`) and its compiler, `sbpc-tcc`, in `builds/`. Run the tests with `ctest --preset <preset>` from `program/`; they need no game data. Before a change that can affect the game is done, run the deep test (`python program/scripts/deep_test.py`, see DESIGN.md section 12).

## Command line

```sh
sbpc --cli scan <folder>          # identify every disc in a folder
sbpc --cli identify <disc>        # details of one disc (.cue or .chd)
sbpc --cli generate <disc>        # recompile without playing
sbpc --cli prepare --game=<disc> [--extras=<demo disc>]  # the same, with progress lines (RecompLauncher's setup step)
sbpc --cli extract <x.chd> <out.cue>  # convert a CHD to cue/bin
sbpc --cli import-extras <disc>   # import Ziria and Pretty Bomber from the Flash SegaSaturn demo disc
sbpc --cli boot <disc> 600 --screenshot   # run headless for 600 frames
sbpc --cli help                   # everything else
```

On Windows, use `sbpc-cli.exe` for these, so the terminal shows the output. Debugging switches (environment variables) are listed in DESIGN.md section 12.

## Where data lives

The recompiled games, imported extra characters, settings and logs live in `recompiled/` when SBPC runs from this repository's layout. A copy of `sbpc` outside it uses `%APPDATA%\SBPC` on Windows or `~/.local/share/sbpc` on Linux instead; `--portable` keeps them in `data/` next to the program, and `--data <folder>` (or RecompLauncher's `RECOMPLAUNCHER_DATA`) puts them in that folder.

**Mecha's sprites (local development only).** Run from this layout, SBPC writes every frame of Mecha as a PNG to `recompiled/sprites/mecha/` the first time a battle loads them. Redraw one (same size, Mecha's colours) and the next battle uses it; delete it to get the drawn one back. The folder is git-ignored and must never be committed, and other installs never read or write it.

## How it works

SBPC finds the game's SH-2 code on your disc, turns it into C, and compiles that C on your PC with the bundled TinyCC. The rest of the Saturn (video, sound chip, CD drive and the BIOS functions the game calls) is reimplemented in C. Any code it doesn't recompile runs on a built-in interpreter instead. Details are in [DESIGN.md](DESIGN.md).

## Folders

```
games/          your dumps (not committed)
builds/         sbpc, sbpc-cli, sbpc-tcc (built here, shipped as releases, not committed)
recompiled/     built games (saturn-bomberman-usa/, -europe/, -japan/, -japan-demo/), imported extra characters
                (flash-sega-saturn-ochikazuki-hen/), settings and logs (not committed)
libs/           external code: SDL3 and TinyCC (git submodules)
program/        SBPC itself: CMakeLists.txt, src/, tests/, scripts/, docs/
rebuild.bat     Windows: build, test and start
```

Inside `program/src/`:

```
core            logging, paths, settings, files, processes
disc            disc images (cue/bin, ISO+WAV, CHD), ISO 9660, version table
analysis        finding the game's code
codegen         turning SH-2 code into C
sh2             SH-2 decoder, interpreter, shared instruction semantics
runtime         running recompiled code, loading and building modules
saturn          the machine: CPUs, VDP1/VDP2, sound, CD, SMPC, saves, BIOS, extra characters
m68k            the sound CPU
launcher        launcher, game window, in-game menu, input
```

## Licences

SBPC is MIT-licensed. It uses [SDL3](https://libsdl.org) (zlib) and [TinyCC](https://github.com/TinyCC/tinycc) (LGPL). TinyCC is built as a separate program, `sbpc-tcc`, and must never be linked into SBPC. The launcher's and the in-game overlay's fonts are Inter Tight, Space Grotesk and JetBrains Mono (SIL Open Font License 1.1, `libs/fonts/`), and the button pictures are [Kenney's Input Prompts](https://kenney.nl/assets/input-prompts) (CC0, `libs/kenney/`).
