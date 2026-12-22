/*GRB*
    Gerbera - https://gerbera.io/

    Copyright (C) 2026 Gerbera Contributors

    Gerbera is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License version 2
    as published by the Free Software Foundation.

    Gerbera is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Gerbera. If not, see <http://www.gnu.org/licenses/>.
*/

#include "playlist_import_test.h"

#ifdef HAVE_INOTIFY
#include "config/config_definition.h"
#include "content/import_service.h"
#include "content/inotify/mt_inotify.h"
#include <sys/inotify.h>
#endif

#include "metadata/metadata_enums.h"
#include "util/tools.h"

#include <climits>
#include <cstdio>
#include <gtest/gtest.h>
#include <memory>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>
#include <sstream>
#include <unistd.h>
#include <utility>

#if defined(HAVE_INOTIFY) && defined(__linux__)

class InotifyImportTest : public PlaylistImportTest,
                          public ::testing::WithParamInterface<std::string> {
protected:
    std::ostringstream errors;
    std::shared_ptr<spdlog::logger> previousLogger;

    void TearDown() override
    {
        PlaylistImportTest::TearDown();
        if (previousLogger)
            spdlog::set_default_logger(std::move(previousLogger));
    }

    bool waitForMedia(const fs::path& path, const std::string& title)
    {
        return waitFor([&] {
            auto item = database->findObjectByPath(path, "", DbFileType::File);
            return item && item->getMetaData(MetadataFields::M_TITLE) == title;
        },
            "Media metadata at " + path.string());
    }

    bool drainEvents()
    {
        // This close follows earlier kernel events on the same instance.
        auto sentinel = source / ("sentinel-" + generateRandomId() + ".wav");
        writeWave(sentinel, "Event barrier");
        return waitForMedia(sentinel, "Event barrier")
            && waitFor([&] { return importsIdle(); }, "Queued reconciliation completion");
    }

    void replaceDirectoryWithTrack(const fs::path& track, const std::string& title)
    {
        auto replacement = root / "Replacement";
        auto replacementTrack = replacement / track.filename();
        writeWave(replacementTrack, title);
        fs::last_write_time(replacementTrack, fs::last_write_time(track));
        fs::remove_all(track.parent_path());
        fs::rename(replacement, track.parent_path());
    }
};

TEST_F(PlaylistImportTest, InotifyBatchesBelongToTheirInstance)
{
    fs::create_directory(source / "a");
    fs::create_directory(source / "b");
    Inotify first;
    Inotify second;
    ASSERT_GE(first.addWatch(source / "a", IN_CREATE), 0);
    ASSERT_GE(second.addWatch(source / "b", IN_CREATE), 0);
    writeBytes(source / "a/first", "one");
    const std::string longestName(NAME_MAX, 'x');
    writeBytes(source / "a" / longestName, "two");
    writeBytes(source / "b/own", "three");
    first.stop();
    auto event = first.nextEvent();
    ASSERT_NE(event, nullptr);
    ASSERT_STREQ(event->name, "first");
    second.stop();
    event = second.nextEvent();
    ASSERT_NE(event, nullptr);
    ASSERT_STREQ(event->name, "own");
    first.stop();
    event = first.nextEvent();
    ASSERT_NE(event, nullptr);
    EXPECT_STREQ(event->name, longestName.c_str());
}

TEST_F(PlaylistImportTest, NewInotifyInstanceDoesNotInheritDiscardedBatch)
{
    fs::create_directory(source / "old");
    fs::create_directory(source / "new");
    {
        Inotify old;
        ASSERT_GE(old.addWatch(source / "old", IN_CREATE), 0);
        writeBytes(source / "old/first", "one");
        writeBytes(source / "old/discarded", "two");
        old.stop();
        auto event = old.nextEvent();
        ASSERT_NE(event, nullptr);
        ASSERT_STREQ(event->name, "first");
    }
    Inotify current;
    ASSERT_GE(current.addWatch(source / "new", IN_CREATE), 0);
    writeBytes(source / "new/current", "three");
    current.stop();
    auto event = current.nextEvent();
    ASSERT_NE(event, nullptr);
    EXPECT_STREQ(event->name, "current");
}

