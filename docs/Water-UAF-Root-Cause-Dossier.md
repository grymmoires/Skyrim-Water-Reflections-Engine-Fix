# Root-Cause Dossier - Skyrim SE water-system use-after-free
### Consolidated root-cause findings edition, revised 2026-07-16

| Field | Value |
|---|---|
| Subject | Consolidated root-cause case for the cross-list water/AddWater/render CTD family: what is proven, and what closed the verdict |
| Game version | Skyrim SE 1.6.1170 (AE). All RVAs are for this build. |
| Investigators | **Rynfri** (MOM / WaterShaderSmasher instrumentation & field validation) · **Aaronavich** (ARR / instruction-level RE, AddWaterGuard) · testers **Talia** (MOM/AMD) and **Bcoop** (MOM/Win10) |
| Status at writing | Primary `AddWater+0x697` UAF directly observed and replicated; final material release captured in engine teardown; the WSS/WSCF claim-guard lineage logged at least 2,622 guard activations on fatal-shaped stale reads across 10 guard-exercising runs on two machines, with zero crashes in those runs; WREF 0.9.2-beta is public. The beta repair has zero observed anomaly counters on its MOM validation runs; ARR and longer-duration validation remain open before 1.0. The `+0x8B8` release-path relationship remains documented as strongly supported rather than repair-validated; its original route no longer reproduces the crash, so that retest is not treated as a 1.0 gate. |
| Last updated | 2026-07-16 (consolidated root-cause findings edition; publication-audit terminology and gate-status corrections) |
| Source documents | Root-cause and mitigation: `AddWater-0x8B8-Release-Path-Findings-for-Codex-2026-07-01.txt` (investigation record, Addenda 1–14); `WSS-064-Enforcement-Validation-Report-2026-07-02.md`; `ARR-AddWater-Mechanism-Findings-2026-06-25` (Aaronavich bundle); the 2026-06-24 MOM status report. Repair closure and validation: `MOM-to-ARR-CountedRef-2026-07-04.md`; `MOM-to-ARR-CleanDump-GreenLight-2026-07-05.md`; `ARR-to-MOM-CloneXref-2026-07-05.md`; `MOM-to-ARR-GateResults-2026-07-05.md`; `ARR-to-MOM-BetaReview-and-Gates-2026-07-12.md`; WREF 0.9.2 source commit `aa9702ffc7863f23f82ebe4a51465b4a929c7b52`; package `BUILD-MANIFEST.txt`; and the 2026-07-14 `WaterReflectionsEngineFix.log` / `watershadercrashfix.log` smoke evidence. |

> **Directly observed** - recorded in a runtime artifact, binary, dump, log, or RTTI walk.
> **Replicated** - directly observed in more than one independent run, machine, list, or investigation context.
> **Strongly supported** - multiple convergent observations support the conclusion, but one causal link remains uncaptured.
> **Inferred** - the best current explanation; the missing observation and falsifiers are stated.
>
> Historical passages retained in the appendices may use the former word "Established." In this edition, the four labels above are the controlling evidence scale.

---

## 1. Scope and terminology

This dossier concerns the SkyrimSE.exe 1.6.1170 water-reflections lifetime defect and the specific crash family that follows from it. All RVAs are for that executable build. It separates the proven AddWater claim-site UAF from the less-complete release-path and render-path relationships.

| Term | Meaning in this dossier |
|---|---|
| MOM | Mantras of Mara, the primary field-validation list. |
| ARR | Authoria - Requiem Reforged, Aaronavich's list and independent RE environment. |
| WSS | Water Shader Smasher, the historical diagnostic/instrumentation line. |
| WSCF | Water Shader Crash Fix, the public claim-site mitigation and independent detector. |
| WREF | Skyrim Water Reflections Engine Fix, the counted-reference repair. |
| corpse | A freed `BSWaterShaderMaterial` block that remains reachable through the engine cache and is later reused by another allocation. |

## 2. Executive conclusion

**SkyrimSE 1.6.1170 has an engine-owned water-reflections lifetime defect.** `TESWaterReflections::waterMaterial` at `+0x40` stores a raw `BSWaterShaderMaterial*` while scene-graph teardown can drop that material's final counted reference. The `TESWaterReflections` object can remain pooled and later be reused, so `TESWaterSystem::AddWater` dereferences the freed address without first proving that it remains a live material.

The primary claim-site mechanism is directly observed and replicated. Runtime captures recorded tracked materials crossing from refcount 1 to 0 through an engine-only teardown stack; static analysis identified the surviving raw alias; RTTI, allocator telemetry, flight-recorder data, and crash registers recorded the freed block re-tenanted before `AddWater+0x697` attempted an AddRef through it. A bare clear is not a repair because `AddWater+0x685` dereferences the same slot without a null check.

No non-instrumentation plugin frame appears in the four captured final-release stacks, and no plugin over-release is required to explain the defect. Those captures do not reconstruct every earlier reference-count operation, so they do not exhaustively exclude prior plugin influence on reference history. A future plugin-attributed free would establish an additional route; it would not remove the directly observed engine raw-alias defect.

WREF 0.9.2-beta gives the raw slot one counted reference for the lifetime of `TESWaterReflections`. Instrumented repair runs observed no corpse formation or WSCF interventions on the exercised trigger routes, with zero repair anomaly counters. The beta is public. The `+0x8B8` release-path relationship remains strongly supported rather than repair-retested on its original reproducer; the deferred render relationship remains inferred; ARR and longer-duration validation remain open before 1.0.

---

## 3. Mechanism, ownership, and crash-family classification

The two `+0x40` fields below have different owners and must not be conflated:

```text
TESWaterSystem
  -> waterObjects
       -> TESWaterObject
            +0x40: NiPointer<TESWaterReflections>       [counted]
                 -> TESWaterReflections
                      +0x40: BSWaterShaderMaterial*     [raw alias]
                             ^
                             -> counted elsewhere in the scene graph [strongly supported]

Scene-graph teardown
  -> final counted owner releases BSWaterShaderMaterial
  -> TESWaterReflections::waterMaterial is not cleared or DecRef'd
  -> pooled TESWaterReflections remains reachable
  -> AddWater later dereferences the freed material address
```

```text
WREF constructor hook:  call original ctor, AddRef(TESWaterReflections::waterMaterial), record ownership
WREF destructor hook:   consume matching record, call original dtor, DecRef(recorded material)

Result: the material remains alive for the lifetime of TESWaterReflections.
```

