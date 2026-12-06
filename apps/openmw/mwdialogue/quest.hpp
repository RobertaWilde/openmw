#ifndef GAME_MWDIALOG_QUEST_H
#define GAME_MWDIALOG_QUEST_H

#include <cstdint>

#include "queststatemachine.hpp"
#include "topic.hpp"

namespace ESM
{
    struct QuestState;
}

namespace MWDialogue
{
    /// \brief A quest in progress or a completed quest
    class Quest : public Topic
    {
        int mIndex;
        QuestStatus mStatus;
        std::uint64_t mRevision;

    public:
        Quest();

        Quest(const ESM::RefId& topic);

        Quest(const ESM::QuestState& state);

        std::string_view getName() const override;
        ///< May be an empty string

        int getIndex() const;

        void setIndex(int index);
        ///< Validated by the journal when this quest belongs to it.

        QuestStatus getStatus() const;
        std::uint64_t getRevision() const;

        bool isFinished() const;
        void setFinished(bool finished);

        bool addEntry(const JournalEntry& entry) override;
        ///< Add an entry. Returns true if the quest should be restarted.

        void write(ESM::QuestState& state) const;

    private:
        friend class Journal;

        void applyState(int index, QuestStatus status, std::uint64_t revision);
        ///< Low-level commit used by the journal after transition validation.
    };
}

#endif