TEST_F(PlaylistImportTest, KernelWatchIdsDistinguishReplacementFilesDirectoriesAndHardlinks)
{
    for (bool directory : { false, true }) {
        auto path = source / (directory ? "directory" : "file");
        if (directory)
            fs::create_directory(path);
        else
            writeBytes(path, "old");
        GrbFile oldHandle(path);
        ASSERT_NE(oldHandle.open("rb"), nullptr);
        Inotify notifications;
        if (!directory) {
            EXPECT_LT(notifications.addWatch(path, IN_DELETE_SELF | IN_ONLYDIR), 0);
            ASSERT_TRUE(waitForWatches({ path }, std::chrono::seconds(40), false));
        }
        auto oldWd = notifications.addWatch(path, IN_DELETE_SELF);
        ASSERT_GE(oldWd, 0);
        EXPECT_EQ(notifications.addWatch(path, IN_DELETE_SELF | IN_MASK_ADD), oldWd);
        if (!directory) {
            auto linked = source / "linked";
            fs::create_hard_link(path, linked);
            EXPECT_EQ(notifications.addWatch(linked, IN_DELETE_SELF | IN_MASK_ADD), oldWd);
            fs::remove(linked);
        }
        auto renamed = path;
        renamed += "-renamed";
        fs::rename(path, renamed);
        EXPECT_EQ(notifications.addWatch(renamed, IN_DELETE_SELF | IN_MASK_ADD), oldWd);
        fs::rename(renamed, path);
        fs::remove(path);
        if (directory)
            fs::create_directory(path);
        else
            writeBytes(path, "new");
        auto newWd = notifications.addWatch(path, IN_DELETE_SELF | IN_MASK_ADD);
        ASSERT_GE(newWd, 0);
        EXPECT_NE(oldWd, newWd);
        EXPECT_EQ(notifications.addWatch(path, IN_DELETE_SELF | IN_MASK_ADD), newWd);
        notifications.stop();
        EXPECT_EQ(notifications.nextEvent(), nullptr);
        ASSERT_TRUE(oldHandle.close());
        notifications.stop();
        auto event = notifications.nextEvent();
        ASSERT_NE(event, nullptr);
        EXPECT_EQ(event->wd, oldWd);
        EXPECT_EQ(event->mask & IN_DELETE_SELF, IN_DELETE_SELF);
        EXPECT_EQ(notifications.addWatch(path, IN_DELETE_SELF | IN_MASK_ADD), newWd);
    }
}

TEST_P(InotifyImportTest, AutoscanWatchesGrowWithDirectoriesAndNotFiles)
{
    auto album = source / "Album";
    auto disc = album / "Disc";
    auto track = disc / "track.wav";
    writeWave(track, "Initial recording");
    std::vector<fs::path> files { track };
    for (int index = 0; index < 32; ++index) {
        auto path = disc / ("unsupported-" + std::to_string(index) + ".unrecognized");
        writeBytes(path, "Unsupported file");
        files.push_back(path);
    }
    start(GetParam(), "UTF-8", AutoscanScanMode::INotify);
    ASSERT_TRUE(waitForWatches({ source, album, disc }));
    ASSERT_TRUE(waitForMedia(track, "Initial recording"));
    ASSERT_TRUE(drainEvents());
    ASSERT_TRUE(waitForWatches(files, std::chrono::seconds(40), false));
    const auto initialWatchCount = kernelWatches().size();

    // Include arrivals after startup, not just the initial recursive enumeration.
    for (int index = 32; index < 64; ++index) {
        auto path = disc / ("unsupported-" + std::to_string(index) + ".unrecognized");
        writeBytes(path, "Unsupported file");
        files.push_back(path);
    }
    ASSERT_TRUE(drainEvents());
    ASSERT_TRUE(waitForWatches(files, std::chrono::seconds(40), false));
    EXPECT_EQ(kernelWatches().size(), initialWatchCount);
    auto added = album / "Added";
    fs::create_directory(added);
    ASSERT_TRUE(waitForWatches({ source, album, disc, added }));
    ASSERT_TRUE(drainEvents());
    EXPECT_EQ(kernelWatches().size(), initialWatchCount + 1);
    for (int index = 0; index < 32; ++index) {
        auto title = "Updated recording " + std::to_string(index);
        writeWave(track, title, 801 + index);
        ASSERT_TRUE(waitForMedia(track, title));
    }
    ASSERT_TRUE(drainEvents());
    ASSERT_TRUE(waitForWatches(files, std::chrono::seconds(40), false));
    EXPECT_EQ(kernelWatches().size(), initialWatchCount + 1);

    auto outside = root / "outside.wav";
    // The inode stays alive outside the root, so kernel deletion cannot hide a leak.
    fs::rename(track, outside);
    ASSERT_TRUE(drainEvents());
    EXPECT_EQ(database->findObjectByPath(track, "", DbFileType::File), nullptr);
    ASSERT_TRUE(waitForWatches({ outside }, std::chrono::seconds(40), false));
    EXPECT_EQ(kernelWatches().size(), initialWatchCount + 1);
    writeWave(track, "After move");
    ASSERT_TRUE(waitForMedia(track, "After move"));
    writeWave(outside, "Outside change");
    ASSERT_TRUE(drainEvents());
    ASSERT_TRUE(waitForMedia(track, "After move"));
    ASSERT_TRUE(waitForWatches({ track, outside }, std::chrono::seconds(40), false));
    EXPECT_EQ(kernelWatches().size(), initialWatchCount + 1);
    auto later = added / "later.wav";
    writeWave(later, "Still monitoring new directories");
    ASSERT_TRUE(waitForMedia(later, "Still monitoring new directories"));
}

