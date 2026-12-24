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

/// @file upnp/playlist_write_request.cc

#include "playlist_write_request.h"

#ifdef HAVE_JS
#include "action_request.h"
#include "cds/cds_objects.h"
#include "database/database.h"
#include "exceptions.h"
#include "upnp/quirks.h"
#include "util/tools.h"
#include "util/url_utils.h"

#include <charconv>
#include <iterator>
#include <system_error>

PlaylistWriteRequest::PlaylistWriteRequest(const ActionRequest& request, std::shared_ptr<Database> database, PlaylistAction action)
    : database(std::move(database))
    , group(request.getQuirks()->getGroup())
    , document(request.getRequest())
    , root(document->document_element())
{
    switch (action) {
    case PlaylistAction::Create:
        requireArguments({ UPNP_ARG_CONTAINER_ID, UPNP_ARG_ELEMENTS });
        break;
    case PlaylistAction::Append:
        requireArguments({ UPNP_ARG_CONTAINER_ID, UPNP_ARG_OBJECT_ID });
        break;
    case PlaylistAction::AppendBatch:
        requireArguments({ UPNP_ARG_CONTAINER_ID, UPNP_ARG_EXPECTED_ORDER, UPNP_ARG_OBJECT_IDS });
        break;
    case PlaylistAction::Move:
        requireArguments({ UPNP_ARG_OBJECT_ID, UPNP_ARG_DESTINATION_ID, UPNP_ARG_REPLACE_ID });
        break;
    case PlaylistAction::Reorder:
    case PlaylistAction::Update:
        requireArguments({ UPNP_ARG_CONTAINER_ID, UPNP_ARG_EXPECTED_ORDER, UPNP_ARG_NEW_ORDER });
        break;
    case PlaylistAction::Destroy:
        requireArguments({ UPNP_ARG_OBJECT_ID });
        break;
    }
}

std::shared_ptr<CdsObject> PlaylistWriteRequest::parent(const std::string& name) const
{
    auto object = loadObject(objectID(root.child_value(name.c_str())), UPNP_E_NO_SUCH_CONTAINER);
    if (!object->isContainer())
        throw UpnpException(UPNP_E_NO_SUCH_CONTAINER, UPNP_MSG_NO_SUCH_CONTAINER);
    return object;
}

std::shared_ptr<CdsObject> PlaylistWriteRequest::item() const
{
    return loadObject(objectID(root.child_value(UPNP_ARG_OBJECT_ID)), UPNP_E_NO_SUCH_ID);
}

std::vector<std::shared_ptr<CdsObject>> PlaylistWriteRequest::sources() const
{
    const auto single = root.child(UPNP_ARG_OBJECT_ID);
    if (single)
        return { item() };
    const auto ids = order(UPNP_ARG_OBJECT_IDS);
    if (ids.empty())
        throw UpnpException(UPNP_SOAP_E_INVALID_ARGS, "Empty playlist source list");
    std::vector<std::shared_ptr<CdsObject>> sources;
    sources.reserve(ids.size());
    for (int id : ids)
        sources.push_back(loadObject(id, UPNP_E_NO_SUCH_ID));
    return sources;
}

int PlaylistWriteRequest::replacement() const
{
    const std::string_view value = root.child_value(UPNP_ARG_REPLACE_ID);
    if (value.empty())
        return INVALID_OBJECT_ID;
    const int id = objectID(value);
    if (id <= CDS_ID_ROOT)
        throw UpnpException(UPNP_SOAP_E_INVALID_ARGS, "Invalid replacement playlist ID");
    return id;
}

bool PlaylistWriteRequest::hasSimpleContent(pugi::xml_node node)
{
    const auto child = node.first_child();
    return !child || ((child.type() == pugi::node_pcdata || child.type() == pugi::node_cdata) && !child.next_sibling());
}

