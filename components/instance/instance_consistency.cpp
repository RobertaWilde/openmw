#include "instance_consistency.hpp"

#include <sstream>
#include <utility>

namespace Instance
{
    std::string ConsistencyReport::summary() const
    {
        std::size_t warnings = 0;
        for (const ConsistencyIssue& issue : issues)
        {
            if (!issue.isError())
                ++warnings;
        }

        std::ostringstream stream;
        stream << rowsChecked << " row(s) checked, " << errorCount() << " error(s), " << warnings << " warning(s)";
        return stream.str();
    }

    namespace
    {
        void addError(ConsistencyReport& report, std::string code, InstanceId id, std::string message)
        {
            report.issues.push_back(
                ConsistencyIssue{ ConsistencyIssue::Severity::Error, std::move(code), id, std::move(message) });
        }

        void addWarning(ConsistencyReport& report, std::string code, InstanceId id, std::string message)
        {
            report.issues.push_back(
                ConsistencyIssue{ ConsistencyIssue::Severity::Warning, std::move(code), id, std::move(message) });
        }
    }

    ConsistencyReport InstanceConsistencyChecker::checkTable(
        const InstanceTable& table, const InstanceSignalLedger& signals)
    {
        ConsistencyReport report;
        report.rowsChecked = table.size();

        // ---- Table index must be a faithful bidirectional view of the rows. ----
        if (table.index().size() != table.rows().size())
        {
            addError(report, "table-index-size", 0,
                "index has " + std::to_string(table.index().size()) + " entries but table has "
                    + std::to_string(table.rows().size()) + " rows");
        }

        for (const auto& [id, position] : table.index())
        {
            if (position >= table.rows().size())
            {
                addError(report, "table-index-position", id, "index points at out-of-range row position");
                continue;
            }
            if (table.rows()[position].id != id)
            {
                addError(report, "table-index-mismatch", id, "index id does not match the row at its position");
            }
        }

        // ---- Each row's counters/flag must match the authoritative ledger. ----
        for (const InstanceRecord& row : table.rows())
        {
            if (row.id == 0)
                addError(report, "invalid-instance-id", 0, "table contains a row with id 0");
            if (row.generation == 0)
                addError(report, "invalid-generation", row.id, "table row has generation 0");
            if (row.lastActive == TimePoint{})
                addError(report, "missing-last-active", row.id, "table row has no last-active timestamp");

            if (row.occupantCount != signals.occupantCount(row.id))
            {
                addError(report, "occupant-count-mismatch", row.id,
                    "table reports " + std::to_string(row.occupantCount) + " occupants but ledger has "
                        + std::to_string(signals.occupantCount(row.id)));
            }
            if (row.timerCount != signals.timerCount(row.id))
            {
                addError(report, "timer-count-mismatch", row.id,
                    "table reports " + std::to_string(row.timerCount) + " timers but ledger has "
                        + std::to_string(signals.timerCount(row.id)));
            }
            if (row.referenceCount != signals.referenceCount(row.id))
            {
                addError(report, "reference-count-mismatch", row.id,
                    "table reports " + std::to_string(row.referenceCount) + " references but ledger has "
                        + std::to_string(signals.referenceCount(row.id)));
            }
            if (row.persistent != signals.isPersistent(row.id))
            {
                addError(report, "persistent-flag-mismatch", row.id,
                    "table persistent flag disagrees with the persistent-state ledger");
            }
        }

        // ---- No signal entries may survive for a missing table row. ----
        auto checkOrphanMap = [&](const auto& map, const char* code) {
            for (const auto& [id, entries] : map)
            {
                if (!entries.empty() && table.find(id) == nullptr)
                    addError(report, code, id, "signal ledger contains entries for a missing table row");
            }
        };
        checkOrphanMap(signals.occupantMaps(), "orphan-occupants");
        checkOrphanMap(signals.timerMaps(), "orphan-timers");
        checkOrphanMap(signals.referenceMaps(), "orphan-references");
        checkOrphanMap(signals.artifactMaps(), "orphan-persistent-artifacts");
        for (const auto& [id, pinned] : signals.persistentPins())
        {
            if (pinned && table.find(id) == nullptr)
                addError(report, "orphan-persistent-pin", id, "persistent pin exists for a missing table row");
        }

        // ---- Reference token global map and per-instance sets agree. ----
        for (const auto& [token, info] : signals.references())
        {
            if (table.find(info.instance) == nullptr)
            {
                addError(report, "reference-orphan", info.instance,
                    "reference token " + std::to_string(token) + " points at a missing instance");
                continue;
            }
            if (signals.referenceTokens(info.instance).find(token) == signals.referenceTokens(info.instance).end())
            {
                addError(report, "reference-set-mismatch", info.instance,
                    "global reference token " + std::to_string(token) + " is absent from the instance reference set");
            }
        }
        for (const auto& [id, tokens] : signals.referenceMaps())
        {
            for (ReferenceTokenId token : tokens)
            {
                const ReferenceInfo* info = nullptr;
                const auto it = signals.references().find(token);
                if (it == signals.references().end())
                    addError(report, "reference-token-missing", id,
                        "instance references token " + std::to_string(token) + " without a global record");
                else
                    info = &it->second;
                if (info != nullptr && info->instance != id)
                    addError(report, "reference-owner-mismatch", id,
                        "reference token " + std::to_string(token) + " belongs to another instance");
            }
        }

        return report;
    }