TEST_P(InotifyImportTest, DelayedOldDirectoryDeletionPreservesReplacementContents)
{
    auto album = source / "Album";
    auto disc = album / "Disc";
    auto track = disc / "track.wav";
    writeWave(track, "Old recording");
    start(GetParam(), "UTF-8", AutoscanScanMode::INotify);
    ASSERT_TRUE(waitForWatches({ source, album, disc }));
    ASSERT_TRUE(waitForMedia(track, "Old recording"));
    ASSERT_TRUE(waitFor([&] { return importsIdle(); }, "Initial import completion"));
    GrbFile oldDirectory(disc);
    GrbFile oldFile(track);
    ASSERT_NE(oldDirectory.open("rb"), nullptr);
    ASSERT_NE(oldFile.open("r+b"), nullptr);
    fs::remove_all(album);
    writeWave(track, "Replacement recording");
    ASSERT_TRUE(waitForWatches({ album, disc }));
    ASSERT_TRUE(waitForMedia(track, "Replacement recording"));
    ASSERT_TRUE(oldFile.close());
    ASSERT_TRUE(oldDirectory.close());
    ASSERT_TRUE(drainEvents());
    auto replacement = database->findObjectByPath(track, "", DbFileType::File);
    ASSERT_NE(replacement, nullptr);
    EXPECT_EQ(replacement->getMetaData(MetadataFields::M_TITLE), "Replacement recording");
    EXPECT_EQ(readBytes(track), waveBytes("Replacement recording"));
    auto renamed = source / "Renamed";
    fs::rename(album, renamed);
    ASSERT_TRUE(waitForMedia(renamed / "Disc/track.wav", "Replacement recording"));
    ASSERT_TRUE(drainEvents());
    EXPECT_EQ(database->findObjectByPath(track, "", DbFileType::File), nullptr);
    fs::remove_all(renamed);
    ASSERT_TRUE(drainEvents());
    EXPECT_EQ(database->findObjectByPath(track, "", DbFileType::File), nullptr);
    EXPECT_EQ(database->findObjectByPath(album, "", DbFileType::Directory), nullptr);
    EXPECT_EQ(database->findObjectByPath(renamed / "Disc/track.wav", "", DbFileType::File), nullptr);
    EXPECT_EQ(database->findObjectByPath(renamed, "", DbFileType::Directory), nullptr);
}

TEST_P(InotifyImportTest, RecreatedAutoscanRootRebuildsItsWatches)
{
    auto track = source / "track.wav";
    auto removedTrack = source / "removed.wav";
    writeWave(track, "Old root");
    writeWave(removedTrack, "Removed with old root");
    start(GetParam(), "UTF-8", AutoscanScanMode::INotify);
    ASSERT_TRUE(waitForWatches({ source }));
    ASSERT_TRUE(waitForMedia(track, "Old root"));
    ASSERT_TRUE(waitForMedia(removedTrack, "Removed with old root"));
    GrbFile oldRoot(source);
    GrbFile oldTrack(track);
    ASSERT_NE(oldRoot.open("rb"), nullptr);
    ASSERT_NE(oldTrack.open("rb"), nullptr);
    replaceDirectoryWithTrack(track, "Recreated root");
    ASSERT_TRUE(oldTrack.close());
    ASSERT_TRUE(oldRoot.close());
    ASSERT_TRUE(waitForMedia(track, "Recreated root"));
    ASSERT_TRUE(waitForWatches({ source }));
    ASSERT_TRUE(drainEvents());
    ASSERT_TRUE(waitForWatches({ track }, std::chrono::seconds(40), false));
    EXPECT_NE(database->findObjectByPath(track, "", DbFileType::File), nullptr);
    EXPECT_EQ(database->findObjectByPath(removedTrack, "", DbFileType::File), nullptr);
}

