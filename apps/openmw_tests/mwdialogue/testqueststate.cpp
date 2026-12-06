#include "apps/openmw/mwdialogue/queststatemachine.hpp"

#include <chrono>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include <components/esm3/loaddial.hpp>

#include <gtest/gtest.h>

namespace
{
    using namespace MWDialogue;

    ESM::RefId questId(std::string_view value)
    {
        return ESM::RefId::stringRefId(value);
    }

    QuestTransitionRequest makeRequest(const ESM::RefId& quest, const QuestStateSnapshot& current, int targetStage,
        QuestStatus targetStatus, QuestTransitionKind kind)
    {
        QuestTransitionRequest request;
        request.mQuestId = quest;
        request.mExpected = current;
        request.mTargetStage = targetStage;
        request.mTargetStatus = targetStatus;
        request.mKind = kind;
        return request;
    }

    void addStage(QuestTransitionTable& table, const ESM::RefId& quest, int stage, QuestStatus status)
    {
        QuestStageRule rule;
        rule.mQuestId = quest;
        rule.mStage = stage;
        rule.mStatus = status;
        table.addStage(std::move(rule));
    }

    void addTransition(QuestTransitionTable& table, const ESM::RefId& quest, int fromStage, QuestStatus fromStatus,
        int targetStage, QuestStatus targetStatus, QuestTransitionKind kind,
        QuestPrerequisite prerequisite = {})
    {
        QuestTransitionRule transition;
        transition.mTargetStage = targetStage;
        transition.mTargetStatus = targetStatus;
        transition.mKind = kind;
        transition.mPrerequisite = std::move(prerequisite);
        table.addTransition(quest, fromStage, fromStatus, std::move(transition));
    }

    ESM::Dialogue makeDialogue(const ESM::RefId& quest, std::initializer_list<int> stages)
    {
        ESM::Dialogue dialogue;
        dialogue.mId = quest;
        dialogue.mType = ESM::Dialogue::Journal;

        for (int stage : stages)
        {
            ESM::DialInfo info;
            info.mData.mJournalIndex = stage;
            info.mQuestStatus = ESM::DialInfo::QS_None;
            dialogue.mInfo.push_back(info);
        }

        return dialogue;
    }
}

TEST(QuestStateMachine, legalBranchFailAbandonAndReaccept)
{
    const ESM::RefId quest = questId("branching quest");
    QuestTransitionTable table;

    addStage(table, quest, 0, QuestStatus::NotStarted);
    addStage(table, quest, 1, QuestStatus::Active);
    addStage(table, quest, 2, QuestStatus::Active);
    addStage(table, quest, 3, QuestStatus::Active);
    addStage(table, quest, 4, QuestStatus::Active);

    addTransition(table, quest, 0, QuestStatus::NotStarted, 1, QuestStatus::Active, QuestTransitionKind::Start);
    addTransition(table, quest, 1, QuestStatus::Active, 2, QuestStatus::Active, QuestTransitionKind::Advance);
    addTransition(table, quest, 2, QuestStatus::Active, 3, QuestStatus::Active, QuestTransitionKind::Advance);
    addTransition(table, quest, 2, QuestStatus::Active, 4, QuestStatus::Active, QuestTransitionKind::Branch);
    addTransition(table, quest, 2, QuestStatus::Active, 2, QuestStatus::Failed, QuestTransitionKind::Fail);
    addTransition(table, quest, 2, QuestStatus::Active, 2, QuestStatus::Abandoned, QuestTransitionKind::Abandon);
    addTransition(table, quest, 2, QuestStatus::Failed, 1, QuestStatus::Active, QuestTransitionKind::Reaccept);
    addTransition(table, quest, 2, QuestStatus::Abandoned, 1, QuestStatus::Active, QuestTransitionKind::Reaccept);

    EXPECT_TRUE(
        table
            .validate({ 2, QuestStatus::Active, 10 },
                makeRequest(quest, { 2, QuestStatus::Active, 10 }, 4, QuestStatus::Active, QuestTransitionKind::Branch))
            .isValid());
    EXPECT_TRUE(
        table
            .validate({ 2, QuestStatus::Active, 11 },
                makeRequest(quest, { 2, QuestStatus::Active, 11 }, 2, QuestStatus::Failed, QuestTransitionKind::Fail))
            .isValid());
    EXPECT_TRUE(
        table
            .validate({ 2, QuestStatus::Failed, 12 },
                makeRequest(quest, { 2, QuestStatus::Failed, 12 }, 1, QuestStatus::Active, QuestTransitionKind::Reaccept))
            .isValid());
    EXPECT_TRUE(table
                    .validate({ 2, QuestStatus::Active, 13 },
                        makeRequest(quest, { 2, QuestStatus::Active, 13 }, 2, QuestStatus::Abandoned,
                            QuestTransitionKind::Abandon))
                    .isValid());
    EXPECT_TRUE(
        table
            .validate({ 2, QuestStatus::Abandoned, 14 },
                makeRequest(quest, { 2, QuestStatus::Abandoned, 14 }, 1, QuestStatus::Active,
                    QuestTransitionKind::Reaccept))
            .isValid());
}

