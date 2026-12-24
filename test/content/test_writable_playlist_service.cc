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

#include "writable_playlist_test.h"

#include "upnp/xml_builder.h"

#include <algorithm>
#include <fmt/ranges.h>
#include <stdexcept>
#include <string_view>

void WritablePlaylistTest::startWith(const std::vector<fs::path>& paths, const std::string& recursive)
{
    stop();
    auto rootNode = document.document_element();
    rootNode.child("server").child("webroot").text() = (fs::path(GERBERA_SOURCE_DIR) / "web").c_str();
    auto imports = rootNode.child("import");
    imports.remove_child("writable-playlist-directories");
    auto section = imports.append_child("writable-playlist-directories");
    for (const auto& path : paths) {
        auto entry = section.append_child("add-path");
        entry.append_attribute("name") = path.c_str();
        if (!recursive.empty())
            entry.append_attribute("recursive") = recursive.c_str();
    }
    start("grb");

    pugi::xml_document scpd;
    const auto bytes = httpRequest(serverUrl() + "/upnp" UPNP_DESC_CDS_SCPD_URL);
    if (!scpd.load_string(bytes.c_str()))
        throw std::runtime_error("Invalid ContentDirectory service description");
    const auto actions = scpd.document_element().child("actionList");
    for (std::string_view name : { UPNP_ACTION_CREATE_OBJECT, UPNP_ACTION_CREATE_REFERENCE, UPNP_ACTION_APPEND_PLAYLIST,
             UPNP_ACTION_DESTROY_OBJECT, UPNP_ACTION_REORDER_PLAYLIST, UPNP_ACTION_UPDATE_PLAYLIST, UPNP_ACTION_MOVE_PLAYLIST }) {
        EXPECT_EQ(std::any_of(actions.begin(), actions.end(), [name](auto child) { return child.child_value("name") == name; }),
            !paths.empty())
            << name;
    }
}

pugi::xml_document WritablePlaylistTest::action(const std::string& name, const std::map<std::string, std::string>& params, int fault) const
{
    pugi::xml_document envelope;
    auto soap = envelope.append_child("s:Envelope");
    soap.append_attribute("xmlns:s") = "http://schemas.xmlsoap.org/soap/envelope/";
    auto command = soap.append_child("s:Body").append_child((std::string("u:") + name).c_str());
    command.append_attribute("xmlns:u") = UPNP_DESC_CDS_SERVICE_TYPE;
    for (const auto& [key, value] : params)
        command.append_child(key.c_str()).text() = value.c_str();
    auto bytes = httpRequest(serverUrl() + UPNP_DESC_CDS_CONTROL_URL,
        { "Content-Type: text/xml; charset=utf-8", std::string("SOAPAction: \"") + UPNP_DESC_CDS_SERVICE_TYPE + "#" + name + "\"" },
        UpnpXMLBuilder::printXml(envelope), fault ? 500 : 200);
    pugi::xml_document reply;
    if (!reply.load_string(bytes.c_str()))
        throw std::runtime_error("Invalid SOAP response: " + bytes);
    if (fault)
        EXPECT_EQ(reply.select_node("//*[local-name()='errorCode']").node().text().as_int(), fault) << bytes;
    pugi::xml_document result;
    result.append_copy(reply.select_node("//*[local-name()='Body']").node().first_child());
    return result;
}

pugi::xml_document WritablePlaylistTest::browse(const std::string& id, bool metadata) const
{
    const auto response = action("Browse", { { UPNP_ARG_OBJECT_ID, id }, { "BrowseFlag", metadata ? "BrowseMetadata" : "BrowseDirectChildren" }, { "Filter", "*" }, { "StartingIndex", "0" }, { "RequestedCount", "0" }, { "SortCriteria", "" } });
    pugi::xml_document didl;
    if (!didl.load_string(response.document_element().child_value("Result")))
        throw std::runtime_error("Invalid Browse result for object " + id);
    return didl;
}

