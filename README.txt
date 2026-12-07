Skyrim Water Reflections Engine Fix 0.9.2-beta

This SKSE plugin is a lean counted-reference beta repair for the Skyrim SE 1.6.1170 water reflections material lifetime bug.

It hooks TESWaterReflections construction and destruction so the raw water material pointer at reflections+0x40 is treated like a counted reference:

- Reserve a fixed, allocation-free per-reflections record, then AddRef the BSWaterShaderMaterial after the constructor stores it.
- Capture reflections+0x40 before TESWaterReflections destruction.
- Chain the original destructor.
- DecRef only a matching material with a recorded repair-owned AddRef after the original destructor.
- Release through the engine's material DB release at SkyrimSE.exe+0x14F7A40, which removes the DB entry before destroying the material at refcount zero.

The repair is scoped to SkyrimSE.exe 1.6.1170. It performs byte checks before arming and will stand down on unsupported runtime versions or byte mismatches.

Beta metadata note: the exported SKSE declaration currently uses CommonLibSSE-NG's version-independent Address Library compatibility mode so unsupported runtimes can reach the plugin's internal graceful stand-down path instead of being rejected by the loader. The repair does not use Address Library relocation IDs; its raw addresses remain strictly gated to SkyrimSE.exe 1.6.1170. An exact-runtime SKSE declaration remains a finalization decision.

Scope warning: this repairs the validated TESWaterReflections water-material lifetime bug that feeds the known TESWaterSystem::AddWater crash family. It is not a general Direct3D, ENB, water-mod compatibility, or every-water-crash cure. Crashes with different stacks or headers still need separate triage unless their evidence resolves back to stale BSWaterShaderMaterial / reflections+0x40 reuse.

Water Shader Crash Fix can remain installed. If watershadercrashfix.dll is present, this plugin logs that it detected it and continues.

Files:

- SKSE/Plugins/WaterReflectionsEngineFix.dll
- SKSE/Plugins/WaterReflectionsEngineFix.ini

INI:

- EnableReflectionsMaterialRefcount: master switch for the repair.
- LogRefcountSummary: optional aggregate AddRef/DecRef summary logging.
- SummaryEveryN: event interval for aggregate summary logging.

Save in-game before quitting so the final session counters are written to the log. Healthy runs expect `recordTableFull=0`, `decRefSkippedNoRecord=0`, and `recordMaterialMismatches=0`.

This beta is not the older Water Shader Smasher diagnostics branch. It retains only aggregate refcount counters and optional summary logging; it does not install AddWater guards, render crash samplers, free-site capture hooks, cache-slot observers, binary sidecars, or PlayerCharacter update hooks.

License:

Water Reflections Engine Fix project source is released under the MIT License.
See LICENSE. Third-party components remain under their own terms, recorded in
LICENSES_AND_CREDITS.txt.
