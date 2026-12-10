#ifndef OPENMW_ESM3_SAVEFIELDMIGRATION_HPP
#define OPENMW_ESM3_SAVEFIELDMIGRATION_HPP

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "components/esm/esmcommon.hpp"

#include "formatversion.hpp"
#include "statstate.hpp"

namespace ESM
{
    class ESMReader;

    // Logical coordinates of a field inside a legacy save record.
    //
    // mRecord and mSection identify the save record and the data group
    // (for example "PLAY" / "player.skills"); mField names the indexed field
    // (for example "skill[3]"). mSubrecord holds the binary four-character
    // sub-record tag (for example "STBA") and is attached by the migrator
    // while the field is being read.
    struct SaveFieldPath
    {
        std::string mRecord;
        std::string mSection;
        std::string mField;
        std::string mSubrecord;

        SaveFieldPath() = default;

        SaveFieldPath(std::string record, std::string section, std::string field)
            : mRecord(std::move(record))
            , mSection(std::move(section))
            , mField(std::move(field))
        {
        }

        // Returns a copy that additionally carries the binary sub-record tag.
        SaveFieldPath withSubrecord(std::string_view subrecord) const;

        // Human-readable location, for example "PLAY/player.skills/skill[3]/STBA".
        std::string toString() const;
    };

    // Memory policy for one migration run.
    //
    // A sub-record whose declared payload is larger than mMaxFieldBytes is
    // rejected before its bytes are read. The migrator never allocates a
    // buffer sized from untrusted input, so a corrupt or oversized field
    // cannot drive migration memory unbounded.
    struct SaveMigrationLimits
    {
        std::size_t mMaxFieldBytes = 64 * 1024;
    };

    // Base class for every migration failure. The structured path lets the
    // loading code and the player-facing error report point at the exact
    // record, field and sub-record that could not be migrated.
    class SaveMigrationError : public std::runtime_error
    {
    public:
        SaveMigrationError(SaveFieldPath path, std::string message);

        const SaveFieldPath& getPath() const noexcept { return mPath; }

    private:
        SaveFieldPath mPath;
    };

    // A required sub-record (the STBA base value of a StatState block) is
    // missing or another sub-record appeared where it was expected.
    class MissingSaveFieldError final : public SaveMigrationError
    {
    public:
        MissingSaveFieldError(SaveFieldPath path, std::string message)
            : SaveMigrationError(std::move(path), std::move(message))
        {
        }
    };

    // A sub-record payload exceeds the configured migration memory cap.
    class SaveMigrationLimitError final : public SaveMigrationError
    {
    public:
        SaveMigrationLimitError(SaveFieldPath path, std::string message)
            : SaveMigrationError(std::move(path), std::move(message))
        {
        }
    };

    // A legacy integer value cannot be converted to the current float stat
    // representation while keeping the same numeric meaning.
    class SaveNumericSemanticsError final : public SaveMigrationError
    {
    public:
        SaveNumericSemanticsError(SaveFieldPath path, std::string message)
            : SaveMigrationError(std::move(path), std::move(message))
        {
        }
    };

    // Streams legacy StatState blocks out of an ESM3 save without loading the
    // whole save game.
    //
    // Each block consists of the ordered STBA/STMO/STCU/STDF/STPR sub-records
    // produced by StatState::save. Only the scalar field currently being read
    // is live; migrateLegacyStats processes blocks one at a time and hands each
    // result to a sink, so peak memory stays independent of the number of
    // attributes or skills in the save.
    class SaveFieldMigration
    {
    public:
        SaveFieldMigration();
        explicit SaveFieldMigration(SaveMigrationLimits limits);

        // Reads one StatState block at the current reader position.
        //
        // Format versions at or below MaxIntFallbackFormatVersion encode
        // STBA/STMO/STCU as int32. Those integers are converted to float with
        // an exact round-trip check so values that float cannot represent
        // exactly are reported instead of silently rounded. From
        // MaxIntFallbackFormatVersion + 1 through MaxFixedStatsFormatVersion
        // all five values are encoded as float32. STDF and STPR are always
        // float32.
        StatState<float> migrateLegacyStat(ESMReader& esm, FormatVersion formatVersion,
                                           const SaveFieldPath& path);

        // Reads count consecutive StatState blocks and forwards every block to
        // sink. The mField part of path receives a "[index]" suffix for each
        // block so diagnostics stay tied to the concrete attribute/skill.
        template <typename Sink>
        void migrateLegacyStats(ESMReader& esm, FormatVersion formatVersion, std::size_t count,
                                const SaveFieldPath& path, Sink&& sink)
        {
            for (std::size_t index = 0; index < count; ++index)
            {
                SaveFieldPath blockPath = path;
                blockPath.mField += '[' + std::to_string(index) + ']';
                sink(migrateLegacyStat(esm, formatVersion, blockPath));
            }
        }

        // High-water mark of field bytes accounted as live during this run.
        std::size_t getPeakLiveBytes() const noexcept { return mPeakLiveBytes; }

        // Total sub-record payload bytes consumed by this migrator.
        std::size_t getTotalBytesRead() const noexcept { return mTotalBytesRead; }

        const SaveMigrationLimits& getLimits() const noexcept { return mLimits; }

    private:
        std::size_t requireSubrecord(ESMReader& esm, const ESM::NAME& tag, const SaveFieldPath& path,
                                    std::size_t expectedSize);
        std::size_t optionalSubrecord(ESMReader& esm, const ESM::NAME& tag, const SaveFieldPath& path,
                                      std::size_t expectedSize);

        void retainField(std::size_t bytes);
        void releaseField(std::size_t bytes);

        SaveMigrationLimits mLimits;
        std::size_t mLiveBytes = 0;
        std::size_t mPeakLiveBytes = 0;
        std::size_t mTotalBytesRead = 0;
    };
}

#endif
