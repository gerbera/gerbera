/*GRB*

    Gerbera - https://gerbera.io/

    test_ffmpeg_subtitles.cc - this file is part of Gerbera.

    Copyright (C) 2026 Gerbera Contributors

    Gerbera is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License version 2
    as published by the Free Software Foundation.

    Gerbera is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Gerbera.  If not, see <http://www.gnu.org/licenses/>.

    $Id$
*/

#ifdef HAVE_FFMPEG

#include "cds/cds_item.h"
#include "cds/cds_resource.h"
#include "config/config_setup.h"
#include "config/result/directory_tweak.h"
#include "config/result/transcoding.h"
#include "content/content_manager.h"
#include "context.h"
#include "iohandler/io_handler.h"
#include "metadata/ffmpeg_handler.h"
#include "metadata/metadata_enums.h"
#include "metadata/metadata_service.h"
#include "request_handler/file_request_handler.h"
#include "transcoding/soundtrack_cache.h"
#include "transcoding/soundtrack_reader.h"
#include "transcoding/transcode_io_handler.h"
#include "upnp/clients.h"
#include "upnp/compat.h"
#include "upnp/xml_builder.h"
#include "util/grb_fs.h"
#include "util/mime.h"
#include "util/string_converter.h"
#include "util/tools.h"
#ifdef HAVE_INOTIFY
#include "content/inotify/autoscan_inotify.h"
#ifdef HAVE_JS
#include "content/inotify/scripting_inotify.h"
#endif
#endif

#include "../mock/config_mock.h"
#include "../mock/database_mock.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>

extern "C" {
#include <libavformat/version.h>
#include <libavutil/intreadwrite.h>
}

class FfmpegSubtitleConfig final : public ConfigMock {
public:
    std::string getOption(ConfigVal) const override { return {}; }

    bool getBoolOption(ConfigVal option) const override
    {
        if (option == ConfigVal::IMPORT_LIBOPTS_FFMPEG_ENABLED || option == ConfigVal::IMPORT_LIBOPTS_FFMPEG_STREAMS_ENABLED)
            return true;
        return ConfigMock::getBoolOption(option);
    }

    std::shared_ptr<DirectoryConfigList> getDirectoryTweakOption(ConfigVal) const override
    {
        return std::make_shared<DirectoryConfigList>();
    }
};

class FfmpegSubtitleDatabase final : public DatabaseMock {
public:
    using DatabaseMock::DatabaseMock;
    std::shared_ptr<CdsObject> object;

    std::shared_ptr<CdsObject> loadObject(int, const std::string&) override { return object; }
};

/// @brief read all data of an io handler
static std::string readAll(std::unique_ptr<IOHandler> io)
{
    std::string result;
    std::array<std::byte, 1024> buffer {};

    io->open(UPNP_READ);
    while (result.size() < 1024 * 1024) {
        auto count = io->read(buffer.data(), buffer.size());
        if (count <= 0) {
            EXPECT_EQ(count, GRB_READ_END);
            break;
        }
        result.append(reinterpret_cast<const char*>(buffer.data()), count);
    }
    EXPECT_LT(result.size(), 1024U * 1024);
    io->close();

    return result;
}

/// @brief Select the main audio track for the streaming and file tests.
static std::shared_ptr<TranscodingProfile> makeSoundtrackProfile()
{
    auto profile = std::make_shared<TranscodingProfile>(true, TranscodingType::Internal, "soundtrack");
    profile->encoder.setVCodec("none");
    return profile;
}

/// @brief Read an independent stream without preparing a cached file.
static std::string readSoundtrack(const fs::path& source, const std::shared_ptr<TranscodingProfile>& profile,
    std::optional<std::chrono::milliseconds> start = {}, std::optional<std::chrono::milliseconds> end = {})
{
    return readAll(std::make_unique<TranscodeInternalIOHandler>(source, fs::temp_directory_path(), profile, nullptr, 0, start, end));
}

TEST(FfmpegSoundtrackTest, ExtractsAudioAfterTheVideoStreamAndRejectsSilentVideo)
{
    auto profile = makeSoundtrackProfile();
    profile->encoder.setACodec("aac");
    profile->encoder.setFormat("adts");
    const auto video = fs::absolute("fixtures/bpm-accuracy.mp4");
    auto bytes = readSoundtrack(video, profile);
    ASSERT_GT(bytes.size(), 7U);
    EXPECT_EQ(static_cast<unsigned char>(bytes[0]), 0xff);
    EXPECT_EQ(bytes[1] & 0xf0, 0xf0);
    profile->encoder.setACodec("flac");
    profile->encoder.setFormat("flac");
    auto flac = readSoundtrack(video, profile);
    EXPECT_EQ(flac.substr(0, 4), "fLaC");
    TranscodeInternalIOHandler silent(fs::absolute("fixtures/embedded-subtitles.mkv"), fs::temp_directory_path(), profile, nullptr);
    EXPECT_THROW(silent.open(UPNP_READ), std::runtime_error);
}

