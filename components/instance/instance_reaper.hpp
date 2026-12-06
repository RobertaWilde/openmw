#ifndef OPENMW_COMPONENTS_INSTANCE_INSTANCE_REAPER_HPP
#define OPENMW_COMPONENTS_INSTANCE_INSTANCE_REAPER_HPP

#include "instance_consistency.hpp"

#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace Instance
{
    /// Outcome of reclaiming a single scan decision.
    struct ReclaimOutcome
    {
        enum class Status
        {
            Reclaimed, ///< row committed, sink released, post-check clean
            Skipped, ///< a liveness signal appeared / state changed after scan
            ValidationFailed, ///< pre-reclaim consistency check failed
            ReleaseFailed, ///< the sink reported a teardown error or post-check failed
            AlreadyAbsent, ///< another sweep/thread already removed the row
        };

        Status status = Status::Skipped;
        InstanceId id = 0;
        Generation generation = 0;
        std::string skipReason;
        ReleaseResult release;
        std::vector<ConsistencyIssue> beforeIssues;
        std::vector<ConsistencyIssue> afterIssues;

        bool reclaimed() const noexcept { return status == Status::Reclaimed; }
    };

    /// Aggregated result of one sweep (or one explicit decision batch).
    struct SweepReport
    {
        std::size_t scanned = 0;
        std::size_t eligible = 0;
        std::size_t reclaimed = 0;
        std::size_t skipped = 0;
        std::size_t failed = 0;
        bool abortedOnInconsistency = false;

        Duration scanDuration = Duration::zero();
        Duration sweepDuration = Duration::zero();

        ConsistencyReport preConsistency;
        ConsistencyReport postConsistency;
        std::vector<ReclaimOutcome> outcomes;

        bool consistencyHealthy() const { return preConsistency.ok() && postConsistency.ok(); }

        /// True when the measured table scan met the 50 ms / 10 000 rows gate.
        bool scanMetPerformanceBudget() const
        {
            return scanDuration <= std::chrono::milliseconds(kScanBudgetMilliseconds);
        }
    };

    /// Sink adapter using a callable, convenient for engine wiring and tests.
    class FunctionReclaimSink : public IInstanceReclaimSink
    {
    public:
        using Function = std::function<ReleaseResult(const ReclaimReceipt&)>;

        explicit FunctionReclaimSink(Function function)
            : mFunction(std::move(function))
        {
        }

        ReleaseResult release(const ReclaimReceipt& receipt) override
        {
            if (!mFunction)
                return ReleaseResult::success();
            return mFunction(receipt);
        }

    private:
        Function mFunction;
    };

    /// Lifecycle manager for game instances (dungeon/cell copies).
    ///
    /// The manager owns the required "instance - reference - last-active -
    /// persistent flag" table (`InstanceTable`) together with the authoritative
    /// signal ledger (`InstanceSignalLedger`). Every state mutation and every
    /// reclaim decision is serialized by one mutex; the expensive engine
    /// teardown sink runs outside the lock after the row has been committed as
    /// removed and is fenced by the instance generation.
    ///
    /// Reclamation rule (all simultaneously true):
    ///   1. no occupants            (`occupantCount == 0`, 无人)
    ///   2. no live timers          (`timerCount == 0`, 无计时器)
    ///   3. no persistent state     (`persistent == false`, 无持久状态)
    /// plus the table reference gate (`referenceCount == 0`, global scripts and
    /// other holders) and the optional idle grace based on `lastActive`.
    ///
    /// The scan is a single contiguous pass over the table and is timed
    /// independently so the 10 000-instance / 50 ms budget is measurable.
    class InstanceReaper
    {
    public:
        explicit InstanceReaper(
            std::shared_ptr<IInstanceReclaimSink> sink = nullptr, SweepConfig config = SweepConfig{});

        InstanceReaper(const InstanceReaper&) = delete;
        InstanceReaper& operator=(const InstanceReaper&) = delete;

        // ---- Table registration ---------------------------------------------
        /// Registers an empty instance row. Returns false if the id exists.
        bool registerInstance(InstanceId id, TimePoint now = Clock::now(), std::string label = {});
        /// Removes a row without going through reclamation (engine shutdown).
        bool unregisterInstance(InstanceId id);

        // ---- Liveness signals ------------------------------------------------
        /// Records an occupant entering the instance. Creates the row (new
        /// generation) if it was reclaimed earlier, which makes the
        /// reclaim/enter race linearizable.
        InstanceHandle enter(InstanceId id, OccupantId occupant, TimePoint now = Clock::now());
        /// Records an occupant leaving. A stale generation handle (instance was
        /// reclaimed and recreated) is rejected.
        bool leave(const InstanceHandle& handle, OccupantId occupant);

        bool addTimer(InstanceId id, TimerId timer);
        bool removeTimer(InstanceId id, TimerId timer);

        /// Adds an external reference (e.g. a global script holding the
        /// instance). Returns the opaque token (0 when the instance is unknown).
        ReferenceTokenId addReference(InstanceId id, std::string owner = {});
        /// Releases a reference token. Returns false for an unknown token.
        bool releaseReference(ReferenceTokenId token);

        /// Attaches a persistent artifact (offline player items, saved loot, ...)
        /// which sets the persistent flag until the last artifact is removed.
        bool addPersistentArtifact(InstanceId id, ArtifactId artifact, std::string owner = {});
        bool removePersistentArtifact(InstanceId id, ArtifactId artifact);
        /// Explicit persistent marker for engine-owned persistent state.
        void setPersistent(InstanceId id, bool persistent);

        /// Updates the last-active column.
        void touch(InstanceId id, TimePoint now = Clock::now());

        // ---- Scan and reclaim -----------------------------------------------
        /// Performs the table-driven survival judgment without mutating the
        /// table. The returned `ScanResult::scanDuration` is the gated metric.
        ScanResult scanDue(TimePoint now = Clock::now()) const;

        /// Re-validates and reclaims the given scan decisions. This is the
        /// phase entry point used when the caller wants to interleave mutations
        /// between scan and reclaim (or to drive tests deterministically).
        SweepReport reclaimDecisions(const std::vector<ScanDecision>& decisions);

        /// Full sweep: pre-reclaim consistency check -> timed scan -> reclaim
        /// eligible rows with per-instance checks -> post-reclaim consistency.
        SweepReport sweep(TimePoint now = Clock::now());

        // ---- Observability and validation ------------------------------------
        ConsistencyReport checkConsistency() const;
        std::vector<ReclaimReceipt> reclaimHistory() const;

        std::size_t instanceCount() const;
        std::size_t totalReclaimed() const;

        const SweepConfig& config() const { return m_config; }
        void setConfig(SweepConfig config) { m_config = config; }

    private:
        ReclaimOutcome reclaimOne(const ScanDecision& decision);
        void bumpRevision(InstanceRecord& row);

        static constexpr std::size_t kMaxHistory = 1024;

        mutable std::mutex m_mutex;
        InstanceTable m_table;
        InstanceSignalLedger m_signals;
        std::shared_ptr<IInstanceReclaimSink> m_sink;
        SweepConfig m_config;

        /// Latest generation ever assigned per id; survives row removal so that
        /// a re-entry allocates the next generation.
        std::unordered_map<InstanceId, Generation> m_generations;

        std::deque<ReclaimReceipt> m_history;
        std::size_t m_totalReclaimed = 0;
    };
}

#endif
