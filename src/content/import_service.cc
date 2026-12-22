/*GRB*

    Gerbera - https://gerbera.io/

    import_service.cc - this file is part of Gerbera.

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

/// @file content/import_service.cc
#define GRB_LOG_FAC GrbLogFacility::content

#include "import_service.h" // API

#include "cds/cds_container.h"
#include "cds/cds_item.h"
#include "cds/cds_resource.h"
#include "config/config_val.h"
#include "config/result/autoscan.h"
#include "content_manager.h"
#include "context.h"
#include "database/database.h"
#include "database/db_param.h"
#include "exceptions.h"
#include "layout/builtin_layout.h"
#include "metadata/metacontent_handler.h"
#include "metadata/metadata_enums.h"
#include "metadata/metadata_handler.h"
#include "metadata/metadata_service.h"
#include "util/grb_fs.h"
#include "util/mime.h"
#include "util/string_converter.h"
#include "util/tools.h"

#ifdef HAVE_JS
#include "layout/js_layout.h"
#include "scripting/cuesheet_parser_script.h"
#include "scripting/import_script.h"
#include "scripting/metafile_parser_script.h"
#include "scripting/playlist_parser_script.h"
#include "writable_playlist_catalog.h"
#endif

#include <algorithm>
#include <exception>
#include <optional>
#include <regex>
#include <utility>

bool UpnpMap::checkValue(const std::string& op, const std::string& expect, const std::string& actual) const
{
    if (op == "=" || op == "==")
        return actual.find(expect) != std::string::npos;
    if (op == "!=")
        return actual.find(expect) == std::string::npos;
    if (op == "<")
        return actual < expect;
    if (op == ">")
        return actual > expect;
    return false;
}

bool UpnpMap::checkValue(const std::string& op, int expect, int actual) const
{
    if (op == "=" || op == "==")
        return actual == expect;
    if (op == "!=")
        return actual != expect;
    if (op == "<")
        return actual < expect;
    if (op == ">")
        return actual > expect;
    return false;
}

bool UpnpMap::isMatch(const std::shared_ptr<CdsItem>& item, const std::string& mt) const
{
    bool match = false;
    if (startswith(mt, mimeType)) {
        for (auto&& [root, op, expect] : filters) {
            if (root == "location") {
                match = checkValue(op, expect, item->getLocation().string());
            } else if (root == "tracknumber") {
                match = checkValue(op, stoiString(expect), item->getTrackNumber());
            } else if (root == "partnumber") {
                match = checkValue(op, stoiString(expect), item->getPartNumber());
            } else if (std::find_if(MetaEnumMapper::mt_keys.begin(), MetaEnumMapper::mt_keys.end(), [val = root](auto&& kvp) { return kvp.second == val; }) != MetaEnumMapper::mt_keys.end()) {
                match = checkValue(op, expect, item->getMetaData(root));
            }
        }
    }
    return match;
}

void UpnpMap::initMap(std::vector<UpnpMap>& target, const std::map<std::string, std::string>& source)
{
    auto re = std::regex("^([A-Za-z0-9_:]+)(<|>|=|==|!=)([A-Za-z0-9_]+)$");
    for (auto&& [key, cls] : source) {
        auto filterList = splitString(key, ';');
        auto filters = std::vector<std::tuple<std::string, std::string, std::string>>();
        auto mt = filterList.front();
        std::vector<std::string> parts = splitString(mt, '/');

        if (parts.size() == 2 && parts.at(1) == "*")
            mt = fmt::format("{}/", parts.at(0));
        filterList.erase(filterList.begin());

        for (auto&& filter : filterList) {
            std::smatch match;
            std::regex_match(filter, match, re);
            if (match.size() == 4) {
                filters.emplace_back(match[1], match[2], match[3]);
            }
        }
        log_vdebug("UpnpMap: {} -> {}", mt, cls);
        target.emplace_back(mt, cls, filters);
    }
}

ContentState::ContentState(
    fs::directory_entry dirEntry,
    ImportState state,
    const std::shared_ptr<AutoscanDirectory>& autoscanDir,
    std::chrono::seconds mtime,
    std::shared_ptr<CdsObject> cdsObject)
    : state(state)
    , dirEntry(std::move(dirEntry))
    , mtime(mtime)
    , cdsObject(std::move(cdsObject))
{
    itemCounter[ObjectType::Audio] = 0;
    itemCounter[ObjectType::Video] = 0;
    itemCounter[ObjectType::Image] = 0;
    itemCounter[ObjectType::Playlist] = 0;
    itemCounter[ObjectType::Folder] = 0;
    itemCounter[ObjectType::Unknown] = 0;

    itemLimit[ObjectType::Audio] = autoscanDir ? autoscanDir->getContainerLimits().at(ObjectType::Audio) : 3;
    itemLimit[ObjectType::Video] = autoscanDir ? autoscanDir->getContainerLimits().at(ObjectType::Video) : 3;
    itemLimit[ObjectType::Image] = autoscanDir ? autoscanDir->getContainerLimits().at(ObjectType::Image) : 3;
    itemLimit[ObjectType::Playlist] = 3;
    itemLimit[ObjectType::Folder] = 3;
    itemLimit[ObjectType::Unknown] = 3;
}

static ObjectType artworkMediaType(const std::shared_ptr<CdsObject>& object)
{
    return object ? object->getArtworkMediaType() : ObjectType::Unknown;
}

static ArtworkSource parseArtworkSource(const std::string& source)
{
    if (source == "embedded")
        return ArtworkSource::Embedded;
    if (source == "preview")
        return ArtworkSource::Preview;
    if (source == "pattern")
        return ArtworkSource::Pattern;
    if (source == "external")
        return ArtworkSource::External;
    return ArtworkSource::None;
}

bool ImportService::preferMediaArtwork(
    const std::shared_ptr<CdsObject>& candidate,
    const std::shared_ptr<CdsObject>& current) const
{
    const auto candidateType = artworkMediaType(candidate);
    const auto currentType = artworkMediaType(current);
    if (candidateType == ObjectType::Unknown)
        return false;
    if (candidateType != currentType)
        return currentType == ObjectType::Unknown || candidateType == ObjectType::Audio;

    if (candidateType == ObjectType::Video) {
        for (auto source : coverArtPriority) {
            const auto candidateHasArt = static_cast<bool>(candidate->getArtwork(source));
            const auto currentHasArt = static_cast<bool>(current->getArtwork(source));
            if (candidateHasArt != currentHasArt)
                return candidateHasArt;
            if (candidateHasArt)
                break;
        }
        return candidate->getLocation() < current->getLocation();
    }

    const auto order = [](const std::shared_ptr<CdsObject>& object) {
        const auto item = std::static_pointer_cast<CdsItem>(object);
        return std::tuple {
            !item->getArtwork(ArtworkSource::Embedded),
            std::max(1, item->getPartNumber()),
            item->getTrackNumber() <= 0,
            std::max(0, item->getTrackNumber()),
            item->getLocation(),
        };
    };
    return order(candidate) < order(current);
}

static std::map<ObjectType, AutoscanMediaMode> amm = {
    { ObjectType::Audio, AutoscanMediaMode::Audio },
    { ObjectType::Video, AutoscanMediaMode::Video },
    { ObjectType::Image, AutoscanMediaMode::Image },
    { ObjectType::Playlist, AutoscanMediaMode::Mixed },
    { ObjectType::Folder, AutoscanMediaMode::Mixed },
    { ObjectType::Unknown, AutoscanMediaMode::Mixed },
};

AutoscanMediaMode ContentState::getMediaMode() const
{
    AutoscanMediaMode mediaMode = AutoscanMediaMode::Mixed;
    std::lock_guard<std::mutex> lock(counterMutex);
    std::size_t maxValue = 0;
    for (auto&& ot : { ObjectType::Audio, ObjectType::Image, ObjectType::Video }) {
        if (itemCounter.at(ot) > itemLimit.at(ot) && itemCounter.at(ot) > maxValue) {
            mediaMode = amm.at(ot);
            maxValue = itemCounter.at(ot);
        }
    }
    return mediaMode;
}

void StateCache::cacheState(
    const fs::path& entryPath,
    const fs::directory_entry& dirEntry,
    ImportState state,
    const std::shared_ptr<AutoscanDirectory>& autoscanDir,
    std::chrono::seconds mtime,
    const std::shared_ptr<CdsObject>& cdsObject)
{
    auto cacheLock = CacheAutoLock(cacheMutex);
    log_debug("cache '{}' , '{}' ({})", entryPath.string(), dirEntry.path().string(), state);

    if (entryPath.empty())
        return;

    if (contentStateCache.find(entryPath) == contentStateCache.end()) {
        contentStateCache[entryPath] = std::make_shared<ContentState>(dirEntry, state, autoscanDir, mtime, cdsObject);
    } else {
        state = contentStateCache.at(entryPath)->getState() < state ? state : contentStateCache[entryPath]->getState();
        if (!cdsObject)
            contentStateCache.at(entryPath)->setState(state);
        else
            contentStateCache.at(entryPath)->setObject(state, cdsObject);
        if (mtime > std::chrono::seconds::zero())
            contentStateCache.at(entryPath)->setMTime(mtime);
    }
}

std::shared_ptr<CdsObject> StateCache::getObject(const fs::path& location) const
{
    log_debug("start {}", location.string());
    auto cacheLock = CacheAutoLock(cacheMutex);
    if (contentStateCache.find(location) != contentStateCache.end()) {
        return contentStateCache.at(location)->getObject();
    }
    return {};
}

void ContainerCache::set(
    const fs::path& entryPath,
    const std::shared_ptr<CdsContainer>& cdsContainer)
{
    auto cacheLock = CacheAutoLock(cacheMutex);
    containerMap[entryPath] = cdsContainer;
}

void ContainerCache::setFanArt(
    int id,
    const std::shared_ptr<CdsContainer>& cdsContainer)
{
    auto cacheLock = CacheAutoLock(cacheMutex);
    containersWithFanArt[id] = cdsContainer;
}

std::shared_ptr<CdsContainer> ContainerCache::at(const fs::path& location) const
{
    auto cacheLock = CacheAutoLock(cacheMutex);
    log_debug("start {}", location.string());
    auto llocation = location;
    if (!hasCaseSensitiveNames) {
        llocation = toLower(location);
    }
    if (containerMap.find(llocation) != containerMap.end()) {
        return containerMap.at(llocation);
    }
    return {};
}

std::shared_ptr<CdsContainer> ContainerCache::getFanArt(int id) const
{
    auto cacheLock = CacheAutoLock(cacheMutex);
    log_debug("start {}", id);

    if (containersWithFanArt.find(id) != containersWithFanArt.end()) {
        return containersWithFanArt.at(id);
    }
    return {};
}

void ContainerCache::clear()
{
    log_debug("Clearing Cache");
    auto cacheLock = CacheAutoLock(cacheMutex);
    containerMap.clear();
    containersWithFanArt.clear();
}

ImportService::ImportService(std::shared_ptr<Context> context, std::shared_ptr<ConverterManager> converterManager)
    : context(std::move(context))
    , config(this->context->getConfig())
    , mime(this->context->getMime())
    , database(this->context->getDatabase())
    , converterManager(std::move(converterManager))
    , containerTypeMap(AutoscanDirectory::ContainerTypesDefaults)
    , containerCache(this->config->getBoolOption(ConfigVal::IMPORT_CASE_SENSITIVE_TAGS))
{
    hasReadableNames = config->getBoolOption(ConfigVal::IMPORT_READABLE_NAMES);
    hasCaseSensitiveNames = config->getBoolOption(ConfigVal::IMPORT_CASE_SENSITIVE_TAGS);
    hasDefaultDate = config->getBoolOption(ConfigVal::IMPORT_DEFAULT_DATE);
    mimetypeContenttypeMap = config->getDictionaryOption(ConfigVal::IMPORT_MAPPINGS_MIMETYPE_TO_CONTENTTYPE_LIST);
    mimetypeUpnpclassMap = config->getDictionaryOption(ConfigVal::IMPORT_MAPPINGS_MIMETYPE_TO_UPNP_CLASS_LIST);
    configLayoutMapping = config->getDictionaryOption(ConfigVal::IMPORT_LAYOUT_MAPPING);
    containerImageParentCount = config->getIntOption(ConfigVal::IMPORT_RESOURCES_CONTAINERART_PARENTCOUNT);
    containerImageMinDepth = config->getIntOption(ConfigVal::IMPORT_RESOURCES_CONTAINERART_MINDEPTH);
    for (const auto& entry : splitString(toLower(config->getOption(ConfigVal::IMPORT_RESOURCES_CONTAINERART_PRIORITY)), ',')) {
        const auto name = trimString(entry);
        const auto source = parseArtworkSource(name);
        if (source != ArtworkSource::None)
            coverArtPriority.push_back(source);
        else if (!name.empty())
            log_warning("Unknown container artwork source: {}", name);
    }
    virtualDirKeys = config->getVectorOption(ConfigVal::IMPORT_VIRTUAL_DIRECTORY_KEYS);
    noMediaName = config->getOption(ConfigVal::IMPORT_NOMEDIA_FILE);
    UpnpMap::initMap(upnpMap, mimetypeUpnpclassMap);
}

void ImportService::run(std::shared_ptr<ContentManager> content, const std::shared_ptr<AutoscanDirectory>& autoScan, fs::path path)
{
    this->content = std::move(content);
    metadataService = std::make_shared<MetadataService>(context, this->content);
    if (autoScan) {
        scanOwner = autoScan;
        containerTypeMap = autoScan->getContainerTypes();
        rootPath = std::move(path);
        pcDirTypes = autoScan->hasDirTypes();
    }
}

void ImportService::initLayout(LayoutType layoutType, const std::shared_ptr<ImportService>& previous)
{
    // Script contexts are named by root. Do not register the same path twice.
    if (previous && previous->rootPath == rootPath) {
        layout = previous->layout;
#ifdef HAVE_JS
        playlistParserScript = previous->playlistParserScript;
        metafileParserScript = previous->metafileParserScript;
        cuesheetParserScript = previous->cuesheetParserScript;
#endif
    }
    if (!layout) {
        log_debug("virtual layout Type {}", layoutType);
        try {
            LayoutAutoLock lock(layoutMutex);

            if (layoutType == LayoutType::Js) {
#ifdef HAVE_JS
                layout = std::make_shared<JSLayout>(content, rootPath.string());
#else
                log_error("Cannot init virtual layout:\nGerbera compiled without JavaScript support, but JavaScript was requested.");
#endif
            } else if (layoutType == LayoutType::Builtin) {
                layout = std::make_shared<BuiltinLayout>(content);
            }
        } catch (const std::runtime_error& e) {
            layout = nullptr;
            log_error("Init virtual container layout failed: {}", EX(e));
            throw;
        }
    }
#ifdef HAVE_JS
    if (!playlistParserScript) {
        playlistParserScript = std::make_shared<PlaylistParserScript>(content, rootPath.string());
        playlistParserScript->init();
    }
    if (!metafileParserScript) {
        metafileParserScript = std::make_shared<MetafileParserScript>(content, rootPath.string());
        metafileParserScript->init();
    }
    if (!cuesheetParserScript) {
        cuesheetParserScript = std::make_shared<CuesheetParserScript>(content, rootPath.string());
        cuesheetParserScript->init();
    }
#endif
}

void ImportService::destroyLayout()
{
    layout = nullptr;
#ifdef HAVE_JS
    playlistParserScript = nullptr;
    metafileParserScript = nullptr;
    cuesheetParserScript = nullptr;
#endif
}

std::string ImportService::mimeTypeToUpnpClass(const std::string& mimeType) const
{
    // try direct search
    auto itm = mimetypeUpnpclassMap.find(mimeType);
    if (itm != mimetypeUpnpclassMap.end())
        return itm->second;

    auto it = std::find_if(upnpMap.begin(), upnpMap.end(), [=](auto&& um) { return startswith(mimeType, um.mimeType); });
    if (it != upnpMap.end())
        return it->upnpClass;

    // try pattern search
    std::vector<std::string> parts = splitString(mimeType, '/');
    if (parts.size() != 2)
        return {};

    return getValueOrDefault(mimetypeUpnpclassMap, parts.at(0) + "/*");
}

void ImportService::clearCache()
{
    log_debug("Clearing Cache '{}'", rootPath.c_str());
    containerCache.clear();
}

std::shared_ptr<CdsObject> ImportService::doImport(
    const fs::path& location,
    AutoScanSetting& settings,
    std::unordered_set<int>& currentContent,
    const std::shared_ptr<GenericTask>& task)
{
    const auto autoscanDir = scanOwner.lock();
    // A single event can be inside an excluded subtree even when no directory scan is active.
    if (!rootPath.empty() && location != rootPath) {
        for (auto parent = location.parent_path(); !parent.empty(); parent = parent.parent_path()) {
            const bool excluded = hasNoMediaFile(parent);
            if (excluded)
                return nullptr;
            if (parent == rootPath || parent == parent.root_path())
                break;
        }
    }
    auto stateCache = std::make_shared<StateCache>();
    log_debug("start {} root '{}' update {}", location.string(), rootPath.string(), !!settings.changedObject);
    if (activeScan.empty()) {
        if (settings.refreshExisting || settings.changedObject || !autoscanDir || autoscanDir->getScanMode() != AutoscanScanMode::INotify)
            clearCache();
        activeScan = location;
    } else {
        log_debug("Additional scan {}, already active {}", location.c_str(), activeScan.c_str());
    }

    try {
        if (!rootPath.empty()) {
            auto rootDirEntry = fs::directory_entry(rootPath);
            stateCache->cacheState(rootPath, rootDirEntry, ImportState::New, autoscanDir, toSeconds(rootDirEntry.last_write_time(ec)));
        }
        auto rootEntry = fs::directory_entry(location, ec);
        if (ec) {
            throw fs::filesystem_error("Cannot start import", location, ec);
        }
        auto isDir = rootEntry.is_directory(ec);
        if (ec) {
            throw fs::filesystem_error("Cannot determine import target type", location, ec);
        }

        stateCache->cacheState(location, rootEntry, ImportState::New, autoscanDir, toSeconds(rootEntry.last_write_time(ec)), settings.changedObject);
        if (isDir) {
            readDir(stateCache, location, settings);
        } else {
            readFile(stateCache, location);
        }
        removeHidden(stateCache, settings);
        createContainers(stateCache, CDS_ID_FS_ROOT, settings);
        createItems(stateCache, settings);
        updateFanArt(stateCache, isDir);
        const bool layoutComplete = fillLayout(stateCache, task, settings.requirePlaylistLayout ? location : fs::path {}, settings.deferredPlaylistRemovals);

        // update currentContent
        for (auto&& [itemPath, stateEntry] : stateCache->contentStateCache) {
            if (!stateEntry)
                continue;
            if (stateEntry->getObject() && stateEntry->getState() <= ImportState::Existing) {
                auto entry = currentContent.find(stateEntry->getObject()->getID());
                if (entry != currentContent.end()) {
                    currentContent.erase(stateEntry->getObject()->getID());
                }
            }
        }
        if (!currentContent.empty())
            clearCache();

        log_debug("import of {} left {} item(s) to be deleted", location.c_str(), currentContent.size());

        if (!task && autoscanDir && autoscanDir->isValid() && autoscanDir->updateLMT()) {
            log_debug("Updating last_modified for autoscan directory {}", autoscanDir->getLocation().c_str());
            database->updateAutoscanDirectory(autoscanDir);
        }
        if (activeScan == location)
            activeScan.clear();
        return layoutComplete ? stateCache->getObject(location) : nullptr;
    } catch (const fs::filesystem_error&) {
        if (activeScan == location)
            activeScan.clear();
        clearCache();
        throw;
    }
}

bool ImportService::hasNoMediaFile(const fs::path& directory) const
{
    const auto autoscanDir = scanOwner.lock();
    if (noMediaName.empty() || (autoscanDir && autoscanDir->getLayoutMode() != ImportMode::Gerbera))
        return false;
    const auto marker = directory / noMediaName;
    std::error_code error;
    const bool present = isRegularFile(marker, error);
    if (error && error != std::errc::no_such_file_or_directory && error != std::errc::not_a_directory)
        throw fs::filesystem_error("Cannot check directory exclusion", directory, error);
    return present;
}

std::optional<std::chrono::seconds> ImportService::importModifiedTime(const fs::directory_entry& entry) const
{
    const auto autoscanDir = scanOwner.lock();
    std::error_code error;
    const auto modified = entry.last_write_time(error);
    if (!error)
        return toSeconds(modified);
    const bool missing = autoscanDir && autoscanDir->isMissingEntry(entry.path(), error);
    if (missing)
        return std::nullopt;
    throw fs::filesystem_error("Cannot read modification time", entry.path(), error);
}

void ImportService::readDir(
    const std::shared_ptr<StateCache>& stateCache,
    const fs::path& location, AutoScanSetting settings)
{
    const auto autoscanDir = scanOwner.lock();
    log_debug("start {}", location.string());
    const bool excluded = hasNoMediaFile(location);
    if (excluded) {
        stateCache->contentStateCache.erase(location);
        return;
    }
    auto dirIterator = fs::directory_iterator(location, ec);
    if (ec) {
        const bool missing = autoscanDir && autoscanDir->isMissingEntry(location, ec);
        if (!missing)
            throw fs::filesystem_error("Cannot enumerate import directory", location, ec);
        stateCache->contentStateCache.erase(location);
        return;
    }
    settings.mergeOptions(config, location);
    for (auto&& dirEntry : dirIterator) {
        auto&& entryPath = dirEntry.path();
        const bool directory = dirEntry.is_directory(ec);
        const bool hidden = entryPath.empty() || isHiddenFile(entryPath, directory, dirEntry, settings);
        if (hidden)
            continue;
        if (ec) {
            const bool gone = autoscanDir && autoscanDir->isMissingEntry(entryPath, ec);
            if (gone)
                continue;
            throw fs::filesystem_error("Cannot read import entry", entryPath, ec);
        }
        const auto modified = importModifiedTime(dirEntry);
        if (!modified)
            continue;
        stateCache->cacheState(entryPath, dirEntry, ImportState::New, autoscanDir, *modified);
        if (directory && settings.recursive)
            readDir(stateCache, entryPath, settings);
    }
    log_debug("end {}", location.string());
}

void ImportService::readFile(
    const std::shared_ptr<StateCache>& stateCache,
    const fs::path& location)
{
    const auto autoscanDir = scanOwner.lock();
    auto dirEntry = fs::directory_entry(location.parent_path());
    stateCache->cacheState(location.parent_path(), dirEntry, ImportState::New, autoscanDir, toSeconds(dirEntry.last_write_time(ec)));

    auto entryPath = dirEntry.path().parent_path();
    while (entryPath != "/" && !entryPath.empty() && entryPath != rootPath) {
        dirEntry.assign(entryPath, ec);
        if (ec) {
            stateCache->cacheState(entryPath, dirEntry, ImportState::Broken, autoscanDir);
            log_error("ImportService::readFile {}: Failed to navigate up {}, {}", location.c_str(), entryPath.c_str(), ec.message());
            break;
        }
        stateCache->cacheState(entryPath, dirEntry, ImportState::New, autoscanDir, toSeconds(dirEntry.last_write_time(ec)));
        entryPath = entryPath.parent_path();
    }
}

void ImportService::removeHidden(const std::shared_ptr<StateCache>& stateCache, const AutoScanSetting& settings)
{
    auto hiddenPaths = std::vector<fs::path>();
    for (auto&& [itemPath, stateEntry] : stateCache->contentStateCache) {
        if (!stateEntry)
            continue;
        auto dirEntry = stateEntry->getDirEntry();
        if (isHiddenFile(itemPath, dirEntry.is_directory(ec), dirEntry, settings)) {
            hiddenPaths.push_back(itemPath);
        }
    }

    {
        auto cacheLock = StateCache::CacheAutoLock(stateCache->cacheMutex);
        for (auto&& hiddenPath : hiddenPaths) {
            for (auto it = stateCache->contentStateCache.begin(); it != stateCache->contentStateCache.end();) {
                if (isSubDir(it->first, hiddenPath)) {
                    stateCache->contentStateCache.erase(it++);
                } else {
                    ++it;
                }
            }
        }
    }
}

bool ImportService::isHiddenFile(
    const fs::path& entryPath,
    bool isDirectory,
    const fs::directory_entry& dirEntry,
    const AutoScanSetting& settings)
{
    auto&& name = entryPath.filename().string();
    if (name.empty())
        return true;
    if ((name.at(0) == '.' && !settings.hidden)
        || (!settings.followSymlinks && dirEntry.is_symlink())
        || (!isDirectory && name == noMediaName)
        || config->getConfigFilename() == entryPath) {
        log_vdebug("hidden {}", entryPath.string());
        return true;
    }
    return false;
}

void ImportService::createContainers(
    const std::shared_ptr<StateCache>& stateCache,
    int parentContainerId,
    AutoScanSetting& settings)
{
    log_debug("start {} {}", rootPath.string(), parentContainerId);
    for (auto&& [contPath, stateEntry] : stateCache->contentStateCache) {
        if (!stateEntry || stateEntry->getState() != ImportState::New)
            continue;
        auto dirEntry = stateEntry->getDirEntry();
        bool doUpdate = false;
        if (dirEntry.exists(ec) && dirEntry.is_directory(ec)) {
            auto cdsObj = stateEntry->getObject();
            if (cdsObj) {
                auto oldLocation = cdsObj->getLocation();
                cdsObj->setLocation(contPath, CdsEntryType::Directory);
                log_debug("Container renamed {} {}", cdsObj->getTitle(), contPath.filename().string());
                cdsObj->setTitle(contPath.filename().string());
                auto sortKey = expandNumbersString(contPath.filename().stem().string());
                if (!sortKey.empty()) {
                    cdsObj->setSortKey(sortKey);
                }
                doUpdate = true;
                log_debug("Container moved {} {}", oldLocation.string(), contPath.string());
                for (auto&& [childPath, childEntry] : stateCache->contentStateCache) {
                    // find direct folder entry with old name and rely on iteration to rename hierarchy
                    if (childEntry && childPath.parent_path() == contPath) {
                        auto childObj = database->findObjectByPath(oldLocation / childPath.filename(), UNUSED_CLIENT_GROUP, DbFileType::Any);
                        if (childObj)
                            childEntry->setObject(ImportState::New, childObj);
                    }
                }
            }
            if (!cdsObj)
                cdsObj = database->findObjectByPath(contPath, UNUSED_CLIENT_GROUP, DbFileType::Directory);

            if (cdsObj) {
                try {
                    std::shared_ptr<CdsObject> container = std::dynamic_pointer_cast<CdsContainer>(cdsObj);
                    if (!container || !cdsObj->isContainer()) {
                        throw_std_runtime_error("Object {} is not a container", cdsObj->getLocation().string());
                    }
                    auto lastModified = toSeconds(dirEntry.last_write_time(ec));
                    if (lastModified > container->getMTime()) {
                        container->setMTime(lastModified);
                        doUpdate = true;
                    }
                    if (doUpdate) {
                        database->updateObject(cdsObj, nullptr);
                        stateEntry->setObject(ImportState::Created, cdsObj);
                        log_debug("Container updated {} {}", contPath.string(), container->getID());
                    } else {
                        stateEntry->setObject(ImportState::Existing, cdsObj);
                        log_debug("Container found {} {}", contPath.string(), container->getID());
                    }
                } catch (const std::runtime_error& e) {
                    stateEntry->setObject(ImportState::Broken, cdsObj);
                    log_error("createContainers: Failed to load parent container {}, {}", contPath.c_str(), EX(e));
                }
            } else {
                // A web removal leaves the files in place. If the directory is
                // gone from the database, cached IDs below it are stale too.
                const auto cached = getContainer(contPath.string());
                if (cached)
                    clearCache();
                stateEntry->setObject(ImportState::Created, createSingleContainer(parentContainerId, dirEntry, UPNP_CLASS_CONTAINER_FOLDER));
            }
        }
    }
    log_debug("end {}", rootPath.string());
}

bool ImportService::isMediaOrPlaylistItem(const std::shared_ptr<CdsObject>& obj) const
{
    return obj && (obj->isMediaItem() || isPlaylistItem(obj));
}

bool ImportService::isPlaylistItem(const std::shared_ptr<CdsObject>& obj) const
{
    if (obj->isSubClass(UPNP_CLASS_PLAYLIST_ITEM))
        return true;
    if (!obj->isItem())
        return false;
    const auto& item = static_cast<const CdsItem&>(*obj);
    return item.getMediaType(getValueOrDefault(mimetypeContenttypeMap, item.getMimeType())) == ObjectType::Playlist;
}

std::tuple<bool, std::string, std::string> ImportService::getMimeForFile(const fs::path& objectPath) const
{
    /* retrieve information about item and decide if it should be included */
    auto [skip, mimetype] = mime->getMimeType(objectPath, MIMETYPE_DEFAULT);
    if (mimetype.empty()) {
        if (skip)
            log_debug("Mime set empty for file {}", objectPath.c_str());
        else
            log_error("Mime not found for file {}", objectPath.c_str());
        return { skip, "", "" };
    }
    log_debug("Mime '{}' for file {}", mimetype, objectPath.c_str());

    std::string upnpClass = mimeTypeToUpnpClass(mimetype);
    if (upnpClass.empty()) {
        std::string contentType = getValueOrDefault(mimetypeContenttypeMap, mimetype);
        if (contentType == CONTENT_TYPE_OGG) {
            upnpClass = isTheora(objectPath)
                ? UPNP_CLASS_VIDEO_ITEM
                : UPNP_CLASS_MUSIC_TRACK;
        }
    }
    log_debug("UpnpClass '{}' for file {}", upnpClass, objectPath.c_str());

    return { skip, mimetype, upnpClass };
}

