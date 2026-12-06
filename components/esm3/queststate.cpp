#include "queststate.hpp"

#include "esmreader.hpp"
#include "esmwriter.hpp"

namespace ESM
{

    void QuestState::load(ESMReader& esm)
    {
        mStatus = QuestState::sUnknownStatus;
        mRevision = 0;
        mTopic = esm.getHNRefId("YETO");
        esm.getHNOT(mState, "QSTA");
        esm.getHNOT(mFinished, "QFIN");
        esm.getHNOT(mStatus, "QSTS");
        esm.getHNOT(mRevision, "QREV");
    }

    void QuestState::save(ESMWriter& esm) const
    {
        esm.writeHNRefId("YETO", mTopic);
        esm.writeHNT("QSTA", mState);
        esm.writeHNT("QFIN", mFinished);
        esm.writeHNT("QSTS", mStatus);
        esm.writeHNT("QREV", mRevision);
    }

}
