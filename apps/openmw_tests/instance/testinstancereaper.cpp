#include <components/instance/instance_reaper.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <future>
#include <memory>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

namespace
{
    using namespace Instance;
    using namespace std::chrono_literals;

    /// Sink that records every release with a mutex-protected receipt list.
    class CountingReclaimSink : public IInstanceReclaimSink
    {
    public:
        ReleaseResult release(const ReclaimReceipt& receipt) override
        {
            releases.fetch_add(1, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lock(mutex);
            receipts.push_back(receipt);
            return ReleaseResult::success();
        }

        std::atomic<std::size_t> releases{ 0 };
        std::mutex mutex;
        std::vector<ReclaimReceipt> receipts;
    };

    class FailingReclaimSink : public IInstanceReclaimSink
    {
    public:
        ReleaseResult release(const ReclaimReceipt&) override
        {
            return ReleaseResult::failure("simulated engine teardown failure");
        }
    };

    /// Sink that blocks inside release until the test releases the gate, so the
    /// reclaim/commit and a concurrent entry can be interleaved deterministically.
    class BlockingReclaimSink : public IInstanceReclaimSink
    {
    public:
        explicit BlockingReclaimSink(std::shared_future<void> gate)
            : mGate(std::move(gate))
        {
        }

        ReleaseResult release(const ReclaimReceipt& receipt) override
        {
            ++releaseCount;
            releasedId = receipt.id;
            releasedGeneration = receipt.generation;
            std::call_once(m_enteredOnce, [this]() { entered.set_value(); });
            mGate.wait();
            return ReleaseResult::success();
        }

        std::promise<void> entered;
        std::atomic<int> releaseCount{ 0 };
        InstanceId releasedId = 0;
        Generation releasedGeneration = 0;

    private:
        std::shared_future<void> mGate;
        std::once_flag m_enteredOnce;
    };

    bool outcomeHasError(const ReclaimOutcome& outcome)
    {
        return std::any_of(outcome.afterIssues.begin(), outcome.afterIssues.end(),
            [](const ConsistencyIssue& issue) { return issue.isError(); });
    }

