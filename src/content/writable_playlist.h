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

/// @brief One M3U8 file in an authorized directory.
class WritablePlaylist {
public:
    using OnWrite = std::function<void(const fs::path&)>;

    WritablePlaylist(const fs::path& directory, fs::path playlist);
    static bool isPlaylistPath(const fs::path& directory, const fs::path& playlist);
    static fs::path pathForTitle(const fs::path& directory, const std::string& title);

    /// @brief An import callback that throws rolls back the file operation.
    void create(const OnWrite& onWrite = {}) const;
    void append(const fs::path& localSource, const OnWrite& onWrite = {}) const;

private:
    fs::path playlist;
    void write(std::string data, bool create, const OnWrite& onWrite) const;
};

#endif // GERBERA_WRITABLE_PLAYLIST_H
