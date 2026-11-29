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

#include <memory>
#include <optional>

class CdsObject;
class Config;
class Database;

namespace WritablePlaylist {
/// @brief Whether the physical folder can receive a new playlist.
bool isRoot(const std::shared_ptr<Config>& config, const std::shared_ptr<CdsObject>& object, const std::shared_ptr<Database>& database);
/// @brief Whether a configuration change requires reimporting this unchanged file.
bool needsLayoutRefresh(const std::shared_ptr<Config>& config, const std::shared_ptr<CdsObject>& file, const std::shared_ptr<Database>& database);
/// @brief Maintain the linked playlist container in the source file's physical folder.
std::optional<int> reconcileContainer(const std::shared_ptr<Config>& config, const std::shared_ptr<CdsObject>& file, const std::shared_ptr<Database>& database);
/// @brief Resolve a writable playlist view to its indexed M3U8 file.
std::shared_ptr<CdsObject> source(const std::shared_ptr<Config>& config, const std::shared_ptr<CdsObject>& container, const std::shared_ptr<Database>& database);
}

#endif