TEST_P(InotifyImportTest, DelayedOldFileDeletionPreservesReplacementRenameAndHardlink)
{
    auto track = source / "track.wav";
    writeWave(track, "Old file");
    start(GetParam(), "UTF-8", AutoscanScanMode::INotify);
    ASSERT_TRUE(waitForWatches({ source }));
    ASSERT_TRUE(waitForMedia(track, "Old file"));
    ASSERT_TRUE(drainEvents());
    ASSERT_TRUE(waitForWatches({ track }, std::chrono::seconds(40), false));
    GrbFile old(track);
    ASSERT_NE(old.open("r+b"), nullptr);
    fs::remove(track);
    writeWave(track, "New file");
    ASSERT_TRUE(waitForWatches({ source }));
    ASSERT_TRUE(waitForMedia(track, "New file"));
    ASSERT_TRUE(old.close());
    ASSERT_TRUE(drainEvents());
    ASSERT_TRUE(waitForWatches({ track }, std::chrono::seconds(40), false));
    ASSERT_NE(database->findObjectByPath(track, "", DbFileType::File), nullptr);
    auto renamed = source / "renamed.wav";
    fs::rename(track, renamed);
    ASSERT_TRUE(waitForMedia(renamed, "New file"));
    ASSERT_TRUE(drainEvents());
    EXPECT_EQ(database->findObjectByPath(track, "", DbFileType::File), nullptr);
    auto linked = source / "linked.wav";
    fs::create_hard_link(renamed, linked);
    // Hard-link publication has no writer close: use music-import's completion signal.
    GrbFile linkHandle(linked);
    ASSERT_NE(linkHandle.open("r+b"), nullptr);
    ASSERT_TRUE(linkHandle.close());
    ASSERT_TRUE(waitForMedia(linked, "New file"));
    fs::remove(renamed);
    ASSERT_TRUE(drainEvents());
    EXPECT_EQ(database->findObjectByPath(renamed, "", DbFileType::File), nullptr);
    EXPECT_NE(database->findObjectByPath(linked, "", DbFileType::File), nullptr);
    fs::remove(linked);
    ASSERT_TRUE(drainEvents());
    EXPECT_EQ(database->findObjectByPath(linked, "", DbFileType::File), nullptr);
}

