#include "dungeoninstancemigration.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

namespace
{
    void hashBytes(std::uint64_t& hash, const void* data, std::size_t size)
    {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < size; ++i)
        {
            hash ^= bytes[i];
            hash *= 1099511628211ULL;
        }
    }

    void hashString(std::uint64_t& hash, std::string_view value)
    {
        const std::uint64_t size = value.size();
        hashBytes(hash, &size, sizeof(size));
        hashBytes(hash, value.data(), value.size());
    }

    template <class T>
    void hashValue(std::uint64_t& hash, const T& value)
    {
        hashBytes(hash, &value, sizeof(value));
    }

    double percentile(const std::deque<double>& sorted, double fraction)
    {
        if (sorted.empty())
            return 0.0;
        const double position = std::ceil(fraction * static_cast<double>(sorted.size()));
        const std::size_t index = std::min(sorted.size() - 1, static_cast<std::size_t>(std::max(1.0, position)) - 1);
        return sorted[index];
    }
}

namespace ESM
{
    std::optional<std::string> validateDungeonInstanceState(const DungeonInstanceState& state)
    {
        if (state.mInstanceId.empty())
            return "instance id is empty";
        if (state.mRevision == std::numeric_limits<std::uint64_t>::max())
            return "instance revision is exhausted";

        for (const auto& [playerId, progress] : state.mProgress)
        {
            if (playerId.empty())
                return "player id is empty";
            if (progress.mCompleted && progress.mLevel == 0)
                return "completed progress has level zero";
        }

        for (const auto& [dropId, drop] : state.mDrops)
        {
            if (dropId.empty() || drop.mDropId != dropId)
                return "drop id is empty or does not match its map key";
            if (drop.mItemId.empty())
                return "drop item id is empty";
            if (drop.mCount < 0)
                return "drop count is negative";
            for (double coordinate : drop.mPosition)
                if (!std::isfinite(coordinate))
                    return "drop position is not finite";
        }

        return std::nullopt;
    }

    std::uint64_t getDungeonConservationFingerprint(const DungeonInstanceState& state)
    {
        std::uint64_t hash = 14695981039346656037ULL;
        hashString(hash, state.mInstanceId);

        for (const auto& [playerId, progress] : state.mProgress)
        {
            hashString(hash, playerId);
            hashValue(hash, progress.mLevel);
            hashValue(hash, progress.mCheckpoint);
            hashValue(hash, progress.mExperience);
            const std::uint8_t completed = progress.mCompleted ? 1 : 0;
            hashValue(hash, completed);
            for (const auto& [key, value] : progress.mCounters)
            {
                hashString(hash, key);
                hashValue(hash, value);
            }
        }

        for (const auto& [dropId, drop] : state.mDrops)
        {
            hashString(hash, dropId);
            hashString(hash, drop.mItemId);
            hashString(hash, drop.mOwner);
            hashValue(hash, drop.mCount);
            for (double coordinate : drop.mPosition)
            {
                std::uint64_t bits = 0;
                static_assert(sizeof(bits) == sizeof(coordinate));
                std::memcpy(&bits, &coordinate, sizeof(bits));
                hashValue(hash, bits);
            }
        }

        return hash;
    }

    void InMemoryDungeonMigrationTransport::prepare(const DungeonMigrationTransaction& transaction)
    {
        std::lock_guard lock(mMutex);
        if (!mStaged.emplace(transaction.mTransactionId, transaction).second)
            throw std::runtime_error("migration transaction is already staged");
    }

    void InMemoryDungeonMigrationTransport::commit(const DungeonMigrationTransaction& transaction)
    {
        std::lock_guard lock(mMutex);
        const auto staged = mStaged.find(transaction.mTransactionId);
        if (staged == mStaged.end())
            throw std::runtime_error("migration transaction was not prepared");

        mNodes[transaction.mSourceNode].erase(transaction.mInstanceId);
        mNodes[transaction.mTargetNode][transaction.mInstanceId] = staged->second.mSnapshot;
    }

