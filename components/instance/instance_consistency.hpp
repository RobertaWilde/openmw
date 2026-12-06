#ifndef OPENMW_COMPONENTS_INSTANCE_INSTANCE_CONSISTENCY_HPP
#define OPENMW_COMPONENTS_INSTANCE_INSTANCE_CONSISTENCY_HPP

#include "instance_signals.hpp"

namespace Instance
{
    /// Consistency checks for the instance table and its authoritative signal
    /// ledger.
    ///
    /// - `checkTable` validates the whole table/ledger invariant set and is
    ///   run by the reaper before and after every sweep.
    /// - `validateBeforeReclaim` re-judges one candidate against the live
    ///   ledger under the table lock, immediately before the row is committed
    ///   for removal.
    /// - `validateAfterReclaim` verifies the commit and the sink release.
    class InstanceConsistencyChecker
    {
    public:
        static ConsistencyReport checkTable(const InstanceTable& table, const InstanceSignalLedger& signals);

        static ValidationResult validateBeforeReclaim(
            const InstanceRecord& row, const InstanceSignalLedger& signals, TimePoint now, Duration idleGrace);

        static ConsistencyReport validateAfterReclaim(
            const ReclaimReceipt& receipt, const InstanceTable& table, const ReleaseResult& release);
    };
}

#endif
