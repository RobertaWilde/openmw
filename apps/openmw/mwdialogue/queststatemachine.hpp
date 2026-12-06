#ifndef GAME_MWDIALOGUE_QUESTSTATEMACHINE_H
#define GAME_MWDIALOGUE_QUESTSTATEMACHINE_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <components/esm/refid.hpp>

namespace ESM
{
    struct Dialogue;
}

namespace MWDialogue
{
    /// The lifecycle state of a quest. A stage is only meaningful together with its status.
    enum class QuestStatus : std::uint8_t
    {
        NotStarted = 0,
        Active = 1,
        Completed = 2,
        Failed = 3,
        Abandoned = 4,
    };

    bool isTerminalQuestStatus(QuestStatus status);
    std::string_view getQuestStatusName(QuestStatus status);

    enum class QuestTransitionKind : std::uint8_t
    {
        Start = 0,
        Advance = 1,
        Branch = 2,
        Rollback = 3,
        Finish = 4,
        Fail = 5,
        Abandon = 6,
        Reaccept = 7,
        Restart = 8,
    };

    std::string_view getQuestTransitionKindName(QuestTransitionKind kind);

    enum class QuestTransitionSource : std::uint8_t
    {
        System = 0,
        Dialogue = 1,
        Script = 2,
        Lua = 3,
    };

    enum class QuestTransitionError : std::uint8_t
    {
        None = 0,
        UnknownQuest = 1,
        SourceStageDeleted = 2,
        TargetStageDeleted = 3,
        UnknownTargetStage = 4,
        InvalidTargetStatus = 5,
        TransitionNotAllowed = 6,
        PrerequisiteFailed = 7,
        StaleState = 8,
        AmbiguousSources = 9,
        InvalidRequest = 10,
    };

    std::string_view getQuestTransitionErrorName(QuestTransitionError error);

    struct QuestStateSnapshot
    {
        int mStage = 0;
        QuestStatus mStatus = QuestStatus::NotStarted;
        std::uint64_t mRevision = 0;
    };

    struct QuestTransitionRequest
    {
        ESM::RefId mQuestId;
        QuestStateSnapshot mExpected;
        int mTargetStage = 0;
        QuestStatus mTargetStatus = QuestStatus::Active;
        QuestTransitionKind mKind = QuestTransitionKind::Advance;
        QuestTransitionSource mSource = QuestTransitionSource::System;
        ESM::RefId mSourceId;
    };

    struct QuestTransitionResult
    {
        QuestTransitionError mError = QuestTransitionError::None;

        bool isValid() const { return mError == QuestTransitionError::None; }
    };

    using QuestPrerequisite
        = std::function<bool(const QuestStateSnapshot& current, const QuestTransitionRequest& request)>;

    struct QuestTransitionRule
    {
        int mTargetStage = 0;
        QuestStatus mTargetStatus = QuestStatus::Active;
        QuestTransitionKind mKind = QuestTransitionKind::Advance;
        QuestPrerequisite mPrerequisite;
        std::string mPrerequisiteName;
    };

    /// One row of the quest -> stage -> prerequisite -> allowed transitions table.
    struct QuestStageRule
    {
        ESM::RefId mQuestId;
        int mStage = 0;
        QuestStatus mStatus = QuestStatus::Active;
        QuestPrerequisite mPrerequisite;
        std::string mPrerequisiteName;
        std::vector<QuestTransitionRule> mAllowedTransitions;
        std::vector<ESM::RefId> mSources;
        bool mAmbiguousSources = false;
    };

    class QuestTransitionTable
    {
    public:
        /// Add a table row. A second source defining a conflicting row marks the row ambiguous.
        bool addStage(QuestStageRule rule, const ESM::RefId& source = {});

        /// Add an allowed edge to an existing (or implicitly created) row.
        bool addTransition(const ESM::RefId& questId, int fromStage, QuestStatus fromStatus,
            QuestTransitionRule transition, const ESM::RefId& source = {});

        /// Build the default table for a quest from its dialogue record. This includes the
        /// sequential stage graph, failure/abandonment branches and reacceptance to earlier stages.
        bool loadQuest(const ESM::RefId& questId, const ESM::Dialogue& dialogue, const ESM::RefId& source = {});

        /// Remove a stage from the current table. A later transition to it is reported as deleted.
        bool removeStage(const ESM::RefId& questId, int stage);

        bool hasQuest(const ESM::RefId& questId) const;

        std::optional<int> getInitialStage(const ESM::RefId& questId) const;

        const QuestStageRule* findStage(const ESM::RefId& questId, int stage, QuestStatus status) const;

        /// Validate against the supplied snapshot. Prerequisites are evaluated at the time of this call.
        QuestTransitionResult validate(
            const QuestStateSnapshot& current, const QuestTransitionRequest& request) const;

        std::size_t getRuleCount() const { return mRows.size(); }

    private:
        struct Key
        {
            ESM::RefId mQuestId;
            int mStage = 0;
            QuestStatus mStatus = QuestStatus::NotStarted;

            bool operator==(const Key&) const = default;
        };

        struct KeyHash
        {
            std::size_t operator()(const Key& key) const noexcept
            {
                return std::hash<ESM::RefId>{}(key.mQuestId) ^ (static_cast<std::size_t>(key.mStage) << 1)
                    ^ (static_cast<std::size_t>(key.mStatus) << 9);
            }
        };

        struct QuestMetadata
        {
            std::set<int> mStages;
            std::set<int> mDeletedStages;
            std::set<ESM::RefId> mLoadedSources;
            std::optional<int> mInitialStage;
            bool mAmbiguousSources = false;
        };

        static bool isSameTransition(const QuestTransitionRule& left, const QuestTransitionRule& right);
        static bool isSamePrerequisite(const QuestStageRule& left, const QuestStageRule& right);

        std::unordered_map<Key, QuestStageRule, KeyHash> mRows;
        std::unordered_map<ESM::RefId, QuestMetadata> mQuests;
    };
}

#endif
