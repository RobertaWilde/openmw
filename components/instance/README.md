# Instance lifecycle reaper

`components/instance` implements survival判定 and reclamation for game
instances — dynamically created dungeon/cell copies whose resources used to
accumulate for the whole play session. It is a dependency-free C++20 component
(standard library + pthread only) that is built as part of the `components`
static library and exercised by `openmw-tests`.

## The ledger table

`Instance::InstanceTable` is the required
**instance – reference – last-active – persistent-flag** table. Each
`InstanceRecord` row contains:

| Column | Field | Meaning |
| --- | --- | --- |
| 实例 | `id` / `generation` | Instance identity and monotonic generation (fences stale handles after reclaim+re-entry) |
| 引用 | `referenceCount` | External holders, e.g. global scripts (`addReference(id, "global:…")` returns a token) |
| 最后活跃 | `lastActive` | Last activity timestamp; drives the optional idle grace window |
| 持久标记 | `persistent` | Engine persistent state or attached artifacts (offline-player items, saved loot, …) |

The row also carries `occupantCount` and `timerCount`, backed by the
authoritative `Instance::InstanceSignalLedger` (sets of occupant ids, timer
ids, reference tokens and persistent artifacts). The table is a contiguous
`std::vector` plus an `id -> index` map, so the scan is a cache-friendly linear
pass and lookup is O(1).

## Reclamation rule

A row is reclaimable only when all of the following hold at the same time:

1. no occupants (`occupantCount == 0`, 无人);
2. no live timers (`timerCount == 0`, 无计时器);
3. no persistent state (`persistent == false`, 无持久状态 — this includes
   artifacts belonging to offline players);
4. no external reference (`referenceCount == 0`, the global-script gate);
5. the optional `SweepConfig::idleGrace` has elapsed since `lastActive`
   (default zero, so the three conditions decide immediately).

`InstanceReaper::scanDue()` performs the single table pass and produces
`ScanDecision`s **before any reclamation action**; `sweep()` runs the full
pipeline:

1. whole-table pre-reclaim consistency check (`InstanceConsistencyChecker`);
   an inconsistent ledger aborts the sweep;
2. timed scan and eligibility judgment (the gated metric);
3. per candidate, under the mutex: re-fetch the live row and run
   `validateBeforeReclaim` against the authoritative ledger (counts/flag
   cross-check + the rule above);
4. commit the logical reclamation (remove row + signal registries) and capture
   a `ReclaimReceipt`;
5. release engine resources through `IInstanceReclaimSink::release()`
   **outside the lock** (a throwing sink is captured as `ReleaseResult`);
6. `validateAfterReclaim` verifies the commit, the release result and
   generation fencing; the sweep-level post consistency check and every
   per-instance issue are reported in `SweepReport`.

The logical removal is linearizable with entry: `enter()` on a missing id
allocates the next generation. If entry wins before the commit, the
re-validation sees the new occupant and skips the reclaim; if entry happens
while the old generation's sink release is in flight, it creates generation
`n+1`, the post-check records an `instance-recreated-during-reclaim` warning,
and stale generation-`n` handles are rejected by `leave()`.

## Performance

The scan duration is measured inside `scanDue()` around the row loop. The
performance test `ScanTenThousandInstancesStaysUnderFiftyMilliseconds` registers
10 000 rows (empty and mixed-signal distributions) and asserts the scan is below
the 50 ms budget; on the reference machine the scan is ~0.13 ms.

## Boundary coverage in `apps/openmw_tests/instance/testinstancereaper.cpp`

- offline players' items: `OfflinePlayerItemsBlockReclaim`,
  `ExplicitPersistentPinBlocksReclaim`;
- global-script references: `GlobalScriptReferenceBlocksReclaim`,
  `ReferenceTokenCannotBeReleasedTwice`;
- empty instance: `EmptyInstanceIsReclaimed`;
- all three conditions together: `AllThreeConditionsMustHoldSimultaneously`;
- last-active grace: `IdleGraceUsesLastActiveColumn`;
- consistency checks: `InstanceConsistencyCheckerTest.*`,
  `FailedReleaseIsFlaggedByPostReclaimCheck`;
- concurrency: `EntryBetweenScanAndReclaimWins`,
  `EntryWhileReleaseInFlightCreatesNewGeneration` (deterministic blocking sink)
  and `StressEnterLeaveSignalsVersusSweep` (4 mutator threads + sweeper,
  verified clean under ThreadSanitizer and AddressSanitizer/UBSan).

## Wiring into the engine

The component is intentionally engine-agnostic. To drive it from OpenMW:

- create one `InstanceReaper` owned by `MWWorld::World` (or the environment)
  with a sink that unloads/destroys the backing cell/copy (the sink receives
  the `ReclaimReceipt` with id, generation and label);
- call `enter/leave` from cell reference activation/deactivation and actor
  add/remove paths;
- register script timers with `addTimer/removeTimer` (the script manager's
  timer list) and global-script holders with `addReference(id, ownerName)`;
- call `addPersistentArtifact`/`setPersistent` when a copy contains saved
  containers or items owned by offline players, and clear them on save/load
  transitions;
- invoke `sweep()` from the main frame loop at a throttled interval (the scan
  itself is O(n) and well under budget for 10 000 rows).

All public methods are thread-safe; the sink callback runs without the reaper
lock and must not re-enter the reaper.
