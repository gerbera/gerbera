/*GRB*
Gerbera - https://gerbera.io/

    grb_fs.h - this file is part of Gerbera.

    Copyright (C) 2022-2026 Gerbera Contributors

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

/// @file util/grb_fs.h
/// @brief std::filesystem and fs namespace header

#ifndef __GRB_FS_H__
#define __GRB_FS_H__

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#define RIFF_MAGIC "RIFF"
#define RIFF_DATA_CHUNK "data"

namespace fs = std::filesystem;

class StringConverter;

enum class TextFileCharset { Default,
    Auto,
    Utf8,
    Windows1252 };

/// @brief Encapsulation of file on disk
class GrbFile {
private:
    fs::path path;
    std::FILE* fd {};
    TextFileCharset textCharset { TextFileCharset::Default };
    std::unique_ptr<StringConverter> textConverter;
    std::function<bool()> isValid;
    bool stripBom {};
    std::size_t lineNumber {};

    void rewindText();
    std::optional<std::string> readRawLine(std::size_t maxBytes);

public:
    explicit GrbFile(fs::path path);
    /// @brief Read from a duplicate of an open descriptor. The caller retains its descriptor.
    GrbFile(fs::path path, int descriptor);
    ~GrbFile();

    GrbFile(const GrbFile&) = delete;
    GrbFile& operator=(const GrbFile&) = delete;

    /// @brief Open a file for reading.
    std::FILE* open(const char* mode, bool fail = true);
    /// @brief Select and validate one charset for the whole open file before consuming lines.
    void setTextCharset(TextFileCharset charset, std::function<bool()> valid = {});
    TextFileCharset getTextCharset() const { return textCharset; }
    /// @brief Read a line including its terminator, optionally limited to maxBytes bytes.
    /// A zero limit reads the complete line. Explicit charset modes return UTF-8.
    std::optional<std::string> readLine(std::size_t maxBytes = 0);
    /// @brief Reads the entire contents of a text file and returns it as a string.
    std::string readTextFile();
    /// @brief writes a string into a text file
    void writeTextFile(std::string_view contents);
    /// @brief Reads entire contents of a binary file into a buffer.
    /// @return an empty optional if file can't be open and throws if read fails.
    std::optional<std::vector<std::byte>> readBinaryFile();
    /// @brief Writes data into a file. Throws if file can't be open or if write fails.
    void writeBinaryFile(const std::byte* data, std::size_t size);
    /// @brief Ensure that a file has permissions 644 (-rw-r--r--)
    void setPermissions();
    /// @brief Check that file is readable
    bool isReadable(bool warn = false) const;
    /// @brief Check that file is writable
    bool isWritable() const;
    /// @brief Check that path is absolute
    bool isAbsolute() const { return path.is_absolute(); }
    /// @brief Checks if the given binary is executable by our process
    /// @param err if not NULL err will contain the errno result of the check
    /// @return true if the given binary is executable by our process, otherwise false
    bool isExecutable(int& err) const;
    /// @brief close file
    /// @brief close file
    bool close();
    /// @brief Delete file from disk
    bool remove();
    const fs::path& getPath() const { return path; }

    /// @brief Checks if the given executable exists in $PATH
    /// @return aboslute path to the given executable or nullptr of it was not found
    bool findInPath();
};

bool isUtf8(const std::string& text);

std::string rtrimPath(std::string& s, unsigned char sep = '/');
/// @brief Checks if the given path is a subdirectory of the other
/// @param path directory to check
/// @param parent potential parent directory
/// @return true if path is subdirectory of parent
bool isSubDir(const fs::path& path, const fs::path& parent);

/// @brief Checks if the given file is a regular file (imitate same behaviour as std::filesystem::is_regular_file)
bool isRegularFile(const fs::path& path, std::error_code& ec) noexcept;
bool isRegularFile(const fs::directory_entry& dirEnt, std::error_code& ec) noexcept;

/// @brief Returns file size of give file, if it does not exist it will throw an exception
std::uintmax_t getFileSize(const fs::directory_entry& dirEnt);

/// @brief Determines if the particular ogg file contains a video (theora)
bool isTheora(const fs::path& oggFilename);

#ifndef HAVE_FFMPEG
/// @brief Fallback code to retrieve the used fourcc from an AVI file.
///
/// This code is based on offsets, so we will use it only if ffmpeg is not
/// available.
std::string getAVIFourCC(const fs::path& aviFilename);
#endif

/// @brief Gets an absolute filename as a parameter and returns the last parent
///
/// "/some/path/to/file.txt" -> "to"
fs::path getLastPath(const fs::path& path);

#endif // __GRB_FS_H__
