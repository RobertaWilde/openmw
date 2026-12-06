#include "quest.hpp"

#include <algorithm>
#include <stdexcept>

#include <components/esm3/queststate.hpp>

#include "../mwbase/journal.hpp"
#include "../mwbase/luamanager.hpp"
#include "../mwworld/esmstore.hpp"

#include "../mwbase/environment.hpp"

namespace MWDialogue
{
    Quest::Quest()
        : Topic()
        , mIndex(0)
        , mStatus(QuestStatus::NotStarted)
        , mRevision(0)
    {
    }

    Quest::Quest(const ESM::RefId& topic)
        : Topic(topic)
        , mIndex(0)
        , mStatus(QuestStatus::NotStarted)
        , mRevision(0)
    {
    }

    Quest::Quest(const ESM::QuestState& state)
        : Topic(state.mTopic)
        , mIndex(state.mState)
        , mStatus(static_cast<QuestStatus>(state.mStatus))
        , mRevision(state.mRevision)
    {
        if (state.mStatus == ESM::QuestState::sUnknownStatus)
            mStatus = state.mFinished != 0 ? QuestStatus::Completed : QuestStatus::Active;

        if (mStatus == QuestStatus::NotStarted && state.mFinished != 0)
            mStatus = QuestStatus::Completed;
    }

    std::string_view Quest::getName() const
    {
        const ESM::Dialogue* dialogue = MWBase::Environment::get().getESMStore()->get<ESM::Dialogue>().find(mTopic);

        for (ESM::Dialogue::InfoContainer::const_iterator iter(dialogue->mInfo.begin()); iter != dialogue->mInfo.end();
             ++iter)
            if (iter->mQuestStatus == ESM::DialInfo::QS_Name)
                return iter->mResponse;

        return {};
    }

    int Quest::getIndex() const
    {
        return mIndex;
    }

    void Quest::setIndex(int index)
    {
        MWBase::Journal* journal = MWBase::Environment::get().getJournal();
        if (journal->getQuestOrNull(mTopic) != this)
            throw std::logic_error("Quest is not attached to the active journal");

        journal->setJournalIndex(mTopic, index);
    }

    QuestStatus Quest::getStatus() const
    {
        return mStatus;
    }

    std::uint64_t Quest::getRevision() const
    {
        return mRevision;
    }

    void Quest::applyState(int index, QuestStatus status, std::uint64_t revision)
    {
        if (mIndex != index)
            MWBase::Environment::get().getLuaManager()->questUpdated(mTopic, index);

        mIndex = index;
        mStatus = status;
        mRevision = revision;
    }

    bool Quest::isFinished() const
    {
        return isTerminalQuestStatus(mStatus);
    }

    void Quest::setFinished(bool finished)
    {
        MWBase::Journal* journal = MWBase::Environment::get().getJournal();
        if (journal->getQuestOrNull(mTopic) != this)
            throw std::logic_error("Quest is not attached to the active journal");

        journal->setQuestFinished(mTopic, finished);
    }

    bool Quest::addEntry(const JournalEntry& entry)
    {
        const ESM::Dialogue* dialogue
            = MWBase::Environment::get().getESMStore()->get<ESM::Dialogue>().find(entry.mTopic);

        auto info = std::find_if(
            dialogue->mInfo.begin(), dialogue->mInfo.end(), [&](const auto& i) { return i.mId == entry.mInfoId; });

        if (info == dialogue->mInfo.end() || info->mData.mJournalIndex == -1)
            throw std::runtime_error("unknown journal entry for topic " + mTopic.toDebugString());

        for (TEntryIter iter(mEntries.begin()); iter != mEntries.end(); ++iter)
            if (iter->mInfoId == entry.mInfoId)
                return info->mQuestStatus == ESM::DialInfo::QS_Restart;

        mEntries.push_back(entry); // we want slicing here
        return info->mQuestStatus == ESM::DialInfo::QS_Restart;
    }

    void Quest::write(ESM::QuestState& state) const
    {
        state.mTopic = getTopic();
        state.mState = mIndex;
        state.mFinished = isFinished();
        state.mStatus = static_cast<unsigned char>(mStatus);
        state.mRevision = mRevision;
    }
}
