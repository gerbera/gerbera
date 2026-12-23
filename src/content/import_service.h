/*GRB*

    Gerbera - https://gerbera.io/

    import_service.h - this file is part of Gerbera.

    Copyright (C) 2023-2026 Gerbera Contributors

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

/// @file content/import_service.h

#ifndef __IMPORT_SERVICE_H__
#define __IMPORT_SERVICE_H__

#include "autoscan_setting.h"
#include "util/grb_fs.h"

#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <tuple>
#include <unordered_set>

// forward declarations
enum class ArtworkSource;
class AutoscanDirectory;
enum class AutoscanMediaMode;
class CdsContainer;
class CdsItem;
class CdsObject;
class CdsResource;
class Config;
class ContainerArtHandler;
class ContentManager;
class Context;
class ConverterManager;
class Database;
class GenericTask;
class ImportService;
class Layout;
enum class LayoutType;
class MetadataService;
class Mime;
enum class ObjectType;
class UpnpMap;

#ifdef HAVE_JS
class PlaylistParserScript;
class MetafileParserScript;
class CuesheetParserScript;
#endif // HAVE_JS

enum class ImportState : int {
    New,
    Loaded,
    Created,
    Existing,
    WithLayout,
    ToDelete,
    LayoutDeleted,
    Broken = 99,
};

/// @brief State container class for imported files
class ContentState {
private:
    ImportState state;
    /// @brief directory_entry to process
    fs::directory_entry dirEntry;
    /// @brief Last modification time in the file system.
    /// In seconds since UNIX epoch.
    std::chrono::seconds mtime = std::chrono::seconds::zero();
    /// @brief CdsObject associated with the directory_entry
    std::shared_ptr<CdsObject> cdsObject;
    /// @brief CdsObject associated with the container (if cdsObject is a container)
    std::shared_ptr<CdsObject> firstObject;
    /// @brief counters of child object types for container type
    std::map<ObjectType, std::size_t> itemCounter;
    /// @brief limits of child object types for container type
    std::map<ObjectType, std::size_t> itemLimit;

    /// @brief parent container (if cdsObject is a item)
    std::shared_ptr<CdsContainer> parentObject;

    mutable std::mutex counterMutex;

public:
    ContentState(
        fs::directory_entry dirEntry,
        ImportState state,
        const std::shared_ptr<AutoscanDirectory>& autoscanDir,
        std::chrono::seconds mtime,
        std::shared_ptr<CdsObject> cdsObject);

    void setObject(ImportState state, std::shared_ptr<CdsObject> cdsObject)
    {
        this->state = state;
        this->cdsObject = std::move(cdsObject);
    }
    void setFirstObject(std::shared_ptr<CdsObject> firstObject)
    {
        this->firstObject = std::move(firstObject);
    }
    void setParentObject(std::shared_ptr<CdsContainer> parentObject)
    {
        this->parentObject = std::move(parentObject);
    }
    std::shared_ptr<CdsObject> getObject() { return cdsObject; }
    std::shared_ptr<CdsObject> getFirstObject() { return firstObject; }
    std::shared_ptr<CdsContainer> getParentObject() { return parentObject; }
    fs::directory_entry getDirEntry() { return dirEntry; }

    /// @brief Set modification time of file.
    void setMTime(std::chrono::seconds mtime) { this->mtime = mtime; }
    /// @brief Retrieve the file modification time (in seconds since UNIX epoch).
    std::chrono::seconds getMTime() const { return mtime; }

    ImportState getState() const { return state; }
    void setState(ImportState newState) { state = newState; }
    void increaseItemCounter(ObjectType mt)
    {
        std::lock_guard<std::mutex> lock(counterMutex);
        itemCounter[mt]++;
    }
    AutoscanMediaMode getMediaMode() const;
};

/// @brief Container for cache state map
class StateCache {
public:
    mutable std::mutex cacheMutex;
    using CacheAutoLock = std::scoped_lock<decltype(cacheMutex)>;

    mutable std::map<fs::path, std::shared_ptr<ContentState>> contentStateCache;

    /// @brief store entry in cache map
    void cacheState(
        const fs::path& entryPath,
        const fs::directory_entry& dirEntry,
        ImportState state,
        const std::shared_ptr<AutoscanDirectory>& autoscanDir,
        std::chrono::seconds mtime = std::chrono::seconds::zero(),
        const std::shared_ptr<CdsObject>& cdsObject = nullptr);
    /// @brief get object if stored in cache map
    std::shared_ptr<CdsObject> getObject(const fs::path& location) const;
};

/// @brief Container for cached cdsContainers
class ContainerCache {
private:
    bool hasCaseSensitiveNames { true };

public:
    ContainerCache(bool hcsn)
        : hasCaseSensitiveNames(hcsn)
    {
    }

    mutable std::mutex cacheMutex;
    using CacheAutoLock = std::scoped_lock<decltype(cacheMutex)>;

    /// @brief cache for containers while creating new layout
    mutable std::map<std::string, std::shared_ptr<CdsContainer>> containerMap;
    mutable std::map<int, std::shared_ptr<CdsContainer>> containersWithFanArt;
    /// @brief store entry in cache map
    void set(
        const fs::path& entryPath,
        const std::shared_ptr<CdsContainer>& cdsObject);
    void setFanArt(
        int id,
        const std::shared_ptr<CdsContainer>& cdsObject);
    /// @brief get object if stored in cache map
    std::shared_ptr<CdsContainer> at(const fs::path& location) const;
    std::shared_ptr<CdsContainer> getFanArt(int id) const;
    void clear();
};

/// @brief Mapping logic to generate upnpClass from file (meta) data
class UpnpMap {
private:
    std::vector<std::tuple<std::string, std::string, std::string>> filters;

    bool checkValue(const std::string& op, const std::string& expect, const std::string& actual) const;
    bool checkValue(const std::string& op, int expect, int actual) const;

public:
    std::string mimeType;
    std::string upnpClass;

    UpnpMap(std::string mt, std::string cls, std::vector<std::tuple<std::string, std::string, std::string>> f)
        : filters(std::move(f))
        , mimeType(std::move(mt))
        , upnpClass(std::move(cls))
    {
    }

    bool isMatch(const std::shared_ptr<CdsItem>& item, const std::string& mt) const;
    static void initMap(std::vector<UpnpMap>& target, const std::map<std::string, std::string>& source);
};

/// @brief Implementation of import functionality
class ImportService {
private:
    std::shared_ptr<Context> context;
    std::shared_ptr<Config> config;
    std::shared_ptr<Mime> mime;
    std::shared_ptr<Database> database;
    std::shared_ptr<ContentManager> content;
    std::shared_ptr<MetadataService> metadataService;
    std::shared_ptr<ConverterManager> converterManager;

    std::map<std::string, std::string> mimetypeContenttypeMap;
    std::map<std::string, std::string> mimetypeUpnpclassMap;
    std::map<std::string, std::string> configLayoutMapping;
    std::vector<UpnpMap> upnpMap;

    fs::path rootPath;
    // A scan owns its importer. Replacing the scan must release the old cache.
    std::weak_ptr<AutoscanDirectory> scanOwner;
    std::map<AutoscanMediaMode, std::string> containerTypeMap;
    /// @brief cache for containers while creating new layout
    ContainerCache containerCache;

    std::string noMediaName;
    bool hasReadableNames { false };
    bool hasCaseSensitiveNames { true };
    bool hasDefaultDate { true };
    bool pcDirTypes { true };
    int containerImageParentCount { 2 };
    int containerImageMinDepth { 2 };
    std::vector<ArtworkSource> coverArtPriority;

    std::vector<std::vector<std::pair<std::string, std::string>>> virtualDirKeys;

    mutable std::mutex layoutMutex;
    using LayoutAutoLock = std::scoped_lock<decltype(layoutMutex)>;
    mutable std::shared_ptr<Layout> layout;

#ifdef HAVE_JS
    std::shared_ptr<PlaylistParserScript> playlistParserScript;
    std::shared_ptr<MetafileParserScript> metafileParserScript;
    std::shared_ptr<CuesheetParserScript> cuesheetParserScript;
#endif

    std::error_code ec;
    fs::path activeScan;

    /// @brief build upnp class based on mime type
    std::string mimeTypeToUpnpClass(const std::string& mimeType) const;
    /// @brief build object titles based on location and upnpClass
    std::string makeTitle(const fs::path& objectPath, const std::string& upnpClass) const;

    /// @brief Check the configured exclusion marker once per directory, including single-file events.
    bool hasNoMediaFile(const fs::path& directory) const;
    /// @brief Return no timestamp for an entry removed during an inotify import.
    std::optional<std::chrono::seconds> importModifiedTime(const fs::directory_entry& entry) const;
    /// @brief Read files from one folder according to the import settings.
    void readDir(const std::shared_ptr<StateCache>& stateCache, const fs::path& location, AutoScanSetting settings);
    /// @brief read single file (triggered by autoscan)
    void readFile(const std::shared_ptr<StateCache>& stateCache, const fs::path& location);
    /// @brief create containers for all discovered folders
    void createContainers(const std::shared_ptr<StateCache>& stateCache, int parentContainerId, AutoScanSetting& settings);
    /// @brief create items for all discovered files
    void createItems(const std::shared_ptr<StateCache>& stateCache, AutoScanSetting& settings);
    /// @return false if an inotify entry vanished before its resources could be read.
    bool updateSingleItem(const fs::directory_entry& dirEntry, const std::shared_ptr<CdsItem>& item, const std::string& mimetype);
    /// @brief Run the item layout, optionally reconciling its existing virtual references.
    void processItemLayout(
        const std::shared_ptr<CdsObject>& object,
        const std::shared_ptr<CdsContainer>& parent,
        const std::string& contentType,
        bool reconcileExisting);
    /// @return Whether the requested playlist was parsed, or no playlist was required.
    bool fillLayout(
        const std::shared_ptr<StateCache>& stateCache,
        const std::shared_ptr<GenericTask>& task,
        const fs::path& requiredPlaylist,
        DeferredPlaylistRemovals deferredRemovals);
    void updateFanArt(const std::shared_ptr<StateCache>& stateCache, bool isDir);
    std::shared_ptr<CdsResource> findMediaArtwork(
        const std::shared_ptr<CdsContainer>& container,
        const std::shared_ptr<CdsObject>& item,
        const std::shared_ptr<ContainerArtHandler>& handler);
    /// @brief Use configured container artwork when no media source is offered or matches.
    void assignContainerArtwork(
        const std::shared_ptr<CdsContainer>& container,
        const std::shared_ptr<CdsObject>& item,
        bool doUpdate);

    /// @brief try to assign fanart to container
    /// @param container target object
    /// @param refObj object to point to for fanart
    /// @param mediaMode media mode for physical folders
    /// @param isDir target is physical folder
    /// @param count current depth of folder path
    /// @param isNew new virtual target
    /// @param artworkItem physical media item offered by the layout for this container
    void assignFanArt(
        const std::shared_ptr<CdsContainer>& container,
        const std::shared_ptr<CdsObject>& refObj,
        AutoscanMediaMode mediaMode,
        bool isDir,
        int count,
        bool isNew,
        const std::shared_ptr<CdsObject>& artworkItem = nullptr);
    void removeHidden(const std::shared_ptr<StateCache>& stateCache, const AutoScanSetting& settings);

    /// @brief Extract mime type and corresponding upnp class from file
    /// @param objectPath location of the file on the disk
    /// @return pair containing mimetype and upnpclass
    std::tuple<bool, std::string, std::string> getMimeForFile(const fs::path& objectPath) const;
    void addExtraObjects(
        const std::shared_ptr<StateCache>& stateCache,
        const std::vector<int>& newIds);

public:
    /// @brief Record a prepared virtual container instead of persisting it.
    using ContainerCapture = std::function<int(int, const std::shared_ptr<CdsObject>&, const std::string&)>;

    ImportService(std::shared_ptr<Context> context, std::shared_ptr<ConverterManager> converterManager);

    /// @brief Whether the object's class or configured content type identifies media or a playlist.
    bool isMediaOrPlaylistItem(const std::shared_ptr<CdsObject>& obj) const;
    /// Whether the item's class or MIME content mapping identifies a playlist.
    bool isPlaylistItem(const std::shared_ptr<CdsObject>& obj) const;

    /// @brief initialise import service with runtime properties
    void run(
        std::shared_ptr<ContentManager> content,
        const std::shared_ptr<AutoscanDirectory>& autoScan = {},
        fs::path path = "");

    /// @brief Initialise layout generators, reusing the same path's scripts on edit.
    void initLayout(LayoutType layoutType, const std::shared_ptr<ImportService>& previous = {});
    /// @brief destroy layout generators
    void destroyLayout();

    /// @brief run import of one file or folder
    std::shared_ptr<CdsObject> doImport(
        const fs::path& location,
        AutoScanSetting& settings,
        std::unordered_set<int>& currentContent,
        const std::shared_ptr<GenericTask>& task);

    /// @brief clear caches from last import run
    void clearCache();

    /// @brief create item from directory entry
    std::pair<bool, std::shared_ptr<CdsObject>> createSingleItem(const fs::directory_entry& dirEntry);

    /// @brief create child container from directory entry
    std::shared_ptr<CdsContainer> createSingleContainer(
        int parentContainerId,
        const fs::directory_entry& dirEntry,
        const std::string& upnpClass);

    /// @brief create layout of a single item
    /// @param state item state
    /// @param object object to create layout used to make code compatible with legacy scan
    /// @param parent parent container
    /// @param task import task associated
    /// @param deferredRemovals Handler for removed items
    /// @return Whether the playlist parser completed for this item.
    bool fillSingleLayout(
        const std::shared_ptr<ContentState>& state,
        std::shared_ptr<CdsObject> object,
        const std::shared_ptr<CdsContainer>& parent,
        const std::shared_ptr<GenericTask>& task,
        DeferredPlaylistRemovals deferredRemovals = std::nullopt);

    /// @brief check whether file is hiddem
    bool isHiddenFile(
        const fs::path& entryPath,
        bool isDirectory,
        const fs::directory_entry& dirEntry,
        const AutoScanSetting& settings);

    /// @brief update properties of object
    void updateItemData(const std::shared_ptr<CdsItem>& item, const std::string& mimetype);

    /// @brief Adds a virtual container chain specified by path.
    /// @param parentContainerId id of the root container
    /// @param chain list of container objects to create
    /// @param refItem object to take artwork from
    /// @param createdIds of the last container in the chain.
    ///        used by messaging in ContentManager
    /// @param capture record planned containers in place of writing them to the database
    /// @return last id created
    std::pair<int, bool> addContainerTree(
        int parentContainerId,
        const std::vector<std::shared_ptr<CdsObject>>& chain,
        const std::shared_ptr<CdsObject>& refItem,
        std::vector<int>& createdIds,
        const ContainerCapture& capture = {});

    /// @brief Generate layout entries from an already indexed audio object.
    void refreshAudioLayout(const std::shared_ptr<CdsObject>& object, const std::shared_ptr<CdsContainer>& parent);

    /// @brief Whether the configured source order overrides legacy artwork selection.
    bool hasCoverArtPriority() const { return !coverArtPriority.empty(); }

    /// @brief Refresh the physical parent folder artwork after importing a media item.
    void updateFolderArtwork(
        const std::shared_ptr<CdsObject>& item,
        std::shared_ptr<CdsContainer> parent);

    /// @brief Prefer a direct media source with a better configured artwork candidate.
    bool preferMediaArtwork(
        const std::shared_ptr<CdsObject>& candidate,
        const std::shared_ptr<CdsObject>& current) const;

    void finishScan(
        const fs::path& location,
        const std::shared_ptr<CdsContainer>& parent,
        std::chrono::seconds lmt,
        const std::shared_ptr<CdsObject>& firstObject = nullptr);

    std::shared_ptr<CdsContainer> getContainer(const std::string& location) const;
    std::shared_ptr<Layout> getLayout() const { return layout; }
    std::shared_ptr<MetadataService> getMetadataService() const { return metadataService; }

    /// @brief parse a file containing metadata for object
    void parseMetafile(
        const std::shared_ptr<CdsObject>& obj,
        const fs::path& path) const;
    /// @brief parse a file containing cuesheet
    std::vector<int> parseCueSheet(
        const std::shared_ptr<CdsObject>& obj,
        const fs::path& path) const;
};

#endif
