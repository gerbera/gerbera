/*GRB*

    Gerbera - https://gerbera.io/

    soundtrack_cache.h - this file is part of Gerbera.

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
/// @file transcoding/soundtrack_cache.h
/// @brief Temporary, byte-addressable representations for virtual tracks.
#ifndef __SOUNDTRACK_CACHE_H__
#define __SOUNDTRACK_CACHE_H__
#ifdef HAVE_FFMPEG

#include "util/grb_fs.h"

#include <cstddef>
#include <list>
#include <memory>
#include <mutex>

class CdsObject;
class TranscodingProfile;
class SoundtrackReader;
struct SoundtrackEntry;

/// @brief Share the same completed output between HTTP metadata, reads and seeks.
class SoundtrackCache {
public:
    /// @brief Release retained files after the HTTP service has stopped.
    void clear();
    /// @brief Prepare one FLAC file or WAV header per source revision and encoding.
    std::unique_ptr<SoundtrackReader> prepare(
        const std::shared_ptr<CdsObject>& obj,
        const std::shared_ptr<TranscodingProfile>& profile,
        const fs::path& tmpDir,
        std::size_t entryCount);

private:
    std::mutex mutex;
    std::list<std::shared_ptr<SoundtrackEntry>> recent;
};

#endif // HAVE_FFMPEG
#endif // __SOUNDTRACK_CACHE_H__
