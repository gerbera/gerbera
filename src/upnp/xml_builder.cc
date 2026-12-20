/*MT*

    MediaTomb - http://www.mediatomb.cc/

    upnp/xml_builder.cc - this file is part of MediaTomb.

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

/// @file upnp/xml_builder.cc
#define GRB_LOG_FAC GrbLogFacility::xml

#include "xml_builder.h" // API

#include "cds/cds_container.h"
#include "cds/cds_item.h"
#include "config/config.h"
#include "config/config_definition.h"
#include "config/config_val.h"
#include "config/result/transcoding.h"
#include "context.h"
#include "database/database.h"
#include "exceptions.h"
#include "request_handler/device_description_handler.h"
#include "request_handler/request_handler.h"
#include "upnp/clients.h"
#include "util/url_utils.h"

#ifdef HAVE_JS
#include "content/writable_playlist_catalog.h"
#endif

#include <algorithm>
#include <array>
#include <sstream>

#define URL_FILE_EXTENSION "ext"

#define UPNP_DLNA_PROFILE "DLNA.ORG_PN"
#define UPNP_DLNA_CONVERSION_INDICATOR "DLNA.ORG_CI"
#define UPNP_DLNA_OP "DLNA.ORG_OP"
#define UPNP_DLNA_FLAGS "DLNA.ORG_FLAGS"

// DLNA.ORG_CI flags
//
// 0 - media is not transcoded
// 1 - media is transcoded
#define UPNP_DLNA_NO_CONVERSION "0"
#define UPNP_DLNA_CONVERSION "1"

// DLNA.ORG_OP flags
//
// Two booleans (binary digits) which determine what transport operations the renderer is allowed to
// perform (in the form of HTTP request headers): the first digit allows the renderer to send
// TimeSeekRange.DLNA.ORG (seek by time) headers; the second allows it to send RANGE (seek by byte)
// headers.
//
// 0x00 - no seeking (or even pausing) allowed
// 0x01 - seek by byte (exclusive)
// 0x10 - seek by time (exclusive)
// 0x11 - seek by both
#define UPNP_DLNA_OP_SEEK_DISABLED "00"
#define UPNP_DLNA_OP_SEEK_RANGE "01"
#define UPNP_DLNA_OP_SEEK_TIME "10"
#define UPNP_DLNA_OP_SEEK_BOTH "11"

// DLNA.ORG_FLAGS flags
//
// 0x00100000 - dlna V1.5
// 0x00200000 - connection stalling
// 0x00400000 - background transfer mode
// 0x00800000 - interactive transfer mode
// 0x01000000 - streaming transfer mode
#define UPNP_DLNA_ORG_FLAGS_AV "01700000000000000000000000000000"
#define UPNP_DLNA_ORG_FLAGS_IMAGE "00800000000000000000000000000000"
#define UPNP_DLNA_ORG_FLAGS_SUB "00d00000000000000000000000000000"

// DLNA.ORG_PN flags
#define UPNP_DLNA_PROFILE_JPEG_SM "JPEG_SM"
#define UPNP_DLNA_PROFILE_JPEG_MED "JPEG_MED"
#define UPNP_DLNA_PROFILE_JPEG_LRG "JPEG_LRG"
#define UPNP_DLNA_PROFILE_JPEG_TN "JPEG_TN"
#define UPNP_DLNA_PROFILE_JPEG_SM_ICO "JPEG_TN" // "JPEG_SM_ICO"
#define UPNP_DLNA_PROFILE_JPEG_LRG_ICO "JPEG_TN" //"JPEG_LRG_ICO"

#define UPNP_DLNA_PROFILE_PNG_SM "PNG_SM"
#define UPNP_DLNA_PROFILE_PNG_MED "PNG_MED"
#define UPNP_DLNA_PROFILE_PNG_LRG "PNG_LRG"
#define UPNP_DLNA_PROFILE_PNG_TN "PNG_TN"
#define UPNP_DLNA_PROFILE_PNG_SM_ICO "PNG_TN" // "PNG_SM_ICO"
#define UPNP_DLNA_PROFILE_PNG_LRG_ICO "JPEG_TN" // "PNG_LRG_ICO"

UpnpXMLBuilder::UpnpXMLBuilder(
    const std::shared_ptr<Context>& context,
    std::string virtualUrl)
    : config(context->getConfig())
    , database(context->getDatabase())
    , definition(context->getDefinition())
#ifdef HAVE_JS
    , writablePlaylists(context->getWritablePlaylists())
#endif
    , virtualURL(std::move(virtualUrl))
{
    for (auto&& entry : this->config->getArrayOption(ConfigVal::IMPORT_RESOURCES_ORDER)) {
        orderedHandler.push_back(EnumMapper::remapContentHandler(entry));
    }

    entrySeparator = config->getOption(ConfigVal::IMPORT_LIBOPTS_ENTRY_SEP);
    multiValue = config->getBoolOption(ConfigVal::UPNP_MULTI_VALUES_ENABLED);
    ctMappings = config->getDictionaryOption(ConfigVal::IMPORT_MAPPINGS_MIMETYPE_TO_CONTENTTYPE_LIST);
    profMappings = config->getVectorOption(ConfigVal::IMPORT_MAPPINGS_CONTENTTYPE_TO_DLNAPROFILE_LIST);
    transferMappings = config->getDictionaryOption(ConfigVal::IMPORT_MAPPINGS_CONTENTTYPE_TO_DLNATRANSFER_LIST);
    objectNamespaces = {
        { ConfigVal::UPNP_TITLE_NAMESPACES, config->getDictionaryOption(ConfigVal::UPNP_TITLE_NAMESPACES) },
        { ConfigVal::UPNP_ALBUM_NAMESPACES, config->getDictionaryOption(ConfigVal::UPNP_ALBUM_NAMESPACES) },
        { ConfigVal::UPNP_ARTIST_NAMESPACES, config->getDictionaryOption(ConfigVal::UPNP_ARTIST_NAMESPACES) },
        { ConfigVal::UPNP_GENRE_NAMESPACES, config->getDictionaryOption(ConfigVal::UPNP_GENRE_NAMESPACES) },
        { ConfigVal::UPNP_PLAYLIST_NAMESPACES, config->getDictionaryOption(ConfigVal::UPNP_PLAYLIST_NAMESPACES) },
    };
    resourcePropertyDefaults = config->getDictionaryOption(ConfigVal::UPNP_RESOURCE_PROPERTY_DEFAULTS);
    objectPropertyDefaults = config->getDictionaryOption(ConfigVal::UPNP_OBJECT_PROPERTY_DEFAULTS);
    containerPropertyDefaults = config->getDictionaryOption(ConfigVal::UPNP_CONTAINER_PROPERTY_DEFAULTS);
}

std::unique_ptr<pugi::xml_document> UpnpXMLBuilder::createResponse(const std::string& actionName, const std::string& serviceType) const
{
    auto response = std::make_unique<pugi::xml_document>();
    auto root = response->append_child(fmt::format("u:{}Response", actionName).c_str());
    root.append_attribute("xmlns:u") = serviceType.c_str();

    return response;
}

std::string UpnpXMLBuilder::encodeEscapes(std::string s)
{
    replaceAllString(s, "&", "&amp;");
    replaceAllString(s, "'", "&apos;");
    replaceAllString(s, "<", "&lt;");
    replaceAllString(s, ">", "&gt;");
    replaceAllString(s, "\"", "&quote;");
    return s;
}

std::string UpnpXMLBuilder::formatXmlString(
    const UpnpXMLBuilder::XmlStringFormat& xmlFormat,
    const std::string& input)
{
    std::string s = input;
    // Do nothing if disabled
    if (xmlFormat.strictXml)
        s = UpnpXMLBuilder::encodeEscapes(s);
    if (xmlFormat.asciiXml)
        s = transliterate(s);
    // Do nothing if disabled
    if (xmlFormat.stringLimit != std::string::npos)
        s = limitString(xmlFormat.stringLimit, s);
    return s;
}

std::vector<std::string> UpnpXMLBuilder::addPropertyList(
    const UpnpXMLBuilder::XmlStringFormat& xmlFormat,
    pugi::xml_node& result,
    const std::vector<std::string>& filter,
    const std::vector<std::pair<std::string, std::string>>& meta,
    const std::map<std::string, std::string>& auxData,
    ConfigVal itemProps,
    ConfigVal nsProp) const
{
    const auto& namespaceMap = objectNamespaces.at(nsProp);
    for (auto&& [xmlns, uri] : namespaceMap) {
        result.append_attribute(fmt::format("xmlns:{}", xmlns).c_str()) = uri.c_str();
    }
    auto propertyMap = config->getDictionaryOption(itemProps);
    std::vector<std::string> propNames;
    for (auto&& [tag, field] : propertyMap) {
        auto metaField = MetaEnumMapper::remapMetaDataField(field);
        const bool hasMetaField = metaField != MetadataFields::M_MAX;
        const auto metaName = hasMetaField ? MetaEnumMapper::getMetaFieldName(metaField) : std::string();
        bool wasMeta = false;
        for (auto&& [mkey, mvalue] : meta) {
            if ((hasMetaField && mkey == metaName) || mkey == field) {
                propNames.push_back(addField(result, filter, tag, formatXmlString(xmlFormat, mvalue)));
                wasMeta = true;
            }
        }
        if (!wasMeta) {
            auto avalue = getValueOrDefault(auxData, field);
            if (!avalue.empty()) {
                propNames.push_back(addField(result, filter, tag, formatXmlString(xmlFormat, avalue)));
            }
        }
    }
    return propNames;
}

std::string UpnpXMLBuilder::renderDidl(const std::vector<std::shared_ptr<CdsObject>>& objects,
    const std::vector<std::string>& filter, int stringLimit, const std::shared_ptr<Quirks>& quirks, bool pvSubtitles) const
{
    pugi::xml_document didl;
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
    if (pvSubtitles && (!quirks || quirks->hasFlag(Quirk::PvSubtitles)))
        root.append_attribute("xmlns:pv") = "http://www.pv.com/pvns/";

    const int limit = quirks && quirks->getStringLimit() >= 0 ? quirks->getStringLimit() : stringLimit;
    for (const auto& object : objects)
        renderObject(object, filter, limit, root, quirks);
    return printXml(didl, "", quirks && quirks->hasFlag(Quirk::StrictXML) ? pugi::format_no_escapes : 0);
}

std::string UpnpXMLBuilder::printXml(const pugi::xml_node& entry, const char* indent, int flags)
{
    std::ostringstream buf;
    entry.print(buf, indent, flags);
    return buf.str();
}

std::string UpnpXMLBuilder::addField(
    pugi::xml_node& entry,
    const std::vector<std::string>& filter,
    const std::string& key,
    const std::string& val) const
{
    auto i = key.find('@');
    auto j = key.find('[', i + 1);
    auto filterActive = !(filter.size() == 1 && filter[0] == "*");
    if (i != std::string::npos && j != std::string::npos && key[key.length() - 1] == ']') {
        // e.g. used for MetadataFields::M_ALBUMARTIST
        // name@attr[val] => <name attr="val">
        std::string attrName = key.substr(i + 1, j - i - 1);
        std::string attrValue = key.substr(j + 1, key.length() - j - 2);
        std::string name = key.substr(0, i);
        auto upnpElement = fmt::format("{}@{}", name, attrName);
        if (filterActive && std::find(filter.begin(), filter.end(), upnpElement) == filter.end())
            return "";
        auto node = entry.append_child(name.c_str());
        node.append_attribute(attrName.c_str()) = attrValue.c_str();
        node.append_child(pugi::node_pcdata).set_value(val.c_str());
        return upnpElement;
    } else if (i != std::string::npos) {
        // name@attr val => <name attr="val">
        std::string name = key.substr(0, i);
        std::string attrName = key.substr(i + 1);
        auto upnpElement = fmt::format("{}@{}", name, attrName);
        if (filterActive && std::find(filter.begin(), filter.end(), upnpElement) == filter.end())
            return "";
        auto child = entry.child(name.c_str());
        if (child) {
            child.append_attribute(attrName.c_str()) = val.c_str();
        } else {
            entry.append_child(name.c_str()).append_attribute(attrName.c_str()) = val.c_str();
        }
        return upnpElement;
    } else {
        if (filterActive && std::find(filter.begin(), filter.end(), key) == filter.end())
            return "";
        entry.append_child(key.c_str()).append_child(pugi::node_pcdata).set_value(val.c_str());
        return key;
    }
}

bool UpnpXMLBuilder::checkFilterNamespace(const std::string& f, ConfigVal nsProp) const
{
    /*
     * request Filter =
     *    Sony-Bluray:
     *    @id,upnp:class,res,res@protocolInfo,res@av:authenticationUri,res@size,dc:title,upnp:albumArtURI,res@dlna:ifoFileURI,res@protection,res@bitrate,res@duration,res@sampleFrequency,res@bitsPerSample,res@nrAudioChannels,res@resolution,res@colorDepth,dc:date,av:dateTime,upnp:artist,upnp:album,upnp:genre,dc:contributer,upnp:storageFree,upnp:storageUsed,upnp:originalTrackNumber,dc:publisher,dc:language,dc:region,dc:description,upnp:toc,@childCount,upnp:albumArtURI@dlna:profileID,res@dlna:cleartextSize,@restricted,@dlna:dlnaManaged
     *
     *    KODI:
     *    dc:date,dc:description,upnp:longDescription,upnp:genre,res,res@duration,res@size,upnp:albumArtURI,upnp:rating,upnp:lastPlaybackPosition,upnp:lastPlaybackTime,upnp:playbackCount,upnp:originalTrackNumber,upnp:episodeNumber,upnp:programTitle,upnp:seriesTitle,upnp:album,upnp:artist,upnp:author,upnp:director,dc:publisher,searchable,childCount,dc:title,dc:creator,upnp:actor,res@resolution,upnp:episodeCount,upnp:episodeSeason,xbmc:lastPlayerState,xbmc:dateadded,xbmc:rating,xbmc:votes,xbmc:artwork,xbmc:uniqueidentifier,xbmc:country,xbmc:userrating
     */
    auto parts = splitString(f, ':');
    auto namespaceMap = objectNamespaces.at(nsProp);
    if (parts.size() > 1) {
        const auto& nsp = parts.at(0);
        if (nsp != "dc" && nsp != "upnp" && namespaceMap.find(nsp) == namespaceMap.end())
            return false;
    }
    return true;
}

