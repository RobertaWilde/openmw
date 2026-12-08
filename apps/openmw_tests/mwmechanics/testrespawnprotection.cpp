#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <limits>

#include <gtest/gtest.h>

#include "apps/openmw/mwmechanics/respawnprotection.hpp"

namespace
{
    using MWMechanics::RespawnProtection;

    float applyDamage(RespawnProtection& protection, float health, float damage)
    {
        const RespawnProtection::HealthSettlement settlement = protection.settleHealthLoss(damage);
        return health - settlement.observableLoss;
    }

    template <typename Settlement>
    double measureBestRoundMs(int iterations, int rounds, Settlement settle)
    {
        double bestMs = std::numeric_limits<double>::infinity();
        volatile float checksum = 0.0f;

        for (int round = 0; round < rounds; ++round)
        {
            const auto start = std::chrono::steady_clock::now();
            for (int i = 0; i < iterations; ++i)
            {
                const float damage = static_cast<float>(1 + (i % 17));
                const float health = 100.0f - static_cast<float>(i % 97);
                checksum += settle(health, damage, i);
            }
            const auto end = std::chrono::steady_clock::now();
            const double elapsedMs = std::chrono::duration<double, std::milli>(end - start).count();
            bestMs = std::min(bestMs, elapsedMs);
        }

        EXPECT_GT(checksum, 0.0f);
        return bestMs;
    }
}

TEST(RespawnProtectionTest, BlocksHealthLossDuringWindowAndReleasesAfterExpiry)
{
    RespawnProtection protection;
    protection.arm(RespawnProtection::DefaultDurationSeconds);

    EXPECT_TRUE(protection.isActive());
    EXPECT_EQ(protection.getRespawnCount(), 1u);
    EXPECT_FLOAT_EQ(protection.getDurationSeconds(), RespawnProtection::DefaultDurationSeconds);
    EXPECT_FLOAT_EQ(protection.filterHealthLoss(12.5f), 0.0f);
    EXPECT_FLOAT_EQ(protection.resolveHealthCurrent(100.0f, 87.5f), 100.0f);

    const RespawnProtection::HealthSettlement blocked = protection.settleHealthLoss(12.5f);
    EXPECT_EQ(blocked.observableLoss, 0.0f);
    EXPECT_TRUE(blocked.invulnerable);
    EXPECT_EQ(blocked.settlementSequence, 1uLL);
    EXPECT_FLOAT_EQ(protection.getBlockedHealthLoss(), 12.5f);

    protection.advance(2.0f);
    EXPECT_TRUE(protection.isActive());
    EXPECT_FLOAT_EQ(protection.getRemainingSeconds(), 1.0f);

    protection.advance(1.0f);
    EXPECT_FALSE(protection.isActive());
    EXPECT_FLOAT_EQ(protection.getRemainingSeconds(), 0.0f);
    EXPECT_FLOAT_EQ(protection.filterHealthLoss(12.5f), 12.5f);
    EXPECT_FLOAT_EQ(protection.resolveHealthCurrent(100.0f, 87.5f), 87.5f);
}

TEST(RespawnProtectionTest, BoundaryTickDoesNotReplayBlockedDamage)
{
    RespawnProtection protection;
    protection.arm(1.0f);

    float health = 100.0f;
    const float frameDuration = 0.5f;
    float boundaryHealth = 0.0f;

    for (int frame = 0; frame < 4; ++frame)
    {
        protection.advance(frameDuration);
        health = applyDamage(protection, health, 10.0f);
        if (frame == 1)
            boundaryHealth = health;
    }

    EXPECT_FALSE(protection.isActive());
    EXPECT_FLOAT_EQ(boundaryHealth, 90.0f);
    EXPECT_FLOAT_EQ(health, 70.0f);
    EXPECT_EQ(protection.getSettlementCount(), 4uLL);
    EXPECT_FLOAT_EQ(protection.getBlockedHealthLoss(), 10.0f);
}

TEST(RespawnProtectionTest, ThousandResetsKeepTheSameRule)
{
    constexpr int resurrectionCount = 1000;
    constexpr int blockedTicksPerResurrection = 2;

    RespawnProtection protection;
    float health = 100.0f;

    for (int resurrection = 0; resurrection < resurrectionCount; ++resurrection)
    {
        protection.arm(3.0f);
        ASSERT_EQ(protection.getRespawnCount(), static_cast<std::uint32_t>(resurrection + 1));

        health = 100.0f;
        for (int tick = 0; tick < blockedTicksPerResurrection; ++tick)
            health = applyDamage(protection, health, 5.0f);
        EXPECT_FLOAT_EQ(health, 100.0f);
        EXPECT_TRUE(protection.isActive());

        protection.advance(4.0f);
        EXPECT_FALSE(protection.isActive());
        health = applyDamage(protection, health, 5.0f);
        EXPECT_FLOAT_EQ(health, 95.0f);
    }

    EXPECT_EQ(protection.getRespawnCount(), static_cast<std::uint32_t>(resurrectionCount));
    EXPECT_EQ(protection.getSettlementCount(),
        static_cast<std::uint64_t>(resurrectionCount * (blockedTicksPerResurrection + 1)));
    EXPECT_FLOAT_EQ(protection.getBlockedHealthLoss(),
        static_cast<float>(resurrectionCount * blockedTicksPerResurrection * 5));
}

TEST(RespawnProtectionTest, InvalidTimeDoesNotAdvanceTimer)
{
    RespawnProtection protection;
    protection.arm(1.0f);

    protection.advance(0.0f);
    EXPECT_FLOAT_EQ(protection.getRemainingSeconds(), 1.0f);

    protection.advance(-1.0f);
    EXPECT_FLOAT_EQ(protection.getRemainingSeconds(), 1.0f);

    protection.advance(std::numeric_limits<float>::quiet_NaN());
    EXPECT_FLOAT_EQ(protection.getRemainingSeconds(), 1.0f);

    protection.disarm();
    EXPECT_FALSE(protection.isActive());
    EXPECT_FLOAT_EQ(protection.getRemainingSeconds(), 0.0f);
    EXPECT_FLOAT_EQ(protection.getDurationSeconds(), 0.0f);
}

TEST(RespawnProtectionTest, SettlementOverheadStaysWithinFivePercent)
{
    constexpr int iterations = 10'000'000;
    constexpr int rounds = 5;

    const double baselineMs = measureBestRoundMs(
        iterations, rounds, [](float health, float damage, int) { return health - damage; });

    RespawnProtection protection;
    protection.arm(1000.0f);
    const double protectedMs = measureBestRoundMs(iterations, rounds,
        [&protection](float health, float damage, int) {
            const RespawnProtection::HealthSettlement settlement
                = protection.settleHealthLoss(damage);
            return health - settlement.observableLoss;
        });

    const double ratio = protectedMs / baselineMs;
    std::printf("[respawn-protection-settlement-bench] baseline_min_ms=%.4f protected_min_ms=%.4f ratio=%.6f\n",
        baselineMs, protectedMs, ratio);

    EXPECT_LE(ratio, 1.05);
}
