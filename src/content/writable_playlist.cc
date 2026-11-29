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

/// @file content/writable_playlist.cc

#include "writable_playlist.h" // API

#include "util/tools.h"

#include <cctype>
#include <cerrno>
#include <fcntl.h>
#include <mutex>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace {
// Traversing an ancestor requires search permission, even when it cannot be listed.
#if defined(O_SEARCH)
constexpr int directoryAccess = O_SEARCH;
#elif defined(O_PATH)
constexpr int directoryAccess = O_PATH;
#else
constexpr int directoryAccess = O_RDONLY;
#endif
constexpr int directoryFlags = directoryAccess | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
std::mutex playlistMutex;

class Descriptor {
public:
    explicit Descriptor(int fd)
        : fd(fd)
    {
        if (fd < 0)
            throw std::system_error(errno, std::generic_category(), "Open writable playlist path");
    }

    explicit Descriptor(const fs::path& directory)
        : Descriptor(::open("/", directoryFlags))
    {
        // Anchor each component to its opened parent so a symlink cannot redirect the write.
        for (const auto& component : directory.relative_path()) {
            if (component.empty() || component == ".")
                continue;
            if (component == ".." || component.native().find('\0') != std::string::npos)
                throw std::system_error(std::make_error_code(std::errc::permission_denied), "Invalid playlist directory");
            Descriptor child(::openat(fd, component.c_str(), directoryFlags));
            std::swap(fd, child.fd);
        }
    }

    ~Descriptor()
    {
        ::close(fd);
    }
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;

    int fd;
};

bool validLine(const std::string& text)
{
    return !text.empty() && text.find_first_of("\r\n\0", 0, 3) == std::string::npos && isUtf8(text);
}

void writePlaylist(const fs::path& directory, const fs::path& playlist, std::string data,
    bool create, const WritablePlaylist::OnWrite& onWrite)
{
    const auto name = playlist.filename();
    if (!WritablePlaylist::isPlaylistPath(directory, playlist))
        throw std::system_error(std::make_error_code(std::errc::permission_denied), "Expected an M3U8 in the writable playlist directory");

    const std::lock_guard lock(playlistMutex);
    Descriptor parent(directory);
    Descriptor file(::openat(parent.fd, name.c_str(), O_RDWR | O_APPEND | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC | (create ? O_CREAT | O_EXCL : 0), 0666));
    struct stat original { };
    if (::fstat(file.fd, &original) < 0)
        throw std::system_error(errno, std::generic_category(), "Stat writable playlist");
    if (!S_ISREG(original.st_mode) || original.st_nlink != 1)
        throw std::system_error(std::make_error_code(std::errc::permission_denied), "Expected a regular playlist file with a single link");

    if (!create && original.st_size) {
        GrbFile(playlist, file.fd).setTextCharset(TextFileCharset::Utf8);
        char last {};
        if (::pread(file.fd, &last, 1, original.st_size - 1) != 1)
            throw std::system_error(std::make_error_code(std::errc::io_error), "Read last playlist byte");
        if (last != '\n')
            data.insert(0, 1, '\n');
    }

    auto matchesOriginal = [&](off_t size) {
        struct stat current { };
        return ::fstatat(parent.fd, name.c_str(), &current, AT_SYMLINK_NOFOLLOW) == 0
            && current.st_dev == original.st_dev && current.st_ino == original.st_ino
            && current.st_nlink == 1 && current.st_size == size;
    };
    ssize_t written = 0;
    try {
        if (!matchesOriginal(original.st_size))
            throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again), "Playlist changed during validation");
        written = ::write(file.fd, data.data(), data.size());
        if (written < 0)
            throw std::system_error(errno, std::generic_category(), "Write playlist");
        if (static_cast<std::size_t>(written) != data.size())
            throw std::system_error(std::make_error_code(std::errc::io_error), "Incomplete playlist write");
        if (::fsync(file.fd) < 0)
            throw std::system_error(errno, std::generic_category(), "Flush playlist");
        if (onWrite)
            onWrite(playlist);
    } catch (...) {
        // Do not remove a replacement or discard another writer's appended bytes.
        if (matchesOriginal(original.st_size + (written > 0 ? written : 0))) {
            if (create) {
                if (::unlinkat(parent.fd, name.c_str(), 0) < 0)
                    throw std::system_error(errno, std::generic_category(), "Remove failed playlist creation");
            } else if (written > 0 && (::ftruncate(file.fd, original.st_size) < 0 || ::fsync(file.fd) < 0)) {
                throw std::system_error(errno, std::generic_category(), "Restore original playlist length");
            }
        }
        throw;
    }
}
} // namespace

bool WritablePlaylist::isPlaylistPath(const fs::path& directory, const fs::path& playlist)
{
    const auto name = playlist.filename();
    return directory.is_absolute() && directory / name == playlist
        && validLine(name.string()) && toLower(name.extension().string()) == ".m3u8";
}

fs::path WritablePlaylist::pathForTitle(const fs::path& directory, const std::string& title)
{
    if (!validLine(title) || title.front() == '.' || title.find_first_of("/\\") != std::string::npos || trimString(title) != title)
        throw std::system_error(std::make_error_code(std::errc::invalid_argument), "Invalid playlist title");
    return directory / (title + ".m3u8");
}

fs::path WritablePlaylist::create(const fs::path& directory, const std::string& title, const OnWrite& onWrite)
{
    const auto playlist = pathForTitle(directory, title);
    writePlaylist(directory, playlist, "#EXTM3U\n", true, onWrite);
    return playlist;
}

void WritablePlaylist::append(const fs::path& directory, const fs::path& playlist, const fs::path& localSource, const OnWrite& onWrite)
{
    std::error_code ec;
    if (!localSource.is_absolute() || !validLine(localSource.string()) || !isRegularFile(localSource, ec) || fs::canonical(localSource) != localSource || localSource == playlist)
        throw std::system_error(std::make_error_code(std::errc::invalid_argument), "Expected an indexed local media file");
    auto line = localSource.lexically_relative(directory).generic_string();
    if (line.empty() || std::isspace(static_cast<unsigned char>(line.back())))
        throw std::system_error(std::make_error_code(std::errc::invalid_argument), "Unrepresentable M3U8 media path");
    if (line.front() == '#' || std::isspace(static_cast<unsigned char>(line.front())) || line.compare(0, 3, "\xef\xbb\xbf") == 0)
        line.insert(0, "./");
    line += '\n';
    writePlaylist(directory, playlist, std::move(line), false, onWrite);
}
