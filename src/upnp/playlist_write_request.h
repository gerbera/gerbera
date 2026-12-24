/*GRB*
    Gerbera - https://gerbera.io/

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
*/

/// @file upnp/playlist_write_request.h

#ifndef GERBERA_PLAYLIST_WRITE_REQUEST_H
#define GERBERA_PLAYLIST_WRITE_REQUEST_H

#ifdef HAVE_JS
#include "upnp/upnp_common.h"

#include <initializer_list>
#include <memory>
#include <pugixml.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class ActionRequest;
class CdsObject;
class Database;

enum class PlaylistAction {
    Create,
    Append,
    AppendBatch,
    Reorder,
    Update,
    Move,
    Destroy,
};

/// @brief Parse and validate the arguments of a playlist write action.
class PlaylistWriteRequest {
public:
    PlaylistWriteRequest(const ActionRequest& request, std::shared_ptr<Database> database, PlaylistAction action);

    std::shared_ptr<CdsObject> parent(const std::string& name = UPNP_ARG_CONTAINER_ID) const;
    std::shared_ptr<CdsObject> item() const;
    std::vector<std::shared_ptr<CdsObject>> sources() const;
    int replacement() const;
    std::pair<std::string, bool> creationMetadata() const;
    std::vector<int> order(const std::string& name) const;

private:
    static bool hasSimpleContent(pugi::xml_node node);
    static int objectID(std::string_view value);
    void requireArguments(std::initializer_list<std::string> names) const;
    std::shared_ptr<CdsObject> loadObject(int id, int error) const;

    std::shared_ptr<Database> database;
    std::string group;
    std::unique_ptr<pugi::xml_document> document;
    pugi::xml_node root;
};
#endif // HAVE_JS

#endif // GERBERA_PLAYLIST_WRITE_REQUEST_H
