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
#include <utility>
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
    actionMap.emplace("X_gerbera.io_UpdatePlaylist", [this](ActionRequest& r) { doPlaylistWrite(r, PlaylistAction::Update); });
    actionMap.emplace("X_gerbera.io_MovePlaylist", [this](ActionRequest& r) { doPlaylistWrite(r, PlaylistAction::Move); });
    actionMap.emplace("CreateReference", [this](ActionRequest& r) { doPlaylistWrite(r, PlaylistAction::Append); });
#endif
    titleSegments = this->config->getArrayOption(ConfigVal::UPNP_SEARCH_ITEM_SEGMENTS);
    resultSeparator = this->config->getOption(ConfigVal::UPNP_SEARCH_SEPARATOR);
    searchableContainers = this->config->getBoolOption(ConfigVal::UPNP_SEARCH_CONTAINER_FLAG);
}

#ifdef HAVE_JS
class ContentDirectoryService::PlaylistWriteRequest {
public:
    PlaylistWriteRequest(const ActionRequest& request, Database& database, PlaylistAction action)
        : database(database)
        , group(request.getQuirks()->getGroup())
        , document(request.getRequest())
        , root(document->document_element())
    {
        switch (action) {
        case PlaylistAction::Create:
            requireArguments({ "ContainerID", "Elements" });
            break;
        case PlaylistAction::Append:
            requireArguments({ "ContainerID", "ObjectID" });
            break;
        case PlaylistAction::Move:
            requireArguments({ "ObjectID", "DestinationID", "ReplaceID" });
            break;
        case PlaylistAction::Reorder:
        case PlaylistAction::Update:
            requireArguments({ "ContainerID", "ExpectedOrder", "NewOrder" });
            break;
        case PlaylistAction::Destroy:
            requireArguments({ "ObjectID" });
            break;
        }
    }

    std::shared_ptr<CdsObject> parent(const char* name = "ContainerID") const
    {
        auto object = loadObject(name, UPNP_E_NO_SUCH_CONTAINER);
        if (!object->isContainer())
            throw UpnpException(UPNP_E_NO_SUCH_CONTAINER, "No such container");
        return object;
    }

    std::shared_ptr<CdsObject> item() const { return loadObject("ObjectID", UPNP_E_NO_SUCH_ID); }
    int replacement() const
    {
        const std::string_view value = root.child_value("ReplaceID");
        if (value.empty())
            return INVALID_OBJECT_ID;
        const int id = objectID(value);
        if (id <= CDS_ID_ROOT)
            throw UpnpException(UPNP_SOAP_E_INVALID_ARGS, "Invalid replacement playlist ID");
        return id;
    }
    std::pair<std::string, bool> creationMetadata() const;
    std::vector<int> order(const char* name) const;

private:
    static bool hasSimpleContent(pugi::xml_node node);
    static int objectID(std::string_view value);
    void requireArguments(std::initializer_list<const char*> names) const;
    std::shared_ptr<CdsObject> loadObject(const char* name, int error) const;

    Database& database;
    std::string group;
    std::unique_ptr<pugi::xml_document> document;
    pugi::xml_node root;
};

bool ContentDirectoryService::PlaylistWriteRequest::hasSimpleContent(pugi::xml_node node)
{
    const auto child = node.first_child();
    return !child || ((child.type() == pugi::node_pcdata || child.type() == pugi::node_cdata) && !child.next_sibling());
}

std::pair<std::string, bool> ContentDirectoryService::PlaylistWriteRequest::creationMetadata() const
{
    const UpnpException badMetadata(UPNP_E_BAD_METADATA, "Bad metadata");
    pugi::xml_document didl;
    if (!didl.load_string(root.child_value("Elements")))
        throw badMetadata;
    const auto didlRoot = didl.document_element();
    const auto container = didlRoot.first_child();
    if (!URLUtils::isNamed(didlRoot, "DIDL-Lite", UPNP_XML_DIDL_LITE_NAMESPACE) || didlRoot.next_sibling()
        || !URLUtils::isNamed(container, "container", UPNP_XML_DIDL_LITE_NAMESPACE) || container.next_sibling()
        || !container.attribute("id") || *container.attribute("id").value() || std::string_view(root.child_value("ContainerID")) != container.attribute("parentID").value())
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
    if (!title || !*title.child_value() || (cls != UPNP_CLASS_PLAYLIST_CONTAINER && cls != UPNP_CLASS_CONTAINER_FOLDER))
        throw badMetadata;
    return { title.child_value(), cls == UPNP_CLASS_CONTAINER_FOLDER };
}