/// @brief create items for all discovered files
void ImportService::createItems(
    const std::shared_ptr<StateCache>& stateCache,
    AutoScanSetting& settings)
{
    const auto autoscanDir = scanOwner.lock();
    log_debug("start {}", rootPath.string());
    std::shared_ptr<CdsContainer> parentContainer = nullptr;
    auto lastModifiedCurrentMax = std::chrono::seconds::zero();
    auto lastModifiedNewMax = lastModifiedCurrentMax;
    fs::path contPath;

    for (auto&& [itemPath, stateEntry] : stateCache->contentStateCache) {
        if (!stateEntry) {
            log_debug("broken entry {}", itemPath.string());
            continue;
        }
        auto cdsObj = stateEntry->getObject();
        // cache containers as parent item for following item
        if (cdsObj && cdsObj->isContainer()) {
            std::shared_ptr<CdsContainer> container = std::dynamic_pointer_cast<CdsContainer>(cdsObj);
            if (!contPath.empty()) {
                stateCache->contentStateCache.at(contPath)->setMTime(lastModifiedNewMax);
                if (autoscanDir) {
                    autoscanDir->setCurrentLMT(contPath, lastModifiedNewMax);
                }
            }
            parentContainer = container;
            contPath = itemPath;
            if (autoscanDir) {
                lastModifiedCurrentMax = autoscanDir->getPreviousLMT(contPath, parentContainer);
                lastModifiedNewMax = lastModifiedCurrentMax;
                autoscanDir->setCurrentLMT(contPath, std::chrono::seconds::zero());
            }
        }
        if (stateEntry->getState() != ImportState::New) {
            log_debug("wrong state entry {}", itemPath.string());
            continue;
        }
        // create items from files
        auto dirEntry = stateEntry->getDirEntry();
        if (isRegularFile(dirEntry, ec)) {
            // Start with cached item
            auto contState = stateCache->contentStateCache.at(itemPath.parent_path());
            if (contState)
                parentContainer = std::dynamic_pointer_cast<CdsContainer>(contState->getObject());
            else
                log_error("No Container parent for Item {}", itemPath.string());

            if (!cdsObj) {
                // Search item in database
                log_debug("Searching Item {} in database", itemPath.string());
                cdsObj = database->findObjectByPath(itemPath, UNUSED_CLIENT_GROUP, DbFileType::File);
            }
            if (cdsObj && cdsObj->isItem()) {
                auto isChanged = settings.refreshExisting || (settings.changedObject && settings.changedObject->getID() == cdsObj->getID())
                    || stateEntry->getMTime() != cdsObj->getMTime() || cdsObj->getLocation().string() != dirEntry.path().string();
#ifdef HAVE_JS
                isChanged = isChanged || context->getWritablePlaylists()->needsLayoutRefresh(cdsObj);
#endif
                if (autoscanDir && autoscanDir->getForceRescan())
                    isChanged = isChanged || cdsObj->getClass().empty() || cdsObj->getClass() == UPNP_CLASS_ITEM;
                if (isChanged) {
                    // Update changed item in database
                    log_debug("Updating Item {} in database {}", itemPath.string(), cdsObj->getID());
                    auto item = std::dynamic_pointer_cast<CdsItem>(cdsObj);
                    if (item->getMimeType().empty() || item->getClass().empty() || item->getClass() == UPNP_CLASS_ITEM) {
                        auto [skip, mimetype, upnpClass] = getMimeForFile(itemPath);
                        if (!mimetype.empty()) {
                            item->setMimeType(mimetype);
                        }
                        if (!upnpClass.empty()) {
                            item->setClass(upnpClass);
                        }
                        log_debug("Updating Item properties {} in database: skip {} mimeType {}, upnpClass {}", skip, itemPath.string(), mimetype, upnpClass);
                    }
                    item->clearMetaData();
                    item->clearAuxData();
                    item->clearResources();
                    // get ref'd objects with last mod time
                    auto refDirs = database->getRefObjects(item->getID(), CdsEntryType::ExtraDirectory);
                    std::unordered_set<int> refObjects;
                    for (auto refDir : refDirs) {
                        database->getObjects(refDir, true, refObjects, false, INVALID_OBJECT_ID);
                    }
                    log_debug("Changing location {} to {}", item->getLocation().string(), itemPath.string());
                    item->setLocation(itemPath, CdsEntryType::File);
                    item->setTitle(makeTitle(itemPath, item->getClass()));
                    auto sortKey = expandNumbersString(itemPath.filename().stem().string());
                    if (!sortKey.empty()) {
                        item->setSortKey(sortKey);
                    }
                    const bool updated = updateSingleItem(dirEntry, item, item->getMimeType());
                    if (!updated) {
                        stateEntry->setObject(ImportState::Broken, nullptr);
                        continue;
                    }
                    if (lastModifiedNewMax < cdsObj->getMTime())
                        lastModifiedNewMax = cdsObj->getMTime();
                    std::vector<int> newIds;
                    if (metadataService->afterCreation(item, dirEntry, newIds))
                        addExtraObjects(stateCache, newIds);
                    database->updateObject(item, nullptr);
                    for (auto&& origId : refObjects) {
                        auto newEntry = std::find_if(newIds.begin(), newIds.end(), [&](const auto& entry) {
                            return origId == entry;
                        });
                        if (newEntry == newIds.end()) {
                            log_debug("Deleting orphaned extra item {}", origId);
                            database->removeObject(origId, "", false);
                        }
                    }
                    stateEntry->setObject(ImportState::Created, cdsObj);
                    log_debug("Item changed {} {}", itemPath.string(), cdsObj->getID());
                } else {
                    // Store local item with updated status
                    if (contState && contState->getMTime() < cdsObj->getMTime()) {
                        contState->setMTime(cdsObj->getMTime());
                        if (lastModifiedNewMax < cdsObj->getMTime())
                            lastModifiedNewMax = cdsObj->getMTime();
                    }
                    stateEntry->setObject(ImportState::Existing, cdsObj);
                    log_debug("Item found {} {}", itemPath.string(), cdsObj->getID());
                }
            } else {
                // Create item from scratch
                log_debug("Creating Item {}", itemPath.string());
                auto [skip, newCdsObj] = createSingleItem(dirEntry);
                if (newCdsObj) {
                    cdsObj = newCdsObj;
                    if (contState) {
                        contState->setMTime(cdsObj->getMTime());
                        if (lastModifiedNewMax < cdsObj->getMTime())
                            lastModifiedNewMax = cdsObj->getMTime();
                    }
                    stateEntry->setObject(ImportState::Created, cdsObj);
                    cdsObj->setParentID(parentContainer ? parentContainer->getID() : INVALID_OBJECT_ID);
                    database->addObject(cdsObj, nullptr);
                    std::vector<int> newIds;
                    if (metadataService->afterCreation(std::static_pointer_cast<CdsItem>(cdsObj), dirEntry, newIds))
                        addExtraObjects(stateCache, newIds);
                    database->updateObject(cdsObj, nullptr);
                } else {
                    stateEntry->setObject(ImportState::Broken, cdsObj);
                    cdsObj = nullptr;
                    if (!skip)
                        log_error("Object not created for file {}", dirEntry.path().string());
                }
            }
            if (contState && cdsObj) {
                contState->increaseItemCounter(cdsObj->getMediaType());
                const auto& previous = contState->getFirstObject();
                if (!hasCoverArtPriority() || artworkMediaType(previous) == ObjectType::Unknown || preferMediaArtwork(cdsObj, previous))
                    contState->setFirstObject(cdsObj);
            }
            if (parentContainer) {
                stateEntry->setParentObject(parentContainer);
            }
        } else {
            log_debug("Not a file {}", itemPath.string());
        }
    }
    if (autoscanDir && contPath != "") {
        autoscanDir->setCurrentLMT(contPath, lastModifiedNewMax);
    }
    log_debug("end {}", rootPath.string());
}