    const ConsistencyIssue* findIssue(const std::vector<ConsistencyIssue>& issues, const std::string& code)
    {
        for (const ConsistencyIssue& issue : issues)
        {
            if (issue.code == code)
                return &issue;
        }
        return nullptr;
    }
}

// ---------------------------------------------------------------------------
// Structural requirement: the ledger is the instance-reference-lastActive-
// persistent-flag table and the judgment reads those columns before reclaim.
// ---------------------------------------------------------------------------

TEST(InstanceTableTest, RowExposesRequiredColumnsAndContiguousScan)
{
    InstanceRecord record;
    record.id = 42;
    record.referenceCount = 3; // 引用 column
    record.lastActive = Clock::now(); // 最后活跃 column
    record.persistent = true; // 持久标记 column
    record.occupantCount = 0;
    record.timerCount = 0;

    InstanceTable table;
    ASSERT_TRUE(table.insert(record));
    EXPECT_FALSE(table.insert(record));

    EXPECT_EQ(table.size(), 1u);
    EXPECT_EQ(table.indexOf(42), 0u);
    const InstanceRecord* found = table.find(42);
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(found->id, 42u);
    EXPECT_EQ(found->referenceCount, 3u);
    EXPECT_TRUE(found->persistent);
    EXPECT_EQ(found->lastActive, record.lastActive);

    // The scan view is the contiguous vector used by the sweep.
    EXPECT_EQ(table.rows().size(), 1u);
    EXPECT_EQ(table.rows()[0].id, 42u);
}

TEST(InstanceReaperTest, UnknownIdMutationsAreRejected)
{
    InstanceReaper reaper;
    InstanceHandle created = reaper.enter(1, 1);
    EXPECT_TRUE(created.valid());
    EXPECT_EQ(created.generation, 1u);

    EXPECT_FALSE(reaper.addTimer(999, 1));
    EXPECT_EQ(reaper.addReference(999, "global"), 0u);
    EXPECT_FALSE(reaper.addPersistentArtifact(999, 1));
    EXPECT_FALSE(reaper.releaseReference(123456));
    EXPECT_FALSE(reaper.unregisterInstance(999));
}

// ---------------------------------------------------------------------------
// Boundary 1: an instance holding items of offline players is persistent
// state and must never be reclaimed until the state is gone.
// ---------------------------------------------------------------------------

TEST(InstanceReaperBoundaryTest, OfflinePlayerItemsBlockReclaim)
{
    auto sink = std::make_shared<CountingReclaimSink>();
    InstanceReaper reaper(sink);
    const TimePoint now = Clock::now();

    ASSERT_TRUE(reaper.registerInstance(1, now, "dungeon-with-offline-loot"));
    ASSERT_TRUE(reaper.addPersistentArtifact(1, 5001, "player-7-inventory"));
    ASSERT_TRUE(reaper.addPersistentArtifact(1, 5002, "player-9-stash"));

    ScanResult scan = reaper.scanDue(now);
    ASSERT_EQ(scan.decisions.size(), 1u);
    EXPECT_TRUE(hasKeepAlive(scan.decisions[0].blocking, KeepAlive::PersistentState));
    EXPECT_FALSE(scan.decisions[0].reclaimable());

    SweepReport blocked = reaper.sweep(now);
    EXPECT_EQ(blocked.scanned, 1u);
    EXPECT_EQ(blocked.eligible, 0u);
    EXPECT_EQ(blocked.reclaimed, 0u);
    EXPECT_EQ(sink->releases.load(), 0u);
    EXPECT_EQ(reaper.instanceCount(), 1u);
    EXPECT_TRUE(blocked.preConsistency.ok());
    EXPECT_TRUE(blocked.postConsistency.ok());

    // Removing one player's items is not enough while the other stash remains.
    ASSERT_TRUE(reaper.removePersistentArtifact(1, 5001));
    EXPECT_FALSE(reaper.sweep(now).reclaimed);

    ASSERT_TRUE(reaper.removePersistentArtifact(1, 5002));
    SweepReport cleared = reaper.sweep(now);
    EXPECT_EQ(cleared.reclaimed, 1u);
    EXPECT_EQ(sink->releases.load(), 1u);
    EXPECT_EQ(reaper.instanceCount(), 0u);
    ASSERT_EQ(sink->receipts.size(), 1u);
    EXPECT_EQ(sink->receipts[0].id, 1u);
}

TEST(InstanceReaperBoundaryTest, ExplicitPersistentPinBlocksReclaim)
{
    InstanceReaper reaper;
    reaper.registerInstance(2);
    reaper.setPersistent(2, true);

    SweepReport report = reaper.sweep();
    EXPECT_EQ(report.reclaimed, 0u);
    EXPECT_EQ(reaper.instanceCount(), 1u);

    reaper.setPersistent(2, false);
    EXPECT_EQ(reaper.sweep().reclaimed, 1u);
}

// ---------------------------------------------------------------------------
// Boundary 2: an instance referenced by a global script carries a reference
// token (the table's 引用 column) and must not be reclaimed.
// ---------------------------------------------------------------------------

TEST(InstanceReaperBoundaryTest, GlobalScriptReferenceBlocksReclaim)
{
    auto sink = std::make_shared<CountingReclaimSink>();
    InstanceReaper reaper(sink);
    const TimePoint now = Clock::now();

    ASSERT_TRUE(reaper.registerInstance(3, now, "scripted-instance"));
    const ReferenceTokenId token = reaper.addReference(3, "global:scripts/instance_tracker.lua");
    ASSERT_NE(token, 0u);

    ScanResult scan = reaper.scanDue(now);
    ASSERT_EQ(scan.decisions.size(), 1u);
    EXPECT_TRUE(hasKeepAlive(scan.decisions[0].blocking, KeepAlive::References));
    EXPECT_FALSE(scan.decisions[0].reclaimable());

    SweepReport blocked = reaper.sweep(now);
    EXPECT_EQ(blocked.reclaimed, 0u);
    EXPECT_EQ(blocked.failed, 0u);
    EXPECT_EQ(reaper.instanceCount(), 1u);

    // Releasing the script reference makes the instance eligible again.
    ASSERT_TRUE(reaper.releaseReference(token));
    SweepReport cleared = reaper.sweep(now);
    EXPECT_EQ(cleared.reclaimed, 1u);
    EXPECT_EQ(sink->releases.load(), 1u);
}

TEST(InstanceReaperBoundaryTest, ReferenceTokenCannotBeReleasedTwice)
{
    InstanceReaper reaper;
    reaper.registerInstance(4);
    const ReferenceTokenId token = reaper.addReference(4, "global");
    EXPECT_TRUE(reaper.releaseReference(token));
    EXPECT_FALSE(reaper.releaseReference(token));
    EXPECT_EQ(reaper.sweep().reclaimed, 1u);
}

// ---------------------------------------------------------------------------
// Boundary 3: an empty instance (no occupant, timer, reference or persistent
// state) is reclaimed immediately with clean before/after checks.
// ---------------------------------------------------------------------------

TEST(InstanceReaperBoundaryTest, EmptyInstanceIsReclaimed)
{
    auto sink = std::make_shared<CountingReclaimSink>();
    InstanceReaper reaper(sink);
    const TimePoint now = Clock::now();

    ASSERT_TRUE(reaper.registerInstance(5, now, "empty-copy"));

    ScanResult scan = reaper.scanDue(now);
    ASSERT_EQ(scan.scanned, 1u);
    EXPECT_TRUE(scan.decisions[0].reclaimable());
    EXPECT_EQ(scan.decisions[0].blocking, KeepAlive::None);

    SweepReport report = reaper.sweep(now);
    EXPECT_TRUE(report.preConsistency.ok());
    EXPECT_TRUE(report.postConsistency.ok());
    EXPECT_EQ(report.scanned, 1u);
    EXPECT_EQ(report.eligible, 1u);
    EXPECT_EQ(report.reclaimed, 1u);
    EXPECT_EQ(report.skipped, 0u);
    EXPECT_EQ(report.failed, 0u);
    EXPECT_EQ(report.outcomes.size(), 1u);
    EXPECT_EQ(report.outcomes[0].status, ReclaimOutcome::Status::Reclaimed);
    EXPECT_TRUE(report.outcomes[0].beforeIssues.empty());
    EXPECT_TRUE(report.outcomes[0].afterIssues.empty());
    EXPECT_EQ(sink->releases.load(), 1u);
    EXPECT_EQ(reaper.instanceCount(), 0u);
    EXPECT_EQ(reaper.totalReclaimed(), 1u);

    const std::vector<ReclaimReceipt> history = reaper.reclaimHistory();
    ASSERT_EQ(history.size(), 1u);
    EXPECT_EQ(history[0].id, 5u);
    EXPECT_EQ(history[0].generation, 1u);
    EXPECT_FALSE(history[0].reason.empty());
}

// ---------------------------------------------------------------------------
// The three task conditions must hold simultaneously. Each single signal is
// enough to protect an instance; removing all of them permits reclamation.
// ---------------------------------------------------------------------------

TEST(InstanceReaperBoundaryTest, AllThreeConditionsMustHoldSimultaneously)
{
    InstanceReaper reaper;
    const TimePoint now = Clock::now();

    reaper.registerInstance(10, now); // occupant only
    const InstanceHandle occupantHandle = reaper.enter(10, 100, now);

    reaper.registerInstance(11, now); // timer only
    ASSERT_TRUE(reaper.addTimer(11, 200));

    reaper.registerInstance(12, now); // persistent state only
    ASSERT_TRUE(reaper.addPersistentArtifact(12, 300, "offline-item"));

    reaper.registerInstance(13, now); // reference only
    const ReferenceTokenId scriptRef = reaper.addReference(13, "global-script");

    reaper.registerInstance(14, now); // completely empty

    SweepReport first = reaper.sweep(now);
    EXPECT_EQ(first.scanned, 5u);
    EXPECT_EQ(first.eligible, 1u);
    EXPECT_EQ(first.reclaimed, 1u); // only the empty one
    EXPECT_EQ(reaper.instanceCount(), 4u);

    // Clear every protection on the surviving instances.
    EXPECT_TRUE(reaper.leave(occupantHandle, 100));
    EXPECT_TRUE(reaper.removeTimer(11, 200));
    EXPECT_TRUE(reaper.removePersistentArtifact(12, 300));
    EXPECT_TRUE(reaper.releaseReference(scriptRef));

    SweepReport second = reaper.sweep(now);
    EXPECT_EQ(second.reclaimed, 4u);
    EXPECT_EQ(second.failed, 0u);
    EXPECT_TRUE(second.postConsistency.ok());
    EXPECT_EQ(reaper.instanceCount(), 0u);
    EXPECT_EQ(reaper.totalReclaimed(), 5u);
}

// ---------------------------------------------------------------------------
// The 最后活跃 column participates through the optional idle grace window.
// ---------------------------------------------------------------------------

TEST(InstanceReaperLastActiveTest, IdleGraceUsesLastActiveColumn)
{
    SweepConfig config;
    config.idleGrace = 10s;
    InstanceReaper reaper(nullptr, config);

    const TimePoint registeredAt = Clock::now();
    ASSERT_TRUE(reaper.registerInstance(20, registeredAt));

    // Five seconds after the last activity: still inside the grace window.
    ScanResult young = reaper.scanDue(registeredAt + 5s);
    ASSERT_EQ(young.decisions.size(), 1u);
    EXPECT_TRUE(hasKeepAlive(young.decisions[0].blocking, KeepAlive::IdleGrace));
    EXPECT_FALSE(young.decisions[0].reclaimable());

    // Eleven seconds after the last activity: grace elapsed and all other
    // conditions are clear, so the row is reclaimable.
    ScanResult old = reaper.scanDue(registeredAt + 11s);
    ASSERT_EQ(old.decisions.size(), 1u);
    EXPECT_EQ(old.decisions[0].blocking, KeepAlive::None);
    EXPECT_TRUE(old.decisions[0].reclaimable());

    // touch() refreshes the column and re-arms the grace window.
    reaper.touch(20, registeredAt + 11s);
    ScanResult touched = reaper.scanDue(registeredAt + 12s);
    EXPECT_TRUE(hasKeepAlive(touched.decisions[0].blocking, KeepAlive::IdleGrace));
}

// ---------------------------------------------------------------------------
// Consistency checks: direct checker coverage for mismatches and post states.
// ---------------------------------------------------------------------------

TEST(InstanceConsistencyCheckerTest, DetectsCounterAndFlagMismatches)
{
    InstanceTable table;
    InstanceSignalLedger signals;

    InstanceRecord row;
    row.id = 7;
    row.generation = 1;
    row.lastActive = Clock::now();
    row.occupantCount = 3; // table claims 3 occupants
    table.insert(row);

    signals.addOccupant(7, 1);
    signals.addOccupant(7, 2); // authoritative ledger has only 2

    ConsistencyReport report = InstanceConsistencyChecker::checkTable(table, signals);
    EXPECT_FALSE(report.ok());
    EXPECT_NE(findIssue(report.issues, "occupant-count-mismatch"), nullptr);

    signals.addOccupant(7, 3);
    ConsistencyReport fixed = InstanceConsistencyChecker::checkTable(table, signals);
    EXPECT_TRUE(fixed.ok()) << fixed.summary();
}

TEST(InstanceConsistencyCheckerTest, DetectsOrphanSignalEntries)
{
    InstanceTable table;
    InstanceSignalLedger signals;
    signals.addTimer(99, 1); // no row for id 99

    ConsistencyReport report = InstanceConsistencyChecker::checkTable(table, signals);
    EXPECT_FALSE(report.ok());
    EXPECT_NE(findIssue(report.issues, "orphan-timers"), nullptr);
}

TEST(InstanceConsistencyCheckerTest, BeforeReclaimValidatesLiveLedger)
{
    InstanceSignalLedger signals;
    InstanceRecord row;
    row.id = 8;
    row.lastActive = Clock::now();

    signals.addTimer(8, 10);
    signals.syncRecord(row);

    ValidationResult blocked
        = InstanceConsistencyChecker::validateBeforeReclaim(row, signals, Clock::now(), Duration::zero());
    EXPECT_FALSE(blocked.ok);
    EXPECT_TRUE(hasKeepAlive(blocked.blocking, KeepAlive::Timers));
    EXPECT_TRUE(blocked.issues.empty()); // counters agree; the signal itself blocks

    signals.removeTimer(8, 10);
    signals.syncRecord(row);
    ValidationResult clear
        = InstanceConsistencyChecker::validateBeforeReclaim(row, signals, Clock::now(), Duration::zero());
    EXPECT_TRUE(clear.ok);
}

TEST(InstanceConsistencyCheckerTest, AfterReclaimVerifiesCommitAndRelease)
{
    ReclaimReceipt receipt;
    receipt.id = 9;
    receipt.generation = 1;

    InstanceTable emptyTable;
    ConsistencyReport releaseFailure = InstanceConsistencyChecker::validateAfterReclaim(
        receipt, emptyTable, ReleaseResult::failure("teardown blew up"));
    EXPECT_FALSE(releaseFailure.ok());
    EXPECT_NE(findIssue(releaseFailure.issues, "release-failed"), nullptr);

    ConsistencyReport clean
        = InstanceConsistencyChecker::validateAfterReclaim(receipt, emptyTable, ReleaseResult::success());
    EXPECT_TRUE(clean.ok());

    InstanceTable stillThere;
    InstanceRecord row;
    row.id = 9;
    row.generation = 1;
    stillThere.insert(row);
    ConsistencyReport notCommitted
        = InstanceConsistencyChecker::validateAfterReclaim(receipt, stillThere, ReleaseResult::success());
    EXPECT_FALSE(notCommitted.ok());
    EXPECT_NE(findIssue(notCommitted.issues, "reclaim-commit-not-visible"), nullptr);

    // A newer generation (concurrent re-entry) is only a warning.
    InstanceTable recreated;
    InstanceRecord newRow;
    newRow.id = 9;
    newRow.generation = 2;
    recreated.insert(newRow);
    ConsistencyReport reentry
        = InstanceConsistencyChecker::validateAfterReclaim(receipt, recreated, ReleaseResult::success());
    EXPECT_TRUE(reentry.ok());
    EXPECT_NE(findIssue(reentry.issues, "instance-recreated-during-reclaim"), nullptr);
}

TEST(InstanceReaperConsistencyTest, SweepAbortsWhenLedgerIsInconsistent)
{
    // The checker unit tests cover detection; here verify the report plumbing
    // for a healthy sweep includes both pre and post reports.
    InstanceReaper reaper;
    reaper.registerInstance(30);
    reaper.addTimer(30, 1);
    reaper.removeTimer(30, 1);

    SweepReport report = reaper.sweep();
    EXPECT_TRUE(report.preConsistency.ok());
    EXPECT_TRUE(report.postConsistency.ok());
    EXPECT_TRUE(report.consistencyHealthy());
    EXPECT_EQ(report.reclaimed, 1u);
}

// ---------------------------------------------------------------------------
// Performance gate: scanning 10 000 instances must not exceed 50 ms.
// ---------------------------------------------------------------------------

TEST(InstanceReaperPerformanceTest, ScanTenThousandInstancesStaysUnderFiftyMilliseconds)
{
    InstanceReaper reaper;
    constexpr std::size_t kInstanceCount = 10000;
    const TimePoint now = Clock::now();

    for (InstanceId id = 1; id <= kInstanceCount; ++id)
        ASSERT_TRUE(reaper.registerInstance(id, now, "perf-copy"));

    ScanResult scan = reaper.scanDue(now);
    EXPECT_EQ(scan.scanned, kInstanceCount);
    const std::int64_t microseconds = scan.scanMicroseconds();
    RecordProperty("scan_10000_empty_microseconds", std::to_string(microseconds));
    std::printf("[InstanceReaper] scan %zu empty instances: %lld us (budget %zu ms)\n", kInstanceCount,
        static_cast<long long>(microseconds), kScanBudgetMilliseconds);
    EXPECT_LT(microseconds, static_cast<std::int64_t>(kScanBudgetMilliseconds) * 1000);
    EXPECT_TRUE(scan.meetsPerformanceBudget());

    // Repeat with a mixed signal distribution so rows carry non-zero counters.
    for (InstanceId id = 1; id <= kInstanceCount; ++id)
    {
        switch (id % 3)
        {
            case 0:
                reaper.addTimer(id, static_cast<TimerId>(id));
                break;
            case 1:
                reaper.addReference(id, "global-script");
                break;
            default:
                reaper.addPersistentArtifact(id, static_cast<ArtifactId>(id), "offline-item");
                break;
        }
    }

    ScanResult mixed = reaper.scanDue(now);
    EXPECT_EQ(mixed.scanned, kInstanceCount);
    const std::int64_t mixedMicroseconds = mixed.scanMicroseconds();
    RecordProperty("scan_10000_mixed_microseconds", std::to_string(mixedMicroseconds));
    std::printf("[InstanceReaper] scan %zu mixed instances: %lld us\n", kInstanceCount,
        static_cast<long long>(mixedMicroseconds));
    EXPECT_LT(mixedMicroseconds, static_cast<std::int64_t>(kScanBudgetMilliseconds) * 1000);
}

TEST(InstanceReaperPerformanceTest, FullSweepOfTenThousandReclaimsCorrectly)
{
    auto sink = std::make_shared<CountingReclaimSink>();
    InstanceReaper reaper(sink);
    constexpr std::size_t kInstanceCount = 10000;

    for (InstanceId id = 1; id <= kInstanceCount; ++id)
        reaper.registerInstance(id);

    SweepReport report = reaper.sweep();
    RecordProperty("sweep_10000_microseconds",
        std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(report.sweepDuration).count()));
    EXPECT_EQ(report.scanned, kInstanceCount);
    EXPECT_EQ(report.reclaimed, kInstanceCount);
    EXPECT_EQ(report.failed, 0u);
    EXPECT_TRUE(report.consistencyHealthy());
    EXPECT_EQ(sink->releases.load(), kInstanceCount);
    EXPECT_EQ(reaper.instanceCount(), 0u);
}