TEST(QuestStateMachine, rejectsSkippedStage)
{
    const ESM::RefId quest = questId("skip quest");
    QuestTransitionTable table;

    addStage(table, quest, 1, QuestStatus::Active);
    addStage(table, quest, 2, QuestStatus::Active);
    addStage(table, quest, 3, QuestStatus::Active);
    addTransition(table, quest, 1, QuestStatus::Active, 2, QuestStatus::Active, QuestTransitionKind::Advance);
    addTransition(table, quest, 2, QuestStatus::Active, 3, QuestStatus::Active, QuestTransitionKind::Advance);

    const QuestTransitionResult result = table.validate({ 1, QuestStatus::Active, 0 },
        makeRequest(quest, { 1, QuestStatus::Active, 0 }, 3, QuestStatus::Active, QuestTransitionKind::Advance));
    EXPECT_FALSE(result.isValid());
    EXPECT_EQ(result.mError, QuestTransitionError::TransitionNotAllowed);
}

TEST(QuestStateMachine, rejectsRollbackToDeletedStage)
{
    const ESM::RefId quest = questId("deleted stage quest");
    QuestTransitionTable table;

    addStage(table, quest, 1, QuestStatus::Active);
    addStage(table, quest, 2, QuestStatus::Active);
    addTransition(table, quest, 2, QuestStatus::Active, 2, QuestStatus::Failed, QuestTransitionKind::Fail);
    addTransition(table, quest, 2, QuestStatus::Failed, 1, QuestStatus::Active, QuestTransitionKind::Reaccept);
    ASSERT_TRUE(table.removeStage(quest, 1));

    const QuestTransitionResult result = table.validate({ 2, QuestStatus::Failed, 1 },
        makeRequest(quest, { 2, QuestStatus::Failed, 1 }, 1, QuestStatus::Active, QuestTransitionKind::Reaccept));
    EXPECT_FALSE(result.isValid());
    EXPECT_EQ(result.mError, QuestTransitionError::TargetStageDeleted);
}

TEST(QuestStateMachine, mergesEquivalentSourcesAndRejectsConflictsAndStaleRevision)
{
    const ESM::RefId quest = questId("two source quest");
    const ESM::RefId firstSource = questId("source one");
    const ESM::RefId secondSource = questId("source two");
    ESM::Dialogue dialogue = makeDialogue(quest, { 1, 2 });

    QuestTransitionTable table;
    ASSERT_TRUE(table.loadQuest(quest, dialogue, firstSource));
    EXPECT_TRUE(table.loadQuest(quest, dialogue, secondSource));

    QuestStateSnapshot current{ 1, QuestStatus::Active, 5 };
    QuestTransitionRequest request
        = makeRequest(quest, current, 2, QuestStatus::Active, QuestTransitionKind::Advance);
    EXPECT_TRUE(table.validate(current, request).isValid());

    QuestTransitionTable conflictTable;
    addStage(conflictTable, quest, 2, QuestStatus::Active);
    QuestStageRule firstRule;
    firstRule.mQuestId = quest;
    firstRule.mStage = 1;
    firstRule.mStatus = QuestStatus::Active;
    firstRule.mPrerequisiteName = "one";
    firstRule.mPrerequisite
        = [](const QuestStateSnapshot&, const QuestTransitionRequest&) { return true; };
    QuestTransitionRule edge;
    edge.mTargetStage = 2;
    edge.mTargetStatus = QuestStatus::Active;
    edge.mKind = QuestTransitionKind::Advance;
    firstRule.mAllowedTransitions.push_back(edge);
    QuestStageRule secondRule = firstRule;
    secondRule.mPrerequisiteName = "two";
    secondRule.mPrerequisite
        = [](const QuestStateSnapshot&, const QuestTransitionRequest&) { return false; };
    ASSERT_TRUE(conflictTable.addStage(std::move(firstRule), firstSource));
    EXPECT_FALSE(conflictTable.addStage(std::move(secondRule), secondSource));
    EXPECT_EQ(conflictTable
                  .validate({ 1, QuestStatus::Active, 0 },
                      makeRequest(quest, { 1, QuestStatus::Active, 0 }, 2, QuestStatus::Active,
                          QuestTransitionKind::Advance))
                  .mError,
        QuestTransitionError::AmbiguousSources);

    QuestTransitionTable cleanTable;
    ASSERT_TRUE(cleanTable.loadQuest(quest, dialogue, firstSource));

    QuestStateSnapshot stale{ 1, QuestStatus::Active, 6 };
    QuestTransitionRequest staleRequest
        = makeRequest(quest, stale, 2, QuestStatus::Active, QuestTransitionKind::Advance);
    staleRequest.mExpected.mRevision = 5;
    EXPECT_EQ(cleanTable.validate(stale, staleRequest).mError, QuestTransitionError::StaleState);
}

