#include <components/esm3/dungeoninstancemigration.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace
{
    using namespace std::chrono_literals;

    ESM::DungeonProgress makeProgress(std::uint32_t level, std::uint32_t checkpoint)
    {
        ESM::DungeonProgress progress;
        progress.mLevel = level;
        progress.mCheckpoint = checkpoint;
        progress.mExperience = static_cast<std::uint64_t>(level) * 100 + checkpoint;
        progress.mCompleted = level >= 10;
        progress.mCounters["bosses"] = level - 1;
        progress.mCounters["secrets"] = checkpoint;
        return progress;
    }

    ESM::DungeonDrop makeDrop(std::string id, std::string owner, std::int64_t count)
    {
        ESM::DungeonDrop drop;
        drop.mDropId = std::move(id);
        drop.mItemId = "gold_001";
        drop.mOwner = std::move(owner);
        drop.mCount = count;
        drop.mPosition = { 128.5, -64.25, 32.0 };
        return drop;
    }

    ESM::DungeonInstanceState makeState(std::string id, std::string node)
    {
        ESM::DungeonInstanceState state;
        state.mInstanceId = std::move(id);
        state.mNodeId = std::move(node);
        state.mRevision = 7;
        state.mProgress["alice"] = makeProgress(3, 2);
        state.mProgress["bob"] = makeProgress(5, 4);
        state.mDrops["drop-1"] = makeDrop("drop-1", "alice", 12);
        state.mDrops["drop-2"] = makeDrop("drop-2", "", 1);
        return state;
    }

    class CommitThenFailTransport final : public ESM::InMemoryDungeonMigrationTransport
    {
    public:
        void commit(const ESM::DungeonMigrationTransaction& transaction) override
        {
            InMemoryDungeonMigrationTransport::commit(transaction);
            throw std::runtime_error("injected failure after target commit");
        }
    };

    class SlowPrepareTransport final : public ESM::InMemoryDungeonMigrationTransport
    {
    public:
        void prepare(const ESM::DungeonMigrationTransaction& transaction) override
        {
            std::this_thread::sleep_for(5ms);
            InMemoryDungeonMigrationTransport::prepare(transaction);
        }
    };

    class SlowCommitTransport final : public ESM::InMemoryDungeonMigrationTransport
    {
    public:
        void commit(const ESM::DungeonMigrationTransaction& transaction) override
        {
            std::this_thread::sleep_for(5ms);
            InMemoryDungeonMigrationTransport::commit(transaction);
        }
    };
}

TEST(DungeonInstanceMigrationTest, ConservesAllPlayerProgressAndDrops)
{
    ESM::InMemoryDungeonMigrationTransport transport;
    ESM::DungeonInstanceMigrationManager manager(transport);
    const ESM::DungeonInstanceState initial = makeState("dungeon-a", "node-a");
    ASSERT_TRUE(manager.insert(initial));

    const std::uint64_t fingerprint = ESM::getDungeonConservationFingerprint(initial);
    const ESM::DungeonMigrationResult result = manager.migrate("dungeon-a", "node-a", "node-b");

    ASSERT_TRUE(result.isSuccess()) << result.mMessage;
    EXPECT_EQ(result.mRevision, initial.mRevision + 1);
    EXPECT_TRUE(result.mRollbackAttempted == false);

    const auto migrated = manager.get("dungeon-a");
    ASSERT_TRUE(migrated.has_value());
    EXPECT_EQ(migrated->mNodeId, "node-b");
    EXPECT_EQ(migrated->mProgress, initial.mProgress);
    EXPECT_EQ(migrated->mDrops, initial.mDrops);
    EXPECT_EQ(ESM::getDungeonConservationFingerprint(*migrated), fingerprint);

    EXPECT_FALSE(transport.hasInstance("node-a", "dungeon-a"));
    const auto target = transport.getInstance("node-b", "dungeon-a");
    ASSERT_TRUE(target.has_value());
    EXPECT_EQ(target->mProgress, initial.mProgress);
    EXPECT_EQ(target->mDrops, initial.mDrops);
    EXPECT_EQ(transport.getStagedTransactionCount(), 0U);
}

