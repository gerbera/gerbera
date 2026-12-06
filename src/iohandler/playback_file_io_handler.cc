/*GRB*

    Gerbera - https://gerbera.io/

    iohandler/playback_file_io_handler.cc - this file is part of Gerbera.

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

/// @file iohandler/playback_file_io_handler.cc
#define GRB_LOG_FAC GrbLogFacility::iohandler

#include "playback_file_io_handler.h" // API

#include "cds/cds_objects.h"
#include "content/content.h"
#include "util/logger.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <exception>
#include <utility>

#include <unistd.h>

PlaybackFileIOHandler::PlaybackFileIOHandler(std::shared_ptr<Content> content, std::shared_ptr<CdsObject> object,
    std::string group, off_t offset, std::uintmax_t size, bool flac)
    : FileIOHandler(object->getLocation(), offset)
    , content(std::move(content))
    , object(std::move(object))
    , group(std::move(group))
    , size(size)
    , flac(flac)
{
}

void PlaybackFileIOHandler::open(UpnpOpenFileMode_t mode)
{
    FileIOHandler::open(mode);
    audioStart = flac ? flacAudioStart() : 0;
    remaining = std::min(size - audioStart, PlaybackThreshold);
}

grb_read_t PlaybackFileIOHandler::read(std::byte* buf, std::size_t length)
{
    const auto count = FileIOHandler::read(buf, length);
    if (count <= 0 || !remaining)
        return count;

    auto bytes = static_cast<std::uintmax_t>(count);
    if (audioStart) {
        const auto end = tell();
        if (end < 0 || static_cast<std::uintmax_t>(end) <= audioStart)
            return count;
        bytes = std::min(bytes, static_cast<std::uintmax_t>(end) - audioStart);
    }
    remaining -= std::min(remaining, bytes);
    if (!remaining) {
        try {
            content->triggerPlayHook(group, object);
        } catch (const std::exception& ex) {
            log_error("Failed to record playback for {}: {}", object->getID(), EX(ex));
        }
    }
    return count;
}

// Native FLAC (RFC 9639): skip block payloads, including pictures, without
// moving the client's file position. Never search inside artwork for sync.
std::uintmax_t PlaybackFileIOHandler::flacAudioStart() const
{
    std::array<unsigned char, 4> header {};
    const auto readHeader = [&](std::uintmax_t pos) {
        return pread(fileno(f), header.data(), header.size(), static_cast<off_t>(pos)) == 4;
    };
    if (!readHeader(0) || header != std::array<unsigned char, 4> { 'f', 'L', 'a', 'C' })
        return size;

    std::uintmax_t pos = 4;
    // Bound the work even on a corrupt file full of zero-length blocks.
    for (int i = 0; i < 4096 && pos < size && readHeader(pos); ++i) {
        const auto type = header[0] & 0x7f;
        const auto length = (header[1] << 16) | (header[2] << 8) | header[3];
        // Only the first block may be STREAMINFO, always 34 bytes.
        if ((i == 0) != (type == 0) || (type == 0 && length != 34) || type == 127)
            break;
        pos += header.size() + length;
        if (header[0] & 0x80) {
            if (pos < size && readHeader(pos) && header[0] == 0xff && (header[1] & 0xfe) == 0xf8)
                return pos;
            break;
        }
    }
    // An unknown boundary must not turn a metadata read into a play.
    return size;
}