TEST_P(InotifyImportTest, DeletedQueuedFilesDoNotLeaveStaleImportsAndLaterEventsRecover)
{
    // Capture worker errors before starting any server threads.
    previousLogger = spdlog::default_logger();
    auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(errors);
    auto logger = std::make_shared<spdlog::logger>("queued-import", sink);
    logger->set_level(spdlog::level::err);
    spdlog::set_default_logger(std::move(logger));

    auto known = source / "known.wav";
    auto moved = source / "moved-out.wav";
    auto immediate = source / "immediate.wav";
    auto vanished = source / "vanished.wav";
    auto replacement = source / "replacement.wav";
    auto sentinel = source / "queued-sentinel.wav";
    writeWave(known, "Initial recording");
    const auto movedTitle = moved.stem().string();
    writeWave(moved, movedTitle);
    start(GetParam(), "UTF-8", AutoscanScanMode::INotify);
    ASSERT_TRUE(waitForWatches({ source }));
    ASSERT_TRUE(waitForMedia(known, "Initial recording"));
    ASSERT_TRUE(waitForMedia(moved, movedTitle));
    ASSERT_TRUE(drainEvents());
    auto adir = content->getAutoscanDirectory(source);
    ASSERT_NE(adir, nullptr);
    ASSERT_EQ(adir->getTaskCount(), 0);

    const fs::directory_entry enumerated(moved);
    ASSERT_TRUE(withDeferredImports([&] {
        writeWave(immediate, "Immediately deleted");
        if (!fs::remove(immediate))
            return false;
        writeWave(vanished, "Deleted after queueing");
        if (!waitFor([&] { return hasQueuedImport(vanished); }, "Queued transient file import"))
            return false;
        if (!fs::remove(vanished))
            return false;

        writeWave(replacement, "Old queued recording");
        if (!waitFor([&] { return hasQueuedImport(replacement); }, "Queued replacement file import"))
            return false;
        if (!fs::remove(replacement))
            return false;
        writeWave(replacement, "Replacement recording", 802);

        writeWave(known, "Queued update", 801);
        if (!waitFor([&] { return hasQueuedImport(known); }, "Queued existing file update"))
            return false;
        if (!fs::remove(known))
            return false;

        writeWave(moved, "Pending update", 803);
        if (!waitFor([&] { return hasQueuedImport(moved); }, "Queued update before move"))
            return false;
        fs::rename(moved, root / moved.filename());

        // Seeing this queued close proves preceding kernel events reached the
        // real handler while all their imports remain behind the worker barrier.
        writeWave(sentinel, "Deferred event barrier");
        return waitFor([&] { return hasQueuedImport(sentinel); }, "Deferred inotify event completion");
    }));
    ASSERT_TRUE(drainEvents());
    EXPECT_EQ(database->findObjectByPath(immediate, "", DbFileType::File), nullptr);
    EXPECT_EQ(database->findObjectByPath(vanished, "", DbFileType::File), nullptr);
    EXPECT_EQ(database->findObjectByPath(known, "", DbFileType::File), nullptr);
    EXPECT_EQ(database->findObjectByPath(moved, UNUSED_CLIENT_GROUP, DbFileType::File), nullptr);

    // A rescan may have enumerated the same entry before the move.
    const auto [skip, item] = adir->getImportService()->createSingleItem(enumerated);
    EXPECT_TRUE(skip);
    EXPECT_EQ(item, nullptr);
    ASSERT_TRUE(waitForMedia(replacement, "Replacement recording"));
    EXPECT_EQ(readBytes(replacement), waveBytes("Replacement recording", 802));
    EXPECT_EQ(adir->getTaskCount(), 0);

    writeWave(vanished, "Recreated recording");
    auto later = source / "later.wav";
    writeWave(later, "Later recording");
    ASSERT_TRUE(waitForMedia(vanished, "Recreated recording"));
    ASSERT_TRUE(waitForMedia(later, "Later recording"));
    ASSERT_TRUE(drainEvents());
    EXPECT_EQ(adir->getTaskCount(), 0);
    stop();
    EXPECT_EQ(errors.str(), std::string {});
}

TEST_F(PlaylistImportTest, InotifyExclusionMarkerReconcilesFilesWithoutIndexingTheMarker)
{
    const auto directory = source / "Excluded";
    const auto marker = directory / DEFAULT_NOMEDIA_FILE;
    const auto track = directory / "inside.wav";
    const auto later = directory / "child/later.wav";
    writeWave(track, track.stem().string());
    writeBytes(marker, {});
    start(AutoscanDirectory::mapImportMode(ImportMode::Gerbera), DEFAULT_INTERNAL_CHARSET, AutoscanScanMode::INotify);
    ASSERT_TRUE(waitForWatches({ source, directory }));
    const auto indexed = [&](const fs::path& path) {
        return database->findObjectByPath(path, UNUSED_CLIENT_GROUP, DbFileType::File) != nullptr;
    };
    writeWave(later, later.stem().string());
    const auto sentinel = source / "visible.wav";
    writeWave(sentinel, sentinel.stem().string());
    ASSERT_TRUE(waitFor([&] { return indexed(sentinel) && importsIdle(); }, "Import outside excluded subtree"));
    EXPECT_FALSE(indexed(track));
    EXPECT_FALSE(indexed(later));
    EXPECT_FALSE(indexed(marker));

    ASSERT_TRUE(fs::remove(marker));
    ASSERT_TRUE(waitFor([&] { return indexed(track) && indexed(later); }, "Files after marker removal"));
    writeBytes(marker, {});
    ASSERT_TRUE(waitFor([&] { return !indexed(track) && !indexed(later) && importsIdle(); }, "Recreated marker"));
    EXPECT_FALSE(indexed(marker));
    EXPECT_TRUE(indexed(sentinel));
}