int ContentDirectoryService::PlaylistWriteRequest::objectID(std::string_view value)
{
    int id = INVALID_OBJECT_ID;
    const auto end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, id);
    return parsed.ec == std::errc() && parsed.ptr == end && id >= CDS_ID_ROOT ? id : INVALID_OBJECT_ID;
}

std::vector<int> ContentDirectoryService::PlaylistWriteRequest::order(const char* name) const
{
    std::string_view value = root.child_value(name);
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

std::shared_ptr<CdsObject> ContentDirectoryService::PlaylistWriteRequest::loadObject(const char* name, int error) const
{
    const int id = objectID(root.child_value(name));
    if (id >= CDS_ID_ROOT) {
        try {
            return database.loadObject(id, group);
        } catch (const ObjectNotFoundException&) {
        }
    }
    throw UpnpException(error, error == UPNP_E_NO_SUCH_CONTAINER ? "No such container" : "No such object");
}

void ContentDirectoryService::PlaylistWriteRequest::requireArguments(std::initializer_list<const char*> names) const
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
    const auto catalog = content->getContext()->getWritablePlaylists();
    if (!catalog->isEnabled() || !quirks->isAllowed())
        throw UpnpException(UPNP_SOAP_E_INVALID_ACTION, "Invalid Action");

    const PlaylistWriteRequest args(request, *database, action);
    const auto invalid = action == PlaylistAction::Create ? UpnpException(UPNP_E_BAD_METADATA, "Bad metadata")
        : action == PlaylistAction::Append                ? UpnpException(UPNP_E_NO_SUCH_ID, "Invalid reference item")
                                                          : UpnpException(UPNP_SOAP_E_INVALID_ARGS, "Invalid playlist order");
    auto response = xmlBuilder->createResponse(request.getActionName(), UPNP_DESC_CDS_SERVICE_TYPE);
    auto result = response->document_element();
    const bool objectTarget = action == PlaylistAction::Destroy || action == PlaylistAction::Move;
    const auto missing = objectTarget ? UPNP_E_NO_SUCH_ID : UPNP_E_NO_SUCH_CONTAINER;
    const auto restricted = action == PlaylistAction::Create || action == PlaylistAction::Append
        ? UpnpException(UPNP_E_RESTRICTED_PARENT, "Restricted parent object")
        : UpnpException(UPNP_E_RESTRICTED_OBJECT, "Restricted object");
    bool editingEntries = action == PlaylistAction::Reorder || action == PlaylistAction::Update;
    try {
        const auto target = objectTarget ? args.item() : args.parent();
        const auto occurrenceParent = action == PlaylistAction::Destroy ? catalog->occurrenceParent(*target) : nullptr;
        const auto& parent = occurrenceParent ? occurrenceParent : target;
        if (action == PlaylistAction::Create) {
            if (!quirks->isVisible(parent->getLocation()))
                throw restricted;
            const auto [title, folder] = args.creationMetadata();
            if (!catalog->isRoot(*parent, folder))
                throw restricted;
            const auto path = folder ? WritablePlaylist::folderPathForTitle(parent->getLocation(), title) : WritablePlaylist::pathForTitle(parent->getLocation(), title);
            if (!quirks->isVisible(path))
                throw restricted;
            const auto created = content->createPlaylist(parent, title, folder);
            std::static_pointer_cast<CdsContainer>(created)->setChildCount(0);
            result.append_child("ObjectID").text().set(created->getID());
            result.append_child("Result").text().set(xmlBuilder->renderDidl({ created }, { "*" }, stringLimit, quirks).c_str());
        } else {
            const auto playlist = catalog->source(*parent);
            if (!playlist || !quirks->isVisible(playlist->getLocation()))
                throw restricted;
            if (action == PlaylistAction::Append) {
                const auto item = args.item();
                if (!item->isPureItem() || !quirks->isVisible(item->getLocation()))
                    throw UpnpException(UPNP_E_NO_SUCH_ID, "No such object");
                result.append_child("NewID").text().set(content->appendPlaylistReference(parent, item));
            } else if (action == PlaylistAction::Move) {
                const auto destination = args.parent("DestinationID");
                if (!catalog->isRoot(*destination) || !quirks->isVisible(destination->getLocation())
                    || !quirks->isVisible(destination->getLocation() / playlist->getLocation().filename()))
                    throw restricted;
                result.append_child("NewID").text().set(content->movePlaylist(parent, destination, args.replacement()));
            } else if (editingEntries) {
                content->updatePlaylist(parent, args.order("ExpectedOrder"), args.order("NewOrder"), action == PlaylistAction::Update);
            } else if (occurrenceParent) {
                editingEntries = true;
                if (!quirks->isVisible(target->getLocation()))
                    throw restricted;
                auto browse = BrowseParam(parent, BROWSE_DIRECT_CHILDREN | BROWSE_ITEMS | BROWSE_TRACK_SORT);
                std::vector<int> expected;
                std::vector<int> desired;
                for (const auto& entry : database->browse(browse)) {
                    expected.push_back(entry->getID());
                    if (entry->getID() != target->getID())
                        desired.push_back(entry->getID());
                }
                if (desired.size() == expected.size())
                    throw UpnpException(UPNP_E_NO_SUCH_ID, "No such playlist occurrence");
                content->updatePlaylist(parent, expected, desired, true);
            } else {
                content->destroyPlaylist(parent);
            }
        }
    } catch (const UpnpException&) {
        throw;
    } catch (const std::invalid_argument&) {
        throw invalid;
    } catch (const std::system_error& e) {
        log_warning("Playlist write failed: {}", EX(e));
        if (action == PlaylistAction::Move && (e.code() == std::errc::file_exists || e.code() == std::errc::no_such_file_or_directory))
            throw UpnpException(UPNP_E_PLAYLIST_CHANGED, "Playlist destination changed");
        if (e.code() == std::errc::invalid_argument || e.code() == std::errc::file_exists)
            throw invalid;
        if (e.code() == std::errc::permission_denied)
            throw restricted;
        if ((editingEntries || action == PlaylistAction::Move) && e.code() == std::errc::operation_not_supported)
            throw UpnpException(UPNP_E_PLAYLIST_UNSUPPORTED, "Cannot edit the contents of this playlist");
        if ((editingEntries || action == PlaylistAction::Move) && e.code() == std::errc::resource_unavailable_try_again)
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

    for (const auto& obj : arr)
        markPlayedItem(obj, obj->getTitle());

    setBrowseResponse(request, arr, filter, param.getTotalMatches());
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

    for (auto&& cdsObject : results) {
        if (!cdsObject->isItem())
            continue;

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
    }

    setBrowseResponse(request, results, filter, searchParam.getTotalMatches());
    log_debug("end");
}

void ContentDirectoryService::setBrowseResponse(ActionRequest& request, const std::vector<std::shared_ptr<CdsObject>>& objects,
    const std::string& filter, int totalMatches) const
{
    const auto didlLiteXml = xmlBuilder->renderDidl(objects, splitString(filter, ','), stringLimit, request.getQuirks(), request.getActionName() == "Search");
    log_debug("didl {}", didlLiteXml);

    auto response = xmlBuilder->createResponse(request.getActionName(), UPNP_DESC_CDS_SERVICE_TYPE);
    auto respRoot = response->document_element();
    respRoot.append_child("Result").append_child(pugi::node_pcdata).set_value(didlLiteXml.c_str());
    respRoot.append_child("NumberReturned").append_child(pugi::node_pcdata).set_value(fmt::to_string(objects.size()).c_str());
    respRoot.append_child("TotalMatches").append_child(pugi::node_pcdata).set_value(fmt::to_string(totalMatches).c_str());
    respRoot.append_child("UpdateID").append_child(pugi::node_pcdata).set_value(fmt::to_string(systemUpdateID).c_str());
    request.setResponse(std::move(response));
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