void UpnpXMLBuilder::addDefaultProperty(
    pugi::xml_node& result,
    const std::vector<std::string>& propNames,
    const std::vector<std::string>& filter,
    const std::map<std::string, std::string>& defaults)
{
    for (auto&& tag : filter) {
        if (std::find(propNames.begin(), propNames.end(), tag) == propNames.end()) {
            std::string attributeTag = fmt::format("@{}", tag);
            if (defaults.find(tag) != defaults.end()) {
                result.append_child(tag.c_str()).append_child(pugi::node_pcdata).set_value(defaults.at(tag).c_str());
            } else if (defaults.find(attributeTag) != defaults.end()) {
                result.append_attribute(tag.c_str()) = defaults.at(attributeTag).c_str();
            }
        }
    }
}

void UpnpXMLBuilder::renderObject(
    const std::shared_ptr<CdsObject>& obj,
    const std::vector<std::string>& filter,
    std::size_t stringLimit,
    pugi::xml_node& parent,
    const std::shared_ptr<Quirks>& quirks) const
{
    ConfigVal itemProps = ConfigVal::UPNP_TITLE_PROPERTIES;
    ConfigVal nsProp = ConfigVal::UPNP_TITLE_NAMESPACES;
    std::string upnpClass = obj->getClass();
    if (upnpClass.empty())
        upnpClass = UPNP_CLASS_ITEM;
    if (startswith(upnpClass, UPNP_CLASS_MUSIC_ALBUM)) {
        itemProps = ConfigVal::UPNP_ALBUM_PROPERTIES;
        nsProp = ConfigVal::UPNP_ALBUM_NAMESPACES;
    } else if (startswith(upnpClass, UPNP_CLASS_MUSIC_ARTIST)) {
        itemProps = ConfigVal::UPNP_ARTIST_PROPERTIES;
        nsProp = ConfigVal::UPNP_ARTIST_NAMESPACES;
    } else if (startswith(upnpClass, UPNP_CLASS_MUSIC_GENRE)) {
        itemProps = ConfigVal::UPNP_GENRE_PROPERTIES;
        nsProp = ConfigVal::UPNP_GENRE_NAMESPACES;
    } else if (startswith(upnpClass, UPNP_CLASS_PLAYLIST_CONTAINER)) {
        itemProps = ConfigVal::UPNP_PLAYLIST_PROPERTIES;
        nsProp = ConfigVal::UPNP_PLAYLIST_NAMESPACES;
    }

    std::vector<std::string> cntFilter;
    std::vector<std::string> objFilter;
    std::vector<std::string> resFilter;
    bool allObjProps = false;
    bool allCntProps = false;
    bool allResProps = false;
    for (auto&& f : filter) {
        if (f == "*") {
            allObjProps = true;
            allResProps = true;
            allCntProps = true;
        } else if (f == "res") {
            // we always send resources
        } else if (f == "res#") {
            allResProps = true;
        } else if (f == "container#") {
            allCntProps = true;
        } else if (startswith(f, "res@")) {
            std::string resFlt = f.substr(4); // 4 == sizeof(res@)
            if (checkFilterNamespace(resFlt, nsProp))
                resFilter.push_back(resFlt);
        } else if (startswith(f, "container@")) {
            std::string contFlt = f.substr(10); // 10 == sizeof(container@)
            if (checkFilterNamespace(contFlt, nsProp))
                cntFilter.push_back(contFlt);
        } else if (startswith(f, "@")) {
            std::string objFlt = f.substr(1);
            if (checkFilterNamespace(objFlt, nsProp))
                cntFilter.push_back(objFlt);
        } else {
            if (checkFilterNamespace(f, nsProp))
                objFilter.push_back(f);
        }
    }
    if (allObjProps || objFilter.empty()) {
        objFilter = { "*" };
    } else if (std::find(objFilter.begin(), objFilter.end(), MetaEnumMapper::getMetaFieldName(MetadataFields::M_DATE)) == objFilter.end()) {
        // date is required
        objFilter.push_back(MetaEnumMapper::getMetaFieldName(MetadataFields::M_DATE));
    }
    if (allCntProps || cntFilter.empty()) {
        cntFilter = { "*" };
    }
    if (allResProps || resFilter.empty()) {
        resFilter = { "*" };
    } else {
        resFilter.emplace_back("protocolInfo");
    }
    log_debug("Object Filters {}", fmt::join(objFilter, ", "));
    log_debug("Container Filters {}", fmt::join(cntFilter, ", "));
    log_debug("Resource Filters {}", fmt::join(resFilter, ", "));
    auto result = parent.append_child("");

    result.append_attribute("id") = obj->getID();
    result.append_attribute("parentID") = obj->getParentID();
    result.append_attribute("restricted") = obj->isRestricted() ? "1" : "0";

    UpnpXMLBuilder::XmlStringFormat xmlFormat = {
        quirks && quirks->hasFlag(Quirk::StrictXML),
        quirks && quirks->hasFlag(Quirk::AsciiXML),
        stringLimit,
    };
    const std::string title = obj->getTitle();

    result.append_child(DC_TITLE).append_child(pugi::node_pcdata).set_value(formatXmlString(xmlFormat, title).c_str());
    result.append_child(UPNP_SEARCH_CLASS).append_child(pugi::node_pcdata).set_value(upnpClass.c_str());

#ifdef HAVE_JS
    if (writablePlaylists->isEnabled()) {
        if (obj->isContainer()) {
            const auto permission = writablePlaylists->creationPermission(obj);
            const bool root = permission != PlaylistDirectoryPermission::None;
            const auto source = root ? obj : writablePlaylists->source(obj);
            if (source && (!quirks || quirks->isVisible(source->getLocation()))) {
                result.attribute("restricted") = "0";
                if (root && (allObjProps || std::any_of(filter.begin(), filter.end(), [](const auto& property) {
                        return property == "upnp:createClass" || startswith(property, "upnp:createClass@");
                    }))) {
                    auto addCreateClass = [&](const auto& cls) {
                        auto createClass = result.append_child("upnp:createClass");
                        createClass.append_attribute("includeDerived") = "0";
                        createClass.text().set(cls);
                    };
                    addCreateClass(UPNP_CLASS_PLAYLIST_CONTAINER);
                    if (permission == PlaylistDirectoryPermission::FoldersAndPlaylists)
                        addCreateClass(UPNP_CLASS_CONTAINER_FOLDER);
                }
            }
        } else if (obj->getEntryType() == CdsEntryType::VirtualItem && obj->getRefID() > CDS_ID_ROOT) {
            result.append_attribute("refID") = obj->getRefID();
            if (const auto container = writablePlaylists->occurrenceParent(obj)) {
                const auto source = writablePlaylists->source(container);
                if (source && (!quirks || (quirks->isVisible(source->getLocation()) && quirks->isVisible(obj->getLocation()))))
                    result.attribute("restricted") = "0";
            }
        }
    }
#endif

    // Copy only when play stats are added
    const auto* auxData = &obj->getAuxData();
    std::map<std::string, std::string> playAux;
    auto mvMeta = multiValue;
    auto simpleDate = false;

    std::vector<std::string> propNames;
    if (obj->isItem()) {
        auto item = std::static_pointer_cast<CdsItem>(obj);

        // client specific properties
        if (quirks) {
            quirks->restoreSamsungBookMarkedPosition(item, result, config->getLongOption(ConfigVal::CLIENTS_BOOKMARK_OFFSET));
            mvMeta = quirks->getMultiValue();
            simpleDate = quirks->hasFlag(Quirk::SimpleDate);
        }

        auto metaGroups = obj->getMetaGroups();

        // add metadata
        for (auto&& [key, group] : metaGroups) {
            if (mvMeta) {
                for (auto&& val : group) {
                    // Trim metadata value as needed
                    auto str = formatXmlString(xmlFormat, val);
                    if (key == MetaEnumMapper::getMetaFieldName(MetadataFields::M_DESCRIPTION)) {
                        result.append_child(key.c_str()).append_child(pugi::node_pcdata).set_value(str.c_str());
                        propNames.push_back(key);
                    } else if (startswith(upnpClass, UPNP_CLASS_MUSIC_TRACK) && key == MetaEnumMapper::getMetaFieldName(MetadataFields::M_TRACKNUMBER)) {
                        result.append_child(key.c_str()).append_child(pugi::node_pcdata).set_value(str.c_str());
                        propNames.push_back(key);
                    } else if (simpleDate && key == MetaEnumMapper::getMetaFieldName(MetadataFields::M_DATE)) {
                        propNames.push_back(addField(result, objFilter, key, makeSimpleDate(str)));
                    } else if (key != MetaEnumMapper::getMetaFieldName(MetadataFields::M_TITLE)) {
                        propNames.push_back(addField(result, objFilter, key, str));
                    }
                }
            } else {
                // Trim metadata value as needed
                auto str = formatXmlString(xmlFormat, fmt::format("{}", fmt::join(group, entrySeparator)));
                if (key == MetaEnumMapper::getMetaFieldName(MetadataFields::M_DESCRIPTION)) {
                    result.append_child(key.c_str()).append_child(pugi::node_pcdata).set_value(str.c_str());
                    propNames.push_back(key);
                } else if (startswith(upnpClass, UPNP_CLASS_MUSIC_TRACK) && key == MetaEnumMapper::getMetaFieldName(MetadataFields::M_TRACKNUMBER)) {
                    result.append_child(key.c_str()).append_child(pugi::node_pcdata).set_value(str.c_str());
                    propNames.push_back(key);
                } else if (simpleDate && key == MetaEnumMapper::getMetaFieldName(MetadataFields::M_DATE)) {
                    propNames.push_back(addField(result, objFilter, key, makeSimpleDate(str)));
                } else if (key != MetaEnumMapper::getMetaFieldName(MetadataFields::M_TITLE)) {
                    propNames.push_back(addField(result, objFilter, key, str));
                }
            }
        }
        auto meta = obj->getMetaData();

        // add thumbnail
        auto artAdded = renderItemImageURL(item);
        if (artAdded) {
            meta.emplace_back(MetaEnumMapper::getMetaFieldName(MetadataFields::M_ALBUMARTURI), artAdded.value());
        }

        // add playback statistics
        auto playStatus = item->getPlayStatus();
        if (playStatus) {
            playAux = *auxData;
            playAux[UPNP_SEARCH_PLAY_COUNT] = fmt::format("{}", playStatus->getPlayCount());
            playAux[UPNP_SEARCH_LAST_PLAYED] = grbLocaltime("{:%Y-%m-%dT%H:%M:%S}", playStatus->getLastPlayed());
            playAux["upnp:lastPlaybackPosition"] = fmt::format("{}", millisecondsToHMSF(playStatus->getLastPlayedPosition().count()));
            propNames.push_back(addField(result, objFilter, UPNP_SEARCH_PLAY_COUNT, playAux[UPNP_SEARCH_PLAY_COUNT]));
            propNames.push_back(addField(result, objFilter, UPNP_SEARCH_LAST_PLAYED, playAux[UPNP_SEARCH_LAST_PLAYED]));
            propNames.push_back(addField(result, objFilter, "upnp:lastPlaybackPosition", playAux["upnp:lastPlaybackPosition"]));
            auxData = &playAux;
        }

        auto propNamesMeta = addPropertyList(xmlFormat, result, objFilter, meta, *auxData, itemProps, nsProp);
        propNames.insert(propNames.end(), propNamesMeta.begin(), propNamesMeta.end());
        addResources(item, result, resFilter, quirks);

        result.set_name("item");
    } else if (obj->isContainer()) {
        auto cont = std::static_pointer_cast<CdsContainer>(obj);

        result.set_name("container");
        int childCount = cont->getChildCount();
        if (childCount >= 0)
            result.append_attribute("childCount") = childCount;

        // add metadata
        log_debug("container is class: {}", upnpClass.c_str());
        auto&& meta = obj->getMetaData();
        propNames = addPropertyList(xmlFormat, result, cntFilter, meta, *auxData, itemProps, nsProp);
        if (startswith(upnpClass, UPNP_CLASS_MUSIC_ALBUM) || startswith(upnpClass, UPNP_CLASS_MUSIC_ARTIST) || startswith(upnpClass, UPNP_CLASS_CONTAINER) || startswith(upnpClass, UPNP_CLASS_PLAYLIST_CONTAINER)) {
            auto url = renderContainerImageURL(cont);
            if (url) {
                result.append_child(MetaEnumMapper::getMetaFieldName(MetadataFields::M_ALBUMARTURI).data()).append_child(pugi::node_pcdata).set_value(url.value().c_str());
            }
        }
        addResources(cont, result, resFilter, quirks);
    }

    // make sure a date is set
    auto dateNode = result.child(DC_DATE);
    if (!dateNode) {
        auto fDate = grbLocaltime(obj->getMTime());
        if (simpleDate)
            fDate = makeSimpleDate(fDate);
        result.append_child(DC_DATE).append_child(pugi::node_pcdata).set_value(fDate.c_str());
        propNames.emplace_back(DC_DATE);
    }
    for (auto&& fixTag : { "id", "parentID", "restricted", DC_TITLE, UPNP_SEARCH_CLASS })
        propNames.emplace_back(fixTag);

    if (quirks && quirks->getFullFilter()) {
        if (obj->isItem() && !(objFilter.size() == 1 && objFilter[0] == "*")) {
            addDefaultProperty(result, propNames, objFilter, objectPropertyDefaults);
        } else if (obj->isContainer() && !(cntFilter.size() == 1 && cntFilter[0] == "*")) {
            addDefaultProperty(result, propNames, cntFilter, containerPropertyDefaults);
        }
    }
    log_debug("Rendered DIDL: {}", printXml(result, "  "));
}

