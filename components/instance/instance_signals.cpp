#include "instance_signals.hpp"

namespace Instance
{
    namespace
    {
        const std::unordered_set<OccupantId> kEmptyOccupants;
        const std::unordered_set<TimerId> kEmptyTimers;
        const std::unordered_set<ReferenceTokenId> kEmptyReferences;
        const std::unordered_map<ArtifactId, std::string> kEmptyArtifacts;
    }

    void InstanceSignalLedger::clear()
    {
        m_occupants.clear();
        m_timers.clear();
        m_referenceTokens.clear();
        m_references.clear();
        m_artifacts.clear();
        m_persistentPins.clear();
        m_nextReferenceToken = 1;
    }

    void InstanceSignalLedger::eraseInstance(InstanceId id)
    {
        m_occupants.erase(id);
        m_timers.erase(id);
        m_referenceTokens.erase(id);
        m_artifacts.erase(id);
        m_persistentPins.erase(id);

        for (auto it = m_references.begin(); it != m_references.end();)
        {
            if (it->second.instance == id)
                it = m_references.erase(it);
            else
                ++it;
        }
    }

    bool InstanceSignalLedger::addOccupant(InstanceId id, OccupantId occupant)
    {
        return m_occupants[id].insert(occupant).second;
    }

    bool InstanceSignalLedger::removeOccupant(InstanceId id, OccupantId occupant)
    {
        const auto it = m_occupants.find(id);
        if (it == m_occupants.end())
            return false;
        return it->second.erase(occupant) > 0;
    }

    std::size_t InstanceSignalLedger::occupantCount(InstanceId id) const
    {
        const auto it = m_occupants.find(id);
        return it == m_occupants.end() ? 0 : it->second.size();
    }

    const std::unordered_set<OccupantId>& InstanceSignalLedger::occupants(InstanceId id) const
    {
        const auto it = m_occupants.find(id);
        return it == m_occupants.end() ? kEmptyOccupants : it->second;
    }

    bool InstanceSignalLedger::addTimer(InstanceId id, TimerId timer)
    {
        return m_timers[id].insert(timer).second;
    }

    bool InstanceSignalLedger::removeTimer(InstanceId id, TimerId timer)
    {
        const auto it = m_timers.find(id);
        if (it == m_timers.end())
            return false;
        return it->second.erase(timer) > 0;
    }

    std::size_t InstanceSignalLedger::timerCount(InstanceId id) const
    {
        const auto it = m_timers.find(id);
        return it == m_timers.end() ? 0 : it->second.size();
    }

    const std::unordered_set<TimerId>& InstanceSignalLedger::timers(InstanceId id) const
    {
        const auto it = m_timers.find(id);
        return it == m_timers.end() ? kEmptyTimers : it->second;
    }

    ReferenceTokenId InstanceSignalLedger::addReference(InstanceId id, std::string owner)
    {
        const ReferenceTokenId token = m_nextReferenceToken++;
        m_references.emplace(token, ReferenceInfo{ id, std::move(owner) });
        m_referenceTokens[id].insert(token);
        return token;
    }

    InstanceId InstanceSignalLedger::removeReference(ReferenceTokenId token)
    {
        const auto it = m_references.find(token);
        if (it == m_references.end())
            return 0;

        const InstanceId id = it->second.instance;
        const auto tokens = m_referenceTokens.find(id);
        if (tokens != m_referenceTokens.end())
            tokens->second.erase(token);
        m_references.erase(it);
        return id;
    }

    bool InstanceSignalLedger::removeReference(InstanceId id, ReferenceTokenId token)
    {
        const auto it = m_references.find(token);
        if (it == m_references.end() || it->second.instance != id)
            return false;

        m_referenceTokens[id].erase(token);
        m_references.erase(it);
        return true;
    }

    std::size_t InstanceSignalLedger::referenceCount(InstanceId id) const
    {
        const auto it = m_referenceTokens.find(id);
        return it == m_referenceTokens.end() ? 0 : it->second.size();
    }

    const std::unordered_set<ReferenceTokenId>& InstanceSignalLedger::referenceTokens(InstanceId id) const
    {
        const auto it = m_referenceTokens.find(id);
        return it == m_referenceTokens.end() ? kEmptyReferences : it->second;
    }

    const std::string* InstanceSignalLedger::referenceOwner(ReferenceTokenId token) const
    {
        const auto it = m_references.find(token);
        return it == m_references.end() ? nullptr : &it->second.owner;
    }

    const std::unordered_map<ReferenceTokenId, ReferenceInfo>& InstanceSignalLedger::references() const
    {
        return m_references;
    }

    bool InstanceSignalLedger::addPersistentArtifact(InstanceId id, ArtifactId artifact, std::string owner)
    {
        return m_artifacts[id].emplace(artifact, std::move(owner)).second;
    }

    bool InstanceSignalLedger::removePersistentArtifact(InstanceId id, ArtifactId artifact)
    {
        const auto it = m_artifacts.find(id);
        if (it == m_artifacts.end())
            return false;
        return it->second.erase(artifact) > 0;
    }

    std::size_t InstanceSignalLedger::persistentArtifactCount(InstanceId id) const
    {
        const auto it = m_artifacts.find(id);
        return it == m_artifacts.end() ? 0 : it->second.size();
    }

    const std::unordered_map<ArtifactId, std::string>& InstanceSignalLedger::persistentArtifacts(InstanceId id) const
    {
        const auto it = m_artifacts.find(id);
        return it == m_artifacts.end() ? kEmptyArtifacts : it->second;
    }

    void InstanceSignalLedger::setPersistentPin(InstanceId id, bool persistent)
    {
        m_persistentPins[id] = persistent;
    }

    bool InstanceSignalLedger::persistentPin(InstanceId id) const
    {
        const auto it = m_persistentPins.find(id);
        return it != m_persistentPins.end() && it->second;
    }

    bool InstanceSignalLedger::isPersistent(InstanceId id) const
    {
        if (persistentPin(id))
            return true;
        return persistentArtifactCount(id) > 0;
    }

    void InstanceSignalLedger::syncRecord(InstanceRecord& record) const
    {
        record.occupantCount = static_cast<std::uint32_t>(occupantCount(record.id));
        record.timerCount = static_cast<std::uint32_t>(timerCount(record.id));
        record.referenceCount = static_cast<std::uint32_t>(referenceCount(record.id));
        record.persistent = isPersistent(record.id);
    }

    const std::unordered_map<InstanceId, std::unordered_set<OccupantId>>& InstanceSignalLedger::occupantMaps() const
    {
        return m_occupants;
    }

    const std::unordered_map<InstanceId, std::unordered_set<TimerId>>& InstanceSignalLedger::timerMaps() const
    {
        return m_timers;
    }

    const std::unordered_map<InstanceId, std::unordered_set<ReferenceTokenId>>&
    InstanceSignalLedger::referenceMaps() const
    {
        return m_referenceTokens;
    }

    const std::unordered_map<InstanceId, std::unordered_map<ArtifactId, std::string>>&
    InstanceSignalLedger::artifactMaps() const
    {
        return m_artifacts;
    }

    const std::unordered_map<InstanceId, bool>& InstanceSignalLedger::persistentPins() const
    {
        return m_persistentPins;
    }
}
