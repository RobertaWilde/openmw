#include "queststatemachine.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <utility>

#include <components/esm3/loaddial.hpp>

namespace MWDialogue
{
    namespace
    {
        struct StageInfo
        {
            bool mFinished = false;
        };

        QuestTransitionRule makeTransition(
            int targetStage, QuestStatus targetStatus, QuestTransitionKind kind)
        {
            QuestTransitionRule transition;
            transition.mTargetStage = targetStage;
            transition.mTargetStatus = targetStatus;
            transition.mKind = kind;
            return transition;
        }
    }

    bool isTerminalQuestStatus(QuestStatus status)
    {
        return status == QuestStatus::Completed || status == QuestStatus::Failed
            || status == QuestStatus::Abandoned;
    }

    std::string_view getQuestStatusName(QuestStatus status)
    {
        switch (status)
        {
            case QuestStatus::NotStarted:
                return "not_started";
            case QuestStatus::Active:
                return "active";
            case QuestStatus::Completed:
                return "completed";
            case QuestStatus::Failed:
                return "failed";
            case QuestStatus::Abandoned:
                return "abandoned";
        }

        return "unknown";
    }

    std::string_view getQuestTransitionKindName(QuestTransitionKind kind)
    {
        switch (kind)
        {
            case QuestTransitionKind::Start:
                return "start";
            case QuestTransitionKind::Advance:
                return "advance";
            case QuestTransitionKind::Branch:
                return "branch";
            case QuestTransitionKind::Rollback:
                return "rollback";
            case QuestTransitionKind::Finish:
                return "finish";
            case QuestTransitionKind::Fail:
                return "fail";
            case QuestTransitionKind::Abandon:
                return "abandon";
            case QuestTransitionKind::Reaccept:
                return "reaccept";
            case QuestTransitionKind::Restart:
                return "restart";
        }

        return "unknown";
    }

    std::string_view getQuestTransitionErrorName(QuestTransitionError error)
    {
        switch (error)
        {
            case QuestTransitionError::None:
                return "none";
            case QuestTransitionError::UnknownQuest:
                return "unknown_quest";
            case QuestTransitionError::SourceStageDeleted:
                return "source_stage_deleted";
            case QuestTransitionError::TargetStageDeleted:
                return "target_stage_deleted";
            case QuestTransitionError::UnknownTargetStage:
                return "unknown_target_stage";
            case QuestTransitionError::InvalidTargetStatus:
                return "invalid_target_status";
            case QuestTransitionError::TransitionNotAllowed:
                return "transition_not_allowed";
            case QuestTransitionError::PrerequisiteFailed:
                return "prerequisite_failed";
            case QuestTransitionError::StaleState:
                return "stale_state";
            case QuestTransitionError::AmbiguousSources:
                return "ambiguous_sources";
            case QuestTransitionError::InvalidRequest:
                return "invalid_request";
        }

        return "unknown";
    }

    bool QuestTransitionTable::isSameTransition(
        const QuestTransitionRule& left, const QuestTransitionRule& right)
    {
        const bool leftHasPrerequisite = static_cast<bool>(left.mPrerequisite);
        const bool rightHasPrerequisite = static_cast<bool>(right.mPrerequisite);
        return left.mTargetStage == right.mTargetStage && left.mTargetStatus == right.mTargetStatus
            && left.mKind == right.mKind && left.mPrerequisiteName == right.mPrerequisiteName
            && leftHasPrerequisite == rightHasPrerequisite
            && (!leftHasPrerequisite || !left.mPrerequisiteName.empty());
    }

    bool QuestTransitionTable::isSamePrerequisite(const QuestStageRule& left, const QuestStageRule& right)
    {
        const bool leftHasPrerequisite = static_cast<bool>(left.mPrerequisite);
        const bool rightHasPrerequisite = static_cast<bool>(right.mPrerequisite);
        return left.mPrerequisiteName == right.mPrerequisiteName
            && leftHasPrerequisite == rightHasPrerequisite
            && (!leftHasPrerequisite || !left.mPrerequisiteName.empty());
    }

