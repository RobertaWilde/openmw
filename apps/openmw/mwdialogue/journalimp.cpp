#include "journalimp.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <utility>

#include <components/esm3/esmreader.hpp>
#include <components/esm3/esmwriter.hpp>
#include <components/esm3/journalentry.hpp>
#include <components/esm3/queststate.hpp>

#include <components/misc/strings/algorithm.hpp>

#include <components/debug/debuglog.hpp>
#include <components/esm3/loaddial.hpp>

#include "../mwworld/class.hpp"
#include "../mwworld/esmstore.hpp"

#include "../mwbase/environment.hpp"
#include "../mwbase/windowmanager.hpp"
#include "../mwbase/world.hpp"

namespace MWDialogue
{
    void Journal::ensureQuestTable(const ESM::RefId& id) const
    {
        if (mTransitionTable.hasQuest(id))
            return;

        const ESM::Dialogue* dialogue = MWBase::Environment::get().getESMStore()->get<ESM::Dialogue>().search(id);
        if (dialogue != nullptr && dialogue->mType == ESM::Dialogue::Journal)
            mTransitionTable.loadQuest(id, *dialogue);
    }

    QuestStateSnapshot Journal::makeSnapshot(const Quest& quest)
    {
        return { quest.getIndex(), quest.getStatus(), quest.getRevision() };
    }

    QuestTransitionRequest Journal::makeRequest(const Quest& quest, int targetStage, QuestStatus targetStatus,
        QuestTransitionKind kind, QuestTransitionSource source, const ESM::RefId& sourceId) const
    {
        return { quest.getTopic(), makeSnapshot(quest), targetStage, targetStatus, kind, source, sourceId };
    }

    Quest& Journal::getOrStartQuest(const ESM::RefId& id)
    {
        TQuestContainer::iterator iter = mQuests.find(id);

        if (iter == mQuests.end())
            iter = mQuests.emplace(id, Quest(id)).first;

        return iter->second;
    }

    Quest* Journal::getQuestOrNull(const ESM::RefId& id)
    {
        TQuestContainer::iterator iter = mQuests.find(id);
        if (iter == mQuests.end())
        {
            return nullptr;
        }

        return &(iter->second);
    }

    Topic& Journal::getTopic(const ESM::RefId& id)
    {
        TTopicContainer::iterator iter = mTopics.find(id);

        if (iter == mTopics.end())
        {
            std::pair<TTopicContainer::iterator, bool> result = mTopics.insert(std::make_pair(id, Topic(id)));

            iter = result.first;
        }

        return iter->second;
    }

    bool Journal::isThere(const ESM::RefId& topicId, const ESM::RefId& infoId) const
    {
        if (const ESM::Dialogue* dialogue
            = MWBase::Environment::get().getESMStore()->get<ESM::Dialogue>().search(topicId))
        {
            if (infoId.empty())
                return true;

            for (const ESM::DialInfo& info : dialogue->mInfo)
                if (info.mId == infoId)
                    return true;
        }

        return false;
    }

    Journal::Journal() {}

    void Journal::clear()
    {
        mJournal.clear();
        mQuests.clear();
        mTopics.clear();
        mTransitionTable = QuestTransitionTable();
    }