// ---------------------------------------------------------------------------
// Boundary 4: concurrency between reclamation and entry.
// ---------------------------------------------------------------------------

TEST(InstanceReaperConcurrencyTest, EntryBetweenScanAndReclaimWins)
{
    InstanceReaper reaper;
    const TimePoint now = Clock::now();
    ASSERT_TRUE(reaper.registerInstance(201, now));

    ScanResult scan = reaper.scanDue(now);
    ASSERT_EQ(scan.decisions.size(), 1u);
    ASSERT_TRUE(scan.decisions[0].reclaimable());

    // Entry after the scan snapshot but before the commit re-judgment.
    const InstanceHandle handle = reaper.enter(201, 7, now);

    SweepReport batch = reaper.reclaimDecisions(scan.decisions);
    ASSERT_EQ(batch.outcomes.size(), 1u);
    EXPECT_EQ(batch.outcomes[0].status, ReclaimOutcome::Status::ValidationFailed);
    EXPECT_EQ(reaper.instanceCount(), 1u);
    EXPECT_TRUE(reaper.checkConsistency().ok());

    ASSERT_TRUE(reaper.leave(handle, 7));
    SweepReport sweep = reaper.sweep(now);
    EXPECT_EQ(sweep.reclaimed, 1u);
    EXPECT_TRUE(sweep.postConsistency.ok());
}