std::vector<std::string> WritablePlaylistTest::namedPlaylists(const std::string& parent, const std::string& title) const
{
    const auto files = browse(parent);
    std::vector<std::string> containers;
    for (auto item : files.document_element().children("container")) {
        if (item.child_value("dc:title") == title && std::string(item.child_value("upnp:class")) == UPNP_CLASS_PLAYLIST_CONTAINER)
            containers.emplace_back(item.attribute("id").value());
    }
    return containers;
}

std::string WritablePlaylistTest::create(const std::string& parent, const std::string& title, int fault, const std::string& objectClass) const
{
    pugi::xml_document elements;
    auto didl = elements.append_child("DIDL-Lite");
    didl.append_attribute("xmlns") = UPNP_XML_DIDL_LITE_NAMESPACE;
    didl.append_attribute("xmlns:dc") = UPNP_XML_DC_NAMESPACE;
    didl.append_attribute("xmlns:upnp") = UPNP_XML_UPNP_NAMESPACE;
    auto container = didl.append_child("container");
    container.append_attribute("id") = "";
    container.append_attribute("parentID") = parent.c_str();
    container.append_attribute("restricted") = "0";
    container.append_child("dc:title").text() = title.c_str();
    container.append_child("upnp:class").text() = objectClass.c_str();
    const auto response = action(UPNP_ACTION_CREATE_OBJECT, { { UPNP_ARG_CONTAINER_ID, parent }, { UPNP_ARG_ELEMENTS, UpnpXMLBuilder::printXml(didl) } }, fault);
    if (fault)
        return {};
    auto id = std::string(response.document_element().child_value(UPNP_ARG_OBJECT_ID));
    pugi::xml_document created;
    if (!created.load_string(response.document_element().child_value("Result")))
        throw std::runtime_error("Invalid CreateObject result");
    auto obj = created.document_element().child("container");
    EXPECT_EQ(obj.attribute("id").value(), id);
    EXPECT_EQ(obj.attribute("parentID").value(), parent);
    EXPECT_EQ(obj.child_value("upnp:class"), objectClass);
    EXPECT_STREQ(obj.child_value("dc:title"), title.c_str());
    EXPECT_FALSE(browse(id).document_element().first_child());
    return id;
}

std::string WritablePlaylistTest::append(const std::string& parent, const std::string& item, int fault) const
{
    auto response = action(UPNP_ACTION_CREATE_REFERENCE, { { UPNP_ARG_CONTAINER_ID, parent }, { UPNP_ARG_OBJECT_ID, item } }, fault);
    if (fault)
        return {};
    const std::string id = response.document_element().child_value(UPNP_ARG_NEW_ID);
    const auto metadata = browse(id, true);
    auto entry = metadata.document_element().child("item");
    auto original = browse(item, true);
    EXPECT_NE(id, item);
    EXPECT_EQ(entry.attribute("parentID").value(), parent);
    EXPECT_STREQ(entry.attribute("refID").value(), original.document_element().child("item").attribute("refID").as_string(item.c_str()));
    return id;
}

void WritablePlaylistTest::expectDirectoryScope(const std::string& id, bool allowed, bool folders) const
{
    SCOPED_TRACE(id);
    auto result = browse(id, true);
    auto folder = result.document_element().child("container");
    ASSERT_TRUE(folder);
    EXPECT_EQ(folder.attribute("restricted").as_bool(), !allowed);
    std::vector<std::string> classes;
    for (auto node : folder.children("upnp:createClass")) {
        EXPECT_STREQ(node.attribute("includeDerived").value(), "0");
        classes.emplace_back(node.child_value());
    }
    std::vector<std::string> expected;
    if (allowed) {
        expected.emplace_back(UPNP_CLASS_PLAYLIST_CONTAINER);
        if (folders)
            expected.emplace_back(UPNP_CLASS_CONTAINER_FOLDER);
    }
    EXPECT_EQ(classes, expected);
}

