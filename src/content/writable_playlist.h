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

/// @file content/writable_playlist.h

#ifndef GERBERA_WRITABLE_PLAYLIST_H
#define GERBERA_WRITABLE_PLAYLIST_H

#include "util/grb_fs.h"

#include <functional>
#include <string>
#include <vector>

namespace WritablePlaylist {
/// @brief The callback can import the published file. An exception rolls back the write.
using OnWrite = std::function<void(const fs::path&)>;
/// @brief Check the filename and direct parent of an M3U8.
bool isPlaylistPath(const fs::path& directory, const fs::path& playlist);
/// @brief Map a single playlist title to its destination filename.
fs::path pathForTitle(const fs::path& directory, const std::string& title);
/// @brief Create an empty playlist without overwriting an existing file.
fs::path create(const fs::path& directory, const std::string& title, const OnWrite& onWrite = {});
/// @brief Append a local media path as one UTF-8 playlist entry.
void append(const fs::path& directory, const fs::path& playlist, const fs::path& localSource, const OnWrite& onWrite = {});
/// @brief Reorder complete M3U8 entries after matching their indexed source paths.
void reorder(const fs::path& playlist, const std::vector<fs::path>& expected,
    const std::vector<std::size_t>& order, const OnWrite& onWrite = {});
/// @brief Remove the checked M3U8 after its catalog entries have been removed successfully.
void remove(const fs::path& playlist, const OnWrite& beforeUnlink = {});
}

#endif // GERBERA_WRITABLE_PLAYLIST_H
