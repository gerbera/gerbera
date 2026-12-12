/*MT*

    MediaTomb - http://www.mediatomb.cc/

    cont_dir_service.h - this file is part of MediaTomb.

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

/// @file upnp/cont_dir_service.h
/// @brief Definition of the ContentDirectoryService class.
#ifndef __UPNP_CDS_H__
#define __UPNP_CDS_H__

#include "upnp_service.h"

#include <memory>
#include <string>
#include <vector>

#ifdef HAVE_JS
#include <initializer_list>
#include <pugixml.hpp>
#include <string_view>
#include <utility>
#endif

class CdsObject;
class Content;
class Database;

#ifdef HAVE_JS
enum class PlaylistAction {
    Create,
    Append,
    Reorder,
    Update,
    Move,
    Destroy,
};

/// @brief Parse and validate the arguments of a playlist write action.
class PlaylistWriteRequest {
public:
    PlaylistWriteRequest(const ActionRequest& request, std::shared_ptr<Database> database, PlaylistAction action);

    std::shared_ptr<CdsObject> parent(const std::string& name = "ContainerID") const;
    std::shared_ptr<CdsObject> item() const;
    int replacement() const;
    std::pair<std::string, bool> creationMetadata() const;
    std::vector<int> order(const std::string& name) const;

private:
    static bool hasSimpleContent(pugi::xml_node node);
    static int objectID(std::string_view value);
    void requireArguments(std::initializer_list<std::string> names) const;
    std::shared_ptr<CdsObject> loadObject(const std::string& name, int error) const;

    std::shared_ptr<Database> database;
    std::string group;
    std::unique_ptr<pugi::xml_document> document;
    pugi::xml_node root;
};
#endif

/// @brief This class is responsible for the UPnP Content Directory Service operations.
///
/// Handles subscription and action invocation requests for the CDS.
class ContentDirectoryService : public UpnpService {
private:
    /// @brief The system update ID indicates changes in the content directory.
    ///
    /// Whenever something in the content directory changes, the value of
    /// systemUpdateID is increased and an event is sent out to all subscribed
    /// devices.
    /// Also, this variable is returned by the upnp_action_GetSystemUpdateID()
    /// action.
    int systemUpdateID {};

    /// @brief All strings in the XML will be cut at this length.
    int stringLimit {};
    void setBrowseResponse(ActionRequest& request, const std::vector<std::shared_ptr<CdsObject>>& objects,
        const std::string& filter, int totalMatches) const;

    /// @brief UPnP standard defined action: Browse()
    /// @param request Incoming ActionRequest.
    ///
    /// Browse(string ObjectID, string BrowseFlag, string Filter, ui4 StartingIndex,
    /// ui4 RequestedCount, string SortCriteria, string Result, ui4 NumberReturned,
    /// ui4 TotalMatches, ui4 UpdateID)
    void doBrowse(ActionRequest& request);

    /// @brief UPnP standard defined action: Search()
    /// @param request Incoming ActionRequest.
    ///
    /// Search(string ContainerID, string SearchCriteria, string Filter, ui4 StartingIndex,
    /// ui4 RequestedCount, string SortCriteria, string Result, ui4 NumberReturned,
    /// ui4 TotalMatches, ui4 UpdateID)
    void doSearch(ActionRequest& request);

#ifdef HAVE_JS
    void doPlaylistWrite(ActionRequest& request, PlaylistAction action) const;
#endif

    /// @brief UPnP standard defined action: GetSearchCapabilities()
    /// @param request Incoming ActionRequest.
    ///
    /// GetSearchCapabilities(string SearchCaps)
    void doGetSearchCapabilities(ActionRequest& request) const;

    /// @brief UPnP standard defined action: GetSortCapabilities()
    /// @param request Incoming ActionRequest.
    ///
    /// GetSortCapabilities(string SortCaps)
    void doGetSortCapabilities(ActionRequest& request) const;
    void doGetSortExtensionCapabilities(ActionRequest& request) const;

    /// @brief GetFeatureListResponse
    /// @param request Incoming ActionRequest.
    ///
    void doGetFeatureList(ActionRequest& request) const;

    /// @brief UPnP standard defined action: GetSystemUpdateID()
    /// @param request Incoming ActionRequest.
    ///
    /// GetSystemUpdateID(ui4 Id)
    void doGetSystemUpdateID(ActionRequest& request) const;

    /// @brief Samsung Extension X_SetBookmark
    /// @param request Incoming ActionRequest.
    ///
    void doSamsungBookmark(ActionRequest& request) const;

    /// @brief Samsung Extension X_GetFeatureListResponse
    /// @param request Incoming ActionRequest.
    ///
    void doSamsungFeatureList(ActionRequest& request);

    /// @brief Samsung Extension X_GetObjectIDfromIndex
    /// @param request Incoming ActionRequest.
    void doSamsungGetObjectIDfromIndex(ActionRequest& request);

    /// @brief Samsung Extension X_GetIndexfromRID
    /// @param request Incoming ActionRequest.
    void doSamsungGetIndexfromRID(ActionRequest& request);

    /// @brief mark played item if activated
    /// @param cdsObject item to mark
    /// @param title current title of the item
    void markPlayedItem(const std::shared_ptr<CdsObject>& cdsObject, std::string title) const;

    std::shared_ptr<Database> database;
#ifdef HAVE_JS
    std::shared_ptr<Content> content;
#endif

    std::vector<std::string> titleSegments;
    std::string resultSeparator;
    bool searchableContainers { false };

public:
    /// @brief Constructor for the CDS, saves the service type and service id
    /// in internal variables.
    explicit ContentDirectoryService(std::shared_ptr<Content> content,
        std::shared_ptr<UpnpXMLBuilder> xmlBuilder,
        UpnpDevice_Handle deviceHandle, int stringLimit, bool offline);

    /// @brief Processes an incoming SubscriptionRequest.
    /// @param request SubscriptionRequest to be processed by the function.
    ///
    /// Looks at the incoming SubscriptionRequest and accepts the subscription
    /// if everything is ok.
    bool processSubscriptionRequest(const SubscriptionRequest& request) const override;

    /// @brief Sends out an event to all subscribed devices.
    /// @param containerUpdateIDsCsv Comma Separated Value list of container update ID's (as defined in the UPnP CDS specs)
    ///
    /// When something in the content directory chagnes, we will send out
    /// an event to all subscribed devices. Container updates are supported,
    /// and of course the minimum required - systemUpdateID.
    bool sendSubscriptionUpdate(const std::string& containerUpdateIDsCsv) override;
};

#endif // __UPNP_CDS_H__
