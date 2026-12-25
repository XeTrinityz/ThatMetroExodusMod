# That Metro Exodus Mod

An in-game mod menu for Metro Exodus Enhanced Edition on PC. It works with keyboard and mouse or a controller, and nothing changes in the game until you turn a row on.

The menu runs on [xtkit](https://github.com/XeTrinityz/xtkit), the kit my mods share.

This mod replaces Aurora. If you had Aurora, delete `plugins\Aurora.asi` and the `plugins\Aurora` folder first. The two can't run together, and Aurora's settings don't carry over.

## What it does

The menu has a page for each part of the game.

- Player: Invincibility, Enemies Hold Fire, Infinite Stamina, Infinite Battery, Heal and Damage Taken. Infinite Filter, Unbreakable Gas Mask and Repair Gas Mask. Move Speed and Jump Height. See your hidden karma, and add or remove a point.
- Weapons: Infinite Ammo, No Reload, Infinite Throwables and Infinite Pressure for the Tikhar and Helsing. No Recoil, No Turn Sway, Always Clean, Fire Rate, Damage and One-Hit Kills. Get All Attachments. The Guns tab lists every kind of gun in the level and gives you a copy of one, attachments and all.
- Items: Infinite Medkits and Infinite Spare Filters. Free Crafting, Add 100 Materials and Add 100 Chemicals. Collect All Notes and Collect All Postcards.
- Travel: Noclip with its own speed, Go to Crosshair, Go to Objective and Reveal Map. Five saved spots for each level and Go Back. The Teleport tab lists every place on your map, to search, sort and go to. The Chapters tab starts any chapter of the story from its beginning.
- World: Game Speed, Clock Speed, Set Time of Day and Nobody Gets Hurt. Light or put out every lamp, candle and fire around you. The Weather tab lists the kinds of weather the level has loaded and switches to one. The New Game Plus tab turns on eight of the game's New Game Plus options in any run. The Markers tab puts markers on screen for enemies, friends, supplies, your objective and the places on your map.
- Visuals: Field of View past the game's limit, Hide HUD, Hide Hands and Gun and Photo Mode Range. Lamp Brightness and Lens Flares. Marks Last Longer and White World.
- Settings: Layout, menu size and side, opacity, the open key and the controller options. Windowed. Turn Everything Off.

Most rows are switches, and turning one off puts the game back. Some rows are one-off actions. Rows that are on stay on through loads and game restarts. Game Speed always starts at normal. Saved spots are kept for good, five for each level.

Rows that touch the game stay locked until a save is loaded.

Starting a chapter leaves the one you're in, and the game's next autosave replaces an old one. Make a quick save first if you want to come back. Most New Game Plus options take hold when a level loads. They don't work in the two DLC stories.

Windowed starts the game in a window. The Enhanced Edition has no windowed option of its own and puts fullscreen back on at every start, so this is the only way to get it. It takes effect the next time the game starts.

## Requirements

- Metro Exodus Enhanced Edition on Steam. The original release isn't supported. The mod was made for the build with `MetroExodus.exe` at 25,697,352 bytes (PE timestamp `0x6A9046B0`). Other builds may work, and the log says what it could not find.
- [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader) x64. It comes in the zip as `winmm.dll`.

The mod changes no game files. If a game update breaks something, the rows that need it lock and say why. The rest of the menu keeps working.

## Install

1. Open the game folder. In Steam, right-click Metro Exodus Enhanced Edition, then Manage, then Browse local files.
2. Copy everything in the zip into it. You end up with `winmm.dll` next to `MetroExodus.exe`, and `plugins\ThatMetroExodusMod.asi`.
3. Start the game.

If another mod already gave you an ASI loader, keep yours and copy only the `plugins` folder.

When you update, copy the new files over the old ones. Your settings stay.

## Controls

The menu has two layouts. Keyboard and mouse gets a window you click around in. A controller gets a sheet at the side of the screen. It follows whatever you used last, and Settings can pin one.

| Action | Keyboard | Controller |
|---|---|---|
| Open or close | F1 | Both sticks pressed in |
| Use the mouse in the menu | F2 | |
| Move | Arrow keys | D-pad |
| Change a value | Left, Right | D-pad left, right |
| Select or toggle | Enter | A |
| Back | Backspace | B |
| Previous or next tab | Page Up, Page Down | LB, RB |
| Reset a row | Delete | Y |
| A row's options | Space | X |

In the keyboard and mouse layout, Delete and Space act on the row you moved to with the arrow keys. You can click a value there and type a new one.

The game keeps running while the menu is open. You can change the open key in Settings, and turn off opening with the sticks there too.

### Hotkeys

With keyboard and mouse, point at a switch, slider, choice or button, press B and then the key you want, like F3 or Shift + F3. You can also click the small keycap after its name. Backspace takes it off again. The key works with the menu open or closed, and a message says what it did. On a slider it goes between the normal value and yours.

## Settings and logs

Everything lives in `plugins\ThatMetroExodusMod` in the game folder.

- `settings.toml` holds your settings and hotkeys. Delete it to go back to defaults.
- `logs\ThatMetroExodusMod.log` is this run. `logs\ThatMetroExodusMod.prev.log` is the run before.

When the game starts, the mod asks GitHub if there's a newer version and tells you if there is. It never downloads anything. Turn it off with Check for Updates in Settings, on the About tab.

## Reporting a problem

Send `ThatMetroExodusMod.log` from the run where it went wrong. If the game crashed or you restarted it, send `ThatMetroExodusMod.prev.log` too. The top of the log shows the game build and whether every part of the game the mod needs was found.

## Known limits

- A gun can only be given if one of its kind is in the level you're in. The game never builds a gun from nothing, so the mod copies one that is there.

## Uninstall

Delete `winmm.dll`, `plugins\ThatMetroExodusMod.asi` and the `plugins\ThatMetroExodusMod` folder. Keep `winmm.dll` if another mod uses it.

## Building

You need Visual Studio 2022 or newer with the C++ desktop workload and its CMake tools. vcpkg comes with Visual Studio.

The mod builds on xtkit. Clone it into `external\xtkit`, or set `XTKIT_DIR` to a checkout you already have.

```
git clone https://github.com/XeTrinityz/xtkit.git external/xtkit
powershell -NoProfile -ExecutionPolicy Bypass -File dev/build.ps1 -Preset release
python external/xtkit/dev/pack.py
```

The zip is written to `dist`. `pack.py` needs `pefile` (`pip install pefile`).

## Credits

- [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader) by ThirteenAG, MIT
- [Dear ImGui](https://github.com/ocornut/imgui), MIT
- [MinHook](https://github.com/TsudaKageyu/minhook), BSD 2-Clause
- [toml++](https://github.com/marzer/tomlplusplus), MIT
- [JSON for Modern C++](https://github.com/nlohmann/json), MIT
- [FreeType](https://freetype.org), FreeType License
- [Manrope](https://github.com/sharanda/manrope) and [Space Grotesk](https://github.com/floriankarsten/space-grotesk), SIL Open Font License

Their licence texts ship in `plugins\ThatMetroExodusMod\licenses`.

## License

All rights reserved. Free to download and use for yourself. Re-uploading, selling, modifying or reusing any of it needs
my permission. See `LICENSE`.