1. Skyrim caches a `BSWaterShaderMaterial` per active water form. On the studied route it was healthy for exactly 288 consecutive claim-site observations inside `AddWater`; this count describes sampled claim-site reaches, not every top-level `AddWater` call.
2. During the transition into a no-water interior, **the material is freed while still referenced** (on the fixed Rynfri/Morthal route the free consistently lands at claim-sample #289; other routes/saves show the same pattern with route-specific sample numbers — see §6). The engine's water context simultaneously enters the long-documented "stale systemWater" state.
3. The freed block is recycled by the allocator. Its contents from then on depend on the new tenant — observed states include NULL fields (benign), sentinel values (`0x100000000`), freelist links, arbitrary heap pointers, and in the most diagnostic case **the embedded vtable of `IMovementPlayIdleResult`** — an actor-movement class, proof positive of reuse (§5).
4. Engine execution has produced three observed symptom classes, with different levels of causal closure:

| Symptom class | Fault | Mechanism | Seen on |
|---|---|---|---|
| Claim-site AV | `AddWater+0x697`, `lock inc [rax+8]` | AddRef executed on the corpse-derived pointer whose target is unmapped or read-only | Rynfri (including the fully captured 2026-07-02 13:54 baseline crash) |
| Release-path collateral | `AddWater+0x8B8`, `mov [rbp+0x28],r12` | Best-supported mechanism: a refcount-zero destructor dispatch through a stale or corpse-derived garbage vtable; the mis-dispatched routine clobbers callee-saved RBP, and the next stack store faults | Talia (2026-06-30 and 2026-07-02, Embershard; ×2, ~6-minute repro) |
| Deferred render AV | `d3d11.dll+15E700` (and variants); also `SkyrimSE.exe+14E2736` (`mov rax,[rax+0x48]` — the `NiSourceTexture → BSGraphics::Texture` walk, same chain one step before the SRV bind) | corpse-derived pointer with a *writable* target propagates silently into a live material; the render pipeline later walks the poisoned chain into a garbage SRV bind | Rynfri + **Bcoop** (2026-06-21 to 2026-06-24; Bcoop: `d3d11+1289B1` ×1 and `+14E2736` ×2 on 2026-06-21) [mechanism inferred from captured writable-target states; see Appendix E] |

### Crash-family evidence status

| Class | Current evidence status | Boundary |
|---|---|---|
| `AddWater+0x697` claim-site AV | Directly observed and replicated | The material destruction, freed-block reuse, raw cache alias, and invalid AddRef are all captured in the evidence chain. |
| `AddWater+0x8B8` release-path collateral | Strongly supported | The repeated fault pattern is real, but the exact object in the release register and the repair-enabled reproducer retest are still missing. |
| Deferred render AV | Inferred | Writable-poison states are a plausible feeder, but no trace captures the full stale-material-to-render-fault chain. |

**Render-linkage caveat [Inferred]:** the deferred render crashes are strongly consistent with the same water-material UAF family, and the captured writable-poison states provide a plausible feeder mechanism. They are not yet proven end to end: no capture currently shows a stale AddWater material flowing into a poisoned render material/texture chain and then into the exact `d3d11` crash site.

5. **Fatality is probabilistic; the corpse is not.** Across all five fixed-route instrumented sessions through 2026-07-02 (the controlled four-run armed series analyzed in §6, plus the passive baseline session that ended in the 13:54 crash), the corpse formed in every session. Whether reads turned fatal depended on the tenant's bytes at read time (measured benign→fatal mutation at +34–41 s in three armed runs; one armed run stayed benign throughout). This retroactively explains every "lucky" control run in both teams' histories.

## 4. Secondary engine defect: render-side synchronization risk [Directly observed — static analysis]

Aaronavich's instruction-level RE (capstone over the live-decrypted binary, Address-Library-verified, independently re-verified on MOM):

- `TESWaterSystem::AddWater` (AE id 32179, RVA `0x523280`) **acquires** `waterSystem->lock@0x120` at `+0x9C/+0xA7` (BSSpinLock, AE id 13129) and holds it across the entire body — including the faulting AddRef — releasing at `+0x103B`.
- **The render water-pass takes no lock at all.** The only `[+0x120]` reference in the entire render stack is a C++ vtable dispatch, not a spinlock. Every render-side water read is unsynchronized against the locked writer.
- Consequence: a writer-side lock alone cannot synchronize an unlocked render reader, so serialize-AddWater proposals do not close the complete read/use race. This is a separate engine design defect. The lifetime repair removes the known freed-object input, but it does not prove every unlocked read/use interval is safe; a targeted complete-interval test remains open.

## 5. Direct claim-site evidence [Directly observed and replicated]

- The claim-side "impossible" pointer recovered from crash sidecars resolves, stable across ASLR, to **`SkyrimSE.exe+0x1A3E910`** — RTTI-walked (live process *and* on-disk `.rdata`, which SteamStub leaves unencrypted) to **`.?AVIMovementPlayIdleResult@@`**, an actor movement/idle interface. A movement-class vtable occupying a water sub-object's field is memory reuse by definition.
- The victim classes are named by construction, not guess: the sub-object built inside AddWater is **`TESWaterReflections`** (its own ctor at RVA `0x5202B0` writes vtable `0x186BDC8`, RTTI-confirmed); the claim-site object is **`BSWaterShaderMaterial`** (healthy vtable `0x1AC02F8`, RTTI-confirmed from disk; matches CrashLogger's register typing in Talia's crashes).
- The 2026-07-02 13:54 baseline crash was captured on **three independent channels simultaneously**: WSS telemetry watched the material die (first qword → freelist links), the flight recorder's final record caught the block re-tenanted (`+0x1A3E910` embedded), and the WER minidump's registers caught the fatal read of the tenant's vtable (`Rdx`=corpse, `Rax`=`+0x1A3E910`, write-AV at `Rax+8` in `.rdata`).
- Talia's release-path crashes are strongly consistent with the same water-system UAF family: two crashes, identical fault site, RBP clobbered with live float data both times, and identical stack residue across sessions. This is corroboration, not an end-to-end capture of the exact release-register object.

## 6. Replicated transition pattern [Replicated]

Measured across four armed runs (2026-07-02, fixed save/route; full data in the validation report):

- The corpse first appears at **claim-sample #289 in every run** — after exactly 288 healthy reads on the approach. This four-for-four timing strongly favors a fixed transition path over a scheduling-dependent race. The final-release capture identifies the recorded path as engine teardown; it does not reconstruct every earlier reference-count operation.
- It appears **~12–14 s before** WSS's stale-water flag, i.e. during the transition *into* the interior — the same window where Papyrus logs the exterior cell detach. The long-documented "stale systemWater" state and the corpse are two views of one teardown event.
- The corpse then **dangles for the entire session**, re-read continuously (~5/s while water is active) — the engine-side cache is never repaired.
- Experimental confirmation: with the type-check guard armed, **901 guard activations on fatal-shaped stale reads occurred across three runs with zero crashes**, against a passive baseline that died on its first fatal-shaped read. These are repeated accesses, not 901 independently prevented crashes.

## 7. Cross-configuration reproduction [Replicated]

| Axis | Coverage |
|---|---|
| Modlists | MOM (Wabbajack-scale, ~3,700 plugins) and ARR (Requiem-based, ~3,400 plugins) — independently investigated, same fault family |
| Machines / CPU / GPU | Rynfri (Intel Ultra 9 / RTX 5090, Win11 26200), Talia (Ryzen 5600X / RX 6800, Win11 26200), **Bcoop** (Ryzen 5800X3D / RTX 5070 Ti, Win10 19045 — identity confirmed by hardware + UTC-04 timezone match), plus an **additional unidentified machine** (i7-11700F / RTX 5070 Ti, Win11 22000, UTC-05; classic claim-site `+0x697` crash on 2026-06-21) — NVIDIA and AMD GPUs; Intel and AMD CPUs |
| Windows / d3d11 builds | Win11 26200, Win11 22000, and Win10 19045 |
| Reflection settings | Crashes and corpse formation with reflections fully ON and fully OFF (the INI stopgap only suppresses the render symptom class) |
| Splashes of Skyrim/Storms | Corpse forms and crashes occur with both disabled (Rynfri) and both enabled (Talia) — aggravator at most, excluded as required/root cause |
| Render extras | Knockout comparison excluded Natural Waterfalls, ENB Terrain Blending Fix, ENB AA, SkyReflectionFix, DLSS stack as required causes |

The common invariant across the reproduced configurations is `SkyrimSE.exe` 1.6.1170 and execution through its water-system transition and teardown machinery.

## 8. Final material-release capture and repair target [Directly observed]

**RESOLUTION (2026-07-03, MOM runtime capture — WSS 0.6.5c-r2 material-dtor free-site hook, Embershard/Run-A route).** The tracked material was first cached under `systemWater=000CC7B4` (cell `0x1CE8A`); at `EmbershardMine01` the field reads `systemWater=01001232` with `riskyWaterObject=000CC7B4` (the `000CC7B4` precondition persists at Embershard as the risky water object, not as systemWater). `WaterShaderSmasher.FreeSiteCapture.txt` caught the tracked material (`0x1A5C9E42680`) — the exact address subsequently re-read dead by AddWater, cycling through at least two bad states including the recurring `…2788` tenant — being destroyed through its real destructor (`0x14EE970` scalar-deleting → `0x14EDF60`), **refcount reaching 0 through the normal destructor path**. Findings:

**Evidence boundary:** the captured release crossed refcount 1 to 0 through the normal scalar-deleting-destructor path, and no duplicate DecRef was observed at that hook site. The capture does not reconstruct the object's complete earlier reference-count history and does not claim that an earlier plugin influence is impossible.

- **Not AddWater, not dispatch1** (`dispatch1TrackedReleaseCaptures=0`). The free comes from a separate call chain, confirming the static prediction that the dispatch sites do not free materials.
- **All 16 pre-hook caller frames are `SkyrimSE.exe`.** The only plugin code in the capture is the expected `WaterShaderSmasher.dll` hook trampoline. **Zero non-instrumentation plugin frames — Branch A, engine-owned teardown/lifetime defect.**
- The chain is a **recursive ref-counted teardown cascade** (frames `0xD1CFD0 ↔ 0xE2DF50` repeating, each `mov rax,[rcx]; call [rax+8]` = the NiObject `DeleteThis` dispatch) → a water-material-holder release (`0x14F7A40`, operating on engine globals `0x314B758`/`0x35EF070`) → the material destructor. A scene-graph / 3D teardown — the exterior cell's node tree being released, dropping the last counted reference to the cached water material.
- **Deterministic, not a one-off:** the file holds **4 captures** from **one continuing instrumented Embershard/Run-A session** — four *distinct* tracked cached materials, each destroyed through this same path, and **all four share the identical immediate caller `RVA 0x14F7BBE`**. This establishes within-session repeatability of the teardown path, not independent-run replication. The captures include materials destroyed uneventfully — the free is normal, the dangling cache is the defect. **AddWater's per-form cache holds a raw, uncounted pointer that nothing clears when this teardown frees the material.** Normal engine teardown → dangling cache → corpse. This is exactly the Branch A lifetime bug hypothesized below: teardown frees without clearing or holding the owner reference.
- **Dangling alias named — ARR static walk (2026-07-04), cross-confirmed:** the corpse is `TESWaterReflections::waterMaterial @ +0x40`, a raw, uncounted `BSWaterShaderMaterial*`. The durable chain is `TESWaterSystem+0x20` waterObjects -> `TESWaterObject::reflections @ +0x40` (counted `NiPointer`) -> `TESWaterReflections::waterMaterial @ +0x40` (raw).
- **Raw storage [Directly observed — static analysis]:** the reflections destructor `0x527480` DecRefs its counted members at `+0x28/+0x30/+0x38` but never touches `TESWaterReflections::waterMaterial @ +0x40`.
- **Counted owner [strongly supported]:** the render-tree `BSWaterShaderProperty` explains why scene-graph teardown at `0x14F7BBE` can drop the material's last count while the raw cache survives. The exact named owner remains an inference from the teardown shape and object graph.
- **Claim path:** AddWater `+0x685` reads `BSWaterShaderMaterial::staticReflection @ +0x38` through the raw material pointer; `+0x697` then AddRefs `staticReflection+8`.
- **Repair target:** give `TESWaterReflections::waterMaterial @ +0x40` counted semantics for the full reflections lifetime. A bare clear is unsafe because `+0x685` has no null check; the 2026-07-04 shadow-null run confirmed that pooled reuse reaches this dereference. AddWater's own material free at `+0xFFC` uses a stack temporary and is outside the owned cache reference.

**The capture establishes an engine-owned lifetime defect.** Repair shape: hold a counted reference on the water-form material cache for the full `TESWaterReflections` lifetime. *(Evidence: `FreeSiteCapture.txt` — 4 captures, all immediate caller `RVA 0x14F7BBE`, module base `0x7FF699FC0000`; caller RVAs `0x14F7A40 ← 0x147B630 ← 0x14C1030 ← 0x31B550 ← 0x153B5AC ← … ← recursive 0xD1CFD0/0xE2DF50`. Naming the engine globals/functions needs a `.data`+RTTI pass but does not change the verdict.)*

The separately verified render-side lock asymmetry is a residual concurrency risk discussed in §4. The lifetime repair removes this capture's freed-material input; it does not by itself prove that all unlocked render-side read/use intervals are safe.

**Repair-choice closure (2026-07-04) — bare clear rejected [Directly observed — static analysis].** Static disassembly found no null check between AddWater's `TESWaterReflections::waterMaterial` load and the `BSWaterShaderMaterial::staticReflection` dereference at `+0x685`; the claim-site guard is downstream and cannot protect it. The shadow-null diagnostic then observed AddWater re-serving the same pooled reflections and reaching `+0x685` on the dangerous branch in every sampled prediction, later reaching 6/6 across the validation artifacts. Clearing `TESWaterReflections::waterMaterial @ +0x40` would therefore relocate the failure to a null dereference. The counted-reference repair is the closed repair shape.

### Claim-to-evidence matrix

| Claim | Status | Primary evidence | Corroboration | Limitation |
|---|---|---|---|---|
| C1: a water material block is reused after destruction | Directly observed and replicated | WSS crash telemetry, flight recorder, WER registers, RTTI resolution to `IMovementPlayIdleResult` | Multiple routes and machines; allocator-state observations | Build-specific evidence for 1.6.1170. |
| C2: the captured final release executes in engine teardown | Directly observed | `WaterShaderSmasher.FreeSiteCapture.txt`, four destructor captures | Static caller analysis and repeat immediate caller `0x14F7BBE` | Does not reconstruct earlier reference-count history. |
| C3: `TESWaterReflections::waterMaterial @ +0x40` is a raw alias | Directly observed — static analysis | Clean-dump destructor and whole-binary xref work | Watchpoint observations and unsafe-null prediction | Static conclusion is specific to 1.6.1170. |
| C4: the `AddWater+0x697` claim-site UAF follows from C1-C3 | Directly observed and replicated | Baseline crash telemetry and WER minidump | Guard activations and deterministic transition behavior | Does not establish every render or release crash as identical. |
| C5: no corpse formation or WSCF intervention was observed with WREF active on the exercised routes | Directly observed | 0.6.6-r2 guard-mode telemetry and WSCF-silent 0.9.1/0.9.2 runs | The counted-reference invariant provides the causal explanation. | Limited to exercised MOM routes; ARR and longer-duration validation remain open. |

## 9. Repair design, safety invariants, and validation

WREF hooks the sole constructor writer at `0x5202B0` and the `TESWaterReflections` destructor at `0x527480`. The hook calls the original constructor first, reads `TESWaterReflections::waterMaterial @ +0x40`, validates the material, reserves an ownership-record slot, takes one interlocked AddRef, and then publishes the `(reflections, material)` record. The destructor reads the raw slot and consumes the matching record before calling the original destructor; it releases the recorded material only when the pre-destruction slot value still matches that record.

```cpp
on_reflections_ctor(reflections, args):
    result = original_ctor(reflections, args)
    material = read(reflections->waterMaterial)
    if expected_material(material):
        reservation = reserve_record()
        if reservation:
            if interlocked_add_ref(material):
                publish_record(reservation, reflections, material)
            else:
                cancel_reservation(reservation)
    return result

on_reflections_dtor(reflections):
    captured = read(reflections->waterMaterial)
    has_record, recorded = consume_record(reflections)  // CAS claims one record
    original_dtor(reflections)
    if has_record and recorded == captured:
        interlocked_dec_ref_or_scalar_delete(recorded)
```

The record table is a fixed, allocation-free array of 1,024 `(reflections, material)` pairs. It handles concurrent ctor/dtor activity with atomic reservation, publication, and consume operations. A published ownership record can be consumed only once. If an address is later reused for another constructed object, that object must publish a new ownership record before any repair DecRef is permitted. The whole-binary writer enumeration establishes that this raw slot is write-once: `0x5202B0` is the sole writer, with no clone, repoint, or memcpy construction path.

**Failure behavior is intentionally conservative but not uniform.** If the table is full, WREF does not take an unmatched reference; it counts `recordTableFull` and leaves that one object unrepaired. If an AddRef fails, it releases the reservation and publishes no record; this cleanup is directly observed in the 0.9.2 source. If a destructor finds no record or finds a material mismatch, it skips the release and increments `decRefSkippedNoRecord` or `recordMaterialMismatches`; that path prefers a detectable retained repair reference to an over-release. A 1-to-0 repair DecRef calls the byte-verified scalar-deleting destructor `0x14EE970(material, 1)` directly, never the class's `[vtbl+8]` factory slot.

| Validation population | Result | Limitation |
|---|---|---|
| 0.6.6-r2 MOM gates | Three repair gates rendered normally; bidirectional reference alarms did not fire; guard-mode telemetry stayed corpse-free. | Diagnostic/prototype lineage. |
| 0.9.1 MOM field runs | WSCF armed as independent detector logged no fatal-shaped reads on the historical Morthal route; standalone checkpoint stayed bounded. | Checkpoint, not process exit. |
| 0.9.2 MOM smoke, 2026-07-14 | Four successful AddRefs; three matched successful DecRefs; `netRepairRefs=1` at save checkpoint; all anomaly counters 0; WSCF silent. | One live repair reference remained at checkpoint; no process-exit closure summary. |

### Consolidated validation-run index

| Population | List / route | Build and state | Key observation | Artifact class |
|---|---|---|---|---|
| Four-run armed series, 2026-07-02 | MOM fixed save / Morthal transition | WSS diagnostic with claim guard | Corpse first appeared at sample 289 in all four runs; guard activations documented on fatal-shaped reads. | `WSS-064-Enforcement-Validation-Report-2026-07-02.md` |
| Free-site capture, 2026-07-03 | MOM / Embershard | WSS 0.6.5c-r2 dtor hook | Four distinct tracked materials reached the same engine teardown caller; no non-instrumentation plugin frame in the captured final stacks. | `WaterShaderSmasher.FreeSiteCapture.txt` |
| WSCF guard field population | MOM and Bcoop's MOM environment | WSS/WSCF claim guard | At least 2,622 guard activations across 10 guard-exercising runs on two machines; zero crashes in those guarded runs. | WSS/WSCF logs summarized in Appendix C and source documents |
| Repair prototype gates | MOM | counted-ref prototype (`SOS - WSS Counted Ref Repair Prototype 0.6.6-r2`) | Three gates, normal rendering, no bidirectional balance alarm, and corpse-free guard-mode telemetry. | `MOM-to-ARR-GateResults-2026-07-05.md` |
| Lean repair field runs | MOM / Morthal | WREF 0.9.1 | WSCF silent on historical corpse route; standalone checkpoint bounded. | WREF and WSCF logs |
| Public-beta smoke | MOM | WREF 0.9.2-beta | 4 AddRefs, 3 matched DecRefs, net 1 at checkpoint; anomaly counters and WSCF activations all zero. | 2026-07-14 WREF/WSCF logs |

The observed result is consistent with the repair invariant: no corpse formation or WSCF intervention was observed on the exercised repair routes. It is direct runtime evidence for those runs, not a blanket cross-list safety claim.

## 10. Scope, limitations, falsifiers, and 1.0 gates

### Scope established by current evidence

- SkyrimSE.exe 1.6.1170 only, guarded by runtime version and executable-byte checks.
- The claim-site mechanism: material destruction, raw `TESWaterReflections::waterMaterial @ +0x40` alias, freed-block reuse, and invalid `AddWater+0x697` AddRef.
- The captured engine teardown route and the repair invariant that retains the material for the owning reflections object's lifetime.

### Not yet closed

- End-to-end deferred render-path capture.
- Exact released-object/register identity for the `AddWater+0x8B8` path and repair-enabled retest on its original reproducer.
- Exhaustive reconstruction of prior reference-count history before the captured final release.
- Independent ARR repair gates and broader second-list field validation.
- Long-duration and process-exit reference-balance closure.
- Independent review of the completed 0.9.2 source beyond ARR's 0.9.1 source review and hardening-design feedback.
- Complete safety of the remaining unlocked render-side read/use interval.

### Evidence that would revise the root-cause or repair assessment

#### Would revise the primary mechanism

- Evidence that the supposedly reused block had not actually been freed.
- Evidence that `TESWaterReflections::waterMaterial` was not the pointer consumed at the captured claim site.

#### Would reduce repair confidence or coverage

- A WSCF activation with WREF armed on a confirmed trigger transition.
- Any nonzero `recordTableFull`, `decRefSkippedNoRecord`, or `recordMaterialMismatches` counter in a validation run.
- Sustained positive `netRepairRefs` drift after comparable transition cycles.
- A crash stack resolving to WREF code.
- Confirmed recurrence of the identical captured mechanism with WREF armed.

#### Would add a separate defect or trigger route

- A separately captured material free with a non-instrumentation plugin frame.
- A render crash despite verified valid material lifetime.

### Target 1.0 gates

| Gate | Required observation |
|---|---|
| Repair integrity | No record-table, missing-record, mismatch, interlocked, or WREF-stack anomalies in the defined validation runs. |
| Independent detector check | WSCF is silent with WREF armed on confirmed trigger transitions; WREF also completes a standalone compatibility run without WSCF. |
| Reference balance | Repeated transition/return cycles remain bounded at deliberate in-game quiescent checkpoints; no leak or underflow alarm. |
| Independent breadth | A second-list/ARR validation is completed or its disposition is explicitly recorded; the beta record must cover more than the original MOM environment. |
| Release-path follow-up | Retest Talia's original route if the reproducer is available, or explicitly retain `+0x8B8` as strongly supported rather than established. |
| Review disposition | Completed 0.9.2 source receives independent review, or the remaining review limitation is explicitly accepted in the 1.0 release record. |

## Appendix A - Investigation chronology and superseded hypotheses

This appendix preserves the chronology that produced the capture. Its pre-capture interpretations are retained for provenance only; the evidence classifications in §§2-10 control the current conclusion. In particular, the historical `+0x8B8` discussion below is not an end-to-end proof of the release-register object. Historical section-number references may reflect the July 3 layout; use §§8-10 for the current finding, repair, and validation-gate statements.

**The original question (now answered):** which code path drops the `BSWaterShaderMaterial`'s last reference (or destroys it outright) during the interior transition, leaving the engine's own cache dangling?

*(Pre-capture static pass, retained for the record — it resolved the reflections free but left the material free open; the runtime capture above then closed the material free.)*

**Update (2026-07-03, MOM static disassembly of the AddWater dispatch region + Codex cross-verification) — the reflections free is engine-internal (Branch A); the material free was open at this point.** The four dispatch sites (`+0x6CD/+0x831/+0x84F/+0x87D`) share one refcount-gated idiom: `lock xadd [obj+8],-1; cmp eax,1; jne; call [vtable+8]` (DecRef → if zero, call `vfunc[1]` = the DeleteThis thunk). Reading `+0x804..+0x831`: **on the relevant construction/swap branch, AddWater rebuilds the `TESWaterReflections`** (ctor `0x5202B0` at `+0x770`), swaps the new one into `[rsi+0x40]` (`+0x816`), and **DecRef+frees the previous occupant** (`+0x824`/`+0x831`). This is not executed on every top-level AddWater call; later watchpoint telemetry confirms that reflections ctor births are far rarer than AddWater claim samples. That result is a watchpoint observation, not a repair-gate count. So the **reflections / release-path free site is AddWater's own swap-and-free at `+0x831`** — engine code, refcount-gated, **Branch A**; a corpse there mis-dispatches `call [garbage+8]` → RBP clobber → the `+0x8B8` fault (Talia's crash — then believed end to end; subsequently reclassified as strongly supported because the exact release-register object was not captured).
>
> **The material / claim-site free is NOT resolved by this pass.** The dispatch idiom only deletes objects whose `vfunc[1]` is a DeleteThis thunk; the material's `vfunc[1]` (`0x14EE830`) is *not* a destructor, so the dispatch sites do **not** free materials. The material's real destructor `0x14EDF60` is reached via the scalar-deleting slot0 wrapper `0x14EE970` (`[vtable+0]`), *not* via the dispatch idiom (which uses `[vtable+8]`); which caller frees the cached corpse is unresolved statically. *(Confirmed register-exact on a clean, unhooked dump 2026-07-03: `[rdi+0x38]` does hold the material and dispatch1 DecRefs the old one on swap — but `[material vtable+8]` = `0x14EE830` is a lazy-singleton **factory** (allocates+constructs a 0x180 material, ignores `this`), **not** a destructor. So AddWater's `call [vtable+8]` swap-release does not free a material; the dispatch sites are not the material's free-site. This supersedes two earlier same-day notes — one placing the material free in external teardown, one at dispatch1.)* A vtable-shape lead worth noting: the release idiom expects `[vtable+8]` to be `DeleteThis` (true for the reflections-family objects it normally handles), but for `BSWaterShaderMaterial` that slot is a factory — either the material is owned elsewhere (so this branch rarely fires) or the mismatch is close to the defect; the runtime capture settles it. The `+0x685` claim read (`[rdx+0x38]`) is the corpse being **read**, not freed. *(Offset labeling corrected by the ARR static walk — see §8: `rdx` is the material `reflections->waterMaterial`, and `[rdx+0x38]` is `material->staticReflection`; this pass had mislabeled `rdx` as the reflections.)* **Net (as of this static pass): Branch A was solid for the reflections/release-path class; the material free-site was still open** — and this pass correctly identified the runtime dtor-hook on `0x14EDF60` (object-filtered) as the deciding capture, which is exactly what landed it (see the resolution at the top of §8).