std::pair<bool, std::shared_ptr<CdsObject>> ImportService::createSingleItem(const fs::directory_entry& dirEntry) // ToDo: Use StateEntry here
{
    const auto& objectPath = dirEntry.path();
    auto [skip, mimetype, upnpClass] = getMimeForFile(objectPath);
    if (mimetype.empty() && upnpClass.empty()) {
        return { skip, nullptr };
    }
    auto item = std::make_shared<CdsItem>(CdsEntryType::File);
    item->setLocation(objectPath, CdsEntryType::File);

    if (!mimetype.empty()) {
        item->setMimeType(mimetype);
    }
    if (!upnpClass.empty()) {
        item->setClass(upnpClass);
    }

    item->setTitle(makeTitle(objectPath, upnpClass));
    auto sortKey = expandNumbersString(objectPath.filename().stem().string());
    if (!sortKey.empty()) {
        item->setSortKey(sortKey);
    }
    const bool updated = updateSingleItem(dirEntry, item, mimetype);
    if (!updated)
        return { true, nullptr };

    return { skip, item };
}

std::string ImportService::makeTitle(const fs::path& objectPath, const std::string& upnpClass) const
{
    auto f2i = converterManager->f2i();
    std::string title = objectPath.filename().string();
    if (hasReadableNames && upnpClass != UPNP_CLASS_ITEM) {
        title = objectPath.stem().string();
        if (title.length() > 1)
            std::replace(title.begin() + 1, title.end() - 1, '_', ' ');
    }
    auto [mval, err] = f2i->convert(title);
    if (!err.empty()) {
        log_warning("{}: {}", title, err);
    }
    return mval;
}