TEST_P(InotifyImportTest, FileMovedDuringLayoutDoesNotLeaveEmptyArtist)
{
    const auto track = source / "layout-race.wav";
    const auto moved = root / track.filename();
    moveAtFirstReference = { track, moved };
    start(GetParam(), DEFAULT_INTERNAL_CHARSET, AutoscanScanMode::INotify);
    ASSERT_TRUE(waitForWatches({ source }));
    ASSERT_TRUE(drainEvents());

    const std::string artist = "TransientArtist";
    const auto artistPath = fs::path("/Audio/Artists") / artist;
    // Use the WAV INFO artist field instead of the title for this recording.
    auto bytes = waveBytes(artist);
    const auto name = bytes.find("INAM");
    ASSERT_NE(name, std::string::npos);
    bytes.replace(name, 4, "IART");
    const auto staged = root / "incoming.wav";
    writeBytes(staged, bytes);
    fs::rename(staged, track);
    ASSERT_TRUE(waitFor([&] { return fs::exists(moved); }, "Move at first virtual reference"));
    ASSERT_TRUE(drainEvents());
    EXPECT_EQ(database->findObjectByPath(track, UNUSED_CLIENT_GROUP, DbFileType::File), nullptr);
    EXPECT_EQ(database->findObjectByPath(artistPath, UNUSED_CLIENT_GROUP, DbFileType::Virtual), nullptr);

    // Reusing the same source must recreate the folder with a valid child.
    fs::rename(moved, track);
    ASSERT_TRUE(drainEvents());
    const auto restored = database->findObjectByPath(artistPath, UNUSED_CLIENT_GROUP, DbFileType::Virtual);
    ASSERT_NE(restored, nullptr);
    EXPECT_FALSE(children(restored->getID()).empty());
}

TEST_P(InotifyImportTest, SwitchingToInotifyWatchesSubsequentChanges)
{
    start(GetParam(), DEFAULT_INTERNAL_CHARSET, AutoscanScanMode::INotify);
    ASSERT_TRUE(waitForWatches({ source }));
    const auto folder = root / "EditedAutoscan";
    fs::create_directory(folder);
    const auto id = content->ensurePathExistence(folder);
    const auto mode = AutoscanDirectory::remapImportMode(GetParam());
    auto manual = std::make_shared<AutoscanDirectory>(folder, AutoscanScanMode::Manual, true, false);
    manual->setObjectID(id);
    manual->setLayoutMode(mode);
    content->setAutoscanDirectory(manual);
    const auto scanID = manual->getScanID();

    // An edit from the database view identifies the directory by object ID.
    auto edit = std::make_shared<AutoscanDirectory>(fs::path {}, AutoscanScanMode::INotify, true, false);
    edit->setObjectID(id);
    edit->setLayoutMode(mode);
    content->setAutoscanDirectory(edit);
    const auto active = content->getAutoscanDirectory(folder);
    ASSERT_NE(active, nullptr);
    EXPECT_EQ(active->getScanID(), scanID);
    EXPECT_EQ(active->getLayoutMode(), mode);
    ASSERT_EQ(active->getScanMode(), AutoscanScanMode::INotify);
    ASSERT_TRUE(waitForWatches({ source, folder }));
    ASSERT_TRUE(drainEvents());

    const auto track = folder / "WatchChild" / "EditedWatch.wav";
    const auto title = track.stem().string();
    writeWave(track, title);
    ASSERT_TRUE(waitForMedia(track, title));
    ASSERT_TRUE(drainEvents());

    // A rescan queued before a move may still refer to the old child ID.
    const auto child = database->findObjectByPath(track.parent_path(), UNUSED_CLIENT_GROUP, DbFileType::Directory);
    ASSERT_NE(child, nullptr);
    fs::remove_all(track.parent_path());
    ASSERT_TRUE(drainEvents());
    ASSERT_EQ(database->findObjectByPath(track.parent_path(), UNUSED_CLIENT_GROUP, DbFileType::Directory), nullptr);
    content->rescanDirectory(active, child->getID());
    ASSERT_TRUE(drainEvents());
    EXPECT_EQ(content->getAutoscanDirectory(folder), active);
    const auto later = folder / track.filename();
    writeWave(later, title);
    EXPECT_TRUE(waitForMedia(later, title));
}