    bool QuestTransitionTable::addStage(QuestStageRule rule, const ESM::RefId& source)
    {
        if (rule.mQuestId.empty())
            return false;

        auto& metadata = mQuests[rule.mQuestId];
        if (rule.mStatus != QuestStatus::NotStarted)
        {
            metadata.mStages.insert(rule.mStage);
            if (!metadata.mInitialStage || rule.mStage < *metadata.mInitialStage)
                metadata.mInitialStage = rule.mStage;
        }

        if (!source.empty())
            metadata.mLoadedSources.insert(source);

        Key key{ rule.mQuestId, rule.mStage, rule.mStatus };
        auto existing = mRows.find(key);
        if (existing == mRows.end())
        {
            if (!source.empty())
                rule.mSources.push_back(source);
            mRows.emplace(key, std::move(rule));
            return true;
        }

        QuestStageRule& row = existing->second;
        const bool newSource = !source.empty() && row.mSources.end() == std::ranges::find(row.mSources, source);

        if (rule.mPrerequisite)
        {
            if (!row.mPrerequisite)
            {
                row.mPrerequisite = std::move(rule.mPrerequisite);
                row.mPrerequisiteName = std::move(rule.mPrerequisiteName);
            }
            else if (!isSamePrerequisite(row, rule))
            {
                row.mAmbiguousSources = true;
                metadata.mAmbiguousSources = true;
            }
        }

        for (QuestTransitionRule& transition : rule.mAllowedTransitions)
        {
            auto duplicate = std::ranges::find_if(row.mAllowedTransitions, [&](const QuestTransitionRule& candidate) {
                return candidate.mTargetStage == transition.mTargetStage
                    && candidate.mTargetStatus == transition.mTargetStatus && candidate.mKind == transition.mKind;
            });

            if (duplicate == row.mAllowedTransitions.end())
                row.mAllowedTransitions.push_back(std::move(transition));
            else if (!isSameTransition(*duplicate, transition))
            {
                row.mAmbiguousSources = true;
                metadata.mAmbiguousSources = true;
            }
        }

        if (newSource)
            row.mSources.push_back(source);

        return !row.mAmbiguousSources;
    }

    bool QuestTransitionTable::addTransition(const ESM::RefId& questId, int fromStage, QuestStatus fromStatus,
        QuestTransitionRule transition, const ESM::RefId& source)
    {
        if (questId.empty())
            return false;

        Key key{ questId, fromStage, fromStatus };
        QuestStageRule* row = nullptr;
        auto existing = mRows.find(key);
        if (existing == mRows.end())
        {
            QuestStageRule newRow;
            newRow.mQuestId = questId;
            newRow.mStage = fromStage;
            newRow.mStatus = fromStatus;
            auto [inserted, _] = mRows.emplace(key, std::move(newRow));
            row = &inserted->second;
        }
        else
        {
            row = &existing->second;
        }

        auto& metadata = mQuests[questId];
        if (!source.empty())
            metadata.mLoadedSources.insert(source);

        if (fromStatus != QuestStatus::NotStarted)
        {
            metadata.mStages.insert(fromStage);
            if (!metadata.mInitialStage || fromStage < *metadata.mInitialStage)
                metadata.mInitialStage = fromStage;
        }

        auto duplicate = std::ranges::find_if(row->mAllowedTransitions, [&](const QuestTransitionRule& candidate) {
            return candidate.mTargetStage == transition.mTargetStage
                && candidate.mTargetStatus == transition.mTargetStatus && candidate.mKind == transition.mKind;
        });

        if (!source.empty() && row->mSources.end() == std::ranges::find(row->mSources, source))
            row->mSources.push_back(source);

        if (duplicate == row->mAllowedTransitions.end())
            row->mAllowedTransitions.push_back(std::move(transition));
        else if (!isSameTransition(*duplicate, transition))
        {
            row->mAmbiguousSources = true;
            mQuests[questId].mAmbiguousSources = true;
        }

        return !row->mAmbiguousSources;
    }

