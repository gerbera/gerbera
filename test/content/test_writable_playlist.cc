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

#include "content/writable_playlist.h"
#include "playlist_import_test.h"

#include <future>
#include <iterator>
#include <stdexcept>
#include <system_error>
#include <vector>

TEST_F(PlaylistImportTest, WritableM3u8PreservesOrderedUtf8ReferencesAndExistingBytes)
{
    const auto playlist = WritablePlaylist::pathForTitle(source, "Grüße");
    const WritablePlaylist file(source, playlist);
    file.create();
    EXPECT_EQ(playlist, source / "Grüße.m3u8");
    EXPECT_EQ(readBytes(playlist), "#EXTM3U\n");
    EXPECT_THROW(file.create(), std::system_error);

    const auto media = root / "日本語.flac";
    const auto comment = source / "#recording.mp3";
    writeBytes(media, "a");
    writeBytes(comment, "b");
    const std::string original = "#EXTM3U\r\n#existing comment";
    writeBytes(playlist, original);
    file.append(media);
    file.append(comment);
    file.append(media);
    const std::string expected = original + "\n../日本語.flac\n./#recording.mp3\n../日本語.flac\n";
    EXPECT_EQ(readBytes(playlist), expected);

    writeBytes(playlist, original);
    const std::vector<fs::path> tracks { media, comment, media };
    EXPECT_THROW(file.append({}, std::vector<fs::path> {}), std::invalid_argument);
    EXPECT_THROW(file.append({}, { media, playlist }), std::system_error);
    EXPECT_THROW(file.append(tracks, tracks), std::system_error);
    EXPECT_EQ(readBytes(playlist), original);
    int imports = 0;
    file.append({}, tracks, [&](const fs::path& path) {
        ++imports;
        EXPECT_EQ(readBytes(path), expected);
    });
    EXPECT_EQ(imports, 1);
    EXPECT_EQ(readBytes(playlist), expected);
}

TEST_F(PlaylistImportTest, WritableM3u8RejectsUnrepresentableNamesAndProtectedDestinations)
{
    const auto media = root / "track.flac";
    const auto external = root / "other.m3u8";
    const auto playlist = source / "list.m3u8";
    const WritablePlaylist file(source, playlist);
    writeBytes(media, "a");
    writeBytes(external, "original");
    for (const auto& title : std::vector<std::string> { "", "..", "../other", "/other", "sub\\other", "new\nline", "new\rline", std::string("x\0y", 3), "\xc0\xaf" }) {
        SCOPED_TRACE(title);
        EXPECT_THROW(WritablePlaylist::pathForTitle(source, title), std::system_error);
        EXPECT_THROW(WritablePlaylist::folderPathForTitle(source, title), std::system_error);
    }
    EXPECT_THROW(WritablePlaylist(source, external).append(media), std::system_error);
    fs::create_symlink(external, playlist);
    EXPECT_THROW(file.create(), std::system_error);
    EXPECT_THROW(file.append(media), std::system_error);
    fs::remove(playlist);
    fs::create_hard_link(external, playlist);
    EXPECT_THROW(file.append(media), std::system_error);
    EXPECT_EQ(readBytes(external), "original");
    fs::remove(playlist);
    fs::create_directory(playlist);
    EXPECT_THROW(file.append(media), std::system_error);
    fs::create_directory_symlink(source, root / "alias");
    EXPECT_THROW(WritablePlaylist(root / "alias", root / "alias/redirected.m3u8").create(), std::system_error);
    EXPECT_FALSE(fs::exists(source / "redirected.m3u8"));
    EXPECT_THROW(WritablePlaylist::createFolder(root / "alias" / "new"), std::system_error);
    EXPECT_FALSE(fs::exists(source / "new"));
}

TEST_F(PlaylistImportTest, WritableM3u8LeavesMalformedFilesAndUnsupportedSourcesUntouched)
{
    const auto playlist = source / "list.m3u8";
    const WritablePlaylist file(source, playlist);
    const auto media = root / "track.flac";
    writeBytes(media, "a");
    for (const auto& original : std::vector<std::string> { "\xff", std::string("one\0two", 7) }) {
        writeBytes(playlist, original);
        EXPECT_THROW(file.append(media), std::runtime_error);
        EXPECT_EQ(readBytes(playlist), original);
    }
    writeBytes(playlist, "#EXTM3U\n");
    for (const auto& invalid : { root / "one\ntwo", root / "one\rtwo", root / "track " }) {
        writeBytes(invalid, "a");
        EXPECT_THROW(file.append(invalid), std::system_error);
    }
    fs::create_symlink(media, root / "link.flac");
    EXPECT_THROW(file.append(root / "link.flac"), std::system_error);
    EXPECT_THROW(file.append(playlist), std::system_error);
    EXPECT_THROW(file.append(root), std::system_error);
    EXPECT_EQ(readBytes(playlist), "#EXTM3U\n");
}

