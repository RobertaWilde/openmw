#ifndef OPENMW_COMPONENTS_INSTANCE_INSTANCE_SIGNALS_HPP
#define OPENMW_COMPONENTS_INSTANCE_INSTANCE_SIGNALS_HPP

#include "instance_table.hpp"

#include <cstddef>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace Instance
{
    struct ReferenceInfo
    {
        InstanceId instance = 0;
        std::string owner;
    };

    /// Authoritative registries behind the table counters. Every table counter
    /// is derived from these sets and the consistency checker cross-validates
    /// the two sides before and after reclamation.
    ///
    /// The maps are keyed by instance id. Entries for a reclaimed instance are
    /// removed together with the table row; a later re-entry starts from empty
    /// registries under a new generation.
    class InstanceSignalLedger
    {
    public:
        void clear();
        void eraseInstance(InstanceId id);

        // ---- 有人：occupants -------------------------------------------------
        bool addOccupant(InstanceId id, OccupantId occupant);
        bool removeOccupant(InstanceId id, OccupantId occupant);
        std::size_t occupantCount(InstanceId id) const;
        const std::unordered_set<OccupantId>& occupants(InstanceId id) const;

        // ---- 无计时器：timers ----------------------------------------------
        bool addTimer(InstanceId id, TimerId timer);
        bool removeTimer(InstanceId id, TimerId timer);
        std::size_t timerCount(InstanceId id) const;
        const std::unordered_set<TimerId>& timers(InstanceId id) const;

        // ---- 引用：external references (global scripts, ...) ---------------
        ReferenceTokenId addReference(InstanceId id, std::string owner);
        /// Releases a token. Returns the instance id the token belonged to, or 0.
        InstanceId removeReference(ReferenceTokenId token);
        bool removeReference(InstanceId id, ReferenceTokenId token);
        std::size_t referenceCount(InstanceId id) const;
        const std::unordered_set<ReferenceTokenId>& referenceTokens(InstanceId id) const;
        const std::string* referenceOwner(ReferenceTokenId token) const;
        const std::unordered_map<ReferenceTokenId, ReferenceInfo>& references() const;

        // ---- 持久标记：persistent state (offline player items, ...) ---------
        bool addPersistentArtifact(InstanceId id, ArtifactId artifact, std::string owner);
        bool removePersistentArtifact(InstanceId id, ArtifactId artifact);
        std::size_t persistentArtifactCount(InstanceId id) const;
        const std::unordered_map<ArtifactId, std::string>& persistentArtifacts(InstanceId id) const;

        /// Explicit persistent pin set by engine state (saved cell, quest state).
        void setPersistentPin(InstanceId id, bool persistent);
        bool persistentPin(InstanceId id) const;

        /// Effective persistent flag: explicit pin or any persistent artifact.
        bool isPersistent(InstanceId id) const;

        /// Recomputes the derived counters and the persistent flag of a row
        /// from the authoritative registries.
        void syncRecord(InstanceRecord& record) const;

        const std::unordered_map<InstanceId, std::unordered_set<OccupantId>>& occupantMaps() const;
        const std::unordered_map<InstanceId, std::unordered_set<TimerId>>& timerMaps() const;
        const std::unordered_map<InstanceId, std::unordered_set<ReferenceTokenId>>& referenceMaps() const;
        const std::unordered_map<InstanceId, std::unordered_map<ArtifactId, std::string>>& artifactMaps() const;
        const std::unordered_map<InstanceId, bool>& persistentPins() const;

    private:
        std::unordered_map<InstanceId, std::unordered_set<OccupantId>> m_occupants;
        std::unordered_map<InstanceId, std::unordered_set<TimerId>> m_timers;
        std::unordered_map<InstanceId, std::unordered_set<ReferenceTokenId>> m_referenceTokens;
        std::unordered_map<ReferenceTokenId, ReferenceInfo> m_references;
        std::unordered_map<InstanceId, std::unordered_map<ArtifactId, std::string>> m_artifacts;
        std::unordered_map<InstanceId, bool> m_persistentPins;

        ReferenceTokenId m_nextReferenceToken = 1;
    };
}

#endif
