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

/// @file content/writable_playlist_catalog.cc

#include "writable_playlist_catalog.h"

#ifdef HAVE_JS
#include "cds/cds_container.h"
#include "cds/cds_item.h"
#include "config/config.h"
#include "config/config_val.h"
#include "config/result/autoscan.h"
#include "content/autoscan_setting.h"
#include "content/content_manager.h"
#include "content/import_service.h"
#include "content/update_manager.h"
#include "content/writable_playlist.h"
#include "database/database.h"
#include "database/db_param.h"
#include "exceptions.h"
#include "web/session_manager.h"

#include <algorithm>
#include <stdexcept>
#include <system_error>
#include <unordered_map>

// Virtual layout paths begin with '/'. This key follows the source when it is renamed.
static std::string containerKey(int fileID)
{
    return fmt::format("playlist:{}", fileID);
}

enum class DirectoryPermission { None,
    Explicit,
    All };

static DirectoryPermission directoryPermission(const Config& config, const fs::path& directory)
{
    if (!directory.is_absolute())
        return DirectoryPermission::None;
    auto permission = DirectoryPermission::None;
    for (const auto& path : config.getArrayOption(ConfigVal::IMPORT_PLAYLISTS_WRITABLE_DIRECTORIES)) {
        if (path == "*")
            permission = DirectoryPermission::All;
        // Ignore a trailing directory separator when matching an explicit path.
        else if ((fs::path(path) / "") == (directory / ""))
            return DirectoryPermission::Explicit;
    }
    return permission;
}

bool WritablePlaylist::isRoot(const std::shared_ptr<Config>& config, const std::shared_ptr<CdsObject>& object, const std::shared_ptr<Database>& database)
{
    if (!object || object->getEntryType() != CdsEntryType::Directory)
        return false;
    const auto& directory = object->getLocation();
    const auto permission = directoryPermission(*config, directory);
    if (permission != DirectoryPermission::All)
        return permission == DirectoryPermission::Explicit;
    // PC Directory also contains filesystem ancestors created solely for navigation.
    for (auto mode : {
             ConfigVal::IMPORT_AUTOSCAN_MANUAL_LIST,
             ConfigVal::IMPORT_AUTOSCAN_TIMED_LIST,
#ifdef HAVE_INOTIFY
             ConfigVal::IMPORT_AUTOSCAN_INOTIFY_LIST,
#endif
         }) {
        for (const auto& scan : config->getAutoscanListOption(mode)) {
            if (directory == scan->getLocation() || (scan->getRecursive() && isSubDir(directory, scan->getLocation())))
                return true;
        }
    }
    std::unordered_set<int> files;
    database->getObjects(object->getID(), true, files, false, INVALID_OBJECT_ID);
    if (!files.empty())
        return true;
    for (int ancestor : database->getPathIDs(object->getID())) {
        auto scan = database->getAutoscanDirectory(ancestor);
        if (scan && (ancestor == object->getID() || scan->getRecursive()))
            return true;
    }
    return false;
}

static bool isM3u8File(const CdsObject& object)
{
    const auto& path = object.getLocation();
    return object.getEntryType() == CdsEntryType::File && static_cast<const CdsItem&>(object).getMimeType() == MIME_TYPE_MPEGURL
        && WritablePlaylist::isPlaylistPath(path.parent_path(), path);
}

static bool canEditFile(const Config& config, const fs::path& path)
{
    if (directoryPermission(config, path.parent_path()) == DirectoryPermission::None)
        return false;
    std::error_code ec;
    return fs::is_regular_file(fs::symlink_status(path, ec)) && fs::hard_link_count(path, ec) == 1;
}

std::shared_ptr<CdsObject> WritablePlaylist::source(const std::shared_ptr<Config>& config, const std::shared_ptr<CdsObject>& container, const std::shared_ptr<Database>& database)
{
    if (!container || !container->isSubClass(UPNP_CLASS_PLAYLIST_CONTAINER)
        || !container->hasFlag(ObjectFlag::PlaylistReference) || container->getRefID() <= CDS_ID_ROOT
        || container->getLocation() != containerKey(container->getRefID()))
        return {};
    try {
        auto file = database->loadObject(container->getRefID());
        return file->getParentID() == container->getParentID() && isM3u8File(*file) && canEditFile(*config, file->getLocation()) ? file : nullptr;
    } catch (const ObjectNotFoundException&) {
        return {};
    }
}