TEST(FfmpegSoundtrackTest, StartsAnIndependentFlacStreamInsideAnAudioFrame)
{
    using namespace std::chrono_literals;
    const auto video = fs::absolute("fixtures/bpm-accuracy.mp4");
    auto pcm = makeSoundtrackProfile();
    pcm->encoder.setFormat("s16le");
    pcm->encoder.setACodec("pcm_s16le");
    const auto full = readSoundtrack(video, pcm);

    auto flac = makeSoundtrackProfile();
    flac->encoder.setFormat("flac");
    flac->encoder.setACodec("flac");
    const auto dir = fs::temp_directory_path() / ("grb-test-soundtrack-" + generateRandomId());
    ASSERT_TRUE(fs::create_directory(dir));
    SoundtrackFile output;
    output.path = dir / "audio.flac";
    auto writeFlac = [&output](const std::string& bytes) {
        EXPECT_EQ(bytes.substr(0, 4), "fLaC");
        GrbFile(output.path).writeBinaryFile(reinterpret_cast<const std::byte*>(bytes.data()), bytes.size());
    };
    // Both positions cut through AAC frames. The second also seeks past the beginning.
    for (auto start : { 37ms, 137ms }) {
        SCOPED_TRACE(start.count());
        writeFlac(readSoundtrack(video, flac, start));
        // Decode the entire standalone FLAC, including the final partial frame.
        const auto skip = start.count() * 48 * 2 * sizeof(std::int16_t); // 48 kHz stereo
        ASSERT_GT(full.size(), skip);
        EXPECT_EQ(readSoundtrack(output.path, pcm), full.substr(skip));
    }

    // Generate a varying stereo signal so a duplicated or missing sample at
    // the join cannot hide in the silent AAC fixture.
    flac->encoder.setAFilter("aeval=sin(n/17)|sin(n/31)");
    const auto tone = readSoundtrack(video, flac);
    flac->encoder.setAFilter({});
    for (int rate : { 48000, 44100 }) {
        SCOPED_TRACE(rate);
        writeFlac(tone);
        flac->setSampleFreq(rate == 48000 ? SOURCE : rate);
        const auto whole = readSoundtrack(output.path, flac, 0ms, 190ms);
        const auto first = readSoundtrack(output.path, flac, 0ms, 137ms);
        const auto second = readSoundtrack(output.path, flac, 137ms, 190ms);
        ASSERT_GE(first.size(), 12U);
        EXPECT_EQ(AV_RB16(first.data() + 8), rate / 10); // STREAMINFO minimum block size
        EXPECT_EQ(AV_RB16(first.data() + 10), rate / 10); // maximum block size
        writeFlac(whole);
        const auto reference = readSoundtrack(output.path, pcm);
        ASSERT_EQ(reference.size(), rate * 190 / 1000 * 2 * sizeof(std::int16_t));
        writeFlac(first);
        const auto left = readSoundtrack(output.path, pcm);
        ASSERT_EQ(left.size(), (rate * 137 + 500) / 1000 * 2 * sizeof(std::int16_t));
        writeFlac(second);
        EXPECT_EQ(left + readSoundtrack(output.path, pcm), reference);
    }
}

TEST(FfmpegSoundtrackTest, SeeksInThePreparedAudioAndKeepsReadersIndependent)
{
    auto item = std::make_shared<CdsItem>(CdsEntryType::File);
    item->setLocation(fs::absolute("fixtures/bpm-accuracy.mp4"), CdsEntryType::File);
    item->setMimeType(MIME_TYPE_SOUNDTRACK);
    auto profile = makeSoundtrackProfile();
    SoundtrackCache cache;
    auto prepare = [&] { return cache.prepare(item, profile, fs::temp_directory_path()); };
    std::string lastTag;
    for (bool wav : { true, false }) {
        profile->encoder.setFormat(wav ? "wav" : "flac");
        profile->encoder.setACodec(wav ? "pcm_s24le" : "flac");
        ASSERT_TRUE(profile->isSeekableSoundtrack(item->getMimeType()));
        EXPECT_FALSE(profile->isSeekableSoundtrack("video/mp4"));
        auto reader = prepare();
        Headers headers;
        reader->addHeaders(headers, true);
        auto tag = headers.getHeader("ETag");
        ASSERT_FALSE(tag.empty());
        EXPECT_NE(tag, lastTag);
        lastTag = tag;
#ifdef HAVE_RESOURCE_DIGEST
        EXPECT_TRUE(headers.hasHeader("Repr-Digest"));
#endif
        auto other = prepare();
        Headers repeated;
        other->addHeaders(repeated, false);
        EXPECT_EQ(repeated.getHeader("ETag"), tag);
        auto bytes = readAll(std::move(other));
        EXPECT_EQ(bytes.substr(0, 4), wav ? "RIFF" : "fLaC");
        ASSERT_EQ(reader->getSize(), static_cast<off_t>(bytes.size()));
        ASSERT_GT(bytes.size(), 256U);
        if (!wav)
            cache.clear(); // A reader may still need the old file after eviction.
        reader->open(UPNP_READ);
        std::array<std::byte, 128> buffer {};
        for (off_t pos : { reader->getSize() - 128, off_t(11), reader->getSize() / 2, off_t(0) }) {
            reader->seek(pos, SEEK_SET);
            ASSERT_EQ(reader->read(buffer.data(), buffer.size()), 128);
            EXPECT_EQ(std::string(reinterpret_cast<const char*>(buffer.data()), buffer.size()), bytes.substr(pos, buffer.size()));
        }
        reader->close();
    }
}

