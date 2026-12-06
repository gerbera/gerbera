/*GRB*
    Gerbera - https://gerbera.io/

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
*/

#include "../mock/config_mock.h"
#include "../mock/database_mock.h"
#include "cds/cds_container.h"
#include "cds/cds_item.h"
#include "cds/cds_resource.h"
#include "common.h"
#include "config/config_definition.h"
#include "config/config_option_enum.h"
#include "config/config_setup.h"
#include "config/result/autoscan.h"
#include "config/result/transcoding.h"
#include "content/content_manager.h"
#include "content/layout/layout.h"
#include "content/update_manager.h"
#include "context.h"
#include "exceptions.h"
#include "iohandler/io_handler.h"
#include "metadata/metadata_enums.h"
#include "request_handler/file_request_handler.h"
#include "upnp/clients.h"
#include "upnp/compat.h"
#include "upnp/xml_builder.h"
#include "util/grb_fs.h"
#include "util/tools.h"
#include "web/session_manager.h"

#ifdef ONLINE_SERVICES
#include "content/onlineservice/online_service.h"
#endif

#ifdef HAVE_INOTIFY
#include "content/inotify/autoscan_inotify.h"
#include "content/inotify/directory_watch.h"
#include "content/inotify/inotify_handler.h"
#ifdef HAVE_JS
#include "content/inotify/scripting_inotify.h"
#endif
#include <sys/inotify.h>
#endif

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <memory>
#include <pugixml.hpp>
#include <string>
#include <system_error>
#include <tuple>
#include <vector>

class PlaylistUpdateConfig : public ConfigMock {
public:
    std::string getOption(ConfigVal) const override { return {}; }
    std::shared_ptr<ConfigOption> getConfigOption(ConfigVal option) const override
    {
#ifdef HAVE_JS
        if (option == ConfigVal::IMPORT_SCRIPTING_SCAN_MODE)
            return std::make_shared<EnumOption<AutoscanScanMode>>(AutoscanScanMode::Manual, "manual");
#endif
        return ConfigMock::getConfigOption(option);
    }
};

class PlaylistUpdateDatabase : public DatabaseMock {
public:
    using DatabaseMock::DatabaseMock;
    std::map<int, std::shared_ptr<CdsObject>> objects;
    std::vector<int> removed;
    std::shared_ptr<CdsObject> source;

    std::shared_ptr<CdsObject> loadObject(int id, const std::string&) override
    {
        auto object = objects.find(id);
        if (object == objects.end())
            throw ObjectNotFoundException("Removed diagnostic object " + std::to_string(id));
        return object->second;
    }
    std::shared_ptr<CdsObject> findObjectByPath(const fs::path&, const std::string&, DbFileType) override { return source; }
    std::unique_ptr<ChangedContainers> removeObject(int id, const fs::path&, bool) override
    {
        removed.push_back(id);
        objects.erase(id);
        return {};
    }
};

class PlaylistUpdateContent : public ContentManager {
public:
    explicit PlaylistUpdateContent(const std::shared_ptr<Context>& context)
        : ContentManager(context, nullptr, nullptr)
    {
    }
    std::vector<int> removed;
    std::vector<int> played;
    std::string playedGroup;
    void triggerPlayHook(const std::string& group, const std::shared_ptr<CdsObject>& object) override
    {
        played.push_back(object->getID());
        playedGroup = group;
    }
    std::vector<int> removeObject(const std::shared_ptr<AutoscanDirectory>&, const std::shared_ptr<CdsObject>& obj, const fs::path&, bool, bool, bool) override
    {
        removed.push_back(obj->getID());
        return {};
    }
};

class PlaylistUpdateLayout : public Layout {
public:
    using Layout::cleanUp;
    using Layout::Layout;

protected:
    std::vector<int> addAudio(const std::shared_ptr<CdsObject>&, const std::shared_ptr<CdsContainer>&, const fs::path&, const std::map<AutoscanMediaMode, std::string>&) override { return {}; }
    std::vector<int> addVideo(const std::shared_ptr<CdsObject>&, const std::shared_ptr<CdsContainer>&, const fs::path&, const std::map<AutoscanMediaMode, std::string>&) override { return {}; }
    std::vector<int> addImage(const std::shared_ptr<CdsObject>&, const std::shared_ptr<CdsContainer>&, const fs::path&, const std::map<AutoscanMediaMode, std::string>&) override { return {}; }
#ifdef ONLINE_SERVICES
    std::vector<int> addOnlineItem(const std::shared_ptr<CdsObject>&, OnlineServiceType, const fs::path&, const std::map<AutoscanMediaMode, std::string>&) override { return {}; }
#endif
};

class PlaylistUpdateTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        config = std::make_shared<PlaylistUpdateConfig>();
        database = std::make_shared<PlaylistUpdateDatabase>(config);
        auto context = std::make_shared<Context>(nullptr, config, nullptr, nullptr, database, nullptr, nullptr);
        content = std::make_shared<PlaylistUpdateContent>(context);
    }
    void TearDown() override
    {
        if (!resourceFile.empty()) {
            std::error_code error;
            fs::remove(resourceFile, error);
        }
    }

    std::shared_ptr<CdsItem> addAudioFile(const std::string& payload, const std::string& mime = "audio/x-wav")
    {
        resourceFile = fs::temp_directory_path() / ("grb-playlist-http-" + generateRandomId() + (mime == "audio/x-wav" ? ".wav" : ".flac"));
        GrbFile(resourceFile).writeBinaryFile(reinterpret_cast<const std::byte*>(payload.data()), payload.size());
        auto physical = std::make_shared<CdsItem>(CdsEntryType::File);
        physical->setID(42);
        physical->setClass(UPNP_CLASS_AUDIO_ITEM);
        physical->setTitle("Physical track");
        physical->setLocation(resourceFile, CdsEntryType::File);
        physical->setMimeType(mime);
        auto resource = std::make_shared<CdsResource>(ContentHandler::DEFAULT, ResourcePurpose::Content);
        resource->addAttribute(ResourceAttribute::PROTOCOLINFO, "http-get:*:" + mime + ":*");
        resource->addAttribute(ResourceAttribute::SIZE, std::to_string(payload.size()));
        physical->addResource(resource);
        database->objects[42] = physical;
        return physical;
    }

    static std::string flacStreamInfo(bool last = false)
    {
        std::string data("fLaC\x00\x00\x00\x22", 8);
        if (last)
            data[4] = '\x80';
        data.append(34, '\0');
        return data;
    }

    std::unique_ptr<IOHandler> openAudio()
    {
        FileRequestHandler handler(content, nullptr, nullptr, nullptr);
        auto stream = handler.open("/media/object_id/42/res_id/0/group/diagnostic", nullptr, UPNP_READ);
        stream->open(UPNP_READ);
        return stream;
    }

    fs::path resourceFile;
    std::shared_ptr<PlaylistUpdateConfig> config;
    std::shared_ptr<PlaylistUpdateDatabase> database;
    std::shared_ptr<PlaylistUpdateContent> content;
};

TEST_F(PlaylistUpdateTest, LayoutCleanupPreservesPlaylistPositionsAndRemovesStaleAlbumEntries)
{
    database->objects[10] = std::make_shared<CdsContainer>(CdsEntryType::VirtualContainer);
    database->objects[20] = std::make_shared<CdsContainer>(CdsEntryType::VirtualContainer);
    database->objects[20]->setClass(UPNP_CLASS_PLAYLIST_CONTAINER);
    for (int id : { 100, 101, 102, 103 }) {
        auto item = std::make_shared<CdsItem>(CdsEntryType::VirtualItem);
        item->setID(id);
        item->setRefID(1);
        item->setParentID(id == 101 || id == 102 ? 20 : 10);
        item->setTrackNumber(id == 101 ? 1 : 3);
        database->objects[id] = item;
    }
    PlaylistUpdateLayout layout(content);
    layout.cleanUp({ 100, 101, 102, 103 }, { 103 });
    EXPECT_EQ(database->removed, (std::vector<int> { 100 }));
    EXPECT_EQ(std::static_pointer_cast<CdsItem>(database->objects.at(101))->getTrackNumber(), 1);
    EXPECT_EQ(std::static_pointer_cast<CdsItem>(database->objects.at(102))->getTrackNumber(), 3);
}