    void InMemoryDungeonMigrationTransport::rollback(const DungeonMigrationTransaction& transaction) noexcept
    {
        try
        {
            std::lock_guard lock(mMutex);
            const auto staged = mStaged.find(transaction.mTransactionId);
            if (staged == mStaged.end())
                return;

            mNodes[transaction.mSourceNode][transaction.mInstanceId] = staged->second.mSnapshot;
            mNodes[transaction.mTargetNode].erase(transaction.mInstanceId);
            mStaged.erase(staged);
        }
        catch (...)
        {
        }
    }

    void InMemoryDungeonMigrationTransport::finalize(const DungeonMigrationTransaction& transaction) noexcept
    {
        try
        {
            std::lock_guard lock(mMutex);
            mStaged.erase(transaction.mTransactionId);
        }
        catch (...)
        {
        }
    }

    bool InMemoryDungeonMigrationTransport::hasInstance(std::string_view nodeId, std::string_view instanceId) const
    {
        std::lock_guard lock(mMutex);
        const auto node = mNodes.find(std::string(nodeId));
        return node != mNodes.end() && node->second.contains(std::string(instanceId));
    }

    std::optional<DungeonInstanceState> InMemoryDungeonMigrationTransport::getInstance(
        std::string_view nodeId, std::string_view instanceId) const
    {
        std::lock_guard lock(mMutex);
        const auto node = mNodes.find(std::string(nodeId));
        if (node == mNodes.end())
            return std::nullopt;
        const auto instance = node->second.find(std::string(instanceId));
        if (instance == node->second.end())
            return std::nullopt;
        return instance->second;
    }

    std::size_t InMemoryDungeonMigrationTransport::getStagedTransactionCount() const
    {
        std::lock_guard lock(mMutex);
        return mStaged.size();
    }

    std::string_view getDungeonMigrationStatusName(DungeonMigrationStatus status)
    {
        switch (status)
        {
            case DungeonMigrationStatus::Success:
                return "success";
            case DungeonMigrationStatus::InvalidRequest:
                return "invalid request";
            case DungeonMigrationStatus::InstanceNotFound:
                return "instance not found";
            case DungeonMigrationStatus::SourceMismatch:
                return "source mismatch";
            case DungeonMigrationStatus::TransportFailure:
                return "transport failure";
            case DungeonMigrationStatus::DeadlineExceeded:
                return "deadline exceeded";
            case DungeonMigrationStatus::ConservationFailure:
                return "conservation failure";
            case DungeonMigrationStatus::RollbackFailure:
                return "rollback failure";
        }
        return "unknown";
    }

    DungeonInstanceMigrationManager::DungeonInstanceMigrationManager(
        DungeonInstanceMigrationTransport& transport, DungeonMigrationOptions options)
        : mTransport(transport)
        , mOptions(std::move(options))
    {
        if (mOptions.mDeadline <= std::chrono::milliseconds::zero())
            throw std::invalid_argument("migration deadline must be positive");
        if (mOptions.mMaxMetricsSamples == 0)
            throw std::invalid_argument("migration metrics sample limit must be positive");
    }

    DungeonInstanceMigrationManager::~DungeonInstanceMigrationManager() = default;

    bool DungeonInstanceMigrationManager::insert(DungeonInstanceState state)
    {
        if (validateDungeonInstanceState(state).has_value())
            return false;

        const std::string instanceId = state.mInstanceId;
        auto entry = std::make_shared<Entry>(std::move(state));
        std::lock_guard lock(mInstancesMutex);
        return mInstances.emplace(instanceId, std::move(entry)).second;
    }

    std::shared_ptr<DungeonInstanceMigrationManager::Entry> DungeonInstanceMigrationManager::findEntry(
        std::string_view instanceId) const
    {
        std::lock_guard lock(mInstancesMutex);
        const auto instance = mInstances.find(std::string(instanceId));
        if (instance == mInstances.end())
            return nullptr;
        return instance->second;
    }

    std::optional<DungeonInstanceState> DungeonInstanceMigrationManager::get(std::string_view instanceId) const
    {
        const auto entry = findEntry(instanceId);
        if (!entry)
            return std::nullopt;
        std::lock_guard lock(entry->mMutex);
        return entry->mState;
    }