bool ImportService::updateSingleItem(
    const fs::directory_entry& dirEntry,
    const std::shared_ptr<CdsItem>& item,
    const std::string& mimetype)
{
    const auto autoscanDir = scanOwner.lock();
    const auto mTime = importModifiedTime(dirEntry);
    if (!mTime)
        return false;
    item->setMTime(*mTime);
    item->setUTime(*mTime);

    std::vector<int> newIds;
    try {
        metadataService->extractMetaData(item, dirEntry, newIds);
    } catch (const fs::filesystem_error& ex) {
        // The entry can disappear between enumeration and metadata extraction.
        // Skip just this item so a rescan can finish the rest of the directory.
        const bool missing = autoscanDir && autoscanDir->isMissingEntry(dirEntry.path(), ex);
        if (!missing)
            throw;
        log_debug("Skipping vanished import entry {}", ex.path1().c_str());
        return false;
    } catch (const std::runtime_error& ex) {
        // An update clears the old resources first. Never persist an item
        // that failed before the metadata service added its primary resource.
        const auto resources = item->getResourceCount();
        if (!resources)
            throw;
        log_error("updateSingleItem '{}' failed: {}", dirEntry.path().string(), EX(ex));
    }
    try {
        metadataService->attachResourceFiles(item, dirEntry, newIds);
    } catch (const std::runtime_error& ex) {
        log_error("updateSingleItem '{}' failed: {}", dirEntry.path().string(), EX(ex));
    }
    try {
        updateItemData(item, mimetype);
    } catch (const std::runtime_error& ex) {
        log_error("updateSingleItem '{}' failed: {}", dirEntry.path().string(), EX(ex));
    }
    return true;
}