    void Journal::addEntry(const ESM::RefId& id, int index, const MWWorld::Ptr& actor)
    {
        // bail out if we already have heard this...
        const ESM::RefId& infoId = JournalEntry::idFromIndex(id, index);
        for (const JournalEntry& entry : mJournal)
            if (entry.mTopic == id && entry.mInfoId == infoId)
            {
                if (getJournalIndex(id) < index)
                {
                    Quest& quest = getOrStartQuest(id);
                    const int targetStage = std::max(quest.getIndex(), index);
                    const QuestStatus targetStatus = quest.getStatus() == QuestStatus::NotStarted
                        ? QuestStatus::Active
                        : quest.getStatus();
                    const QuestTransitionKind kind = quest.getStatus() == QuestStatus::NotStarted
                        ? QuestTransitionKind::Start
                        : QuestTransitionKind::Advance;
                    QuestTransitionRequest request = makeRequest(
                        quest, targetStage, targetStatus, kind, QuestTransitionSource::Dialogue);
                    if (!applyQuestTransition(request))
                        return;

                    MWBase::Environment::get().getWindowManager()->messageBox("#{sJournalEntry}");
                }
                return;
            }

        const ESM::Dialogue* dialogue = MWBase::Environment::get().getESMStore()->get<ESM::Dialogue>().find(id);
        auto info = std::find_if(
            dialogue->mInfo.begin(), dialogue->mInfo.end(), [&](const auto& candidate) {
                return candidate.mId == infoId;
            });
        if (info == dialogue->mInfo.end())
            throw std::runtime_error("unknown journal entry for topic " + id.toDebugString());

        StampedJournalEntry entry = StampedJournalEntry::makeFromQuest(id, index, actor);

        Quest& quest = getOrStartQuest(id);
        const QuestStatus status = quest.getStatus();
        const int currentStage = quest.getIndex();

        const bool recordOnly = status == QuestStatus::Failed || status == QuestStatus::Abandoned
            || (status == QuestStatus::Completed && info->mQuestStatus != ESM::DialInfo::QS_Restart);

        int targetStage = std::max(currentStage, index);
        QuestStatus targetStatus = QuestStatus::Active;
        QuestTransitionKind kind = QuestTransitionKind::Advance;

        if (recordOnly)
        {
            quest.addEntry(entry);
        }
        else if (status == QuestStatus::NotStarted)
        {
            targetStage = index;
            if (info->mQuestStatus == ESM::DialInfo::QS_Finished)
            {
                targetStatus = QuestStatus::Completed;
                kind = QuestTransitionKind::Finish;
            }
            else
            {
                kind = QuestTransitionKind::Start;
            }
        }
        else if (status == QuestStatus::Completed)
        {
            kind = QuestTransitionKind::Restart;
        }
        else if (info->mQuestStatus == ESM::DialInfo::QS_Finished)
        {
            targetStatus = QuestStatus::Completed;
            kind = QuestTransitionKind::Finish;
        }
        else if (index <= currentStage)
        {
            targetStatus = status;
            targetStage = currentStage;
            kind = QuestTransitionKind::Advance;
        }

        if (!recordOnly && (targetStage != currentStage || targetStatus != status))
        {
            QuestTransitionRequest request
                = makeRequest(quest, targetStage, targetStatus, kind, QuestTransitionSource::Dialogue);
            if (!applyQuestTransition(request))
                return;
        }

        if (!recordOnly && quest.addEntry(entry)) // we are doing slicing on purpose here
        {
            // Restart all "other" quests with the same name as well
            std::string_view name = quest.getName();
            for (auto& it : mQuests)
            {
                if (it.second.getStatus() == QuestStatus::Completed
                    && Misc::StringUtils::ciEqual(it.second.getName(), name))
                    it.second.setFinished(false);
            }
        }

        // there is no need to show empty entries in journal
        if (!entry.getText().empty())
        {
            mJournal.push_back(std::move(entry));
            MWBase::Environment::get().getWindowManager()->messageBox("#{sJournalEntry}");
        }
    }

    void Journal::setJournalIndex(const ESM::RefId& id, int index)
    {
        ensureQuestTable(id);
        Quest& quest = getOrStartQuest(id);

        const QuestStatus status = quest.getStatus();
        if (status == QuestStatus::Failed || status == QuestStatus::Abandoned)
            return;

        if (status == QuestStatus::Completed)
            return;

        if (status == QuestStatus::Active && index == quest.getIndex())
            return;

        QuestTransitionKind kind = QuestTransitionKind::Advance;
        if (status == QuestStatus::NotStarted)
            kind = QuestTransitionKind::Start;
        QuestTransitionRequest request
            = makeRequest(quest, index, QuestStatus::Active, kind, QuestTransitionSource::Script);
        applyQuestTransition(request);
    }

    void Journal::addTopic(const ESM::RefId& topicId, const ESM::RefId& infoId, const MWWorld::Ptr& actor)
    {
        Topic& topic = getTopic(topicId);

        JournalEntry entry(topicId, infoId, actor);
        entry.mActorName = actor.getClass().getName(actor);
        topic.addEntry(entry);
    }

