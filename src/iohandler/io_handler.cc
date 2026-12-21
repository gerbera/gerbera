/*MT*

    MediaTomb - http://www.mediatomb.cc/

    io_handler.cc - this file is part of MediaTomb.

    Copyright (C) 2005 Gena Batyan <bgeradz@mediatomb.cc>,
                       Sergey 'Jin' Bostandzhyan <jin@mediatomb.cc>

    Copyright (C) 2006-2010 Gena Batyan <bgeradz@mediatomb.cc>,
                            Sergey 'Jin' Bostandzhyan <jin@mediatomb.cc>,
                            Leonhard Wimmer <leo@mediatomb.cc>

    Copyright (C) 2016-2026 Gerbera Contributors

    MediaTomb is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License version 2
    as published by the Free Software Foundation.

    MediaTomb is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    version 2 along with MediaTomb; if not, write to the Free Software
    Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA.

    $Id$
*/

/// @file iohandler/io_handler.cc
#define GRB_LOG_FAC GrbLogFacility::iohandler

#include "io_handler.h" // API

#ifdef HAVE_RESOURCE_DIGEST
#include "upnp/headers.h"
#include "util/logger.h"

#include <algorithm>
#include <array>
#include <memory>
#include <openssl/evp.h>
#include <openssl/sha.h>
#endif

/// @brief Opens a file for the web server.
void IOHandler::open(UpnpOpenFileMode_t mode)
{
}

/// @brief Reads a previously opened file sequentially.
///
/// This function is called by the web server to perform a sequential
/// read from an open file. It copies \b length bytes from the file
/// into the buffer.
///
/// \retval 0   EOF encountered.
/// \retval -1  Error.
grb_read_t IOHandler::read(std::byte* buf, std::size_t length)
{
    return GRB_READ_ERROR;
}

/// @brief Writes to a previously opened file sequentially.
///
/// This function is called by the web server to perform a sequential
/// write to an open file. It copies \b length bytes into the file
/// from the buffer. It should return the actual number of bytes
/// written, in case of a write error this might be less than
/// \b length.
///
/// \retval Actual number of bytes written.
std::size_t IOHandler::write(std::byte* buf, std::size_t length)
{
    return 0;
}

/// @brief Performs a seek on an open file.
///
/// This function is called by the web server to perform seek on an a file.
void IOHandler::seek(off_t offset, int whence)
{
}

/// @brief Return the current stream position.
off_t IOHandler::tell()
{
    return -1;
}

/// @brief Closes a previously opened file.
///
/// Same as fclose()
void IOHandler::close()
{
}

#ifdef HAVE_RESOURCE_DIGEST
std::string IOHandler::hashStream(off_t length)
{
    using Digest = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;
    Digest ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!ctx || EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) != 1)
        return {};

    // Embedded pictures are already in memory. Hash them without copying.
    if (const auto data = getReadBuffer(); !data.empty()) {
        if (length != static_cast<off_t>(data.size()) || EVP_DigestUpdate(ctx.get(), data.data(), data.size()) != 1)
            return {};
    } else {
        std::array<std::byte, 64 * 1024> buffer;
        while (length > 0) {
            const auto size = std::min<off_t>(length, buffer.size());
            const auto count = read(buffer.data(), size);
            if (count <= 0 || count > size || EVP_DigestUpdate(ctx.get(), buffer.data(), count) != 1)
                return {};
            length -= count;
        }
        if (length != 0 || read(buffer.data(), 1) != GRB_READ_END)
            return {};
    }

    std::array<unsigned char, SHA256_DIGEST_LENGTH> hash {};
    if (EVP_DigestFinal_ex(ctx.get(), hash.data(), nullptr) != 1)
        return {};
    std::array<unsigned char, 4 * ((SHA256_DIGEST_LENGTH + 2) / 3) + 1> encoded {};
    EVP_EncodeBlock(encoded.data(), hash.data(), hash.size());
    return { reinterpret_cast<const char*>(encoded.data()), encoded.size() - 1 };
}

void IOHandler::addDigestHeaders(Headers& headers, off_t length)
{
    const auto value = hashStream(length);
    if (value.empty()) {
        log_warning("Could not hash the complete representation for Repr-Digest");
        return;
    }
    headers.addHeader(HTTP_HEADER_REPR_DIGEST, fmt::format("sha-256=:{}:", value));
    headers.addHeader(HTTP_HEADER_ETAG, fmt::format(HTTP_ETAG_FORMAT, value));
}
#endif