/// @brief Distinguish a vanished source from an unavailable scan root or a read error.
static bool isMissingLayoutSource(const std::shared_ptr<AutoscanDirectory>& adir, const fs::path& path)
{
    std::error_code error;
    const bool regular = isRegularFile(path, error);
    return !regular && adir->isMissingEntry(path, error);
}

bool ImportService::fillLayout(
    const std::shared_ptr<StateCache>& stateCache,
    const std::shared_ptr<GenericTask>& task,
    const fs::path& requiredPlaylist, DeferredPlaylistRemovals deferredRemovals)
{
    const auto autoscanDir = scanOwner.lock();
    bool complete = requiredPlaylist.empty();
#ifdef HAVE_JS
    std::unordered_set<int> playlists;
#endif
    for (auto&& [contPath, stateEntry] : stateCache->contentStateCache) {
        if (!stateEntry || stateEntry->getState() != ImportState::Created)
            continue;
        // A rescan may have spent a long time extracting metadata for siblings.
        // Do not create virtual containers for a source that has since disappeared.
        const auto& object = stateEntry->getObject();
        const bool watched = autoscanDir && autoscanDir->getScanMode() == AutoscanScanMode::INotify;
        if (watched && object && object->getEntryType() == CdsEntryType::File) {
            const bool missing = isMissingLayoutSource(autoscanDir, contPath);
            if (missing) {
                content->removeObject(autoscanDir, object, contPath, false);
                stateEntry->setObject(ImportState::Broken, nullptr);
                continue;
            }
        }
        stateEntry->setState(ImportState::Loaded);
        const bool required = contPath == requiredPlaylist;
        if (fillSingleLayout(stateEntry, nullptr, stateEntry->getParentObject(), task, required ? deferredRemovals : std::nullopt) && required)
            complete = true;
#ifdef HAVE_JS
        if (object && object->isMediaItem()) {
            for (int id : database->getRefObjects(object->getID(), CdsEntryType::VirtualItem)) {
                auto item = database->loadObject(id);
                auto parent = item ? database->loadObject(item->getParentID()) : nullptr;
                if (parent && parent->isSubClass(UPNP_CLASS_PLAYLIST_CONTAINER) && parent->getRefID() > CDS_ID_ROOT)
                    playlists.insert(parent->getRefID());
            }
        }
#endif
    }
#ifdef HAVE_JS
    for (int id : playlists) {
        auto playlist = database->loadObject(id);
        if (!playlist || !playlist->isItem())
            continue;
        auto adir = content->findAutoscanDirectory(playlist->getLocation());
        auto service = adir ? adir->getImportService() : nullptr;
        (service ? service.get() : this)->fillSingleLayout(nullptr, playlist, nullptr, task);
    }
#endif
    return complete;
}

