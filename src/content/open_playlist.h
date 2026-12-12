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

/// @file content/open_playlist.h

#ifndef GERBERA_OPEN_PLAYLIST_H
#define GERBERA_OPEN_PLAYLIST_H

#include "writable_playlist.h"

#include <sys/stat.h>

/// @brief Keep a file or directory descriptor open during a playlist operation.
class PlaylistDescriptor {
public:
    explicit PlaylistDescriptor(int fd);
    explicit PlaylistDescriptor(const fs::path& directory);
    PlaylistDescriptor(int parent, const fs::path& name);
    ~PlaylistDescriptor();
    PlaylistDescriptor(const PlaylistDescriptor&) = delete;
    PlaylistDescriptor& operator=(const PlaylistDescriptor&) = delete;

    int fd;
};

/// @brief Hold the directory and checked playlist open throughout a ContentDirectory mutation.
class OpenPlaylist {
public:
    OpenPlaylist(const fs::path& playlist, int flags);

    int fd() const { return file.fd; }
    off_t size() const { return original.st_size; }
    bool matches(off_t size) const { return matches(size, parent.fd); }
    bool sameFile(const OpenPlaylist& other) const;
    std::string read(std::size_t size) const;
    void verify(const std::string& data) const;
    void remove() const;
    void rewrite(const std::string& before, const std::string& revised,
        const WritablePlaylist::OnWrite& onWrite, const std::function<void()>& commit = {}) const;
    [[noreturn]] static void changed();

private:
    bool matches(off_t size, int directory) const;
    bool matches(const std::string& data) const;
    /// @brief Track completed bytes so a short write can be undone without overwriting an outside edit.
    void overwrite(const std::string& before, const std::string& bytes, std::size_t& completed, off_t& length) const;

    fs::path path;
    PlaylistDescriptor parent;
    fs::path name;
    PlaylistDescriptor file;
    bool created;
    struct stat original { };
};

#endif // GERBERA_OPEN_PLAYLIST_H
