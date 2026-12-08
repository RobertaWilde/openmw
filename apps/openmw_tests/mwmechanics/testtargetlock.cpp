#include "apps/openmw/mwmechanics/targetlock.hpp"

#include <components/esm/formid.hpp>

#include <gtest/gtest.h>

namespace MWMechanics
{
    namespace
    {
        using Target = ESM::RefNum;

        constexpr Target TargetA{ 1, 0 };
        constexpr Target TargetB{ 2, 0 };
        constexpr Target TargetC{ 3, 0 };

        struct ValidTargets
        {
            bool a = true;
            bool b = true;
            bool c = true;

            bool operator()(const Target& target) const
            {
                if (target == TargetA)
                    return a;
                if (target == TargetB)
                    return b;
                if (target == TargetC)
                    return c;
                return false;
            }
        };

        TEST(TargetLockTest, adoptsFirstSelectedTarget)
        {
            TargetLock lock;
            ValidTargets valid;

            const auto result = lock.update(TargetA, valid);

            ASSERT_TRUE(lock.get().has_value());
            EXPECT_EQ(*lock.get(), TargetA);
            EXPECT_TRUE(result.changed);
            EXPECT_FALSE(result.previous.has_value());
            EXPECT_EQ(lock.getSwitchCount(), 1u);
            EXPECT_EQ(lock.getActiveLockCount(), 1u);
            EXPECT_EQ(lock.getResidualLockCount(), 0u);
        }

        TEST(TargetLockTest, switchingReleasesPreviousTargetAtomically)
        {
            TargetLock lock;
            ValidTargets valid;

            lock.update(TargetA, valid);
            const auto result = lock.update(TargetB, valid);

            ASSERT_TRUE(lock.get().has_value());
            EXPECT_EQ(*lock.get(), TargetB);
            ASSERT_TRUE(result.previous.has_value());
            EXPECT_EQ(*result.previous, TargetA);
            EXPECT_TRUE(result.previousReleased);
            EXPECT_TRUE(result.changed);
            EXPECT_EQ(lock.getActiveLockCount(), 1u);
            EXPECT_EQ(lock.getResidualLockCount(), 0u);
            EXPECT_EQ(lock.getSwitchCount(), 2u);
        }

        TEST(TargetLockTest, selectingSameTargetDoesNotCountAsSwitch)
        {
            TargetLock lock;
            ValidTargets valid;

            lock.update(TargetA, valid);
            const auto result = lock.update(TargetA, valid);

            EXPECT_FALSE(result.changed);
            EXPECT_FALSE(result.previous.has_value());
            EXPECT_EQ(*lock.get(), TargetA);
            EXPECT_EQ(lock.getSwitchCount(), 1u);
        }

        TEST(TargetLockTest, deadTargetIsNeverRetained)
        {
            TargetLock lock;
            ValidTargets valid;
            valid.a = false;

            lock.update(TargetA, valid);
            const auto result = lock.update(std::nullopt, valid);

            EXPECT_FALSE(lock.isLocked());
            ASSERT_TRUE(result.previous.has_value());
            EXPECT_EQ(*result.previous, TargetA);
            EXPECT_TRUE(result.previousReleased);
            EXPECT_EQ(lock.getActiveLockCount(), 0u);
            EXPECT_EQ(lock.getResidualLockCount(), 0u);
        }

        TEST(TargetLockTest, deadTargetReplacedInSameUpdateNeverLeavesEmptyLock)
        {
            TargetLock lock;
            ValidTargets valid;
            valid.a = false;

            lock.update(TargetA, valid);
            const auto result = lock.update(TargetB, valid);

            ASSERT_TRUE(lock.get().has_value());
            EXPECT_EQ(*lock.get(), TargetB);
            ASSERT_TRUE(result.previous.has_value());
            EXPECT_EQ(*result.previous, TargetA);
            EXPECT_TRUE(result.previousReleased);
            EXPECT_TRUE(result.changed);
            EXPECT_EQ(lock.getActiveLockCount(), 1u);
            EXPECT_EQ(lock.getResidualLockCount(), 0u);
        }

        TEST(TargetLockTest, invalidSelectionCannotReplaceLiveTarget)
        {
            TargetLock lock;
            ValidTargets valid;
            valid.b = false;

            lock.update(TargetA, valid);
            const auto result = lock.update(TargetB, valid);

            EXPECT_FALSE(lock.isLocked());
            EXPECT_TRUE(result.changed);
            EXPECT_EQ(lock.getResidualLockCount(), 0u);
        }

        TEST(TargetLockTest, thousandSwitchesDoNotDrift)
        {
            TargetLock lock;
            ValidTargets valid;

            for (std::uint64_t i = 0; i < 1000; ++i)
                lock.update((i % 2 == 0) ? TargetA : TargetB, valid);

            ASSERT_TRUE(lock.get().has_value());
            EXPECT_EQ(*lock.get(), TargetB);
            EXPECT_EQ(lock.getActiveLockCount(), 1u);
            EXPECT_EQ(lock.getResidualLockCount(), 0u);
            EXPECT_EQ(lock.getSwitchCount(), 1000u);
        }

        TEST(TargetLockTest, targetDeathDuringSwitchUsesSingleTransition)
        {
            TargetLock lock;
            ValidTargets valid;
            valid.a = false;

            lock.update(TargetA, valid);
            lock.update(TargetC, valid);

            ASSERT_TRUE(lock.get().has_value());
            EXPECT_EQ(*lock.get(), TargetC);
            EXPECT_EQ(lock.getSwitchCount(), 2u);
            EXPECT_EQ(lock.getActiveLockCount(), 1u);
            EXPECT_EQ(lock.getResidualLockCount(), 0u);
        }
    }
}