bool ImportService::fillSingleLayout(
    const std::shared_ptr<ContentState>& state,
    std::shared_ptr<CdsObject> object,
    const std::shared_ptr<CdsContainer>& parent,
    const std::shared_ptr<GenericTask>& task,
    [[maybe_unused]] DeferredPlaylistRemovals deferredRemovals)
{
    const auto autoscanDir = scanOwner.lock();
    std::shared_ptr<CdsObject> cdsObject = state ? state->getObject() : std::move(object);
    log_debug("cds {}, layout {}, autoscanDir {}", !!cdsObject, !!layout, !!autoscanDir);

    if (cdsObject && cdsObject->isItem() && layout) {
        try {
            std::string mimetype = std::static_pointer_cast<CdsItem>(cdsObject)->getMimeType();
            std::string contentType = getValueOrDefault(mimetypeContenttypeMap, mimetype);
            log_vdebug("mimetype {}, contentype {}, autoscanDir {}", mimetype, contentType, (!autoscanDir || autoscanDir->hasContent(cdsObject->getClass())));

            if (contentType == CONTENT_TYPE_PLAYLIST) {
#ifdef HAVE_JS
                if (playlistParserScript) {
                    // only lock mutex while processing playlist layout
                    LayoutAutoLock lock(layoutMutex);
                    std::unordered_set<int> previous;
                    for (auto type : { CdsEntryType::VirtualContainer, CdsEntryType::PlaylistContainer }) {
                        for (int id : database->getRefObjects(cdsObject->getID(), type)) {
                            auto param = BrowseParam(database->loadObject(id), BROWSE_DIRECT_CHILDREN | BROWSE_ITEMS);
                            for (auto&& item : database->browse(param))
                                previous.insert(item->getID());
                        }
                    }
                    bool hasResult = false;
                    auto current = playlistParserScript->processPlaylistObject(cdsObject, task, rootPath, hasResult);
                    if (hasResult) {
                        for (int id : current)
                            previous.erase(id);
                        if (deferredRemovals) {
                            deferredRemovals->get() = std::move(previous);
                        } else {
                            for (int id : previous)
                                database->removeObject(id, "", false);
                        }
                    }
                    return hasResult || !deferredRemovals;
                }
#else
                log_warning("Playlist {} will not be parsed: Gerbera was compiled without JS support!", cdsObject->getLocation().c_str());
#endif // HAVE_JS
            } else if (!autoscanDir || autoscanDir->hasContent(cdsObject->getClass())) {
                processItemLayout(cdsObject, parent, contentType, !!state);
            } else {
                log_debug("File ignored: {} autoscanDir={}, class={}, hasContent={}, mediaType={}", cdsObject->getLocation().string(), !!autoscanDir, cdsObject->getClass(), autoscanDir ? autoscanDir->hasContent(cdsObject->getClass()) : false, autoscanDir ? autoscanDir->getMediaType() : -2);
            }

        } catch (const fs::filesystem_error& ex) {
            const bool missing = autoscanDir && autoscanDir->isMissingEntry(cdsObject->getLocation(), ex);
            if (missing)
                log_debug("Skipping layout for missing file {}", ex.path1().c_str());
            else
                log_error("Failed to build item layout: {}", EX(ex));
        } catch (const std::runtime_error& ex) {
            log_error("{}", EX(ex));
        }
    }
    return false;
}

// The per-scan importer and ContentManager's shared container builder run
// synchronously on the same thread. Keep nested layout calls independent.
static thread_local std::optional<std::vector<std::shared_ptr<CdsContainer>>> layoutContainers;

void ImportService::processItemLayout(
    const std::shared_ptr<CdsObject>& object,
    const std::shared_ptr<CdsContainer>& parent,
    const std::string& contentType,
    bool reconcileExisting)
{
    LayoutAutoLock lock(layoutMutex);
    if (!layout)
        return;

    auto refObjects = reconcileExisting ? database->getRefObjects(object->getID(), CdsEntryType::VirtualItem) : std::vector<int> {};
    log_debug("Updating layout {}", object->getLocation().c_str());
    const auto adir = scanOwner.lock();
    const bool watched = adir && adir->getScanMode() == AutoscanScanMode::INotify && object->getEntryType() == CdsEntryType::File;
    auto previous = std::exchange(layoutContainers, std::nullopt);
    if (watched)
        layoutContainers.emplace();
    auto finish = [&] {
        auto created = std::exchange(layoutContainers, std::move(previous));
        if (!created || created->empty())
            return;
        // A script can skip a vanished item without propagating an exception.
        const bool missing = isMissingLayoutSource(adir, object->getLocation());
        if (missing)
            content->discardEmptyLayoutContainers(*created);
    };
    try {
        layout->processCdsObject(object, parent, rootPath, contentType, containerTypeMap, refObjects);
    } catch (...) {
        try {
            finish();
        } catch (const std::exception& ex) {
            log_error("Failed to clean up interrupted layout: {}", EX(ex));
        }
        throw;
    }
    finish();
}

void ImportService::refreshAudioLayout(const std::shared_ptr<CdsObject>& object, const std::shared_ptr<CdsContainer>& parent)
{
    const auto autoscanDir = scanOwner.lock();
    // Reuse indexed metadata only while the physical source remains unchanged.
    std::error_code error;
    const fs::directory_entry file(object->getLocation(), error);
    if (error)
        throw_std_runtime_error("Cannot inspect source file {}: {}", object->getLocation().string(), error.message());

    const auto regular = isRegularFile(file, error);
    if (error)
        throw_std_runtime_error("Cannot determine source file type {}: {}", file.path().string(), error.message());
    if (!regular)
        throw_std_runtime_error("Source file has changed: {} is not a regular file", file.path().string());

    const auto modified = file.last_write_time(error);
    if (error)
        throw_std_runtime_error("Cannot read source file modification time {}: {}", file.path().string(), error.message());
    if (toSeconds(modified) != object->getMTime())
        throw_std_runtime_error("Source file has changed: {} (modification time)", file.path().string());

    const auto resource = object->getResource(ResourcePurpose::Content);
    const auto size = resource ? resource->getAttribute(ResourceAttribute::SIZE) : std::string();
    if (!size.empty()) {
        const auto expectedSize = stoumaxString(size);
        const auto actualSize = getFileSize(file);
        if (actualSize != expectedSize)
            throw_std_runtime_error("Source file has changed: {} (size {} instead of {})", file.path().string(), actualSize, expectedSize);
    }

    if (autoscanDir && !autoscanDir->hasContent(object->getClass()))
        return;

    const auto item = std::static_pointer_cast<CdsItem>(object);
    const auto contentType = getValueOrDefault(mimetypeContenttypeMap, item->getMimeType());
    // There are no real reference IDs in the captured layout to reconcile.
    processItemLayout(object, parent, contentType, false);
}

void ImportService::parseMetafile(
    const std::shared_ptr<CdsObject>& obj,
    const fs::path& path) const
{
#ifdef HAVE_JS
    try {
        if (metafileParserScript)
            metafileParserScript->processObject(obj, path);
    } catch (const std::runtime_error& e) {
        log_error("{}: {}", path.string(), EX(e));
    }
#else
    log_warning("Metadata file {} will not be parsed: Gerbera was compiled without JS support!", path.string());
#endif // HAVE_JS
}

void ImportService::addExtraObjects(
    const std::shared_ptr<StateCache>& stateCache,
    const std::vector<int>& newIds)
{
    const auto autoscanDir = scanOwner.lock();
    for (auto id : newIds) {
        auto cueObj = database->loadObject(id);
        auto location = cueObj->getLocation();
        auto dirEntry = fs::directory_entry(location);
        stateCache->cacheState(location / cueObj->getTitle(), dirEntry, ImportState::Created, autoscanDir, toSeconds(dirEntry.last_write_time(ec)));
    }
}

std::vector<int> ImportService::parseCueSheet(
    const std::shared_ptr<CdsObject>& obj,
    const fs::path& path) const
{
#ifdef HAVE_JS
    try {
        if (cuesheetParserScript) {
            auto cueIds = cuesheetParserScript->processObject(obj, path);
            return cueIds;
        }
        return {};
    } catch (const std::runtime_error& e) {
        log_error("{}: {}", path.string(), EX(e));
        return {};
    }
#else
    log_warning("CueSheet file {} will not be parsed: Gerbera was compiled without JS support!", path.string());
    return {};
#endif // HAVE_JS
}

void ImportService::updateItemData(const std::shared_ptr<CdsItem>& item, const std::string& mimetype)
{
    if (hasDefaultDate && item->getMetaData(MetadataFields::M_DATE).empty())
        item->addMetaData(MetadataFields::M_DATE, grbLocaltime(item->getMTime()));
    for (auto&& upnpPattern : upnpMap) {
        if (upnpPattern.isMatch(item, mimetype)) {
            item->setClass(upnpPattern.upnpClass);
            log_debug("UpnpClass '{}' for file {} from pattern {}", upnpPattern.upnpClass, item->getLocation().string(), upnpPattern.mimeType);
        }
    }
}

void ImportService::updateFolderArtwork(
    const std::shared_ptr<CdsObject>& item,
    std::shared_ptr<CdsContainer> parent)
{
    if (!hasCoverArtPriority() || artworkMediaType(item) == ObjectType::Unknown)
        return;
    if (!parent && item->getParentID() > CDS_ID_ROOT) {
        try {
            parent = std::dynamic_pointer_cast<CdsContainer>(database->loadObject(item->getParentID()));
        } catch (const ObjectNotFoundException&) {
            return;
        }
    }
    assignFanArt(parent, item, AutoscanMediaMode::Mixed, false /* isDir */, 0, false /* isNew */);
}