TEST(FfmpegSubtitleTest, ImportsAndServesEmbeddedSubtitles)
{
    auto config = std::make_shared<FfmpegSubtitleConfig>();
    auto database = std::make_shared<FfmpegSubtitleDatabase>(config);
    auto context = std::make_shared<Context>(nullptr, config, nullptr, std::make_shared<Mime>(config), database, nullptr, std::make_shared<ConverterManager>(config));

    // Video starting at 1s with embedded SubRip and ASS tracks, see fixtures/embedded-subtitles.txt
    auto item = std::make_shared<CdsItem>(CdsEntryType::File);
    item->setID(7);
    item->setLocation(fs::absolute("fixtures/embedded-subtitles.mkv"), CdsEntryType::File);
    item->setMimeType("video/x-matroska");
    item->setClass("object.item.videoItem");
    item->addResource(std::make_shared<CdsResource>(ContentHandler::DEFAULT, ResourcePurpose::Content));

    auto handler = std::make_shared<FfmpegHandler>(context);
    std::vector<int> newIds;
    ASSERT_TRUE(handler->fillMetadata(item, newIds));

    std::vector<std::shared_ptr<CdsResource>> subtitles;
    for (auto&& resource : item->getResources()) {
        if (resource->getPurpose() == ResourcePurpose::Subtitle)
            subtitles.push_back(resource);
    }

#if (LIBAVFORMAT_VERSION_INT < AV_VERSION_INT(60, 0, 0))
    // Embedded subtitles are disabled for FFmpeg before 6.0
    EXPECT_TRUE(subtitles.empty());
#else
    // Import lists the embedded SubRip track only, as SRT without size, and skips the ASS track
    ASSERT_EQ(subtitles.size(), 1u);
    auto subtitle = subtitles.front();
    EXPECT_EQ(subtitle->getHandlerType(), ContentHandler::FFMPEG);
    EXPECT_EQ(subtitle->getAttribute(ResourceAttribute::LANGUAGE), "eng");
    EXPECT_EQ(subtitle->getAttribute(ResourceAttribute::TYPE), "srt");
    EXPECT_NE(subtitle->getAttribute(ResourceAttribute::PROTOCOLINFO).find(MIME_TYPE_SRT_SUBTITLE), std::string::npos);
    EXPECT_TRUE(subtitle->getAttribute(ResourceAttribute::SIZE).empty());

    // Served as SRT relative to the video start: the cue ending before it is dropped,
    // the cue crossing it is clipped, the last cue moves 1s earlier
    const std::string expected = "1\n00:00:00,000 --> 00:00:00,500\nCrossing start\n\n"
                                 "2\n00:00:01,000 --> 00:00:01,500\nAfter start\n\n";
    auto io = handler->serveContent(item, subtitle);
    ASSERT_NE(io, nullptr);
    EXPECT_EQ(readAll(std::move(io)), expected);

    // A repeated request returns the same SRT
    io = handler->serveContent(item, subtitle);
    ASSERT_NE(io, nullptr);
    EXPECT_EQ(readAll(std::move(io)), expected);

    // A size stored by older releases is ignored, the reported length is the served SRT
    subtitle->addAttribute(ResourceAttribute::SIZE, "4711");
    database->object = item;
    auto content = std::make_shared<ContentManager>(context, nullptr, nullptr);
    auto xml = std::make_shared<UpnpXMLBuilder>(context, "");
    FileRequestHandler requestHandler(content, xml, nullptr, std::make_shared<MetadataService>(context, content));

#if defined(USING_NPUPNP)
    auto info = std::make_unique<UpnpFileInfo>();
#else
    std::unique_ptr<UpnpFileInfo, decltype(&UpnpFileInfo_delete)> info(UpnpFileInfo_new(), UpnpFileInfo_delete);
#endif
    auto url = fmt::format("/media/object_id/{}/res_id/{}", item->getID(), subtitle->getResId());
    ASSERT_NO_THROW(requestHandler.getInfo(url.c_str(), info.get()));
#if defined(USING_NPUPNP)
    EXPECT_EQ(info->file_length, static_cast<off_t>(expected.size()));
#else
    EXPECT_EQ(UpnpFileInfo_get_FileLength(info.get()), static_cast<off_t>(expected.size()));
#endif
#endif
}

#endif // HAVE_FFMPEG