TEST_F(PlaylistImportTest, WritableM3u8RollsBackFailedCatalogUpdates)
{
    const auto playlist = source / "list.m3u8";
    const WritablePlaylist file(source, playlist);
    const auto media = root / "track.flac";
    writeBytes(media, "a");
    auto reject = [](const fs::path&) { throw std::runtime_error("catalog unavailable"); };
    const auto folder = source / "folder";
    EXPECT_THROW(WritablePlaylist::createFolder(folder, reject), std::runtime_error);
    EXPECT_FALSE(fs::exists(folder));
    EXPECT_THROW(file.create(reject), std::runtime_error);
    EXPECT_FALSE(fs::exists(playlist));

    const std::string original = "#EXTM3U\r\nfirst.flac";
    writeBytes(playlist, original);
    EXPECT_THROW(file.append(media, [&](const fs::path& path) {
        EXPECT_EQ(path, playlist);
        EXPECT_EQ(readBytes(path), original + "\n../track.flac\n");
        reject(path);
    }),
        std::runtime_error);
    EXPECT_EQ(readBytes(playlist), original);
    const std::vector<fs::path> additions { media, media };
    bool imported = false;
    EXPECT_THROW(file.append({ source / "first.flac" }, additions, [&](const fs::path& path) {
        imported = true;
        reject(path);
    }),
        std::runtime_error);
    EXPECT_TRUE(imported);
    EXPECT_EQ(readBytes(playlist), original);
}

TEST_F(PlaylistImportTest, WritableM3u8SerializesConcurrentAppends)
{
    const auto playlist = source / "list.m3u8";
    const WritablePlaylist file(source, playlist);
    file.create();
    const auto media = root / "track.flac";
    writeBytes(media, "a");
    auto append = [&]() { file.append(media); };
    auto first = std::async(std::launch::async, append);
    auto second = std::async(std::launch::async, append);
    first.get();
    second.get();
    EXPECT_EQ(readBytes(playlist), "#EXTM3U\n../track.flac\n../track.flac\n");
}

TEST_F(PlaylistImportTest, ReordersM3u8OccurrencesWithTheirMetadataAndPreservesFileBoundaries)
{
    const auto playlist = source / "mixed.m3u8";
    const WritablePlaylist file(source, playlist);
    const auto a = root / "a.mp3";
    const auto b = root / "b.mp3";
    const std::string header = "\xef\xbb\xbf#EXTM3U\r\n# compilation\r\n";
    const std::string first = "#extinf:7,First A\r\n../a.mp3";
    const std::string second = "# this belongs to B\n#EXTINF:3,B\n../b.mp3";
    const std::string third = "#EXTINF:8,Second A\r\n../a.mp3";
    writeBytes(playlist, header + first + "\r\n" + second + "\n" + third);

    file.reorder({ a, b, a }, { 2, 0, 1 });
    EXPECT_EQ(readBytes(playlist), header + third + "\r\n" + first + "\n" + second);
    EXPECT_THROW(file.reorder({ a, b, a }, { 1, 0, 2 }), std::system_error);
    EXPECT_THROW(file.reorder({ a, a, b }, { 0, 0, 2 }), std::invalid_argument);
    EXPECT_EQ(readBytes(playlist), header + third + "\r\n" + first + "\n" + second);
    file.reorder({ a, a, b }, { 2, 0 });
    EXPECT_EQ(readBytes(playlist), header + second + "\r\n" + third);
}

TEST_F(PlaylistImportTest, PlaylistEditsRollbackCatalogFailuresAndRejectUnrepresentedEntries)
{
    const auto playlist = source / "set.m3u8";
    const WritablePlaylist file(source, playlist);
    const std::string original = "#EXTM3U\none\ntwo\n# tail";
    writeBytes(playlist, original);
    const auto reject = [](const fs::path&) { throw std::runtime_error("catalog unavailable"); };
    EXPECT_THROW(file.reorder({ source / "one" }, { 0 }), std::system_error);
    EXPECT_THROW(file.reorder({ source / "one", source / "two" }, { 1, 0 }, reject), std::runtime_error);
    EXPECT_THROW(file.reorder({ source / "one", source / "two" }, {}, reject), std::runtime_error);
    EXPECT_EQ(readBytes(playlist), original);
    EXPECT_THROW(file.remove(reject), std::runtime_error);
    EXPECT_EQ(readBytes(playlist), original);
    const std::string streaming = "#EXTM3U\n#EXT-X-ENDLIST\none\n";
    writeBytes(playlist, streaming);
    EXPECT_THROW(file.reorder({ source / "one" }, { 0 }), std::system_error);
    EXPECT_EQ(readBytes(playlist), streaming);
    writeBytes(playlist, "one");
    EXPECT_THROW(file.reorder({ source / "one" }, {}, reject), std::runtime_error);
    EXPECT_EQ(readBytes(playlist), "one");
    file.reorder({ source / "one" }, {});
    EXPECT_TRUE(readBytes(playlist).empty());
    EXPECT_EQ(std::distance(fs::directory_iterator(source), fs::directory_iterator()), 1);
}