std::optional<int> WritablePlaylist::reconcileContainer(const std::shared_ptr<Config>& config, const std::shared_ptr<CdsObject>& file, const std::shared_ptr<Database>& database)
{
    const auto key = containerKey(file->getID());
    auto existing = database->findObjectByPath(key, UNUSED_CLIENT_GROUP, DbFileType::Virtual);
    if (!isM3u8File(*file) || !canEditFile(*config, file->getLocation())) {
        if (existing)
            database->removeObject(existing->getID(), "", false);
        return {};
    }
    const auto title = file->getLocation().stem().string();
    if (existing) {
        if (existing->getParentID() != file->getParentID() || existing->getTitle() != title) {
            existing->setTitle(title);
            existing->setSortKey(title);
            existing->setParentID(file->getParentID());
            database->updateObject(existing, nullptr);
        }
        return existing->getID();
    }
    auto container = std::make_shared<CdsContainer>(title, UPNP_CLASS_PLAYLIST_CONTAINER);
    container->setVirtual(true);
    container->setRefID(file->getID());
    container->setFlag(ObjectFlag::PlaylistReference);
    container->setFlag(ObjectFlag::PersistentContainer);
    container->setMTime(file->getMTime());
    int id = INVALID_OBJECT_ID;
    database->addContainer(file->getParentID(), key, container, &id);
    return id;
}

bool WritablePlaylist::needsLayoutRefresh(const std::shared_ptr<Config>& config, const std::shared_ptr<CdsObject>& file, const std::shared_ptr<Database>& database)
{
    if (!isM3u8File(*file))
        return false;
    const auto container = database->findObjectByPath(containerKey(file->getID()), UNUSED_CLIENT_GROUP, DbFileType::Virtual);
    return canEditFile(*config, file->getLocation()) != bool(container);
}

std::shared_ptr<CdsObject> ContentManager::importWritablePlaylist(const fs::path& path)
{
    AutoScanSetting settings;
    settings.adir = findAutoscanDirectory(path);
    settings.mergeOptions(config, path);
    settings.async = false;
    settings.recursive = false;
    settings.refreshExisting = true;
    return addFile(fs::directory_entry(path), settings);
}

std::shared_ptr<CdsObject> ContentManager::createPlaylist(const std::shared_ptr<CdsObject>& parent, const std::string& title)
{
    const auto lock = std::scoped_lock(playlistImportMutex, nameUpdateMutex);
    if (shutdownFlag || !layoutEnabled)
        throw std::runtime_error("Playlist import is unavailable");
    auto root = database->loadObject(parent->getID());
    if (!WritablePlaylist::isRoot(config, root, database))
        throw std::system_error(std::make_error_code(std::errc::permission_denied), "Restricted playlist directory");

    fs::path created;
    std::shared_ptr<CdsObject> container;
    try {
        WritablePlaylist::create(root->getLocation(), title, [&](const fs::path& path) {
            created = path;
            auto file = importWritablePlaylist(path);
            if (file)
                container = database->findObjectByPath(containerKey(file->getID()), UNUSED_CLIENT_GROUP, DbFileType::Virtual);
            if (!container || container->getParentID() != parent->getID())
                throw std::runtime_error("The writable playlist container was not imported");
        });
    } catch (...) {
        // The writer removes its new file before propagating an import failure.
        if (!created.empty() && !fs::exists(created)) {
            if (auto file = database->findObjectByPath(created, UNUSED_CLIENT_GROUP, DbFileType::File))
                removeObject(findAutoscanDirectory(created), file, created, false, false);
        }
        throw;
    }
    update_manager->containerChanged(parent->getID());
    session_manager->containerChangedUI(parent->getID());
    return container;
}

std::shared_ptr<CdsObject> ContentManager::writablePlaylist(const std::shared_ptr<CdsObject>& parent) const
{
    if (shutdownFlag || !layoutEnabled)
        throw std::runtime_error("Playlist import is unavailable");
    auto playlist = WritablePlaylist::source(config, database->loadObject(parent->getID()), database);
    if (!playlist)
        throw std::system_error(std::make_error_code(std::errc::permission_denied), "Restricted playlist");
    return playlist;
}

