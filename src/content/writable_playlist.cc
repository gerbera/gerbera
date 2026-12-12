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

[[noreturn]] void playlistChanged()
{
    throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again), "Playlist changed; browse it again");
}

/// @brief Hold the directory and checked playlist open throughout a ContentDirectory mutation.
class OpenPlaylist {
public:
    OpenPlaylist(const fs::path& playlist, int flags)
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

    bool matches(off_t size, int directory) const
    {
        struct stat current { };
        return ::fstatat(directory, name.c_str(), &current, AT_SYMLINK_NOFOLLOW) == 0
            && current.st_dev == original.st_dev && current.st_ino == original.st_ino
            && current.st_nlink == 1 && current.st_size == size;
    }

    bool matches(off_t size) const { return matches(size, parent.fd); }

    bool sameFile(const OpenPlaylist& other) const
    {
        return original.st_dev == other.original.st_dev && original.st_ino == other.original.st_ino;
    }

    std::string read(std::size_t size) const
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

    bool matches(const std::string& data) const
    {
        return matches(static_cast<off_t>(data.size())) && read(data.size()) == data;
    }

    void verify(const std::string& data) const
    {
        // The importer reopens the path, so also check that its ancestors still lead to this file.
        if (!matches(static_cast<off_t>(data.size()), Descriptor(path.parent_path()).fd) || !matches(data))
            playlistChanged();
    }

    void remove() const
    {
        if (::unlinkat(parent.fd, name.c_str(), 0) < 0)
            throw std::system_error(errno, std::generic_category(), "Remove writable playlist");
    }

    int fd() const { return file.fd; }
    off_t size() const { return original.st_size; }

    void rewrite(const std::string& before, const std::string& revised,
        const WritablePlaylist::OnWrite& onWrite, const std::function<void()>& commit = {}) const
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

private:
    /// @brief Track completed bytes so a short write can be undone without overwriting an outside edit.
    void overwrite(const std::string& before, const std::string& bytes, std::size_t& completed, off_t& length) const
    {
        while (completed < bytes.size()) {
            auto n = ::pwrite(file.fd, bytes.data() + completed, bytes.size() - completed, completed);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                throw std::system_error(n < 0 ? errno : EIO, std::generic_category(), "Write playlist entries");
            completed += n;
        }
        const auto newSize = static_cast<off_t>(bytes.size());
        if (newSize < length) {
            // Validate the untouched suffix before discarding it, including any external append.
            if (!matches(bytes + before.substr(bytes.size())))
                playlistChanged();
            if (::ftruncate(file.fd, newSize) < 0)
                throw std::system_error(errno, std::generic_category(), "Resize playlist");
            length = newSize;
        }
        if (::fsync(file.fd) < 0)
            throw std::system_error(errno, std::generic_category(), "Flush playlist entries");
    }

    fs::path path;
    Descriptor parent;
    fs::path name;
    Descriptor file;
    bool created;
    struct stat original { };
};

[[noreturn]] void unsupportedPlaylist()
{
    throw std::system_error(std::make_error_code(std::errc::operation_not_supported), "Cannot edit this M3U8 format");
}

/// @brief A block comprises the entry's directives and original path, separately from its line ending.
struct EntryBlock {
    std::string_view text;
    std::string_view ending;
};

} // namespace

WritablePlaylist::WritablePlaylist(const fs::path& directory, fs::path playlist)
    : playlist(std::move(playlist))
{
    if (!isPlaylistPath(directory, this->playlist))
        throw std::system_error(std::make_error_code(std::errc::permission_denied), "Expected an M3U8 in the writable playlist directory");
}