std::unique_ptr<pugi::xml_document> UpnpXMLBuilder::createEventPropertySet() const
{
    auto doc = std::make_unique<pugi::xml_document>();

    auto propset = doc->append_child("e:propertyset");
    propset.append_attribute("xmlns:e") = "urn:schemas-upnp-org:event-1-0";

    propset.append_child("e:property");

    return doc;
}

/// @brief gerbera uses these resource attributes for internal mechanisms
static bool isPrivateAttribute(ResourceAttribute attribute)
{
    switch (attribute) {
    case ResourceAttribute::RESOURCE_FILE:
    case ResourceAttribute::FANART_OBJ_ID:
    case ResourceAttribute::FANART_RES_ID:
    case ResourceAttribute::TYPE:
    case ResourceAttribute::FORMAT:
    case ResourceAttribute::ORIENTATION:
    case ResourceAttribute::PIXELFORMAT:
    case ResourceAttribute::COLORTRANSFER:
        return true;
    default:
        return false;
    }
}

/// @brief attributes requiring sec namespace
static bool isSecAttribute(ResourceAttribute attribute)
{
    switch (attribute) {
    case ResourceAttribute::AUDIOCODEC:
    case ResourceAttribute::VIDEOCODEC:
        return true;
    default:
        return false;
    }
}