    bool DungeonInstanceMigrationManager::updateProgress(
        std::string_view instanceId, std::string_view playerId, DungeonProgress progress)
    {
        if (playerId.empty() || (progress.mCompleted && progress.mLevel == 0))
            return false;

        const auto entry = findEntry(instanceId);
        if (!entry)
            return false;

        std::lock_guard lock(entry->mMutex);
        if (entry->mState.mRevision == std::numeric_limits<std::uint64_t>::max())
            return false;
        entry->mState.mProgress[std::string(playerId)] = std::move(progress);
        ++entry->mState.mRevision;
        return true;
    }

    bool DungeonInstanceMigrationManager::putDrop(std::string_view instanceId, DungeonDrop drop)
    {
        if (drop.mDropId.empty() || drop.mItemId.empty() || drop.mCount < 0)
            return false;
        for (double coordinate : drop.mPosition)
            if (!std::isfinite(coordinate))
                return false;

        const auto entry = findEntry(instanceId);
        if (!entry)
            return false;

        std::lock_guard lock(entry->mMutex);
        if (entry->mState.mRevision == std::numeric_limits<std::uint64_t>::max())
            return false;
        const std::string dropId = drop.mDropId;
        const auto [_, inserted] = entry->mState.mDrops.emplace(dropId, std::move(drop));
        if (!inserted)
            return false;
        ++entry->mState.mRevision;
        return true;
    }

    bool DungeonInstanceMigrationManager::removeDrop(std::string_view instanceId, std::string_view dropId)
    {
        const auto entry = findEntry(instanceId);
        if (!entry)
            return false;

        std::lock_guard lock(entry->mMutex);
        if (entry->mState.mRevision == std::numeric_limits<std::uint64_t>::max())
            return false;
        if (entry->mState.mDrops.erase(std::string(dropId)) == 0)
            return false;
        ++entry->mState.mRevision;
        return true;
    }

    DungeonMigrationResult DungeonInstanceMigrationManager::makeFailure(
        DungeonMigrationStatus status, std::string message, std::uint64_t revision)
    {
        DungeonMigrationResult result;
        result.mStatus = status;
        result.mMessage = std::move(message);
        result.mRevision = revision;
        return result;
    }

    DungeonMigrationResult DungeonInstanceMigrationManager::migrate(const DungeonMigrationRequest& request)
    {
        return migrate(request.mInstanceId, request.mSourceNode, request.mTargetNode);
    }