TEST(QuestStateMachine, generatedTableSupportsLifecycleButNotForwardRollback)
{
    const ESM::RefId quest = questId("generated quest");
    QuestTransitionTable table;
    ASSERT_TRUE(table.loadQuest(quest, makeDialogue(quest, { 1, 2, 3 })));

    EXPECT_TRUE(table
                    .validate({ 0, QuestStatus::NotStarted, 0 },
                        makeRequest(quest, { 0, QuestStatus::NotStarted, 0 }, 1, QuestStatus::Active,
                            QuestTransitionKind::Start))
                    .isValid());
    EXPECT_TRUE(table
                    .validate({ 1, QuestStatus::Active, 1 },
                        makeRequest(quest, { 1, QuestStatus::Active, 1 }, 2, QuestStatus::Active,
                            QuestTransitionKind::Advance))
                    .isValid());
    EXPECT_TRUE(table
                    .validate({ 2, QuestStatus::Active, 2 },
                        makeRequest(quest, { 2, QuestStatus::Active, 2 }, 1, QuestStatus::Active,
                            QuestTransitionKind::Rollback))
                    .isValid());
    EXPECT_TRUE(table
                    .validate({ 2, QuestStatus::Active, 3 },
                        makeRequest(quest, { 2, QuestStatus::Active, 3 }, 2, QuestStatus::Failed,
                            QuestTransitionKind::Fail))
                    .isValid());
    EXPECT_TRUE(table
                    .validate({ 2, QuestStatus::Failed, 4 },
                        makeRequest(quest, { 2, QuestStatus::Failed, 4 }, 1, QuestStatus::Active,
                            QuestTransitionKind::Reaccept))
                    .isValid());
    EXPECT_TRUE(table
                    .validate({ 2, QuestStatus::Failed, 5 },
                        makeRequest(quest, { 2, QuestStatus::Failed, 5 }, 2, QuestStatus::Active,
                            QuestTransitionKind::Reaccept))
                    .isValid());
    EXPECT_EQ(table
                  .validate({ 2, QuestStatus::Failed, 6 },
                      makeRequest(quest, { 2, QuestStatus::Failed, 6 }, 3, QuestStatus::Active,
                          QuestTransitionKind::Reaccept))
                  .mError,
        QuestTransitionError::TransitionNotAllowed);
}

TEST(QuestStateMachine, prerequisiteIsEvaluatedAtTransitionInstant)
{
    const ESM::RefId quest = questId("condition quest");
    bool condition = true;
    QuestTransitionTable table;

    addStage(table, quest, 1, QuestStatus::Active);
    addStage(table, quest, 2, QuestStatus::Active);
    addTransition(table, quest, 1, QuestStatus::Active, 2, QuestStatus::Active, QuestTransitionKind::Advance,
        [&condition](const QuestStateSnapshot&, const QuestTransitionRequest&) { return condition; });

    QuestStateSnapshot current{ 1, QuestStatus::Active, 0 };
    QuestTransitionRequest request
        = makeRequest(quest, current, 2, QuestStatus::Active, QuestTransitionKind::Advance);
    EXPECT_TRUE(table.validate(current, request).isValid());

    condition = false;
    EXPECT_EQ(table.validate(current, request).mError, QuestTransitionError::PrerequisiteFailed);
}

TEST(QuestStateMachine, validatesOneThousandQuestsWithinTenMilliseconds)
{
    constexpr int questCount = 1000;

    QuestTransitionTable table;
    std::vector<QuestTransitionRequest> requests;
    requests.reserve(questCount);

    for (int i = 0; i < questCount; ++i)
    {
        const ESM::RefId quest = questId("perf quest " + std::to_string(i));
        addStage(table, quest, 1, QuestStatus::Active);
        addStage(table, quest, 2, QuestStatus::Active);
        addTransition(table, quest, 1, QuestStatus::Active, 2, QuestStatus::Active, QuestTransitionKind::Advance);
        const QuestStateSnapshot current{ 1, QuestStatus::Active, 0 };
        requests.push_back(makeRequest(quest, current, 2, QuestStatus::Active, QuestTransitionKind::Advance));
    }

    const auto start = std::chrono::steady_clock::now();
    std::size_t valid = 0;
    for (const QuestTransitionRequest& request : requests)
    {
        const QuestStateSnapshot current{ 1, QuestStatus::Active, 0 };
        if (table.validate(current, request).isValid())
            ++valid;
    }
    const auto end = std::chrono::steady_clock::now();

    EXPECT_EQ(valid, questCount);
    const double elapsedMs = std::chrono::duration<double, std::milli>(end - start).count();
    EXPECT_LT(elapsedMs, 10.0);
}