enum class PlaybackNotifications { Enabled,
    Suppressed };

class PlaybackMetadataConfig : public PlaylistUpdateConfig {
public:
    explicit PlaybackMetadataConfig(PlaybackNotifications notifications)
        : notifications(notifications)
    {
    }

    bool getBoolOption(ConfigVal option) const override
    {
        if (option == ConfigVal::SERVER_EXTOPTS_MARK_PLAYED_ITEMS_ENABLED)
            return true;
        if (option == ConfigVal::SERVER_EXTOPTS_MARK_PLAYED_ITEMS_SUPPRESS_CDS_UPDATES)
            return notifications == PlaybackNotifications::Suppressed;
        return PlaylistUpdateConfig::getBoolOption(option);
    }

private:
    PlaybackNotifications notifications;
};

class PlaybackMetadataSessions : public Web::SessionManager {
public:
    using Web::SessionManager::SessionManager;

    std::shared_ptr<Web::Session> addLoggedInSession()
    {
        // UI delivery is synchronous; this test needs no session-expiry timer.
        auto session = std::make_shared<Web::Session>(std::chrono::seconds(60));
        session->logIn();
        sessions.push_back(session);
        return session;
    }
};

class PlaybackMetadataDatabase : public PlaylistUpdateDatabase {
public:
    using PlaylistUpdateDatabase::PlaylistUpdateDatabase;
    int mediaUpdates {};
    std::shared_ptr<ClientStatusDetail> played;

    void updateObject(const std::shared_ptr<CdsObject>& object, int* changedContainer) override
    {
        ++mediaUpdates;
        auto saved = CdsObject::createObject(object->getEntryType());
        object->copyTo(saved);
        objects[object->getID()] = saved;
        *changedContainer = object->getParentID();
    }

    void savePlayStatus(const std::shared_ptr<ClientStatusDetail>& detail) override
    {
        played = detail->clone();
    }
};

class PlaybackMetadataContent : public PlaylistUpdateContent {
public:
    explicit PlaybackMetadataContent(const std::shared_ptr<Context>& context)
        : PlaylistUpdateContent(context)
    {
        update_manager->run();
    }

    ~PlaybackMetadataContent() override { update_manager->shutdown(); }

    void triggerPlayHook(const std::string& group, const std::shared_ptr<CdsObject>& object) override
    {
        // Bypass the SourceHint recorder to exercise the production playback path.
        ContentManager::triggerPlayHook(group, object);
    }
};

class PlaybackMetadataTest : public ::testing::TestWithParam<PlaybackNotifications> { };

TEST_P(PlaybackMetadataTest, PlaybackDoesNotOverwriteNewerPlaylistMetadata)
{
    auto config = std::make_shared<PlaybackMetadataConfig>(GetParam());
    auto database = std::make_shared<PlaybackMetadataDatabase>(config);
    auto sessions = std::make_shared<PlaybackMetadataSessions>(config, nullptr);
    auto session = sessions->addLoggedInSession();
    auto context = std::make_shared<Context>(nullptr, config, nullptr, nullptr, database, sessions, nullptr);
    PlaybackMetadataContent content(context);

    auto requested = std::make_shared<CdsItem>(CdsEntryType::VirtualItem);
    requested->setID(42);
    requested->setRefID(41);
    requested->setParentID(20);
    requested->setTitle("Before playlist refresh");
    requested->setClass(UPNP_CLASS_MUSIC_TRACK);
    requested->setMimeType("audio/x-wav");
    requested->setLocation(__FILE__, CdsEntryType::VirtualItem);
    requested->setPlayStatus(std::make_shared<ClientStatusDetail>("default", 42, 7, 1, 1234, 5678));

    // The request already holds its snapshot when a playlist refresh finishes.
    auto refreshed = std::make_shared<CdsItem>(CdsEntryType::VirtualItem);
    requested->copyTo(refreshed);
    refreshed->setTitle("After playlist refresh");
    refreshed->addMetaData(MetadataFields::M_DESCRIPTION, "Entry description");
    refreshed->addMetaData(MetadataFields::M_CONTENT_CLASS, UPNP_CLASS_PLAYLIST_ITEM);
    database->objects[42] = refreshed;

    content.triggerPlayHook("default", requested);
    content.triggerPlayHook("default", requested);

    EXPECT_EQ(database->mediaUpdates, 0);
    EXPECT_EQ(database->objects.at(42)->getTitle(), refreshed->getTitle());
    EXPECT_EQ(database->objects.at(42)->getMetaData(), refreshed->getMetaData());
    ASSERT_NE(database->played, nullptr);
    EXPECT_EQ(database->played->getPlayCount(), 9);
    EXPECT_EQ(database->played->getLastPlayedPosition().count(), 1234);
    EXPECT_EQ(database->played->getBookMarkPosition().count(), 5678);
    EXPECT_EQ(session->hasUIUpdateIDs(), GetParam() == PlaybackNotifications::Enabled);
    EXPECT_EQ(session->getUIUpdateIDs(), GetParam() == PlaybackNotifications::Enabled ? "20" : "");
    EXPECT_FALSE(session->hasUIUpdateIDs());
}