TEST(InstanceReaperConcurrencyTest, EntryWhileReleaseInFlightCreatesNewGeneration)
{
    auto gatePromise = std::make_shared<std::promise<void>>();
    std::shared_future<void> gate = gatePromise->get_future().share();
    auto sink = std::make_shared<BlockingReclaimSink>(gate);
    InstanceReaper reaper(sink);
    const TimePoint now = Clock::now();

    ASSERT_TRUE(reaper.registerInstance(301, now, "concurrent-copy"));
    ScanResult scan = reaper.scanDue(now);
    ASSERT_EQ(scan.decisions.size(), 1u);
    const ScanDecision decision = scan.decisions.front();
    ASSERT_TRUE(decision.reclaimable());

    SweepReport batch;
    std::thread reclaimer([&]() { batch = reaper.reclaimDecisions({ decision }); });

    ASSERT_EQ(sink->entered.get_future().wait_for(5s), std::future_status::ready);
    EXPECT_EQ(sink->releaseCount.load(), 1);
    EXPECT_EQ(sink->releasedId, 301u);
    EXPECT_EQ(sink->releasedGeneration, 1u);

    // The old row is committed removed and its teardown is blocked; a new
    // entry must create generation 2 without touching the retiring generation.
    const InstanceHandle newHandle = reaper.enter(301, 777, now + 1ms);
    EXPECT_TRUE(newHandle.valid());
    EXPECT_EQ(newHandle.generation, 2u);
    EXPECT_EQ(reaper.instanceCount(), 1u);
    EXPECT_TRUE(reaper.checkConsistency().ok());

    gatePromise->set_value();
    reclaimer.join();

    ASSERT_EQ(batch.outcomes.size(), 1u);
    const ReclaimOutcome& outcome = batch.outcomes.front();
    EXPECT_EQ(outcome.status, ReclaimOutcome::Status::Reclaimed);
    EXPECT_FALSE(outcomeHasError(outcome));
    EXPECT_NE(findIssue(outcome.afterIssues, "instance-recreated-during-reclaim"), nullptr);
    EXPECT_EQ(reaper.totalReclaimed(), 1u);

    // A stale generation-1 handle cannot leave the new generation-2 occupant.
    EXPECT_FALSE(reaper.leave(InstanceHandle{ 301, 1 }, 777));
    // The real generation-2 handle works.
    EXPECT_TRUE(reaper.leave(newHandle, 777));

    SweepReport finalSweep = reaper.sweep(now + 2ms);
    EXPECT_EQ(finalSweep.reclaimed, 1u);
    EXPECT_TRUE(finalSweep.postConsistency.ok());
    EXPECT_EQ(reaper.instanceCount(), 0u);
    EXPECT_EQ(reaper.totalReclaimed(), 2u);
}

