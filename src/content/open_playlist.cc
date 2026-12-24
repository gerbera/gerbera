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

/// @file content/open_playlist.cc

#include "open_playlist.h"

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <system_error>
#include <unistd.h>
#include <utility>

// Traversing an ancestor requires search permission, even when it cannot be listed.
#if defined(O_SEARCH)
constexpr int directoryAccess = O_SEARCH;
#elif defined(O_PATH)
constexpr int directoryAccess = O_PATH;
#else
constexpr int directoryAccess = O_RDONLY;
#endif
constexpr int directoryFlags = directoryAccess | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;

PlaylistDescriptor::PlaylistDescriptor(int fd)
    : fd(fd)
{
    if (fd < 0)
        throw std::system_error(errno, std::generic_category(), "Open writable playlist path");
}

PlaylistDescriptor::PlaylistDescriptor(const fs::path& directory)
    : PlaylistDescriptor(::open("/", directoryFlags))
{
    // Anchor each component to its opened parent so a symlink cannot redirect the write.
    for (const auto& component : directory.relative_path()) {
        if (component.empty() || component == ".")
            continue;
        if (component == ".." || component.native().find('\0') != std::string::npos)
            throw std::system_error(std::make_error_code(std::errc::permission_denied), "Invalid playlist directory");
        PlaylistDescriptor child(fd, component);
        std::swap(fd, child.fd);
    }
}

PlaylistDescriptor::PlaylistDescriptor(int parent, const fs::path& name)
    : PlaylistDescriptor(::openat(parent, name.c_str(), directoryFlags))
{
}

PlaylistDescriptor::~PlaylistDescriptor()
{
    ::close(fd);
}

[[noreturn]] void OpenPlaylist::changed()
{
    throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again), "Playlist changed; browse it again");
}

OpenPlaylist::OpenPlaylist(const fs::path& playlist, int flags)
    : path(playlist)
    , parent(playlist.parent_path())
    , name(playlist.filename())
    , file(::openat(parent.fd, name.c_str(), flags | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0666))
    , created(flags & O_EXCL)
{
    if (::fstat(file.fd, &original) < 0)
        throw std::system_error(errno, std::generic_category(), "Stat writable playlist");
    if (!S_ISREG(original.st_mode) || original.st_nlink != 1)
        throw std::system_error(std::make_error_code(std::errc::permission_denied), "Expected a regular playlist file with a single link");
}

bool OpenPlaylist::matches(off_t size, int directory) const
{
    struct stat current { };
    return ::fstatat(directory, name.c_str(), &current, AT_SYMLINK_NOFOLLOW) == 0
        && current.st_dev == original.st_dev && current.st_ino == original.st_ino
        && current.st_nlink == 1 && current.st_size == size;
}

bool OpenPlaylist::sameFile(const OpenPlaylist& other) const
{
    return original.st_dev == other.original.st_dev && original.st_ino == other.original.st_ino;
}

std::string OpenPlaylist::read(std::size_t size) const
{
    std::string data(size, '\0');
    std::size_t offset = 0;
    while (offset < data.size()) {
        auto n = ::pread(file.fd, data.data() + offset, data.size() - offset, offset);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            throw std::system_error(errno, std::generic_category(), "Read playlist");
        if (!n)
            throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again), "Playlist shortened during read");
        offset += n;
    }
    return data;
}

bool OpenPlaylist::matches(const std::string& data) const
{
    return matches(static_cast<off_t>(data.size())) && read(data.size()) == data;
}

void OpenPlaylist::verify(const std::string& data) const
{
    // The importer reopens the path, so also check that its ancestors still lead to this file.
    if (!matches(static_cast<off_t>(data.size()), PlaylistDescriptor(path.parent_path()).fd) || !matches(data))
        changed();
}

void OpenPlaylist::remove() const
{
    if (::unlinkat(parent.fd, name.c_str(), 0) < 0)
        throw std::system_error(errno, std::generic_category(), "Remove writable playlist");
}

void OpenPlaylist::rewrite(const std::string& before, const std::string& revised,
    const WritablePlaylist::OnWrite& onWrite, const std::function<void()>& commit) const
{
    std::size_t written = 0;
    auto length = size();
    try {
        verify(before);
        if (before != revised)
            overwrite(before, revised, written, length);
        verify(revised);
        if (onWrite)
            onWrite(path);
        verify(revised);
        if (commit)
            commit();
    } catch (...) {
        // A failed write may have replaced only a prefix, or already truncated the file.
        if (created || written || length != size()) {
            auto partial = before.substr(0, length);
            partial.replace(0, written, revised, 0, written);
            if (matches(partial)) {
                if (created) {
                    remove();
                } else {
                    std::size_t restored = 0;
                    overwrite(partial, before, restored, length);
                }
            }
        }
        throw;
    }
}

void OpenPlaylist::overwrite(const std::string& before, const std::string& bytes, std::size_t& completed, off_t& length) const
{
    // Appends need only write the new suffix. Keep the actual length for rollback after a short write.
    const bool appending = bytes.size() > before.size() && bytes.compare(0, before.size(), before) == 0;
    auto offset = appending ? before.size() : completed;
    while (offset < bytes.size()) {
        auto n = ::pwrite(file.fd, bytes.data() + offset, bytes.size() - offset, offset);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            throw std::system_error(n < 0 ? errno : EIO, std::generic_category(), "Write playlist entries");
        offset += n;
        completed = offset;
        length = std::max(length, static_cast<off_t>(completed));
    }
    const auto newSize = static_cast<off_t>(bytes.size());
    if (newSize < length) {
        // Validate the untouched suffix before discarding it, including any external append.
        if (!matches(bytes + before.substr(bytes.size())))
            changed();
        if (::ftruncate(file.fd, newSize) < 0)
            throw std::system_error(errno, std::generic_category(), "Resize playlist");
        length = newSize;
    }
    if (::fsync(file.fd) < 0)
        throw std::system_error(errno, std::generic_category(), "Flush playlist entries");
}