TEST_P(InotifyImportTest, ScanNowRestoresRemovedFolderWithLiveParent)
{
    const auto artist = source / "RemovedArtist";
    const auto album = artist / "RemovedAlbum";
    const auto track = album / "Reimported.wav";
    const auto title = track.stem().string();
    writeWave(track, title);
    start(GetParam(), DEFAULT_INTERNAL_CHARSET, AutoscanScanMode::INotify);
    ASSERT_TRUE(waitForWatches({ source, artist, album }));
    ASSERT_TRUE(waitForMedia(track, title));
    ASSERT_TRUE(drainEvents());

    // Web::Remove clears the indexed folder but leaves the files on disk.
    const auto folder = database->findObjectByPath(artist, UNUSED_CLIENT_GROUP, DbFileType::Directory);
    ASSERT_NE(folder, nullptr);
    content->removeObject(nullptr, folder, {}, true, false);
    ASSERT_EQ(database->findObjectByPath(track, UNUSED_CLIENT_GROUP, DbFileType::File), nullptr);
    const auto adir = content->getAutoscanDirectory(source);
    ASSERT_NE(adir, nullptr);
    content->rescanDirectory(adir, adir->getObjectID());
    ASSERT_TRUE(waitFor([&] { return importsIdle(); }, "Reimport after database removal"));
    const auto restored = database->findObjectByPath(track, UNUSED_CLIENT_GROUP, DbFileType::File);
    ASSERT_NE(restored, nullptr);
    const auto parent = database->loadObject(restored->getParentID());
    ASSERT_NE(parent, nullptr);
    EXPECT_EQ(parent->getLocation(), album);
    EXPECT_EQ(restored->getMetaData(MetadataFields::M_TITLE), title);
}

TEST_P(InotifyImportTest, UnmonitorRemovesWatchAfterDirectoryIsDeleted)
{
    start(GetParam(), "UTF-8", AutoscanScanMode::INotify);
    auto removed = root / "RemovedAutoscan";
    fs::create_directory(removed);
    auto adir = std::make_shared<AutoscanDirectory>(removed, AutoscanScanMode::INotify, true, false);
    adir->setObjectID(content->ensurePathExistence(removed));
    adir->setLayoutMode(GetParam() == "mt" ? ImportMode::MediaTomb : ImportMode::Gerbera);
    content->setAutoscanDirectory(adir);
    ASSERT_TRUE(waitForWatches({ source, removed }));
    ASSERT_TRUE(waitFor([&] { return importsIdle(); }, "Initial autoscan completion"));

    GrbFile old(removed);
    auto handle = old.open("rb");
    ASSERT_NE(handle, nullptr);
    auto openPath = fs::path("/proc/self/fd") / std::to_string(fileno(handle));
    ASSERT_TRUE(fs::remove(removed));
    // Keep the original inode open so the kernel has not removed its watch.
    ASSERT_TRUE(waitForWatches({ openPath }));
    content->removeAutoscanDirectory(adir);
    ASSERT_TRUE(waitForWatches({ openPath }, std::chrono::seconds(3), false));
    ASSERT_TRUE(waitForWatches({ source }));
}

TEST_P(InotifyImportTest, NestedAutoscanCleanupPreservesParentAndReplacementWatches)
{
    auto nested = source / "Nested";
    auto track = nested / "track.wav";
    writeWave(track, "Old nested root");
    auto import = document.document_element().child("import");
    auto autoscan = import.child("autoscan");
    if (!autoscan)
        autoscan = import.append_child("autoscan");
    if (!autoscan.child("directory"))
        autoscan.append_child("directory");
    auto directory = autoscan.append_child("directory");
    directory.append_attribute("location") = nested.c_str();
    directory.append_attribute("mode") = "inotify";
    directory.append_attribute("recursive") = "yes";
    directory.append_attribute("import-mode") = GetParam().c_str();
    start(GetParam(), "UTF-8", AutoscanScanMode::INotify);
    ASSERT_TRUE(waitForWatches({ source, nested }));
    ASSERT_TRUE(waitForMedia(track, "Old nested root"));
    GrbFile old(nested);
    ASSERT_NE(old.open("rb"), nullptr);
    replaceDirectoryWithTrack(track, "New nested root");
    ASSERT_TRUE(waitForMedia(track, "New nested root"));
    ASSERT_TRUE(old.close());
    ASSERT_TRUE(drainEvents());
    ASSERT_TRUE(waitForWatches({ source, nested }));
    ASSERT_TRUE(waitForWatches({ track }, std::chrono::seconds(40), false));
    auto item = database->findObjectByPath(track, "", DbFileType::File);
    ASSERT_NE(item, nullptr);

    // Each root builds a different directory chain for the same recording.
    // Switching back must recreate the chain removed by the previous scan.
    for (const auto& scanRoot : { source, nested, source }) {
        SCOPED_TRACE(scanRoot.string());
        auto adir = content->getAutoscanDirectory(scanRoot);
        ASSERT_NE(adir, nullptr);
        content->rescanDirectory(adir, item->getParentID(), nested, false, true);
        ASSERT_TRUE(waitFor([&] { return importsIdle(); }, "Nested layout refresh"));
        int directories = 0;
        for (int id : database->getRefObjects(item->getID(), CdsEntryType::VirtualItem)) {
            auto entry = database->loadObject(id);
            auto folder = database->loadObject(entry->getParentID());
            if (folder->getTitle() == nested.filename().string()) {
                auto parent = database->loadObject(folder->getParentID());
                EXPECT_EQ(parent->getTitle() == source.filename().string(), scanRoot == source);
                ++directories;
            }
        }
        EXPECT_EQ(directories, 1);
    }
}

