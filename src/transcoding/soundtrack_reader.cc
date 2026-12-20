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

#include "util/logger.h"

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

SoundtrackReader::SoundtrackReader(std::shared_ptr<SoundtrackFile> source)
    : FileIOHandler(source->path)
    , source(std::move(source))
{
}

off_t SoundtrackReader::getSize() const
{
    return source->size;
}

void SoundtrackReader::addHeaders(Headers& headers, bool wantDigest) const
{
    headers.addHeader("ETag", source->tag);
#ifdef HAVE_RESOURCE_DIGEST
    if (wantDigest) {
        std::call_once(source->hashed, [&] {
            FileIOHandler reader(source->path);
            reader.open(UPNP_READ);
            reader.addDigestHeaders(source->digest, source->size);
            reader.close();
        });
        if (source->digest.hasHeader("Repr-Digest"))
            headers.addHeader("Repr-Digest", source->digest.getHeader("Repr-Digest"));
    }
#endif
}

#endif // HAVE_FFMPEG
