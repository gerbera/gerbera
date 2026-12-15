/*GRB*

    Gerbera - https://gerbera.io/

    resource_digest.cc - this file is part of Gerbera.

    Copyright (C) 2016-2026 Gerbera Contributors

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

/// @file request_handler/resource_digest.cc
#define GRB_LOG_FAC GrbLogFacility::requests

#include "resource_digest.h" // API

#include "iohandler/io_handler.h"
#include "upnp/headers.h"
#include "util/logger.h"
#include "util/tools.h"

#include <algorithm>
#include <array>
#include <memory>
#include <openssl/evp.h>
#include <openssl/sha.h>
#include <string_view>

bool ResourceDigest::requested(const std::string& preferences)
{
    if (preferences.empty())
        return false;

    bool wanted = false;
    for (auto& preference : splitString(preferences, ',')) {
        trimStringInPlace(preference);
        constexpr std::string_view algorithm = "sha-256=";
        if (!startswith(preference, algorithm))
            continue;
        const auto weight = std::string_view(preference).substr(algorithm.size());
        wanted = weight == "10" || (weight.size() == 1 && weight.front() >= '1' && weight.front() <= '9');
    }
    return wanted;
}

using Sha256 = std::array<unsigned char, SHA256_DIGEST_LENGTH>;

static bool hashStream(IOHandler& input, off_t length, Sha256& hash)
{
    using Digest = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;
    Digest ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!ctx || EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) != 1)
        return false;

    std::array<std::byte, 64 * 1024> buffer;
    while (length > 0) {
        const auto size = std::min<off_t>(length, buffer.size());
        const auto count = input.read(buffer.data(), size);
        if (count <= 0 || count > size || EVP_DigestUpdate(ctx.get(), buffer.data(), count) != 1)
            return false;
        length -= count;
    }
    return length == 0 && input.read(buffer.data(), 1) == GRB_READ_END && EVP_DigestFinal_ex(ctx.get(), hash.data(), nullptr) == 1;
}

void ResourceDigest::add(Headers& headers, IOHandler& input, off_t length)
{
    // Embedded track pictures are already in memory. Hash those bytes in place.
    const auto data = input.getReadBuffer();
    Sha256 hash {};
    const bool success = data.empty()
        ? hashStream(input, length, hash)
        : length == static_cast<off_t>(data.size()) && EVP_Digest(data.data(), data.size(), hash.data(), nullptr, EVP_sha256(), nullptr) == 1;
    if (!success) {
        log_warning("Could not hash the complete representation for Repr-Digest");
        return;
    }
    std::array<unsigned char, 4 * ((SHA256_DIGEST_LENGTH + 2) / 3) + 1> encoded {};
    EVP_EncodeBlock(encoded.data(), hash.data(), hash.size());
    const std::string_view value(reinterpret_cast<const char*>(encoded.data()), encoded.size() - 1);
    headers.addHeader("Repr-Digest", fmt::format("sha-256=:{}:", value));
    headers.addHeader("ETag", fmt::format("\"{}\"", value));
}