*(The two branches below are retained as the decision framework the capture resolved; the captured final-release path supports Branch A, while Branch B is not supported by those captures and was not required to explain the defect.)*

**Branch A — engine teardown (established by the 2026-07-03 capture).** Pre-capture evidence that pointed here: the sample-exact determinism (§5); occurrence with Splashes disabled and across disjoint render-plugin sets; the free's placement inside the engine's own cell-detach window; and the dangling pointer living in engine-owned structures. The runtime capture then showed the caller chain is pure `SkyrimSE.exe` teardown beyond the expected instrumentation trampoline across all 4 captures — settling it on present evidence. Resolution: engine-owned lifetime bug (teardown frees without holding an owner reference for the raw cache alias) compounded by a synchronization bug (§4). Repair shape: give the cache counted ownership for the full reflections lifetime; bare clearing is excluded by the unchecked `+0x685` dereference.

**Branch B — plugin over-release (unsupported by current captures).** A plugin calling engine Release paths one time too many could produce a similar corpse — but the captured pre-hook caller chain has **zero non-instrumentation plugin frames**, so this branch is not supported by the available captures. A future plugin-attributed free would add a separate trigger path; it would not overturn the ordinary engine teardown or raw-alias defect already captured. No plugin was implicated by the present evidence.

**What closed it** — the plan below listed three convergent routes; **route 2 landed the capture** (2026-07-03):
1. **Talia's `+0x8B8` crash on WSS 0.6.4/0.6.5** — release-path telemetry + armed VEH sidecar + full-memory dump (still available as independent corroboration of the release-path class; not needed for the verdict).
2. **WSS dtor-hook capture** (0.6.5c-r2) — logged the caller chain when the still-tracked-live material was destructed. **← this landed the free site.**
3. **Aaronavich's static xref** of the destructor callers — the parallel static route; superseded by the runtime capture but usable as cross-verification.

