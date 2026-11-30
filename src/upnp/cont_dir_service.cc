/*MT*

    MediaTomb - http://www.mediatomb.cc/

    cont_dir_service.cc - this file is part of MediaTomb.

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

/// @file upnp/cont_dir_service.cc
#define GRB_LOG_FAC GrbLogFacility::cds

#include "cont_dir_service.h" // API

#include <vector>

#include "action_request.h"
#include "cds/cds_container.h"
#include "cds/cds_item.h"
#include "config/config.h"
#include "config/config_val.h"
#include "content/content_manager.h"
#include "context.h"
#include "database/database.h"
#include "database/db_param.h"
#include "database/sql_database.h"
#include "exceptions.h"
#include "subscription_request.h"
#include "upnp/clients.h"
#include "upnp/compat.h"
#include "upnp/quirks.h"
#include "upnp/xml_builder.h"
#include "util/tools.h"

#ifdef HAVE_JS
#include "content/writable_playlist.h"
#include "content/writable_playlist_catalog.h"
#include "util/url_utils.h"

#include <charconv>
#include <initializer_list>
#include <iterator>
#include <string_view>
#include <system_error>
#endif

ContentDirectoryService::ContentDirectoryService(const std::shared_ptr<ContentManager>& content,
    const std::shared_ptr<UpnpXMLBuilder>& xmlBuilder, UpnpDevice_Handle deviceHandle,
    int stringLimit, bool offline)
    : UpnpService(content->getContext()->getConfig(), xmlBuilder, deviceHandle, UPNP_DESC_CDS_SERVICE_ID, offline)
    , stringLimit(stringLimit)
#ifdef HAVE_JS
    , content(content)
#endif
    , database(content->getContext()->getDatabase())
{
    actionMap = {
        { "Browse", [this](ActionRequest& r) { doBrowse(r); } },
        { "GetSearchCapabilities", [this](ActionRequest& r) { doGetSearchCapabilities(r); } },
        { "GetSortCapabilities", [this](ActionRequest& r) { doGetSortCapabilities(r); } },
        { "GetSystemUpdateID", [this](ActionRequest& r) { doGetSystemUpdateID(r); } },
        { "GetFeatureList", [this](ActionRequest& r) { doGetFeatureList(r); } },
        { "GetSortExtensionCapabilities", [this](ActionRequest& r) { doGetSortExtensionCapabilities(r); } },
        { "Search", [this](ActionRequest& r) { doSearch(r); } },
        { "X_SetBookmark", [this](ActionRequest& r) { doSamsungBookmark(r); } },
        { "X_GetFeatureList", [this](ActionRequest& r) { doSamsungFeatureList(r); } },
        { "X_GetObjectIDfromIndex", [this](ActionRequest& r) { doSamsungGetObjectIDfromIndex(r); } },
        { "X_GetIndexfromRID", [this](ActionRequest& r) { doSamsungGetIndexfromRID(r); } },
    };
#ifdef HAVE_JS
    actionMap.emplace("CreateObject", [this](ActionRequest& r) { doPlaylistWrite(r, PlaylistAction::Create); });
    actionMap.emplace("DestroyObject", [this](ActionRequest& r) { doPlaylistWrite(r, PlaylistAction::Destroy); });
    actionMap.emplace("X_gerbera.io_ReorderPlaylist", [this](ActionRequest& r) { doPlaylistWrite(r, PlaylistAction::Reorder); });
    actionMap.emplace("CreateReference", [this](ActionRequest& r) { doPlaylistWrite(r, PlaylistAction::Append); });
#endif
    titleSegments = this->config->getArrayOption(ConfigVal::UPNP_SEARCH_ITEM_SEGMENTS);
    resultSeparator = this->config->getOption(ConfigVal::UPNP_SEARCH_SEPARATOR);
    searchableContainers = this->config->getBoolOption(ConfigVal::UPNP_SEARCH_CONTAINER_FLAG);
}

static pugi::xml_node createDidlRoot(pugi::xml_document& didl, const std::shared_ptr<Quirks>& quirks)
{
    if (!quirks || !quirks->hasFlag(Quirk::NoXmlDeclaration)) {
        auto decl = didl.prepend_child(pugi::node_declaration);
        decl.append_attribute("version") = "1.0";
        decl.append_attribute("encoding") = "UTF-8";
    }
    auto root = didl.append_child("DIDL-Lite");
    root.append_attribute(UPNP_XML_DIDL_LITE_NAMESPACE_ATTR) = UPNP_XML_DIDL_LITE_NAMESPACE;
    root.append_attribute(UPNP_XML_DC_NAMESPACE_ATTR) = UPNP_XML_DC_NAMESPACE;
    root.append_attribute(UPNP_XML_UPNP_NAMESPACE_ATTR) = UPNP_XML_UPNP_NAMESPACE;
    if (!quirks || !quirks->hasFlag(Quirk::NoSecNamespace))
        root.append_attribute(UPNP_XML_SEC_NAMESPACE_ATTR) = UPNP_XML_SEC_NAMESPACE;
    return root;
}

static std::string printDidl(const pugi::xml_document& didl, const std::shared_ptr<Quirks>& quirks)
{
    return UpnpXMLBuilder::printXml(didl, "", quirks && quirks->hasFlag(Quirk::StrictXML) ? pugi::format_no_escapes : 0);
}

int ContentDirectoryService::getStringLimit(const std::shared_ptr<Quirks>& quirks) const
{
    return quirks && quirks->getStringLimit() >= 0 ? quirks->getStringLimit() : stringLimit;
}

#ifdef HAVE_JS
static bool hasSimpleContent(pugi::xml_node node)
{
    const auto child = node.first_child();
    return !child || ((child.type() == pugi::node_pcdata || child.type() == pugi::node_cdata) && !child.next_sibling());
}

static std::string playlistTitle(const char* elements, std::string_view parentId)
{
    const UpnpException badMetadata(UPNP_E_BAD_METADATA, "Bad metadata");
    pugi::xml_document didl;
    if (!didl.load_string(elements))
        throw badMetadata;
    const auto root = didl.document_element();
    const auto container = root.first_child();
    if (!URLUtils::isNamed(root, "DIDL-Lite", UPNP_XML_DIDL_LITE_NAMESPACE) || root.next_sibling()
        || !URLUtils::isNamed(container, "container", UPNP_XML_DIDL_LITE_NAMESPACE) || container.next_sibling()
        || !container.attribute("id") || *container.attribute("id").value() || parentId != container.attribute("parentID").value())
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
    if (!title || !*title.child_value() || std::string_view(objectClass.child_value()) != UPNP_CLASS_PLAYLIST_CONTAINER)
        throw badMetadata;
    return title.child_value();
}

static int playlistObjectID(std::string_view value)
{
    int id = INVALID_OBJECT_ID;
    const auto end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, id);
    return parsed.ec == std::errc() && parsed.ptr == end && id >= CDS_ID_ROOT ? id : INVALID_OBJECT_ID;
}

static std::vector<int> playlistOrder(std::string_view value)
{
    std::vector<int> order;
    if (value.empty())
        return order;
    for (;;) {
        const auto comma = value.find(',');
        const int id = playlistObjectID(value.substr(0, comma));
        if (id <= CDS_ID_ROOT)
            throw UpnpException(UPNP_SOAP_E_INVALID_ARGS, "Invalid playlist entry ID");
        order.push_back(id);
        if (comma == std::string_view::npos)
            return order;
        value.remove_prefix(comma + 1);
    }
}

static std::shared_ptr<CdsObject> loadWriteObject(const std::shared_ptr<Database>& database,
    std::string_view value, const std::string& group, int error)
{
    const int id = playlistObjectID(value);
    if (id >= CDS_ID_ROOT) {
        try {
            return database->loadObject(id, group);
        } catch (const ObjectNotFoundException&) {
        }
    }
    throw UpnpException(error, error == UPNP_E_NO_SUCH_CONTAINER ? "No such container" : "No such object");
}

static void requireArguments(pugi::xml_node root, std::initializer_list<const char*> names)
{
    if (static_cast<std::size_t>(std::distance(root.begin(), root.end())) != names.size())
        throw UpnpException(UPNP_SOAP_E_INVALID_ARGS, "Invalid arguments");
    for (const auto* name : names) {
        const auto node = root.child(name);
        if (!node || !hasSimpleContent(node))
            throw UpnpException(UPNP_SOAP_E_INVALID_ARGS, "Invalid arguments");
    }
}

void ContentDirectoryService::doPlaylistWrite(ActionRequest& request, PlaylistAction action) const
{
    const auto& quirks = request.getQuirks();
    if (config->getArrayOption(ConfigVal::IMPORT_PLAYLISTS_WRITABLE_DIRECTORIES).empty() || !quirks->isAllowed())
        throw UpnpException(UPNP_SOAP_E_INVALID_ACTION, "Invalid Action");

    const auto req = request.getRequest();
    const auto root = req->document_element();
    int invalidCode = UPNP_SOAP_E_INVALID_ARGS;
    const char* invalidDescription = "Invalid playlist order";
    switch (action) {
    case PlaylistAction::Create:
        requireArguments(root, { "ContainerID", "Elements" });
        invalidCode = UPNP_E_BAD_METADATA;
        invalidDescription = "Bad metadata";
        break;
    case PlaylistAction::Append:
        requireArguments(root, { "ContainerID", "ObjectID" });
        invalidCode = UPNP_E_NO_SUCH_ID;
        invalidDescription = "Invalid reference item";
        break;
    case PlaylistAction::Reorder:
        requireArguments(root, { "ContainerID", "ExpectedOrder", "NewOrder" });
        break;
    case PlaylistAction::Destroy:
        requireArguments(root, { "ObjectID" });
        break;
    }

    auto response = xmlBuilder->createResponse(request.getActionName(), UPNP_DESC_CDS_SERVICE_TYPE);
    auto result = response->document_element();
    const auto target = root.child_value(action == PlaylistAction::Destroy ? "ObjectID" : "ContainerID");
    const auto missing = action == PlaylistAction::Destroy ? UPNP_E_NO_SUCH_ID : UPNP_E_NO_SUCH_CONTAINER;
    const auto restricted = action == PlaylistAction::Create || action == PlaylistAction::Append
        ? UpnpException(UPNP_E_RESTRICTED_PARENT, "Restricted parent object")
        : UpnpException(UPNP_E_RESTRICTED_OBJECT, "Restricted object");
    try {
        const auto parent = loadWriteObject(database, target, quirks->getGroup(), missing);
        if (action != PlaylistAction::Destroy && !parent->isContainer())
            throw UpnpException(UPNP_E_NO_SUCH_CONTAINER, "No such container");
        if (action == PlaylistAction::Create) {
            if (!WritablePlaylist::isRoot(config, parent, database) || !quirks->isVisible(parent->getLocation()))
                throw restricted;
            const auto title = playlistTitle(root.child_value("Elements"), target);
            if (!quirks->isVisible(WritablePlaylist::pathForTitle(parent->getLocation(), title)))
                throw restricted;
            const auto playlist = content->createPlaylist(parent, title);
            std::static_pointer_cast<CdsContainer>(playlist)->setChildCount(0);
            result.append_child("ObjectID").text().set(playlist->getID());
            pugi::xml_document didl;
            auto didlRoot = createDidlRoot(didl, quirks);
            xmlBuilder->renderObject(playlist, { "*" }, getStringLimit(quirks), didlRoot, quirks);
            result.append_child("Result").text().set(printDidl(didl, quirks).c_str());
        } else {
            const auto playlist = WritablePlaylist::source(config, parent, database);
            if (!playlist || !quirks->isVisible(playlist->getLocation()))
                throw restricted;
            if (action == PlaylistAction::Append) {
                const auto item = loadWriteObject(database, root.child_value("ObjectID"), quirks->getGroup(), UPNP_E_NO_SUCH_ID);
                if (!item->isPureItem() || !quirks->isVisible(item->getLocation()))
                    throw UpnpException(UPNP_E_NO_SUCH_ID, "No such object");
                result.append_child("NewID").text().set(content->appendPlaylistReference(parent, item));
            } else if (action == PlaylistAction::Reorder) {
                content->reorderPlaylist(parent, playlistOrder(root.child_value("ExpectedOrder")), playlistOrder(root.child_value("NewOrder")));
            } else {
                content->destroyPlaylist(parent);
            }
        }
    } catch (const UpnpException&) {
        throw;
    } catch (const std::invalid_argument&) {
        throw UpnpException(invalidCode, invalidDescription);
    } catch (const std::system_error& e) {
        log_warning("Playlist write failed: {}", EX(e));
        if (e.code() == std::errc::invalid_argument || e.code() == std::errc::file_exists)
            throw UpnpException(invalidCode, invalidDescription);
        if (e.code() == std::errc::permission_denied)
            throw restricted;
        if (action == PlaylistAction::Reorder && e.code() == std::errc::operation_not_supported)
            throw UpnpException(UPNP_E_PLAYLIST_UNSUPPORTED, "Cannot reorder the contents of this playlist");
        if (action == PlaylistAction::Reorder && e.code() == std::errc::resource_unavailable_try_again)
            throw UpnpException(UPNP_E_PLAYLIST_CHANGED, "Playlist changed; browse it again");
        throw UpnpException(UPNP_E_ACTION_FAILED, "Playlist write failed");
    } catch (const ObjectNotFoundException&) {
        throw UpnpException(missing, "No such object");
    } catch (const std::runtime_error& e) {
        log_warning("Playlist write failed: {}", EX(e));
        throw UpnpException(UPNP_E_ACTION_FAILED, "Playlist write failed");
    }
    request.setResponse(std::move(response));
}
#endif

void ContentDirectoryService::doBrowse(ActionRequest& request)
{
    log_debug("start");

    auto req = request.getRequest();
    auto reqRoot = req->document_element();

#ifdef GRBDEBUG
    if (GrbLogger::Logger.isDebugging(GRB_LOG_FAC))
        for (auto&& child : reqRoot.children()) {
            log_debug("request {} = {}", child.name(), reqRoot.child(child.name()).text().as_string());
        }
#endif

    // prepare browse parameters
    std::string objID = reqRoot.child("ObjectID").text().as_string();
    std::string browseFlag = reqRoot.child("BrowseFlag").text().as_string();
    int startingIndex = stoiString(reqRoot.child("StartingIndex").text().as_string());
    std::string filter = reqRoot.child("Filter").text().as_string();
    int requestedCount = stoiString(reqRoot.child("RequestedCount").text().as_string());
    std::string sortCriteria = reqRoot.child("SortCriteria").text().as_string();

    log_debug("Browse received parameters: ObjectID [{}] BrowseFlag [{}] StartingIndex [{}] Filter [{}] RequestedCount [{}] SortCriteria [{}]",
        objID, browseFlag, startingIndex, filter, requestedCount, sortCriteria);

    if (objID.empty())
        throw UpnpException(UPNP_E_NO_SUCH_ID, "empty object id");

    auto&& quirks = request.getQuirks();
    int objectID = stoiString(objID, CDS_ID_ROOT);
    auto arr = quirks && objectID == CDS_ID_ROOT && objID != GRB_STRINGIZE(CDS_ID_ROOT)
        ? quirks->getSamsungFeatureRoot(database, startingIndex, requestedCount, objID)
        : std::vector<std::shared_ptr<CdsObject>>();

    unsigned int flag = BROWSE_ITEMS | BROWSE_CONTAINERS | BROWSE_EXACT_CHILDCOUNT;

    if (browseFlag == "BrowseDirectChildren")
        flag |= BROWSE_DIRECT_CHILDREN;
    else if (browseFlag != "BrowseMetadata")
        throw UpnpException(UPNP_SOAP_E_INVALID_ARGS, "Invalid browse flag: " + browseFlag);

    auto parent = database->loadObject(objectID, quirks->getGroup());
    auto upnpClass = parent->getClass();
    log_debug("browse {}", upnpClass);
    if (sortCriteria.empty() && (startswith(upnpClass, UPNP_CLASS_MUSIC_ALBUM) || startswith(upnpClass, UPNP_CLASS_PLAYLIST_CONTAINER)))
        flag |= BROWSE_TRACK_SORT;
    else if (quirks->hasFlag(Quirk::ForceSortCriteriaTitle))
        sortCriteria = fmt::format("+{}", MetaEnumMapper::getMetaFieldName(MetadataFields::M_TITLE));
    if (filter.empty())
        filter = "*";
    if (config->getBoolOption(ConfigVal::SERVER_HIDE_PC_DIRECTORY))
        flag |= BROWSE_HIDE_FS_ROOT;

    auto param = BrowseParam(parent, flag);

    param.setDynamicContainers(!quirks || !quirks->hasFlag(Quirk::SamsungHideDynamic));
    param.setStartingIndex(startingIndex);
    param.setRequestedCount(requestedCount);
    param.setSortCriteria(trimString(sortCriteria));
    param.setGroup(quirks->getGroup());
    if (quirks)
        param.setForbiddenDirectories(quirks->getForbiddenDirectories());

    // Execute database browse
    try {
        if (arr.empty())
            arr = database->browse(param);
        else
            param.setTotalMatches(arr.size());
    } catch (const SearchParseException& srcEx) {
        log_warning(EX(srcEx));
        throw UpnpException(UPNP_E_INVALID_ARGUMENT, srcEx.getUserMessage());
    } catch (const DatabaseException& dbEx) {
        log_warning(EX(dbEx));
        throw UpnpException(UPNP_E_NO_SUCH_ID, dbEx.getUserMessage());
    } catch (const std::runtime_error& e) {
        log_warning(EX(e));
        throw UpnpException(UPNP_E_BAD_REQUEST, UpnpXMLBuilder::encodeEscapes(e.what()));
    }

    // build response
    pugi::xml_document didlLite;
    auto didlLiteRoot = createDidlRoot(didlLite, quirks);

    auto stringLimitClient = getStringLimit(quirks);

    for (auto&& obj : arr) {
        markPlayedItem(obj, obj->getTitle());
        xmlBuilder->renderObject(obj, splitString(filter, ','), stringLimitClient, didlLiteRoot, quirks);
    }

    std::string didlLiteXml = printDidl(didlLite, quirks);
    log_debug("didl {}", didlLiteXml);

    auto response = xmlBuilder->createResponse(request.getActionName(), UPNP_DESC_CDS_SERVICE_TYPE);
    auto respRoot = response->document_element();
    respRoot.append_child("Result").append_child(pugi::node_pcdata).set_value(didlLiteXml.c_str());
    respRoot.append_child("NumberReturned").append_child(pugi::node_pcdata).set_value(fmt::to_string(arr.size()).c_str());
    respRoot.append_child("TotalMatches").append_child(pugi::node_pcdata).set_value(fmt::to_string(param.getTotalMatches()).c_str());
    respRoot.append_child("UpdateID").append_child(pugi::node_pcdata).set_value(fmt::to_string(systemUpdateID).c_str());
    request.setResponse(std::move(response));

    log_debug("end");
}

void ContentDirectoryService::doSearch(ActionRequest& request)
{
    log_debug("start");

    auto req = request.getRequest();
    auto reqRoot = req->document_element();

#ifdef GRBDEBUG
    if (GrbLogger::Logger.isDebugging(GRB_LOG_FAC))
        for (auto&& child : reqRoot.children()) {
            log_debug("request {} = {}", child.name(), reqRoot.child(child.name()).text().as_string());
        }
#endif

    // prepare search parameters
    std::string containerID = reqRoot.child("ContainerID").text().as_string();
    std::string searchCriteria = reqRoot.child("SearchCriteria").text().as_string();
    int startingIndex = stoiString(reqRoot.child("StartingIndex").text().as_string());
    std::string filter = reqRoot.child("Filter").text().as_string();
    int requestedCount = stoiString(reqRoot.child("RequestedCount").text().as_string());
    std::string sortCriteria = reqRoot.child("SortCriteria").text().as_string();

    log_debug("Search received parameters: ContainerID [{}] SearchCriteria [{}] SortCriteria [{}] StartingIndex [{}] Filter [{}] RequestedCount [{}]",
        containerID, searchCriteria, sortCriteria, startingIndex, filter, requestedCount);

    auto&& quirks = request.getQuirks();
    pugi::xml_document didlLite;
    auto didlLiteRoot = createDidlRoot(didlLite, quirks);
    if (!quirks || quirks->hasFlag(Quirk::PvSubtitles))
        didlLiteRoot.append_attribute("xmlns:pv") = "http://www.pv.com/pvns/";
    if (sortCriteria.empty() || quirks->hasFlag(Quirk::ForceSortCriteriaTitle)) {
        sortCriteria = fmt::format("+{}", MetaEnumMapper::getMetaFieldName(MetadataFields::M_TITLE));
    }
    if (filter.empty())
        filter = "*";
    auto searchParam = SearchParam(containerID, searchCriteria, sortCriteria,
        startingIndex, requestedCount, searchableContainers, quirks->getGroup());
    if (quirks)
        searchParam.setForbiddenDirectories(quirks->getForbiddenDirectories());

    // Execute database search
    std::vector<std::shared_ptr<CdsObject>> results;
    try {
        results = database->search(searchParam);
        log_debug("Found {}/{} items", results.size(), searchParam.getTotalMatches());
    } catch (const SearchParseException& srcEx) {
        log_warning(EX(srcEx));
        throw UpnpException(UPNP_E_INVALID_ARGUMENT, srcEx.getUserMessage());
    } catch (const DatabaseException& dbEx) {
        log_warning(EX(dbEx));
        throw UpnpException(UPNP_E_NO_SUCH_ID, dbEx.getUserMessage());
    } catch (const std::runtime_error& e) {
        log_warning(EX(e));
        throw UpnpException(UPNP_E_BAD_REQUEST, UpnpXMLBuilder::encodeEscapes(e.what()));
    }

    // build response
    auto stringLimitClient = getStringLimit(quirks);

    for (auto&& cdsObject : results) {
        if (!cdsObject->isItem()) {
            xmlBuilder->renderObject(cdsObject, splitString(filter, ','), stringLimitClient, didlLiteRoot, quirks);
            continue;
        }

        std::string title = cdsObject->getTitle();
        if (!titleSegments.empty()) {
            std::vector<std::string> values;
            for (auto&& segment : titleSegments) {
                auto mtField = MetaEnumMapper::remapMetaDataField(segment);
                auto value = (mtField != MetadataFields::M_MAX) ? cdsObject->getMetaData(mtField) : cdsObject->getMetaData(segment);
                if (!value.empty())
                    values.push_back(value);
            }
            if (!values.empty())
                title = fmt::format("{}", fmt::join(values, resultSeparator));
        }

        markPlayedItem(cdsObject, title);
        xmlBuilder->renderObject(cdsObject, splitString(filter, ','), stringLimitClient, didlLiteRoot, quirks);
    }

    std::string didlLiteXml = printDidl(didlLite, quirks);
    log_debug("didl {}", didlLiteXml);

    auto response = xmlBuilder->createResponse(request.getActionName(), UPNP_DESC_CDS_SERVICE_TYPE);
    auto respRoot = response->document_element();
    respRoot.append_child("Result").append_child(pugi::node_pcdata).set_value(didlLiteXml.c_str());
    respRoot.append_child("NumberReturned").append_child(pugi::node_pcdata).set_value(fmt::to_string(results.size()).c_str());
    respRoot.append_child("TotalMatches").append_child(pugi::node_pcdata).set_value(fmt::to_string(searchParam.getTotalMatches()).c_str());
    respRoot.append_child("UpdateID").append_child(pugi::node_pcdata).set_value(fmt::to_string(systemUpdateID).c_str());
    request.setResponse(std::move(response));

    log_debug("end");
}

static const auto markContentMap = std::map<std::string, std::string> {
    { DEFAULT_MARK_PLAYED_CONTENT_VIDEO, UPNP_CLASS_VIDEO_ITEM },
    { DEFAULT_MARK_PLAYED_CONTENT_AUDIO, UPNP_CLASS_AUDIO_ITEM },
    { DEFAULT_MARK_PLAYED_CONTENT_IMAGE, UPNP_CLASS_IMAGE_ITEM },
};

void ContentDirectoryService::markPlayedItem(const std::shared_ptr<CdsObject>& cdsObject, std::string title) const
{
    // Return early if object is not an item
    if (!cdsObject->isItem())
        return;

    auto item = std::static_pointer_cast<CdsItem>(cdsObject);
    auto playStatus = item->getPlayStatus();
    if (config->getBoolOption(ConfigVal::SERVER_EXTOPTS_MARK_PLAYED_ITEMS_ENABLED) && playStatus && playStatus->getPlayCount() > 0) {
        std::vector<std::string> markList = config->getArrayOption(ConfigVal::SERVER_EXTOPTS_MARK_PLAYED_ITEMS_CONTENT_LIST);
        bool mark = std::any_of(markList.begin(), markList.end(), [&](auto&& i) { return startswith(item->getClass(), markContentMap.at(i)); });
        if (mark) {
            if (config->getBoolOption(ConfigVal::SERVER_EXTOPTS_MARK_PLAYED_ITEMS_STRING_MODE_PREPEND))
                title = config->getOption(ConfigVal::SERVER_EXTOPTS_MARK_PLAYED_ITEMS_STRING).append(title);
            else
                title.append(config->getOption(ConfigVal::SERVER_EXTOPTS_MARK_PLAYED_ITEMS_STRING));
        }
    }

    // Always update title
    item->setTitle(title);
}

void ContentDirectoryService::doGetSearchCapabilities(ActionRequest& request) const
{
    log_debug("start");

    auto response = xmlBuilder->createResponse(request.getActionName(), UPNP_DESC_CDS_SERVICE_TYPE);
    auto root = response->document_element();
    root.append_child("SearchCaps").append_child(pugi::node_pcdata).set_value(SQLDatabase::getSearchCapabilities().c_str());
    request.setResponse(std::move(response));

    log_debug("end");
}

void ContentDirectoryService::doGetSortCapabilities(ActionRequest& request) const
{
    log_debug("start");

    auto response = xmlBuilder->createResponse(request.getActionName(), UPNP_DESC_CDS_SERVICE_TYPE);
    auto root = response->document_element();
    root.append_child("SortCaps").append_child(pugi::node_pcdata).set_value(SQLDatabase::getSortCapabilities().c_str());
    request.setResponse(std::move(response));

    log_debug("end");
}

void ContentDirectoryService::doGetFeatureList(ActionRequest& request) const
{
    log_debug("start");

    auto response = xmlBuilder->createResponse(request.getActionName(), UPNP_DESC_CDS_SERVICE_TYPE);
    auto root = response->document_element();
    pugi::xml_document respRoot;
    auto features = respRoot.append_child("Features");
    features.append_attribute("xmlns") = "urn:schemas-upnp-org:av:avs";
    features.append_attribute("xmlns:xsi") = "http://www.w3.org/2001/XMLSchema-instance";
    features.append_attribute("xsi:schemaLocation") = "urn:schemas-upnp-org:av:avs http://www.upnp.org/schemas/av/avs.xsd";
    auto&& quirks = request.getQuirks();
    if (quirks)
        quirks->getShortCutList(database, features);
    root.append_child("FeatureList").append_child(pugi::node_pcdata).set_value(UpnpXMLBuilder::printXml(respRoot, "", 0).c_str());
    request.setResponse(std::move(response));

    log_debug("end");
}

void ContentDirectoryService::doGetSortExtensionCapabilities(ActionRequest& request) const
{
    log_debug("start");

    auto&& quirks = request.getQuirks();
    if (quirks && quirks->hasFlag(Quirk::NoSortExtensionCapabilities))
        throw UpnpException(UPNP_SOAP_E_INVALID_ACTION, "Invalid Action");

    auto response = xmlBuilder->createResponse(request.getActionName(), UPNP_DESC_CDS_SERVICE_TYPE);
    auto root = response->document_element();
    root.append_child("SortExtensionCaps").append_child(pugi::node_pcdata).set_value("+,-"); // TIME+, TIME-
    request.setResponse(std::move(response));

    log_debug("end");
}

void ContentDirectoryService::doGetSystemUpdateID(ActionRequest& request) const
{
    log_debug("start");

    auto response = xmlBuilder->createResponse(request.getActionName(), UPNP_DESC_CDS_SERVICE_TYPE);
    auto root = response->document_element();
    root.append_child("Id").append_child(pugi::node_pcdata).set_value(fmt::to_string(systemUpdateID).c_str());
    request.setResponse(std::move(response));

    log_debug("end");
}

void ContentDirectoryService::doSamsungBookmark(ActionRequest& request) const
{
    log_debug("start");

    request.getQuirks()->saveSamsungBookMarkedPosition(database, request);

    log_debug("end");
}

void ContentDirectoryService::doSamsungFeatureList(ActionRequest& request)
{
    log_debug("start");

    request.getQuirks()->getSamsungFeatureList(request);

    log_debug("end");
}

void ContentDirectoryService::doSamsungGetObjectIDfromIndex(ActionRequest& request)
{
    log_debug("start");

    request.getQuirks()->getSamsungObjectIDfromIndex(request);

    log_debug("end");
}

void ContentDirectoryService::doSamsungGetIndexfromRID(ActionRequest& request)
{
    log_debug("start");

    request.getQuirks()->getSamsungIndexfromRID(request);

    log_debug("end");
}

bool ContentDirectoryService::processSubscriptionRequest(const SubscriptionRequest& request) const
{
    log_debug("start");

    auto propset = xmlBuilder->createEventPropertySet();
    auto property = propset->document_element().first_child();
    property.append_child("SystemUpdateID").append_child(pugi::node_pcdata).set_value(fmt::to_string(systemUpdateID).c_str());
    auto obj = database->loadObject(0, DEFAULT_CLIENT_GROUP);
    auto cont = std::static_pointer_cast<CdsContainer>(obj);
    property.append_child("ContainerUpdateIDs").append_child(pugi::node_pcdata).set_value(fmt::format("0,{}", cont->getUpdateID()).c_str());

    std::string xml = UpnpXMLBuilder::printXml(*propset, "", 0);

    return UPNP_E_SUCCESS == GrbUpnpAcceptSubscription( //
               deviceHandle, config->getOption(ConfigVal::SERVER_UDN), //
               serviceID, xml, request.getSubscriptionID());
}

bool ContentDirectoryService::sendSubscriptionUpdate(const std::string& containerUpdateIDsCsv)
{
    log_debug("start {}", containerUpdateIDsCsv);

    systemUpdateID++;

    auto propset = xmlBuilder->createEventPropertySet();
    auto property = propset->document_element().first_child();
    property.append_child("ContainerUpdateIDs").append_child(pugi::node_pcdata).set_value(containerUpdateIDsCsv.c_str());
    property.append_child("SystemUpdateID").append_child(pugi::node_pcdata).set_value(fmt::to_string(systemUpdateID).c_str());

    std::string xml = UpnpXMLBuilder::printXml(*propset, "", 0);
    return UPNP_E_SUCCESS == GrbUpnpNotify( //
               deviceHandle, config->getOption(ConfigVal::SERVER_UDN), //
               serviceID, xml);
}