    void Journal::removeLastAddedTopicResponse(const ESM::RefId& topicId, std::string_view actorName)
    {
        Topic& topic = getTopic(topicId);

        topic.removeLastAddedResponse(actorName);

        if (topic.begin() == topic.end())
            mTopics.erase(mTopics.find(topicId)); // All responses removed -> remove topic
    }

    int Journal::getJournalIndex(const ESM::RefId& id) const
    {
        TQuestContainer::const_iterator iter = mQuests.find(id);

        if (iter == mQuests.end())
            return 0;

        return iter->second.getIndex();
    }

    QuestStatus Journal::getQuestStatus(const ESM::RefId& id) const
    {
        auto iter = mQuests.find(id);
        if (iter == mQuests.end())
            return QuestStatus::NotStarted;

        return iter->second.getStatus();
    }

    bool Journal::setQuestFinished(const ESM::RefId& id, bool finished)
    {
        ensureQuestTable(id);
        Quest& quest = getOrStartQuest(id);

        if (finished)
        {
            if (quest.getStatus() == QuestStatus::Completed)
                return true;

            if (quest.getStatus() != QuestStatus::Active)
                return false;

            QuestTransitionRequest request = makeRequest(quest, quest.getIndex(), QuestStatus::Completed,
                QuestTransitionKind::Finish, QuestTransitionSource::Lua);
            return applyQuestTransition(request);
        }

        if (quest.getStatus() == QuestStatus::Active)
            return true;

        if (quest.getStatus() == QuestStatus::Failed || quest.getStatus() == QuestStatus::Abandoned)
            return reacceptQuest(id, -1, QuestTransitionSource::Lua);

        if (quest.getStatus() != QuestStatus::Completed)
            return false;

        QuestTransitionRequest request = makeRequest(
            quest, quest.getIndex(), QuestStatus::Active, QuestTransitionKind::Restart, QuestTransitionSource::Lua);
        return applyQuestTransition(request);
    }

    bool Journal::failQuest(
        const ESM::RefId& id, QuestTransitionSource source, const ESM::RefId& sourceId)
    {
        ensureQuestTable(id);
        Quest* quest = getQuestOrNull(id);
        if (quest == nullptr || quest->getStatus() != QuestStatus::Active)
            return false;

        QuestTransitionRequest request = makeRequest(
            *quest, quest->getIndex(), QuestStatus::Failed, QuestTransitionKind::Fail, source, sourceId);
        return applyQuestTransition(request);
    }

    bool Journal::abandonQuest(
        const ESM::RefId& id, QuestTransitionSource source, const ESM::RefId& sourceId)
    {
        ensureQuestTable(id);
        Quest* quest = getQuestOrNull(id);
        if (quest == nullptr || quest->getStatus() != QuestStatus::Active)
            return false;

        QuestTransitionRequest request = makeRequest(
            *quest, quest->getIndex(), QuestStatus::Abandoned, QuestTransitionKind::Abandon, source, sourceId);
        return applyQuestTransition(request);
    }

    bool Journal::reacceptQuest(
        const ESM::RefId& id, int stage, QuestTransitionSource source, const ESM::RefId& sourceId)
    {
        ensureQuestTable(id);
        Quest* quest = getQuestOrNull(id);
        if (quest == nullptr
            || (quest->getStatus() != QuestStatus::Failed && quest->getStatus() != QuestStatus::Abandoned))
            return false;

        if (stage < 0)
        {
            const std::optional<int> initialStage = mTransitionTable.getInitialStage(id);
            if (!initialStage)
                return false;
            stage = *initialStage;
        }

        QuestTransitionRequest request
            = makeRequest(*quest, stage, QuestStatus::Active, QuestTransitionKind::Reaccept, source, sourceId);
        return applyQuestTransition(request);
    }

    QuestTransitionResult Journal::validateQuestTransition(const QuestTransitionRequest& request) const
    {
        ensureQuestTable(request.mQuestId);

        QuestStateSnapshot current = request.mExpected;
        if (const Quest* quest = getQuestOrNull(request.mQuestId))
            current = makeSnapshot(*quest);
        else if (request.mExpected.mStatus != QuestStatus::NotStarted)
            return { QuestTransitionError::UnknownQuest };

        return mTransitionTable.validate(current, request);
    }

