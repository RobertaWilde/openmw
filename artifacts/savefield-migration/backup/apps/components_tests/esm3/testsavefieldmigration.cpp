#include <components/esm3/esmreader.hpp>
#include <components/esm3/esmwriter.hpp>
#include <components/esm3/savefieldmigration.hpp>
#include <components/esm3/statstate.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace ESM
{
    namespace
    {
        using WriteRecordCallback = std::function<void(ESMWriter&)>;

        std::unique_ptr<ESMReader> makeReader(FormatVersion version, WriteRecordCallback writeRecord)
        {
            auto stream = std::make_unique<std::stringstream>();
            ESMWriter writer;
            writer.setFormatVersion(version);
            writer.save(*stream);
            writer.startRecord(NAME{"PLAY"});
            writeRecord(writer);
            writer.endRecord(NAME{"PLAY"});
            writer.close();

            auto reader = std::make_unique<ESMReader>();
            reader->open(std::move(stream), "stream");
            return reader;
        }

        void enterPlayRecord(ESMReader& reader, FormatVersion version)
        {
            EXPECT_EQ(reader.getFormatVersion(), version);
            ASSERT_TRUE(reader.hasMoreRecs());
            EXPECT_EQ(reader.getRecName(), NAME{"PLAY"});
            reader.getRecHeader();
        }

        void writeRawSubrecord(ESMWriter& writer, const char* tag, const std::vector<std::uint8_t>& payload)
        {
            NAME tagName;
            tagName.assign(tag);
            writer.startSubRecord(tagName);
            writer.write(reinterpret_cast<const char*>(payload.data()), payload.size());
            writer.endRecord(tagName);
        }

        SaveFieldPath skillPath(std::size_t index)
        {
            return SaveFieldPath{"PLAY", "npc-stats.skills", "skill[" + std::to_string(index) + "]"};
        }
    }

    TEST(SaveFieldMigrationTest, ReadsFloatLegacyStatWithoutChangingValues)
    {
        const FormatVersion version = MaxFixedStatsFormatVersion;
        auto reader = makeReader(version, [](ESMWriter& writer) {
            StatState<float> stat;
            stat.mBase = 12.25f;
            stat.mMod = -3.5f;
            stat.mCurrent = 8.75f;
            stat.mDamage = 1.125f;
            stat.mProgress = 0.5f;
            stat.save(writer);
        });
        enterPlayRecord(*reader, version);

        SaveFieldMigration migration;
        const StatState<float> result
            = migration.migrateLegacyStat(*reader, version, SaveFieldPath{"PLAY", "player.skills", "skill[0]"});

        EXPECT_FLOAT_EQ(result.mBase, 12.25f);
        EXPECT_FLOAT_EQ(result.mMod, -3.5f);
        EXPECT_FLOAT_EQ(result.mCurrent, 8.75f);
        EXPECT_FLOAT_EQ(result.mDamage, 1.125f);
        EXPECT_FLOAT_EQ(result.mProgress, 0.5f);
    }

    TEST(SaveFieldMigrationTest, ReadsIntegerFallbackStatWithExactSemantics)
    {
        const FormatVersion version = MaxIntFallbackFormatVersion;
        auto reader = makeReader(version, [](ESMWriter& writer) {
            StatState<int> stat;
            stat.mBase = -42;
            stat.mMod = 7;
            stat.mCurrent = -35;
            stat.mDamage = 2.5f;
            stat.mProgress = 0.125f;
            stat.save(writer);
        });
        enterPlayRecord(*reader, version);

        SaveFieldMigration migration;
        const StatState<float> result
            = migration.migrateLegacyStat(*reader, version, SaveFieldPath{"PLAY", "player.attributes", "attribute[0]"});

        EXPECT_FLOAT_EQ(result.mBase, -42.f);
        EXPECT_FLOAT_EQ(result.mMod, 7.f);
        EXPECT_FLOAT_EQ(result.mCurrent, -35.f);
        EXPECT_FLOAT_EQ(result.mDamage, 2.5f);
        EXPECT_FLOAT_EQ(result.mProgress, 0.125f);
    }

    TEST(SaveFieldMigrationTest, MissingRequiredBaseFieldLocatesPathAndActualTag)
    {
        const FormatVersion version = MaxIntFallbackFormatVersion;
        auto reader = makeReader(version, [](ESMWriter& writer) {
            writer.startSubRecord("STMO");
            writer.writeT<std::int32_t>(7);
            writer.endRecord("STMO");
        });
        enterPlayRecord(*reader, version);

        SaveFieldMigration migration;
        const SaveFieldPath path{"PLAY", "state", "skill[0]"};
        try
        {
            migration.migrateLegacyStat(*reader, version, path);
            FAIL() << "Expected MissingSaveFieldError";
        }
        catch (const MissingSaveFieldError& error)
        {
            EXPECT_EQ(error.getPath().mRecord, "PLAY");
            EXPECT_EQ(error.getPath().mSection, "state");
            EXPECT_EQ(error.getPath().mField, "skill[0]");
            EXPECT_EQ(error.getPath().mSubrecord, "STBA");
            EXPECT_NE(std::string(error.what()).find("STMO"), std::string::npos)
                << "diagnostic should name the sub-record that was actually found";
            EXPECT_NE(std::string(error.what()).find("skill[0]"), std::string::npos);
        }
    }

    TEST(SaveFieldMigrationTest, EmptyRecordReportsMissingBaseField)
    {
        const FormatVersion version = MaxFixedStatsFormatVersion;
        auto reader = makeReader(version, [](ESMWriter&) {});
        enterPlayRecord(*reader, version);

        SaveFieldMigration migration;
        EXPECT_THROW(migration.migrateLegacyStat(*reader, version, skillPath(2)), MissingSaveFieldError);
    }

    TEST(SaveFieldMigrationTest, AbsentOptionalFieldsStayDefault)
    {
        const FormatVersion version = MaxFixedStatsFormatVersion;
        auto reader = makeReader(version, [](ESMWriter& writer) {
            StatState<float> stat;
            stat.mBase = 42.f;
            stat.save(writer);
        });
        enterPlayRecord(*reader, version);

        SaveFieldMigration migration;
        const StatState<float> result = migration.migrateLegacyStat(*reader, version, skillPath(0));

        EXPECT_FLOAT_EQ(result.mBase, 42.f);
        EXPECT_FLOAT_EQ(result.mMod, 0.f);
        EXPECT_FLOAT_EQ(result.mCurrent, 0.f);
        EXPECT_FLOAT_EQ(result.mDamage, 0.f);
        EXPECT_FLOAT_EQ(result.mProgress, 0.f);
    }
    TEST(SaveFieldMigrationTest, OversizedFieldIsRejectedBeforeBuffering)
    {
        const FormatVersion version = MaxFixedStatsFormatVersion;
        auto reader = makeReader(version, [](ESMWriter& writer) {
            StatState<float> stat;
            stat.mBase = 1.f;
            stat.save(writer);
        });
        enterPlayRecord(*reader, version);

        SaveMigrationLimits limits;
        limits.mMaxFieldBytes = 3;
        SaveFieldMigration migration(limits);
        try
        {
            migration.migrateLegacyStat(*reader, version,
                                        SaveFieldPath{"PLAY", "state", "attribute[0]"});
            FAIL() << "Expected SaveMigrationLimitError";
        }
        catch (const SaveMigrationLimitError& error)
        {
            EXPECT_EQ(error.getPath().mSubrecord, "STBA");
            EXPECT_NE(std::string(error.what()).find("migration limit"), std::string::npos);
        }
        EXPECT_EQ(migration.getPeakLiveBytes(), 0U)
            << "an over-cap field must not be retained or counted as live";
        EXPECT_EQ(migration.getTotalBytesRead(), 0U);
    }

    TEST(SaveFieldMigrationTest, FieldAtCapIsAcceptedAndAccounted)
    {
        const FormatVersion version = MaxFixedStatsFormatVersion;
        auto reader = makeReader(version, [](ESMWriter& writer) {
            StatState<float> stat;
            stat.mBase = 1.f;
            stat.save(writer);
        });
        enterPlayRecord(*reader, version);

        SaveMigrationLimits limits;
        limits.mMaxFieldBytes = 4;
        SaveFieldMigration migration(limits);
        const StatState<float> result
            = migration.migrateLegacyStat(*reader, version, SaveFieldPath{"PLAY", "state", "attribute[0]"});

        EXPECT_FLOAT_EQ(result.mBase, 1.f);
        EXPECT_EQ(migration.getPeakLiveBytes(), 4U);
        EXPECT_EQ(migration.getTotalBytesRead(), 4U);
    }

    TEST(SaveFieldMigrationTest, BatchStreamsBlocksWithBoundedMemory)
    {
        constexpr std::size_t count = 6;
        const FormatVersion version = MaxFixedStatsFormatVersion;
        auto reader = makeReader(version, [](ESMWriter& writer) {
            for (std::size_t i = 0; i < count; ++i)
            {
                StatState<float> stat;
                stat.mBase = static_cast<float>(i + 1);
                stat.mMod = static_cast<float>(i + 2);
                stat.mCurrent = static_cast<float>(i + 3);
                stat.mDamage = 0.5f;
                stat.mProgress = 0.25f;
                stat.save(writer);
            }
        });
        enterPlayRecord(*reader, version);

        SaveMigrationLimits limits;
        limits.mMaxFieldBytes = 64;
        SaveFieldMigration migration(limits);
        float baseSum = 0.f;
        std::vector<float> bases;
        migration.migrateLegacyStats(*reader, version, count, SaveFieldPath{"PLAY", "NPCS", "skill"},
                                     [&](const StatState<float>& stat) {
                                         baseSum += stat.mBase;
                                         bases.push_back(stat.mBase);
                                     });

        EXPECT_FLOAT_EQ(baseSum, 21.f);
        ASSERT_EQ(bases.size(), count);
        for (std::size_t i = 0; i < count; ++i)
            EXPECT_FLOAT_EQ(bases[i], static_cast<float>(i + 1));
        EXPECT_LT(migration.getPeakLiveBytes(), limits.mMaxFieldBytes);
        EXPECT_GT(migration.getTotalBytesRead(), limits.mMaxFieldBytes)
            << "six five-field blocks consume far more than one field cap";
    }

    TEST(SaveFieldMigrationTest, BatchReportsIndexedPathOfFailingBlock)
    {
        const FormatVersion version = MaxFixedStatsFormatVersion;
        auto reader = makeReader(version, [](ESMWriter& writer) {
            StatState<float> good;
            good.mBase = 1.f;
            good.save(writer);

            writer.startSubRecord("STMO");
            writer.writeT<float>(9.f);
            writer.endRecord("STMO");
        });
        enterPlayRecord(*reader, version);

        SaveFieldMigration migration;
        std::size_t consumed = 0;
        try
        {
            migration.migrateLegacyStats(*reader, version, 2, SaveFieldPath{"PLAY", "NPCS", "skill"},
                                         [&](const StatState<float>&) { ++consumed; });
            FAIL() << "Expected MissingSaveFieldError for the second block";
        }
        catch (const MissingSaveFieldError& error)
        {
            EXPECT_EQ(consumed, 1U);
            EXPECT_EQ(error.getPath().mField, "skill[1]");
            EXPECT_EQ(error.getPath().mSubrecord, "STBA");
        }
    }

    TEST(SaveFieldMigrationTest, NonExactIntegerToFloatIsRejected)
    {
        const FormatVersion version = MaxIntFallbackFormatVersion;
        auto reader = makeReader(version, [](ESMWriter& writer) {
            StatState<int> stat;
            stat.mBase = (1 << 24) + 1;
            stat.save(writer);
        });
        enterPlayRecord(*reader, version);

        SaveFieldMigration migration;
        try
        {
            migration.migrateLegacyStat(*reader, version,
                                        SaveFieldPath{"PLAY", "state", "attribute[0]"});
            FAIL() << "Expected SaveNumericSemanticsError";
        }
        catch (const SaveNumericSemanticsError& error)
        {
            EXPECT_EQ(error.getPath().mSubrecord, "STBA");
            EXPECT_NE(std::string(error.what()).find("semantics"), std::string::npos);
        }
    }

    TEST(SaveFieldMigrationTest, ExactlyRepresentableIntegerBoundaryIsPreserved)
    {
        const FormatVersion version = MaxIntFallbackFormatVersion;
        auto reader = makeReader(version, [](ESMWriter& writer) {
            StatState<int> stat;
            stat.mBase = 1 << 24;
            stat.mMod = -100;
            stat.save(writer);
        });
        enterPlayRecord(*reader, version);

        SaveFieldMigration migration;
        const StatState<float> result
            = migration.migrateLegacyStat(*reader, version, SaveFieldPath{"PLAY", "state", "attribute[3]"});

        EXPECT_FLOAT_EQ(result.mBase, static_cast<float>(1 << 24));
        EXPECT_FLOAT_EQ(result.mMod, -100.f);
    }

    TEST(SaveFieldMigrationTest, WrongSubrecordSizeIsReportedWithPath)
    {
        const FormatVersion version = MaxFixedStatsFormatVersion;
        auto reader = makeReader(version, [](ESMWriter& writer) {
            const std::vector<std::uint8_t> payload(8, 0);
            writeRawSubrecord(writer, "STBA", payload);
        });
        enterPlayRecord(*reader, version);

        SaveFieldMigration migration;
        const SaveFieldPath path{"PLAY", "state", "attribute[0]"};
        EXPECT_THROW(migration.migrateLegacyStat(*reader, version, path), SaveMigrationError);
    }

    TEST(SaveFieldPathTest, ToStringIncludesEveryLocationPart)
    {
        const SaveFieldPath path{"PLAY", "player.skills", "skill[7]"};
        EXPECT_EQ(path.toString(), "PLAY/player.skills/skill[7]");
        const SaveFieldPath tagged = path.withSubrecord("STBA");
        EXPECT_EQ(tagged.toString(), "PLAY/player.skills/skill[7]/STBA");
        EXPECT_EQ(path.mSubrecord, std::string());
    }
}
