# PumpkinCheats

A cheats mod for **Pumpkin Days** (Pumpkin Online), made for [PumpkinLoader](https://github.com/surgamingoninsulin/PumpkinLoader).

It adds god mode (stamina never drops, no damage), flying, noclip and fast walking, each on a hotkey.

| | |
|---|---|
| Mod version | 0.1.0 |
| PumpkinLoader | 0.7.0 or newer |
| Pumpkin Days | 1.0.6 |

## Install

**Easy:** open `PumpkinLoader.exe` → **GET MODS** → pick **PumpkinCheats** → install.

**By hand:** download the zip from [Releases](../../releases) and unpack it into
`<game>\PumpkinOnline\Binaries\Win64\PumpkinLoader\Mods\PumpkinCheats\`
(the folder must hold `PumpkinCheats.dll`, `mod.json` and `cheats.ini`).

## Hotkeys

| Key | Cheat | Console command |
|---|---|---|
| **F6** | God mode: stamina stays full, no damage | `god` |
| **F7** | Fly (collision stays on) | `fly` |
| **F8** | Noclip: fly through walls and floors | `noclip` |
| **F9** | Fast walking on/off | `speed` or `speed 3` (set the multiplier) |
| **Space** | Go up while flying | |
| **Left Ctrl** | Go down while flying | |

## Settings: `cheats.ini`

The `[Keys]` values are Windows virtual-key codes in hex (F1–F12 = `0x70`–`0x7B`). Set a key to `0` to disable it.

| Setting | Default | What it does |
|---|---|---|
| `SpeedMultiplier` | 2.5 | How much faster you walk with speed on |
| `FlySpeed` | 1500 | Speed while flying / noclipping |

## Build from source

You need CMake 3.20+, Visual Studio 2022 (x64) and a copy of [PumpkinLoader](https://github.com/surgamingoninsulin/PumpkinLoader) for the headers.

```bat
cmake -B build -A x64
cmake --build build --config Release
```

On every push to `main` GitHub Actions builds the mod. When the `Version` in `mod.json` has no release yet, it also publishes one.

## License

GPL-3.0, see [LICENSE](LICENSE). Fan-made; not affiliated with the Pumpkin Days developers.