void UpnpXMLBuilder::renderResource(
    const CdsObject& object,
    const CdsResource& resource,
    pugi::xml_node& parent,
    const std::vector<std::string>& filter,
    const std::shared_ptr<Quirks>& quirks,
    const std::map<std::string, std::string>& clientSpecificAttrs,
    const std::string& clientGroup,
    const std::map<std::string, std::string>& mimeMappings) const
{
    auto res = parent.append_child("res");

    res.append_attribute("id") = fmt::format("{}.{}", object.getID(), resource.getResId()).c_str();

    auto url = renderResourceURL(object, resource, mimeMappings, clientGroup);

    res.append_child(pugi::node_pcdata).set_value(url.c_str());

    auto filterActive = !(filter.size() == 1 && filter[0] == "*");
    std::vector<std::string> propNames = { "id" };
    for (auto&& [attr, val] : resource.getAttributes()) {
        if (isPrivateAttribute(attr)) {
            continue;
        }
        if (quirks && quirks->hasFlag(Quirk::NoSecNamespace) && isSecAttribute(attr)) {
            continue;
        }
        if (filterActive && std::find(filter.begin(), filter.end(), EnumMapper::getAttributeName(attr)) == filter.end()) {
            continue;
        }
        res.append_attribute(EnumMapper::getAttributeName(attr).c_str()) = val.c_str();
        propNames.push_back(EnumMapper::getAttributeName(attr));
    }

    for (auto&& [k, v] : clientSpecificAttrs) {
        if (filterActive && std::find(filter.begin(), filter.end(), k) == filter.end()) {
            continue;
        }
        res.append_attribute(k.c_str()) = v.c_str();
        propNames.push_back(k);
    }
    if (filterActive && quirks && quirks->getFullFilter()) {
        addDefaultProperty(res, propNames, filter, resourcePropertyDefaults);
    }
}

class UrlBuilder {
private:
    std::string handler;

public:
    UrlBuilder(std::string hdlr)
        : handler(std::move(hdlr))
    {
    }
    std::string buildUrl(const std::string& root, int id, int resId = -1) const
    {
        return root + URLUtils::joinUrl({ handler, URL_OBJECT_ID, fmt::to_string(id), URL_RESOURCE_ID, resId >= 0 ? fmt::to_string(resId) : URL_VALUE_TRANSCODE_NO_RES_ID });
    }
};

static auto mediaContentBuilder = UrlBuilder(CONTENT_MEDIA_HANDLER);
static auto onlineContentBuilder = UrlBuilder(CONTENT_ONLINE_HANDLER);

