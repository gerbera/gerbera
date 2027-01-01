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

#include <utility>
#include <vector>

#include "action_request.h"
#include "cds/cds_container.h"
#include "cds/cds_item.h"
#include "config/config.h"
#include "config/config_val.h"
#include "content/content.h"
#include "context.h"
#include "database/database.h"
#include "database/db_param.h"
#include "database/sql_database.h"
#include "exceptions.h"
#include "subscription_request.h"
#include "upnp/clients.h"
#include "upnp/compat.h"
#include "upnp/quirks.h"
#include "upnp/upnp_common.h"
#include "upnp/xml_builder.h"
#include "util/tools.h"

#ifdef HAVE_JS
#include "content/writable_playlist.h"
#include "content/writable_playlist_catalog.h"
#include "upnp/playlist_write_request.h"

#include <system_error>
#endif

const static std::map<int, std::string> upnpErrorText {
    { UPNP_SOAP_E_INVALID_ACTION, "Invalid Action" },
    { UPNP_E_NO_SUCH_ID, UPNP_MSG_NO_SUCH_OBJECT },
    { UPNP_E_NO_SUCH_CONTAINER, UPNP_MSG_NO_SUCH_CONTAINER },
    { UPNP_E_BAD_REQUEST, "Bad Request" },
    { UPNP_E_INVALID_ARGUMENT, "Invalid Argument" },

    { UPNP_E_BAD_METADATA, "Bad Metadata" },
    { UPNP_SOAP_E_INVALID_ARGS, "Invalid SOAP Arguments" },

    { UPNP_E_RESTRICTED_PARENT, "Restricted Parent Object" },
    { UPNP_E_RESTRICTED_OBJECT, "Restricted Object" },

    { UPNP_E_PLAYLIST_CHANGED, "Playlist Changed" },
    { UPNP_E_PLAYLIST_UNSUPPORTED, "Cannot Edit the Contents of this Playlist" },
    { UPNP_E_ACTION_FAILED, "Playlist write failed" },

};

#define throw_upnp_exception(code, msg) throw UpnpException((code), fmt::format("{}: {}", upnpErrorText.at((code)), (msg)))

ContentDirectoryService::ContentDirectoryService(std::shared_ptr<Content> content,
    std::shared_ptr<UpnpXMLBuilder> xmlBuilder, UpnpDevice_Handle deviceHandle,
    int stringLimit, bool offline)
    : UpnpService(content->getContext()->getConfig(), std::move(xmlBuilder), deviceHandle, UPNP_DESC_CDS_SERVICE_ID, offline)
    , stringLimit(stringLimit)
    , database(content->getContext()->getDatabase())
#ifdef HAVE_JS
    , content(std::move(content))
#endif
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
#ifdef HAVE_JS
        { UPNP_ACTION_CREATE_OBJECT, [this](ActionRequest& r) { doPlaylistCreate(r); } },
        { UPNP_ACTION_DESTROY_OBJECT, [this](ActionRequest& r) { doPlaylistWrite(r, PlaylistAction::Destroy); } },
        { UPNP_ACTION_REORDER_PLAYLIST, [this](ActionRequest& r) { doPlaylistWrite(r, PlaylistAction::Reorder); } },
        { UPNP_ACTION_UPDATE_PLAYLIST, [this](ActionRequest& r) { doPlaylistWrite(r, PlaylistAction::Update); } },
        { UPNP_ACTION_MOVE_PLAYLIST, [this](ActionRequest& r) { doPlaylistMove(r); } },
        { UPNP_ACTION_CREATE_REFERENCE, [this](ActionRequest& r) { doPlaylistWrite(r, PlaylistAction::Append); } },
        { UPNP_ACTION_APPEND_PLAYLIST, [this](ActionRequest& r) { doPlaylistWrite(r, PlaylistAction::AppendBatch); } },
#endif
    };
    titleSegments = this->config->getArrayOption(ConfigVal::UPNP_SEARCH_ITEM_SEGMENTS);
    resultSeparator = this->config->getOption(ConfigVal::UPNP_SEARCH_SEPARATOR);
    searchableContainers = this->config->getBoolOption(ConfigVal::UPNP_SEARCH_CONTAINER_FLAG);
}

#ifdef HAVE_JS

