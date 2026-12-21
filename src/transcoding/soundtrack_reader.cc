/*GRB*

    Gerbera - https://gerbera.io/

    soundtrack_reader.cc - this file is part of Gerbera.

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
/// @file transcoding/soundtrack_reader.cc
#define GRB_LOG_FAC GrbLogFacility::transcoding

#include "soundtrack_reader.h" // API

#ifdef HAVE_FFMPEG

#include "cds/cds_objects.h"
#include "exceptions.h"
#include "util/logger.h"

#include <algorithm>
#include <cstring>
#include <utility>

SoundtrackFile::~SoundtrackFile()
{
    if (path.empty())
        return;
    std::error_code ec;
    fs::remove(path, ec);
    fs::remove(path.parent_path(), ec);
    if (ec)
        log_warning("Could not remove temporary soundtrack {}: {}", path.string(), ec.message());
}

SoundtrackReader::SoundtrackReader(std::shared_ptr<SoundtrackFile> source,
    std::shared_ptr<CdsObject> obj, std::shared_ptr<TranscodingProfile> profile)
    : source(std::move(source))
    , obj(std::move(obj))
    , profile(std::move(profile))
{
    if (!this->source->path.empty())
        prepared.emplace(this->source->path);
}

void SoundtrackReader::addHeaders(Headers& headers, bool wantDigest) const
{
    headers.addHeader(HTTP_HEADER_ETAG, source->tag);
#ifdef HAVE_RESOURCE_DIGEST
    if (wantDigest && prepared) {
        std::lock_guard<std::mutex> lock(source->digestMutex);
        if (!source->digest) {
            Headers result;
            FileIOHandler reader(source->path);
            reader.open(UPNP_READ);
            reader.addDigestHeaders(result, source->size);
            reader.close();
            source->digest = result.getHeader(HTTP_HEADER_REPR_DIGEST);
        }
        if (!source->digest->empty())
            headers.addHeader(HTTP_HEADER_REPR_DIGEST, *source->digest);
    }
#endif
}

void SoundtrackReader::open(UpnpOpenFileMode_t mode)
{
    if (prepared)
        return prepared->open(mode);
    if (mode != UPNP_READ)
        throw_std_runtime_error("Soundtrack is read-only");
    seek(0, SEEK_SET);
}

void SoundtrackReader::seek(off_t offset, int whence)
{
    if (prepared)
        return prepared->seek(offset, whence);
    off_t base = 0;
    if (whence == SEEK_CUR)
        base = position;
    else if (whence == SEEK_END)
        base = getSize();
    else if (whence != SEEK_SET)
        throw_std_runtime_error("Invalid WAV seek origin");
    if (offset < -base || offset > getSize() - base)
        throw_std_runtime_error("Invalid WAV seek");
    position = base + offset;
    pcm.reset();
}

grb_read_t SoundtrackReader::read(std::byte* buf, std::size_t length)
{
    if (prepared)
        return prepared->read(buf, length);
    const auto& header = source->header;
    const auto start = static_cast<off_t>(header.bytes.size());
    const auto end = start + header.dataSize;
    length = std::min(length, static_cast<std::size_t>(getSize() - position));
    if (!length)
        return GRB_READ_END;

    std::size_t written = 0;
    if (position < start) {
        written = std::min(length, static_cast<std::size_t>(start - position));
        std::memcpy(buf, header.bytes.data() + position, written);
        position += written;
    }

    try {
        if (written < length && position < end) {
            if (!pcm) {
                auto decoder = std::make_unique<TranscodeInternalIOHandler>(obj->getLocation(), fs::path {}, profile, obj);
                const auto dataOffset = position - start;
                const auto wav = decoder->openWav(dataOffset / header.blockAlign);
                if (wav.bytes != header.bytes)
                    throw_std_runtime_error("WAV layout changed during playback");
                // HTTP ranges can begin inside a multi-channel sample frame.
                const auto skip = dataOffset % header.blockAlign;
                if (skip) {
                    std::vector<std::byte> prefix(skip);
                    const auto skipped = decoder->read(prefix.data(), prefix.size());
                    if (skipped < 0)
                        return GRB_READ_ERROR;
                }
                pcm = std::move(decoder);
            }
            const auto count = std::min(length - written, static_cast<std::size_t>(end - position));
            const auto got = pcm->read(buf + written, count);
            if (got < 0)
                return GRB_READ_ERROR;
            position += got;
            written += got;
        }
    } catch (const std::exception& e) {
        log_error("Reading WAV soundtrack failed: {}", EX(e));
        return GRB_READ_ERROR;
    }
    // Complete a shorter audio stream to the declared container duration
    // and supply the RIFF padding byte for an odd data size.
    if (written < length) {
        std::memset(buf + written, 0, length - written);
        position += length - written;
    }
    return static_cast<grb_read_t>(length);
}

void SoundtrackReader::close()
{
    if (prepared)
        return prepared->close();
    pcm.reset();
}

#endif // HAVE_FFMPEG