std::string UpnpXMLBuilder::renderResourceURL(
    const CdsObject& item,
    const CdsResource& res,
    const std::map<std::string, std::string>& mimeMappings,
    const std::string& clientGroup) const
{
    std::string url;
    auto purpose = res.getPurpose();

    if (item.isContainer()) {
        auto resFile = res.getAttribute(ResourceAttribute::RESOURCE_FILE);
        if (!resFile.empty()) {
            url = mediaContentBuilder.buildUrl(virtualURL, item.getID(), res.getResId());
        }

        auto resObjID = res.getAttribute(ResourceAttribute::FANART_OBJ_ID);
        if (!resObjID.empty()) {
            auto objID = stoiString(resObjID);
            auto resID = stoiString(res.getAttribute(ResourceAttribute::FANART_RES_ID));
            try {
                auto resObj = (objID > CDS_ID_ROOT && objID != item.getID()) ? database->loadObject(objID) : nullptr;
                while (resObj && resObj->isContainer()) {
                    auto resRes = resObj->getResource(resID);
                    auto subObjID = stoiString(resRes->getAttribute(ResourceAttribute::FANART_OBJ_ID));
                    if (subObjID > CDS_ID_ROOT && subObjID != resObj->getID() && resRes->getAttribute(ResourceAttribute::RESOURCE_FILE).empty()) {
                        resObj = database->loadObject(subObjID);
                        log_debug("FANART_OBJ_ID {} -> {}", objID, subObjID);
                        objID = subObjID;
                        resID = stoiString(resRes->getAttribute(ResourceAttribute::FANART_RES_ID));
                    } else {
                        resObj = nullptr;
                    }
                }
            } catch (const std::runtime_error& ex) {
                log_error(" {}", EX(ex));
            }
            if (objID <= CDS_ID_ROOT)
                objID = item.getID();
            url = mediaContentBuilder.buildUrl(virtualURL, objID, resID);
        }
    } else if (item.isExternalItem()) {
        auto hasProxyUrl = item.hasFlag(ObjectFlag::ProxyUrl);
        if (purpose == ResourcePurpose::Content) {
            // Remote URL is just passed straight out
            // FIXME: OBJECT_FLAG_PROXY_URL and location should be on the resource not the item!
            if (!hasProxyUrl) {
                return item.getLocation();
            }

            // Proxied remote URL
            url = onlineContentBuilder.buildUrl(virtualURL, item.getID(), res.getResId());
        } else if (purpose == ResourcePurpose::Transcode) {
            // Transcoded resources dont set a resId, uses pr_name from params instead.
            url = onlineContentBuilder.buildUrl(virtualURL, item.getID());
        } else if (purpose == ResourcePurpose::Thumbnail && res.getHandlerType() == ContentHandler::EXTURL && !hasProxyUrl) {
            url = res.getAttribute(ResourceAttribute::RESOURCE_FILE);
            if (url.empty())
                throw_std_runtime_error("Missing attribute thumbnail URL");
            if (!startswith(url, "http")) {
                url = "";
            } else {
                return url;
            }
        }
    }

    const auto* media = dynamic_cast<const CdsItem*>(&item);
    // Standard Resource
    if (url.empty()) {
        if (purpose == ResourcePurpose::Transcode) {
            // Transcoded resources dont set a resId, uses pr_name from params instead.
            url = mediaContentBuilder.buildUrl(virtualURL, item.getID());
        } else {
            auto id = item.getID();
            // Artwork belongs to the original container. TagLib needs its
            // actual MIME type to read an embedded cover.
            if (purpose == ResourcePurpose::Thumbnail && item.getRefID() > CDS_ID_ROOT && media && media->getMimeType() == MIME_TYPE_SOUNDTRACK)
                id = item.getRefID();
            url = mediaContentBuilder.buildUrl(virtualURL, id, res.getResId());
        }
    }

    // Keep the playlist position as the primary playback identity. The optional source
    // hint serves only unchanged local bytes if that position disappears during a refresh.
    if (item.getEntryType() == CdsEntryType::VirtualItem && item.getRefID() > CDS_ID_ROOT
        && item.getRefID() != item.getID() && item.getLocation().is_absolute()
        && purpose == ResourcePurpose::Content && res.getHandlerType() == ContentHandler::DEFAULT
        && res.getResId() >= 0 && res.getAttribute(ResourceAttribute::OFFSET).empty()
        && res.getAttribute(ResourceAttribute::RESOURCE_FILE).empty()
        && res.getParameters().empty() && res.getOptions().empty()) {
        try {
            const auto source = std::dynamic_pointer_cast<CdsItem>(database->loadObject(item.getRefID(), clientGroup.empty() ? DEFAULT_CLIENT_GROUP : clientGroup));
            const auto original = source ? source->getResource(res.getResId()) : nullptr;
            if (source && media && source->getEntryType() == CdsEntryType::File && !source->isVirtual()
                && source->getLocation() == item.getLocation() && source->getMimeType() == media->getMimeType()
                && original && original->getHandlerType() == res.getHandlerType() && original->getPurpose() == purpose
                && getMimeType(*original, mimeMappings) == getMimeType(res, mimeMappings)
                && original->getParameters() == res.getParameters() && original->getOptions() == res.getOptions()) {
                auto sourceAttributes = original->getAttributes();
                auto advertisedAttributes = res.getAttributes();
                // DIDL adds client-specific DLNA information without changing the file bytes.
                sourceAttributes.erase(ResourceAttribute::PROTOCOLINFO);
                advertisedAttributes.erase(ResourceAttribute::PROTOCOLINFO);
                if (sourceAttributes == advertisedAttributes)
                    url.append(URLUtils::joinUrl({ URL_PARAM_SOURCE_OBJECT_ID, fmt::to_string(source->getID()) }));
            }
        } catch (const ObjectNotFoundException&) {
            // A removed physical file has no fallback; keep the original URL semantics.
        }
    }

    // Add Params
    auto&& resParams = res.getParameters();
    if (!resParams.empty()) {
        url.append(URL_PARAM_SEPARATOR);
        url.append(URLUtils::dictEncodeSimple(resParams));
    }

    // Inject client group for content
    if (!clientGroup.empty() && (purpose == ResourcePurpose::Content || purpose == ResourcePurpose::Transcode)) {
        url.append(URLUtils::joinUrl({ CLIENT_GROUP_TAG, clientGroup }));
    }

    // Add the filename.ext part
    // We don't use this for anything, but it makes various clients happy
    auto lang = res.getAttribute(ResourceAttribute::LANGUAGE);
    auto ext = renderExtension("", res.getAttribute(ResourceAttribute::RESOURCE_FILE), lang); // try extension from resource file
    if (ext.empty()) {
        auto mimeType = getMimeType(res, mimeMappings);
        auto contentType = getValueOrDefault(ctMappings, mimeType);
        if (contentType.empty() && purpose == ResourcePurpose::Transcode && mimeType == "audio/wav")
            contentType = "wav";
        // SRT content gets a .srt URL, not .sub
        if (contentType.empty() && purpose == ResourcePurpose::Subtitle)
            contentType = getValueOrDefault(ctMappings, MIME_TYPE_SRT_SUBTITLE, mimeType == MIME_TYPE_SRT_SUBTITLE ? "srt" : "sub");
        ext = renderExtension(contentType, purpose == ResourcePurpose::Transcode ? "" : item.getLocation(), lang);
    }
    url.append(ext);

    return url;
}

/// @brief build path for first resource from item
/// depending on the item type it returns the url to the media
std::string UpnpXMLBuilder::getFirstResourcePath(
    const std::shared_ptr<CdsItem>& item) const
{
    auto res = item->getResource(ResourcePurpose::Content);
    if (res && item->getMimeType() == MIME_TYPE_SOUNDTRACK) {
        std::deque<std::shared_ptr<CdsResource>> streams;
        insertTempTranscodingResource(item, nullptr, streams, false);
        if (streams.empty())
            return {};
        res = streams.front();
    }
    if (res)
        return renderResourceURL(*item, *res, {});
    return {};
}

std::optional<std::string> UpnpXMLBuilder::renderContainerImageURL(
    const std::shared_ptr<CdsContainer>& cont) const
{
    auto orderedResources = getOrderedResources(*cont);
    auto resFound = std::find_if(orderedResources.begin(), orderedResources.end(), [](auto&& res) { return res->getPurpose() == ResourcePurpose::Thumbnail; });
    if (resFound != orderedResources.end()) {
        return renderResourceURL(*cont, **resFound, {});
    }
    return {};
}

std::optional<std::string> UpnpXMLBuilder::renderContainerZipURL(
    const std::shared_ptr<CdsContainer>& cont) const
{
    auto url = mediaContentBuilder.buildUrl(virtualURL, cont->getID());
    url.append(URLUtils::joinUrl({ URL_PARAM_ZIP_REQUEST, fmt::format("{}.zip", cont->getTitle()) }));
    return url;
}

std::optional<std::string> UpnpXMLBuilder::renderItemImageURL(
    const std::shared_ptr<CdsItem>& item) const
{
    auto orderedResources = getOrderedResources(*item);
    auto resFound = std::find_if(orderedResources.begin(), orderedResources.end(), [](auto&& res) { return res->getPurpose() == ResourcePurpose::Thumbnail; });
    if (resFound != orderedResources.end()) {
        return renderResourceURL(*item, **resFound, {});
    }
    return {};
}

std::optional<std::string> UpnpXMLBuilder::renderSubtitleURL(const std::shared_ptr<CdsItem>& item, const std::map<std::string, std::string>& mimeMappings) const
{
    auto resFound = item->getResource(ResourcePurpose::Subtitle);
    if (resFound) {
        return renderResourceURL(*item, *resFound, mimeMappings);
    }
    return {};
}

std::string UpnpXMLBuilder::renderExtension(
    const std::string& contentType,
    const fs::path& location,
    const std::string& language) const
{
    auto urlExt = URLUtils::joinUrl({ URL_FILE_EXTENSION, "file" });

    if (!contentType.empty() && (contentType != CONTENT_TYPE_PLAYLIST)) {
        if (!language.empty())
            return fmt::format("{}.{}.{}", urlExt, URLUtils::urlEscape(language), contentType);
        return fmt::format("{}.{}", urlExt, contentType);
    }

    if (!location.empty() && location.has_extension()) {
        std::string extension = URLUtils::urlEscape(location.filename().extension().string());
        if (!language.empty())
            return fmt::format("{}.{}{}", urlExt, URLUtils::urlEscape(language), extension);
        return fmt::format("{}{}", urlExt, extension);
    }

    return {};
}

