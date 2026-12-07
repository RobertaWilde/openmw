#ifndef GAME_MWMECHANICS_ATTRIBUTEMODIFIERS_H
#define GAME_MWMECHANICS_ATTRIBUTEMODIFIERS_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace MWMechanics
{
    /// Source category of an attribute modifier. Declared in stacking priority order:
    /// lower enum values are applied before higher ones within the same modifier group.
    enum class ModifierSource : std::uint8_t
    {
        Ability = 0, ///< permanent abilities (race, birthsign)
        Spell, ///< active spell effects
        Enchantment, ///< enchanted item effects
        Alchemy, ///< potions and ingredients
        Script, ///< script-driven changes
        Console, ///< console commands, applied last
        Count
    };

    /// Modifier arithmetic kind. All Fixed modifiers form one group applied before
    /// the Percentage group, so the final value does not depend on insertion order.
    enum class ModifierType : std::uint8_t
    {
        Fixed = 0, ///< flat points added to the base value
        Percentage ///< percent (e.g. 25 == +25%) applied to the fixed-adjusted value
    };

    struct AttributeModifier
    {
        int mId = 0; ///< unique id within one attribute; re-adding an existing id replaces it
        ModifierSource mSource = ModifierSource::Ability;
        ModifierType mType = ModifierType::Fixed;
        float mValue = 0.f; ///< flat points or percent, depending on mType
        float mApplyTime = 0.f; ///< game time of application, secondary priority key
        float mDuration = -1.f; ///< seconds; <= 0 means permanent
        std::uint64_t mSequence = 0; ///< monotonic insertion counter, final tie-break
    };

    /// One entry of the settlement order output: the running attribute value after
    /// this modifier has been applied.
    struct SettlementStep
    {
        int mModifierId = 0;
        ModifierSource mSource = ModifierSource::Ability;
        ModifierType mType = ModifierType::Fixed;
        float mValue = 0.f;
        float mRunningValue = 0.f;
    };

    /// Table of "attribute -> modifier list -> priority -> settlement result".
    ///
    /// Every attribute owns a modifier list kept sorted by priority
    /// (modifier type group, then source, then application time, then insertion
    /// sequence). The settlement result is recalculated eagerly after every
    /// change (add / replace / remove / expiry) and cached, so reads are O(1).
    ///
    /// Settlement rule: result = clamp((base + sum(fixed)) * prod(1 + pct/100), lowerBound).
    /// The lower bound (default 0) clamps negative outcomes.
    class AttributeModifierTable
    {
    public:
        explicit AttributeModifierTable(float lowerBound = 0.f);

        void setBaseValue(int attribute, float baseValue);
        float getBaseValue(int attribute) const;

        /// Adds a modifier, or replaces it in place if \p modifierId already exists for
        /// this attribute (duplicate adds never stack twice). Recalculates the attribute.
        void addModifier(int attribute, int modifierId, ModifierSource source, ModifierType type, float value,
            float applyTime, float duration = -1.f);

        /// Removes a modifier. Returns false if it did not exist. Recalculates the attribute.
        bool removeModifier(int attribute, int modifierId);

        /// Removes all modifiers expired at \p time and recalculates affected attributes.
        void update(float time);

        /// Cached settlement result, clamped to the lower bound.
        float getModifiedValue(int attribute) const;

        /// The attribute's modifier list in priority (settlement) order.
        const std::vector<AttributeModifier>& getModifiers(int attribute) const;

        /// Settlement order output: every modifier in application order with the
        /// running value after its step, ending at the clamped result.
        std::vector<SettlementStep> getSettlementOrder(int attribute) const;

        /// Human-readable dump of the settlement order, for logging and debugging.
        std::string describeSettlement(int attribute) const;

        /// Recalculates every attribute from scratch (used by tests and benchmarks).
        void recalculateAll();

        std::size_t getAttributeCount() const { return mAttributes.size(); }
        float getLowerBound() const { return mLowerBound; }

    private:
        struct AttributeEntry
        {
            float mBaseValue = 0.f;
            float mResult = 0.f;
            std::vector<AttributeModifier> mModifiers; // kept sorted by priority
        };

        static bool hasHigherPriority(const AttributeModifier& lhs, const AttributeModifier& rhs);
        void recalculate(AttributeEntry& entry) const;
        AttributeEntry& getOrCreate(int attribute);

        float mLowerBound;
        std::uint64_t mNextSequence = 0;
        std::unordered_map<int, AttributeEntry> mAttributes;
    };
}

#endif
