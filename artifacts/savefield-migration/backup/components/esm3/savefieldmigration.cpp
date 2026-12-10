#include "savefieldmigration.hpp"

#include "esmreader.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>

namespace ESM
{
    namespace
    {
        constexpr std::size_t kScalarSize = sizeof(std::int32_t);

        // Converts a legacy integer stat value to the current float
        // representation. Float32 has 24 mantissa bits, so integers above
        // 2^24 are not all exactly representable. Require the conversion to
        // round trip exactly; otherwise the player's progress would change
        // silently during migration.
        float convertLegacyInteger(std::int32_t value, const SaveFieldPath& path)
        {
            const float converted = static_cast<float>(value);
            if (static_cast<std::int64_t>(converted) != static_cast<std::int64_t>(value))
            {
                throw SaveNumericSemanticsError(path,
                    "integer stat value " + std::to_string(value)
                        + " cannot be represented as float without changing semantics");
            }
            return converted;
        }

        std::string nextSubrecordDescription(ESMReader& esm)
        {
            if (!esm.hasMoreSubs())
                return "<end of record>";
            return esm.retSubName().toString();
        }
    }

    SaveFieldPath SaveFieldPath::withSubrecord(std::string_view subrecord) const
    {
        SaveFieldPath result = *this;
        result.mSubrecord = std::string(subrecord);
        return result;
    }

    std::string SaveFieldPath::toString() const
    {
        std::string result;
        result.reserve(mRecord.size() + mSection.size() + mField.size() + mSubrecord.size() + 4);
        const auto appendPart = [&](const std::string& part) {
            if (part.empty())
                return;
            if (!result.empty())
                result.push_back('/');
            result += part;
        };
        appendPart(mRecord);
        appendPart(mSection);
        appendPart(mField);
        appendPart(mSubrecord);
        return result;
    }

    SaveMigrationError::SaveMigrationError(SaveFieldPath path, std::string message)
        : std::runtime_error(message)
        , mPath(std::move(path))
    {
    }

    SaveFieldMigration::SaveFieldMigration()
        : mLimits{}
    {
    }

    SaveFieldMigration::SaveFieldMigration(SaveMigrationLimits limits)
        : mLimits(std::move(limits))
    {
    }

    void SaveFieldMigration::retainField(std::size_t bytes)
    {
        mLiveBytes += bytes;
        mPeakLiveBytes = std::max(mPeakLiveBytes, mLiveBytes);
    }

    void SaveFieldMigration::releaseField(std::size_t bytes)
    {
        mLiveBytes = mLiveBytes >= bytes ? mLiveBytes - bytes : 0;
    }

    std::size_t SaveFieldMigration::requireSubrecord(ESMReader& esm, const NAME& tag,
                                                     const SaveFieldPath& path, std::size_t expectedSize)
    {
        const SaveFieldPath taggedPath = path.withSubrecord(tag.toStringView());
        if (!esm.isNextSub(tag))
        {
            throw MissingSaveFieldError(taggedPath,
                "Missing required subrecord " + tag.toString() + " for field " + path.toString()
                    + "; the next subrecord is " + nextSubrecordDescription(esm));
        }

        esm.getSubHeader();
        const std::size_t size = esm.getSubSize();
        if (size > mLimits.mMaxFieldBytes)
        {
            throw SaveMigrationLimitError(taggedPath,
                "Subrecord " + tag.toString() + " payload of " + std::to_string(size)
                    + " bytes exceeds the migration limit of " + std::to_string(mLimits.mMaxFieldBytes)
                    + " bytes for field " + path.toString());
        }
        if (size != expectedSize)
        {
            throw SaveMigrationError(taggedPath,
                "Subrecord " + tag.toString() + " for field " + path.toString() + " has size "
                    + std::to_string(size) + ", expected " + std::to_string(expectedSize));
        }
        return size;
    }

    std::size_t SaveFieldMigration::optionalSubrecord(ESMReader& esm, const NAME& tag,
                                                    const SaveFieldPath& path, std::size_t expectedSize)
    {
        if (!esm.isNextSub(tag))
            return 0;

        esm.getSubHeader();
        const std::size_t size = esm.getSubSize();
        const SaveFieldPath taggedPath = path.withSubrecord(tag.toStringView());
        if (size > mLimits.mMaxFieldBytes)
        {
            throw SaveMigrationLimitError(taggedPath,
                "Subrecord " + tag.toString() + " payload of " + std::to_string(size)
                    + " bytes exceeds the migration limit of " + std::to_string(mLimits.mMaxFieldBytes)
                    + " bytes for field " + path.toString());
        }
        if (size != expectedSize)
        {
            throw SaveMigrationError(taggedPath,
                "Subrecord " + tag.toString() + " for field " + path.toString() + " has size "
                    + std::to_string(size) + ", expected " + std::to_string(expectedSize));
        }
        return size;
    }

    StatState<float> SaveFieldMigration::migrateLegacyStat(ESMReader& esm, FormatVersion formatVersion,
                                                           const SaveFieldPath& path)
    {
        const bool legacyIntegerStats = formatVersion <= MaxIntFallbackFormatVersion;
        StatState<float> result;

        // STBA is the base value and is always written by StatState::save.
        {
            const NAME tag{"STBA"};
            const std::size_t size = requireSubrecord(esm, tag, path, kScalarSize);
            retainField(size);
            if (legacyIntegerStats)
            {
                std::int32_t base = 0;
                esm.getT(base);
                result.mBase = convertLegacyInteger(base, path.withSubrecord("STBA"));
            }
            else
            {
                float base = 0.f;
                esm.getT(base);
                result.mBase = base;
            }
            mTotalBytesRead += size;
            releaseField(size);
        }

        // STMO (modifier) and STCU (current value) are optional because
        // StatState::save omits zero values.
        const auto readOptionalScalar = [&](const char* tagName, float& target, bool integerEncoding) {
            NAME tag;
            tag.assign(tagName);
            const std::size_t size = optionalSubrecord(esm, tag, path, kScalarSize);
            if (size == 0)
                return;

            retainField(size);
            if (integerEncoding)
            {
                std::int32_t value = 0;
                esm.getT(value);
                target = convertLegacyInteger(value, path.withSubrecord(tagName));
            }
            else
            {
                float value = 0.f;
                esm.getT(value);
                target = value;
            }
            mTotalBytesRead += size;
            releaseField(size);
        };

        readOptionalScalar("STMO", result.mMod, legacyIntegerStats);
        readOptionalScalar("STCU", result.mCurrent, legacyIntegerStats);

        // Damage and progress are stored as float in every supported version.
        readOptionalScalar("STDF", result.mDamage, false);
        readOptionalScalar("STPR", result.mProgress, false);

        return result;
    }
}
