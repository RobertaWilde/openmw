#include "respawnprotection.hpp"

#include <algorithm>
#include <cmath>

namespace MWMechanics
{
    void RespawnProtection::arm(float durationSeconds)
    {
        mDurationSeconds = static_cast<double>(std::max(0.0f, durationSeconds));
        mRemainingSeconds = mDurationSeconds;
        ++mRespawnCount;
    }

    void RespawnProtection::disarm()
    {
        mRemainingSeconds = 0.0;
        mDurationSeconds = 0.0;
    }

    void RespawnProtection::advance(float seconds)
    {
        if (mRemainingSeconds <= 0.0 || !std::isfinite(seconds) || seconds <= 0.0f)
            return;

        mRemainingSeconds = std::max(0.0, mRemainingSeconds - static_cast<double>(seconds));
    }

    float RespawnProtection::filterHealthLoss(float loss) const
    {
        const float requested = std::max(0.0f, loss);
        return isActive() ? 0.0f : requested;
    }

    float RespawnProtection::resolveHealthCurrent(float previousCurrent, float candidateCurrent) const
    {
        if (isActive() && candidateCurrent < previousCurrent)
            return previousCurrent;
        return candidateCurrent;
    }

    RespawnProtection::HealthSettlement RespawnProtection::settleHealthLoss(float loss)
    {
        ++mSettlementCount;

        HealthSettlement settlement;
        settlement.requestedLoss = std::max(0.0f, loss);
        settlement.observableLoss = filterHealthLoss(settlement.requestedLoss);
        settlement.invulnerable = isActive();
        settlement.settlementSequence = mSettlementCount;

        mBlockedHealthLoss += settlement.requestedLoss - settlement.observableLoss;
        return settlement;
    }
}
