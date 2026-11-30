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
#include <stdexcept>
#include <string_view>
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

/// @brief Hold the directory and checked playlist open throughout a ContentDirectory mutation.
class PlaylistFile {
public:
    PlaylistFile(const fs::path& directory, const fs::path& playlist, int flags)
        : parent(directory)
        , name(playlist.filename())
        , file(openFile(directory, playlist, flags))
    {
        if (::fstat(file.fd, &original) < 0)
            throw std::system_error(errno, std::generic_category(), "Stat writable playlist");
        if (!S_ISREG(original.st_mode) || original.st_nlink != 1)
            throw std::system_error(std::make_error_code(std::errc::permission_denied), "Expected a regular playlist file with a single link");
    }

    bool matches(off_t size) const
    {
        struct stat current { };
        return ::fstatat(parent.fd, name.c_str(), &current, AT_SYMLINK_NOFOLLOW) == 0
            && current.st_dev == original.st_dev && current.st_ino == original.st_ino
            && current.st_nlink == 1 && current.st_size == size;
    }

    std::string read() const
    {
        std::string data(original.st_size, '\0');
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

    bool matches(const std::string& data) const
    {
        return matches(static_cast<off_t>(data.size())) && read() == data;
    }

    Descriptor parent;
    fs::path name;
    Descriptor file;
    struct stat original { };

private:
    int openFile(const fs::path& directory, const fs::path& playlist, int flags) const
    {
        if (!WritablePlaylist::isPlaylistPath(directory, playlist))
            throw std::system_error(std::make_error_code(std::errc::permission_denied), "Expected an M3U8 in the writable playlist directory");
        return ::openat(parent.fd, name.c_str(), flags | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0666);
    }
};

void writePlaylist(const fs::path& directory, const fs::path& playlist, std::string data,
    bool create, const WritablePlaylist::OnWrite& onWrite)
{
    const std::lock_guard lock(playlistMutex);
    PlaylistFile target(directory, playlist, O_RDWR | O_APPEND | (create ? O_CREAT | O_EXCL : 0));
    const auto& file = target.file;
    const auto& original = target.original;
    if (!create && original.st_size) {
        GrbFile(playlist, file.fd).setTextCharset(TextFileCharset::Utf8);
        char last {};
        if (::pread(file.fd, &last, 1, original.st_size - 1) != 1)
            throw std::system_error(std::make_error_code(std::errc::io_error), "Read last playlist byte");
        if (last != '\n')
            data.insert(0, 1, '\n');
    }

    ssize_t written = 0;
    try {
        if (!target.matches(original.st_size))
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
        if (target.matches(original.st_size + (written > 0 ? written : 0))) {
            if (create) {
                if (::unlinkat(target.parent.fd, target.name.c_str(), 0) < 0)
                    throw std::system_error(errno, std::generic_category(), "Remove failed playlist creation");
            } else if (written > 0 && (::ftruncate(file.fd, original.st_size) < 0 || ::fsync(file.fd) < 0)) {
                throw std::system_error(errno, std::generic_category(), "Restore original playlist length");
            }
        }
        throw;
    }
}

[[noreturn]] void playlistChanged()
{
    throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again), "Playlist changed; browse it again");
}

[[noreturn]] void unsupportedPlaylist()
{
    throw std::system_error(std::make_error_code(std::errc::operation_not_supported), "Cannot reorder this M3U8 format");
}

/// @brief A block comprises the entry's directives and original path, separately from its line ending.
struct EntryBlock {
    std::string_view text;
    std::string_view ending;
};

