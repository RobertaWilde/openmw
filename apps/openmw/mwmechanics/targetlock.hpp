#ifndef GAME_MWMECHANICS_TARGETLOCK_H
#define GAME_MWMECHANICS_TARGETLOCK_H

#include <components/esm/formid.hpp>

#include <cstdint>
#include <optional>

namespace MWMechanics
{
    /// Tracks the single target the player is currently locked onto.
    ///
    /// The lock is keyed by reference number so it survives cell changes and never
    /// keeps a raw pointer to a destroyed object. All consumers (camera and spell
    /// targeting) must query this object instead of keeping their own copy.
    class TargetLock
    {
    public:
        struct UpdateResult
        {
            /// Target that was locked before this update, if any.
            std::optional<ESM::RefNum> previous;
            /// Target that is locked after this update, if any.
            std::optional<ESM::RefNum> current;
            /// True when the identity of the locked target changed.
            bool changed = false;
            /// True when the previous target was dropped by this update.
            bool previousReleased = false;
        };

        /// Selects the target currently picked by the player.
        ///
        /// A dead, removed or disabled target is never adopted. When the old target
        /// died during the same update in which another target was selected, the new
        /// target is installed in the same state transition, so the lock never
        /// transiently becomes empty.
        template <class IsValid>
        UpdateResult update(const std::optional<ESM::RefNum>& selected, IsValid&& isValid)
        {
            UpdateResult result;

            if (selected && isValid(*selected))
            {
                if (!mCurrent || !(*mCurrent == *selected))
                {
                    result.previous = mCurrent;
                    result.previousReleased = mCurrent.has_value();
                    result.changed = true;
                    ++mSwitchCount;
                }
                mCurrent = selected;
                result.current = mCurrent;
                return result;
            }

            if (mCurrent)
            {
                result.previous = mCurrent;
                result.previousReleased = true;
                result.changed = true;
                mCurrent.reset();
            }
            return result;
        }

        void reset()
        {
            mCurrent.reset();
        }

        const std::optional<ESM::RefNum>& get() const { return mCurrent; }

        bool isLocked() const { return mCurrent.has_value(); }

        std::uint64_t getSwitchCount() const { return mSwitchCount; }

        /// Number of locks retained by this object. The lock is a single slot by
        /// construction, so this is always at most one.
        std::uint32_t getActiveLockCount() const { return mCurrent ? 1u : 0u; }

        /// Number of stale locks retained after the current target. Always zero.
        std::uint32_t getResidualLockCount() const { return 0u; }

    private:
        std::optional<ESM::RefNum> mCurrent;
        std::uint64_t mSwitchCount = 0;
    };
}

#endif