void ImportService::finishScan(
    const fs::path& location,
    const std::shared_ptr<CdsContainer>& parent,
    std::chrono::seconds lmt,
    const std::shared_ptr<CdsObject>& firstObject)
{
    const auto autoscanDir = scanOwner.lock();
    if (autoscanDir) {
        autoscanDir->setCurrentLMT(location, lmt > std::chrono::seconds::zero() ? lmt : std::chrono::seconds(1));
        if (parent && lmt > std::chrono::seconds::zero()) {
            parent->setMTime(lmt);
            int count = 0;
            if (firstObject) {
                auto objectLocation = firstObject->getLocation(); // ensure same object is used
                count = std::distance(objectLocation.begin(), objectLocation.end()) - std::distance(location.begin(), location.end());
            }
            database->updateObject(parent, nullptr);
            assignFanArt(parent,
                firstObject,
                AutoscanMediaMode::Mixed,
                false /* isDir */,
                count,
                false /* isNew */);
        }
    }
}

std::shared_ptr<CdsResource> ImportService::findMediaArtwork(
    const std::shared_ptr<CdsContainer>& container,
    const std::shared_ptr<CdsObject>& item,
    const std::shared_ptr<ContainerArtHandler>& handler)
{
    auto current = container->getResource(ResourcePurpose::Thumbnail);
    std::shared_ptr<CdsObject> previous;
    if (current) {
        const auto previousId = stoiString(current->getAttribute(ResourceAttribute::FANART_OBJ_ID));
        if (previousId > CDS_ID_ROOT && previousId != item->getID()) {
            try {
                previous = database->loadObject(previousId);
            } catch (const ObjectNotFoundException&) {
                // Removed items no longer supply artwork.
            }
        }
    }
    const auto folder = item->getLocation().parent_path();
    const bool physicalFolder = container->getEntryType() == CdsEntryType::Directory;
    if (previous && physicalFolder && previous->getLocation().parent_path() != folder)
        previous.reset();

    auto primary = item;
    if (previous && artworkMediaType(previous) != artworkMediaType(item)) {
        if (physicalFolder && artworkMediaType(previous) == ObjectType::Audio)
            primary = previous;
        previous.reset();
    }

    std::shared_ptr<CdsResource> selected;
    for (auto source : coverArtPriority) {
        if (source == ArtworkSource::Pattern) {
            if (container->getEntryType() == CdsEntryType::VirtualContainer && container->isSubClass(UPNP_CLASS_MUSIC_ALBUM)
                && artworkMediaType(item) == ObjectType::Audio) {
                const auto part = static_cast<const CdsItem&>(*item).getPartNumber();
                const auto albumFolder = folder.parent_path();
                const auto albumName = toLower(item->getMetaData(MetadataFields::M_ALBUM));
                const auto albumArtist = toLower(item->getMetaData(MetadataFields::M_ALBUMARTIST));
                const auto parentName = toLower(albumFolder.filename().string());
                // Named disc folders can use box artwork when their parent identifies the album.
                const bool parentIsAlbum = !albumName.empty()
                    && (parentName == albumName || (!albumArtist.empty() && parentName == fmt::format("{} - {}", albumArtist, albumName)));
                if (part > 0 && (parentIsAlbum || toLower(folder.filename().string()) == fmt::format("cd {}", part)))
                    selected = handler->findPatternArtwork(container, item->getLocation(), albumFolder);
            }
            if (!selected)
                selected = handler->findPatternArtwork(container, item->getLocation());
        } else if (source != ArtworkSource::External) {
            auto candidate = primary;
            auto artwork = candidate->getArtwork(source);
            if (auto previousArt = previous ? previous->getArtwork(source) : nullptr; previousArt && (!artwork || preferMediaArtwork(previous, candidate))) {
                candidate = previous;
                artwork = previousArt;
            }
            if (artwork) {
                selected = artwork->clone();
                selected->addAttribute(ResourceAttribute::FANART_OBJ_ID, candidate->getID());
                selected->addAttribute(ResourceAttribute::FANART_RES_ID, artwork->getResId());
            }
        }
        if (selected)
            break;
    }
    return selected;
}

void ImportService::assignContainerArtwork(
    const std::shared_ptr<CdsContainer>& container,
    const std::shared_ptr<CdsObject>& item,
    bool doUpdate)
{
    auto handler = std::static_pointer_cast<ContainerArtHandler>(metadataService->getHandler(ContentHandler::CONTAINERART));
    auto selected = item ? findMediaArtwork(container, item, handler) : nullptr;
    if (!selected)
        selected = handler->findThemeArtwork(container);
    const auto current = container->getResource(ResourcePurpose::Thumbnail);
    if (current ? !current->equals(selected) : selected != nullptr) {
        container->clearResources();
        if (selected)
            container->addResource(selected);
        doUpdate = true;
    }
    if (doUpdate)
        database->updateObject(container, nullptr);
}

void ImportService::assignFanArt(
    const std::shared_ptr<CdsContainer>& container,
    const std::shared_ptr<CdsObject>& refObj,
    AutoscanMediaMode mediaMode,
    bool isDir,
    int count,
    bool isNew,
    const std::shared_ptr<CdsObject>& artworkItem)
{
    if (!container)
        return;

    bool doUpdate = false;
    if (refObj) {
        if (isDir && pcDirTypes && refObj->isItem() && container->getClass() != containerTypeMap.at(mediaMode)) {
            container->setClass(containerTypeMap.at(mediaMode));
            doUpdate = true;
        }
        if (refObj->getMTime() > container->getMTime()) {
            container->setMTime(refObj->getMTime());
            doUpdate = true;
        }
    }

    const bool artist = container->isSubClass(UPNP_CLASS_MUSIC_ARTIST);
    if (!artist && hasCoverArtPriority()) {
        auto item = artworkItem;
        if (!item && container->getEntryType() == CdsEntryType::Directory && artworkMediaType(refObj) != ObjectType::Unknown
            && refObj->getLocation().parent_path() == container->getLocation())
            item = refObj;
        if (artworkMediaType(item) != ObjectType::Unknown && item->getID() > CDS_ID_ROOT) {
            assignContainerArtwork(container, item, doUpdate);
            return;
        }
    }

    auto fanart = container->getResource(ResourcePurpose::Thumbnail);
    const auto isFallback = fanart && !fanart->getOption(RESOURCE_OPTION_CONTAINER_ART_FALLBACK).empty();
    if (containerCache.getFanArt(container->getID()) && (artist || !isFallback)) {
        log_debug("Already {} assigned fanart {}", container->getLocation().string(), container->getID());
        if (doUpdate)
            database->updateObject(container, nullptr);
        return;
    }

    // Artist artwork is independent of the tracks encountered during this scan.
    if (artist) {
        assignContainerArtwork(container, nullptr, doUpdate);
        containerCache.setFanArt(container->getID(), container);
        return;
    }

    if (isFallback) {
        container->clearResources();
        fanart = nullptr;
        doUpdate = true;
    }
    if (fanart && fanart->getHandlerType() != ContentHandler::CONTAINERART) {
        // remove stale references
        auto fanartObjId = stoiString(fanart->getAttribute(ResourceAttribute::FANART_OBJ_ID));
        try {
            if (fanartObjId > CDS_ID_ROOT) {
                log_debug("Object {} assigned fanart {}", container->getLocation().string(), container->getID());
                database->loadObject(fanartObjId);
            }
        } catch (const ObjectNotFoundException&) {
            log_warning("Object fanart {} broken {}", container->getLocation().string(), fanartObjId);
            container->removeResource(fanart->getHandlerType());
            doUpdate = true;
            fanart = nullptr;
        }
    }
    if (!fanart || isNew || fanart->getHandlerType() != ContentHandler::CONTAINERART) {
        if (fanart) {
            container->clearResources();
            doUpdate = true;
        }
        std::vector<int> newIds;
        metadataService->getHandler(ContentHandler::CONTAINERART)->fillMetadata(container, newIds);
        auto containerart = container->getResource(ResourcePurpose::Thumbnail);
        if (containerart) {
            fanart = containerart;
        } else if (fanart) {
            container->addResource(fanart); // restore if no image matches
        }
        log_debug("fanart {} from dir {}", container->getLocation().string(), containerart != nullptr);
    }

    if (refObj && !fanart) {
        auto location = container->getLocation();
        if (refObj->isContainer() || (count < containerImageParentCount && container->getParentID() != CDS_ID_ROOT && std::distance(location.begin(), location.end()) > containerImageMinDepth)) {
            auto refFanArt = refObj->getResource(ResourcePurpose::Thumbnail);
            if (refFanArt && refFanArt->getOption(RESOURCE_OPTION_CONTAINER_ART_FALLBACK).empty()) {
                auto fanArtObj = refObj;
                auto fanArtObjId = refObj->getID();
                auto fanArtResId = refFanArt->getResId();
                if (refObj->getID() <= CDS_ID_ROOT) {
                    fanArtObj = database->loadObject(refObj->getRefID());
                    auto fanartRef = fanArtObj->getResource(ResourcePurpose::Thumbnail);
                    fanArtResId = fanartRef->getResId();
                }
                if (fanArtObj->isItem() && fanArtResId == 0) {
                    for (auto&& res : fanArtObj->getResources()) {
                        if (res->getPurpose() == ResourcePurpose::Thumbnail)
                            break;
                        fanArtResId++;
                    }
                }
                if (refFanArt->getAttribute(ResourceAttribute::RESOURCE_FILE).empty()) {
                    if (fanArtObjId > CDS_ID_ROOT) {
                        fanart = refFanArt->clone();
                        fanart->addAttribute(ResourceAttribute::FANART_OBJ_ID, fanArtObjId);
                        fanart->addAttribute(ResourceAttribute::FANART_RES_ID, fanArtResId);
                    }
                } else {
                    fanart = refFanArt;
                }
                log_debug("fanart {} from ref {}", location.string(), fanart != nullptr);
            }
        }
    }
    if (!fanart)
        fanart = metadataService->getHandler(ContentHandler::CONTAINERART)->fillFallbackMetadata(container);
    if (fanart) {
        container->clearResources();
        container->addResource(fanart->clone()); // overwrite all other resources
        doUpdate = true;
        if (fanart->getOption(RESOURCE_OPTION_CONTAINER_ART_FALLBACK).empty())
            containerCache.setFanArt(container->getID(), container);
    }
    if (doUpdate)
        database->updateObject(container, nullptr);
}

