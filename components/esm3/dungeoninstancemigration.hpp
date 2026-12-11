#ifndef ESM_DUNGEONINSTANCEMIGRATION_H
#define ESM_DUNGEONINSTANCEMIGRATION_H

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ESM
{
    struct DungeonProgress
    {
        std::uint32_t mLevel = 1;
        std::uint32_t mCheckpoint = 0;
        std::uint64_t mExperience = 0;
        bool mCompleted = false;
        std::map<std::string, std::uint64_t> mCounters;

        bool operator==(const DungeonProgress&) const = default;
    };

    struct DungeonDrop
    {
        std::string mDropId;
        std::string mItemId;
        std::string mOwner;
        std::int64_t mCount = 1;
        std::array<double, 3> mPosition{};

        bool operator==(const DungeonDrop&) const = default;
    };

    /// Complete state owned by one dungeon instance.
    ///
    /// Maps make the payload deterministic and make duplicate player/drop IDs
    /// impossible. `mRevision` is local bookkeeping and is intentionally not part
    /// of the conservation fingerprint.
    struct DungeonInstanceState
    {
        std::string mInstanceId;
        std::string mNodeId;
        std::uint64_t mRevision = 0;
        std::map<std::string, DungeonProgress> mProgress;
        std::map<std::string, DungeonDrop> mDrops;

        bool operator==(const DungeonInstanceState&) const = default;
    };

    std::optional<std::string> validateDungeonInstanceState(const DungeonInstanceState& state);

    /// Hashes only player progress and drops, never location or revision.
    std::uint64_t getDungeonConservationFingerprint(const DungeonInstanceState& state);

    struct DungeonMigrationTransaction
    {
        std::string mTransactionId;
        std::string mInstanceId;
        std::string mSourceNode;
        std::string mTargetNode;
        DungeonInstanceState mSnapshot;
        std::chrono::steady_clock::time_point mDeadline;
    };

    /// Two-phase migration sink.
    ///
    /// `prepare` only stages a target-side copy and must leave the source
    /// authoritative. `commit` makes the staged target authoritative. If any
    /// stage fails, `rollback` must restore the source and discard the staged
    /// target. `finalize` is called only after the coordinator has accepted the
    /// commit and may discard recovery data. The transaction snapshot is shared
    /// between phases and must remain unchanged. Implementations must support
    /// concurrent transactions for different instances.
    class DungeonInstanceMigrationTransport
    {
    public:
        virtual ~DungeonInstanceMigrationTransport() = default;

        virtual void prepare(const DungeonMigrationTransaction& transaction) = 0;
        virtual void commit(const DungeonMigrationTransaction& transaction) = 0;
        virtual void rollback(const DungeonMigrationTransaction& transaction) noexcept = 0;
        virtual void finalize(const DungeonMigrationTransaction&) noexcept {}
    };

    /// In-process transport useful for tests and as a reference implementation.
    class InMemoryDungeonMigrationTransport : public DungeonInstanceMigrationTransport
    {
    public:
        void prepare(const DungeonMigrationTransaction& transaction) override;
        void commit(const DungeonMigrationTransaction& transaction) override;
        void rollback(const DungeonMigrationTransaction& transaction) noexcept override;
        void finalize(const DungeonMigrationTransaction& transaction) noexcept override;

        bool hasInstance(std::string_view nodeId, std::string_view instanceId) const;
        std::optional<DungeonInstanceState> getInstance(std::string_view nodeId, std::string_view instanceId) const;
        std::size_t getStagedTransactionCount() const;

    private:
        mutable std::mutex mMutex;
        std::map<std::string, std::map<std::string, DungeonInstanceState>> mNodes;
        std::map<std::string, DungeonMigrationTransaction> mStaged;
    };

    struct DungeonMigrationOptions
    {
        std::chrono::milliseconds mDeadline{ 500 };
        bool mEnforceDeadline = true;
        std::size_t mMaxMetricsSamples = 4096;
    };

    enum class DungeonMigrationStatus
    {
        Success,
        InvalidRequest,
        InstanceNotFound,
        SourceMismatch,
        TransportFailure,
        DeadlineExceeded,
        ConservationFailure,
        RollbackFailure,
    };

    std::string_view getDungeonMigrationStatusName(DungeonMigrationStatus status);

    struct DungeonMigrationResult
    {
        DungeonMigrationStatus mStatus = DungeonMigrationStatus::InvalidRequest;
        std::string mMessage;
        std::uint64_t mRevision = 0;
        std::chrono::microseconds mElapsed{ 0 };
        bool mRollbackAttempted = false;
        bool mRollbackSucceeded = false;

        bool isSuccess() const { return mStatus == DungeonMigrationStatus::Success; }
    };

    struct DungeonMigrationRequest
    {
        std::string mInstanceId;
        std::string mSourceNode;
        std::string mTargetNode;
    };

    struct DungeonMigrationMetrics
    {
        std::uint64_t mAttempts = 0;
        std::uint64_t mSuccesses = 0;
        std::uint64_t mFailures = 0;
        std::uint64_t mRollbacks = 0;
        std::uint64_t mDeadlineMisses = 0;
        std::size_t mSamples = 0;
        double mP50Milliseconds = 0.0;
        double mP99Milliseconds = 0.0;
        double mMaximumMilliseconds = 0.0;
    };

    class DungeonInstanceMigrationManager
    {
    public:
        explicit DungeonInstanceMigrationManager(
            DungeonInstanceMigrationTransport& transport, DungeonMigrationOptions options = {});
        ~DungeonInstanceMigrationManager();

        DungeonInstanceMigrationManager(const DungeonInstanceMigrationManager&) = delete;
        DungeonInstanceMigrationManager& operator=(const DungeonInstanceMigrationManager&) = delete;

        /// Inserts a new instance. Returns false for invalid or duplicate state.
        bool insert(DungeonInstanceState state);

        std::optional<DungeonInstanceState> get(std::string_view instanceId) const;

        bool updateProgress(std::string_view instanceId, std::string_view playerId, DungeonProgress progress);
        bool putDrop(std::string_view instanceId, DungeonDrop drop);
        bool removeDrop(std::string_view instanceId, std::string_view dropId);

        DungeonMigrationResult migrate(const DungeonMigrationRequest& request);
        DungeonMigrationResult migrate(
            std::string_view instanceId, std::string_view sourceNode, std::string_view targetNode);

        DungeonMigrationMetrics getMetrics() const;
        std::size_t size() const;

    private:
        struct Entry
        {
            explicit Entry(DungeonInstanceState state)
                : mState(std::move(state))
            {
            }

            mutable std::mutex mMutex;
            DungeonInstanceState mState;
        };

        std::shared_ptr<Entry> findEntry(std::string_view instanceId) const;
        static DungeonMigrationResult makeFailure(
            DungeonMigrationStatus status, std::string message, std::uint64_t revision);
        void recordResult(const DungeonMigrationResult& result);

        DungeonInstanceMigrationTransport& mTransport;
        DungeonMigrationOptions mOptions;

        mutable std::mutex mInstancesMutex;
        std::unordered_map<std::string, std::shared_ptr<Entry>> mInstances;

        mutable std::mutex mMetricsMutex;
        DungeonMigrationMetrics mMetrics;
        std::deque<double> mSamples;
        std::atomic<std::uint64_t> mNextTransactionId{ 0 };
    };
}

#endif
