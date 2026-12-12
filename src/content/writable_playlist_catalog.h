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

/// @file content/writable_playlist_catalog.h

#ifndef __WRITABLE_PLAYLIST_CATALOG_H__
#define __WRITABLE_PLAYLIST_CATALOG_H__

#include "util/grb_fs.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

class AutoscanList;
class CdsObject;
class Config;
class Database;

enum class PlaylistDirectoryPermission {
    None,
    Playlists,
    FoldersAndPlaylists,
};

/// @brief Coordinates writable playlist views with their indexed files and configured directories.
class WritablePlaylistCatalog {
public:
    WritablePlaylistCatalog(std::shared_ptr<Config> config, std::shared_ptr<Database> database);

    /// @brief Observe the live scan roots owned by ContentManager.
    void setAutoscanList(const std::shared_ptr<AutoscanList>& list) { autoscanList = list; }

    bool isEnabled() const;
    bool canEditFile(const fs::path& path) const;
    PlaylistDirectoryPermission creationPermission(const std::shared_ptr<CdsObject>& object) const;
    bool isRoot(const std::shared_ptr<CdsObject>& object, bool folder = false) const;
    bool needsLayoutRefresh(const std::shared_ptr<CdsObject>& file) const;
    std::optional<int> reconcileContainer(const std::shared_ptr<CdsObject>& file) const;
    /// @brief Keep each writable file's layout views separate even for identical titles.
    std::string layoutKey(const std::shared_ptr<CdsObject>& container, const std::string& path) const;
    /// @brief Resolve a writable playlist view to its indexed M3U8 file.
    std::shared_ptr<CdsObject> source(const std::shared_ptr<CdsObject>& container) const;
    /// @brief Identify the containing playlist of a local media occurrence.
    std::shared_ptr<CdsObject> occurrenceParent(const std::shared_ptr<CdsObject>& item) const;
    /// @brief Look up the playlist view linked to a physical file.
    std::shared_ptr<CdsObject> findContainer(int fileID) const;

private:
    static std::string containerKey(int fileID, const std::string& path = {});
    static bool isM3u8File(const std::shared_ptr<CdsObject>& object);
    static bool isLinkedView(const std::shared_ptr<CdsObject>& container);
    std::vector<std::shared_ptr<CdsObject>> legacyViews(int fileID) const;
    PlaylistDirectoryPermission directoryPermission(const fs::path& directory, const std::shared_ptr<CdsObject>& object = {}) const;
    bool isImportedDirectory(const std::shared_ptr<CdsObject>& object) const;

    std::shared_ptr<Config> config;
    std::shared_ptr<Database> database;
    std::weak_ptr<const AutoscanList> autoscanList;
};

#endif
