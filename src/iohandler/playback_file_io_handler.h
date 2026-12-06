/*GRB*

    Gerbera - https://gerbera.io/

    iohandler/playback_file_io_handler.h - this file is part of Gerbera.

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

/// @file iohandler/playback_file_io_handler.h

#ifndef __PLAYBACK_FILE_IO_HANDLER_H__
#define __PLAYBACK_FILE_IO_HANDLER_H__

#include "file_io_handler.h" // Base

#include <cstdint>
#include <memory>
#include <string>

class CdsObject;
class Content;

/// Count a direct media request only after it has read more than a small
/// metadata probe. A seek to a distant tag does not itself transfer any bytes.
class PlaybackFileIOHandler final : public FileIOHandler {
public:
    PlaybackFileIOHandler(std::shared_ptr<Content> content, std::shared_ptr<CdsObject> object,
        std::string group, off_t offset, std::uintmax_t size, bool flac);

    void open(UpnpOpenFileMode_t mode) override;
    grb_read_t read(std::byte* buf, std::size_t length) override;

private:
    std::uintmax_t flacAudioStart() const;

    // Bound the delay for normal streams, but count complete short clips too.
    static constexpr std::uintmax_t PlaybackThreshold = 64 * 1024;
    std::shared_ptr<Content> content;
    std::shared_ptr<CdsObject> object;
    std::string group;
    const std::uintmax_t size;
    const bool flac;
    std::uintmax_t audioStart {};
    std::uintmax_t remaining {};
};

#endif // __PLAYBACK_FILE_IO_HANDLER_H__
