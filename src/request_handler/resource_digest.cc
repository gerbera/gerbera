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

void ResourceDigest::add(Headers& headers, IOHandler& input, off_t length)
{
    using Digest = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;
    Digest ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!ctx || EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) != 1) {
        log_warning("Could not initialise SHA-256 for Repr-Digest");
        return;
    }

    std::array<std::byte, 64 * 1024> buffer {};
    while (length > 0) {
        auto count = input.read(buffer.data(), std::min<off_t>(length, buffer.size()));
        if (count <= 0 || EVP_DigestUpdate(ctx.get(), buffer.data(), count) != 1) {
            log_warning("Could not read the complete representation for Repr-Digest");
            return;
        }
        length -= count;
    }

    std::array<unsigned char, SHA256_DIGEST_LENGTH> hash {};
    if (length != 0 || input.read(buffer.data(), 1) != GRB_READ_END || EVP_DigestFinal_ex(ctx.get(), hash.data(), nullptr) != 1) {
        log_warning("Could not finish Repr-Digest for the full representation");
        return;
    }
    std::array<unsigned char, 4 * ((SHA256_DIGEST_LENGTH + 2) / 3) + 1> encoded {};
    EVP_EncodeBlock(encoded.data(), hash.data(), hash.size());
    headers.addHeader("Repr-Digest", fmt::format("sha-256=:{}:", reinterpret_cast<const char*>(encoded.data())));
}
