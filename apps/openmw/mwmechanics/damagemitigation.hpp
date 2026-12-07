#ifndef MWMECHANICS_DAMAGEMITIGATION_H
#define MWMECHANICS_DAMAGEMITIGATION_H

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace MWMechanics
{
    /// The fixed order in which incoming damage is reduced.
    ///
    /// Keeping this as an enum makes the order part of the public contract instead of an
    /// implementation detail of a particular caller.
    enum class DamageReductionStage
    {
        Damage,
        FlatReduction,
        PercentageReduction,
        Resistance,
        Final,
    };

    /// The public, fixed settlement order. Callers must not reinterpret or reorder it.
    inline constexpr std::array<DamageReductionStage, 5> DamageReductionOrder{ DamageReductionStage::Damage,
        DamageReductionStage::FlatReduction, DamageReductionStage::PercentageReduction,
        DamageReductionStage::Resistance, DamageReductionStage::Final };

    /// One named resistance source. Values are percentage points, so 25 means 25%.
    /// A negative value is a weakness and amplifies the damage.
    struct DamageResistance
    {
        const char* source = nullptr;
        float percent = 0.f;
    };

    /// Input for a single damage settlement.
    ///
    /// The reductions are applied in this order:
    /// 1. flatReduction, as an absolute amount removed from the damage (armor or any other fixed mitigation);
    /// 2. percentageReduction, in percentage points of the remaining damage (0..100);
    /// 3. resistance, in percentage points, with all resistance sources added together.
    ///
    /// Positive resistance is capped at 100% (fully resisted). Negative resistance is not
    /// capped and amplifies damage. Damage and reductions cannot produce a negative result.
    struct DamageMitigationInput
    {
        float damage = 0.f;
        float flatReduction = 0.f;
        float percentageReduction = 0.f;
        float resistance = 0.f;
        std::span<const DamageResistance> resistances{};
    };

    /// One entry in the explainable mitigation chain.
    struct DamageMitigationStep
    {
        DamageReductionStage stage = DamageReductionStage::Damage;
        float input = 0.f;
        /// Positive values reduced damage; negative values amplified it.
        float reduction = 0.f;
        float result = 0.f;
        const char* source = nullptr;
    };

    /// A settlement record containing the original damage, the reduction chain,
    /// every intermediate result, and the final damage.
    ///
    /// The record is fixed-size and does not allocate. String allocation only happens
    /// when explain() is explicitly requested.
    struct DamageMitigationResult
    {
        static constexpr std::size_t MaxSteps = 5;

        float damage = 0.f;
        float finalDamage = 0.f;
        std::array<DamageMitigationStep, MaxSteps> steps{};
        std::size_t stepCount = 0;

        std::span<const DamageMitigationStep> chain() const { return { steps.data(), stepCount }; }
        std::span<const DamageMitigationStep> reductionChain() const { return chain(); }
        float totalReduction() const { return damage - finalDamage; }

        /// Human-readable form of the complete chain.
        std::string explain() const;
    };

    using DamageMitigationRecord = DamageMitigationResult;

    /// Calculate damage using the fixed mitigation order above.
    DamageMitigationResult calculateDamageMitigation(const DamageMitigationInput& input);

    DamageMitigationResult calculateDamageMitigation(
        float damage, float flatReduction, float percentageReduction, float resistance);

    DamageMitigationResult calculateDamageMitigation(
        float damage, float flatReduction, float percentageReduction,
        std::span<const DamageResistance> resistances);

    /// Apply only the resistance stage as a multiplier. This is used where the rest of
    /// the damage path already has its own established calculation.
    float calculateResistanceMultiplier(float resistancePercent);

    std::string_view getDamageReductionStageName(DamageReductionStage stage);
}

#endif
