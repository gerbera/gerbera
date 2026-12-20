/*GRB*

    Gerbera - https://gerbera.io/

    soundtrack_reader.h - this file is part of Gerbera.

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

    $Id$
*/
/// @file transcoding/soundtrack_reader.h
/// @brief File reader for one prepared soundtrack.
#ifndef __SOUNDTRACK_READER_H__
#define __SOUNDTRACK_READER_H__
#ifdef HAVE_FFMPEG

#include "iohandler/file_io_handler.h"
#include "upnp/headers.h"

#include <memory>
#include <mutex>

/// @brief The last reader or cache entry removes the private output.
struct SoundtrackFile {
    ~SoundtrackFile();
    fs::path path;
    off_t size {};
    std::string tag;
#ifdef HAVE_RESOURCE_DIGEST
    Headers digest;
    std::once_flag hashed;
#endif
};

/// @brief Each request gets an independent file position and keeps the file alive.
class SoundtrackReader final : public FileIOHandler {
public:
    explicit SoundtrackReader(std::shared_ptr<SoundtrackFile> source);
    off_t getSize() const;
    void addHeaders(Headers& headers, bool wantDigest) const;

private:
    std::shared_ptr<SoundtrackFile> source;
};

#endif // HAVE_FFMPEG
#endif // __SOUNDTRACK_READER_H__