TEST(DungeonInstanceMigrationTest, FailureAfterCommitRestoresSourceAndDiscardsTarget)
{
    CommitThenFailTransport transport;
    ESM::DungeonInstanceMigrationManager manager(transport);
    const ESM::DungeonInstanceState initial = makeState("dungeon-a", "node-a");
    ASSERT_TRUE(manager.insert(initial));

    const ESM::DungeonMigrationResult result = manager.migrate("dungeon-a", "node-a", "node-b");

    ASSERT_FALSE(result.isSuccess());
    EXPECT_EQ(result.mStatus, ESM::DungeonMigrationStatus::TransportFailure);
    EXPECT_TRUE(result.mRollbackAttempted);
    EXPECT_TRUE(result.mRollbackSucceeded);

    const auto current = manager.get("dungeon-a");
    ASSERT_TRUE(current.has_value());
    EXPECT_EQ(*current, initial);
    EXPECT_TRUE(transport.hasInstance("node-a", "dungeon-a"));
    EXPECT_FALSE(transport.hasInstance("node-b", "dungeon-a"));
    EXPECT_EQ(transport.getStagedTransactionCount(), 0U);
}

TEST(DungeonInstanceMigrationTest, DeadlineExpiryRollsBackWithoutSwitchingSource)
{
    SlowPrepareTransport transport;
    ESM::DungeonMigrationOptions options;
    options.mDeadline = 1ms;
    ESM::DungeonInstanceMigrationManager manager(transport, options);
    const ESM::DungeonInstanceState initial = makeState("dungeon-a", "node-a");
    ASSERT_TRUE(manager.insert(initial));

    const ESM::DungeonMigrationResult result = manager.migrate("dungeon-a", "node-a", "node-b");

    ASSERT_FALSE(result.isSuccess());
    EXPECT_EQ(result.mStatus, ESM::DungeonMigrationStatus::DeadlineExceeded);
    EXPECT_TRUE(result.mRollbackSucceeded);
    const auto current = manager.get("dungeon-a");
    ASSERT_TRUE(current.has_value());
    EXPECT_EQ(*current, initial);
    EXPECT_EQ(transport.getStagedTransactionCount(), 0U);
}

TEST(DungeonInstanceMigrationTest, DeadlineExpiryAfterCommitRestoresSource)
{
    SlowCommitTransport transport;
    ESM::DungeonMigrationOptions options;
    options.mDeadline = 1ms;
    ESM::DungeonInstanceMigrationManager manager(transport, options);
    const ESM::DungeonInstanceState initial = makeState("dungeon-a", "node-a");
    ASSERT_TRUE(manager.insert(initial));

    const ESM::DungeonMigrationResult result = manager.migrate("dungeon-a", "node-a", "node-b");

    ASSERT_FALSE(result.isSuccess());
    EXPECT_EQ(result.mStatus, ESM::DungeonMigrationStatus::DeadlineExceeded);
    EXPECT_TRUE(result.mRollbackSucceeded);
    const auto current = manager.get("dungeon-a");
    ASSERT_TRUE(current.has_value());
    EXPECT_EQ(*current, initial);
    EXPECT_TRUE(transport.hasInstance("node-a", "dungeon-a"));
    EXPECT_FALSE(transport.hasInstance("node-b", "dungeon-a"));
    EXPECT_EQ(transport.getStagedTransactionCount(), 0U);
}