    bool Journal::applyQuestTransition(const QuestTransitionRequest& request)
    {
        ensureQuestTable(request.mQuestId);

        Quest* existing = getQuestOrNull(request.mQuestId);
        QuestStateSnapshot current = request.mExpected;
        if (existing != nullptr)
            current = makeSnapshot(*existing);
        else if (request.mExpected.mStatus != QuestStatus::NotStarted)
            return false;

        QuestTransitionResult result = mTransitionTable.validate(current, request);
        if (!result.isValid())
        {
            Log(Debug::Warning) << "Rejected quest transition for " << request.mQuestId.toDebugString() << " from "
                                << current.mStage << '/' << getQuestStatusName(current.mStatus) << " to "
                                << request.mTargetStage << '/' << getQuestStatusName(request.mTargetStatus) << ": "
                                << getQuestTransitionErrorName(result.mError);
            return false;
        }

        Quest& quest = getOrStartQuest(request.mQuestId);
        if (quest.getRevision() != request.mExpected.mRevision || quest.getIndex() != request.mExpected.mStage
            || quest.getStatus() != request.mExpected.mStatus)
            return false;

        quest.applyState(request.mTargetStage, request.mTargetStatus, request.mExpected.mRevision + 1);
        return true;
    }

    size_t Journal::countSavedGameRecords() const
    {
        std::size_t count = mQuests.size();

        for (const auto& [_, quest] : mQuests)
            count += quest.size();

        count += mJournal.size();

        for (const auto& [_, topic] : mTopics)
            count += topic.size();

        return count;
    }

    void Journal::write(ESM::ESMWriter& writer, Loading::Listener& progress) const
    {
        for (const auto& [_, quest] : mQuests)
        {
            ESM::QuestState state;
            quest.write(state);
            writer.startRecord(ESM::REC_QUES);
            state.save(writer);
            writer.endRecord(ESM::REC_QUES);

            for (const Entry& questEntry : quest)
            {
                ESM::JournalEntry entry;
                entry.mType = ESM::JournalEntry::Type_Quest;
                entry.mTopic = quest.getTopic();
                questEntry.write(entry);
                writer.startRecord(ESM::REC_JOUR);
                entry.save(writer);
                writer.endRecord(ESM::REC_JOUR);
            }
        }

        for (const StampedJournalEntry& journalEntry : mJournal)
        {
            ESM::JournalEntry entry;
            entry.mType = ESM::JournalEntry::Type_Journal;
            journalEntry.write(entry);
            writer.startRecord(ESM::REC_JOUR);
            entry.save(writer);
            writer.endRecord(ESM::REC_JOUR);
        }

        for (const auto& [_, topic] : mTopics)
        {
            for (const Entry& topicEntry : topic)
            {
                ESM::JournalEntry entry;
                entry.mType = ESM::JournalEntry::Type_Topic;
                entry.mTopic = topic.getTopic();
                topicEntry.write(entry);
                writer.startRecord(ESM::REC_JOUR);
                entry.save(writer);
                writer.endRecord(ESM::REC_JOUR);
            }
        }
    }

    void Journal::readRecord(ESM::ESMReader& reader, uint32_t type)
    {
        if (type == ESM::REC_JOUR)
        {
            ESM::JournalEntry record;
            record.load(reader);

            if (isThere(record.mTopic, record.mInfo))
                switch (record.mType)
                {
                    case ESM::JournalEntry::Type_Quest:

                        getOrStartQuest(record.mTopic).insertEntry(record);
                        break;

                    case ESM::JournalEntry::Type_Journal:

                        mJournal.push_back(record);
                        break;

                    case ESM::JournalEntry::Type_Topic:

                        getTopic(record.mTopic).insertEntry(record);
                        break;
                }
        }
        else if (type == ESM::REC_QUES)
        {
            ESM::QuestState record;
            record.load(reader);

            if (isThere(record.mTopic))
            {
                std::pair<TQuestContainer::iterator, bool> result
                    = mQuests.insert(std::make_pair(record.mTopic, record));
                // reapply quest index, this is to handle users upgrading from only
                // Morrowind.esm (no quest states) to Morrowind.esm + Tribunal.esm
                QuestStatus status = result.first->second.getStatus();
                result.first->second.applyState(record.mState, status, record.mRevision);
            }
        }
    }
}