std::string UpnpXMLBuilder::getDLNAContentHeader(
    const std::string& contentType,
    const std::shared_ptr<CdsResource>& res,
    const std::shared_ptr<Quirks>& quirks) const
{
    std::string contentParameter = dlnaProfileString(*res, contentType, quirks);
    // seeking and conversion as in buildProtocolInfo
    auto seek = UPNP_DLNA_OP_SEEK_RANGE;
    auto conversion = UPNP_DLNA_NO_CONVERSION;
    if (res->getPurpose() == ResourcePurpose::Transcode) {
        if (res->getHandlerType() != ContentHandler::INT_TRANSCODE && res->getAttribute(ResourceAttribute::SIZE).empty())
            seek = UPNP_DLNA_OP_SEEK_DISABLED;
        if (!quirks || !quirks->hasFlag(Quirk::ForceNoConversion))
            conversion = UPNP_DLNA_CONVERSION;
    }
    return fmt::format("{}{}={};{}={};{}={}", contentParameter, //
        UPNP_DLNA_OP, seek, //
        UPNP_DLNA_CONVERSION_INDICATOR, conversion, //
        UPNP_DLNA_FLAGS, UPNP_DLNA_ORG_FLAGS_AV);
}

std::string UpnpXMLBuilder::getDLNATransferHeader(const std::string& mimeType) const
{
    return getValueOrDefault(transferMappings, mimeType);
}

static const std::map<std::string_view, std::map<std::string_view, std::string_view>> profileList {
    { CONTENT_TYPE_JPG, {
                            { RESOURCE_IMAGE_STEP_ICO, UPNP_DLNA_PROFILE_JPEG_SM_ICO },
                            { RESOURCE_IMAGE_STEP_LICO, UPNP_DLNA_PROFILE_JPEG_LRG_ICO },
                            { RESOURCE_IMAGE_STEP_TN, UPNP_DLNA_PROFILE_JPEG_TN },
                            { RESOURCE_IMAGE_STEP_SD, UPNP_DLNA_PROFILE_JPEG_SM },
                            { RESOURCE_IMAGE_STEP_HD, UPNP_DLNA_PROFILE_JPEG_MED },
                            { RESOURCE_IMAGE_STEP_UHD, UPNP_DLNA_PROFILE_JPEG_LRG },
                            { RESOURCE_IMAGE_STEP_XHD, UPNP_DLNA_PROFILE_JPEG_LRG },
                            { RESOURCE_IMAGE_STEP_DEF, UPNP_DLNA_PROFILE_JPEG_SM },
                        } },
    { CONTENT_TYPE_PNG, {
                            { RESOURCE_IMAGE_STEP_ICO, UPNP_DLNA_PROFILE_PNG_SM_ICO },
                            { RESOURCE_IMAGE_STEP_LICO, UPNP_DLNA_PROFILE_PNG_LRG_ICO },
                            { RESOURCE_IMAGE_STEP_TN, UPNP_DLNA_PROFILE_PNG_TN },
                            { RESOURCE_IMAGE_STEP_SD, UPNP_DLNA_PROFILE_PNG_SM },
                            { RESOURCE_IMAGE_STEP_HD, UPNP_DLNA_PROFILE_PNG_MED },
                            { RESOURCE_IMAGE_STEP_UHD, UPNP_DLNA_PROFILE_PNG_LRG },
                            { RESOURCE_IMAGE_STEP_XHD, UPNP_DLNA_PROFILE_PNG_LRG },
                            { RESOURCE_IMAGE_STEP_DEF, UPNP_DLNA_PROFILE_PNG_SM },
                        } },
};

std::string UpnpXMLBuilder::dlnaProfileString(
    const CdsResource& res,
    const std::string& contentType,
    const std::shared_ptr<Quirks>& quirks,
    bool formatted) const
{
    std::string dlnaProfile = res.getOption("dlnaProfile");
    if (profileList.find(contentType) != profileList.end()) {
        auto profiles = profileList.at(contentType);
        std::string resValue = res.getAttributeValue(ResourceAttribute::RESOLUTION);
        if (res.getPurpose() == ResourcePurpose::Content) {
            dlnaProfile = profiles.at(RESOURCE_IMAGE_STEP_DEF);
            if (!resValue.empty() && profiles.find(resValue) != profiles.end())
                dlnaProfile = profiles.at(resValue);
        } else {
            dlnaProfile = profiles.at(RESOURCE_IMAGE_STEP_TN);
        }
    }
    if (dlnaProfile.empty()) {
        /* handle audio/video content */
        dlnaProfile = findDlnaProfile(res, contentType, quirks);
    }

    if (formatted && !dlnaProfile.empty())
        return fmt::format("{}={};", UPNP_DLNA_PROFILE, dlnaProfile);
    return dlnaProfile;
}

std::string UpnpXMLBuilder::findDlnaProfile(
    const CdsResource& res,
    const std::string& contentType,
    const std::shared_ptr<Quirks>& quirks) const
{
    std::string dlnaProfile;
    static auto fromKey = definition->removeAttribute(ConfigVal::A_IMPORT_MAPPINGS_MIMETYPE_FROM);
    static auto toKey = definition->removeAttribute(ConfigVal::A_IMPORT_MAPPINGS_MIMETYPE_TO);
    auto legacyKey = fmt::format("{}-{}-{}", contentType, res.getAttribute(ResourceAttribute::VIDEOCODEC), res.getAttribute(ResourceAttribute::AUDIOCODEC));
    std::size_t matchLength = 0;
    auto clientMappings = quirks ? quirks->getDlnaMappings() : std::vector<std::vector<std::pair<std::string, std::string>>>();
    for (auto&& mappings : { profMappings, clientMappings }) {
        for (auto&& map : mappings) {
            std::string profCand;
            bool match = true;
            for (auto&& [key, val] : map) {
                if (key == fromKey && (val.empty() || (val != contentType && val != legacyKey))) {
                    match = false;
                }
                if (key == toKey && !val.empty()) {
                    profCand = val;
                }
                for (auto&& attr : ResourceAttributeIterator()) {
                    auto attrName = EnumMapper::getAttributeDisplay(attr);
                    if (key == attrName && val != res.getAttributeValue(attr) && val != res.getAttribute(attr)) {
                        match = false;
                    }
                }
            }
            if (match && matchLength < map.size() && !profCand.empty()) {
                matchLength = map.size();
                dlnaProfile = profCand;
            }
        }
    }
    return dlnaProfile;
}

std::deque<std::shared_ptr<CdsResource>> UpnpXMLBuilder::getOrderedResources(const CdsObject& object) const
{
    // Order resources according to index defined by orderedHandler
    std::deque<std::shared_ptr<CdsResource>> orderedResources;
    auto&& resources = object.getResources();
    for (ContentHandler oh : orderedHandler) {
        std::copy_if(resources.begin(), resources.end(), std::back_inserter(orderedResources), [oh](auto&& res) { return oh == res->getHandlerType(); });
    }

    // Append resources not listed in orderedHandler
    for (auto&& res : resources) {
        auto ch = res->getHandlerType();
        if (std::find(orderedHandler.begin(), orderedHandler.end(), ch) == orderedHandler.end()) {
            orderedResources.push_back(res);
        }
    }
    return orderedResources;
}

