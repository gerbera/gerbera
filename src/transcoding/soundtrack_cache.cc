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
#include "metadata/metadata_enums.h"
#include "transcoding/soundtrack_reader.h"
#include "upnp/headers.h"
#include "util/grb_fs.h"
#include "util/tools.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <tuple>
#include <utility>

// A changed source or audio profile must never reuse the previous byte map.
static auto soundtrackKey(const fs::path& path, const std::shared_ptr<TranscodingProfile>& profile)
{
    const fs::directory_entry source(path);
    return std::make_tuple(path, source.last_write_time(), getFileSize(source),
        profile->encoder.getFormat(), profile->encoder.getACodec(), profile->getSampleFreq(), profile->getNumChannels(), profile->encoder.getAFilter(), profile->encoder.getMuxOpts());
}

struct SoundtrackEntry {
    using Key = decltype(soundtrackKey({}, {}));
    explicit SoundtrackEntry(Key key)
        : key(std::move(key))
    {
    }

    Key key;
    std::mutex prepareMutex;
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
    const fs::path& tmpDir,
    std::size_t entryCount)
{
    if (!profile->isSeekableSoundtrack())
        throw_std_runtime_error("Invalid profile for soundtrack {}", obj->getID());
    auto key = soundtrackKey(obj->getLocation(), profile);
    std::shared_ptr<SoundtrackEntry> entry;
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = std::find_if(recent.begin(), recent.end(), [&](const auto& file) { return file->key == key; });
        if (it == recent.end()) {
            recent.push_front(std::make_shared<SoundtrackEntry>(key));
        } else {
            recent.splice(recent.begin(), recent, it);
        }
        entry = recent.front();
    }

    // Serialize only this track. A failed encode must unwind directly to
    // the caller and leave the entry available for a retry.
    std::unique_lock<std::mutex> prepareLock(entry->prepareMutex);
    if (!entry->file) {
        auto file = std::make_shared<SoundtrackFile>();
        TranscodeInternalIOHandler encoder(obj->getLocation(), tmpDir, profile, obj);
        if (profile->encoder.getFormat() == CONTENT_TYPE_WAV) {
            auto& header = file->header;
            header = encoder.openWav();
            file->size = static_cast<off_t>(header.bytes.size()) + header.dataSize + (header.dataSize & 1);
        } else {
            auto dir = (tmpDir / "grb-soundtrack-XXXXXX").string();
            if (!mkdtemp(dir.data()))
                throw_fmt_system_error("Creating soundtrack directory in {}", tmpDir.string());
            file->path = fs::path(dir) / "audio.flac";
            if (encoder.run(file->path) != 0)
                throw_std_runtime_error("Could not prepare soundtrack for {}", obj->getLocation().string());
            file->size = getFileSize(fs::directory_entry(file->path));
        }
        if (!file->size || soundtrackKey(obj->getLocation(), profile) != key)
            throw_std_runtime_error("Empty or changed soundtrack for {}", obj->getLocation().string());
        file->tag = fmt::format(HTTP_ETAG_FORMAT, generateRandomId());
        entry->file = std::move(file);
    }
    auto file = entry->file;
    prepareLock.unlock();
    if (!file->path.empty()) {
        try {
            if (getFileSize(fs::directory_entry(file->path)) != static_cast<std::uintmax_t>(file->size))
                throw_std_runtime_error("Temporary soundtrack changed for {}", obj->getLocation().string());
        } catch (const std::runtime_error&) {
            std::lock_guard<std::mutex> lock(mutex);
            recent.remove(entry);
            throw;
        }
    }
    {
        std::lock_guard<std::mutex> lock(mutex);
        entry.reset();
        // Only in-flight preparations hold an additional entry reference.
        // Readers retain the file independently.
        std::size_t retained = 0;
        recent.remove_if([&](const auto& candidate) {
            return ++retained > entryCount && candidate.use_count() == 1;
        });
    }
    return std::make_unique<SoundtrackReader>(std::move(file), obj, profile);
}

#endif // HAVE_FFMPEG
