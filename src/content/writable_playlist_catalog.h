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

class CdsObject;
class Config;
class Database;

/// @brief Coordinates writable playlist views with their indexed files and configured directories.
class WritablePlaylistCatalog {
public:
    WritablePlaylistCatalog(std::shared_ptr<Config> config, std::shared_ptr<Database> database);

    bool isEnabled() const;
    bool canEditFile(const fs::path& path) const;
    enum class DirectoryPermission { None,
        Playlists,
        FoldersAndPlaylists };
    DirectoryPermission creationPermission(const CdsObject& object) const;
    bool isRoot(const CdsObject& object, bool folder = false) const;
    bool needsLayoutRefresh(const CdsObject& file) const;
    std::optional<int> reconcileContainer(const CdsObject& file) const;
    /// @brief Resolve a writable playlist view to its indexed M3U8 file.
    std::shared_ptr<CdsObject> source(const CdsObject& container) const;
    /// @brief Identify the containing playlist of a local media occurrence.
    std::shared_ptr<CdsObject> occurrenceParent(const CdsObject& item) const;
    /// @brief Look up the playlist view linked to a physical file.
    std::shared_ptr<CdsObject> findContainer(int fileID) const;

private:
    DirectoryPermission directoryPermission(const fs::path& directory, const CdsObject* object = nullptr) const;
    bool isImportedDirectory(const CdsObject& object) const;

    std::shared_ptr<Config> config;
    std::shared_ptr<Database> database;
};

#endif
