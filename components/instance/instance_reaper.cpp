#include "instance_reaper.hpp"

#include <exception>
#include <string>
#include <utility>

namespace Instance
{
    InstanceReaper::InstanceReaper(std::shared_ptr<IInstanceReclaimSink> sink, SweepConfig config)
        : m_sink(std::move(sink))
        , m_config(config)
    {
    }

    void InstanceReaper::bumpRevision(InstanceRecord& row)
    {
        ++row.revision;
    }

    bool InstanceReaper::registerInstance(InstanceId id, TimePoint now, std::string label)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_table.find(id) != nullptr)
            return false;

        InstanceRecord record;
        record.id = id;
        record.generation = 1;
        record.revision = 0;
        record.createdAt = now;
        record.lastActive = now;
        record.label = std::move(label);

        if (!m_table.insert(record))
            return false;

        m_generations[id] = 1;
        return true;
    }

    bool InstanceReaper::unregisterInstance(InstanceId id)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_table.erase(id))
            return false;
        m_signals.eraseInstance(id);
        m_generations.erase(id);
        return true;
    }

    InstanceHandle InstanceReaper::enter(InstanceId id, OccupantId occupant, TimePoint now)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        InstanceRecord* row = m_table.find(id);

        if (row == nullptr)
        {
            Generation nextGeneration = 1;
            const auto generationIt = m_generations.find(id);
            if (generationIt != m_generations.end())
                nextGeneration = generationIt->second + 1;
            m_generations[id] = nextGeneration;

            InstanceRecord record;
            record.id = id;
            record.generation = nextGeneration;
            record.createdAt = now;
            record.lastActive = now;
            m_table.insert(record);

            m_signals.addOccupant(id, occupant);
            row = m_table.find(id);
            m_signals.syncRecord(*row);
            bumpRevision(*row);
            return InstanceHandle{ id, nextGeneration };
        }

        m_signals.addOccupant(id, occupant);
        m_signals.syncRecord(*row);
        row->lastActive = now;
        bumpRevision(*row);
        return InstanceHandle{ id, row->generation };
    }

    bool InstanceReaper::leave(const InstanceHandle& handle, OccupantId occupant)
    {
        if (!handle.valid())
            return false;

        std::lock_guard<std::mutex> lock(m_mutex);
        InstanceRecord* row = m_table.find(handle.id);
        if (row == nullptr || row->generation != handle.generation)
            return false;

        if (!m_signals.removeOccupant(handle.id, occupant))
            return false;

        m_signals.syncRecord(*row);
        bumpRevision(*row);
        return true;
    }

    bool InstanceReaper::addTimer(InstanceId id, TimerId timer)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        InstanceRecord* row = m_table.find(id);
        if (row == nullptr)
            return false;

        if (!m_signals.addTimer(id, timer))
            return false;

        m_signals.syncRecord(*row);
        bumpRevision(*row);
        return true;
    }

    bool InstanceReaper::removeTimer(InstanceId id, TimerId timer)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        InstanceRecord* row = m_table.find(id);
        if (row == nullptr)
            return false;

        if (!m_signals.removeTimer(id, timer))
            return false;

        m_signals.syncRecord(*row);
        bumpRevision(*row);
        return true;
    }

    ReferenceTokenId InstanceReaper::addReference(InstanceId id, std::string owner)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        InstanceRecord* row = m_table.find(id);
        if (row == nullptr)
            return 0;

        const ReferenceTokenId token = m_signals.addReference(id, std::move(owner));
        m_signals.syncRecord(*row);
        bumpRevision(*row);
        return token;
    }

    bool InstanceReaper::releaseReference(ReferenceTokenId token)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const InstanceId id = m_signals.removeReference(token);
        if (id == 0)
            return false;

        InstanceRecord* row = m_table.find(id);
        if (row != nullptr)
        {
            m_signals.syncRecord(*row);
            bumpRevision(*row);
        }
        return true;
    }

    bool InstanceReaper::addPersistentArtifact(InstanceId id, ArtifactId artifact, std::string owner)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        InstanceRecord* row = m_table.find(id);
        if (row == nullptr)
            return false;

        if (!m_signals.addPersistentArtifact(id, artifact, std::move(owner)))
            return false;

        m_signals.syncRecord(*row);
        bumpRevision(*row);
        return true;
    }

    bool InstanceReaper::removePersistentArtifact(InstanceId id, ArtifactId artifact)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        InstanceRecord* row = m_table.find(id);
        if (row == nullptr)
            return false;

        if (!m_signals.removePersistentArtifact(id, artifact))
            return false;

        m_signals.syncRecord(*row);
        bumpRevision(*row);
        return true;
    }

    void InstanceReaper::setPersistent(InstanceId id, bool persistent)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_signals.setPersistentPin(id, persistent);
        InstanceRecord* row = m_table.find(id);
        if (row != nullptr)
        {
            m_signals.syncRecord(*row);
            bumpRevision(*row);
        }
    }

    void InstanceReaper::touch(InstanceId id, TimePoint now)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        InstanceRecord* row = m_table.find(id);
        if (row == nullptr)
            return;
        row->lastActive = now;
        bumpRevision(*row);
    }

    ScanResult InstanceReaper::scanDue(TimePoint now) const
    {
        ScanResult result;

        std::lock_guard<std::mutex> lock(m_mutex);
        result.scanned = m_table.size();
        result.decisions.reserve(m_table.size());

        const auto scanStart = Clock::now();
        for (const InstanceRecord& row : m_table.rows())
        {
            ScanDecision decision;
            decision.id = row.id;
            decision.generation = row.generation;
            decision.revision = row.revision;
            decision.lastActive = row.lastActive;

            KeepAlive blocking = KeepAlive::None;
            if (row.occupantCount != 0)
                blocking |= KeepAlive::Occupants;
            if (row.timerCount != 0)
                blocking |= KeepAlive::Timers;
            if (row.referenceCount != 0)
                blocking |= KeepAlive::References;
            if (row.persistent)
                blocking |= KeepAlive::PersistentState;
            if (m_config.idleGrace != Duration::zero() && now - row.lastActive < m_config.idleGrace)
                blocking |= KeepAlive::IdleGrace;

            decision.blocking = blocking;
            result.decisions.push_back(decision);
        }
        result.scanDuration = Clock::now() - scanStart;

        return result;
    }

    ReclaimOutcome InstanceReaper::reclaimOne(const ScanDecision& decision)
    {
        ReclaimOutcome outcome;
        outcome.id = decision.id;
        outcome.generation = decision.generation;

        ReclaimReceipt receipt;
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            // Re-fetch the live row and re-judge under the lock: the scan is
            // only a snapshot and an enter/timer/reference/persistent change
            // may have happened in between.
            const InstanceRecord* row = m_table.find(decision.id);
            if (row == nullptr)
            {
                outcome.status = ReclaimOutcome::Status::AlreadyAbsent;
                outcome.skipReason = "instance row is no longer in the table";
                return outcome;
            }

            const ValidationResult preCheck
                = InstanceConsistencyChecker::validateBeforeReclaim(*row, m_signals, Clock::now(), m_config.idleGrace);
            outcome.beforeIssues = preCheck.issues;
            outcome.generation = row->generation;

            if (!preCheck.ok)
            {
                outcome.status = ReclaimOutcome::Status::ValidationFailed;
                outcome.skipReason = "pre-reclaim judgment rejected the candidate";
                return outcome;
            }

            receipt.id = row->id;
            receipt.generation = row->generation;
            receipt.revision = row->revision;
            receipt.createdAt = row->createdAt;
            receipt.lastActive = row->lastActive;
            receipt.reclaimedAt = Clock::now();
            receipt.label = row->label;
            receipt.reason = "no occupants, no timers and no persistent state; no external references";

            // Commit the logical reclamation atomically with the judgment:
            // remove the table row and its signal registries. The generation map
            // is intentionally retained so a concurrent re-entry gets a new
            // generation and stale handles are rejected.
            m_table.erase(receipt.id);
            m_signals.eraseInstance(receipt.id);
        }

        // Release the engine resources outside the table lock; the sink must
        // not call back into the reaper in a way that requires this lock. A
        // throwing teardown is converted into a failed release so the
        // post-reclaim check can record it instead of aborting the sweep.
        ReleaseResult release;
        try
        {
            release = m_sink != nullptr ? m_sink->release(receipt) : ReleaseResult::success();
        }
        catch (const std::exception& exception)
        {
            release = ReleaseResult::failure(std::string("reclaim sink threw: ") + exception.what());
        }
        catch (...)
        {
            release = ReleaseResult::failure("reclaim sink threw an unknown exception");
        }
        outcome.release = release;

        std::lock_guard<std::mutex> lock(m_mutex);
        const ConsistencyReport postCheck = InstanceConsistencyChecker::validateAfterReclaim(receipt, m_table, release);
        outcome.afterIssues = postCheck.issues;

        if (m_history.size() == kMaxHistory)
            m_history.pop_front();
        m_history.push_back(receipt);

        if (release.ok && postCheck.ok())
        {
            outcome.status = ReclaimOutcome::Status::Reclaimed;
            ++m_totalReclaimed;
        }
        else
        {
            outcome.status = ReclaimOutcome::Status::ReleaseFailed;
        }

        return outcome;
    }

    SweepReport InstanceReaper::reclaimDecisions(const std::vector<ScanDecision>& decisions)
    {
        SweepReport report;
        report.outcomes.reserve(decisions.size());

        for (const ScanDecision& decision : decisions)
        {
            ReclaimOutcome outcome = reclaimOne(decision);
            switch (outcome.status)
            {
                case ReclaimOutcome::Status::Reclaimed:
                    ++report.reclaimed;
                    break;
                case ReclaimOutcome::Status::Skipped:
                case ReclaimOutcome::Status::AlreadyAbsent:
                    ++report.skipped;
                    break;
                case ReclaimOutcome::Status::ValidationFailed:
                case ReclaimOutcome::Status::ReleaseFailed:
                    ++report.failed;
                    break;
            }
            report.outcomes.push_back(std::move(outcome));
        }

        return report;
    }

    SweepReport InstanceReaper::sweep(TimePoint now)
    {
        SweepReport report;
        const auto sweepStart = Clock::now();

        if (m_config.runPreConsistencyCheck)
            report.preConsistency = checkConsistency();

        if (!report.preConsistency.ok())
        {
            // Never reclaim from an inconsistent ledger.
            report.abortedOnInconsistency = true;
            report.sweepDuration = Clock::now() - sweepStart;
            return report;
        }

        const ScanResult scan = scanDue(now);
        report.scanned = scan.scanned;
        report.scanDuration = scan.scanDuration;

        std::vector<ScanDecision> eligible;
        eligible.reserve(scan.decisions.size());
        for (const ScanDecision& decision : scan.decisions)
        {
            if (decision.reclaimable())
                eligible.push_back(decision);
        }
        report.eligible = eligible.size();

        SweepReport batch = reclaimDecisions(eligible);
        report.outcomes = std::move(batch.outcomes);
        report.reclaimed = batch.reclaimed;
        report.skipped = batch.skipped;
        report.failed = batch.failed;

        if (m_config.runPostConsistencyCheck)
        {
            report.postConsistency = checkConsistency();
            // Fold the per-instance post-reclaim checks (commit visibility,
            // sink release, generation fencing) into the sweep-level report.
            for (const ReclaimOutcome& outcome : report.outcomes)
            {
                for (ConsistencyIssue issue : outcome.afterIssues)
                    report.postConsistency.issues.push_back(std::move(issue));
            }
        }

        report.sweepDuration = Clock::now() - sweepStart;
        return report;
    }

    ConsistencyReport InstanceReaper::checkConsistency() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return InstanceConsistencyChecker::checkTable(m_table, m_signals);
    }

    std::vector<ReclaimReceipt> InstanceReaper::reclaimHistory() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return std::vector<ReclaimReceipt>(m_history.begin(), m_history.end());
    }

    std::size_t InstanceReaper::instanceCount() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_table.size();
    }

    std::size_t InstanceReaper::totalReclaimed() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_totalReclaimed;
    }
}
