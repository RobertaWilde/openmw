#ifndef GAME_MWBASE_JOURNAL_H
#define GAME_MWBASE_JOURNAL_H

#include <deque>
#include <map>
#include <string>
#include <string_view>

#include <cstdint>

#include "../mwdialogue/journalentry.hpp"
#include "../mwdialogue/quest.hpp"
#include "../mwdialogue/topic.hpp"

namespace Loading
{
    class Listener;
}

namespace ESM
{
    class ESMReader;
    class ESMWriter;
}

namespace MWBase
{
    /// \brief Interface for the player's journal (implemented in MWDialogue)
    class Journal
    {
        Journal(const Journal&);
        ///< not implemented

        Journal& operator=(const Journal&);
        ///< not implemented

    public:
        typedef std::deque<MWDialogue::StampedJournalEntry> TEntryContainer;
        typedef std::map<ESM::RefId, MWDialogue::Quest> TQuestContainer; // topic, quest
        typedef std::map<ESM::RefId, MWDialogue::Topic> TTopicContainer; // topic-id, topic-content

    public:
        Journal() {}

        virtual void clear() = 0;

        virtual ~Journal() = default;

        virtual MWDialogue::Quest& getOrStartQuest(const ESM::RefId& id) = 0;
        ///< Gets the quest requested. Creates it and inserts it in quests if it is not yet started.
        virtual MWDialogue::Quest* getQuestOrNull(const ESM::RefId& id) = 0;
        ///< Gets a pointer to the requested quest. Will return nullptr if the quest has not been started.

        virtual void addEntry(const ESM::RefId& id, int index, const MWWorld::Ptr& actor) = 0;
        ///< Add a journal entry.
        /// @param actor Used as context for replacing of escape sequences (%name, etc).

        virtual void setJournalIndex(const ESM::RefId& id, int index) = 0;
        ///< Set the journal index without adding an entry.

        virtual int getJournalIndex(const ESM::RefId& id) const = 0;
        ///< Get the journal index.

        virtual MWDialogue::QuestStatus getQuestStatus(const ESM::RefId& id) const = 0;
        ///< Get the current lifecycle state of a quest.

        virtual bool setQuestFinished(const ESM::RefId& id, bool finished) = 0;
        ///< Transition an active quest to completed, or restart a completed quest.

        virtual bool failQuest(const ESM::RefId& id,
            MWDialogue::QuestTransitionSource source = MWDialogue::QuestTransitionSource::System,
            const ESM::RefId& sourceId = {})
            = 0;
        ///< Mark an active quest as failed.

        virtual bool abandonQuest(const ESM::RefId& id,
            MWDialogue::QuestTransitionSource source = MWDialogue::QuestTransitionSource::System,
            const ESM::RefId& sourceId = {})
            = 0;
        ///< Mark an active quest as abandoned.

        virtual bool reacceptQuest(const ESM::RefId& id, int stage = -1,
            MWDialogue::QuestTransitionSource source = MWDialogue::QuestTransitionSource::System,
            const ESM::RefId& sourceId = {})
            = 0;
        ///< Reaccept a failed or abandoned quest. A negative stage means the quest's initial stage.

        virtual MWDialogue::QuestTransitionResult validateQuestTransition(
            const MWDialogue::QuestTransitionRequest& request) const
            = 0;
        ///< Validate a transition without changing any state.

        virtual bool applyQuestTransition(const MWDialogue::QuestTransitionRequest& request) = 0;
        ///< Validate and atomically apply a transition.

        virtual void addTopic(const ESM::RefId& topicId, const ESM::RefId& infoId, const MWWorld::Ptr& actor) = 0;
        /// \note topicId must be lowercase

        virtual void removeLastAddedTopicResponse(const ESM::RefId& topicId, std::string_view actorName) = 0;
        ///< Removes the last topic response added for the given topicId and actor name.
        /// \note topicId must be lowercase

        virtual const TEntryContainer& getEntries() const = 0;

        virtual const TTopicContainer& getTopics() const = 0;

        virtual const TQuestContainer& getQuests() const = 0;

        virtual size_t countSavedGameRecords() const = 0;

        virtual void write(ESM::ESMWriter& writer, Loading::Listener& progress) const = 0;

        virtual void readRecord(ESM::ESMReader& reader, uint32_t type) = 0;
    };
}

#endif
