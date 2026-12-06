#ifndef OPENMW_COMPONENTS_INSTANCE_INSTANCE_TYPES_HPP
#define OPENMW_COMPONENTS_INSTANCE_INSTANCE_TYPES_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Instance
{
    /// Opaque identifier of a game instance (for example a dynamically created
    /// dungeon/cell copy). Zero is never a valid id.
    using InstanceId = std::uint64_t;

    /// Monotonic generation of an instance id. Every logical reclamation that
    /// removes the table row and a later re-entry creates a new generation, so
    /// stale handles from a reclaimed instance can never touch the new one.
    using Generation = std::uint64_t;

    /// Identifier of an occupant (player, NPC or any resident actor).
    using OccupantId = std::uint64_t;

    /// Identifier of a timer registered inside an instance (script timer,
    /// scheduled event, respawn clock, ...).
    using TimerId = std::uint64_t;

    /// Token returned for an external reference (for example a global script
    /// holding the instance).
    using ReferenceTokenId = std::uint64_t;

    /// Identifier of a persistent artifact stored in an instance (items of
    /// offline players, saved containers, quest state, ...).
    using ArtifactId = std::uint64_t;

    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    using Duration = Clock::duration;

    /// Performance gate from the task specification: scanning 10 000 instance
    /// rows for reclamation must stay below this budget.
    constexpr std::size_t kScanBudgetMilliseconds = 50;

    /// A generation-checked handle returned by `InstanceReaper::enter`.
    struct InstanceHandle
    {
        InstanceId id = 0;
        Generation generation = 0;

        constexpr bool valid() const noexcept { return id != 0 && generation != 0; }
    };

    /// Reasons that keep an instance alive. The reclamation rule requires the
    /// three task conditions to hold at the same time: no occupants, no timers
    /// and no persistent state. External references (global scripts) and an
    /// optional idle grace period are additional safety gates recorded in the
    /// instance table.
    enum class KeepAlive : std::uint32_t
    {
        None = 0,
        Occupants = 1u << 0, ///< 有人：instance has residents
        Timers = 1u << 1, ///< 有计时器：instance has live timers
        References = 1u << 2, ///< 引用：external holder (global script, ...)
        PersistentState = 1u << 3, ///< 持久标记：persistent state (offline items, ...)
        IdleGrace = 1u << 4, ///< last activity is inside the configured grace window
    };

    constexpr KeepAlive operator|(KeepAlive lhs, KeepAlive rhs) noexcept
    {
        return static_cast<KeepAlive>(static_cast<std::uint32_t>(lhs) | static_cast<std::uint32_t>(rhs));
    }

    constexpr KeepAlive operator&(KeepAlive lhs, KeepAlive rhs) noexcept
    {
        return static_cast<KeepAlive>(static_cast<std::uint32_t>(lhs) & static_cast<std::uint32_t>(rhs));
    }

    constexpr KeepAlive operator~(KeepAlive value) noexcept
    {
        return static_cast<KeepAlive>(~static_cast<std::uint32_t>(value));
    }

    inline KeepAlive& operator|=(KeepAlive& lhs, KeepAlive rhs) noexcept
    {
        lhs = lhs | rhs;
        return lhs;
    }

    constexpr bool hasKeepAlive(KeepAlive flags, KeepAlive flag) noexcept
    {
        return (static_cast<std::uint32_t>(flags) & static_cast<std::uint32_t>(flag)) != 0;
    }

    constexpr bool isReclaimableFlags(KeepAlive flags) noexcept
    {
        return flags == KeepAlive::None;
    }

    inline const char* keepAliveFlagName(KeepAlive flag)
    {
        switch (flag)
        {
            case KeepAlive::Occupants:
                return "occupants";
            case KeepAlive::Timers:
                return "timers";
            case KeepAlive::References:
                return "references";
            case KeepAlive::PersistentState:
                return "persistent-state";
            case KeepAlive::IdleGrace:
                return "idle-grace";
            case KeepAlive::None:
                return "none";
        }
        return "unknown";
    }

    /// Result of releasing the resources backing a reclaimed instance.
    struct ReleaseResult
    {
        bool ok = true;
        std::string error;

        static ReleaseResult success() { return ReleaseResult{}; }

        static ReleaseResult failure(std::string message)
        {
            ReleaseResult result;
            result.ok = false;
            result.error = std::move(message);
            return result;
        }
    };

    /// Seam between the lifecycle subsystem and the engine-specific teardown
    /// (unloading the cell/copy, destroying objects, ...). Called after the
    /// table row has been committed as removed, outside the table lock, so the
    /// sink may safely touch the rest of the engine.
    class IInstanceReclaimSink
    {
    public:
        virtual ~IInstanceReclaimSink() = default;

        virtual ReleaseResult release(const struct ReclaimReceipt& receipt) = 0;
    };

    /// Immutable record of one committed reclamation, used by the post-check
    /// and the audit history.
    struct ReclaimReceipt
    {
        InstanceId id = 0;
        Generation generation = 0;
        std::uint64_t revision = 0;
        TimePoint createdAt{};
        TimePoint lastActive{};
        TimePoint reclaimedAt{};
        std::string label;
        std::string reason;
    };

    struct ConsistencyIssue
    {
        enum class Severity : std::uint8_t
        {
            Error,
            Warning,
        };

        Severity severity = Severity::Error;
        std::string code;
        InstanceId instanceId = 0;
        std::string message;

        bool isError() const noexcept { return severity == Severity::Error; }
    };

    struct ConsistencyReport
    {
        std::size_t rowsChecked = 0;
        std::vector<ConsistencyIssue> issues;

        bool ok() const
        {
            for (const ConsistencyIssue& issue : issues)
            {
                if (issue.isError())
                    return false;
            }
            return true;
        }

        std::size_t errorCount() const
        {
            std::size_t count = 0;
            for (const ConsistencyIssue& issue : issues)
            {
                if (issue.isError())
                    ++count;
            }
            return count;
        }

        std::string summary() const;
    };

    /// Outcome of validating one candidate immediately before reclamation.
    struct ValidationResult
    {
        bool ok = false;
        KeepAlive blocking = KeepAlive::None;
        std::vector<ConsistencyIssue> issues;
    };

    /// Tunables for a sweep. `idleGrace` defaults to zero, meaning the three
    /// liveness conditions alone decide reclaimability; a positive grace makes
    /// `lastActive` participate in the judgment.
    struct SweepConfig
    {
        Duration idleGrace = Duration::zero();
        bool runPreConsistencyCheck = true;
        bool runPostConsistencyCheck = true;
    };

    /// One row of the scan result: the judgment made against the table before
    /// any reclamation action.
    struct ScanDecision
    {
        InstanceId id = 0;
        Generation generation = 0;
        std::uint64_t revision = 0;
        KeepAlive blocking = KeepAlive::None;
        TimePoint lastActive{};

        bool reclaimable() const noexcept { return isReclaimableFlags(blocking); }
    };

    struct ScanResult
    {
        std::size_t scanned = 0;
        std::vector<ScanDecision> decisions;
        Duration scanDuration = Duration::zero();

        /// The measured table scan meets the 10 000-instance / 50 ms gate.
        bool meetsPerformanceBudget() const
        {
            return std::chrono::duration_cast<std::chrono::milliseconds>(scanDuration).count()
                <= static_cast<std::int64_t>(kScanBudgetMilliseconds);
        }

        std::int64_t scanMicroseconds() const
        {
            return std::chrono::duration_cast<std::chrono::microseconds>(scanDuration).count();
        }
    };
}

#endif
