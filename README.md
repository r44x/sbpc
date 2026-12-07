# SBPC: Saturn Bomberman on PC

<a href="https://recomplauncher.com/game/sbpc"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

Play *Saturn Bomberman* natively on Windows and Linux. SBPC turns the game on **your own disc** into a native PC program: no emulator, no BIOS file. It comes with no game data.

> SBPC is an independent fan project. It is not affiliated with, endorsed by or sponsored by Hudson Soft, Konami or Sega. *Saturn Bomberman* is © Hudson Soft (now Konami); Sega Saturn is a trademark of Sega.

## Features

- Normal Game, Battle Game and Master Game, with sound and music
- Up to 10 players on keyboard and gamepads, with rebinding (players 9 and 10 need the game's **Wide** stage)
- An in-game menu for video, audio and controls, including experimental 16:9 widescreen
- **New: colour swaps.** On the Battle Game's character select, **L** and **R** change the colours of the character under the cursor (every character has two or three; White Bomber's last one is the Master Game's Bomberman)
- **New: Ziria and Pretty Bomber.** For the first time, you can play the two characters cut before the game's release (see [below](#ziria-and-pretty-bomber))
- **New: Mecha.** A new robot Bomberman of SBPC's own fills the last slot of the character select. Switch on **Extra characters** in the in-game menu (**F1 → Game**): it also unlocks Manto and Yuna, with no code to enter and nothing else to import

SBPC is still in progress, but every supported version plays from start to finish.

## Supported versions

| Version | Product | Status |
|---|---|---|
| USA (1997) | MK-81070 V1.003 | Fully playable |
| Europe (1997) | MK-81070 V1.000 | Fully playable (runs at 60 Hz by default; the original 50 Hz is an option) |
| Japan (1996) | T-14302G V1.000 | Fully playable |
| Japan demo (1996) | T-14302G V1.000 | Fully playable (the demo's own time limit applies) |
| *Flash SegaSaturn - Ochikazuki-hen* (Japan, 1996) | 610616699 V1.001 | Not a game to play: the source of [Ziria and Pretty Bomber](#ziria-and-pretty-bomber) |

Dumps can be **cue/bin**, **ISO + WAV** or **CHD**. Other versions and other games are refused with a message saying why.

## Ziria and Pretty Bomber

*Saturn Bomberman* was meant to have two more Battle Game characters, **Ziria** and **Pretty Bomber**. They were cut before release, and no edition of the game has them. Their graphics survive on a 1996 magazine demo disc, *Flash SegaSaturn - Ochikazuki-hen*, which carries an early build of the game.

If you own that disc, SBPC adds them to every version you play, as real characters with their own colours and name plates (in English on the USA and European versions):

1. Put your dump of the demo disc in the games folder, next to your *Saturn Bomberman* dump.
2. In the launcher, the demo disc has its own cartridge after your versions of the game, marked **Not imported**. Select it and press **Import**. It takes a second or two, and the demo disc isn't needed afterwards: its cartridge then reads **Imported** and stays on the shelf. (Recompiling a version while the demo disc is in the games folder imports them too.)
3. Start any version, switch on **Extra characters** in the in-game menu (**F1 → Game**) and open the Battle Game: Ziria and Pretty Bomber are on the character select with Manto, Yuna and **Mecha** (メカ), 15 characters in all.

The same switch turns them all off again; your choice is saved with your settings.

With [RecompLauncher](https://recomplauncher.com/game/sbpc), pick the demo disc on Easy Setup's optional **Add-ons** step instead: it's imported during setup and Extra characters is switched on. RecompLauncher's settings page has the same switch.

## Download

Releases are on the [Releases page](https://github.com/r44x/sbpc/releases): a zip for Windows (x64, nothing to install; the portable zip keeps everything next to `sbpc.exe`) and an AppImage for Linux (x86-64; make it executable and run it). [RecompLauncher](https://recomplauncher.com/game/sbpc) installs, sets up and updates SBPC for you: pick your disc and press Play.

Ziria and Pretty Bomber come with SBPC 0.3.0.

## Play

1. Start SBPC. The launcher shows a cartridge for each version it finds in its games folder and subfolders (and one for the demo disc, if you have it). The first look through a folder of discs takes a few seconds, with a progress bar; after that it's almost instant. If it finds no disc, **Open games folder** opens the folder to put your disc in.
2. Select your version with Left / Right and press **Recompile**. The first time, SBPC prepares the game from your disc (a few seconds, and about 530 MB of space). After that the button reads **Play**, and your original dump isn't needed any more.
3. Press **F1** (or **L3+R3** on a pad) at any time for the in-game menu: video, audio, controls, the extra characters, restarting and quitting. Changes take effect when you press **Apply**.

| Saturn | Keyboard | Gamepad |
|---|---|---|
| D-pad | W / A / S / D | D-pad or left stick |
| A / B / C | H / J / K | A (cross) / B (circle) / RB (R1) |
| X / Y / Z | Y / U / I | X (square) / Y (triangle) / RT (R2) |
| L / R | 6 / 8 | LB (L1) / LT (L2) |
| Start | Enter | Start |

The keyboard and the first gamepad are player 1; each extra gamepad joins as the next player, up to 10. Each player's device and buttons are set under **F1 → Controls**, and remembered.

Your settings, saves (the Normal Game saves your progress on its Game Over screen) and prepared games are kept in `%APPDATA%\SBPC` on Windows and `~/.local/share/sbpc` on Linux (next to the program with the portable zip).

## For developers

Building, the command line and the code layout are in [program/docs/DEVELOPMENT.md](program/docs/DEVELOPMENT.md). How SBPC works, what the discs showed, known gaps and next steps are in [program/docs/DESIGN.md](program/docs/DESIGN.md).

## Licence

SBPC is MIT-licensed. It uses [SDL3](https://libsdl.org) (zlib) and [TinyCC](https://github.com/TinyCC/tinycc) (LGPL), the fonts Inter Tight, Space Grotesk and JetBrains Mono (SIL Open Font License 1.1), and Kenney's Input Prompts (CC0). Details are in [DEVELOPMENT.md](program/docs/DEVELOPMENT.md#licences).

SBPC is an independent fan project. It is not affiliated with, endorsed by or sponsored by Hudson Soft, Konami or Sega. *Saturn Bomberman* is © Hudson Soft (now Konami); Sega Saturn is a trademark of Sega.
