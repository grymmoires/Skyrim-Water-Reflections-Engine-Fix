# Skyrim Water Reflections Engine Fix

> **Beta for Skyrim SE 1.6.1170 only.** This plugin repairs one validated engine-owned water-reflections lifetime defect. It is not a general Direct3D, ENB, water-mod compatibility, or every-water-crash fix.

Skyrim Water Reflections Engine Fix is an SKSE plugin that gives the raw `TESWaterReflections::waterMaterial` cache slot at `+0x40` counted ownership for the lifetime of its `TESWaterReflections` object. This prevents the cached `BSWaterShaderMaterial` from being destroyed while pooled reflections objects can still reach it.

## Evidence And Documentation

- [Root-Cause Dossier](docs/Water-UAF-Root-Cause-Dossier.md): the complete investigation record, evidence classifications, crash-family boundaries, validation history, limitations, and 1.0 gates.
- [Technical Notes](TECHNICAL_NOTES.md): the repair's reverse-engineered invariants, addresses, safety behavior, and hook lifecycle.

## What It Fixes

In the unmodified 1.6.1170 engine, `TESWaterReflections+0x40` stores a raw material pointer without adding a reference, and the reflections destructor does not release that slot. The material can therefore be destroyed while a pooled reflections object still retains its address. When `TESWaterSystem::AddWater` later reuses the object, it can dereference freed or repurposed memory.

This is the validated use-after-free behind the known `TESWaterSystem::AddWater` water-material crash family. Crashes with different stacks or headers still require separate triage unless their evidence resolves back to stale `BSWaterShaderMaterial` / `TESWaterReflections+0x40` reuse.

## How the Repair Works

The plugin hooks the verified `TESWaterReflections` constructor and destructor on Skyrim SE 1.6.1170:

1. After the original constructor stores the material, the repair reserves an entry in a fixed, allocation-free object table and adds one repair-owned reference.
2. Before destruction, it captures the cached material and consumes the matching table entry exactly once.
3. It calls the original reflections destructor.
4. It releases only a material that matches the recorded repair-owned reference.
5. The release goes through the engine's verified material DB release, which removes the material's DB entry before destroying it when the count reaches zero.

Missing records, mismatches, failed atomic operations, or a full record table stand down without forcing a release. The repair deliberately prefers a detectable extra reference over an underflow, double destruction, or premature free.

See [TECHNICAL_NOTES.md](TECHNICAL_NOTES.md) for the reverse-engineered invariants, raw addresses, byte checks, pointer validation, and hook lifecycle.

## Runtime And Safety

- Supports **Skyrim SE 1.6.1170 only**.
- Verifies the runtime and the entry bytes at all three engine sites before arming.
- Stands down and lets the game continue if the runtime or bytes do not match.
- Validates material pointers, writable refcount memory, and the exact 1.6.1170 `BSWaterShaderMaterial` vtable before touching a refcount.
- Uses bounded compare-and-swap operations and fail-open release behavior.
- Installs no ESP or Papyrus scripts, writes no save-game data, and adds no AddWater guard or render-path hook.

The exported SKSE declaration currently uses CommonLibSSE-NG's version-independent Address Library compatibility mode so an unsupported runtime can reach the plugin's internal stand-down path. The repair itself uses no Address Library relocation IDs; its raw addresses remain strictly gated to 1.6.1170.

## Requirements

- Skyrim Special Edition runtime **1.6.1170**
- A compatible SKSE64 installation

## Installation