std::pair<bool, int> UpnpXMLBuilder::insertTempTranscodingResource(
    const std::shared_ptr<CdsItem>& item,
    const std::shared_ptr<Quirks>& quirks,
    std::deque<std::shared_ptr<CdsResource>>& orderedResources,
    bool skipURL) const
{
    bool hideOriginalResource = false;
    int originalResource = -1;

    // once proxying is a feature that can be turned off or on in
    // config manager we should use that setting
    //
    // TODO: allow transcoding for URLs
    // now get the profile
    auto tlist = config->getTranscodingProfileListOption(ConfigVal::TRANSCODING_PROFILE_LIST);
    auto filterList = tlist->getFilterList();
    if (!filterList.empty()) {
        auto mainResource = item->getResource(ResourcePurpose::Content);
        auto itemMime = item->getMimeType();
        std::string ct = getValueOrDefault(ctMappings, itemMime);
        auto sourceProfile = dlnaProfileString(*mainResource, ct, quirks, false);
        for (auto&& filter : filterList) {
            if (!filter)
                throw_std_runtime_error("Invalid profile encountered");
            // check for mimetype and filter if no match
            auto fMime = filter->getMimeType();
            if (!fMime.empty()) {
                std::vector<std::string> parts = splitString(fMime, '/');
                if (parts.size() == 2 && parts[1] == "*") {
                    if (!startswith(itemMime, parts[0] + "/")) {
                        continue;
                    }
                    // check for mime types to skip
                    auto noTranscodingFor = filter->getNoTranscodingMimeTypes();
                    if (std::find(noTranscodingFor.begin(), noTranscodingFor.end(), itemMime) != noTranscodingFor.end()) {
                        continue;
                    }
                } else if (fMime != itemMime) {
                    continue;
                }
            }

            // check for client profile prop and filter if no match
            if (!filter->getSourceProfile().empty() && filter->getSourceProfile() != sourceProfile) {
                continue;
            }

            // check for no client flags and filter if no match
            if (quirks && filter->getClientFlags() == QUIRK_FLAG_NONE && filter->matchesWithOut() && !quirks->hasFlag(~QUIRK_FLAG_NONE, true)) {
                continue;
            }

            // check for client flags and filter if no match
            if (quirks && filter->getClientFlags() != QUIRK_FLAG_NONE && !quirks->hasFlag(filter->getClientFlags(), filter->matchesWithOut())) {
                continue;
            }

            auto tp = filter->getTranscodingProfile();
            // check for transcoding profile
            if (!tp)
                continue;

            // check for transcoding profile
            if (!tp->isEnabled())
                continue;

            // check for no client flags and filter if no match
            if (quirks && tp->getClientFlags() == QUIRK_FLAG_NONE && tp->matchesWithOut() && !quirks->hasFlag(~QUIRK_FLAG_NONE, true)) {
                continue;
            }

            // check for client profile prop and filter if no match
            if (quirks && tp->getClientFlags() != QUIRK_FLAG_NONE && !quirks->hasFlag(tp->getClientFlags(), tp->matchesWithOut())) {
                continue;
            }

            if (ct == CONTENT_TYPE_OGG) {
                if ((item->hasFlag(ObjectFlag::OggTheora) && !tp->isTheora()) || (!item->hasFlag(ObjectFlag::OggTheora) && tp->isTheora())) {
                    continue;
                }
            } else if (ct == CONTENT_TYPE_AVI) {
                // check user fourcc settings
                AviFourccListmode fccMode = tp->getAVIFourCCListMode();

                const auto& fccList = tp->getAVIFourCCList();
                // mode is either process or ignore, so we will have to take a
                // look at the settings
                if (fccMode != AviFourccListmode::None) {
                    std::string currentFcc = mainResource->getOption(RESOURCE_OPTION_FOURCC);
                    // we can not do much if the item has no fourcc info,
                    // so we will transcode it anyway
                    if (currentFcc.empty()) {
                        // the process mode specifies that we will transcode
                        // ONLY if the fourcc matches the list; since an invalid
                        // fourcc can not match anything we will skip the item
                        if (fccMode == AviFourccListmode::Process)
                            continue;
                    } else {
                        // we have the current and hopefully valid fcc string
                        // let's have a look if it matches the list
                        bool fccMatch = std::find(fccList.begin(), fccList.end(), currentFcc) != fccList.end();
                        if (!fccMatch && (fccMode == AviFourccListmode::Process))
                            continue;

                        if (fccMatch && (fccMode == AviFourccListmode::Ignore))
                            continue;
                    }
                }
            }

#ifdef HAVE_FFMPEG
            // Prepared soundtracks uses its own byte positions, independent of the movie.
            const bool seekableInternal = (tp->getType() == TranscodingType::Internal && !tp->encoder.isAudioOnly())
                || tp->isSeekableSoundtrack(itemMime);
            auto tRes = std::make_shared<CdsResource>(seekableInternal ? ContentHandler::INT_TRANSCODE : ContentHandler::TRANSCODE, ResourcePurpose::Transcode);
#else
            auto tRes = std::make_shared<CdsResource>(ContentHandler::TRANSCODE, ResourcePurpose::Transcode);
#endif
            tRes->setResId(std::numeric_limits<int>::max());
            tRes->addParameter(URL_PARAM_TRANSCODE_PROFILE_NAME, tp->getName());
            // after transcoding resource was added we can not rely on
            // index 0, so we will make sure the ogg option is there
            tRes->addOption(CONTENT_TYPE_OGG, mainResource->getOption(CONTENT_TYPE_OGG));
            tRes->addParameter(URL_PARAM_TRANSCODE, URL_VALUE_TRANSCODE);

            std::string targetMimeType = tp->getTargetMimeType();

            if (itemMime == MIME_TYPE_SOUNDTRACK
                && (tp->getType() != TranscodingType::Internal || !tp->encoder.isAudioOnly() || !startswith(targetMimeType, "audio/")))
                continue;

            if (tp->isThumbnail()) {
                tRes->setPurpose(ResourcePurpose::Thumbnail);
            } else {
                // duration should be the same for transcoded media, so we can
                // take the value from the original resource
                std::string duration = mainResource->getAttribute(ResourceAttribute::DURATION);
                if (!duration.empty())
                    tRes->addAttribute(ResourceAttribute::DURATION, duration);
                // a profile with a constant bit rate is served like a file of this length
                auto seekSize = tp->getSeekSize(duration);
                if (seekSize > 0)
                    tRes->addAttribute(ResourceAttribute::SIZE, seekSize);

                int freq = tp->getSampleFreq();
                if (freq == SOURCE) {

                    std::string frequency = mainResource->getAttribute(ResourceAttribute::SAMPLEFREQUENCY);
                    if (!frequency.empty()) {
                        tRes->addAttribute(ResourceAttribute::SAMPLEFREQUENCY, frequency);
                        targetMimeType.append(fmt::format(";rate={}", frequency));
                    }
                } else if (freq != OFF) {
                    tRes->addAttribute(ResourceAttribute::SAMPLEFREQUENCY, freq);
                    targetMimeType.append(fmt::format(";rate={}", freq));
                }

                int chan = tp->getNumChannels();
                if (chan == SOURCE) {
                    std::string nchannels = mainResource->getAttribute(ResourceAttribute::NRAUDIOCHANNELS);
                    if (!nchannels.empty()) {
                        tRes->addAttribute(ResourceAttribute::NRAUDIOCHANNELS, nchannels);
                        targetMimeType.append(fmt::format(";channels={}", nchannels));
                    }
                } else if (chan != OFF) {
                    tRes->addAttribute(ResourceAttribute::NRAUDIOCHANNELS, chan);
                    targetMimeType.append(fmt::format(";channels={}", chan));
                }
            }

            tRes->addAttribute(ResourceAttribute::PROTOCOLINFO, renderProtocolInfo(targetMimeType));

            tRes->mergeAttributes(tp->getAttributeOverrides());

            if (!tp->getDlnaProfile().empty())
                tRes->addOption("dlnaProfile", tp->getDlnaProfile());

            if (tp->hideOriginalResource())
                hideOriginalResource = true;

            if (tp->getFirstResource()) {
                orderedResources.push_front(std::move(tRes));
                originalResource = 0;
            } else
                orderedResources.push_back(std::move(tRes));
        }
    }

    return { hideOriginalResource, originalResource };
}