TEST_F(WritablePlaylistTest, WildcardFollowsLiveAutoscanDirectories)
{
    const auto extra = root / "src-other";
    const auto child = extra / "empty";
    fs::create_directories(child);
    startWith({ "*" });
    ASSERT_TRUE(waitFor([&] { return importsIdle(); }, "initial scan"));
    const auto childID = std::to_string(content->ensurePathExistence(child));
    const auto id = content->ensurePathExistence(extra);
    const auto parentID = std::to_string(id);
    expectDirectoryScope(parentID, false);
    for (bool recursive : { false, true }) {
        SCOPED_TRACE(recursive);
        auto scan = std::make_shared<AutoscanDirectory>(extra, AutoscanScanMode::Manual, recursive, false);
        scan->setObjectID(id);
        content->setAutoscanDirectory(scan);
        expectDirectoryScope(parentID, true);
        expectDirectoryScope(childID, recursive);
        if (!recursive)
            create(childID, "Blocked", 713);
        content->removeAutoscanDirectory(scan);
        expectDirectoryScope(parentID, false);
        expectDirectoryScope(childID, false);
    }
    create(parentID, "Blocked", 713);
    EXPECT_FALSE(fs::exists(extra / "Blocked.m3u8"));
    EXPECT_FALSE(fs::exists(child / "Blocked.m3u8"));
}

TEST_F(WritablePlaylistTest, ChangesWriteScopeAndKeepsReferencesAcrossRestarts)
{
    const auto audio = source / "playlists-other";
    const auto lists = source / "playlists";
    const auto nested = lists / "nested";
    const auto a = audio / "a.wav";
    const auto b = audio / "b.wav";
    const auto n = nested / "nested.wav";
    writeWave(a, "Track A");
    writeWave(b, "Track B");
    writeWave(n, "Nested track");
    startWith({});
    ASSERT_TRUE(waitFor([&] { return database->findObjectByPath(a, "") && database->findObjectByPath(b, "")
                                  && database->findObjectByPath(n, "") && importsIdle(); }, "indexed media"));

    auto objectID = [&](const fs::path& path) {
        auto object = database->findObjectByPath(path, "");
        if (!object)
            throw std::runtime_error("Missing indexed test path: " + path.string());
        return std::to_string(object->getID());
    };
    const auto music = objectID(audio);
    const auto parent = objectID(lists);
    const auto sub = objectID(nested);
    const auto scanRoot = database->findObjectByPath(source, "");
    ASSERT_TRUE(scanRoot);
    const auto scanID = std::to_string(scanRoot->getID());
    const auto ancestor = std::to_string(scanRoot->getParentID());
    const auto trackA = objectID(a);
    const auto trackB = objectID(b);
    auto scope = [&](const std::vector<std::string>& writable, bool folders = false) {
        for (const auto& id : { music, parent, sub, scanID, ancestor })
            expectDirectoryScope(id, std::find(writable.begin(), writable.end(), id) != writable.end(), folders);
    };
    const std::string title = "Grüße & Mix";
    const auto path = lists / (title + ".m3u8");
    scope({});
    create(parent, title, 401, UPNP_CLASS_CONTAINER_FOLDER);
    create(parent, title, 401);
    EXPECT_FALSE(fs::exists(path));

    startWith({ lists });
    scope({ parent });
    create(parent, "Disc", 713, UPNP_CLASS_CONTAINER_FOLDER);
    create(sub, title, 713);
    EXPECT_FALSE(fs::exists(nested / path.filename()));

    startWith({ lists }, "yes");
    scope({ parent, sub }, true);
    create(music, title, 713, UPNP_CLASS_CONTAINER_FOLDER);
    EXPECT_FALSE(fs::exists(audio / title));
    const auto folder = create(sub, "Disc", 0, UPNP_CLASS_CONTAINER_FOLDER);
    const auto child = create(folder, "Live", 0, UPNP_CLASS_CONTAINER_FOLDER);
    ASSERT_TRUE(fs::is_directory(nested / "Disc" / "Live"));
    create(sub, "Disc", 712, UPNP_CLASS_CONTAINER_FOLDER);
    create(sub, n.filename().string(), 712, UPNP_CLASS_CONTAINER_FOLDER);
    EXPECT_EQ(objectID(nested / "Disc"), folder);
    auto playlist = create(parent, title);
    EXPECT_EQ(readBytes(path), "#EXTM3U\n");
    append(playlist, trackA);
    append(playlist, trackB);
    append(playlist, trackA);

    startWith({ lists, audio }, "no");
    scope({ parent, music });
    create(parent, "Disc", 713, UPNP_CLASS_CONTAINER_FOLDER);
    create(child, title, 713);
    EXPECT_FALSE(fs::exists(nested / "Disc" / "Live" / path.filename()));

    startWith({ lists, audio }, "yes");
    scope({ parent, music, sub }, true);
    EXPECT_EQ(objectID(nested / "Disc" / "Live"), child);
    const auto live = create(child, title);
    append(live, trackA);
    EXPECT_EQ(readBytes(nested / "Disc" / "Live" / path.filename()), "#EXTM3U\n../../../../playlists-other/a.wav\n");
    auto other = create(music, title);
    auto entries = browse(playlist);
    auto second = entries.document_element().child("item").next_sibling("item");
    ASSERT_TRUE(second);
    EXPECT_EQ(second.attribute("refID").value(), trackB);
    append(other, second.attribute("id").value());
    EXPECT_EQ(readBytes(audio / path.filename()), "#EXTM3U\nb.wav\n");

    startWith({ "*" });
    scope({ parent, music, sub, scanID }, true);
    create(ancestor, title, 713);
    EXPECT_FALSE(fs::exists(root / path.filename()));
    create(sub, title);
    const auto scan = content->getAutoscanDirectory(source);
    ASSERT_TRUE(scan);
    content->rescanDirectory(scan, scan->getObjectID(), source, false);
    ASSERT_TRUE(waitFor([&] { return importsIdle(); }, "completed rescan"));
    const auto containers = namedPlaylists(parent, title);
    EXPECT_EQ(containers, std::vector<std::string> { playlist });
    entries = browse(playlist);
    std::vector<std::string> order;
    for (auto item : entries.document_element().children("item"))
        order.emplace_back(item.child_value("dc:title"));
    EXPECT_EQ(order, (std::vector<std::string> { "Track A", "Track B", "Track A" }));
    const std::string expected = "#EXTM3U\n../playlists-other/a.wav\n../playlists-other/b.wav\n../playlists-other/a.wav\n";
    EXPECT_EQ(readBytes(path), expected);

    startWith({});
    append(playlist, trackB, 401);
    EXPECT_EQ(readBytes(path), expected);
}