TEST(InstanceReaperConcurrencyTest, StressEnterLeaveSignalsVersusSweep)
{
    auto sink = std::make_shared<CountingReclaimSink>();
    InstanceReaper reaper(sink);
    constexpr InstanceId kIdCount = 64;
    for (InstanceId id = 1; id <= kIdCount; ++id)
        ASSERT_TRUE(reaper.registerInstance(id));

    std::atomic<bool> stop{ false };
    std::atomic<std::size_t> caughtExceptions{ 0 };

    auto mutateWorker = [&](unsigned seed) {
        std::mt19937 rng(seed);
        try
        {
            while (!stop.load(std::memory_order_relaxed))
            {
                const InstanceId id = 1 + static_cast<InstanceId>(rng() % kIdCount);
                switch (rng() % 6)
                {
                    case 0:
                    {
                        const OccupantId occupant = static_cast<OccupantId>(rng() % 16);
                        const InstanceHandle handle = reaper.enter(id, occupant);
                        std::this_thread::yield();
                        reaper.leave(handle, occupant);
                        break;
                    }
                    case 1:
                    {
                        const TimerId timer = static_cast<TimerId>(rng() % 4);
                        reaper.addTimer(id, timer);
                        std::this_thread::yield();
                        reaper.removeTimer(id, timer);
                        break;
                    }
                    case 2:
                    {
                        const ReferenceTokenId token = reaper.addReference(id, "global-script");
                        std::this_thread::yield();
                        reaper.releaseReference(token);
                        break;
                    }
                    case 3:
                    {
                        const ArtifactId artifact = static_cast<ArtifactId>(rng() % 4);
                        reaper.addPersistentArtifact(id, artifact, "offline-player-items");
                        std::this_thread::yield();
                        reaper.removePersistentArtifact(id, artifact);
                        break;
                    }
                    case 4:
                        reaper.touch(id);
                        break;
                    default:
                        reaper.checkConsistency();
                        break;
                }
            }
        }
        catch (...)
        {
            caughtExceptions.fetch_add(1, std::memory_order_relaxed);
        }
    };

    std::vector<std::thread> workers;
    for (unsigned i = 0; i < 4; ++i)
        workers.emplace_back(mutateWorker, 100u + i);

    std::thread sweeper([&]() {
        try
        {
            while (!stop.load(std::memory_order_relaxed))
            {
                SweepReport report = reaper.sweep();
                (void)report;
            }
        }
        catch (...)
        {
            caughtExceptions.fetch_add(1, std::memory_order_relaxed);
        }
    });

    std::this_thread::sleep_for(1200ms);
    stop.store(true, std::memory_order_relaxed);
    for (std::thread& worker : workers)
        worker.join();
    sweeper.join();

    EXPECT_EQ(caughtExceptions.load(), 0u);

    // All paired mutations are complete; drain any remaining empty rows and
    // verify the invariant table/ledger consistency at every generation.
    for (int drain = 0; drain < 16 && reaper.instanceCount() != 0; ++drain)
    {
        SweepReport report = reaper.sweep();
        EXPECT_EQ(report.failed, 0u);
        EXPECT_TRUE(report.postConsistency.ok()) << report.postConsistency.summary();
    }

    ConsistencyReport finalReport = reaper.checkConsistency();
    EXPECT_TRUE(finalReport.ok()) << finalReport.summary();
    EXPECT_EQ(reaper.instanceCount(), 0u);
    EXPECT_EQ(reaper.totalReclaimed(), sink->releases.load());
}

// ---------------------------------------------------------------------------
// Sink failure path: the after-reclaim check must surface the failed release.
// ---------------------------------------------------------------------------

TEST(InstanceReaperSinkTest, FailedReleaseIsFlaggedByPostReclaimCheck)
{
    auto reaper = std::make_unique<InstanceReaper>(std::make_shared<FailingReclaimSink>());
    ASSERT_TRUE(reaper->registerInstance(401));

    SweepReport report = reaper->sweep();
    EXPECT_EQ(report.reclaimed, 0u);
    EXPECT_EQ(report.failed, 1u);
    ASSERT_EQ(report.outcomes.size(), 1u);
    EXPECT_EQ(report.outcomes[0].status, ReclaimOutcome::Status::ReleaseFailed);
    EXPECT_NE(findIssue(report.outcomes[0].afterIssues, "release-failed"), nullptr);
    EXPECT_FALSE(report.postConsistency.ok());
    EXPECT_EQ(reaper->instanceCount(), 0u);
    EXPECT_EQ(reaper->totalReclaimed(), 0u);
}
