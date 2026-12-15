/*GRB*

    Gerbera - https://gerbera.io/

    resource_digest.h - this file is part of Gerbera.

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

/// @file request_handler/resource_digest.h
#ifndef GERBERA_RESOURCE_DIGEST_H
#define GERBERA_RESOURCE_DIGEST_H

#include <string>
#include <sys/types.h>

class Headers;
class IOHandler;

namespace ResourceDigest {
inline const std::string RequestHeader = "Want-Repr-Digest";

/// @brief Check whether the client explicitly accepts a SHA-256 representation digest.
bool requested(const std::string& preferences);

/// @brief Set Repr-Digest and a strong ETag only for a complete representation.
void add(Headers& headers, IOHandler& input, off_t length);
}

#endif // GERBERA_RESOURCE_DIGEST_H