int ContentManager::appendPlaylistReference(const std::shared_ptr<CdsObject>& parent, const std::shared_ptr<CdsObject>& source)
{
    const auto lock = std::scoped_lock(playlistImportMutex, nameUpdateMutex);
    auto playlist = writablePlaylist(parent);
    auto track = database->loadObject(source->getID());
    if (track->getEntryType() == CdsEntryType::VirtualItem && track->getRefID() > CDS_ID_ROOT)
        track = database->loadObject(track->getRefID());
    if (track->getEntryType() != CdsEntryType::File || !track->isMediaItem()
        || importService->isPlaylistItem(track))
        throw std::invalid_argument("A local media item is required");

    auto references = [&]() {
        std::unordered_set<int> ids;
        database->getObjects(parent->getID(), true, ids, false, track->getID());
        return ids;
    };
    const auto before = references();
    const auto& path = playlist->getLocation();
    int id = INVALID_OBJECT_ID;
    bool imported = false;
    try {
        WritablePlaylist::append(path.parent_path(), path, track->getLocation(), [&](const fs::path& written) {
            imported = true;
            importWritablePlaylist(written);
            auto added = references();
            for (int previous : before)
                added.erase(previous);
            if (added.size() != 1)
                throw std::runtime_error("The appended playlist reference was not imported");
            id = *added.begin();
        });
    } catch (...) {
        if (imported)
            importWritablePlaylist(path);
        throw;
    }
    return id;
}

void ContentManager::reorderPlaylist(const std::shared_ptr<CdsObject>& parent, const std::vector<int>& expected, const std::vector<int>& desired)
{
    const auto lock = std::scoped_lock(playlistImportMutex, nameUpdateMutex);
    const auto playlist = writablePlaylist(parent);
    const auto& path = playlist->getLocation();
    auto browse = BrowseParam(parent, BROWSE_DIRECT_CHILDREN | BROWSE_ITEMS | BROWSE_TRACK_SORT);
    const auto entries = database->browse(browse);
    if (entries.size() != expected.size())
        throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again), "Playlist length changed");

    std::vector<fs::path> locations;
    std::unordered_map<int, std::size_t> positions;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& entry = entries[i];
        if (!entry->isPureItem() || entry->getRefID() <= CDS_ID_ROOT)
            throw std::system_error(std::make_error_code(std::errc::operation_not_supported), "Only indexed local media occurrences can be reordered");
        if (entry->getID() != expected[i] || std::static_pointer_cast<CdsItem>(entry)->getTrackNumber() != static_cast<int>(i + 1))
            throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again), "Playlist order changed");
        locations.push_back(entry->getLocation());
        positions.emplace(entry->getID(), i);
    }
    std::vector<std::size_t> order;
    for (int id : desired) {
        auto position = positions.find(id);
        if (position == positions.end())
            throw std::invalid_argument("Unknown or repeated playlist entry");
        order.push_back(position->second);
        positions.erase(position);
    }
    if (!positions.empty())
        throw std::invalid_argument("Incomplete playlist order");

    // Preserve each occurrence ID, including repeated references to the same track.
    auto setPosition = [&](std::size_t index, std::size_t position) {
        auto entry = std::static_pointer_cast<CdsItem>(entries[index]);
        auto number = static_cast<int>(position + 1);
        if (entry->getTrackNumber() != number) {
            entry->setTrackNumber(number);
            database->updateObject(entry, nullptr);
        }
    };
    bool published = false;
    try {
        WritablePlaylist::reorder(path, locations, order, [&](const fs::path& written) {
            if (expected == desired)
                return;
            published = true;
            for (std::size_t i = 0; i < order.size(); ++i)
                setPosition(order[i], i);
            importWritablePlaylist(written);
            const auto imported = database->browse(browse);
            if (imported.size() != desired.size() || !std::equal(imported.begin(), imported.end(), desired.begin(), [](const auto& entry, int id) { return entry->getID() == id; }))
                throw std::runtime_error("Reordered playlist could not be imported");
        });
    } catch (...) {
        // Reconcile from the surviving file after a failed synchronous catalog update.
        if (published) {
            for (std::size_t i = 0; i < entries.size(); ++i)
                setPosition(i, i);
            importWritablePlaylist(path);
        }
        throw;
    }
    if (expected != desired) {
        update_manager->containerChanged(parent->getID());
        session_manager->containerChangedUI(parent->getID());
    }
}

void ContentManager::destroyPlaylist(const std::shared_ptr<CdsObject>& parent)
{
    const auto lock = std::scoped_lock(playlistImportMutex, nameUpdateMutex);
    const auto playlist = writablePlaylist(parent);
    const auto& path = playlist->getLocation();
    bool removed = false;
    try {
        WritablePlaylist::remove(path, [&](const fs::path& deleted) {
            removed = true;
            removeObject(findAutoscanDirectory(deleted), playlist, deleted, false, false);
        });
    } catch (...) {
        if (removed && canEditFile(*config, path))
            importWritablePlaylist(path);
        throw;
    }
}
#endif