TEST(DungeonInstanceMigrationTest, ConcurrentInstancesNeverCrossState)
{
    ESM::InMemoryDungeonMigrationTransport transport;
    ESM::DungeonInstanceMigrationManager manager(transport);

    constexpr std::size_t instanceCount = 32;
    constexpr std::size_t migrationCount = 8;
    std::vector<ESM::DungeonInstanceState> initial;
    initial.reserve(instanceCount);
    for (std::size_t index = 0; index < instanceCount; ++index)
    {
        ESM::DungeonInstanceState state = makeState("dungeon-" + std::to_string(index), "node-a");
        state.mProgress["player-" + std::to_string(index)]
            = makeProgress(static_cast<std::uint32_t>(index + 1), static_cast<std::uint32_t>(index));
        state.mDrops["drop-" + std::to_string(index)] = makeDrop(
            "drop-" + std::to_string(index), "player-" + std::to_string(index), static_cast<std::int64_t>(index + 10));
        initial.push_back(state);
        ASSERT_TRUE(manager.insert(std::move(state)));
    }

    std::atomic<bool> start{ false };
    std::atomic<bool> failed{ false };
    std::vector<std::thread> workers;
    workers.reserve(instanceCount);
    for (std::size_t index = 0; index < instanceCount; ++index)
    {
        workers.emplace_back([&, index] {
            while (!start.load(std::memory_order_acquire))
                std::this_thread::yield();

            std::string source = "node-a";
            std::string target = "node-b";
            for (std::size_t migration = 0; migration < migrationCount; ++migration)
            {
                const auto result = manager.migrate("dungeon-" + std::to_string(index), source, target);
                if (!result.isSuccess())
                    failed.store(true, std::memory_order_release);
                std::swap(source, target);
            }
        });
    }
    start.store(true, std::memory_order_release);
    for (auto& worker : workers)
        worker.join();

    ASSERT_FALSE(failed.load(std::memory_order_acquire));
    for (std::size_t index = 0; index < instanceCount; ++index)
    {
        const auto current = manager.get("dungeon-" + std::to_string(index));
        ASSERT_TRUE(current.has_value());
        EXPECT_EQ(current->mNodeId, "node-a");
        EXPECT_EQ(current->mProgress, initial[index].mProgress);
        EXPECT_EQ(current->mDrops, initial[index].mDrops);
        EXPECT_EQ(current->mRevision, initial[index].mRevision + migrationCount);
    }
}

TEST(DungeonInstanceMigrationTest, SameInstanceConcurrentMigrationsAreSerialized)
{
    SlowCommitTransport transport;
    ESM::DungeonInstanceMigrationManager manager(transport);
    ASSERT_TRUE(manager.insert(makeState("dungeon-a", "node-a")));

    ESM::DungeonMigrationResult first;
    ESM::DungeonMigrationResult second;
    std::atomic<bool> start{ false };
    std::thread one([&] {
        while (!start.load(std::memory_order_acquire))
            std::this_thread::yield();
        first = manager.migrate("dungeon-a", "node-a", "node-b");
    });
    std::thread two([&] {
        while (!start.load(std::memory_order_acquire))
            std::this_thread::yield();
        second = manager.migrate("dungeon-a", "node-a", "node-c");
    });
    start.store(true, std::memory_order_release);
    one.join();
    two.join();

    EXPECT_NE(first.isSuccess(), second.isSuccess());
    const ESM::DungeonMigrationResult& rejected = first.isSuccess() ? second : first;
    EXPECT_EQ(rejected.mStatus, ESM::DungeonMigrationStatus::SourceMismatch);
    const auto current = manager.get("dungeon-a");
    ASSERT_TRUE(current.has_value());
    EXPECT_TRUE(current->mNodeId == "node-b" || current->mNodeId == "node-c");
    EXPECT_EQ(current->mRevision, 8U);
}