    bool QuestTransitionTable::loadQuest(
        const ESM::RefId& questId, const ESM::Dialogue& dialogue, const ESM::RefId& source)
    {
        if (questId.empty() || dialogue.mId.empty() || dialogue.mId != questId)
            return false;

        auto& metadata = mQuests[questId];
        if (!source.empty())
        {
            metadata.mLoadedSources.insert(source);
        }
        else if (!metadata.mLoadedSources.empty())
        {
            return !metadata.mAmbiguousSources;
        }

        std::map<int, StageInfo> stages;
        for (const ESM::DialInfo& info : dialogue.mInfo)
        {
            const int stage = info.mData.mJournalIndex;
            if (stage < 0)
                continue;

            StageInfo& stageInfo = stages[stage];
            if (info.mQuestStatus == ESM::DialInfo::QS_Finished)
                stageInfo.mFinished = true;
        }

        if (stages.empty())
            return false;

        const int initialStage = stages.begin()->first;

        for (const auto& entry : stages)
        {
            const int stage = entry.first;
            QuestStageRule stageRule;
            stageRule.mQuestId = questId;
            stageRule.mStage = stage;
            stageRule.mStatus = QuestStatus::Active;
            addStage(std::move(stageRule), source);

            addTransition(
                questId, stage, QuestStatus::Active,
                makeTransition(stage, QuestStatus::Failed, QuestTransitionKind::Fail), source);
            addTransition(
                questId, stage, QuestStatus::Active,
                makeTransition(stage, QuestStatus::Abandoned, QuestTransitionKind::Abandon), source);

            addTransition(questId, stage, QuestStatus::Active,
                makeTransition(stage, QuestStatus::Completed, QuestTransitionKind::Finish), source);

            addTransition(questId, stage, QuestStatus::Completed,
                makeTransition(stage, QuestStatus::Active, QuestTransitionKind::Restart), source);

            for (const auto& rollbackEntry : stages)
            {
                const int rollbackStage = rollbackEntry.first;
                if (rollbackStage > stage)
                    break;

                if (rollbackStage < stage)
                {
                    addTransition(questId, stage, QuestStatus::Active,
                        makeTransition(rollbackStage, QuestStatus::Active, QuestTransitionKind::Rollback), source);
                }
                addTransition(questId, stage, QuestStatus::Failed,
                    makeTransition(rollbackStage, QuestStatus::Active, QuestTransitionKind::Reaccept), source);
                addTransition(questId, stage, QuestStatus::Abandoned,
                    makeTransition(rollbackStage, QuestStatus::Active, QuestTransitionKind::Reaccept), source);
            }
        }

        QuestStageRule startRule;
        startRule.mQuestId = questId;
        startRule.mStage = 0;
        startRule.mStatus = QuestStatus::NotStarted;
        addStage(std::move(startRule), source);
        addTransition(questId, 0, QuestStatus::NotStarted,
            makeTransition(initialStage, QuestStatus::Active, QuestTransitionKind::Start), source);

        if (stages.begin()->second.mFinished)
        {
            addTransition(questId, 0, QuestStatus::NotStarted,
                makeTransition(initialStage, QuestStatus::Completed, QuestTransitionKind::Finish), source);
        }

        auto stageIter = stages.begin();
        auto nextIter = std::next(stageIter);
        for (; nextIter != stages.end(); ++stageIter, ++nextIter)
        {
            addTransition(questId, stageIter->first, QuestStatus::Active,
                makeTransition(nextIter->first, QuestStatus::Active, QuestTransitionKind::Advance), source);
            addTransition(questId, stageIter->first, QuestStatus::Active,
                makeTransition(nextIter->first, QuestStatus::Completed, QuestTransitionKind::Finish), source);
            addTransition(questId, stageIter->first, QuestStatus::Completed,
                makeTransition(nextIter->first, QuestStatus::Active, QuestTransitionKind::Restart), source);
        }

        return !metadata.mAmbiguousSources;
    }