void WritablePlaylist::write(std::string data, bool create, const OnWrite& onWrite) const
{
    const std::lock_guard lock(playlistMutex);
    OpenPlaylist target(playlist, O_RDWR | O_APPEND | (create ? O_CREAT | O_EXCL : 0));
    if (!create && target.size()) {
        GrbFile(playlist, target.fd()).setTextCharset(TextFileCharset::Utf8);
        char last {};
        if (::pread(target.fd(), &last, 1, target.size() - 1) != 1)
            throw std::system_error(std::make_error_code(std::errc::io_error), "Read last playlist byte");
        if (last != '\n')
            data.insert(0, 1, '\n');
    }

    ssize_t written = 0;
    try {
        if (!target.matches(target.size()))
            throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again), "Playlist changed during validation");
        written = ::write(target.fd(), data.data(), data.size());
        if (written < 0)
            throw std::system_error(errno, std::generic_category(), "Write playlist");
        if (static_cast<std::size_t>(written) != data.size())
            throw std::system_error(std::make_error_code(std::errc::io_error), "Incomplete playlist write");
        if (::fsync(target.fd()) < 0)
            throw std::system_error(errno, std::generic_category(), "Flush playlist");
        if (onWrite)
            onWrite(playlist);
    } catch (...) {
        // Do not remove a replacement or discard another writer's appended bytes.
        if (target.matches(target.size() + (written > 0 ? written : 0))) {
            if (create) {
                target.remove();
            } else if (written > 0 && (::ftruncate(target.fd(), target.size()) < 0 || ::fsync(target.fd()) < 0)) {
                throw std::system_error(errno, std::generic_category(), "Restore original playlist length");
            }
        }
        throw;
    }
}

bool WritablePlaylist::isPlaylistPath(const fs::path& directory, const fs::path& playlist)
{
    const auto name = playlist.filename();
    return directory.is_absolute() && directory / name == playlist
        && validLine(name.string()) && toLower(name.extension().string()) == ".m3u8";
}

fs::path WritablePlaylist::pathForTitle(const fs::path& directory, const std::string& title)
{
    auto path = folderPathForTitle(directory, title);
    path += ".m3u8";
    return path;
}

fs::path WritablePlaylist::folderPathForTitle(const fs::path& directory, const std::string& title)
{
    if (!directory.is_absolute() || !validLine(title) || title.front() == '.' || title.find_first_of("/\\") != std::string::npos || trimString(title) != title)
        throw std::system_error(std::make_error_code(std::errc::invalid_argument), "Invalid playlist title");
    return directory / title;
}

void WritablePlaylist::createFolder(const fs::path& path, const OnWrite& onWrite)
{
    const auto directory = path.parent_path();
    const auto name = path.filename();
    folderPathForTitle(directory, name.string());
    const std::lock_guard lock(playlistMutex);
    Descriptor parent(directory);
    if (::mkdirat(parent.fd, name.c_str(), 0777) < 0)
        throw std::system_error(errno, std::generic_category(), "Create playlist directory");
    struct stat created { };
    if (::fstatat(parent.fd, name.c_str(), &created, AT_SYMLINK_NOFOLLOW) < 0)
        throw std::system_error(errno, std::generic_category(), "Stat new playlist directory");
    if (!S_ISDIR(created.st_mode))
        playlistChanged();
    auto matches = [&](int fd) {
        struct stat current { };
        return ::fstatat(fd, name.c_str(), &current, AT_SYMLINK_NOFOLLOW) == 0
            && current.st_dev == created.st_dev && current.st_ino == created.st_ino;
    };
    try {
        // Pin the inode until indexing and path verification have finished.
        Descriptor child(::openat(parent.fd, name.c_str(), directoryFlags));
        if (!matches(Descriptor(directory).fd))
            playlistChanged();
        if (onWrite)
            onWrite(path);
        if (!matches(Descriptor(directory).fd))
            playlistChanged();
    } catch (...) {
        if (matches(parent.fd) && ::unlinkat(parent.fd, name.c_str(), AT_REMOVEDIR) < 0 && errno != ENOENT)
            throw std::system_error(errno, std::generic_category(), "Restore playlist directory after import failure");
        throw;
    }
}

void WritablePlaylist::create(const OnWrite& onWrite) const
{
    write("#EXTM3U\n", true, onWrite);
}