TEST_P(InotifyImportTest, ReplacementTypeAndExcludedSymlinkAreReconciled)
{
    auto entry = source / "entry.wav";
    writeWave(entry, "Old file");
    auto import = document.document_element().child("import");
    auto follow = import.attribute("follow-symlinks");
    (follow ? follow : import.append_attribute("follow-symlinks")).set_value("no");
    start(GetParam(), "UTF-8", AutoscanScanMode::INotify);
    ASSERT_TRUE(waitForMedia(entry, "Old file"));
    GrbFile old(entry);
    ASSERT_NE(old.open("rb"), nullptr);
    fs::remove(entry);
    writeWave(entry / "child.wav", "Directory replacement");
    ASSERT_TRUE(waitForMedia(entry / "child.wav", "Directory replacement"));
    ASSERT_TRUE(old.close());
    ASSERT_TRUE(drainEvents());
    EXPECT_EQ(database->findObjectByPath(entry, "", DbFileType::File), nullptr);
    EXPECT_NE(database->findObjectByPath(entry, "", DbFileType::Directory), nullptr);
    GrbFile oldDirectory(entry);
    ASSERT_NE(oldDirectory.open("rb"), nullptr);
    fs::remove_all(entry);
    writeWave(entry, "Another file");
    ASSERT_TRUE(waitForMedia(entry, "Another file"));
    ASSERT_TRUE(oldDirectory.close());
    ASSERT_TRUE(drainEvents());
    ASSERT_TRUE(waitForWatches({ entry }, std::chrono::seconds(40), false));
    ASSERT_TRUE(waitForMedia(entry, "Another file"));
    auto excluded = root / "excluded.wav";
    writeWave(excluded, "Outside watched tree");
    fs::remove(entry);
    fs::create_symlink(excluded, entry);
    ASSERT_TRUE(drainEvents());
    EXPECT_EQ(database->findObjectByPath(entry, "", DbFileType::File), nullptr);
}

TEST_P(InotifyImportTest, UnreadableSubdirectoryDoesNotPurgeIndexAndLaterEventsRecover)
{
    if (geteuid() == 0)
        GTEST_SKIP() << "Run this permission regression as a non-root user";
    auto album = source / "Album";
    auto track = album / "track.wav";
    writeWave(track, "Retained recording");
    start(GetParam(), "UTF-8", AutoscanScanMode::INotify);
    ASSERT_TRUE(waitForMedia(track, "Retained recording"));
    ASSERT_TRUE(waitFor([&] { return importsIdle(); }, "Initial import completion"));
    fs::permissions(album, fs::perms::none);
    auto adir = content->getAutoscanDirectory(source);
    ASSERT_NE(adir, nullptr);
    content->rescanDirectory(adir, adir->getObjectID(), source, false);
    bool completed = waitFor([&] { return importsIdle(); }, "Failed enumeration completion");
    fs::permissions(album, fs::perms::owner_all);
    ASSERT_TRUE(completed);
    auto retained = database->findObjectByPath(track, "", DbFileType::File);
    ASSERT_NE(retained, nullptr);
    EXPECT_EQ(retained->getMetaData(MetadataFields::M_TITLE), "Retained recording");
    writeWave(album / "later.wav", "After access error");
    ASSERT_TRUE(waitForMedia(album / "later.wav", "After access error"));
}

INSTANTIATE_TEST_SUITE_P(ImportModes, InotifyImportTest, ::testing::Values("mt", "grb"),
    [](const ::testing::TestParamInfo<std::string>& info) { return info.param; });

#endif
