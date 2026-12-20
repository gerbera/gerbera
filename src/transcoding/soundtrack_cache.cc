/*GRB*

    Gerbera - https://gerbera.io/

    soundtrack_cache.cc - this file is part of Gerbera.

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
/// @file transcoding/soundtrack_cache.cc
#define GRB_LOG_FAC GrbLogFacility::transcoding

#include "soundtrack_cache.h" // API

#ifdef HAVE_FFMPEG

#include "cds/cds_objects.h"
#include "config/result/transcoding.h"
#include "exceptions.h"
#include "transcoding/soundtrack_reader.h"
#include "transcoding/transcode_io_handler.h"
#include "util/tools.h"

#include <algorithm>
#include <cstdlib>
#include <tuple>
#include <utility>

// A changed source or audio profile must never reuse the previous byte map.
static auto soundtrackKey(const fs::path& path, const std::shared_ptr<TranscodingProfile>& profile)
{
    return std::make_tuple(path, fs::last_write_time(path), fs::file_size(path),
        profile->encoder.getFormat(), profile->encoder.getACodec(), profile->getSampleFreq(), profile->getNumChannels(), profile->encoder.getAFilter(), profile->encoder.getMuxOpts());
}

struct SoundtrackEntry {
    using Key = decltype(soundtrackKey({}, {}));
    explicit SoundtrackEntry(Key key)
        : key(std::move(key))
    {
    }

    Key key;
    std::once_flag ready;
    std::shared_ptr<SoundtrackFile> file;
};

void SoundtrackCache::clear()
{
    std::lock_guard<std::mutex> lock(mutex);
    recent.clear();
}

std::unique_ptr<SoundtrackReader> SoundtrackCache::prepare(
    const std::shared_ptr<CdsObject>& obj,
    const std::shared_ptr<TranscodingProfile>& profile,
    const fs::path& tmpDir)
{
    auto key = soundtrackKey(obj->getLocation(), profile);
    std::shared_ptr<SoundtrackEntry> entry;
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = std::find_if(recent.begin(), recent.end(), [&](const auto& file) { return file->key == key; });
        if (it == recent.end()) {
            recent.push_front(std::make_shared<SoundtrackEntry>(key));
            // Keep the playing track and up to three upcoming tracks.
            if (recent.size() > 4)
                recent.pop_back();
        } else {
            recent.splice(recent.begin(), recent, it);
        }
        entry = recent.front();
    }

    // Only requests for this particular track wait for the encode.
    std::call_once(entry->ready, [&] {
        auto file = std::make_shared<SoundtrackFile>();
        auto dir = (tmpDir / "grb-soundtrack-XXXXXX").string();
        if (!mkdtemp(dir.data()))
            throw_fmt_system_error("Creating soundtrack directory in {}", tmpDir.string());
        file->path = fs::path(dir) / ("audio." + profile->encoder.getFormat());
        TranscodeInternalIOHandler encoder(obj->getLocation(), tmpDir, profile, obj);
        if (encoder.run(file->path) != 0 || soundtrackKey(obj->getLocation(), profile) != key)
            throw_std_runtime_error("Could not prepare soundtrack for {}", obj->getLocation().string());
        file->size = fs::file_size(file->path);
        if (!file->size)
            throw_std_runtime_error("Empty soundtrack for {}", obj->getLocation().string());
        file->tag = fmt::format("\"{}\"", generateRandomId());
        entry->file = std::move(file);
    });
    return std::make_unique<SoundtrackReader>(entry->file);
}

#endif // HAVE_FFMPEG
