/*GRB*

    Gerbera - https://gerbera.io/

    metacontent_handler.cc - this file is part of Gerbera.

    Copyright (C) 2020-2026 Gerbera Contributors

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

/// @file metadata/metacontent_handler.cc
#define GRB_LOG_FAC GrbLogFacility::metadata

#include "metacontent_handler.h" // API

#include "cds/cds_container.h"
#include "cds/cds_item.h"
#include "cds/cds_objects.h"
#include "cds/cds_resource.h"
#include "config/config.h"
#include "config/config_definition.h"
#include "config/config_val.h"
#include "config/result/directory_tweak.h"
#include "content/content.h"
#include "context.h"
#include "database/database.h"
#include "iohandler/file_io_handler.h"
#include "upnp/upnp_common.h"
#include "util/mime.h"
#include "util/string_converter.h"
#include "util/tools.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <regex>
#include <sys/stat.h>

static std::vector<std::string> expandFileExtensions(const std::vector<std::string>& names)
{
    std::vector<std::string> result;
    for (const auto& name : names) {
        const auto group = name.rfind(".{");
        if (group == std::string::npos || name.back() != '}') {
            result.push_back(name);
            continue;
        }
        auto extensions = splitString(name.substr(group + 2, name.size() - group - 3), ',', '\0', true);
        for (auto& extension : extensions)
            trimStringInPlace(extension);
        if (std::any_of(extensions.begin(), extensions.end(), [](const auto& extension) {
                return extension.empty() || extension.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") != std::string::npos;
            })) {
            result.push_back(name);
            continue;
        }
        const auto prefix = name.substr(0, group + 1);
        for (const auto& extension : extensions)
            result.push_back(prefix + extension);
    }
    return result;
}

ContentPathSetup::ContentPathSetup(
    std::shared_ptr<Config> config,
    std::shared_ptr<Database> database,
    const std::shared_ptr<ConfigDefinition>& definition,
    ConfigVal fileListOption,
    ConfigVal dirListOption)
    : config(std::move(config))
    , database(std::move(database))
    , names(expandFileExtensions(this->config->getArrayOption(fileListOption)))
    , patterns(this->config->getVectorOption(dirListOption))
    , allTweaks(this->config->getDirectoryTweakOption(ConfigVal::IMPORT_DIRECTORIES_LIST))
    , caseSensitive(this->config->getBoolOption(ConfigVal::IMPORT_RESOURCES_CASE_SENSITIVE))
    , definition(definition)
{
}

std::vector<fs::path> ContentPathSetup::getContentPath(
    const std::shared_ptr<CdsObject>& obj,
    const std::string& setting,
    fs::path folder,
    ContentPathMode mode,
    const fs::path& mediaLocation) const
{
    auto objLocation = obj->getLocation();
    const bool useMediaLocation = !mediaLocation.empty();
    const auto& tweakLocation = useMediaLocation ? mediaLocation : objLocation;
    auto tweak = allTweaks ? allTweaks->getKey(tweakLocation) : nullptr;
    auto files = !tweak || !tweak->hasSetting(setting) ? this->names : expandFileExtensions({ tweak->getSetting(setting) });
    const bool artist = setting == SETTING_CONTAINERART && obj->isSubClass(UPNP_CLASS_MUSIC_ARTIST);
    const auto namesArtist = [](const std::string& pattern) {
        return pattern.find("%filename%") != std::string::npos || pattern.find("%title%") != std::string::npos
            || pattern.find("%artist%") != std::string::npos;
    };
    if (setting == SETTING_CONTAINERART) {
        std::vector<std::string> selectedFiles;
        for (const auto& name : files) {
            if (name == "%upnpclass%.png") {
                if (mode == ContentPathMode::Primary)
                    continue;
                auto className = obj->getClass();
                while (startswith(className, UPNP_CLASS_CONTAINER)) {
                    selectedFiles.push_back(className + ".png");
                    if (className == UPNP_CLASS_MUSIC_ARTIST)
                        break;
                    className.erase(className.find_last_of('.'));
                }
            } else if (mode == ContentPathMode::Primary && (!artist || namesArtist(name))) {
                selectedFiles.push_back(name);
            }
        }
        files = std::move(selectedFiles);
    }
    auto isCaseSensitive = tweak && tweak->hasCaseSensitive() ? tweak->getCaseSensitive() : this->caseSensitive;

    static auto nameOption = definition->removeAttribute(ConfigVal::A_IMPORT_RESOURCES_NAME);
    static auto extOption = definition->removeAttribute(ConfigVal::A_IMPORT_RESOURCES_EXT);
    static auto pttOption = definition->removeAttribute(ConfigVal::A_IMPORT_RESOURCES_PTT);
    static auto mimeOption = definition->removeAttribute(ConfigVal::A_IMPORT_RESOURCES_MIME);

    std::vector<fs::path> result;

    // resources directly added with add-file
    if (!files.empty()) {
        if (folder.empty()) {
            folder = (obj->isContainer()) ? objLocation : objLocation.parent_path();
        }
        log_debug("Folder name: {}", folder.c_str());

        if (isCaseSensitive) {
            // directly search files using name
            for (auto&& name : files) {
                auto contentFile = folder / expandName(name, obj);
                std::error_code ec;
                if (!isRegularFile(contentFile, ec) || contentFile == objLocation) // no error throwing, please
                    continue;

                log_debug("{}: found", contentFile.c_str());
                result.push_back(std::move(contentFile));
            }
        } else {
            std::map<std::string, fs::path> fileNames;
            std::error_code ec;
            // get all files in lowercase
            for (auto&& p : fs::directory_iterator(folder, ec))
                if (isRegularFile(p, ec) && p.path() != objLocation)
                    fileNames[toLower(p.path().filename().string())] = p;

            // filter files matching filenames
            for (auto&& name : files) {
                auto fileName = toLower(expandName(name, obj));
                if (auto match = fileNames.find(fileName); match != fileNames.end()) {
                    log_debug("{}: found", match->first);
                    result.push_back(match->second);
                }
            }
        }
    }

    // resources added with add-dir
    if (mode == ContentPathMode::Primary && !patterns.empty()) {
        // filter files matching patterns
        for (auto&& pattern : patterns) {
            std::string dir;
            std::string ext;
            std::string ptt;
            std::string mime;
            for (auto&& [key, val] : pattern) {
                if (key == nameOption)
                    dir = val;
                else if (key == extOption)
                    ext = val;
                else if (key == pttOption)
                    ptt = val;
                else if (key == mimeOption) {
                    mime = val;
                    std::vector<std::string> parts = splitString(mime, '/');
                    if (parts.size() == 2 && parts.at(1) == "*")
                        mime = fmt::format("{}/", parts.at(0));
                }
            }
            if (artist && !namesArtist(dir) && !namesArtist(ptt) && !namesArtist(ext))
                continue;
            auto contentPath = useMediaLocation && (dir.empty() || dir == ".")
                ? folder
                : fs::path(expandName(dir, obj));
            auto extn = useMediaLocation && ext.empty() ? fs::path {} : fs::path(expandName(ext, obj));
            if (!useMediaLocation || !ptt.empty())
                ptt = expandName(ptt, obj);
            auto stem = isCaseSensitive ? extn.stem().string() : toLower(extn.stem().string());
            if (extn.has_extension()) {
                extn = isCaseSensitive ? extn.extension().string() : toLower(extn.extension().string());
            } else {
                extn = fmt::format(".{}", isCaseSensitive ? ext : toLower(ext));
                stem.clear();
            }
            if (!ptt.empty()) {
                replaceAllString(ptt, "?", ".");
                replaceAllString(ptt, "*", ".*");
                stem = fmt::format("{}{}", ptt, stem);
            }
            if (!stem.empty()) {
                replaceAllString(stem, "[", "\\\[");
                replaceAllString(stem, "]", "\\]");
                replaceAllString(stem, "(", "\\\(");
                replaceAllString(stem, ")", "\\)");
                replaceAllString(stem, "{", "\\\{");
                replaceAllString(stem, "}", "\\}");
            }
            auto flags = std::regex::ECMAScript;
            if (useMediaLocation && !isCaseSensitive)
                flags |= std::regex::icase;
            auto re = std::regex(fmt::format("^{}$", stem), flags);

            std::error_code ec;
            if (contentPath.is_relative()) {
                contentPath = fs::weakly_canonical(folder / contentPath);
            }
            if (!fs::is_directory(contentPath)) {
                log_debug("{}: not a directory", contentPath.string());
                continue;
            }
            // Check files using patterns
            for (auto&& contentFile : fs::directory_iterator(contentPath, ec)) {
                if (isRegularFile(contentFile, ec)
                    && (ext.empty() || (isCaseSensitive && contentFile.path().extension() == extn) || (!isCaseSensitive && toLower(contentFile.path().extension().string()) == extn))
                    && contentFile.path() != objLocation) //
                {
                    fs::path resourceLocation;
                    if (!stem.empty()) {
                        if (std::regex_match(contentFile.path().stem().string(), re)) {
                            log_debug("{}: found", contentFile.path().string());
                            resourceLocation = contentFile.path();
                        }
                    } else {
                        log_debug("{}: found", contentFile.path().string());
                        resourceLocation = contentFile.path();
                    }
                    if (!resourceLocation.empty() && !mime.empty()) {
                        auto cdsObj = database->findObjectByPath(resourceLocation, DEFAULT_CLIENT_GROUP, DbFileType::File);
                        resourceLocation.clear();
                        if (cdsObj && cdsObj->isItem()) {
                            auto cdsItem = std::dynamic_pointer_cast<CdsItem>(cdsObj);
                            if (startswith(cdsItem->getMimeType(), mime))
                                resourceLocation = contentFile.path();
                        }
                    }
                    if (!resourceLocation.empty()) {
                        result.push_back(resourceLocation);
                    }
                }
            }
        }
    }
    if (result.empty()) // required to detect no match
        result.emplace_back();
    return result;
}

static constexpr std::array metaTags {
    std::pair("%album%", MetadataFields::M_ALBUM),
    std::pair("%albumArtist%", MetadataFields::M_ALBUMARTIST),
    std::pair("%artist%", MetadataFields::M_ARTIST),
    std::pair("%genre%", MetadataFields::M_GENRE),
    std::pair("%title%", MetadataFields::M_TITLE),
    std::pair("%composer%", MetadataFields::M_COMPOSER),
};

std::string ContentPathSetup::expandName(const std::string& name, const std::shared_ptr<CdsObject>& obj)
{
    std::string copy(name);
    auto path = (obj->isItem()) ? obj->getLocation().parent_path().string() : obj->getLocation().string();
    if (name.empty())
        return path;
    else if (name.at(0) == '.') {
        return copy.replace(0, 1, path);
    }

    // The artist tag can identify the album artist instead of the collaboration.
    if (obj->isSubClass(UPNP_CLASS_MUSIC_ARTIST))
        replaceString(copy, "%artist%", obj->getTitle());
    for (auto&& [key, val] : metaTags)
        replaceString(copy, key, obj->getMetaData(val));
    replaceString(copy, "%upnpclass%", obj->getClass());

    if (obj->isItem()) {
        fs::path location = obj->getLocation();
        replaceString(copy, "%filename%", location.stem().string());
    }
    if (obj->isContainer()) {
        auto title = obj->getTitle();
        if (!title.empty())
            replaceString(copy, "%filename%", title);
        fs::path location = obj->getLocation();
        replaceString(copy, "%filename%", location.filename().string());
    }
    return copy;
}

MetacontentHandler::MetacontentHandler(
    const std::shared_ptr<Context>& context,
    ConfigVal fileListOption,
    ConfigVal dirListOption)
    : MetadataHandler(context)
    , f2i(context->getConverterManager()->f2i())
    , definition(context->getDefinition())
    , database(context->getDatabase())
    , setup(std::make_unique<ContentPathSetup>(this->config, this->database, this->definition, fileListOption, dirListOption))
{
}

MetacontentHandler::~MetacontentHandler() = default;

FanArtHandler::FanArtHandler(const std::shared_ptr<Context>& context)
    : MetacontentHandler(context, ConfigVal::IMPORT_RESOURCES_FANART_FILE_LIST, ConfigVal::IMPORT_RESOURCES_FANART_DIR_LIST)
{
}

bool FanArtHandler::isSupported(
    const std::string& contentType,
    bool isOggTheora,
    const std::string& mimeType,
    ObjectType mediaType)
{
    return mediaType == ObjectType::Audio || mediaType == ObjectType::Video;
}

bool FanArtHandler::fillMetadata(
    const std::shared_ptr<CdsObject>& obj,
    std::vector<int>& newIds)
{
    log_debug("Running fanart handler on {}", obj->getLocation().c_str());
    auto pathList = setup->getContentPath(obj, SETTING_FANART);

    bool result = false;
    if (pathList.empty() || pathList[0].empty())
        obj->removeResource(ContentHandler::FANART);

    for (auto&& path : pathList) {
        if (!path.empty()) {
            std::string type = path.extension().string().substr(1);
            auto mimeType = std::get<1>(mime->getMimeType(path, fmt::format("image/{}", type)));
            auto [mval, err] = f2i->convert(path.string());
            if (!err.empty()) {
                log_warning("{}: {}", path.string(), err);
            }
            auto resource = obj->getResource(ResourceAttribute::RESOURCE_FILE, mval);
            if (resource)
                continue;

            resource = std::make_shared<CdsResource>(ContentHandler::FANART, ResourcePurpose::Thumbnail);
            if (!mimeType.empty()) {
                resource->addAttribute(ResourceAttribute::PROTOCOLINFO, renderProtocolInfo(mimeType));
                resource->addAttribute(ResourceAttribute::RESOURCE_FILE, mval);
            }
            obj->addResource(resource);
            result = true;
        }
    }
    return result;
}

std::unique_ptr<IOHandler> FanArtHandler::serveContent(const std::shared_ptr<CdsObject>& obj, const std::shared_ptr<CdsResource>& resource)
{
    fs::path path = resource->getAttribute(ResourceAttribute::RESOURCE_FILE);
    if (path.empty()) {
        path = setup->getContentPath(obj, SETTING_FANART)[0];
    }
    log_debug("FanArt: Opening name: {}", path.c_str());
    struct stat statbuf;
    int ret = stat(path.c_str(), &statbuf);
    if (ret != 0) {
        log_warning("File does not exist: {} ({})", path.c_str(), std::strerror(errno));
        return nullptr;
    }
    return std::make_unique<FileIOHandler>(path);
}

ContainerArtHandler::ContainerArtHandler(const std::shared_ptr<Context>& context)
    : MetacontentHandler(context, ConfigVal::IMPORT_RESOURCES_CONTAINERART_FILE_LIST, ConfigVal::IMPORT_RESOURCES_CONTAINERART_DIR_LIST)
{
}

bool ContainerArtHandler::fillMetadata(
    const std::shared_ptr<CdsObject>& obj,
    std::vector<int>& newIds)
{
    auto pathList = setup->getContentPath(obj, SETTING_CONTAINERART, config->getOption(ConfigVal::IMPORT_RESOURCES_CONTAINERART_LOCATION));
    if (pathList.empty() || pathList[0].empty()) {
        pathList = setup->getContentPath(obj, SETTING_CONTAINERART);
    }

    return fillMetadata(obj, pathList);
}

std::shared_ptr<CdsResource> ContainerArtHandler::findPatternArtwork(
    const std::shared_ptr<CdsContainer>& obj,
    const fs::path& mediaLocation,
    const fs::path& searchFolder)
{
    const auto paths = setup->getContentPath(obj, SETTING_CONTAINERART,
        searchFolder.empty() ? mediaLocation.parent_path() : searchFolder, ContentPathMode::Primary, mediaLocation);
    const auto match = std::find_if(paths.begin(), paths.end(), [&](const auto& path) {
        return !path.empty() && startswith(std::get<1>(mime->getMimeType(path)), "image/")
            && std::ifstream(path, std::ios::binary);
    });
    if (match == paths.end())
        return nullptr;

    auto target = std::make_shared<CdsContainer>(obj->getEntryType());
    fillMetadata(target, { *match });
    return target->getResource(ResourcePurpose::Thumbnail);
}

std::shared_ptr<CdsResource> ContainerArtHandler::findThemeArtwork(const std::shared_ptr<CdsContainer>& obj)
{
    const auto location = config->getOption(ConfigVal::IMPORT_RESOURCES_CONTAINERART_LOCATION);
    if (location.empty() && !obj->isSubClass(UPNP_CLASS_MUSIC_ARTIST))
        return nullptr;

    auto paths = setup->getContentPath(obj, SETTING_CONTAINERART, location);
    auto target = std::make_shared<CdsContainer>(obj->getEntryType());
    target->setClass(obj->getClass());
    if (!paths.empty() && !paths.front().empty())
        fillMetadata(target, { paths.front() });
    if (location.empty())
        return target->getResource(ResourcePurpose::Thumbnail);
    return fillFallbackMetadata(target);
}

std::shared_ptr<CdsResource> ContainerArtHandler::fillFallbackMetadata(const std::shared_ptr<CdsObject>& obj)
{
    if (auto resource = obj->getResource(ResourcePurpose::Thumbnail))
        return resource;
    auto paths = setup->getContentPath(obj, SETTING_CONTAINERART,
        config->getOption(ConfigVal::IMPORT_RESOURCES_CONTAINERART_LOCATION), ContentPathMode::Fallback);
    paths.resize(1); // the nearest configured class is the only default
    if (!fillMetadata(obj, paths))
        return nullptr;
    auto resource = obj->getResource(ResourcePurpose::Thumbnail);
    resource->addOption(RESOURCE_OPTION_CONTAINER_ART_FALLBACK, "yes");
    return resource;
}

bool ContainerArtHandler::fillMetadata(
    const std::shared_ptr<CdsObject>& obj,
    const std::vector<fs::path>& pathList)
{
    bool result = false;
    if (pathList.empty() || pathList[0].empty())
        obj->removeResource(ContentHandler::CONTAINERART);

    for (auto&& path : pathList) {
        if (!path.empty()) {
            log_debug("Running ContainerArt handler on {}", !path.empty() ? path.c_str() : obj->getLocation().c_str());
            std::string type = path.extension().string().substr(1);
            auto [mval, err] = f2i->convert(path.string());
            if (!err.empty()) {
                log_warning("{}: {}", path.string(), err);
            }
            auto resource = obj->getResource(ResourceAttribute::RESOURCE_FILE, mval);
            if (resource)
                continue;

            resource = std::make_shared<CdsResource>(ContentHandler::CONTAINERART, ResourcePurpose::Thumbnail);
            auto mimeType = std::get<1>(mime->getMimeType(path, fmt::format("image/{}", type)));
            if (!mimeType.empty()) {
                resource->addAttribute(ResourceAttribute::PROTOCOLINFO, renderProtocolInfo(mimeType));
                resource->addAttribute(ResourceAttribute::RESOURCE_FILE, mval);
            }
            obj->addResource(resource);
            result = true;
        }
    }
    return result;
}

std::unique_ptr<IOHandler> ContainerArtHandler::serveContent(const std::shared_ptr<CdsObject>& obj, const std::shared_ptr<CdsResource>& resource)
{
    fs::path path = resource->getAttribute(ResourceAttribute::RESOURCE_FILE);
    if (path.empty()) {
        path = setup->getContentPath(obj, SETTING_CONTAINERART, config->getOption(ConfigVal::IMPORT_RESOURCES_CONTAINERART_LOCATION))[0];
        if (path.empty()) {
            path = setup->getContentPath(obj, SETTING_CONTAINERART)[0];
        }
    }
    log_debug("ContainerArt: Opening name: {}", path.c_str());
    struct stat statbuf;
    int ret = stat(path.c_str(), &statbuf);
    if (ret != 0) {
        log_warning("File does not exist: {} ({})", path.c_str(), std::strerror(errno));
        return nullptr;
    }
    return std::make_unique<FileIOHandler>(path);
}

SubtitleHandler::SubtitleHandler(const std::shared_ptr<Context>& context)
    : MetacontentHandler(context, ConfigVal::IMPORT_RESOURCES_SUBTITLE_FILE_LIST, ConfigVal::IMPORT_RESOURCES_SUBTITLE_DIR_LIST)
{
}

bool SubtitleHandler::isSupported(
    const std::string& contentType,
    bool isOggTheora,
    const std::string& mimeType,
    ObjectType mediaType)
{
    return mediaType == ObjectType::Video;
}

bool SubtitleHandler::fillMetadata(
    const std::shared_ptr<CdsObject>& obj,
    std::vector<int>& newIds)
{
    auto pathList = setup->getContentPath(obj, SETTING_SUBTITLE);
    auto objFilename = obj->getLocation().filename().stem().string();

    bool result = false;
    if (pathList.empty() || pathList[0].empty())
        obj->removeResource(ContentHandler::SUBTITLE);

    for (auto&& path : pathList) {
        if (!path.empty()) {
            log_debug("Running subtitle handler on {} -> {}", obj->getLocation().c_str(), path.c_str());
            auto [mval, err] = f2i->convert(path.string());
            if (!err.empty()) {
                log_warning("{}: {}", path.string(), err);
            }
            auto resource = obj->getResource(ResourceAttribute::RESOURCE_FILE, mval);
            if (resource)
                continue;

            resource = std::make_shared<CdsResource>(ContentHandler::SUBTITLE, ResourcePurpose::Subtitle);
            std::string type = path.extension().string().substr(1);

            auto mimeType = std::get<1>(mime->getMimeType(path, fmt::format("text/{}", type)));
            auto pos = mimeType.find("plain");
            if (pos != std::string::npos) {
                mimeType = fmt::format("{}{}", mimeType.substr(0, pos), type);
            }

            resource->addAttribute(ResourceAttribute::PROTOCOLINFO, renderProtocolInfo(mimeType));
            resource->addAttribute(ResourceAttribute::RESOURCE_FILE, mval);
            resource->addAttribute(ResourceAttribute::TYPE, type);
            auto lang = path.stem().string();
            if (startswith(lang, objFilename)) {
                replaceAllString(lang, objFilename, ""); // remove starting part with filename
            }
            while (!lang.empty() && lang[0] == '.') {
                lang = lang.substr(1); // remove starting dot
            }
            if (!lang.empty())
                resource->addAttribute(ResourceAttribute::LANGUAGE, lang); // assume file name is related to some language
            resource->addParameter("type", type);
            obj->addResource(resource);
            result = true;
        }
    }
    return result;
}

std::unique_ptr<IOHandler> SubtitleHandler::serveContent(const std::shared_ptr<CdsObject>& obj, const std::shared_ptr<CdsResource>& resource)
{
    fs::path path = resource->getAttribute(ResourceAttribute::RESOURCE_FILE);
    if (path.empty()) {
        path = setup->getContentPath(obj, SETTING_SUBTITLE)[0];
    }
    log_debug("Subtitle: Opening name: {}", path.c_str());
    struct stat statbuf;
    int ret = stat(path.c_str(), &statbuf);
    if (ret != 0) {
        log_warning("File does not exist: {} ({})", path.c_str(), std::strerror(errno));
        return nullptr;
    }
    return std::make_unique<FileIOHandler>(path);
}

ResourceHandler::ResourceHandler(const std::shared_ptr<Context>& context)
    : MetacontentHandler(context, ConfigVal::IMPORT_RESOURCES_RESOURCE_FILE_LIST, ConfigVal::IMPORT_RESOURCES_RESOURCE_DIR_LIST)
{
}

bool ResourceHandler::fillMetadata(
    const std::shared_ptr<CdsObject>& obj,
    std::vector<int>& newIds)
{
    auto pathList = setup->getContentPath(obj, SETTING_RESOURCE);

    bool result = false;
    if (pathList.empty() || pathList[0].empty())
        obj->removeResource(ContentHandler::RESOURCE);

    for (auto&& path : pathList) {
        if (!path.empty() && toLower(path.string()) == toLower(obj->getLocation().string())) {
            log_debug("Running resource handler check on {} -> {}", obj->getLocation().string(), path.string());
            auto [mval, err] = f2i->convert(path.string());
            if (!err.empty()) {
                log_warning("{}: {}", path.string(), err);
            }
            auto resource = obj->getResource(ResourceAttribute::RESOURCE_FILE, mval);
            if (resource)
                continue;

            resource = std::make_shared<CdsResource>(ContentHandler::RESOURCE, ResourcePurpose::Thumbnail);
            resource->addAttribute(ResourceAttribute::PROTOCOLINFO, renderProtocolInfo(""));
            resource->addAttribute(ResourceAttribute::RESOURCE_FILE, mval);
            obj->addResource(resource);
            result = true;
        }
    }
    return result;
}

std::unique_ptr<IOHandler> ResourceHandler::serveContent(const std::shared_ptr<CdsObject>& obj, const std::shared_ptr<CdsResource>& resource)
{
    fs::path path = resource->getAttribute(ResourceAttribute::RESOURCE_FILE);
    if (path.empty()) {
        path = setup->getContentPath(obj, SETTING_RESOURCE)[0];
    }
    log_debug("Resource: Opening name: {}", path.string());
    struct stat statbuf;
    int ret = stat(path.c_str(), &statbuf);
    if (ret != 0) {
        log_warning("File does not exist: {} ({})", path.string(), std::strerror(errno));
        return nullptr;
    }
    return std::make_unique<FileIOHandler>(path);
}