INSTANTIATE_TEST_SUITE_P(NotificationModes, PlaybackMetadataTest,
    ::testing::Values(PlaybackNotifications::Enabled, PlaybackNotifications::Suppressed),
    [](const ::testing::TestParamInfo<PlaybackNotifications>& info) {
        return info.param == PlaybackNotifications::Enabled ? "NotificationsEnabled" : "NotificationsSuppressed";
    });

#ifdef HAVE_INOTIFY
TEST_F(PlaylistUpdateTest, WritableCloseKeepsMediaAndPlaylistIdentityButDeletionAndGenericReplacementStillRemove)
{
    auto source = std::make_shared<CdsItem>(CdsEntryType::File);
    source->setID(42);
    database->source = source;
    auto watch = std::make_shared<DirectoryWatch>("/fixture/file", 1, 0);
    auto notify = [&](ImportMode mode, const auto& cls, std::uint32_t mask) {
        source->setClass(cls);
        inotify_event event {};
        event.wd = 1;
        event.mask = mask;
        InotifyHandler handler(nullptr, &event, mask);
        handler.getPath(watch);
        bool isDir = false;
        handler.doExistingEntry(database, content, watch, mode, isDir);
    };
    for (auto mode : { ImportMode::MediaTomb, ImportMode::Gerbera }) {
        for (const auto& cls : { UPNP_CLASS_AUDIO_ITEM, UPNP_CLASS_VIDEO_ITEM, UPNP_CLASS_IMAGE_ITEM, UPNP_CLASS_PLAYLIST_ITEM }) {
            for (auto mask : { IN_CLOSE_WRITE, IN_MOVED_TO }) {
                SCOPED_TRACE(::testing::Message() << static_cast<int>(mode) << ": " << cls << ", event " << mask);
                notify(mode, cls, mask);
                EXPECT_TRUE(content->removed.empty());
            }
        }
    }
    for (const auto& [mode, cls, eventMask] : {
             std::tuple { ImportMode::MediaTomb, UPNP_CLASS_ITEM, IN_CLOSE_WRITE },
             std::tuple { ImportMode::MediaTomb, UPNP_CLASS_AUDIO_ITEM, IN_DELETE },
             std::tuple { ImportMode::MediaTomb, UPNP_CLASS_AUDIO_ITEM, IN_MOVED_FROM },
             std::tuple { ImportMode::MediaTomb, UPNP_CLASS_PLAYLIST_ITEM, IN_DELETE },
             std::tuple { ImportMode::MediaTomb, UPNP_CLASS_PLAYLIST_ITEM, IN_MOVED_FROM },
             std::tuple { ImportMode::Gerbera, UPNP_CLASS_PLAYLIST_ITEM, IN_DELETE },
             std::tuple { ImportMode::Gerbera, UPNP_CLASS_PLAYLIST_ITEM, IN_MOVED_FROM },
         }) {
        SCOPED_TRACE(::testing::Message() << static_cast<int>(mode) << ": " << cls << ", event " << eventMask);
        notify(mode, cls, eventMask);
        ASSERT_EQ(content->removed, (std::vector<int> { 42 }));
        content->removed.clear();
    }
}
#endif