void ContentDirectoryService::doPlaylistCreate(ActionRequest& request) const
{
    const auto& quirks = request.getQuirks();
    const auto catalog = content->getContext()->getWritablePlaylists();
    if (!catalog->isEnabled() || !quirks->isAllowed())
        throw_upnp_exception(UPNP_SOAP_E_INVALID_ACTION, "PlaylistCreate");

    const PlaylistWriteRequest args(request, database, PlaylistAction::Create);
    auto response = xmlBuilder->createResponse(request.getActionName(), UPNP_DESC_CDS_SERVICE_TYPE);
    auto result = response->document_element();
    try {
        const auto parent = args.parent();
        // Create new playlist file if access is not restricted
        if (!quirks->isVisible(parent->getLocation()))
            throw_upnp_exception(UPNP_E_RESTRICTED_PARENT, "Invisible Create Parent");
        const auto [title, folder] = args.creationMetadata();
        if (!catalog->isRoot(parent, folder))
            throw_upnp_exception(UPNP_E_RESTRICTED_PARENT, "No Root Catalog");
        const auto path = folder ? WritablePlaylist::folderPathForTitle(parent->getLocation(), title) : WritablePlaylist::pathForTitle(parent->getLocation(), title);
        if (!quirks->isVisible(path))
            throw_upnp_exception(UPNP_E_RESTRICTED_PARENT, "Invisible Create Path");
        const auto created = content->createPlaylist(parent, title, folder);
        std::static_pointer_cast<CdsContainer>(created)->setChildCount(0);
        result.append_child(UPNP_ARG_OBJECT_ID).text().set(created->getID());
        result.append_child("Result").text().set(xmlBuilder->renderDidl({ created }, { "*" }, stringLimit, quirks).c_str());
    } catch (const UpnpException&) {
        throw;
    } catch (const std::invalid_argument& ia) {
        log_warning("Playlist create failed: {}", EX(ia));
        throw_upnp_exception(UPNP_E_BAD_METADATA, "Invalid Create Argument");
    } catch (const std::system_error& e) {
        log_warning("Playlist create failed: {}", EX(e));
        if (e.code() == std::errc::invalid_argument || e.code() == std::errc::file_exists)
            throw_upnp_exception(UPNP_E_BAD_METADATA, "Invalid Create Reference");
        if (e.code() == std::errc::permission_denied)
            throw_upnp_exception(UPNP_E_RESTRICTED_PARENT, "Create Permission Denied");
        throw_upnp_exception(UPNP_E_ACTION_FAILED, e.what());
    } catch (const ObjectNotFoundException&) {
        throw_upnp_exception(UPNP_E_NO_SUCH_CONTAINER, "No Create Playlist Occurrence");
    } catch (const std::runtime_error& e) {
        log_warning("Playlist create failed: {}", EX(e));
        throw_upnp_exception(UPNP_E_ACTION_FAILED, e.what());
    }
    request.setResponse(std::move(response));
}

void ContentDirectoryService::doPlaylistMove(ActionRequest& request) const
{
    const auto& quirks = request.getQuirks();
    const auto catalog = content->getContext()->getWritablePlaylists();
    if (!catalog->isEnabled() || !quirks->isAllowed())
        throw_upnp_exception(UPNP_SOAP_E_INVALID_ACTION, "PlaylistMove");

    const PlaylistWriteRequest args(request, database, PlaylistAction::Move);
    auto response = xmlBuilder->createResponse(request.getActionName(), UPNP_DESC_CDS_SERVICE_TYPE);
    auto result = response->document_element();
    try {
        const auto target = args.item();
        // Create or update playlist entry if access is not restricted
        const auto playlist = catalog->source(target);
        if (!playlist || !quirks->isVisible(playlist->getLocation()))
            throw_upnp_exception(UPNP_E_RESTRICTED_OBJECT, "Invisible Move Target");
        const auto destination = args.parent(UPNP_ARG_DESTINATION_ID);
        if (!catalog->isRoot(destination)
            || !quirks->isVisible(destination->getLocation())
            || !quirks->isVisible(destination->getLocation() / playlist->getLocation().filename()))
            throw_upnp_exception(UPNP_E_RESTRICTED_OBJECT, "Wrong Move Target");
        result.append_child(UPNP_ARG_NEW_ID).text().set(content->movePlaylist(target, destination, args.replacement()));
    } catch (const UpnpException&) {
        throw;
    } catch (const std::invalid_argument& ia) {
        log_warning("Playlist move failed: {}", EX(ia));
        throw_upnp_exception(UPNP_SOAP_E_INVALID_ARGS, "Invalid Move Argument");
    } catch (const std::system_error& e) {
        log_warning("Playlist move failed: {}", EX(e));
        if (e.code() == std::errc::file_exists || e.code() == std::errc::no_such_file_or_directory)
            throw_upnp_exception(UPNP_E_PLAYLIST_CHANGED, "Move Destination Changed");
        if (e.code() == std::errc::invalid_argument)
            throw_upnp_exception(UPNP_SOAP_E_INVALID_ARGS, "Invalid Move Reference");
        if (e.code() == std::errc::permission_denied)
            throw_upnp_exception(UPNP_E_RESTRICTED_OBJECT, "Move Permission Denied");
        if (e.code() == std::errc::operation_not_supported)
            throw_upnp_exception(UPNP_E_PLAYLIST_UNSUPPORTED, "Move Operation Not Supported");
        if (e.code() == std::errc::resource_unavailable_try_again)
            throw_upnp_exception(UPNP_E_PLAYLIST_CHANGED, "Move Playlist Changed");
        throw_upnp_exception(UPNP_E_ACTION_FAILED, e.what());
    } catch (const ObjectNotFoundException&) {
        throw_upnp_exception(UPNP_E_NO_SUCH_ID, "No Move Playlist Occurrence");
    } catch (const std::runtime_error& e) {
        log_warning("Playlist move failed: {}", EX(e));
        throw_upnp_exception(UPNP_E_ACTION_FAILED, e.what());
    }
    request.setResponse(std::move(response));
}

