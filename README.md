# MegaLoader

A small mod loader for Megaton Rainfall on Windows. It loads mods written in C (or anything else that makes a 32-bit DLL) and gives them the keyboard, text and pictures on the screen, VR controllers and a log.

To play a mod made with it, see [Rainfall Revamped](https://github.com/gruzzistaken/megaton-villain-sandbox). Its download already includes MegaLoader.

## Install

1. Download `MegaLoader.zip` from the [latest release](https://github.com/gruzzistaken/megaloader/releases/latest).
2. Copy `dinput8.dll` from the zip into the folder that holds `MegatonRainfall.exe`.
3. Make a folder named `Mods` next to it, and put your mods' `.dll` files in there.

To uninstall, delete `dinput8.dll` and the `Mods` folder. No game file is changed.

## Write a mod

A mod is a 32-bit DLL that exports one function:

```c
#include "megaloader.h"

__declspec(dllexport) int mod_start(const MegaApi *api)
{
    api->show_text("Hello from my mod");
    return 1;    /* 1 if the mod started, 0 if it can't run */
}
```

`megaloader.h` lists everything a mod can use:

| Function | What it does |
| --- | --- |
| `log` | Adds a line to `Mods\loader_log.txt` |
| `on_frame` | Calls your function on the game's own thread each time the game reads the keyboard |
| `key_held`, `key_pressed` | Reads a key, by its DirectInput number |
| `block_game_keys` | Hides the whole keyboard from the game, for typing |
| `hide_key` | Hides one key from the game |
| `show_text` | Shows text until you change it |
| `flash` | Whites out the screen, from 0 to 1 |
| `vr_buttons` | Reads the buttons and sticks of the VR controllers |
| `block_vr` | Hides the VR controllers' buttons and sticks from the game |
| `show_picture` | Shows a picture in a corner, in the middle, at the top or at a side of the screen, and in the headset |

`first_mod.c` is a complete example with a small menu.

## Build it

Get the x86 version of [w64devkit](https://github.com/skeeto/w64devkit), then run this from its shell:

```sh
W64DEVKIT=/path/to/w64devkit sh build.sh
```

`sh build.sh test` also runs the loader and the example mod in a stand-in game. You don't need Megaton Rainfall for that.

## Good to know

- **How it works:** the game asks Windows for `dinput8.dll`. The loader has that name, so the game loads it first, and it passes everything on to the real one.
- **Antivirus:** some antivirus programs distrust that.
- **Log:** `Mods\loader_log.txt` lists the keys and mouse buttons you press while the game is in front, to help find problems. It stays on your PC; the loader never goes online.
- **Crash at the start:** if the game closes within its first seconds, the loader skips all mods once on the next start.
- **Mods are programs:** a mod can do anything a program on your PC can do, so only use mods you trust.

---

Fan-made. Not affiliated with Pentadimensional Games. This repository contains no game files.
