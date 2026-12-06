#include "instance_table.hpp"

#include <utility>

namespace Instance
{
    bool InstanceTable::insert(const InstanceRecord& record)
    {
        if (m_index.find(record.id) != m_index.end())
            return false;

        const std::size_t position = m_rows.size();
        m_rows.push_back(record);
        m_index.emplace(record.id, position);
        return true;
    }

    InstanceRecord* InstanceTable::find(InstanceId id)
    {
        const auto it = m_index.find(id);
        if (it == m_index.end())
            return nullptr;
        return &m_rows[it->second];
    }

    const InstanceRecord* InstanceTable::find(InstanceId id) const
    {
        const auto it = m_index.find(id);
        if (it == m_index.end())
            return nullptr;
        return &m_rows[it->second];
    }

    std::size_t InstanceTable::indexOf(InstanceId id) const
    {
        const auto it = m_index.find(id);
        if (it == m_index.end())
            return npos;
        return it->second;
    }

    bool InstanceTable::erase(InstanceId id)
    {
        const auto it = m_index.find(id);
        if (it == m_index.end())
            return false;

        const std::size_t position = it->second;
        const std::size_t lastPosition = m_rows.size() - 1;

        if (position != lastPosition)
        {
            m_rows[position] = std::move(m_rows[lastPosition]);
            m_index[m_rows[position].id] = position;
        }

        m_rows.pop_back();
        m_index.erase(it);
        return true;
    }

    void InstanceTable::clear()
    {
        m_rows.clear();
        m_index.clear();
    }
}