static std::string relativeEntry(const fs::path& localSource, const fs::path& playlist)
{
    std::error_code ec;
    if (!localSource.is_absolute() || !validLine(localSource.string()) || !isRegularFile(localSource, ec) || fs::canonical(localSource) != localSource || localSource == playlist)
        throw std::system_error(std::make_error_code(std::errc::invalid_argument), "Expected an indexed local media file");
    auto line = localSource.lexically_relative(playlist.parent_path()).generic_string();
    if (line.empty() || std::isspace(static_cast<unsigned char>(line.back())))
        throw std::system_error(std::make_error_code(std::errc::invalid_argument), "Unrepresentable M3U8 media path");
    if (line.front() == '#' || std::isspace(static_cast<unsigned char>(line.front())) || line.compare(0, 3, "\xef\xbb\xbf") == 0)
        line.insert(0, "./");
    return line;
}

void WritablePlaylist::append(const fs::path& localSource, const OnWrite& onWrite) const
{
    write(relativeEntry(localSource, playlist) + '\n', false, onWrite);
}

std::string WritablePlaylist::editedEntries(const std::string& data,
    const std::vector<fs::path>& expected, const std::vector<std::size_t>& order, const fs::path& destination) const
{
    const auto directory = playlist.parent_path();
    const std::string_view bytes(data);
    if (bytes.find('\0') != std::string_view::npos || !isUtf8(data))
        unsupportedPlaylist();

    std::vector<EntryBlock> entries;
    std::string result;
    std::size_t copied = 0;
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
            if (!destination.empty() && path.is_relative() && directory != destination.parent_path()) {
                result.append(bytes.substr(copied, pos - copied)).append(relativeEntry(expected[idx], destination));
                copied = textEnd;
            }
            entries.push_back({ bytes.substr(start, textEnd - start), bytes.substr(textEnd, next - textEnd) });
            start = next;
        }
        if (header)
            headerEnd = start = next;
        pos = next;
    }
    if (entries.size() != expected.size())
        playlistChanged();

    if (!destination.empty()) {
        result.append(bytes.substr(copied));
        return result;
    }
    result.append(bytes.substr(0, headerEnd));
    std::vector<bool> used(entries.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        auto idx = order[i];
        if (idx >= entries.size() || used[idx])
            throw std::invalid_argument("Unknown or repeated playlist entry");
        used[idx] = true;
        const auto& ending = i + 1 == order.size() ? entries.back().ending : entries[i].ending;
        result.append(entries[idx].text).append(ending);
    }
    result.append(bytes.substr(start));
    return result;
}

void WritablePlaylist::reorder(const std::vector<fs::path>& expected,
    const std::vector<std::size_t>& order, const OnWrite& onWrite) const
{
    const std::lock_guard lock(playlistMutex);
    OpenPlaylist target(playlist, O_RDWR);
    const auto original = target.read(target.size());
    target.rewrite(original, editedEntries(original, expected, order), onWrite);
}

void WritablePlaylist::move(const fs::path& destination, const std::vector<fs::path>& expected,
    bool replace, const OnWrite& onWrite) const
{
    if (!isPlaylistPath(destination.parent_path(), destination) || destination == playlist)
        throw std::system_error(std::make_error_code(std::errc::invalid_argument), "Invalid playlist destination");
    const std::lock_guard lock(playlistMutex);
    OpenPlaylist source(playlist, O_RDWR);
    const auto original = source.read(source.size());
    const auto revised = editedEntries(original, expected, {}, destination);
    source.verify(original);
    OpenPlaylist target(destination, O_RDWR | (replace ? 0 : O_CREAT | O_EXCL));
    if (target.sameFile(source))
        throw std::system_error(std::make_error_code(std::errc::invalid_argument), "Source and destination are the same playlist");
    target.rewrite(replace ? target.read(target.size()) : std::string {}, revised, onWrite, [&] {
        source.verify(original);
        source.remove();
    });
}

void WritablePlaylist::remove(const OnWrite& beforeUnlink) const
{
    const std::lock_guard lock(playlistMutex);
    OpenPlaylist target(playlist, O_RDWR);
    const auto original = target.read(target.size());
    if (beforeUnlink)
        beforeUnlink(playlist);
    target.verify(original);
    target.remove();
}