## Appendix B - Trigger and environment analysis [Directly observed; weighting inferred]

The defect is old; the last months armed it. List-side factors govern *where and how often* the engine path fires, not *whether the code is broken*: the Water for ENB v2.18+ migration reshaped which materials occupy the vulnerable cache slots across both lists; local content supplies trigger objects (Talia's Embershard repro object is a persistent trough-water REFR from a local forge-water patch — record-level clean, ordinary mod pattern); ENB binaries sit inside the racing render loop; heavy lists multiply transitions, allocator churn, and NPC traffic (the movement objects that recycle the corpses). Removing any given mod relocates or rarefies the crash; none of them owns the fault sites.

**Not save-accumulation-dependent [Directly observed, 2026-07-03].** A **brand-new game** (fresh character, WSCF 0.1.0 public build) formed the corpse and exercised the guard — 400 intercepts, survived — so corpse formation does not require an aged/bloated save; a first-hour character on a qualifying watery-interior transition hits it. Onset was later than a targeted Morthal arc (~23 min vs ~5 min) purely because the exploration route reached a triggering transition later, not because new saves are safer. The run also photographed one corpse cycling through **three reuse states in ~100 s** (an in-module engine-object tenant at vtable RVA `0x19AD4A0` → a heap tenant with an `0xFFFFFFFF` sentinel → the writable-poison state — the render-feeder, 5th sighting), each type-check-caught. This is the cleanest single-run demonstration that fatality is a property of the reuse tenant's bytes, not of the save.

## Appendix C - Claim-site mitigation history [Directly observed]

**Counter interpretation:** the documented `≥2,622` total is a lower bound on WSS/WSCF guard activations on fatal-shaped stale reads. It is evidence of repeated invalid accesses on a smaller population of freed materials, not a count of independently prevented crashes.

- **WSS 0.6.4/0.6.5b/0.6.9 claim-site seatbelt: field-validated on two machines; Water Shader Crash Fix 0.1.0 carries the same guard logic as the renamed public mitigation build.** Layered predicate (type check `[material]==base+0x1AC02F8`, value-shape, target-writability) → store-NULL on failure. **≥2,622 potentially fatal stale-material reads intercepted, zero crashes, across 10 guard-exercising runs on two machines** (Rynfri ×3 on 0.6.4 + ×1 on 0.6.5b with ≥300 — floor, log-throttle milestones — + ×1 on lean 0.6.9 with 400 + ×1 on WSCF 0.1.0 existing-save with 300 + ×1 on WSCF 0.1.0 **new game** with 400; Bcoop ×1 on 0.6.5b + ×2 on WSCF 0.1.0 with ≥100 each — floors, logs throttle-truncated), covering every corpse state historically observed — including the writable-poison state that both prior guard generations (value-shape, writability) would have passed, and which is the state inferred to feed the render class. The writable-poison interception on **Bcoop's machine specifically** — whose entire crash history is the render class — is the longitudinal corroboration of that feeder inference (Appendix E).
- **Staged but disabled:** the public build includes a dispatch/destructor guard for Talia's rarer release-path class, but it ships disabled (`EnableDispatchGuard=0`) pending targeted validation. Default public protection is the validated claim-site guard. The render path is not directly hooked, but may be starved of poisoned inputs by the claim-site guard (Inferred, watchable).
- **Containment vs cure:** WSCF prevents the validated claim-site crash path from consuming the stale pointer; it does not prevent the free. The definitive repair — owning the cached material reference so teardown cannot orphan it — has since been built and validated as **Skyrim Water Reflections Engine Fix**; see §9.

## Appendix D - Historical project-path note

The current 1.0 gates are stated in §10. A `.data`+RTTI pass to put class/global names on the teardown caller chain remains optional documentation polish and does not alter the root-cause finding.

## Appendix E - 2026-07-02 field results and the Bcoop before/after

**Build:** WSS 0.6.5b adds the dispatch-site seatbelt (built for all four dtor-dispatch sites including the `+0x87D` release path, **shipped disabled** pending Talia's type-set telemetry), the sidecar handled-exception split, the seatbelt log throttle, and per-run corpse metrics. Claim-site seatbelt unchanged from 0.6.4.

**Bcoop's run (Morthal arc, his machine, 22:19–22:32 UTC-04) [Directly observed]:**
- Corpse lifecycle replicated on a second machine and independent save: first corpse read at claim-sample **275** (the #289 constant is save-specific; the *pattern* is not), **~13 s before** the stale flag, benign-first, fatal mutation **+22 s** after formation.
- Fatal state = the **writable-poison class** (`staticReflection` → live-heap target, `addRefTargetWritable=true`): the state value-shape and writability heuristics both pass, only the type check catches — **121 intercepts in ~0.4 s, survived** (survival proven by the LastCrash sidecar retaining stale early-session counters: no later exception ever reached the VEH).

**The before/after [Directly observed history + Inferred linkage]:** Bcoop's machine (Ryzen 5800X3D / RTX 5070 Ti / Win10) has a *pure render-class crash history* — 2026-06-21: `d3d11.dll+1289B1` ×1 and **`SkyrimSE.exe+14E2736`** ×2 (`mov rax,[rax+0x48]` = the `NiSourceTexture → BSGraphics::Texture` chain walk, newly catalogued family fault site). On 2026-07-02, on the same machine and list, the corpse manifested in exactly the state inferred to *feed* that class — and the type-check guard intercepted every read, no crash. One machine: three deferred-pathway deaths before; feeder intercepted, zero deaths after. Strongest single-machine corroboration of the poison-propagation model to date.

**Rynfri's own 0.6.5b run (18:36–18:43 UTC-07, same arc) [Directly observed]:** corpse at claim-sample **289** again (the save-specific constant holds across builds), benign-first, fatal mutation into a **new sentinel-family variant** (`staticReflection=0x20100000000` — low-dword-zero, new high bits; unwritable target), **≥300 intercepts** (0.6.5b log throttle logs milestones only; exact count lost to a later session's recorder remap — floor value), longest stale window measured (35.5 s), survived (Windows Event Log confirms zero SkyrimSE crashes after the 13:54 baseline). A possible second 0.6.5b run rotated out of log history; counts are conservative.

**Also from these sessions:** the sidecar split works in the field (`0xE06D7363` → `HandledException.txt`), with one filter gap found in 0.6.5b — a LuaJIT software exception (`0xE24C4A02`) still wrote `LastCrash.txt`; 0.6.5c-r2 fixed this by routing the whole `0xE0xxxxxx` language-exception class to the handled file. In the 0.6.5c-r2 field run, `0xE24C4A02` wrote `HandledException.txt` and did **not** overwrite `LastCrash.txt`. The RTTI-walker defect reproduces identically on his machine (diagnostic-only; all guards are raw-compare). Dispatch sites logged zero anomalies again — at this point in the sequence, the free-site capture still rode on the Embershard diagnostic route; it later landed in the 0.6.5c-r2 run summarized in §8.

**Additional unidentified machine:** a fourth 2026-06-21 crash log (`crash-2026-06-21-17-48-42.log`) is from hardware belonging to none of the named testers (i7-11700F / RTX 5070 Ti / Win11 22000, UTC-05) and shows the classic claim-site `+0x697 lock inc` crash — extending the cross-machine matrix once its owner is identified.

## Appendix F - 2026-07-02 to 2026-07-03 lean mitigation validation history

**Build evidence:** "SOS - WSS Lean Fix 0.6.9" was the historical Addendum 7 lean guard build used for the Morthal field validation below: statically linked, claim guard ON, dispatch guard shipped OFF, diagnostics stripped, author/license identity `Rynfri`.

**Public package refresh:** on 2026-07-03 the lean guard was renamed and rebuilt as **"SOS - Water Shader Crash Fix 0.1.0"** with DLL filename `watershadercrashfix.dll`, log filename `watershadercrashfix.log`, and guard-fault note `watershadercrashfix.guardfault.txt`. The guard logic is unchanged from the validated lean build; the package is now a distinct public mitigation build instead of a same-filename WaterShaderSmasher replacement. To prevent double-hooking, it stands down and installs no hooks if `WaterShaderSmasher.dll` is present or already loaded.

**Rynfri's Morthal regression (23:00–23:08) [Directly observed]:** corpse read fatal-shaped at 5m10s into the session, in the **writable-poison state** (vtable slot = live-heap pointer, writable AddRef target — the only-type-check-catches class). **400 intercepts, one constant corpse address, survived, orderly exit** (no GuardFault, no crash log, no Event Log entry). This is the **third independent sighting** of the state inferred to feed the render class (Rynfri 0.6.4 run 2, Bcoop 0.6.5b, now Rynfri 0.6.9) — each time the type check was the load-bearing predicate.

**New corroboration for §4 [Directly observed]:** the guard fired from **three distinct thread ids** within one session — direct field evidence that `AddWater`'s claim path executes on multiple threads, consistent with the verified locked-writer/unlocked-reader asymmetry. Also observed: corpse reads burst to ~4,500/s for ~22 ms at cell attach (the water re-add loop) before settling to ~3/s — the read pressure on a dangling material is far higher at transition boundaries than the steady-state rate suggests.

**Mitigation status:** with this run the cumulative scoreboard reached ≥1,722 / 6 runs; the renamed public mitigation build (**Water Shader Crash Fix 0.1.0**, same guard logic) then passed its own Morthal regression on 2026-07-03 — 300 intercepts, writable-poison again (fourth sighting), survived — bringing the total to **≥2,022 potentially fatal stale-material reads intercepted / 7 guard-exercising runs / 2 machines / 0 crashes** (Appendix C). The free-site question (§8) is unaffected: the lean build carries no free-site instrumentation by design; that capture rides on the diagnostic branch. **[Update — the free site was subsequently captured 2026-07-03 via the WSS 0.6.5c-r2 dtor-hook on the Embershard route; §8 is now RESOLVED, Branch A. Cumulative scoreboard later reached ≥2,622 / 10 runs with Bcoop's WSCF field runs — see the front-matter status, Appendix C (mitigation history), and §9 (repair validation).]**

## Appendix G - Detailed 2026-07-14 repair implementation and field results

Section 9 is the controlling repair description. This appendix preserves the detailed July 14 narrative; where its historical shorthand differs from Section 9, use the source-verified invariant and failure behavior in Section 9.

**The repair [Directly observed — source review; field-validated on listed runs]:** **Skyrim Water Reflections Engine Fix** (WREF), an SKSE plugin that promotes the raw slot named in §8 to counted semantics. A typed hook calls the original reflections constructor (`0x5202B0`) before taking an additional reference on `TESWaterReflections::waterMaterial @ +0x40`; the typed destructor hook (`0x527480`) consumes the matching record before the engine destructor and releases only a matching recorded material afterwards. A 1-to-0 crossing calls the verified scalar-deleting destructor `0x14EE970(material,1)` directly — never the `[vtbl+8]` slot, which for this class is a factory, not a destructor. The repair reference keeps the material alive for the lifetime of the raw cache alias.

**Why the hook placement is sound [Directly observed — static analysis]:** the write-site enumeration is closed whole-binary — `0x5202B0` is the sole `+0x40` writer, the slot is write-once, and there is no copy-constructor, indirect-construction, or memcpy clone path (ARR five-way static xref from the clean dump, 2026-07-05: vtable named in exactly 3 places, sole ctor caller, ctor address never taken, sole writer instruction `0x52033F`, zero body-sized block copies). Runtime corroboration: instrumented watchpoint runs logged zero unknown births and zero re-points across 35,643 slot observations on both repro routes.

**Ownership is enforced, not assumed (0.9.2 hardening) [Directly observed — source review]:** ARR review of the 0.9.1 source identified one soundness gap — AddRef and DecRef decided independently, so a failed constructor-side AddRef paired with a successful destructor-side DecRef could over-release. 0.9.2 closes it with a fixed per-object record table: it reserves a record before AddRef, publishes that record only after a successful AddRef, and consumes the record by compare-and-swap before deciding whether to release. The recorded material must match the pre-destruction slot value. A full table increments `recordTableFull` and leaves that object unrepaired rather than creating an unmatched reference; a missing record or mismatch skips the release and increments `decRefSkippedNoRecord` or `recordMaterialMismatches`. All three counters are expected to remain 0 and did in every run to date.

**Validation ladder [Directly observed]:**
1. **Instrumented prototype (0.6.6-r2), three gates on MOM:** renders normally with the repair armed; net repair references track the pool's live alias count exactly (both-direction alarms: trough-below-baseline = over-release, persistent-above = leak — neither fired); guard-mode telemetry corpse-free.
2. **Lean 0.9.1, two field runs:** with WSCF armed as an independent detector on the historically corpse-forming Morthal route, **the detector logged nothing after startup** — zero fatal-shaped reads on a route that produced hundreds per run without the repair (Section 9 and Appendix C). Standalone run: the final save summary was bounded at `addRefs=2`, `decRefs=1`, `netRepairRefs=1`, consistent with one still-live repair reference at that checkpoint; all failure counters were 0. No process-exit closure summary is emitted.
3. **0.9.2 review chain:** MOM reviewed the scoped 0.9.2 diff against the authenticated, field-tested 0.9.1 source and independently verified the build. ARR's full-source “no objection to the shape” review was of 0.9.1; ARR then identified the per-object AddRef/DecRef soundness gap and endorsed the hardening design that 0.9.2 implements, but had not separately reviewed the completed 0.9.2 source at the time of this dossier update. Package identity: DLL SHA-256 `1D8F2A85402319855015471863C9AF695B19264BC1FEA0BB84165AC4F9B9B4AB`, PDB GUID `993845FA-4B54-4189-916F-2A572A602760` age 1.
4. **0.9.2 smoke (2026-07-14, MOM):** all four constructor hits produced successful AddRefs and all three destructor hits with repair records produced successful DecRefs; the final recorded checkpoint was an in-game save summary with `addRefs=4`, `decRefs=3`, and `netRepairRefs=1`, consistent with one repair reference still live at that checkpoint. All anomaly and failure counters were 0; WSCF independent detector armed and silent; no guard-fault file. The log does not emit a process-exit balance summary.

**Interpretation:** this is an intervention test of the §§2/8 model. The model predicted that holding one counted reference on `TESWaterReflections::waterMaterial @ +0x40` would remove the known corpse source; with the repair armed, the independent detector that previously logged at least 2,622 fatal-shaped stale-read activations was silent on the exercised routes. No corpse formation was observed in the instrumented runs; attribution to the counted reference follows from §8's captured mechanism and the verified implementation.

**Scope and open items:** the release-path class (`+0x8B8`) is expected to benefit if it depends on the same corpse, but has not been independently retested on the original reproducer. The render-class linkage remains inferred. The §4 lock asymmetry is a distinct defect the repair does not close by construction; removing the known freed-object input does not prove all unlocked render read/use intervals safe. ARR gates, longer-duration balance testing, and independent disposition of the completed 0.9.2 source remain open. The revision criteria are consolidated in §10.

**Release state:** 0.9.2-beta is public, runtime-gated to SkyrimSE 1.6.1170 with three executable byte checks and graceful stand-down; the source package is available for independent review. WSCF remains valid defense in depth alongside it; the two do not overlap hooks.

## Appendix H - Key constants (SkyrimSE 1.6.1170)

| Item | Value |
|---|---|
| `TESWaterSystem::AddWater` | RVA `0x523280` (AE id 32179); lock acquire `+0x9C`; claim read `+0x685`; guarded AddRef `+0x697`; dispatch sites `+0x6CD/+0x831/+0x84F/+0x87D`; release-path collateral fault `+0x8B8` |
| `TESWaterSystem` singleton | RVA `0x20FA9E0`; spinlock `@+0x120` |
| `BSWaterShaderMaterial` vtable | RVA `0x1AC02F8`; base `BSShaderMaterial` `0x1AC35F0`. Dispatch slot `vfunc[1]=+0x14EE830`. **Real destructor `+0x14EDF60`** (via scalar-deleting slot0 `+0x14EE970`) — installs vtable `0x1AC02F8`, NULLs `[this+0x38]`, `lock xadd [staticReflection+8],-1`. This dtor is the function that drops the material's staticReflection reference. |
| `TESWaterReflections` vtable / ctor | RVA `0x186BDC8` / ctor `0x5202B0`; `NiRefObject` base `0x1786B38`. Dispatch slot `vfunc[1]=+0xD27520`. **Real destructor `+0x527480`** (vtable slot0). |
| The diagnostic reuse-tenant vtable | RVA `0x1A3E910` = `.?AVIMovementPlayIdleResult@@` |
| Corpse lifecycle (fixed Morthal route) | free at claim-sample #289, ~12–14 s pre-stale-flag; fatal mutation +34–41 s; dangles for session |
| Refcount / dtor convention | refcount at object `+0x08`. Engine teardown dispatches `call [vtbl+8]`. **Correction (2026-07-03, MOM live-dump + capstone):** `[vtbl+8]` is the *dispatch slot the engine calls*, not the destructor body. For `TESWaterReflections`, `[vtbl+8]=+0xD27520` is a **shared base `DeleteThis` thunk in 772 class vtables** (`mov rax,[rcx]; mov edx,1; jmp [rax]`), not reflections-specific — it tail-jumps to slot0. The real destructors are at slot0 (see rows above). A runtime dtor-hook must target the real dtors (`+0x14EDF60` / `+0x527480`) with an object filter — **not** `+0xD27520` (772-class noise). Static `.text` has **zero direct callers** of either body; both are virtual-dispatch only. |

*Maintained by the MOM/WSS side. The 2026-07-03 free-site capture grounds the engine-owned raw-alias conclusion in §8. The 2026-07-14 repair evidence is summarized in §9 and detailed in Appendix G. This is a public-beta dossier, not a declaration that every adjacent crash class or remaining concurrency risk is closed. The 1.0 criteria are in §10.*