    DungeonMigrationResult DungeonInstanceMigrationManager::migrate(
        std::string_view instanceId, std::string_view sourceNode, std::string_view targetNode)
    {
        if (instanceId.empty() || sourceNode.empty() || targetNode.empty())
            return makeFailure(
                DungeonMigrationStatus::InvalidRequest, "instance, source and target must be non-empty", 0);
        if (sourceNode == targetNode)
            return makeFailure(DungeonMigrationStatus::InvalidRequest, "source and target nodes must differ", 0);

        const auto entry = findEntry(instanceId);
        if (!entry)
            return makeFailure(DungeonMigrationStatus::InstanceNotFound, "instance does not exist", 0);

        std::lock_guard lock(entry->mMutex);
        DungeonInstanceState& state = entry->mState;
        if (state.mNodeId != sourceNode)
            return makeFailure(DungeonMigrationStatus::SourceMismatch,
                "instance is not hosted by the requested source node", state.mRevision);
        if (state.mRevision == std::numeric_limits<std::uint64_t>::max())
            return makeFailure(
                DungeonMigrationStatus::InvalidRequest, "instance revision is exhausted", state.mRevision);

        const auto start = std::chrono::steady_clock::now();
        const auto deadline = start + mOptions.mDeadline;

        DungeonMigrationTransaction transaction;
        transaction.mTransactionId = state.mInstanceId + ":" + std::to_string(mNextTransactionId.fetch_add(1) + 1);
        transaction.mInstanceId = state.mInstanceId;
        transaction.mSourceNode = std::string(sourceNode);
        transaction.mTargetNode = std::string(targetNode);
        transaction.mSnapshot = state;
        transaction.mDeadline = deadline;

        DungeonMigrationResult result;
        bool prepared = false;
        try
        {
            mTransport.prepare(transaction);
            prepared = true;

            if (mOptions.mEnforceDeadline && std::chrono::steady_clock::now() > deadline)
            {
                result = makeFailure(DungeonMigrationStatus::DeadlineExceeded,
                    "migration deadline expired while preparing the target", state.mRevision);
            }
            else
            {
                mTransport.commit(transaction);

                if (state.mProgress != transaction.mSnapshot.mProgress || state.mDrops != transaction.mSnapshot.mDrops
                    || state.mInstanceId != transaction.mSnapshot.mInstanceId)
                {
                    result = makeFailure(DungeonMigrationStatus::ConservationFailure,
                        "migration transport changed or dropped instance state", state.mRevision);
                }
                else if (mOptions.mEnforceDeadline && std::chrono::steady_clock::now() > deadline)
                {
                    result = makeFailure(DungeonMigrationStatus::DeadlineExceeded,
                        "migration deadline expired before the state switch", state.mRevision);
                }
                else
                {
                    state.mNodeId = transaction.mTargetNode;
                    ++state.mRevision;
                    result.mStatus = DungeonMigrationStatus::Success;
                    result.mMessage.clear();
                    result.mRevision = state.mRevision;
                }
            }
        }
        catch (const std::exception& exception)
        {
            result = makeFailure(DungeonMigrationStatus::TransportFailure, exception.what(), state.mRevision);
        }
        catch (...)
        {
            result = makeFailure(DungeonMigrationStatus::TransportFailure,
                "migration transport failed with an unknown exception", state.mRevision);
        }

        if (!result.isSuccess() && prepared)
        {
            result.mRollbackAttempted = true;
            try
            {
                mTransport.rollback(transaction);
                result.mRollbackSucceeded = true;
            }
            catch (...)
            {
                result.mStatus = DungeonMigrationStatus::RollbackFailure;
                result.mMessage += "; rollback also failed";
            }
        }
        else if (!result.isSuccess() && !prepared)
        {
            result.mRollbackAttempted = true;
            try
            {
                mTransport.rollback(transaction);
                result.mRollbackSucceeded = true;
            }
            catch (...)
            {
            }
        }

        if (result.isSuccess())
            mTransport.finalize(transaction);

        result.mElapsed
            = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start);
        recordResult(result);
        return result;
    }

    void DungeonInstanceMigrationManager::recordResult(const DungeonMigrationResult& result)
    {
        const double milliseconds = std::chrono::duration<double, std::milli>(result.mElapsed).count();

        std::lock_guard lock(mMetricsMutex);
        ++mMetrics.mAttempts;
        if (result.isSuccess())
            ++mMetrics.mSuccesses;
        else
            ++mMetrics.mFailures;
        if (result.mRollbackAttempted)
            ++mMetrics.mRollbacks;
        if (result.mStatus == DungeonMigrationStatus::DeadlineExceeded
            || milliseconds > static_cast<double>(mOptions.mDeadline.count()))
            ++mMetrics.mDeadlineMisses;

        mSamples.push_back(milliseconds);
        while (mSamples.size() > mOptions.mMaxMetricsSamples)
            mSamples.pop_front();

        mMetrics.mSamples = mSamples.size();
        mMetrics.mMaximumMilliseconds = std::max(mMetrics.mMaximumMilliseconds, milliseconds);
    }

    DungeonMigrationMetrics DungeonInstanceMigrationManager::getMetrics() const
    {
        std::lock_guard lock(mMetricsMutex);
        DungeonMigrationMetrics result = mMetrics;
        std::deque<double> sorted = mSamples;
        std::sort(sorted.begin(), sorted.end());
        result.mP50Milliseconds = percentile(sorted, 0.50);
        result.mP99Milliseconds = percentile(sorted, 0.99);
        return result;
    }

    std::size_t DungeonInstanceMigrationManager::size() const
    {
        std::lock_guard lock(mInstancesMutex);
        return mInstances.size();
    }
}
