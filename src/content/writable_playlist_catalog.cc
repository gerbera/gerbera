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
#include "content/writable_playlist.h"
#include "database/database.h"
#include "exceptions.h"

#include <system_error>
#include <utility>

// Virtual layout paths begin with '/'. This key follows the source when it is renamed.
static std::string containerKey(int fileID)
{
    return fmt::format("playlist:{}", fileID);
}

WritablePlaylistCatalog::WritablePlaylistCatalog(std::shared_ptr<Config> config, std::shared_ptr<Database> database)
    : config(std::move(config))
    , database(std::move(database))
{
}

bool WritablePlaylistCatalog::isEnabled() const
{
    return !config->getDictionaryOption(ConfigVal::IMPORT_PLAYLISTS_WRITABLE_DIRECTORIES).empty();
}

WritablePlaylistCatalog::DirectoryPermission WritablePlaylistCatalog::directoryPermission(const fs::path& directory, const CdsObject* object) const
{
    if (!directory.is_absolute())
        return DirectoryPermission::None;
    auto permission = DirectoryPermission::None;
    const auto grants = config->getDictionaryOption(ConfigVal::IMPORT_PLAYLISTS_WRITABLE_DIRECTORIES);
    for (const auto& [path, recursive] : grants) {
        if (path == "*")
            continue;
        const fs::path grant(path);
        if (recursive == "yes" && (grant == directory.root_path() || isSubDir(directory, grant))) {
            permission = DirectoryPermission::FoldersAndPlaylists;
            break;
        }
        if ((directory / "") == (grant / ""))
            permission = DirectoryPermission::Playlists;
    }
    if (permission != DirectoryPermission::FoldersAndPlaylists && grants.count("*") && (!object || isImportedDirectory(*object)))
        permission = DirectoryPermission::FoldersAndPlaylists;
    if (permission != DirectoryPermission::None) {
        std::error_code ec;
        const auto physical = fs::canonical(directory, ec);
        if (ec || (physical / "") != (directory / ""))
            return DirectoryPermission::None;
    }
    return permission;
}

bool WritablePlaylistCatalog::isRoot(const CdsObject& object, bool folder) const
{
    const auto permission = creationPermission(object);
    return folder ? permission == DirectoryPermission::FoldersAndPlaylists : permission != DirectoryPermission::None;
}

WritablePlaylistCatalog::DirectoryPermission WritablePlaylistCatalog::creationPermission(const CdsObject& object) const
{
    return object.getEntryType() == CdsEntryType::Directory ? directoryPermission(object.getLocation(), &object) : DirectoryPermission::None;
}

bool WritablePlaylistCatalog::isImportedDirectory(const CdsObject& object) const
{
    const auto& directory = object.getLocation();
    if (object.getSource() == ObjectSource::User && object.getClass() == UPNP_CLASS_CONTAINER_FOLDER)
        return true;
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
    database->getObjects(object.getID(), true, files, false, INVALID_OBJECT_ID);
    if (!files.empty())
        return true;
    for (int ancestor : database->getPathIDs(object.getID())) {
        auto scan = database->getAutoscanDirectory(ancestor);
        if (scan && (ancestor == object.getID() || scan->getRecursive()))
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

bool WritablePlaylistCatalog::canEditFile(const fs::path& path) const
{
    if (directoryPermission(path.parent_path()) == DirectoryPermission::None)
        return false;
    std::error_code ec;
    return fs::is_regular_file(fs::symlink_status(path, ec)) && fs::hard_link_count(path, ec) == 1;
}

std::shared_ptr<CdsObject> WritablePlaylistCatalog::source(const CdsObject& container) const
{
    if (!container.isSubClass(UPNP_CLASS_PLAYLIST_CONTAINER)
        || !container.hasFlag(ObjectFlag::PlaylistReference) || container.getRefID() <= CDS_ID_ROOT
        || container.getLocation() != containerKey(container.getRefID()))
        return {};
    try {
        auto file = database->loadObject(container.getRefID());
        return file->getParentID() == container.getParentID() && isM3u8File(*file) && canEditFile(file->getLocation()) ? file : nullptr;
    } catch (const ObjectNotFoundException&) {
        return {};
    }
}

std::shared_ptr<CdsObject> WritablePlaylistCatalog::occurrenceParent(const CdsObject& item) const
{
    if (item.getEntryType() != CdsEntryType::VirtualItem || item.getRefID() <= CDS_ID_ROOT
        || item.getMetaData(MetadataFields::M_CONTENT_CLASS) != UPNP_CLASS_PLAYLIST_ITEM)
        return {};
    try {
        return database->loadObject(item.getParentID());
    } catch (const ObjectNotFoundException&) {
        return {};
    }
}

std::optional<int> WritablePlaylistCatalog::reconcileContainer(const CdsObject& file) const
{
    auto existing = findContainer(file.getID());
    if (!isM3u8File(file) || !canEditFile(file.getLocation())) {
        if (existing)
            database->removeObject(existing->getID(), "", false);
        return {};
    }
    const auto title = file.getLocation().stem().string();
    if (existing) {
        if (existing->getParentID() != file.getParentID() || existing->getTitle() != title) {
            existing->setTitle(title);
            existing->setSortKey(title);
            existing->setParentID(file.getParentID());
            database->updateObject(existing, nullptr);
        }
        return existing->getID();
    }
    auto container = std::make_shared<CdsContainer>(title, UPNP_CLASS_PLAYLIST_CONTAINER);
    container->setVirtual(true);
    container->setRefID(file.getID());
    container->setFlag(ObjectFlag::PlaylistReference);
    container->setFlag(ObjectFlag::PersistentContainer);
    container->setMTime(file.getMTime());
    int id = INVALID_OBJECT_ID;
    database->addContainer(file.getParentID(), containerKey(file.getID()), container, &id);
    return id;
}

bool WritablePlaylistCatalog::needsLayoutRefresh(const CdsObject& file) const
{
    if (!isM3u8File(file))
        return false;
    return canEditFile(file.getLocation()) != bool(findContainer(file.getID()));
}

std::shared_ptr<CdsObject> WritablePlaylistCatalog::findContainer(int fileID) const
{
    return database->findObjectByPath(containerKey(fileID), UNUSED_CLIENT_GROUP, DbFileType::Virtual);
}
#endif