    bool QuestTransitionTable::removeStage(const ESM::RefId& questId, int stage)
    {
        auto quest = mQuests.find(questId);
        if (quest == mQuests.end())
            return false;

        quest->second.mStages.erase(stage);
        quest->second.mDeletedStages.insert(stage);

        for (auto iter = mRows.begin(); iter != mRows.end();)
        {
            if (iter->first.mQuestId == questId && iter->first.mStage == stage)
                iter = mRows.erase(iter);
            else
                ++iter;
        }

        return true;
    }

    bool QuestTransitionTable::hasQuest(const ESM::RefId& questId) const
    {
        return mQuests.find(questId) != mQuests.end();
    }

    std::optional<int> QuestTransitionTable::getInitialStage(const ESM::RefId& questId) const
    {
        auto iter = mQuests.find(questId);
        if (iter == mQuests.end())
            return std::nullopt;

        return iter->second.mInitialStage;
    }

    const QuestStageRule* QuestTransitionTable::findStage(
        const ESM::RefId& questId, int stage, QuestStatus status) const
    {
        auto iter = mRows.find(Key{ questId, stage, status });
        if (iter == mRows.end())
            return nullptr;

        return &iter->second;
    }

    QuestTransitionResult QuestTransitionTable::validate(
        const QuestStateSnapshot& current, const QuestTransitionRequest& request) const
    {
        if (request.mQuestId.empty() || request.mTargetStage < 0)
            return { QuestTransitionError::InvalidRequest };

        if (request.mTargetStatus == QuestStatus::NotStarted
            || static_cast<unsigned char>(request.mTargetStatus) > static_cast<unsigned char>(QuestStatus::Abandoned))
            return { QuestTransitionError::InvalidTargetStatus };

        auto quest = mQuests.find(request.mQuestId);
        if (quest == mQuests.end())
            return { QuestTransitionError::UnknownQuest };

        if (current.mRevision != request.mExpected.mRevision || current.mStage != request.mExpected.mStage
            || current.mStatus != request.mExpected.mStatus)
            return { QuestTransitionError::StaleState };

        const QuestMetadata& metadata = quest->second;
        if (!metadata.mInitialStage || metadata.mStages.empty())
            return { QuestTransitionError::UnknownQuest };

        if (metadata.mAmbiguousSources)
            return { QuestTransitionError::AmbiguousSources };

        if (metadata.mDeletedStages.contains(current.mStage))
            return { QuestTransitionError::SourceStageDeleted };

        const QuestStageRule* source = findStage(request.mQuestId, current.mStage, current.mStatus);
        if (source == nullptr)
            return { QuestTransitionError::TransitionNotAllowed };

        if (source->mAmbiguousSources)
            return { QuestTransitionError::AmbiguousSources };

        if (metadata.mDeletedStages.contains(request.mTargetStage))
            return { QuestTransitionError::TargetStageDeleted };

        if (!metadata.mStages.contains(request.mTargetStage))
            return { QuestTransitionError::UnknownTargetStage };

        const QuestTransitionRule* transition = nullptr;
        std::size_t matchingTransitions = 0;
        for (const QuestTransitionRule& candidate : source->mAllowedTransitions)
        {
            if (candidate.mTargetStage != request.mTargetStage
                || candidate.mTargetStatus != request.mTargetStatus)
                continue;

            ++matchingTransitions;
            if (candidate.mKind == request.mKind)
                transition = &candidate;
        }

        if (transition == nullptr && matchingTransitions == 1)
        {
            auto transitionIter = std::ranges::find_if(
                source->mAllowedTransitions, [&](const QuestTransitionRule& candidate) {
                    return candidate.mTargetStage == request.mTargetStage
                        && candidate.mTargetStatus == request.mTargetStatus;
                });
            if (transitionIter != source->mAllowedTransitions.end())
                transition = &*transitionIter;
        }

        if (transition == nullptr)
            return { QuestTransitionError::TransitionNotAllowed };

        if (source->mPrerequisite && !source->mPrerequisite(current, request))
            return { QuestTransitionError::PrerequisiteFailed };

        if (transition->mPrerequisite && !transition->mPrerequisite(current, request))
            return { QuestTransitionError::PrerequisiteFailed };

        return {};
    }
}
