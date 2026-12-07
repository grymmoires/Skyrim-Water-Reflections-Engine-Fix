# Water Reflections Engine Fix - Technical Notes

This document records the reverse-engineered assumptions behind the counted-reference repair. The current working tree is the 0.9.2-beta hardening release derived from the field-tested 0.9.1-beta source. Its 2026-07-14 MOM smoke run completed with all failure and anomaly counters at zero and the Water Shader Crash Fix referee armed and silent; broader public-beta validation continues.

## Proven 1.6.1170 invariants

- `TESWaterReflections + 0x40` stores the `BSWaterShaderMaterial*` used by `TESWaterSystem::AddWater`.
- `SkyrimSE.exe+0x5202B0` is the sole reflections constructor, has one caller inside AddWater, and contains the sole `+0x40` writer.
- Whole-binary xrefs found no material repoint branch, copy constructor, or block-copy clone path for the reflections object.
- `BSWaterShaderMaterial + 0x8` is the inherited reference count.
- `TESWaterReflections` destruction at `SkyrimSE.exe+0x527480` does not release `+0x40` in the unmodified engine.
- `SkyrimSE.exe+0x14EE970` is the material scalar deleting destructor. The material vtable's `+0x8` slot is not a deleting destructor and must not be used for the zero-crossing call.
- Shared materials are listed in the engine material DB (singleton pointer at `SkyrimSE.exe+0x3187758`). `SkyrimSE.exe+0x14F7A40` is the DB release: under the DB lock it decrements `+0x8` and, at zero, removes the entry keyed by the material's `+0x2C` before it calls the scalar deleting destructor. The destructor chain does not touch the DB, so calling the destructor directly leaves a freed material listed, and the next lookup of that key (`SkyrimSE.exe+0x14F7790`) calls `DoIsCopy` through the freed block at `SkyrimSE.exe+0x14F79AA`.

These addresses and entry bytes are specific to Skyrim SE 1.6.1170. The plugin checks the runtime and verifies all three code sites before creating a hook.

## Repair lifecycle

The constructor hook calls the engine constructor first, validates the material stored at `+0x40`, reserves one slot in a fixed static per-object table, atomically adds one repair-owned reference, then activates the record with both the reflections and material addresses. The destructor hook captures `+0x40` and consumes that record before chaining the engine destructor. It releases a repair-owned reference afterward only when the recorded material matches the captured slot value. Missing records and mismatches skip the decrement, deliberately preferring an extra reference over a repair-caused premature free. The release goes through the verified engine DB release, so the decrement runs under the same lock as the engine's own releases, and a 1-to-0 transition removes the DB entry before the material is destroyed.

Before releasing, the plugin reads the count once. A count at or below zero is not released, preferring an extra reference over an underflow; the observed value also feeds `zeroCrossings`.

## Pointer validation

Material access requires a canonical aligned pointer, a committed accessible memory range, a writable refcount field, and exact equality with the 1.6.1170 `BSWaterShaderMaterial` vtable. The older lower-32-bits-zero plausibility heuristic is intentionally absent because it was not an engine allocation invariant and the exact-vtable check already provides the relevant type proof.

## 0.9.2 telemetry

`recordTableFull`, `decRefSkippedNoRecord`, and `recordMaterialMismatches` are expected to remain zero in healthy runs. They expose, respectively, insufficient fixed-table capacity, the old add/decrement arm-window asymmetry, and any violation of the closed writer/repoint model. None of them causes a forced release; each condition fails open.