TEST_F(WritablePlaylistTest, MovesLinkedPlaylistOnlyAfterConfirmingTheCurrentDestination)
{
    const auto destination = source / "target";
    const auto locked = source / "locked";
    const auto path = source / "mix.m3u8";
    const auto moved = destination / path.filename();
    writeWave(source / "a.wav", "Track A");
    writeWave(destination / "b.wav", "Track B");
    writeWave(locked / "c.wav", "Track C");
    writeBytes(path, "#EXTM3U\na.wav\n");
    startWith({ destination });
    ASSERT_TRUE(waitFor([&] { return database->findObjectByPath(path, "") && importsIdle(); }, "read-only playlist layout"));
    const auto file = database->findObjectByPath(path, "");
    const auto a = database->findObjectByPath(source / "a.wav", "");
    const auto b = database->findObjectByPath(destination / "b.wav", "");
    const auto other = database->findObjectByPath(locked, "");
    ASSERT_TRUE(file && a && b && other);
    const auto parent = std::to_string(file->getParentID());
    const auto folder = std::to_string(b->getParentID());
    const auto track = std::to_string(a->getID());
    const auto legacy = database->getRefObjects(file->getID(), CdsEntryType::VirtualContainer);
    ASSERT_FALSE(legacy.empty());
    const auto alias = std::to_string(legacy.front());
    EXPECT_STREQ(browse(alias, true).document_element().child("container").attribute("restricted").value(), "1");
    append(alias, track, 713);

    startWith({ source, destination }, "no");
    ASSERT_TRUE(waitFor([&] { return importsIdle() && namedPlaylists(parent, "mix").size() == 1; }, "writable playlist after granting access"));
    const auto canonical = namedPlaylists(parent, "mix").front();
    EXPECT_STREQ(browse(alias, true).document_element().child("container").attribute("restricted").value(), "0");
    append(alias, track);
    const auto existing = create(folder, "mix");
    append(existing, std::to_string(b->getID()));
    const std::string original = "#EXTM3U\na.wav\na.wav\n";
    const std::string previous = "#EXTM3U\nb.wav\n";

    auto move = [&](const std::string& from, const std::string& to, const std::string& replace, int fault = 0) {
        const auto response = action(UPNP_ACTION_MOVE_PLAYLIST, { { UPNP_ARG_OBJECT_ID, from }, { UPNP_ARG_DESTINATION_ID, to }, { UPNP_ARG_REPLACE_ID, replace } }, fault);
        return std::string(response.document_element().child_value(UPNP_ARG_NEW_ID));
    };
    move(alias, parent, "", 402);
    move(alias, std::to_string(other->getID()), "", 711);
    move(alias, folder, "", 800);
    move(alias, folder, canonical, 800);
    EXPECT_EQ(readBytes(path), original);
    EXPECT_EQ(readBytes(moved), previous);
    EXPECT_FALSE(fs::exists(locked / path.filename()));
    auto checkDuplicates = [&](const std::vector<int>& views) {
        for (int id : views) {
            SCOPED_TRACE(id);
            const auto entries = children(id);
            ASSERT_EQ(entries.size(), 2U);
            EXPECT_EQ(entries[0]->getRefID(), a->getID());
            EXPECT_EQ(entries[1]->getRefID(), a->getID());
            EXPECT_NE(entries[0]->getID(), entries[1]->getID());
        }
    };
    checkDuplicates(legacy);

    const auto result = move(alias, folder, existing);
    EXPECT_FALSE(fs::exists(path));
    EXPECT_TRUE(namedPlaylists(parent, "mix").empty());
    EXPECT_EQ(namedPlaylists(folder, "mix"), std::vector<std::string> { result });
    EXPECT_EQ(readBytes(moved), "#EXTM3U\n../a.wav\n../a.wav\n");
    const auto imported = database->findObjectByPath(moved, "");
    ASSERT_TRUE(imported);
    const auto views = database->getRefObjects(imported->getID(), CdsEntryType::VirtualContainer);
    ASSERT_GT(views.size(), 1U);
    checkDuplicates(views);
    const auto restored = move(result, parent, "");
    EXPECT_EQ(namedPlaylists(parent, "mix"), std::vector<std::string> { restored });
    EXPECT_TRUE(namedPlaylists(folder, "mix").empty());
    EXPECT_FALSE(fs::exists(moved));
    EXPECT_EQ(readBytes(path), original);

    startWith({ destination });
    ASSERT_TRUE(waitFor([&] { return importsIdle() && namedPlaylists(parent, "mix").empty(); }, "revoked playlist write access"));
    const auto readOnly = database->findObjectByPath(path, "");
    ASSERT_TRUE(readOnly);
    const auto remaining = database->getRefObjects(readOnly->getID(), CdsEntryType::VirtualContainer);
    ASSERT_FALSE(remaining.empty());
    for (int id : remaining) {
        const auto view = std::to_string(id);
        EXPECT_STREQ(browse(view, true).document_element().child("container").attribute("restricted").value(), "1");
        move(view, folder, "", 711);
    }
    EXPECT_EQ(readBytes(path), original);
}