void UpnpXMLBuilder::addResources(
    const std::shared_ptr<CdsItem>& item,
    pugi::xml_node& parent,
    const std::vector<std::string>& filter,
    const std::shared_ptr<Quirks>& quirks) const
{
    bool isExternalURL = (item->isExternalItem() && !item->hasFlag(ObjectFlag::ProxyUrl));

    auto orderedResources = getOrderedResources(*item);
    // A virtual soundtrack inherits the video resources. Never advertise
    // the movie or subtitles, even if the audio profile has been disabled.
    if (item->getMimeType() == MIME_TYPE_SOUNDTRACK) {
        orderedResources.erase(std::remove_if(orderedResources.begin(), orderedResources.end(), [](const auto& resource) {
            return resource->getPurpose() != ResourcePurpose::Thumbnail;
        }),
            orderedResources.end());
    }

    // This loop we are looking for resources that contain information to populate item level info
    // Thumbnails are used to populate items AlbumArtUri
    // Subtitles are used to build CaptionInfoEx tags
    // Real resources are rendered lower down
    std::vector<std::map<std::string, std::string>> captionInfoEx;
    auto mimeMappings = quirks ? quirks->getMimeMappings() : std::map<std::string, std::string>();
    for (auto&& res : orderedResources) {
        auto purpose = res->getPurpose();
        if (purpose == ResourcePurpose::Content)
            continue;

        auto url = renderResourceURL(*item, *res, mimeMappings);
        // Set Album art if we have a thumbnail
        // Note we dont actually add these as res tags.
        if (purpose == ResourcePurpose::Thumbnail) {
            auto mimeType = getMimeType(*res, mimeMappings);
            if (mimeType.empty())
                continue;
            auto aa = parent.append_child(MetaEnumMapper::getMetaFieldName(MetadataFields::M_ALBUMARTURI).data());
            aa.append_child(pugi::node_pcdata).set_value(url.c_str());

            aa.append_attribute(UPNP_XML_DLNA_NAMESPACE_ATTR) = UPNP_XML_DLNA_METADATA_NAMESPACE;
            auto contentType = getValueOrDefault(ctMappings, mimeType);
            auto dlnaProfile = dlnaProfileString(*res, contentType, quirks, false);
            if (!dlnaProfile.empty())
                aa.append_attribute("dlna:profileID") = dlnaProfile.c_str();
            continue;
        }

        if (purpose == ResourcePurpose::Subtitle) {
            if (quirks && res->getHandlerType() != ContentHandler::SUBTITLE && !quirks->hasFlag(Quirk::ShowInternalSubtitles)) {
                continue;
            }
            auto captionInfo = std::map<std::string, std::string>();
            captionInfo[""] = url;
            if (!quirks || !quirks->hasFlag(Quirk::NoSecNamespace)) {
                captionInfo["sec:type"] = res->getAttribute(ResourceAttribute::TYPE).empty() ? res->getParameter("type") : res->getAttribute(ResourceAttribute::TYPE);
            }
            if (!res->getAttribute(ResourceAttribute::LANGUAGE).empty()) {
                captionInfo[EnumMapper::getAttributeName(ResourceAttribute::LANGUAGE)] = res->getAttribute(ResourceAttribute::LANGUAGE);
            }
            auto protocolInfo = res->getAttribute(ResourceAttribute::PROTOCOLINFO);
            for (auto&& [from, to] : mimeMappings) {
                replaceAllString(protocolInfo, from, to);
            }
            if (quirks && quirks->hasFlag(Quirk::CaptionProtocol))
                captionInfo[EnumMapper::getAttributeName(ResourceAttribute::PROTOCOLINFO)] = protocolInfo;

            captionInfoEx.push_back(std::move(captionInfo));
            continue;
        }
    }

    if (!captionInfoEx.empty() && (!quirks || !quirks->hasFlag(Quirk::NoSecNamespace))) {
        auto count = (quirks && quirks->getCaptionInfoCount() > -1) ? quirks->getCaptionInfoCount() : config->getIntOption(ConfigVal::UPNP_CAPTION_COUNT);
        bool doCount = (count > -1);
        for (auto&& captionInfo : captionInfoEx) {
            count--;
            if (count < 0 && doCount)
                break;

            auto vs = parent.append_child("sec:CaptionInfoEx");
            for (auto&& [key, val] : captionInfo) {
                if (key.empty()) {
                    vs.append_child(pugi::node_pcdata).set_value(val.c_str());
                } else {
                    vs.append_attribute(key.c_str()) = val.c_str();
                }
            }
        }
    }

    auto [hideOriginalResource, originalResource] = insertTempTranscodingResource(item, quirks, orderedResources, isExternalURL);

    auto clientGroup = quirks ? quirks->getGroup() : DEFAULT_CLIENT_GROUP;
    for (auto&& res : orderedResources) {
        auto purpose = res->getPurpose();
        if (quirks) {
            if (!quirks->supportsResource(purpose)) {
                continue;
            }
            if (purpose == ResourcePurpose::Subtitle && res->getHandlerType() != ContentHandler::SUBTITLE && !quirks->hasFlag(Quirk::ShowInternalSubtitles)) {
                continue;
            }
        }
        std::map<std::string, std::string> clientSpecficAttrs;
        if (res->getHandlerType() == ContentHandler::DEFAULT && !captionInfoEx.empty() && quirks && quirks->hasFlag(Quirk::PvSubtitles)) {
            auto captionInfo = captionInfoEx[0];
            clientSpecficAttrs["pv:subtitleFileType"] = toUpper(captionInfo["sec:type"]);
            clientSpecficAttrs["pv:subtitleFileUri"] = captionInfo[""];
        }

        auto protocolInfo = buildProtocolInfo(*res, mimeMappings, quirks);

        if (!protocolInfo.empty() && (!hideOriginalResource || purpose == ResourcePurpose::Transcode || originalResource != res->getResId()))
            renderResource(*item, *res, parent, filter, quirks, clientSpecficAttrs, clientGroup, mimeMappings);
    }
}

void UpnpXMLBuilder::addResources(
    const std::shared_ptr<CdsContainer>& cont,
    pugi::xml_node& parent,
    const std::vector<std::string>& filter,
    const std::shared_ptr<Quirks>& quirks) const
{
    auto orderedResources = getOrderedResources(*cont);
    auto mimeMappings = quirks ? quirks->getMimeMappings() : std::map<std::string, std::string>();
    auto clientGroup = quirks ? quirks->getGroup() : DEFAULT_CLIENT_GROUP;

    for (auto&& res : orderedResources) {
        auto purpose = res->getPurpose();
        if (quirks && !quirks->supportsResource(purpose)) {
            continue;
        }
        buildProtocolInfo(*res, mimeMappings, quirks);
        renderResource(*cont, *res, parent, filter, quirks, {}, clientGroup, mimeMappings);
    }
}

std::string UpnpXMLBuilder::getMimeType(const CdsResource& resource, const std::map<std::string, std::string>& mimeMappings) const
{
    std::string protocolInfo = resource.getAttribute(ResourceAttribute::PROTOCOLINFO);
    std::string mimeType = getMTFromProtocolInfo(protocolInfo);

    auto pos = mimeType.find(';');
    if (pos != std::string::npos) {
        mimeType.resize(pos);
    }
    for (auto&& [from, to] : mimeMappings) {
        replaceAllString(mimeType, from, to);
    }

    return mimeType;
}

std::string UpnpXMLBuilder::buildProtocolInfo(
    CdsResource& resource,
    const std::map<std::string, std::string>& mimeMappings,
    const std::shared_ptr<Quirks>& quirks) const
{
    auto mimeType = getMimeType(resource, mimeMappings);
    if (mimeType.empty())
        return "";
    auto contentType = getValueOrDefault(ctMappings, mimeType);
    auto extend = dlnaProfileString(resource, contentType, quirks);

    if (resource.getPurpose() == ResourcePurpose::Transcode) {
        if (resource.getHandlerType() == ContentHandler::INT_TRANSCODE) {
            extend.append(fmt::format("{}={};{}={}", UPNP_DLNA_OP, UPNP_DLNA_OP_SEEK_RANGE, UPNP_DLNA_CONVERSION_INDICATOR, quirks && quirks->hasFlag(Quirk::ForceNoConversion) ? UPNP_DLNA_NO_CONVERSION : UPNP_DLNA_CONVERSION));
        } else {
            // no seeking, 00, unless the profile has a constant bit rate and the resource
            // a length: then byte ranges, 01, which are mapped to a start time for the agent
            // and the media is converted, so set CI to 1
            auto seek = resource.getAttribute(ResourceAttribute::SIZE).empty() ? UPNP_DLNA_OP_SEEK_DISABLED : UPNP_DLNA_OP_SEEK_RANGE;
            extend.append(fmt::format("{}={};{}={}", UPNP_DLNA_OP, seek, UPNP_DLNA_CONVERSION_INDICATOR, quirks && quirks->hasFlag(Quirk::ForceNoConversion) ? UPNP_DLNA_NO_CONVERSION : UPNP_DLNA_CONVERSION));
        }
    } else {
        extend.append(fmt::format("{}={};{}={}", UPNP_DLNA_OP, UPNP_DLNA_OP_SEEK_RANGE, UPNP_DLNA_CONVERSION_INDICATOR, UPNP_DLNA_NO_CONVERSION));
    }

    std::string dlnaFlags;
    if (startswith(mimeType, "audio") || startswith(mimeType, "video"))
        dlnaFlags = UPNP_DLNA_ORG_FLAGS_AV;
    else if (startswith(mimeType, "image"))
        dlnaFlags = UPNP_DLNA_ORG_FLAGS_IMAGE;
    if (resource.getPurpose() == ResourcePurpose::Subtitle) {
        dlnaFlags = UPNP_DLNA_ORG_FLAGS_SUB;
    }
    if (!dlnaFlags.empty())
        extend.append(fmt::format(";{}={}", UPNP_DLNA_FLAGS, dlnaFlags));

    auto protocolInfo = resource.getAttribute(ResourceAttribute::PROTOCOLINFO);
    for (auto&& [from, to] : mimeMappings) {
        replaceAllString(protocolInfo, from, to);
    }

    protocolInfo = protocolInfo.substr(0, protocolInfo.rfind(':') + 1).append(extend);
    resource.addAttribute(ResourceAttribute::PROTOCOLINFO, protocolInfo);

    log_debug("protocolInfo: {}", protocolInfo.c_str());

    return protocolInfo;
}
