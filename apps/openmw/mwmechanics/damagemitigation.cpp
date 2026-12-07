#include "damagemitigation.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <sstream>

namespace
{
    float sanitizeDamage(float value)
    {
        if (!std::isfinite(value) || value <= 0.f)
            return 0.f;
        return value;
    }

    float sanitizeReduction(float value)
    {
        if (!std::isfinite(value) || value <= 0.f)
            return 0.f;
        return value;
    }

    float sanitizePercentage(float value)
    {
        if (!std::isfinite(value))
            return 0.f;
        return std::clamp(value, 0.f, 100.f);
    }

    float sanitizeFinite(float value)
    {
        if (std::isnan(value))
            return 0.f;
        return std::clamp(value, 0.f, std::numeric_limits<float>::max());
    }
}

namespace MWMechanics
{
    std::string_view getDamageReductionStageName(DamageReductionStage stage)
    {
        switch (stage)
        {
            case DamageReductionStage::Damage:
                return "Damage";
            case DamageReductionStage::FlatReduction:
                return "Flat reduction";
            case DamageReductionStage::PercentageReduction:
                return "Percentage reduction";
            case DamageReductionStage::Resistance:
                return "Resistance";
            case DamageReductionStage::Final:
                return "Final";
        }
        return "Unknown";
    }

    float calculateResistanceMultiplier(float resistancePercent)
    {
        if (std::isnan(resistancePercent))
            return 1.f;

        // Positive resistance fully mitigates at 100%. Negative resistance represents
        // weakness and deliberately increases the multiplier above one.
        const float effectiveResistance = std::min(resistancePercent, 100.f);
        return 1.f - effectiveResistance / 100.f;
    }

    DamageMitigationResult calculateDamageMitigation(const DamageMitigationInput& input)
    {
        DamageMitigationResult result;
        result.damage = sanitizeDamage(input.damage);

        float current = result.damage;
        auto addStep = [&result](DamageReductionStage stage, float stepInput, float reduction, float stepResult,
                            const char* source = nullptr) {
            result.steps[result.stepCount++] = { stage, stepInput, reduction, stepResult, source };
        };

        addStep(DamageReductionStage::Damage, current, 0.f, current);

        const float flatReduction = sanitizeReduction(input.flatReduction);
        const float flatApplied = std::min(current, flatReduction);
        const float afterFlat = current - flatApplied;
        addStep(DamageReductionStage::FlatReduction, current, flatApplied, afterFlat);
        current = afterFlat;

        const float percentage = sanitizePercentage(input.percentageReduction);
        const float percentageApplied = current * percentage / 100.f;
        const float afterPercentage = current - percentageApplied;
        addStep(DamageReductionStage::PercentageReduction, current, percentageApplied, afterPercentage);
        current = afterPercentage;

        float totalResistance = 0.f;
        if (std::isfinite(input.resistance))
            totalResistance += input.resistance;

        for (const DamageResistance& resistance : input.resistances)
        {
            if (std::isfinite(resistance.percent))
                totalResistance += resistance.percent;
        }

        const float resistanceMultiplier = calculateResistanceMultiplier(totalResistance);
        const float afterResistance = sanitizeFinite(current * resistanceMultiplier);
        addStep(DamageReductionStage::Resistance, current, current - afterResistance, afterResistance, "combined");
        current = afterResistance;

        result.finalDamage = current;
        addStep(DamageReductionStage::Final, current, result.totalReduction(), current);

        return result;
    }

    DamageMitigationResult calculateDamageMitigation(
        float damage, float flatReduction, float percentageReduction, float resistance)
    {
        DamageMitigationInput input;
        input.damage = damage;
        input.flatReduction = flatReduction;
        input.percentageReduction = percentageReduction;
        input.resistance = resistance;
        return calculateDamageMitigation(input);
    }

    DamageMitigationResult calculateDamageMitigation(
        float damage, float flatReduction, float percentageReduction, std::span<const DamageResistance> resistances)
    {
        DamageMitigationInput input;
        input.damage = damage;
        input.flatReduction = flatReduction;
        input.percentageReduction = percentageReduction;
        input.resistances = resistances;
        return calculateDamageMitigation(input);
    }

    std::string DamageMitigationResult::explain() const
    {
        std::ostringstream stream;
        stream << std::fixed << std::setprecision(3);

        bool first = true;
        for (const DamageMitigationStep& step : chain())
        {
            if (!first)
                stream << " -> ";
            first = false;

            stream << getDamageReductionStageName(step.stage);
            if (step.stage == DamageReductionStage::Damage)
            {
                stream << ' ' << step.result;
                continue;
            }

            if (step.stage == DamageReductionStage::Final)
            {
                stream << ' ' << step.result;
                continue;
            }

            if (step.stage == DamageReductionStage::FlatReduction)
            {
                stream << " (-" << step.reduction << ") = " << step.result;
                continue;
            }

            const float percent = step.input > 0.f ? step.reduction / step.input * 100.f : 0.f;
            stream << " (" << -percent << "%, " << -step.reduction << ") = " << step.result;
        }

        stream << " [total reduction: " << totalReduction() << ']';
        return stream.str();
    }
}