    ValidationResult InstanceConsistencyChecker::validateBeforeReclaim(
        const InstanceRecord& row, const InstanceSignalLedger& signals, TimePoint now, Duration idleGrace)
    {
        ValidationResult result;

        if (row.occupantCount != signals.occupantCount(row.id))
        {
            result.issues.push_back(ConsistencyIssue{ ConsistencyIssue::Severity::Error, "occupant-count-mismatch",
                row.id, "pre-reclaim occupant count does not match the ledger" });
        }
        if (row.timerCount != signals.timerCount(row.id))
        {
            result.issues.push_back(ConsistencyIssue{ ConsistencyIssue::Severity::Error, "timer-count-mismatch", row.id,
                "pre-reclaim timer count does not match the ledger" });
        }
        if (row.referenceCount != signals.referenceCount(row.id))
        {
            result.issues.push_back(ConsistencyIssue{ ConsistencyIssue::Severity::Error, "reference-count-mismatch",
                row.id, "pre-reclaim reference count does not match the ledger" });
        }
        if (row.persistent != signals.isPersistent(row.id))
        {
            result.issues.push_back(ConsistencyIssue{ ConsistencyIssue::Severity::Error, "persistent-flag-mismatch",
                row.id, "pre-reclaim persistent flag does not match the ledger" });
        }

        if (row.occupantCount != 0)
            result.blocking |= KeepAlive::Occupants;
        if (row.timerCount != 0)
            result.blocking |= KeepAlive::Timers;
        if (row.referenceCount != 0)
            result.blocking |= KeepAlive::References;
        if (row.persistent)
            result.blocking |= KeepAlive::PersistentState;
        if (idleGrace != Duration::zero() && now - row.lastActive < idleGrace)
            result.blocking |= KeepAlive::IdleGrace;

        result.ok = result.issues.empty() && result.blocking == KeepAlive::None;
        return result;
    }

    ConsistencyReport InstanceConsistencyChecker::validateAfterReclaim(
        const ReclaimReceipt& receipt, const InstanceTable& table, const ReleaseResult& release)
    {
        ConsistencyReport report;
        report.rowsChecked = table.size();

        if (!release.ok)
        {
            addError(report, "release-failed", receipt.id,
                "resource sink failed to release generation " + std::to_string(receipt.generation) + ": "
                    + release.error);
        }

        const InstanceRecord* current = table.find(receipt.id);
        if (current != nullptr)
        {
            if (current->generation == receipt.generation)
            {
                addError(report, "reclaim-commit-not-visible", receipt.id,
                    "reclaimed generation " + std::to_string(receipt.generation) + " is still present in the table");
            }
            else if (current->generation < receipt.generation)
            {
                addError(report, "generation-rollback", receipt.id,
                    "table now reports older generation " + std::to_string(current->generation)
                        + " after reclaiming generation " + std::to_string(receipt.generation));
            }
            else
            {
                // A concurrent entry recreated the instance with a new generation while
                // the old generation's teardown was in flight. That is the expected
                // reclaim/entry interleaving and must not corrupt the new row.
                addWarning(report, "instance-recreated-during-reclaim", receipt.id,
                    "instance was re-entered as generation " + std::to_string(current->generation)
                        + " while generation " + std::to_string(receipt.generation) + " was reclaimed");
            }
        }

        return report;
    }
}
