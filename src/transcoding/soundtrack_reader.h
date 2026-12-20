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
#include "transcoding/transcode_io_handler.h"
#include "upnp/headers.h"

#include <memory>
#include <mutex>
#include <optional>
#include <string>

/// @brief A prepared FLAC file or just the header of an on-demand WAV.
struct SoundtrackFile {
    ~SoundtrackFile();
    fs::path path;
    WavHeader header;
    off_t size {};
    std::string tag;
#ifdef HAVE_RESOURCE_DIGEST
    std::mutex digestMutex;
    std::optional<std::string> digest;
#endif
};

/// @brief Each request has an independent file or PCM position.
class SoundtrackReader final : public IOHandler {
public:
    SoundtrackReader(std::shared_ptr<SoundtrackFile> source,
        std::shared_ptr<CdsObject> obj, std::shared_ptr<TranscodingProfile> profile);
    off_t getSize() const { return source->size; }
    void addHeaders(Headers& headers, bool wantDigest) const;

    void open(UpnpOpenFileMode_t mode) override;
    grb_read_t read(std::byte* buf, std::size_t length) override;
    void seek(off_t offset, int whence) override;
    off_t tell() override { return prepared ? prepared->tell() : position; }
    void close() override;

private:
    std::shared_ptr<SoundtrackFile> source;
    std::shared_ptr<CdsObject> obj;
    std::shared_ptr<TranscodingProfile> profile;
    std::optional<FileIOHandler> prepared;
    std::unique_ptr<TranscodeInternalIOHandler> pcm;
    off_t position {};
};

#endif // HAVE_FFMPEG
#endif // __SOUNDTRACK_READER_H__