std::pair<std::string, bool> PlaylistWriteRequest::creationMetadata() const
{
    const UpnpException badMetadata(UPNP_E_BAD_METADATA, "Bad metadata");
    pugi::xml_document didl;
    if (!didl.load_string(root.child_value(UPNP_ARG_ELEMENTS)))
        throw badMetadata;
    const auto didlRoot = didl.document_element();
    const auto container = didlRoot.first_child();
    if (!URLUtils::isNamed(didlRoot, "DIDL-Lite", UPNP_XML_DIDL_LITE_NAMESPACE) || didlRoot.next_sibling()
        || !URLUtils::isNamed(container, "container", UPNP_XML_DIDL_LITE_NAMESPACE) || container.next_sibling()
        || !container.attribute("id") || !std::string_view(container.attribute("id").value()).empty() || std::string_view(root.child_value(UPNP_ARG_CONTAINER_ID)) != container.attribute("parentID").value())
        throw badMetadata;
    const std::string_view restricted = container.attribute("restricted").value();
    if (restricted != "0" && restricted != "false")
        throw badMetadata;
    for (auto attr : container.attributes()) {
        const std::string_view name = attr.name();
        const std::string_view value = attr.value();
        if (name == "childCount" && value == "0")
            continue;
        if (name == "searchable" && (value == "false" || value == "0"))
            continue;
        if (name != "id" && name != "parentID" && name != "restricted" && name != "xmlns" && !startswith(name, "xmlns:"))
            throw badMetadata;
    }

    pugi::xml_node title;
    pugi::xml_node objectClass;
    for (auto child : container.children()) {
        if (URLUtils::isNamed(child, "title", UPNP_XML_DC_NAMESPACE) && !title)
            title = child;
        else if (URLUtils::isNamed(child, "class", UPNP_XML_UPNP_NAMESPACE) && !objectClass)
            objectClass = child;
        else
            throw badMetadata;
        if (!hasSimpleContent(child))
            throw badMetadata;
    }
    const std::string_view cls = objectClass.child_value();
    if (!title || std::string_view(title.child_value()).empty() || (cls != UPNP_CLASS_PLAYLIST_CONTAINER && cls != UPNP_CLASS_CONTAINER_FOLDER))
        throw badMetadata;
    return { title.child_value(), cls == UPNP_CLASS_CONTAINER_FOLDER };
}

int PlaylistWriteRequest::objectID(std::string_view value)
{
    int id = INVALID_OBJECT_ID;
    const auto end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, id);
    return parsed.ec == std::errc() && parsed.ptr == end && id >= CDS_ID_ROOT ? id : INVALID_OBJECT_ID;
}

std::vector<int> PlaylistWriteRequest::order(const std::string& name) const
{
    std::string_view value = root.child_value(name.c_str());
    std::vector<int> order;
    if (value.empty())
        return order;
    for (;;) {
        const auto comma = value.find(',');
        const int id = objectID(value.substr(0, comma));
        if (id <= CDS_ID_ROOT)
            throw UpnpException(UPNP_SOAP_E_INVALID_ARGS, "Invalid playlist entry ID");
        order.push_back(id);
        if (comma == std::string_view::npos)
            return order;
        value.remove_prefix(comma + 1);
    }
}

std::shared_ptr<CdsObject> PlaylistWriteRequest::loadObject(int id, int error) const
{
    if (id >= CDS_ID_ROOT) {
        try {
            return database->loadObject(id, group);
        } catch (const ObjectNotFoundException&) {
        }
    }
    throw UpnpException(error, error == UPNP_E_NO_SUCH_CONTAINER ? UPNP_MSG_NO_SUCH_CONTAINER : UPNP_MSG_NO_SUCH_OBJECT);
}

void PlaylistWriteRequest::requireArguments(std::initializer_list<std::string> names) const
{
    if (static_cast<std::size_t>(std::distance(root.begin(), root.end())) != names.size())
        throw UpnpException(UPNP_SOAP_E_INVALID_ARGS, "Invalid arguments");
    for (const auto& name : names) {
        const auto node = root.child(name.c_str());
        if (!node || !hasSimpleContent(node))
            throw UpnpException(UPNP_SOAP_E_INVALID_ARGS, "Invalid arguments");
    }
}

#endif // HAVE_JS