void ContentDirectoryService::doPlaylistWrite(ActionRequest& request, PlaylistAction action) const
{
    const auto& quirks = request.getQuirks();
    const auto catalog = content->getContext()->getWritablePlaylists();
    if (!catalog->isEnabled() || !quirks->isAllowed())
        throw_upnp_exception(UPNP_SOAP_E_INVALID_ACTION, "PlaylistWrite");

    const PlaylistWriteRequest args(request, database, action);
    const bool appending = action == PlaylistAction::Append || action == PlaylistAction::AppendBatch;
    const auto invalid = appending ? UPNP_E_NO_SUCH_ID : UPNP_SOAP_E_INVALID_ARGS;
    auto response = xmlBuilder->createResponse(request.getActionName(), UPNP_DESC_CDS_SERVICE_TYPE);
    auto result = response->document_element();
    const bool objectTarget = action == PlaylistAction::Destroy;
    const auto missing = objectTarget ? UPNP_E_NO_SUCH_ID : UPNP_E_NO_SUCH_CONTAINER;
    const auto restricted = appending ? UPNP_E_RESTRICTED_PARENT : UPNP_E_RESTRICTED_OBJECT;
    bool editingEntries = action == PlaylistAction::Reorder || action == PlaylistAction::Update || action == PlaylistAction::AppendBatch;
    try {
        const auto target = objectTarget ? args.item() : args.parent();
        const auto occurrenceParent = action == PlaylistAction::Destroy ? catalog->occurrenceParent(target) : nullptr;
        const auto& parent = occurrenceParent ? occurrenceParent : target;
        // Create or update playlist entry if access is not restricted
        const auto playlist = catalog->source(parent);
        if (!playlist || !quirks->isVisible(playlist->getLocation()))
            throw_upnp_exception(restricted, "Invisible Parent");
        if (appending) {
            const auto sources = args.sources();
            for (const auto& item : sources) {
                if (!item->isPureItem() || !quirks->isVisible(item->getLocation()))
                    throw_upnp_exception(UPNP_E_NO_SUCH_ID, "Wrong Source");
            }
            if (action == PlaylistAction::Append)
                result.append_child(UPNP_ARG_NEW_ID).text().set(content->appendPlaylistReference(parent, sources.front()));
            else
                content->appendPlaylistReferences(parent, args.order(UPNP_ARG_EXPECTED_ORDER), sources);
        } else if (action == PlaylistAction::Move) {
            throw_upnp_exception(UPNP_SOAP_E_INVALID_ACTION, "PlaylistMove");
        } else if (editingEntries) {
            content->updatePlaylist(parent, args.order(UPNP_ARG_EXPECTED_ORDER), args.order(UPNP_ARG_NEW_ORDER), action == PlaylistAction::Update);
        } else if (occurrenceParent) {
            editingEntries = true;
            if (!quirks->isVisible(target->getLocation()))
                throw_upnp_exception(restricted, "Invisible Target");
            auto browse = BrowseParam(parent, BROWSE_DIRECT_CHILDREN | BROWSE_ITEMS | BROWSE_TRACK_SORT);
            std::vector<int> expected;
            std::vector<int> desired;
            for (const auto& entry : database->browse(browse)) {
                expected.push_back(entry->getID());
                if (entry->getID() != target->getID())
                    desired.push_back(entry->getID());
            }
            if (desired.size() == expected.size())
                throw_upnp_exception(UPNP_E_NO_SUCH_ID, "No Playlist Occurrence");
            content->updatePlaylist(parent, expected, desired, true);
        } else {
            content->destroyPlaylist(parent);
        }
    } catch (const UpnpException&) {
        throw;
    } catch (const std::invalid_argument& ia) {
        log_warning("Playlist write failed: {}", EX(ia));
        throw_upnp_exception(invalid, "Invalid argument");
    } catch (const std::system_error& e) {
        log_warning("Playlist write failed: {}", EX(e));
        if (e.code() == std::errc::invalid_argument || e.code() == std::errc::file_exists)
            throw_upnp_exception(invalid, "Invalid Reference");
        if (e.code() == std::errc::permission_denied)
            throw_upnp_exception(restricted, "Permission Denied");
        if (editingEntries && e.code() == std::errc::operation_not_supported)
            throw_upnp_exception(UPNP_E_PLAYLIST_UNSUPPORTED, "Operation Not Supported");
        if (editingEntries && e.code() == std::errc::resource_unavailable_try_again)
            throw_upnp_exception(UPNP_E_PLAYLIST_CHANGED, "Playlist Changed");
        throw_upnp_exception(UPNP_E_ACTION_FAILED, e.what());
    } catch (const ObjectNotFoundException&) {
        throw_upnp_exception(missing, "No Playlist Occurrence");
    } catch (const std::runtime_error& e) {
        log_warning("Playlist write failed: {}", EX(e));
        throw_upnp_exception(UPNP_E_ACTION_FAILED, e.what());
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
    std::string objID = reqRoot.child(UPNP_ARG_OBJECT_ID).text().as_string();
    std::string browseFlag = reqRoot.child("BrowseFlag").text().as_string();
    int startingIndex = stoiString(reqRoot.child("StartingIndex").text().as_string());
    std::string filter = reqRoot.child("Filter").text().as_string();
    int requestedCount = stoiString(reqRoot.child("RequestedCount").text().as_string());
    std::string sortCriteria = reqRoot.child("SortCriteria").text().as_string();

    log_debug("Browse received parameters: ObjectID [{}] BrowseFlag [{}] StartingIndex [{}] Filter [{}] RequestedCount [{}] SortCriteria [{}]",
        objID, browseFlag, startingIndex, filter, requestedCount, sortCriteria);

    if (objID.empty())
        throw_upnp_exception(UPNP_E_NO_SUCH_ID, "Empty Object Id");

    auto&& quirks = request.getQuirks();
    int objectID = stoiString(objID, CDS_ID_ROOT);
    auto arr = quirks && objectID == CDS_ID_ROOT && objID != GRB_STRINGIZE(CDS_ID_ROOT)
        ? quirks->getSamsungFeatureRoot(database, startingIndex, requestedCount, objID)
        : std::vector<std::shared_ptr<CdsObject>>();
    log_debug("browse {}", objectID);

    unsigned int flag = BROWSE_ITEMS | BROWSE_CONTAINERS | BROWSE_EXACT_CHILDCOUNT;

    if (browseFlag == "BrowseDirectChildren")
        flag |= BROWSE_DIRECT_CHILDREN;
    else if (browseFlag != "BrowseMetadata")
        throw_upnp_exception(UPNP_SOAP_E_INVALID_ARGS, "Invalid browse flag: " + browseFlag);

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
        throw_upnp_exception(UPNP_E_INVALID_ARGUMENT, srcEx.getUserMessage());
    } catch (const DatabaseException& dbEx) {
        log_warning(EX(dbEx));
        throw_upnp_exception(UPNP_E_NO_SUCH_ID, dbEx.getUserMessage());
    } catch (const std::runtime_error& e) {
        log_warning(EX(e));
        throw_upnp_exception(UPNP_E_BAD_REQUEST, UpnpXMLBuilder::encodeEscapes(e.what()));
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
    std::string containerID = reqRoot.child(UPNP_ARG_CONTAINER_ID).text().as_string();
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
        throw_upnp_exception(UPNP_E_INVALID_ARGUMENT, srcEx.getUserMessage());
    } catch (const DatabaseException& dbEx) {
        log_warning(EX(dbEx));
        throw_upnp_exception(UPNP_E_NO_SUCH_ID, dbEx.getUserMessage());
    } catch (const std::runtime_error& e) {
        log_warning(EX(e));
        throw_upnp_exception(UPNP_E_BAD_REQUEST, UpnpXMLBuilder::encodeEscapes(e.what()));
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
        throw_upnp_exception(UPNP_SOAP_E_INVALID_ACTION, "GetSortExtensionCaps");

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