TEST_F(PlaylistUpdateTest, MediaReadsIgnoreProbesAndCountPlaybackOncePerRequest)
{
    addAudioFile(std::string(128 * 1024, 'P'));
    std::array<std::byte, 4096> bytes {};
    auto probe = openAudio();
    EXPECT_TRUE(content->played.empty());
    EXPECT_EQ(probe->read(bytes.data(), bytes.size()), 4096);
    probe->seek(-4096, SEEK_END);
    EXPECT_EQ(probe->read(bytes.data(), bytes.size()), 4096);
    EXPECT_EQ(probe->read(bytes.data(), bytes.size()), GRB_READ_END);
    probe->close();
    EXPECT_TRUE(content->played.empty());

    auto stream = openAudio();
    for (int i = 0; i < 15; ++i)
        ASSERT_EQ(stream->read(bytes.data(), bytes.size()), 4096);
    EXPECT_TRUE(content->played.empty());
    EXPECT_EQ(stream->read(bytes.data(), bytes.size()), 4096);
    EXPECT_EQ(content->played, (std::vector<int> { 42 }));
    EXPECT_EQ(content->playedGroup, "diagnostic");
    stream->seek(0, SEEK_SET);
    EXPECT_EQ(stream->read(bytes.data(), bytes.size()), 4096);
    stream->close();
    EXPECT_EQ(content->played, (std::vector<int> { 42 }));
}

TEST_F(PlaylistUpdateTest, FlacPlaybackExcludesPicturesAndPaddingEvenAcrossSeeks)
{
    auto data = flacStreamInfo();
    data.append("\x06\x02\x00\x00", 4); // 128 KiB PICTURE
    data.append("\xff\xf8", 2); // A sync-like sequence inside the picture.
    data.append(128 * 1024 - 2, 'P');
    data.append("\x81\x00\x00\x10", 4); // last block, PADDING
    data.append(16, '\0');
    const auto start = data.size();
    data.append("\xff\xf8", 2);
    data.append(80 * 1024, 'A');
    addAudioFile(data, "audio/flac");

    auto stream = openAudio();
    std::vector<std::byte> bytes(start);
    ASSERT_EQ(stream->read(bytes.data(), bytes.size()), start);
    EXPECT_EQ(bytes.front(), std::byte { 'f' });
    EXPECT_TRUE(content->played.empty());
    stream->seek(-1024, SEEK_CUR);
    ASSERT_EQ(stream->read(bytes.data(), 2048), 2048);
    stream->seek(0, SEEK_SET);
    ASSERT_EQ(stream->read(bytes.data(), 65536), 65536);
    stream->seek(start + 1024, SEEK_SET);
    ASSERT_EQ(stream->read(bytes.data(), 65536 - 1025), 65536 - 1025);
    EXPECT_TRUE(content->played.empty());
    ASSERT_EQ(stream->read(bytes.data(), 1), 1);
    EXPECT_EQ(content->played, (std::vector<int> { 42 }));
}

TEST_F(PlaylistUpdateTest, FlacPlaybackCountsShortAudioAfterMetadata)
{
    auto data = flacStreamInfo(true);
    data.append("\xff\xf9\x00\x00", 4);
    addAudioFile(data, "audio/x-flac");
    auto stream = openAudio();
    stream->seek(-4, SEEK_END);
    std::array<std::byte, 4> bytes {};
    ASSERT_EQ(stream->read(bytes.data(), 3), 3);
    EXPECT_TRUE(content->played.empty());
    ASSERT_EQ(stream->read(bytes.data(), 1), 1);
    EXPECT_EQ(content->played, (std::vector<int> { 42 }));
}

TEST_F(PlaylistUpdateTest, TruncatedFlacPictureDoesNotCountAsPlayback)
{
    auto data = flacStreamInfo();
    data.append("\x86\x02\x00\x00", 4);
    data.append(65536, 'P');
    addAudioFile(data, "audio/flac");
    auto stream = openAudio();
    std::vector<std::byte> bytes(data.size());
    ASSERT_EQ(stream->read(bytes.data(), bytes.size()), data.size());
    EXPECT_TRUE(content->played.empty());
}