std::string reorderedEntries(const std::string& data, const fs::path& directory,
    const std::vector<fs::path>& expected, const std::vector<std::size_t>& order)
{
    const std::string_view bytes(data);
    if (expected.size() != order.size())
        throw std::invalid_argument("Incomplete playlist order");
    if (bytes.find('\0') != std::string_view::npos || !isUtf8(data))
        unsupportedPlaylist();

    std::vector<EntryBlock> entries;
    std::size_t start = bytes.substr(0, 3) == "\xef\xbb\xbf" ? 3 : 0;
    auto headerEnd = start;
    bool header = true;
    for (auto pos = start; pos < bytes.size();) {
        auto end = bytes.find('\n', pos);
        auto next = end == std::string_view::npos ? bytes.size() : end + 1;
        auto textEnd = end == std::string_view::npos ? next : end;
        if (end != std::string_view::npos && textEnd > pos && bytes[textEnd - 1] == '\r')
            --textEnd;
        auto line = bytes.substr(pos, textEnd - pos);
        if (line.find('\r') != std::string_view::npos)
            unsupportedPlaylist();
        if (!line.empty() && line.front() == '#') {
            const auto directive = toLower(std::string(line.substr(0, 8)));
            if (directive == "#extinf:")
                header = false;
            else if (startswith(directive, "#ext") && !(header && directive == "#extm3u"))
                unsupportedPlaylist(); // Segment and stream directives cannot be permuted as tracks.
        } else if (!trimString(std::string(line)).empty()) {
            header = false;
            const auto idx = entries.size();
            if (idx >= expected.size())
                playlistChanged();
            const auto path = fs::path(line);
            if (path != expected[idx] && (directory / path).lexically_normal() != expected[idx])
                playlistChanged();
            entries.push_back({ bytes.substr(start, textEnd - start), bytes.substr(textEnd, next - textEnd) });
            start = next;
        }
        if (header)
            headerEnd = start = next;
        pos = next;
    }
    if (entries.size() != expected.size())
        playlistChanged();

    std::string result(bytes.substr(0, headerEnd));
    std::vector<bool> used(order.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        auto idx = order[i];
        if (idx >= entries.size() || used[idx])
            throw std::invalid_argument("Expected a permutation of all playlist entries");
        used[idx] = true;
        result.append(entries[idx].text).append(entries[i].ending);
    }
    result.append(bytes.substr(start));
    return result;
}

/// @brief Track completed bytes so a short write can be undone without overwriting an outside edit.
void overwrite(int fd, std::string_view bytes, std::size_t& completed)
{
    while (completed < bytes.size()) {
        auto n = ::pwrite(fd, bytes.data() + completed, bytes.size() - completed, completed);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            throw std::system_error(n < 0 ? errno : EIO, std::generic_category(), "Write playlist entries");
        completed += n;
    }
    if (::fsync(fd) < 0)
        throw std::system_error(errno, std::generic_category(), "Flush playlist entries");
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

void WritablePlaylist::reorder(const fs::path& playlist, const std::vector<fs::path>& expected,
    const std::vector<std::size_t>& order, const OnWrite& onWrite)
{
    const std::lock_guard lock(playlistMutex);
    PlaylistFile target(playlist.parent_path(), playlist, O_RDWR);
    const auto original = target.read();
    const auto revised = reorderedEntries(original, playlist.parent_path(), expected, order);
    if (!target.matches(original))
        playlistChanged();
    std::size_t written = 0;
    try {
        if (original != revised)
            overwrite(target.file.fd, revised, written);
        if (!target.matches(revised))
            playlistChanged();
        if (onWrite)
            onWrite(playlist);
        if (!target.matches(revised))
            playlistChanged();
    } catch (...) {
        // Only undo our own prefix; another writer may have changed the same inode.
        if (written && target.matches(target.original.st_size)) {
            const auto current = target.read();
            if (current.compare(0, written, revised, 0, written) == 0
                && current.compare(written, std::string::npos, original, written) == 0) {
                std::size_t restored = 0;
                overwrite(target.file.fd, std::string_view(original).substr(0, written), restored);
            }
        }
        throw;
    }
}

void WritablePlaylist::remove(const fs::path& playlist, const OnWrite& beforeUnlink)
{
    const std::lock_guard lock(playlistMutex);
    PlaylistFile target(playlist.parent_path(), playlist, O_RDWR);
    const auto original = target.read();
    if (beforeUnlink)
        beforeUnlink(playlist);
    if (!target.matches(original))
        playlistChanged();
    if (::unlinkat(target.parent.fd, target.name.c_str(), 0) < 0)
        throw std::system_error(errno, std::generic_category(), "Remove writable playlist");
}