TEST(DungeonInstanceMigrationTest, OneHundredMigrationsDoNotAccumulateLoss)
{
    ESM::InMemoryDungeonMigrationTransport transport;
    ESM::DungeonInstanceMigrationManager manager(transport);
    const ESM::DungeonInstanceState initial = makeState("dungeon-a", "node-a");
    ASSERT_TRUE(manager.insert(initial));
    const std::uint64_t fingerprint = ESM::getDungeonConservationFingerprint(initial);

    std::string source = "node-a";
    std::string target = "node-b";
    for (std::size_t migration = 0; migration < 100; ++migration)
    {
        const auto result = manager.migrate("dungeon-a", source, target);
        ASSERT_TRUE(result.isSuccess()) << "migration " << migration << ": " << result.mMessage;

        const auto current = manager.get("dungeon-a");
        ASSERT_TRUE(current.has_value());
        EXPECT_EQ(current->mProgress, initial.mProgress);
        EXPECT_EQ(current->mDrops, initial.mDrops);
        EXPECT_EQ(ESM::getDungeonConservationFingerprint(*current), fingerprint);
        EXPECT_EQ(current->mRevision, initial.mRevision + migration + 1);
        std::swap(source, target);
    }

    const ESM::DungeonMigrationMetrics metrics = manager.getMetrics();
    EXPECT_EQ(metrics.mAttempts, 100U);
    EXPECT_EQ(metrics.mSuccesses, 100U);
    EXPECT_EQ(metrics.mFailures, 0U);
    EXPECT_LT(metrics.mP99Milliseconds, 500.0);
}

TEST(DungeonInstanceMigrationTest, LargePayloadHundredMigrationsStayWithinP99Budget)
{
    ESM::InMemoryDungeonMigrationTransport transport;
    ESM::DungeonInstanceMigrationManager manager(transport);

    ESM::DungeonInstanceState initial = makeState("large-dungeon", "node-a");
    for (std::size_t player = 0; player < 128; ++player)
    {
        initial.mProgress["player-" + std::to_string(player)]
            = makeProgress(static_cast<std::uint32_t>(player + 1), static_cast<std::uint32_t>(player % 7));
    }
    for (std::size_t drop = 0; drop < 2048; ++drop)
    {
        const std::string id = "drop-" + std::to_string(drop);
        initial.mDrops[id] = makeDrop(id, "player-" + std::to_string(drop % 128), static_cast<std::int64_t>(drop + 1));
    }
    ASSERT_TRUE(manager.insert(initial));
    const std::uint64_t fingerprint = ESM::getDungeonConservationFingerprint(initial);

    std::string source = "node-a";
    std::string target = "node-b";
    for (std::size_t migration = 0; migration < 100; ++migration)
    {
        const auto result = manager.migrate("large-dungeon", source, target);
        ASSERT_TRUE(result.isSuccess()) << "migration " << migration << ": " << result.mMessage;
        std::swap(source, target);
    }

    const auto current = manager.get("large-dungeon");
    ASSERT_TRUE(current.has_value());
    EXPECT_EQ(current->mProgress, initial.mProgress);
    EXPECT_EQ(current->mDrops, initial.mDrops);
    EXPECT_EQ(ESM::getDungeonConservationFingerprint(*current), fingerprint);

    const ESM::DungeonMigrationMetrics metrics = manager.getMetrics();
    EXPECT_EQ(metrics.mSuccesses, 100U);
    EXPECT_LT(metrics.mP99Milliseconds, 500.0);
}

TEST(DungeonInstanceMigrationTest, DuplicateDropIdsAreRejectedWithoutOverwriting)
{
    ESM::InMemoryDungeonMigrationTransport transport;
    ESM::DungeonInstanceMigrationManager manager(transport);
    ASSERT_TRUE(manager.insert(makeState("dungeon-a", "node-a")));

    ESM::DungeonDrop duplicate = makeDrop("drop-1", "alice", 999);
    EXPECT_FALSE(manager.putDrop("dungeon-a", duplicate));
    const auto current = manager.get("dungeon-a");
    ASSERT_TRUE(current.has_value());
    EXPECT_EQ(current->mDrops.at("drop-1").mCount, 12);
}
