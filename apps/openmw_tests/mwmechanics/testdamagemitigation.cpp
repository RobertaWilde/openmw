#include <chrono>
#include <span>
#include <string>

#include <gtest/gtest.h>

#include "apps/openmw/mwmechanics/damagemitigation.hpp"

namespace
{
    using MWMechanics::DamageMitigationResult;
    using MWMechanics::DamageReductionStage;
    using MWMechanics::DamageResistance;

    TEST(DamageMitigationTest, usesFixedFlatThenPercentageThenResistanceOrder)
    {
        const DamageMitigationResult result = MWMechanics::calculateDamageMitigation(100.f, 20.f, 25.f, 30.f);

        ASSERT_FLOAT_EQ(result.damage, 100.f);
        ASSERT_FLOAT_EQ(result.finalDamage, 42.f);
        ASSERT_EQ(result.stepCount, DamageMitigationResult::MaxSteps);

        EXPECT_EQ(result.steps[0].stage, DamageReductionStage::Damage);
        EXPECT_EQ(result.steps[0].input, 100.f);
        EXPECT_EQ(result.steps[1].stage, DamageReductionStage::FlatReduction);
        EXPECT_FLOAT_EQ(result.steps[1].reduction, 20.f);
        EXPECT_FLOAT_EQ(result.steps[1].result, 80.f);
        EXPECT_EQ(result.steps[2].stage, DamageReductionStage::PercentageReduction);
        EXPECT_FLOAT_EQ(result.steps[2].reduction, 20.f);
        EXPECT_FLOAT_EQ(result.steps[2].result, 60.f);
        EXPECT_EQ(result.steps[3].stage, DamageReductionStage::Resistance);
        EXPECT_FLOAT_EQ(result.steps[3].reduction, 18.f);
        EXPECT_FLOAT_EQ(result.steps[3].result, 42.f);
        EXPECT_EQ(result.steps[4].stage, DamageReductionStage::Final);
        EXPECT_FLOAT_EQ(result.steps[4].result, 42.f);
    }

    TEST(DamageMitigationTest, clampsReductionThatExceedsDamage)
    {
        const DamageMitigationResult flat = MWMechanics::calculateDamageMitigation(10.f, 20.f, 0.f, 0.f);
        EXPECT_FLOAT_EQ(flat.finalDamage, 0.f);
        EXPECT_FLOAT_EQ(flat.steps[1].reduction, 10.f);

        const DamageMitigationResult percentage = MWMechanics::calculateDamageMitigation(10.f, 0.f, 150.f, 0.f);
        EXPECT_FLOAT_EQ(percentage.finalDamage, 0.f);
        EXPECT_FLOAT_EQ(percentage.steps[2].reduction, 10.f);

        const DamageMitigationResult resistance = MWMechanics::calculateDamageMitigation(10.f, 0.f, 0.f, 150.f);
        EXPECT_FLOAT_EQ(resistance.finalDamage, 0.f);
        EXPECT_FLOAT_EQ(resistance.steps[3].reduction, 10.f);
    }

    TEST(DamageMitigationTest, negativeResistanceAmplifiesDamage)
    {
        const DamageMitigationResult result = MWMechanics::calculateDamageMitigation(100.f, 0.f, 0.f, -50.f);

        EXPECT_FLOAT_EQ(result.finalDamage, 150.f);
        EXPECT_FLOAT_EQ(result.steps[3].reduction, -50.f);
        EXPECT_FLOAT_EQ(result.steps[3].result, 150.f);
        EXPECT_FLOAT_EQ(MWMechanics::calculateResistanceMultiplier(-50.f), 1.5f);
    }

    TEST(DamageMitigationTest, multipleResistancesStackAdditively)
    {
        const DamageResistance resistances[] = {
            { "fire", 20.f },
            { "fire shield", 10.f },
        };
        const DamageMitigationResult result
            = MWMechanics::calculateDamageMitigation(100.f, 0.f, 0.f, std::span<const DamageResistance>(resistances));

        EXPECT_FLOAT_EQ(result.finalDamage, 70.f);
        EXPECT_FLOAT_EQ(result.steps[3].reduction, 30.f);

        const DamageResistance mixed[] = {
            { "resist", 20.f },
            { "weakness", -50.f },
        };
        const DamageMitigationResult mixedResult
            = MWMechanics::calculateDamageMitigation(100.f, 0.f, 0.f, std::span<const DamageResistance>(mixed));

        EXPECT_FLOAT_EQ(mixedResult.finalDamage, 130.f);
        EXPECT_FLOAT_EQ(mixedResult.steps[3].reduction, -30.f);
    }

    TEST(DamageMitigationTest, zeroDamageStaysZeroThroughEveryStage)
    {
        const DamageMitigationResult result = MWMechanics::calculateDamageMitigation(0.f, 10.f, 25.f, 30.f);

        EXPECT_FLOAT_EQ(result.damage, 0.f);
        EXPECT_FLOAT_EQ(result.finalDamage, 0.f);
        for (const MWMechanics::DamageMitigationStep& step : result.chain())
            EXPECT_FLOAT_EQ(step.result, 0.f);

        const DamageMitigationResult amplified = MWMechanics::calculateDamageMitigation(0.f, 0.f, 0.f, -50.f);
        EXPECT_FLOAT_EQ(amplified.finalDamage, 0.f);
        EXPECT_FLOAT_EQ(amplified.steps[3].result, 0.f);
    }

    TEST(DamageMitigationTest, recordExplainsDamageChainAndFinalValue)
    {
        const DamageMitigationResult result = MWMechanics::calculateDamageMitigation(100.f, 20.f, 25.f, 30.f);
        const std::string explanation = result.explain();

        EXPECT_NE(explanation.find("Damage 100.000"), std::string::npos);
        EXPECT_NE(explanation.find("Flat reduction"), std::string::npos);
        EXPECT_NE(explanation.find("Percentage reduction"), std::string::npos);
        EXPECT_NE(explanation.find("Resistance"), std::string::npos);
        EXPECT_NE(explanation.find("Final 42.000"), std::string::npos);
    }

    TEST(DamageMitigationTest, hundredThousandSettlementsStayUnderBudget)
    {
        constexpr int iterations = 100000;
        float checksum = 0.f;

        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < iterations; ++i)
            checksum += MWMechanics::calculateDamageMitigation(100.f + static_cast<float>(i % 10), 20.f, 25.f, 30.f)
                            .finalDamage;
        const auto end = std::chrono::steady_clock::now();

        const double elapsedMs = std::chrono::duration<double, std::milli>(end - start).count();
        EXPECT_LT(elapsedMs, 20.0);
        EXPECT_GT(checksum, 0.f);
    }
}
