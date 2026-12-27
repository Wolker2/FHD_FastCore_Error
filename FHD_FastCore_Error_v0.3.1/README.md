# FHD_FastCore_Error v0.3.1 (FHDNative Dynamic)

Native optimization, save-recovery, and diagnostics mod for **Space Rangers HD: A War Apart (2.1.2500)** powered by **FHDNative** dynamic address resolution (`198 of 198` addresses, zero hardcoded single-build RVA tables).

## Features
- **Game Speedup** (single unified toggle): fast sector lookup, fast faction star counting, fast ranger rating sorting, divide-by-zero guard, single-pass coalition/pirate star ratio, 1:1 exact turn clicks (`ConsumeTimerTickChange`), plus configurable galaxy warmup days (`60..300`).
- **Error Interception** (single unified toggle): fallback icons and pilot portraits, 11 save-load recovery guards for missing scripts/artefacts/micromodules/ships/stations, and a one-time post-load warning popup triggered only when critical disabled mods (with native DLLs or removed from disk) are detected.
- **Mod Remnants**: instant cleanup of orphaned live missiles and custom awards in the active galaxy + auto-clean on save load, plus an in-game session log viewer (`FHD_FastCore_Error.log`).
- **Modal FAST Panel** inside Game Settings: non-click-through overlay with live hover tooltips, 3 category filters (`Safe Disabled`, `Risk Disabled`, `Intercepts`), `18` lines per page, and full Russian + English localization (`TestMode=0` in `Lang.dat`).

## Native DLL Imports (`KERNEL32.dll` only, zero CRT)
`CloseHandle`, `CreateFileW`, `FindClose`, `FindFirstFileW`, `FindNextFileW`, `FlushInstructionCache`, `GetFileAttributesW`, `GetModuleHandleExW`, `GetTickCount`, `ReadFile`, `SetFilePointer`, `VirtualProtect`, `WriteFile`.

## Build
```bash
bash build.sh
```
Outputs `build/out/FHD_FastCore_Error.FHDPlugin.dll` (Windows x86 PE32, 54 exports).
