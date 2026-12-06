#ifndef OPENMW_COMPONENTS_INSTANCE_INSTANCE_TABLE_HPP
#define OPENMW_COMPONENTS_INSTANCE_INSTANCE_TABLE_HPP

#include "instance_types.hpp"

#include <unordered_map>
#include <vector>

namespace Instance
{
    /// One row of the instance ledger.
    ///
    /// The four structural columns required by the feature specification are:
    ///   - `id`            : 实例 (the instance identity)
    ///   - `referenceCount` : 引用 (external references, e.g. global scripts)
    ///   - `lastActive`     : 最后活跃 (most recent activity timestamp)
    ///   - `persistent`     : 持久标记 (whether persistent state is attached)
    ///
    /// `occupantCount` and `timerCount` back the "no people / no timers"
    /// conditions. Rows live in a contiguous vector so the reclamation scan is
    /// a cache-friendly linear pass; the id -> index map gives O(1) lookup.
    struct InstanceRecord
    {
        InstanceId id = 0;
        Generation generation = 1;
        std::uint64_t revision = 0;

        std::uint32_t occupantCount = 0;
        std::uint32_t timerCount = 0;
        std::uint32_t referenceCount = 0; ///< 引用 column

        bool persistent = false; ///< 持久标记 column

        TimePoint createdAt{};
        TimePoint lastActive{}; ///< 最后活跃 column

        /// Human readable diagnostic label (cell name, dungeon id, ...).
        std::string label;
    };

    /// The instance-reference/last-active/persistent-flag table.
    ///
    /// This is a pure data structure: no locking and no engine dependencies.
    /// `InstanceReaper` serializes access with a mutex and runs the reclaim
    /// judgment over `rows()` before performing any deletion.
    class InstanceTable
    {
    public:
        InstanceTable() = default;

        /// Inserts a row. Returns false if an row with the same id exists.
        bool insert(const InstanceRecord& record);

        /// Returns a mutable row pointer, or nullptr. The pointer is only valid
        /// until the next insert/erase/clear on the table.
        InstanceRecord* find(InstanceId id);
        const InstanceRecord* find(InstanceId id) const;

        /// Vector index of the id, or `npos` when absent.
        std::size_t indexOf(InstanceId id) const;

        /// Removes the row (swap-remove). Returns false when the id is absent.
        bool erase(InstanceId id);

        void clear();

        std::size_t size() const noexcept { return m_rows.size(); }
        bool empty() const noexcept { return m_rows.empty(); }

        /// Contiguous scan view used by the reclamation sweep.
        const std::vector<InstanceRecord>& rows() const noexcept { return m_rows; }
        std::vector<InstanceRecord>& rows() noexcept { return m_rows; }

        const std::unordered_map<InstanceId, std::size_t>& index() const noexcept { return m_index; }

        static constexpr std::size_t npos = static_cast<std::size_t>(-1);

    private:
        std::vector<InstanceRecord> m_rows;
        std::unordered_map<InstanceId, std::size_t> m_index;
    };
}

#endif