TEST_F(PlaylistUpdateTest, SourceHintPreservesLivePlaylistIdentityAndSurvivesPositionRemoval)
{
    const std::string payload(1672, 'P');
    constexpr auto fixtureDate = "2022-04-01T00:00:00";
    auto physical = addAudioFile(payload);
    physical->addMetaData(MetadataFields::M_DATE, fixtureDate);
    auto position = std::make_shared<CdsItem>(CdsEntryType::VirtualItem);
    physical->copyTo(position);
    position->setID(64);
    position->setRefID(42);
    position->setVirtual(true);
    database->objects[64] = position;
    auto definition = std::make_shared<ConfigDefinition>();
    definition->init(definition);
    auto context = std::make_shared<Context>(definition, config, nullptr, nullptr, database, nullptr, nullptr);
    content = std::make_shared<PlaylistUpdateContent>(context);
    auto xml = std::make_shared<UpnpXMLBuilder>(context, "");
    EXPECT_CALL(*config, getTranscodingProfileListOption(::testing::_))
        .WillRepeatedly(::testing::Return(std::make_shared<TranscodingProfileList>()));
    pugi::xml_document didl;
    auto didlRoot = didl.append_child("DIDL-Lite");
    xml->renderObject(position, { "*" }, std::string::npos, didlRoot);
    const auto didlResource = didlRoot.child("item").child("res");
    ASSERT_TRUE(didlResource);
    EXPECT_STREQ(didlRoot.child("item").child("dc:date").text().as_string(), fixtureDate);
    const std::string positionUrl = didlResource.text().as_string();
    ASSERT_FALSE(positionUrl.empty());
    EXPECT_STRNE(didlResource.attribute("protocolInfo").as_string(), "http-get:*:audio/x-wav:*");
    EXPECT_EQ(physical->getResource(ResourcePurpose::Content)->getAttribute(ResourceAttribute::PROTOCOLINFO), "http-get:*:audio/x-wav:*");
    EXPECT_NE(positionUrl.find("/object_id/64/"), std::string::npos);
    EXPECT_NE(positionUrl.find("/source_id/42/"), std::string::npos);
#if defined(USING_NPUPNP)
    auto info = std::make_unique<UpnpFileInfo>();
#else
    std::unique_ptr<UpnpFileInfo, decltype(&UpnpFileInfo_delete)> info(UpnpFileInfo_new(), UpnpFileInfo_delete);
#endif
    ASSERT_NE(info, nullptr);
    for (int playingId : { 64, 42 }) {
        FileRequestHandler infoHandler(content, xml, nullptr, nullptr);
        ASSERT_NO_THROW(infoHandler.getInfo(positionUrl.c_str(), info.get()));
#if defined(USING_NPUPNP)
        EXPECT_EQ(info->file_length, static_cast<off_t>(payload.size()));
#else
        EXPECT_EQ(UpnpFileInfo_get_FileLength(info.get()), static_cast<off_t>(payload.size()));
#endif
        if (playingId == 42)
            database->removeObject(64, "", false);
        FileRequestHandler openHandler(content, xml, nullptr, nullptr);
        std::unique_ptr<IOHandler> reader;
        ASSERT_NO_THROW(reader = openHandler.open(positionUrl.c_str(), nullptr, UPNP_READ));
        ASSERT_NE(reader, nullptr);
        reader->open(UPNP_READ);
        std::array<std::byte, 1672> bytes {};
        const auto count = reader->read(bytes.data(), bytes.size());
        const auto end = reader->read(bytes.data(), 1);
        reader->close();
        EXPECT_EQ(count, static_cast<grb_read_t>(payload.size()));
        EXPECT_EQ(end, GRB_READ_END);
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()), payload);
        ASSERT_FALSE(content->played.empty());
        EXPECT_EQ(content->played.back(), playingId);
        EXPECT_EQ(content->playedGroup, DEFAULT_CLIENT_GROUP);
    }
    FileRequestHandler handler(content, xml, nullptr, nullptr);
    EXPECT_NO_THROW(handler.getInfo(positionUrl.c_str(), info.get()));
    EXPECT_EQ(content->played, (std::vector<int> { 64, 42 }));
    for (const auto* suffix : { "", "/source_id/0", "/source_id/64", "/source_id/invalid",
             "/source_id/999999999999999999999", "/source_id/42/pr_name/test", "/source_id/42/zip/1", "/source_id/42/tr/1" }) {
        const std::string rejected = std::string("/media/object_id/64/res_id/0") + suffix + "/group/diagnostic";
        EXPECT_THROW(handler.open(rejected.c_str(), nullptr, UPNP_READ), ObjectNotFoundException);
    }
    for (const auto* resId : { "1", "none", "invalid", "999999999999999999999" }) {
        const auto rejected = std::string("/media/object_id/64/res_id/") + resId + "/source_id/42/group/diagnostic";
        EXPECT_THROW(handler.open(rejected.c_str(), nullptr, UPNP_READ), ObjectNotFoundException);
    }
    for (auto attribute : { ResourceAttribute::OFFSET, ResourceAttribute::RESOURCE_FILE }) {
        auto customized = std::make_shared<CdsItem>(CdsEntryType::VirtualItem);
        position->copyTo(customized);
        customized->getResource(ResourcePurpose::Content)->addAttribute(attribute, "1");
        const auto url = xml->getFirstResourcePath(customized);
        EXPECT_EQ(url.find("/source_id/"), std::string::npos);
    }
    auto customized = std::make_shared<CdsItem>(CdsEntryType::VirtualItem);
    position->copyTo(customized);
    customized->getResource(ResourcePurpose::Content)->addParameter("custom", "value");
    EXPECT_EQ(xml->getFirstResourcePath(customized).find("/source_id/"), std::string::npos);
    customized = std::make_shared<CdsItem>(CdsEntryType::VirtualItem);
    position->copyTo(customized);
    customized->getResource(ResourcePurpose::Content)->addOption("custom", "value");
    EXPECT_EQ(xml->getFirstResourcePath(customized).find("/source_id/"), std::string::npos);
    customized = std::make_shared<CdsItem>(CdsEntryType::VirtualItem);
    position->copyTo(customized);
    customized->getResource(ResourcePurpose::Content)->addAttribute(ResourceAttribute::PROTOCOLINFO, "http-get:*:audio/other:*");
    EXPECT_EQ(xml->getFirstResourcePath(customized).find("/source_id/"), std::string::npos);
    customized = std::make_shared<CdsItem>(CdsEntryType::VirtualItem);
    position->copyTo(customized);
    customized->getResource(ResourcePurpose::Content)->addAttribute(ResourceAttribute::SIZE, std::to_string(payload.size() + 1));
    EXPECT_EQ(xml->getFirstResourcePath(customized).find("/source_id/"), std::string::npos);
    customized = std::make_shared<CdsItem>(CdsEntryType::VirtualItem);
    position->copyTo(customized);
    customized->setMimeType("audio/other");
    EXPECT_EQ(xml->getFirstResourcePath(customized).find("/source_id/"), std::string::npos);
    customized->setMimeType(physical->getMimeType());
    customized->setLocation(resourceFile.string() + ".other", CdsEntryType::VirtualItem);
    EXPECT_EQ(xml->getFirstResourcePath(customized).find("/source_id/"), std::string::npos);
    for (auto purpose : { ResourcePurpose::Transcode, ResourcePurpose::Thumbnail }) {
        auto other = std::make_shared<CdsResource>(ContentHandler::DEFAULT, purpose);
        EXPECT_EQ(xml->renderResourceURL(*position, *other, {}, "diagnostic").find("/source_id/"), std::string::npos);
    }
    physical->getResource(ResourcePurpose::Content)->addAttribute(ResourceAttribute::OFFSET, "1");
    EXPECT_THROW(handler.open(positionUrl.c_str(), nullptr, UPNP_READ), ObjectNotFoundException);
    physical->setResources(position->getResources());
    physical->setLocation(resourceFile, CdsEntryType::ExtraFile);
    EXPECT_THROW(handler.open(positionUrl.c_str(), nullptr, UPNP_READ), ObjectNotFoundException);
}