TEST_F(PlaylistImportTest, FailedReorderDoesNotUndoAnIndependentSameLengthEdit)
{
    const auto playlist = source / "list.m3u8";
    const WritablePlaylist file(source, playlist);
    writeBytes(playlist, "one\ntwo\n");
    EXPECT_THROW(file.reorder({ source / "one", source / "two" }, { 1, 0 },
                     [&](const fs::path& path) {
                         writeBytes(path, "six\none\n");
                         throw std::runtime_error("catalog unavailable");
                     }),
        std::runtime_error);
    EXPECT_EQ(readBytes(playlist), "six\none\n");
}

TEST_F(PlaylistImportTest, MoveRebasesOnlyRelativeEntriesAndImportsBeforeRemovingSource)
{
    const auto playlist = source / "list.m3u8";
    const WritablePlaylist file(source, playlist);
    const auto destination = root / "moved.m3u8";
    const auto track = root / "#日本語.flac";
    writeBytes(track, "media");
    const std::string header = "\xef\xbb\xbf#EXTM3U\r\n#EXTINF:1,First\r\n";
    const std::string middle = "\n" + track.string() + "\r\n#EXTINF:2,Last\n";
    const auto original = header + "../#日本語.flac" + middle + "../#日本語.flac";
    const auto revised = header + "./#日本語.flac" + middle + "./#日本語.flac";
    writeBytes(playlist, original);
    const std::vector<fs::path> expected { track, track, track };
    EXPECT_THROW(file.move(destination, { track }, false), std::system_error);
    EXPECT_THROW(file.move(destination, expected, true), std::system_error);
    EXPECT_FALSE(fs::exists(destination));
    file.move(destination, expected, false, [&](const fs::path& imported) {
        EXPECT_EQ(imported, destination);
        EXPECT_EQ(readBytes(imported), revised);
        EXPECT_EQ(readBytes(playlist), original);
    });
    EXPECT_FALSE(fs::exists(playlist));
    EXPECT_EQ(readBytes(destination), revised);
    EXPECT_EQ(readBytes(track), "media");
}

TEST_F(PlaylistImportTest, MoveRequiresExplicitReplacementAndRollsBackBothDestinationKinds)
{
    const auto playlist = source / "list.m3u8";
    const WritablePlaylist file(source, playlist);
    const auto destination = source / "renamed.m3u8";
    const std::string original = "#EXTM3U\n";
    const std::string previous = "#EXTM3U\r\n# existing destination\r\n";
    writeBytes(playlist, original);
    const auto reject = [&](const fs::path& path) {
        EXPECT_EQ(readBytes(path), original);
        throw std::runtime_error("catalog unavailable");
    };
    EXPECT_THROW(file.move(destination, {}, false, reject), std::runtime_error);
    EXPECT_FALSE(fs::exists(destination));
    writeBytes(destination, previous);
    EXPECT_THROW(file.move(destination, {}, false), std::system_error);
    EXPECT_EQ(readBytes(destination), previous);
    EXPECT_THROW(file.move(destination, {}, true, reject), std::runtime_error);
    EXPECT_EQ(readBytes(destination), previous);
    EXPECT_EQ(readBytes(playlist), original);
    EXPECT_THROW(file.move(playlist, {}, true), std::system_error);
    file.move(destination, {}, true);
    EXPECT_FALSE(fs::exists(playlist));
    EXPECT_EQ(readBytes(destination), original);
}

TEST_F(PlaylistImportTest, MoveRejectsLinksAndPreservesConcurrentEdits)
{
    const auto playlist = source / "list.m3u8";
    const WritablePlaylist file(source, playlist);
    const auto destination = root / "target.m3u8";
    const auto protectedFile = root / "protected.m3u8";
    writeBytes(playlist, "#one\n");
    writeBytes(protectedFile, "#two\n");
    fs::create_symlink(protectedFile, destination);
    EXPECT_THROW(file.move(destination, {}, true), std::system_error);
    fs::remove(destination);
    fs::create_hard_link(protectedFile, destination);
    EXPECT_THROW(file.move(destination, {}, true), std::system_error);
    EXPECT_EQ(readBytes(protectedFile), "#two\n");
    fs::remove(destination);
    EXPECT_THROW(file.move(destination, {}, false, [&](const fs::path& path) { writeBytes(path, "#new\n"); }), std::system_error);
    EXPECT_EQ(readBytes(destination), "#new\n");
    EXPECT_EQ(readBytes(playlist), "#one\n");
    EXPECT_THROW(file.move(destination, {}, true, [&](const fs::path&) { writeBytes(playlist, "#alt\n"); }), std::system_error);
    EXPECT_EQ(readBytes(destination), "#new\n");
    EXPECT_EQ(readBytes(playlist), "#alt\n");
}
