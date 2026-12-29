# FHD_FastCore_Error v0.4.0 (FHDNative Dynamic)

Native optimization, save-recovery, and diagnostics mod for **Space Rangers HD: A War Apart (2.1.2500)** powered by **FHDNative** dynamic address resolution (`198 of 198` addresses, zero hardcoded single-build RVA tables).

## Features
- **Game Speedup**: configurable galaxy warmup days (`60..300`), fast sector polygon lookup, single-pass faction star counting & ratio, accelerated ranger rating sort, empty-average divide-by-zero guard, `O(N log N)` stable RScript `ArraySort`, 512-slot bit-exact `PlanetPosCache`, dynamic-offset `RepelOptimized`, and `TurnWindowFix` (prevents "Not Responding" during long turns).
- **Error Interception & Save Recovery**: fallback icons, cursors, awards, pilot portraits, station backgrounds & bridge panels; `TextureLockGuard` (D3D9 `LockTexture` crash prevention); full `Error.Script. Not found` protection (`FindItem`, `FindStar`, `FindPlanet`); `WeaponEffectGuard` (`TEffectGI.Load` -> `Bm.Weapon.Expl0`); missing script, artefact, micromodule, scene, and countable-item recovery.
- **Orphan Cleanup & AutoClean**: instant cleanup of orphaned missiles, custom awards, remote low-value debris, old archival news, and orphaned star/NPC script tails, plus lightweight periodic `AutoClean` every 60 turns.
- **Modal FAST Panel** inside Game Settings: `2x2` toggle grid (`Game Speedup`, `Error Interception`, `Auto-Clean`, `Warning Popup`), exact save-vs-active disabled-mod tracker (`SaveModListHook`), category tabs (`Safe Disabled`, `Risk Disabled`, `Intercepts`, `Profiler`), mouse-wheel pagination (`OverlayWheelHook`), RAM/LAA indicator, and clipboard diagnostic summary.

## Native DLL Imports (`KERNEL32.dll` only, zero CRT)
Zero CRT dependencies, freestanding Windows x86 PE32 (`ImageBase=0x10000000`), only `KERNEL32.dll` static import.

## Build
```bash
bash build.sh
```
Outputs `build/out/FHD_FastCore_Error.FHDPlugin.dll`.
