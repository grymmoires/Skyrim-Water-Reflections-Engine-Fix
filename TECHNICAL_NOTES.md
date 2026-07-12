# Water Reflections Engine Fix - Technical Notes

This document records the reverse-engineered assumptions behind the counted-reference repair. The current working tree is a maintenance draft derived from the field-tested 0.9.1-beta source; it is not a replacement release artifact.

## Proven 1.6.1170 invariants

- `TESWaterReflections + 0x40` stores the `BSWaterShaderMaterial*` used by `TESWaterSystem::AddWater`.
- `SkyrimSE.exe+0x5202B0` is the sole reflections constructor, has one caller inside AddWater, and contains the sole `+0x40` writer.
- Whole-binary xrefs found no material repoint branch, copy constructor, or block-copy clone path for the reflections object.
- `BSWaterShaderMaterial + 0x8` is the inherited reference count.
- `TESWaterReflections` destruction at `SkyrimSE.exe+0x527480` does not release `+0x40` in the unmodified engine.
- `SkyrimSE.exe+0x14EE970` is the material scalar deleting destructor. The material vtable's `+0x8` slot is not a deleting destructor and must not be used for the zero-crossing call.

These addresses and entry bytes are specific to Skyrim SE 1.6.1170. The plugin checks the runtime and verifies all three code sites before creating a hook.

## Repair lifecycle

The constructor hook calls the engine constructor first, validates the material stored at `+0x40`, and atomically adds one repair-owned reference. The destructor hook captures `+0x40` before chaining the engine destructor, then releases the repair-owned reference afterward. A 1-to-0 transition calls the verified scalar deleting destructor directly with the free flag set.

The decrement uses a bounded compare-and-swap loop. Sixteen failed contention attempts stand down and leave an extra reference; this deliberately prefers a detectable leak over underflow, double destruction, or an unbounded destructor-path spin.

## Pointer validation

Material access requires a canonical aligned pointer, a committed accessible memory range, a writable refcount field, and exact equality with the 1.6.1170 `BSWaterShaderMaterial` vtable.

The current maintenance draft still rejects a pointer whose lower 32 bits are zero. That rule came from the earlier Water Shader Smasher plausibility diagnostics rather than a proven material-allocation invariant. It remains unchanged pending allocator/RE review; the exact-vtable and memory checks already provide the primary validation.

## Open hardening decisions

- Whether to remove the inherited lower-32-bits-zero heuristic.
- Whether successful constructor-side acquisitions need explicit per-object tracking for exceptional AddRef failures.
- How to apply the constructor and destructor hooks in one queued activation step while preserving safe rollback on a partial MinHook failure.

These are defensive implementation questions. They do not reopen the proven writer set or clone/repoint closure.
