#ifndef GAME_MWMECHANICS_RESPAWNPROTECTION_H
#define GAME_MWMECHANICS_RESPAWNPROTECTION_H

#include <cstdint>

namespace MWMechanics
{
    /// Deterministic protection window started by an actor resurrection.
    ///
    /// The window only suppresses observable health loss. Damage is never queued and
    /// replayed when the window ends, so a frame crossing the boundary applies only
    /// the damage produced by that frame.
    class RespawnProtection
    {
    public:
        static constexpr float DefaultDurationSeconds = 3.0f;

        struct HealthSettlement
        {
            float requestedLoss = 0.0f;
            float observableLoss = 0.0f;
            bool invulnerable = false;
            std::uint64_t settlementSequence = 0;
        };

        RespawnProtection() = default;

        /// Starts a fresh window. Repeated calls reset the timer and advance the
        /// resurrection count without carrying state from the previous window.
        void arm(float durationSeconds = DefaultDurationSeconds);
        void disarm();

        /// Advances the window using simulated frame time. Non-positive or non-finite
        /// time leaves the state unchanged.
        void advance(float seconds);

        bool isActive() const { return mRemainingSeconds > 0.0f; }
        float getRemainingSeconds() const { return mRemainingSeconds; }
        float getDurationSeconds() const { return mDurationSeconds; }
        std::uint32_t getRespawnCount() const { return mRespawnCount; }
        std::uint64_t getSettlementCount() const { return mSettlementCount; }
        float getBlockedHealthLoss() const { return mBlockedHealthLoss; }

        /// Returns the damage that may reach health after applying the current rule.
        float filterHealthLoss(float loss) const;

        /// Applies the rule to a health-current transition. Damage during the window
        /// is retained at the previous current value; healing and normal writes pass.
        float resolveHealthCurrent(float previousCurrent, float candidateCurrent) const;

        /// Records one health-loss settlement and returns the observable result.
        HealthSettlement settleHealthLoss(float loss);

    private:
        double mDurationSeconds = 0.0;
        double mRemainingSeconds = 0.0;
        std::uint32_t mRespawnCount = 0;
        std::uint64_t mSettlementCount = 0;
        float mBlockedHealthLoss = 0.0f;
    };
}

#endif