1. Download [`Skyrim.Water.Reflections.Engine.Fix.0.9.2-beta.zip`](https://github.com/grymmoires/Skyrim-Water-Reflections-Engine-Fix/releases/download/v0.9.2-beta/Skyrim.Water.Reflections.Engine.Fix.0.9.2-beta.zip) from [Releases](https://github.com/grymmoires/Skyrim-Water-Reflections-Engine-Fix/releases/tag/v0.9.2-beta).
2. Install the archive with Mod Organizer 2, Vortex, or another mod manager.
3. Enable the mod and start the game through SKSE.

Do not install GitHub's automatically generated **Source code** archives as the mod. The release archive contains:

```text
SKSE/Plugins/WaterReflectionsEngineFix.dll
SKSE/Plugins/WaterReflectionsEngineFix.ini
```

The shipped 0.9.2-beta archive has SHA-256:

```text
b8b1427dec720d8549ab3a1f85212c757e854268f6db3e8a96ba5eaa4bcab766
```

## Compatibility

[Water Shader Crash Fix](https://github.com/grymmoires/Skyrim-Water-Shader-Crash-Fix) can remain installed. The two plugins do not overlap hooks: Water Reflections Engine Fix repairs material ownership at construction and destruction, while Water Shader Crash Fix remains a claim-site safety net. When detected, compatibility is recorded in the log.

The old Water Shader Smasher builds were diagnostic and prototype tools, not dependencies. They are unnecessary for normal use and should not be installed alongside the release unless a specific investigation calls for them.

The plugin does not alter water records, shaders, textures, ENB settings, or Direct3D configuration.

## Configuration And Logging

`SKSE/Plugins/WaterReflectionsEngineFix.ini` contains:

- `EnableReflectionsMaterialRefcount`: master switch for the repair.
- `LogRefcountSummary`: enables low-rate aggregate telemetry.
- `SummaryEveryN`: interval for periodic aggregate summaries.

The runtime log is written to:

```text
Documents/My Games/Skyrim Special Edition/SKSE/WaterReflectionsEngineFix.log
```

For a useful end-of-route telemetry checkpoint, save the game before quitting. The plugin logs summaries on new game, post-load, save, and the configured event interval; it does not emit a separate process-exit summary.

Healthy beta runs expect these counters to remain zero:

- `recordTableFull`
- `decRefSkippedNoRecord`
- `recordMaterialMismatches`
- `invalidMaterials`
- `addRefFailures`
- `decRefFailures`
- `interlockedFailures`

## Validation Status

The repair design was developed through static reverse engineering, runtime instrumentation, writer-site enumeration, constructor/destructor dumps, watchpoint telemetry, and staged field gates. The hardened 0.9.2 build completed its 2026-07-14 MOM smoke run with all failure and anomaly counters at zero and Water Shader Crash Fix armed but silent.

This remains a beta while broader cross-list and longer-duration validation continue. The scope claim is intentionally narrow: it repairs the proven reflections material lifetime defect and its established AddWater use-after-free family, not every crash that happens to involve water or Direct3D.

## Building From Source

See [BUILDING.md](BUILDING.md) for the pinned toolchain expectations and build commands. The project uses CMake, Visual Studio 2022, vcpkg, CommonLibSSE-NG, MinHook, and spdlog.

The source is published for independent review. Raw addresses, object offsets, hook signatures, byte-verification sequences, and ownership assumptions should not be changed without revalidating them against the 1.6.1170 executable.

## Credits

- **Rynfri**: project leadership, root-cause investigation, design and iteration of the Water Shader Smasher / Water Shader Crash Fix instrumentation lineage, co-development and implementation of the counted-reference repair, ownership hardening, packaging, documentation, counter auditing, and field validation.
- **Aaronavich**: instruction-level reverse engineering that proved the locked AddWater writer / unlocked render-reader asymmetry, established the `TESWaterReflections+0x40` material slot, proved why a bare clear relocates the crash to `AddWater+0x685`, specified the AddRef/DecRef wire points, byte-confirmed the scalar-deleting destructor path, and closed the whole-binary writer enumeration; full-source review of 0.9.1 and the soundness analysis that shaped 0.9.2's per-object ownership hardening.
- **Talia**: independent, repeatable `AddWater+0x8B8` release-path crash evidence and diagnostic testing that helped define the rarer branch of the affected crash family.
- **Bcoop**: extensive field testing throughout the investigation and mitigation lineage, including independent render-class crash evidence and repeated Water Shader Smasher / Water Shader Crash Fix guard runs that corroborated the stale-material feeder model and helped validate the claim-site guard under real workloads.

Third-party components and their licenses are recorded in [LICENSES_AND_CREDITS.txt](LICENSES_AND_CREDITS.txt). No Bethesda assets are included.

## AI Assistance And Maintenance

AI-assisted tools, including OpenAI Codex and Anthropic Claude, were used extensively to draft and revise code, analyze evidence, review the implementation, prepare documentation, and support testing and QA. Technical claims were checked against source code, executable bytes and disassembly, runtime logs, dumps, and field tests. The source and build instructions are published so the work can be reviewed independently. Project authorship, release decisions, and maintenance responsibility remain with Rynfri.

## License

Water Reflections Engine Fix is released under the [MIT License](LICENSE).