std::shared_ptr<CdsContainer> ImportService::getContainer(const std::string& location) const
{
    return containerCache.at(location);
}

std::shared_ptr<CdsContainer> ImportService::createSingleContainer(
    int parentContainerId,
    const fs::directory_entry& dirEntry,
    const std::string& upnpClass)
{
    std::vector<std::shared_ptr<CdsObject>> cVec;
    auto location = dirEntry.path();
    for (auto&& segment : location) {
        if (segment != "/") {
            cVec.push_back(std::make_shared<CdsContainer>(segment.string(), upnpClass, CdsEntryType::Directory));
        }
    }
    std::vector<int> createdIds;
    addContainerTree(parentContainerId, cVec, nullptr, createdIds);

    {
        auto result = containerCache.at(location);
        if (result) {
            result->setMTime(toSeconds(dirEntry.last_write_time(ec)));
            return result;
        }
    }
    return {};
}

std::pair<int, bool> ImportService::addContainerTree(
    int parentContainerId,
    const std::vector<std::shared_ptr<CdsObject>>& chain,
    const std::shared_ptr<CdsObject>& refItem,
    std::vector<int>& createdIds,
    const ContainerCapture& capture)
{
    log_debug("start '{}' {}", rootPath.string(), parentContainerId);
    std::string tree; // accumulate path to container here
    int result = parentContainerId;
    bool isNew = false;
    int count = 0;

    for (auto&& item : chain) {
        bool isVirtual = item->getEntryType() != CdsEntryType::Directory && item->getEntryType() != CdsEntryType::File;
        std::string subTree;
        if (item->getTitle().empty()) {
            log_error("Received chain item without title");
            return { INVALID_OBJECT_ID, false };
        }
        tree = fmt::format("{}{}{}", tree, VIRTUAL_CONTAINER_SEPARATOR, escape(item->getTitle(), VIRTUAL_CONTAINER_ESCAPE, VIRTUAL_CONTAINER_SEPARATOR));
        log_debug("Received container chain item {}", tree);
        if (isVirtual) {
            for (auto&& [key, val] : configLayoutMapping) {
                tree = std::regex_replace(tree, std::regex(key), val);
            }
            auto dirKeyValues = std::vector<std::string>();
            for (auto&& vdirSetting : virtualDirKeys) {
                std::string field;
                std::string upnpClass;
                for (auto&& [key, vdirField] : vdirSetting) {
                    if (key == "metadata")
                        field = vdirField;
                    if (key == "class")
                        upnpClass = vdirField;
                }
                if (!item->isSubClass(upnpClass))
                    continue;
                if (field == "LOCATION") {
                    std::string location = item->getLocation().c_str();
                    if (!location.empty()) {
                        dirKeyValues.push_back(location);
                        item->setLocation("", item->getEntryType());
                    }
                } else if (endswith(field, "_1")) {
                    auto metaField = MetaEnumMapper::remapMetaDataField(field.replace(field.end() - 2, field.end(), ""));
                    auto keyValue = item->getMetaData(metaField);
                    if (!keyValue.empty())
                        dirKeyValues.push_back(keyValue);
                } else if (!field.empty()) {
                    auto metaField = MetaEnumMapper::remapMetaDataField(field);
                    auto keyValueGroup = item->getMetaGroup(metaField);
                    if (!keyValueGroup.empty())
                        for (auto&& keyValue : keyValueGroup)
                            dirKeyValues.push_back(keyValue);
                }
            }
            if (!dirKeyValues.empty()) {
                subTree = fmt::format("{}@{}", tree, fmt::join(dirKeyValues, "@"));
            } else {
                subTree = tree;
            }
            if (!hasCaseSensitiveNames) {
                subTree = toLower(subTree);
            }
#ifdef HAVE_JS
            if (item->hasFlag(ObjectFlag::PlaylistReference))
                subTree = context->getWritablePlaylists()->layoutKey(item, subTree);
#endif
            if (!capture && !containerCache.at(subTree)) {
                auto cont = database->findObjectByPath(subTree, UNUSED_CLIENT_GROUP, DbFileType::Virtual);
                if (cont && cont->isContainer())
                    containerCache.set(subTree, std::dynamic_pointer_cast<CdsContainer>(cont));
                else
                    containerCache.set(subTree, nullptr);
                log_debug("Loaded container chain item {} -> {}", subTree, cont && cont->isContainer());
            }
        } else if (subTree.empty()) {
            subTree = tree;
        }
        if (capture) {
            result = capture(result, item, subTree);
            continue;
        }
        if (!containerCache.at(subTree)) {
            item->removeMetaData(MetadataFields::M_TITLE);
            item->addMetaData(MetadataFields::M_TITLE, item->getTitle());
            item->setParentID(result);
            if (item->isContainer()) {
                auto cont = std::dynamic_pointer_cast<CdsContainer>(item);
                cont->setVirtual(isVirtual);
                log_debug("Creating container chain item {} virtual {}", subTree, cont->isVirtual());
                const bool inserted = database->addContainer(result, subTree, cont, &result);
                if (inserted)
                    createdIds.push_back(result);
                auto container = std::dynamic_pointer_cast<CdsContainer>(database->loadObject(result));
                if (inserted && isVirtual && layoutContainers)
                    layoutContainers->push_back(container);
                containerCache.set(subTree, container);
                if (item->getMTime() > container->getMTime()) {
                    createdIds.push_back(result); // ensure update
                }
                isNew = true;
                container->setUpnpShortcut(cont->getUpnpShortcut());
            }
        } else {
            result = containerCache.at(subTree)->getID();
            if (item->getMTime() > containerCache.at(subTree)->getMTime()) {
                createdIds.push_back(result);
            }
        }
        count++;
        if (isVirtual) {
            std::shared_ptr<CdsObject> artworkItem;
            if (!coverArtPriority.empty() && item->isContainer()) {
                const auto source = std::static_pointer_cast<CdsContainer>(item)->getArtworkSource();
                if (source > CDS_ID_ROOT) {
                    try {
                        artworkItem = refItem && refItem->getID() == source ? refItem : database->loadObject(source);
                    } catch (const ObjectNotFoundException&) {
                        // The source was removed before the layout used it.
                    }
                } else if (item->isSubClass(UPNP_CLASS_MUSIC_ALBUM) && artworkMediaType(refItem) == ObjectType::Audio) {
                    artworkItem = refItem;
                }
            }
            assignFanArt(containerCache.at(subTree),
                refItem && count > containerImageMinDepth ? refItem : item,
                AutoscanMediaMode::Mixed,
                false /* isDir */,
                chain.size() - count,
                isNew,
                artworkItem);
        }
    }
    log_debug("end '{}' {} {}", tree, result, isNew);
    return { result, isNew };
}

void ImportService::updateFanArt(const std::shared_ptr<StateCache>& stateCache, bool isDir)
{
    for (auto&& [contPath, stateEntry] : stateCache->contentStateCache) {
        if (!stateEntry || !stateEntry->getObject() || !stateEntry->getObject()->isItem() || stateEntry->getState() != ImportState::Loaded)
            continue;

        auto dirEntry = stateEntry->getDirEntry();
        auto item = std::dynamic_pointer_cast<CdsItem>(stateEntry->getObject());
        try {
            std::vector<int> newIds;
            if (metadataService->attachResourceFiles(item, dirEntry, newIds))
                database->updateObject(item, nullptr);
        } catch (const std::runtime_error& ex) {
            log_error("Updating FanArt for '{}' failed: {}", dirEntry.path().string(), EX(ex));
        }
    }
    for (auto&& [contPath, stateEntry] : stateCache->contentStateCache) {
        if (!stateEntry || !stateEntry->getObject() || !stateEntry->getObject()->isContainer())
            continue;
        std::shared_ptr<CdsContainer> container = std::dynamic_pointer_cast<CdsContainer>(stateEntry->getObject());
        assignFanArt(container,
            stateEntry->getFirstObject(),
            stateEntry->getMediaMode(),
            isDir,
            1,
            false /* isNew */);
    }
}
