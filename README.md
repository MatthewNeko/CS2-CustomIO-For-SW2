# CS2 CustomIO For SwiftlyS2 (Thin C# Shell + Native C++23 Extension)

Fixes missing keyvalues and custom inputs from CSS/CS:GO (aligned with [Source2ZE/CS2Fixes](https://github.com/Source2ZE/CS2Fixes/blob/master/src/customio.cpp)) using a **single-folder plugin layout**:
- **Thin C# shell (`cs2-CustomIO.cs`)**: keeps `resources/gamedata/signatures.jsonc` hot-editable without recompiling, registers the `sw_iodebug` ConVar, loads the bundled native library via `Core.Extension.LoadFromPath`, and passes resolved function pointers over a tiny versioned C ABI table (`cs2_customio.api.v1`).
- **Single-file C++23 native extension (`src/extension.cpp`)**: owns the entire `ProcessMovement` and `AcceptInput` hot path with zero GC, zero managed marshaling, zero hardcoded signatures, and zero `convar.cpp` dependency. All string comparison, wildcard matching, and numeric parsing reuse native CS2 `s2sdk`/`tier0` APIs directly (`V_stricmp`, `V_strnicmp`, `Q_atoi`, `Q_atof`, `V_CompareNameWithWildcards`).

## Features
Aligned strictly with upstream [Source2ZE/CS2Fixes](https://github.com/Source2ZE/CS2Fixes/blob/master/src/customio.cpp):
- **Custom `KeyValue` / `KeyValues` keys** (strict single-space split & exact count matching, superseding the original engine call; native `Q_atoi`/`Q_atof` parsing; `V_CompareNameWithWildcards` lookup for `target`/`filtername`):
  `targetname`, `origin`, `angles`, `max_health` (`[0, INT32_MAX]`), `health` (`[0, INT32_MAX]`), `movetype` (any entity via native `CBaseEntity::SetMoveType`), `EntityTemplate`, `basevelocity`, `absvelocity`, `target`, `filtername`, `force`, `gravity` (direct native `CBaseEntity::SetGravityScale`), `timescale`, `friction`, `speed` (exact float via `m_hOriginalController`, no `0.001` floor), `runspeed` (exact float), `damage` (`[0, INT32_MAX]`), `damagetype` (`[0, INT32_MAX]`), `damageradius` (`float`), `Case01`–`Case32`
- **Custom entity inputs** (target `pThis` directly, superseding on handle):
  `AddScore` (prefix match, via `m_hOriginalController`, handles text & numeric `CVariant`), `SetMessage` (case-sensitive via `MakeGlobalSymbolCaseSensitive`), `SetModel` (any entity with `m_pCollision`, resetting player `m_clrRender` RGB while preserving alpha)
- **ConVar**:
  `sw_iodebug` (default `0`) — prints handled `KeyValue` inputs to server console.
- **Scope note**: Out-of-scope CS2Fixes subsystems (`IgniteLifetime`, `game_ui`, `point_viewcontrol`, `game_player_equip`, `TestActivator`, `MapMigrations`) are intentionally excluded.

## Requirements
- [SwiftlyS2](https://github.com/swiftly-solution/swiftlys2) v1.6.0+ (`SwCore00002` + `Core.Extension.LoadFromPath`)
- Build toolchain (if building locally instead of using CI release artifacts): .NET 10 SDK, [Xmake](https://xmake.io/) 3.x, C++23 compiler (MSVC 2022+ on Windows, GCC 14 on Linux / SteamRT3 sniper SDK)

## Installation
Extract the release archive (`cs2-CustomIO-all.zip`) into `addons/swiftlys2/plugins/`:
```text
addons/swiftlys2/plugins/cs2-CustomIO/
  cs2-CustomIO.dll
  cs2-CustomIO.deps.json
  resources/gamedata/signatures.jsonc   # Edit signatures here after CS2 updates (no rebuild required)
  native/
    cs2_customio.dll                    # Windows
    cs2_customio.so                     # Linux (no lib prefix)
```
When CS2 updates change `SetEntityName`, `SetGravityScale`, or `SetMoveType`, update `resources/gamedata/signatures.jsonc` and reload the plugin.

## Build
```bash
git clone --recursive <this-repo>
xmake f -m release -y
xmake build -y
dotnet build cs2-CustomIO.csproj -c Release -v minimal
```
Output is bundled directly into `build/cs2-CustomIO/`. GitHub Actions (`.github/workflows/build.yml`) automatically builds both Windows `.dll` and Linux SteamRT3 `.so` (with static `libstdc++` and export verification) and packages `cs2-CustomIO-all.zip`.
