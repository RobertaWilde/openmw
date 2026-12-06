#ifndef OPENMW_ESM_QUESTSTATE_H
#define OPENMW_ESM_QUESTSTATE_H

#include <components/esm/refid.hpp>
#include <cstdint>
#include <string>

namespace ESM
{
    class ESMReader;
    class ESMWriter;

    // format 0, saved games only

    struct QuestState
    {
        static constexpr unsigned char sUnknownStatus = 0xff;

        ESM::RefId mTopic; // lower case id
        int32_t mState;
        unsigned char mFinished;
        unsigned char mStatus = sUnknownStatus; // MWDialogue::QuestStatus, unknown for old saves
        std::uint64_t mRevision = 0;

        void load(ESMReader& esm);
        void save(ESMWriter& esm) const;
    };
}

#endif
