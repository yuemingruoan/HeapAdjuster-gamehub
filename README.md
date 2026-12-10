# GTA V Heap Adjuster (GameHub Native)

- **Package ID:** `com.gamehub.gtav.heap_adjuster`
- **Version:** `1.0.0`
- **Target Game:** Grand Theft Auto V Legacy (`steam:271590`, Windows x64)
- **License:** Apache-2.0 (see `LICENSE`; inspired by CitizenFX Collective's `gtav-heap-adjuster` and Dilapidated's `gtav-HeapAdjuster-ini`)

## Overview

Increases the hardcoded RAGE allocator-0 game heap limit inside `GTA5.exe` so heavily modded installations avoid `ERR_MEM_EMBEDDEDALLOC_ALLOC` crashes.

## Architecture

- **Binary:** `HeapAdjuster.ghmod.dll` (x64, static CRT `/MT`, zero `ScriptHookV.dll` and zero external CRT DLL imports).
- **Exports:** Strictly `gh_mod_init` and `gh_mod_shutdown` (GameHub Native Mod ABI v1, `gh_mod_api.h`).
- **Standard Manifest Interfaces:**
  - `gamehub.plugin`: registers `HeapAdjuster.ghmod.dll` (`kind: "native"`)
  - `gamehub.config`: writes `heap_adjuster.heap_size_mb` into `gamehub_config.json` from the user's `heap_size_mb` option (`650`, `750`, `1000`, `1500`, `2000`; default `750` MiB)
- **Safe Pattern Scanning:**
  - Scans executable PE sections of `GTA5.exe` with `VirtualQuery` readability checks and value sanity checks (`[128 MiB, 3072 MiB]` exact MiB multiple).
  - Supports GTA V Legacy b1180 through b2802–b3889 (`83 C8 01 48 8D 0D ?? ?? ?? ?? 41 B1 01 45 33 C0 BA ?? ?? ?? ??`, immediate at `+17`) plus alternative register-order fallback (`BA ?? ?? ?? ?? 45 31 C0 41 B1 01 E8 ?? ?? ?? ?? 48 8D 0D`, immediate at `+1`).
  - Logs pattern match VA/RVA and old/new MiB values via `host->log`; never crashes if the pattern is absent or already patched.

## Build & Pack

```powershell
# Compile with MSVC x64 (/MT) or MinGW-w64 static
node ..\..\mod-sdk\Mod-SDK\bin\gh-mod.mjs validate .
node ..\..\mod-sdk\Mod-SDK\bin\gh-mod.mjs pack .
```
