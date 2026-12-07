#include "attributemodifiers.hpp"

#include <algorithm>
#include <sstream>
#include <stdexcept>

namespace MWMechanics
{
    namespace
    {
        std::string_view sourceName(ModifierSource source)
        {
            switch (source)
            {
                case ModifierSource::Ability:
                    return "Ability";
                case ModifierSource::Spell:
                    return "Spell";
                case ModifierSource::Enchantment:
                    return "Enchantment";
                case ModifierSource::Alchemy:
                    return "Alchemy";
                case ModifierSource::Script:
                    return "Script";
                case ModifierSource::Console:
                    return "Console";
                case ModifierSource::Count:
                    break;
            }
            return "Unknown";
        }

        bool isExpired(const AttributeModifier& modifier, float time)
        {
            return modifier.mDuration > 0.f && modifier.mApplyTime + modifier.mDuration <= time;
        }
    }

    AttributeModifierTable::AttributeModifierTable(float lowerBound)
        : mLowerBound(lowerBound)
    {
    }

    bool AttributeModifierTable::hasHigherPriority(const AttributeModifier& lhs, const AttributeModifier& rhs)
    {
        // Fixed group settles before the Percentage group; within a group order by
        // source type, then application time, then insertion sequence for a
        // deterministic result even when all other keys are equal.
        if (lhs.mType != rhs.mType)
            return lhs.mType < rhs.mType;
        if (lhs.mSource != rhs.mSource)
            return lhs.mSource < rhs.mSource;
        if (lhs.mApplyTime != rhs.mApplyTime)
            return lhs.mApplyTime < rhs.mApplyTime;
        return lhs.mSequence < rhs.mSequence;
    }

    AttributeModifierTable::AttributeEntry& AttributeModifierTable::getOrCreate(int attribute)
    {
        return mAttributes.try_emplace(attribute).first->second;
    }

    void AttributeModifierTable::recalculate(AttributeEntry& entry) const
    {
        float value = entry.mBaseValue;
        for (const AttributeModifier& modifier : entry.mModifiers)
        {
            if (modifier.mType == ModifierType::Fixed)
                value += modifier.mValue;
            else
                value *= 1.f + modifier.mValue / 100.f;
        }
        entry.mResult = std::max(value, mLowerBound);
    }

    void AttributeModifierTable::setBaseValue(int attribute, float baseValue)
    {
        AttributeEntry& entry = getOrCreate(attribute);
        entry.mBaseValue = baseValue;
        recalculate(entry);
    }

    float AttributeModifierTable::getBaseValue(int attribute) const
    {
        const auto it = mAttributes.find(attribute);
        return it == mAttributes.end() ? 0.f : it->second.mBaseValue;
    }

    void AttributeModifierTable::addModifier(int attribute, int modifierId, ModifierSource source, ModifierType type,
        float value, float applyTime, float duration)
    {
        if (source >= ModifierSource::Count)
            throw std::invalid_argument("AttributeModifierTable::addModifier: invalid modifier source");

        AttributeEntry& entry = getOrCreate(attribute);
        std::vector<AttributeModifier>& modifiers = entry.mModifiers;

        // Duplicate add: replace the existing modifier instead of stacking it twice.
        const auto existing = std::find_if(
            modifiers.begin(), modifiers.end(), [&](const AttributeModifier& m) { return m.mId == modifierId; });
        if (existing != modifiers.end())
            modifiers.erase(existing);

        AttributeModifier modifier;
        modifier.mId = modifierId;
        modifier.mSource = source;
        modifier.mType = type;
        modifier.mValue = value;
        modifier.mApplyTime = applyTime;
        modifier.mDuration = duration;
        modifier.mSequence = mNextSequence++;

        const auto pos
            = std::lower_bound(modifiers.begin(), modifiers.end(), modifier, hasHigherPriority);
        modifiers.insert(pos, modifier);

        recalculate(entry);
    }

    bool AttributeModifierTable::removeModifier(int attribute, int modifierId)
    {
        const auto it = mAttributes.find(attribute);
        if (it == mAttributes.end())
            return false;

        std::vector<AttributeModifier>& modifiers = it->second.mModifiers;
        const auto existing = std::find_if(
            modifiers.begin(), modifiers.end(), [&](const AttributeModifier& m) { return m.mId == modifierId; });
        if (existing == modifiers.end())
            return false;

        modifiers.erase(existing);
        recalculate(it->second);
        return true;
    }

    void AttributeModifierTable::update(float time)
    {
        for (auto& [attribute, entry] : mAttributes)
        {
            std::vector<AttributeModifier>& modifiers = entry.mModifiers;
            const auto newEnd = std::remove_if(
                modifiers.begin(), modifiers.end(), [&](const AttributeModifier& m) { return isExpired(m, time); });
            if (newEnd != modifiers.end())
            {
                modifiers.erase(newEnd, modifiers.end());
                recalculate(entry);
            }
        }
    }

    float AttributeModifierTable::getModifiedValue(int attribute) const
    {
        const auto it = mAttributes.find(attribute);
        return it == mAttributes.end() ? 0.f : it->second.mResult;
    }

    const std::vector<AttributeModifier>& AttributeModifierTable::getModifiers(int attribute) const
    {
        static const std::vector<AttributeModifier> sEmpty;
        const auto it = mAttributes.find(attribute);
        return it == mAttributes.end() ? sEmpty : it->second.mModifiers;
    }

    std::vector<SettlementStep> AttributeModifierTable::getSettlementOrder(int attribute) const
    {
        std::vector<SettlementStep> steps;
        const auto it = mAttributes.find(attribute);
        if (it == mAttributes.end())
            return steps;

        const AttributeEntry& entry = it->second;
        steps.reserve(entry.mModifiers.size());
        float running = entry.mBaseValue;
        for (const AttributeModifier& modifier : entry.mModifiers)
        {
            if (modifier.mType == ModifierType::Fixed)
                running += modifier.mValue;
            else
                running *= 1.f + modifier.mValue / 100.f;
            steps.push_back(
                SettlementStep{ modifier.mId, modifier.mSource, modifier.mType, modifier.mValue, running });
        }
        return steps;
    }

    std::string AttributeModifierTable::describeSettlement(int attribute) const
    {
        std::ostringstream stream;
        stream << "attribute " << attribute << ": base=" << getBaseValue(attribute);
        for (const SettlementStep& step : getSettlementOrder(attribute))
        {
            stream << " -> [" << sourceName(step.mSource)
                   << (step.mType == ModifierType::Fixed ? " fixed " : " pct ") << step.mValue << " (#"
                   << step.mModifierId << ")] = " << step.mRunningValue;
        }
        stream << " => result=" << getModifiedValue(attribute);
        return stream.str();
    }

    void AttributeModifierTable::recalculateAll()
    {
        for (auto& [attribute, entry] : mAttributes)
            recalculate(entry);
    }
}