TEST_F(WritablePlaylistTest, ReordersAndDestroysOnlyWritablePlaylistOccurrences)
{
    const auto a = source / "a.wav";
    const auto b = source / "b.wav";
    const auto path = source / "two.m3u8";
    const auto audioA = waveBytes("Track A");
    const auto audioB = waveBytes("Track B");
    writeBytes(a, audioA);
    writeBytes(b, audioB);
    const std::string header = "#EXTM3U\r\n";
    const std::string first = "#EXTINF:-1,Occurrence 1\r\na.wav\r\n";
    const std::string second = "#EXTINF:-1,Occurrence 2\r\nb.wav\r\n";
    const std::string third = "#EXTINF:-1,Occurrence 3\r\na.wav\r\n";
    const auto original = header + first + second + third;
    writeBytes(path, original);
    // Let the standard importer publish one entry in every view before rejecting this permutation.
    const auto scripts = root / "js";
    writeBytes(scripts / "reject-order.js", R"js(
var addStandardPlaylistItem = addPlaylistItem;
var firstEntry;
addPlaylistItem = function(title, location, entry, chain, position) {
    if (position === 1)
        firstEntry = entry.title;
    if (position === 2 && entry.title === 'Occurrence 3')
        throw new Error('Rejected playlist order');
    if (position === 2 && firstEntry === 'Occurrence 2' && entry.title === 'Occurrence 1')
        return false;
    return addStandardPlaylistItem.apply(this, arguments);
};
)js");
    document.select_node("/config/import/scripting/script-folder/custom").node().text() = scripts.c_str();
    startWith({ source });

    std::string parent;
    std::vector<std::string> playlists;
    ASSERT_TRUE(waitFor([&] {
        auto file = database->findObjectByPath(a, "");
        if (!file || !importsIdle())
            return false;
        parent = std::to_string(file->getParentID());
        playlists = namedPlaylists(parent, "two");
        return playlists.size() == 1;
    },
        "indexed writable playlist"));
    const auto& playlist = playlists.front();
    const auto aFile = database->findObjectByPath(a, "");
    const auto bFile = database->findObjectByPath(b, "");
    ASSERT_TRUE(aFile && bFile);
    const auto aID = std::to_string(aFile->getID());
    const auto bID = std::to_string(bFile->getID());

    auto occurrences = [&](const std::string& container) {
        const auto entries = browse(container);
        std::vector<std::pair<std::string, std::string>> ids;
        for (auto item : entries.document_element().children("item"))
            ids.emplace_back(item.attribute("id").value(), item.attribute("refID").value());
        return ids;
    };
    const auto entries = occurrences(playlist);
    ASSERT_EQ(entries.size(), 3U);
    EXPECT_EQ(entries[0].second, aID);
    EXPECT_EQ(entries[1].second, bID);
    EXPECT_EQ(entries[2].second, aID);
    const std::vector<std::string> order { entries[0].first, entries[1].first, entries[2].first };
    EXPECT_NE(order[0], order[1]);
    EXPECT_NE(order[1], order[2]);
    EXPECT_NE(order[0], order[2]);
    const std::vector<std::string> desired { order[2], order[0], order[1] };
    auto edit = [&](const std::string& name, const std::vector<std::string>& expected, const std::vector<std::string>& proposed, int fault = 0) {
        const auto argument = name == UPNP_ACTION_APPEND_PLAYLIST ? UPNP_ARG_OBJECT_IDS : UPNP_ARG_NEW_ORDER;
        const auto csv = [](const auto& ids) { return fmt::format("{}", fmt::join(ids, ",")); };
        const auto response = action(name, { { UPNP_ARG_CONTAINER_ID, playlist }, { UPNP_ARG_EXPECTED_ORDER, csv(expected) }, { argument, csv(proposed) } }, fault);
        if (!fault) {
            EXPECT_FALSE(response.document_element().first_child());
        }
    };
    const std::string reorder = UPNP_ACTION_REORDER_PLAYLIST;
    const std::string update = UPNP_ACTION_UPDATE_PLAYLIST;
    const std::string batch = UPNP_ACTION_APPEND_PLAYLIST;
    edit(batch, order, {}, 402);
    edit(batch, order, { aID, "" }, 402);
    edit(batch, order, { aID, playlist }, 701);
    edit(batch, desired, { aID, bID }, 800);
    EXPECT_EQ(occurrences(playlist), entries);
    edit(reorder, order, { order[0], order[1] }, 402);
    edit(reorder, order, { order[0], order[1], order[0] }, 402);
    edit(reorder, order, { order[0], order[1], aID }, 402);
    edit(update, order, { order[0], order[0] }, 402);
    edit(update, order, { aID }, 402);
    EXPECT_EQ(readBytes(path), original);

    const auto playlistFile = database->findObjectByPath(path, "");
    ASSERT_TRUE(playlistFile);
    const auto views = database->getRefObjects(playlistFile->getID(), CdsEntryType::VirtualContainer);
    const auto view = std::find_if(views.begin(), views.end(), [&](int id) { return std::to_string(id) != playlist; });
    ASSERT_NE(view, views.end());
    const auto virtualPlaylist = std::to_string(*view);
    const auto virtualEntries = occurrences(virtualPlaylist);
    ASSERT_EQ(virtualEntries.size(), entries.size());
    edit(reorder, order, { order[1], order[2], order[0] }, 501);
    edit(update, order, { order[1], order[2] }, 501);
    edit(update, order, { order[1], order[0] }, 501);
    EXPECT_EQ(readBytes(path), original);
    EXPECT_EQ(occurrences(playlist), entries);
    EXPECT_EQ(occurrences(virtualPlaylist), virtualEntries);

    edit(reorder, order, desired);
    const auto revised = header + third + first + second;
    EXPECT_EQ(readBytes(path), revised);
    edit(reorder, order, { order[2], order[1], order[0] }, 800);
    edit(update, order, {}, 800);
    EXPECT_EQ(readBytes(path), revised);
    const std::vector expectedEntries { entries[2], entries[0], entries[1] };
    EXPECT_EQ(occurrences(playlist), expectedEntries);

    action(UPNP_ACTION_DESTROY_OBJECT, { { UPNP_ARG_OBJECT_ID, aID } }, 711);
    const auto reorderedView = occurrences(virtualPlaylist);
    ASSERT_EQ(reorderedView.size(), entries.size());
    EXPECT_STREQ(browse(virtualPlaylist, true).document_element().child("container").attribute("restricted").value(), "0");
    EXPECT_STREQ(browse(reorderedView.front().first, true).document_element().child("item").attribute("restricted").value(), "0");
    const auto item = browse(order[0], true);
    EXPECT_STREQ(item.document_element().child("item").attribute("restricted").value(), "0");
    edit(reorder, desired, order);
    edit(update, order, { order[2], order[1] });
    EXPECT_EQ(readBytes(path), header + third + second);
    EXPECT_EQ(occurrences(playlist), (std::vector { entries[2], entries[1] }));
    action(UPNP_ACTION_DESTROY_OBJECT, { { UPNP_ARG_OBJECT_ID, order[0] } }, 701);
    const auto remaining = occurrences(virtualPlaylist);
    ASSERT_EQ(remaining.size(), 2U);
    action(UPNP_ACTION_DESTROY_OBJECT, { { UPNP_ARG_OBJECT_ID, remaining.front().first } });
    EXPECT_EQ(readBytes(path), header + second);
    EXPECT_EQ(occurrences(playlist), (std::vector { entries[1] }));
    edit(update, { order[1] }, {});
    EXPECT_EQ(readBytes(path), header);
    EXPECT_TRUE(occurrences(playlist).empty());
    EXPECT_EQ(namedPlaylists(parent, "two"), playlists);
    edit(update, {}, {});
    const std::vector<std::string> tracks { aID, bID, aID, aID, bID, bID };
    edit(batch, {}, tracks);
    const auto added = occurrences(playlist);
    ASSERT_EQ(added.size(), tracks.size());
    std::vector<std::string> addedIDs;
    for (const auto& [id, ref] : added) {
        EXPECT_EQ(ref, tracks[addedIDs.size()]);
        EXPECT_EQ(std::count(addedIDs.begin(), addedIDs.end(), id), 0);
        addedIDs.push_back(id);
    }
    edit(batch, {}, tracks, 800);
    EXPECT_EQ(occurrences(playlist), added);
    edit(batch, addedIDs, { bID, aID });
    EXPECT_EQ(readBytes(path), header + "a.wav\nb.wav\na.wav\na.wav\nb.wav\nb.wav\nb.wav\na.wav\n");
    EXPECT_EQ(readBytes(a), audioA);
    EXPECT_EQ(readBytes(b), audioB);
    action(UPNP_ACTION_DESTROY_OBJECT, { { UPNP_ARG_OBJECT_ID, playlist } });
    EXPECT_FALSE(fs::exists(path));
    EXPECT_TRUE(namedPlaylists(parent, "two").empty());
    EXPECT_EQ(readBytes(a), audioA);
    EXPECT_EQ(readBytes(b), audioB);
}
