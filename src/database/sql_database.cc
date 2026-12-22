/*MT*

    MediaTomb - http://www.mediatomb.cc/

    sql_database.cc - this file is part of MediaTomb.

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

/// @file database/sql_database.cc
#define GRB_LOG_FAC GrbLogFacility::sqldatabase

#include "sql_database.h" // API

#include "cds/cds_container.h"
#include "cds/cds_item.h"
#include "config/config.h"
#include "config/config_setup.h"
#include "config/result/autoscan.h"
#include "config/result/box_layout.h"
#include "config/result/dynamic_content.h"
#include "content/autoscan_list.h"
#include "db_param.h"
#include "exceptions.h"
#include "metadata/metadata_enums.h"
#include "search_handler.h"
#include "sql_migration.h"
#include "sql_result.h"
#include "sql_table.h"
#include "upnp/clients.h"
#include "upnp/upnp_common.h"
#include "util/grb_net.h"
#include "util/mime.h"
#include "util/string_converter.h"
#include "util/tools.h"
#include "util/url_utils.h"

#include <algorithm>
#include <vector>

#define MAX_REMOVE_SIZE 1000
#define MAX_REMOVE_RECURSION 500

#define AUS_ALIAS "as"
#define CFG_ALIAS "co"
#define CLT_ALIAS "cl"
#define ITM_ALIAS "f"
#define MTA_ALIAS "m"
#define PLY_ALIAS "pl"
#define REF_ALIAS "rf"
#define RES_ALIAS "re"
#define SRC_ALIAS "c"

#define WILDCARD "%"

/// @brief search column ids
enum class SearchColumn {
    Id = 0,
    RefId,
    ParentId,
    ObjectType,
    UpnpClass,
    DcTitle,
    SortKey,
    MimeType,
    Flags,
    PartNumber,
    TrackNumber,
    Source,
    EntryType,
    Location,
    LastModified,
    LastUpdated,
};

/// @brief autoscan column ids
enum class ASColumn {
    Id = 0,
    ObjId,
    Persistent,
};

/// @brief Map browse column ids to column names
// map ensures entries are in correct order, each value of BrowseCol must be present
static std::map<BrowseColumn, SearchProperty> browseColMap {
    { BrowseColumn::Id, { ITM_ALIAS, "id" } },
    { BrowseColumn::RefId, { ITM_ALIAS, "ref_id" } },
    { BrowseColumn::ParentId, { ITM_ALIAS, "parent_id" } },
    { BrowseColumn::ObjectType, { ITM_ALIAS, "object_type" } },
    { BrowseColumn::UpnpClass, { ITM_ALIAS, "upnp_class" } },
    { BrowseColumn::DcTitle, { ITM_ALIAS, "dc_title", FieldType::String, 255 } },
    { BrowseColumn::SortKey, { ITM_ALIAS, "sort_key", FieldType::String, 255 } },
    { BrowseColumn::Location, { ITM_ALIAS, "location" } },
    { BrowseColumn::LocationHash, { ITM_ALIAS, "location_hash" } },
    { BrowseColumn::Auxdata, { ITM_ALIAS, "auxdata" } },
    { BrowseColumn::UpdateId, { ITM_ALIAS, "update_id" } },
    { BrowseColumn::MimeType, { ITM_ALIAS, "mime_type", FieldType::String, 40 } },
    { BrowseColumn::Flags, { ITM_ALIAS, "flags" } },
    { BrowseColumn::PartNumber, { ITM_ALIAS, "part_number", FieldType::Integer } },
    { BrowseColumn::TrackNumber, { ITM_ALIAS, "track_number", FieldType::Integer } },
    { BrowseColumn::Source, { ITM_ALIAS, "source", FieldType::Integer } },
    { BrowseColumn::EntryType, { ITM_ALIAS, "entry_type", FieldType::Integer } },
    { BrowseColumn::ServiceId, { ITM_ALIAS, "service_id" } },
    { BrowseColumn::LastModified, { ITM_ALIAS, "last_modified", FieldType::Date } },
    { BrowseColumn::LastUpdated, { ITM_ALIAS, "last_updated", FieldType::Date } },
    { BrowseColumn::RefUpnpClass, { REF_ALIAS, "upnp_class" } },
    { BrowseColumn::RefLocation, { REF_ALIAS, "location" } },
    { BrowseColumn::RefAuxdata, { REF_ALIAS, "auxdata" } },
    { BrowseColumn::RefMimeType, { REF_ALIAS, "mime_type" } },
    { BrowseColumn::RefServiceId, { REF_ALIAS, "service_id" } },
    { BrowseColumn::AsPersistent, { AUS_ALIAS, "persistent", FieldType::Bool } },
};

/// @brief Map search column ids to column names
// map ensures entries are in correct order, each value of SearchCol must be present
static std::map<SearchColumn, SearchProperty> searchColMap {
    { SearchColumn::Id, { SRC_ALIAS, "id" } },
    { SearchColumn::RefId, { SRC_ALIAS, "ref_id" } },
    { SearchColumn::ParentId, { SRC_ALIAS, "parent_id" } },
    { SearchColumn::ObjectType, { SRC_ALIAS, "object_type" } },
    { SearchColumn::UpnpClass, { SRC_ALIAS, "upnp_class" } },
    { SearchColumn::DcTitle, { SRC_ALIAS, "dc_title", FieldType::String, 255 } },
    { SearchColumn::SortKey, { SRC_ALIAS, "sort_key", FieldType::String, 255 } },
    { SearchColumn::MimeType, { SRC_ALIAS, "mime_type", FieldType::String, 40 } },
    { SearchColumn::Flags, { SRC_ALIAS, "flags", FieldType::Integer } },
    { SearchColumn::PartNumber, { SRC_ALIAS, "part_number", FieldType::Integer } },
    { SearchColumn::TrackNumber, { SRC_ALIAS, "track_number", FieldType::Integer } },
    { SearchColumn::Source, { SRC_ALIAS, "source", FieldType::Integer } },
    { SearchColumn::EntryType, { SRC_ALIAS, "entry_type", FieldType::Integer } },
    { SearchColumn::Location, { SRC_ALIAS, "location" } },
    { SearchColumn::LastModified, { SRC_ALIAS, "last_modified", FieldType::Date } },
    { SearchColumn::LastUpdated, { SRC_ALIAS, "last_updated", FieldType::Date } },
};

/// @brief Map meta column ids to column names
// map ensures entries are in correct order, each value of MetadataCol must be present
static const std::map<MetadataColumn, SearchProperty> metaColMap {
    { MetadataColumn::ItemId, { MTA_ALIAS, "item_id" } },
    { MetadataColumn::PropertyName, { MTA_ALIAS, "property_name" } },
    { MetadataColumn::PropertyValue, { MTA_ALIAS, "property_value", FieldType::String, 255 } },
    { MetadataColumn::Id, { MTA_ALIAS, "id" } },
};

/// @brief Map autoscan column ids to column names
// map ensures entries are in correct order, each value of AutoscanCol must be present
static const std::map<ASColumn, SearchProperty> asColMap {
    { ASColumn::Id, { AUS_ALIAS, "id" } },
    { ASColumn::ObjId, { AUS_ALIAS, "obj_id" } },
    { ASColumn::Persistent, { AUS_ALIAS, "persistent", FieldType::Integer } },
};

/// @brief Map resource column ids to column names
// map ensures entries are in correct order, each value of ResourceCol must be present
static const std::map<ResourceColumn, SearchProperty> resColMap {
    { ResourceColumn::ItemId, { RES_ALIAS, "item_id" } },
    { ResourceColumn::ResId, { RES_ALIAS, "res_id" } },
    { ResourceColumn::HandlerType, { RES_ALIAS, "handlerType" } },
    { ResourceColumn::Purpose, { RES_ALIAS, "purpose" } },
    { ResourceColumn::Options, { RES_ALIAS, "options" } },
    { ResourceColumn::Parameters, { RES_ALIAS, "parameters" } },
};

/// @brief Map resource search keys to column ids
// entries are handled sequentially,
// duplicate entries are added to statement in same order if key is present in SortCriteria
static const std::vector<std::pair<std::string, ResourceColumn>> resTagMap {
    { UPNP_SEARCH_ID, ResourceColumn::ItemId },
    { "res@id", ResourceColumn::ResId },
};

/// @brief Map autoscan column ids to column names
// map ensures entries are in correct order, each value of AutoscanColumn must be present
static const std::map<AutoscanColumn, SearchProperty> autoscanColMap {
    { AutoscanColumn::Id, { AUS_ALIAS, "id" } },
    { AutoscanColumn::ObjId, { AUS_ALIAS, "obj_id" } },
    { AutoscanColumn::ScanMode, { AUS_ALIAS, "scan_mode" } },
    { AutoscanColumn::ImportMode, { AUS_ALIAS, "import_mode" } },
    { AutoscanColumn::Recursive, { AUS_ALIAS, "recursive", FieldType::Bool } },
    { AutoscanColumn::MediaType, { AUS_ALIAS, "media_type" } },
    { AutoscanColumn::CtAudio, { AUS_ALIAS, "ct_audio" } },
    { AutoscanColumn::CtImage, { AUS_ALIAS, "ct_image" } },
    { AutoscanColumn::CtVideo, { AUS_ALIAS, "ct_video" } },
    { AutoscanColumn::Hidden, { AUS_ALIAS, "hidden", FieldType::Integer } },
    { AutoscanColumn::FollowSymlinks, { AUS_ALIAS, "follow_symlinks", FieldType::Integer } },
    { AutoscanColumn::Interval, { AUS_ALIAS, "interval", FieldType::Integer } },
    { AutoscanColumn::LastModified, { AUS_ALIAS, "last_modified", FieldType::Date } },
    { AutoscanColumn::Persistent, { AUS_ALIAS, "persistent", FieldType::Bool } },
    { AutoscanColumn::Location, { AUS_ALIAS, "location" } },
    { AutoscanColumn::RetryCount, { AUS_ALIAS, "retry_count", FieldType::Integer } },
    { AutoscanColumn::DirTypes, { AUS_ALIAS, "dir_types", FieldType::Bool } },
    { AutoscanColumn::ForceRescan, { AUS_ALIAS, "force_rescan", FieldType::Bool } },
    { AutoscanColumn::PathIds, { AUS_ALIAS, "path_ids", FieldType::String } },
    { AutoscanColumn::Touched, { AUS_ALIAS, "touched", FieldType::Bool } },
    { AutoscanColumn::ItemId, { ITM_ALIAS, "id" } },
    { AutoscanColumn::ObjLocation, { ITM_ALIAS, "location" } },
    { AutoscanColumn::EntryType, { ITM_ALIAS, "entry_type" } },
};

/// @brief Map browse sort keys to column ids
// entries are handled sequentially,
// duplicate entries are added to statement in same order if key is present in SortCriteria
static std::vector<std::pair<std::string, BrowseColumn>> browseSortMap;

/// @brief Map search sort keys to column ids
// entries are handled sequentially,
// duplicate entries are added to statement in same order if key is present in SortCriteria
static std::vector<std::pair<std::string, SearchColumn>> searchSortMap;

/// @brief Map meta search keys to column ids
// entries are handled sequentially,
// duplicate entries are added to statement in same order if key is present in SortCriteria
static const std::vector<std::pair<std::string, MetadataColumn>> metaTagMap {
    { UPNP_SEARCH_ID, MetadataColumn::ItemId },
    { META_NAME, MetadataColumn::PropertyName },
    { META_VALUE, MetadataColumn::PropertyValue },
};

/// @brief Map meta search keys to column ids
// entries are handled sequentially,
// duplicate entries are added to statement in same order if key is present in SortCriteria
static const std::vector<std::pair<std::string, ASColumn>> asTagMap {
    { "id", ASColumn::Id },
    { "obj_id", ASColumn::ObjId },
    { "persistent", ASColumn::Persistent },
};

/// @brief Autoscan search keys to column ids
// entries are handled sequentially,
// duplicate entries are added to statement in same order if key is present in SortCriteria
static const std::vector<std::pair<std::string, AutoscanColumn>> autoscanTagMap {
    { "id", AutoscanColumn::Id },
    { "obj_id", AutoscanColumn::ObjId },
    { "scan_mode", AutoscanColumn::ScanMode },
    { "import_mode", AutoscanColumn::ImportMode },
    { "recursive", AutoscanColumn::Recursive },
    { "hidden", AutoscanColumn::Hidden },
    { "follow_symlinks", AutoscanColumn::FollowSymlinks },
    { "interval", AutoscanColumn::Interval },
    { "last_modified", AutoscanColumn::LastModified },
    { "persistent", AutoscanColumn::Persistent },
    { "location", AutoscanColumn::Location },
    { "retry_count", AutoscanColumn::RetryCount },
    { "dir_types", AutoscanColumn::DirTypes },
    { "force_rescan", AutoscanColumn::ForceRescan },
    { "obj_location", AutoscanColumn::ObjLocation },
    { "entry_type", AutoscanColumn::EntryType },
};

/// @brief Map playstatus column ids to column names
// map ensures entries are in correct order, each value of PlaystatusCol must be present
static const std::map<PlaystatusColumn, SearchProperty> playstatusColMap {
    { PlaystatusColumn::Group, { PLY_ALIAS, "group" } },
    { PlaystatusColumn::ItemId, { PLY_ALIAS, "item_id" } },
    { PlaystatusColumn::PlayCount, { PLY_ALIAS, "playCount", FieldType::Integer } },
    { PlaystatusColumn::LastPlayed, { PLY_ALIAS, "lastPlayed", FieldType::Date } },
    { PlaystatusColumn::LastPlayedPosition, { PLY_ALIAS, "lastPlayedPosition", FieldType::Integer } },
    { PlaystatusColumn::BookMarkPosition, { PLY_ALIAS, "bookMarkPos", FieldType::Integer } },
};

/// @brief Playstatus search keys to column ids
// entries are handled sequentially,
// duplicate entries are added to statement in same order if key is present in SortCriteria
static const std::vector<std::pair<std::string, PlaystatusColumn>> playstatusTagMap {
    { UPNP_SEARCH_PLAY_GROUP, PlaystatusColumn::Group },
    { UPNP_SEARCH_ID, PlaystatusColumn::ItemId },
    { UPNP_SEARCH_PLAY_COUNT, PlaystatusColumn::PlayCount },
    { UPNP_SEARCH_LAST_PLAYED, PlaystatusColumn::LastPlayed },
    { "lastPlayedPosition", PlaystatusColumn::LastPlayedPosition },
    { "bookMarkPos", PlaystatusColumn::BookMarkPosition },
};

/// @brief Map config column ids to column names
static const std::map<ConfigColumn, SearchProperty> configColumnMap {
    { ConfigColumn::Item, { CFG_ALIAS, "item" } },
    { ConfigColumn::Key, { CFG_ALIAS, "key" } },
    { ConfigColumn::ItemValue, { CFG_ALIAS, "item_value" } },
    { ConfigColumn::Status, { CFG_ALIAS, "status" } },
    { ConfigColumn::OriginalKey, { CFG_ALIAS, "original_key" } },
};

/// @brief Config search keys to column ids
static const std::vector<std::pair<std::string, ConfigColumn>> configTagMap {
    { "item", ConfigColumn::Item },
    { "key", ConfigColumn::Key },
    { "item_value", ConfigColumn::ItemValue },
    { "status", ConfigColumn::Status },
    { "original_key", ConfigColumn::OriginalKey },
};

/// @brief Map client column ids to column names
static const std::map<ClientColumn, SearchProperty> clientColumnMap {
    { ClientColumn::Addr, { CLT_ALIAS, "addr" } },
    { ClientColumn::Port, { CLT_ALIAS, "port" } },
    { ClientColumn::AddrFamily, { CLT_ALIAS, "addrFamily" } },
    { ClientColumn::UserAgent, { CLT_ALIAS, "userAgent" } },
    { ClientColumn::Last, { CLT_ALIAS, "last" } },
    { ClientColumn::Age, { CLT_ALIAS, "age" } },
};

/// @brief Config search keys to column ids
static const std::vector<std::pair<std::string, ClientColumn>> clientTagMap {
    { "addr", ClientColumn::Addr },
    { "port", ClientColumn::Port },
    { "addrFamily", ClientColumn::AddrFamily },
    { "userAgent", ClientColumn::UserAgent },
    { "last", ClientColumn::Last },
    { "age", ClientColumn::Age },
};

// Format string for a recursive query of a parent container
static constexpr auto sql_search_container_query_raw = R"(
-- Find all children of parent_id
WITH RECURSIVE {0} AS (SELECT * FROM {2} WHERE {4} = {{}}
UNION
SELECT {3}.* FROM {2} JOIN {0} AS {1} ON {3}.{4} = {1}.{5}
),
-- Find all physical items and de-reference any virtual item (i.e. follow ref-id)
items AS (SELECT * from {0} AS {1} WHERE {6} IS NULL
UNION
SELECT {3}.* FROM {0} AS {1} JOIN {2} ON {1}.{6} = {3}.{5}
)
-- Select desired cols from items
SELECT {{}} FROM items AS {3})";

#define getCol(rw, idx) (rw)->col(to_underlying((idx)))
#define getColInt(rw, idx, def) (rw)->col_int(to_underlying((idx)), (def))
#define setCol(dict, key, val, map) (dict).emplace((key), quote((val), (map).at((key)).length))

static std::shared_ptr<EnumColumnMapper<SearchColumn>> searchColumnMapper;
static std::shared_ptr<EnumColumnMapper<MetadataColumn>> metaColumnMapper;
static std::shared_ptr<EnumColumnMapper<ASColumn>> asColumnMapper;
static std::shared_ptr<EnumColumnMapper<AutoscanColumn>> autoscanColumnMapper;
static std::shared_ptr<EnumColumnMapper<int>> resourceColumnMapper;
static std::shared_ptr<EnumColumnMapper<ResourceColumn>> resColumnMapper;
static std::shared_ptr<EnumColumnMapper<PlaystatusColumn>> playstatusColumnMapper;
static std::shared_ptr<EnumColumnMapper<ConfigColumn>> configColumnMapper;
static std::shared_ptr<EnumColumnMapper<ClientColumn>> clientColumnMapper;

SQLDatabase::SQLDatabase(
    const std::shared_ptr<Config>& config,
    std::shared_ptr<Mime> mime,
    std::shared_ptr<ConverterManager> converterManager)
    : Database(config)
    , mime(std::move(mime))
    , converterManager(std::move(converterManager))
    , stringLimit(this->config->getUIntOption(ConfigVal::SERVER_STORAGE_STRING_LIMIT))
    , dynamicContentList(this->config->getDynamicContentListOption(ConfigVal::SERVER_DYNAMIC_CONTENT_LIST))
    , dynamicContentEnabled(this->config->getBoolOption(ConfigVal::SERVER_DYNAMIC_CONTENT_LIST_ENABLED))
    , sortKeyEnabled(this->config->getBoolOption(ConfigVal::SERVER_STORAGE_SORT_KEY_ENABLED))
    , sortDefault(this->config->getOption(ConfigVal::SERVER_STORAGE_SORT_DEFAULT))
{
    for (auto&& [key, val] : browseColMap) {
        if (val.type == FieldType::String && val.length > stringLimit)
            val.length = stringLimit;
    }
    for (auto&& [key, val] : searchColMap) {
        if (val.type == FieldType::String && val.length > stringLimit)
            val.length = stringLimit;
    }
}

std::shared_ptr<EnumColumnMapper<MetadataColumn>> SQLDatabase::createMetadataMapper() const
{
    return std::make_shared<EnumColumnMapper<MetadataColumn>>(table_quote_begin, table_quote_end, MTA_ALIAS, METADATA_TABLE, metaTagMap, metaColMap);
}

void SQLDatabase::init()
{
    if (table_quote_begin == '\0' || table_quote_end == '\0')
        throw DatabaseException("quote vars need to be overridden", LINE_MESSAGE);

    browseSortMap = {
        { MetaEnumMapper::getMetaFieldName(MetadataFields::M_PARTNUMBER), BrowseColumn::PartNumber },
        { MetaEnumMapper::getMetaFieldName(MetadataFields::M_TRACKNUMBER), BrowseColumn::PartNumber },
        { MetaEnumMapper::getMetaFieldName(MetadataFields::M_TRACKNUMBER), BrowseColumn::TrackNumber },
        { MetaEnumMapper::getMetaFieldName(MetadataFields::M_TITLE), BrowseColumn::DcTitle },
        { "source", BrowseColumn::Source },
        { "entry_type", BrowseColumn::EntryType },
        { UPNP_SORT_KEY, BrowseColumn::SortKey },
        { UPNP_SEARCH_CLASS, BrowseColumn::UpnpClass },
        { UPNP_SEARCH_PATH, BrowseColumn::Location },
        { UPNP_SEARCH_REFID, BrowseColumn::RefId },
        { UPNP_SEARCH_PARENTID, BrowseColumn::ParentId },
        { UPNP_SEARCH_ID, BrowseColumn::Id },
        { UPNP_SEARCH_LAST_UPDATED, BrowseColumn::LastUpdated },
        { UPNP_SEARCH_LAST_MODIFIED, BrowseColumn::LastModified },
    };
    searchSortMap = {
        { MetaEnumMapper::getMetaFieldName(MetadataFields::M_TRACKNUMBER), SearchColumn::PartNumber },
        { MetaEnumMapper::getMetaFieldName(MetadataFields::M_TRACKNUMBER), SearchColumn::TrackNumber },
        { "source", SearchColumn::Source },
        { "entry_type", SearchColumn::EntryType },
        { UPNP_SORT_KEY, SearchColumn::SortKey },
        { UPNP_SEARCH_CLASS, SearchColumn::UpnpClass },
        { UPNP_SEARCH_PATH, SearchColumn::Location },
        { UPNP_SEARCH_REFID, SearchColumn::RefId },
        { UPNP_SEARCH_PARENTID, SearchColumn::ParentId },
        { UPNP_SEARCH_ID, SearchColumn::Id },
        { UPNP_SEARCH_LAST_UPDATED, SearchColumn::LastUpdated },
        { UPNP_SEARCH_LAST_MODIFIED, SearchColumn::LastModified },
    };
    /// @brief Map resource search keys to column ids
    // entries are handled sequentially,
    // duplicate entries are added to statement in same order if key is present in SortCriteria
    std::vector<std::pair<std::string, int>> resourceTagMap;
    resourceTagMap.reserve(resTagMap.size());
    for (auto&& [key, val] : resTagMap) {
        resourceTagMap.emplace_back(key, to_underlying(val));
    }

    /// @brief Map resource column ids to column names
    // map ensures entries are in correct order, each value of ResourceCol must be present
    std::map<int, SearchProperty> resourceColMap;
    for (auto&& [key, val] : resColMap) {
        resourceColMap[to_underlying(key)] = val;
    }

    for (auto&& resAttrId : ResourceAttributeIterator()) {
        auto attrName = EnumMapper::getAttributeName(resAttrId);
        resourceTagMap.emplace_back(fmt::format("res@{}", attrName), to_underlying(ResourceColumn::Attributes) + to_underlying(resAttrId));
        resourceColMap.emplace(to_underlying(ResourceColumn::Attributes) + to_underlying(resAttrId), SearchProperty { RES_ALIAS, attrName });
    }

    browseColumnMapper = std::make_shared<EnumColumnMapper<BrowseColumn>>(table_quote_begin, table_quote_end, ITM_ALIAS, CDS_OBJECT_TABLE, browseSortMap, browseColMap);
    auto searchTagMap = searchSortMap;
    if (config->getBoolOption(ConfigVal::UPNP_SEARCH_FILENAME)) {
        if (sortKeyEnabled)
            searchTagMap.emplace_back(MetaEnumMapper::getMetaFieldName(MetadataFields::M_TITLE), SearchColumn::SortKey);
        else
            searchTagMap.emplace_back(MetaEnumMapper::getMetaFieldName(MetadataFields::M_TITLE), SearchColumn::DcTitle);
    }
    searchColumnMapper = std::make_shared<EnumColumnMapper<SearchColumn>>(table_quote_begin, table_quote_end, SRC_ALIAS, CDS_OBJECT_TABLE, searchTagMap, searchColMap);
    metaColumnMapper = createMetadataMapper();
    resourceColumnMapper = std::make_shared<EnumColumnMapper<int>>(table_quote_begin, table_quote_end, RES_ALIAS, RESOURCE_TABLE, resourceTagMap, resourceColMap);
    resColumnMapper = std::make_shared<EnumColumnMapper<ResourceColumn>>(table_quote_begin, table_quote_end, RES_ALIAS, RESOURCE_TABLE, resTagMap, resColMap);
    playstatusColumnMapper = std::make_shared<EnumColumnMapper<PlaystatusColumn>>(table_quote_begin, table_quote_end, PLY_ALIAS, PLAYSTATUS_TABLE, playstatusTagMap, playstatusColMap);
    asColumnMapper = std::make_shared<EnumColumnMapper<ASColumn>>(table_quote_begin, table_quote_end, AUS_ALIAS, AUTOSCAN_TABLE, asTagMap, asColMap);
    autoscanColumnMapper = std::make_shared<EnumColumnMapper<AutoscanColumn>>(table_quote_begin, table_quote_end, AUS_ALIAS, AUTOSCAN_TABLE, autoscanTagMap, autoscanColMap);
    configColumnMapper = std::make_shared<EnumColumnMapper<ConfigColumn>>(table_quote_begin, table_quote_end, CFG_ALIAS, CONFIG_VALUE_TABLE, configTagMap, configColumnMap);
    clientColumnMapper = std::make_shared<EnumColumnMapper<ClientColumn>>(table_quote_begin, table_quote_end, CFG_ALIAS, CLIENTS_TABLE, clientTagMap, clientColumnMap);

    // Statement for UPnP browse
    {
        std::vector<std::string> buf;
        buf.reserve(browseColMap.size());
        for (auto&& [key, col] : browseColMap) {
            buf.push_back(fmt::format("{}.{}", identifier(col.alias), identifier(col.field)));
        }
        auto join1 = fmt::format("LEFT JOIN {0} {1} ON {2} = {1}.{3}",
            browseColumnMapper->getTableName(), identifier(REF_ALIAS),
            browseColumnMapper->mapQuoted(BrowseColumn::RefId),
            identifier(browseColMap.at(BrowseColumn::Id).field));
        auto join2 = fmt::format("LEFT JOIN {} ON {} = {}",
            asColumnMapper->tableQuoted(),
            asColumnMapper->mapQuoted(ASColumn::ObjId), browseColumnMapper->mapQuoted(BrowseColumn::Id));
        auto join3 = fmt::format("LEFT JOIN {} ON {} = {}",
            playstatusColumnMapper->tableQuoted(),
            playstatusColumnMapper->mapQuoted(PlaystatusColumn::ItemId), browseColumnMapper->mapQuoted(BrowseColumn::Id));
        this->sql_browse_columns = fmt::format("{}", fmt::join(buf, ", "));
        this->sql_browse_query = fmt::format("{} {} {} ", browseColumnMapper->tableQuoted(), join1, join2);
    }
    // Statement for UPnP search
    {
        std::vector<std::string> colBuf;
        colBuf.reserve(searchColMap.size());
        for (auto&& [key, col] : searchColMap) {
            colBuf.push_back(fmt::format("{}.{}", identifier(col.alias), identifier(col.field)));
        }
        this->sql_search_columns = fmt::format("{}", fmt::join(colBuf, ", "));

        auto join2 = fmt::format("LEFT JOIN {} ON {} = {}",
            resourceColumnMapper->tableQuoted(),
            searchColumnMapper->mapQuoted(UPNP_SEARCH_ID), resourceColumnMapper->mapQuoted(UPNP_SEARCH_ID));
        auto join3 = fmt::format("LEFT JOIN {} ON {} = {}",
            playstatusColumnMapper->tableQuoted(),
            searchColumnMapper->mapQuoted(UPNP_SEARCH_ID), playstatusColumnMapper->mapQuoted(UPNP_SEARCH_ID));
        this->sql_search_query = fmt::format("{} {} {}", searchColumnMapper->tableQuoted(), join2, join3);

        // Build container query format string
        auto sql_container_query = fmt::format(sql_search_container_query_raw,
            identifier("containers"), // defines an alias in in query_raw
            identifier("cont"), // defines an alias in in query_raw
            searchColumnMapper->tableQuoted(), searchColumnMapper->getAlias(),
            searchColumnMapper->mapQuoted(UPNP_SEARCH_PARENTID, true),
            searchColumnMapper->mapQuoted(UPNP_SEARCH_ID, true),
            searchColumnMapper->mapQuoted(UPNP_SEARCH_REFID, true));
        this->sql_search_container_query_format = fmt::format("{} {} {}", sql_container_query, join2, join3);
    }
    // Statement for metadata
    {
        std::vector<SQLIdentifier> buf;
        buf.reserve(metaColMap.size());
        for (auto&& [key, col] : metaColMap) {
            buf.push_back(identifier(col.field)); // currently no alias
        }
        this->sql_meta_query = fmt::format("SELECT {} ", fmt::join(buf, ", "));
    }
    // Statement for autoscan
    {
        std::vector<std::string> buf;
        buf.reserve(autoscanColMap.size());
        for (auto&& [key, col] : autoscanColMap) {
            buf.push_back(fmt::format("{}.{}", identifier(col.alias), identifier(col.field)));
        }
        auto join = fmt::format("LEFT JOIN {} ON {} = {}", browseColumnMapper->tableQuoted(), autoscanColumnMapper->mapQuoted(AutoscanColumn::ObjId), browseColumnMapper->mapQuoted(BrowseColumn::Id));
        this->sql_autoscan_query = fmt::format("SELECT {} FROM {} {}", fmt::join(buf, ", "), autoscanColumnMapper->tableQuoted(), join);
    }
    // Statement for resource
    {
        std::vector<SQLIdentifier> buf;
        buf.reserve(resourceColMap.size());
        for (auto&& [key, col] : resourceColMap) {
            buf.push_back(identifier(col.field)); // currently no alias
        }
        this->sql_resource_query = fmt::format("SELECT {} ", fmt::join(buf, ", "));
    }
}

static std::shared_ptr<CdsContainer> setDefaultContainer(
    const std::shared_ptr<BoxLayout>& bl,
    const std::string& defTitle)
{
    auto title = bl ? bl->getTitle() : defTitle;
    auto sortKey = bl ? bl->getSortKey() : "000";
    auto upnpClass = bl ? bl->getClass() : UPNP_CLASS_CONTAINER;
    auto container = std::make_shared<CdsContainer>(title);
    container->setSortKey(sortKey);
    container->setClass(upnpClass);
    container->resetFlags();
    container->setFlag(ObjectFlag::PersistentContainer);
    container->setFlag(ObjectFlag::Restricted);
    return container;
}

void SQLDatabase::fillDatabase()
{
    log_debug("start");
    constexpr int nullID = -1;
    auto blOption = config->getBoxLayoutListOption(ConfigVal::BOXLAYOUT_LIST);
    auto nullObject = std::make_shared<CdsObject>(CdsEntryType::Root);
    nullObject->resetFlags();
    nullObject->setFlag(ObjectFlag::PersistentContainer);
    nullObject->setFlag(ObjectFlag::Restricted);
    nullObject->setID(nullID);
    nullObject->setParentID(nullID);

    auto blRoot = blOption->getKey(BoxKeys::root);
    auto rootContainer = setDefaultContainer(blRoot, "Root");
    rootContainer->setID(CDS_ID_ROOT);
    rootContainer->setParentID(nullID);

    auto blPc = blOption->getKey(BoxKeys::pcDirectory);
    auto fileContainer = setDefaultContainer(blPc, "PC Directory");
    fileContainer->setEntryType(CdsEntryType::Directory);
    fileContainer->setID(CDS_ID_FS_ROOT);
    fileContainer->setParentID(CDS_ID_ROOT);
    fileContainer->addMetaData(MetadataFields::M_DATE, "1900-01-01T00:00:00Z");

    for (auto&& obj : std::array<std::shared_ptr<CdsObject>, 3> { nullObject, rootContainer, fileContainer }) {
        std::map<BrowseColumn, std::string> cdsObjectSql;
        cdsObjectSql.emplace(BrowseColumn::Id, quote(obj->getID()));
        cdsObjectSql.emplace(BrowseColumn::ParentId, quote(obj->getParentID()));
        cdsObjectSql.emplace(BrowseColumn::ObjectType, quote(obj->getObjectType()));
        cdsObjectSql.emplace(BrowseColumn::EntryType, quote(int(obj->getEntryType())));
        cdsObjectSql.emplace(BrowseColumn::Flags, quote(obj->getFlags()));
        if (!obj->getClass().empty())
            cdsObjectSql.emplace(BrowseColumn::UpnpClass, quote(obj->getClass()));

        if (!obj->getTitle().empty())
            setCol(cdsObjectSql, BrowseColumn::DcTitle, obj->getTitle(), browseColMap);
        if (!obj->getSortKey().empty())
            setCol(cdsObjectSql, BrowseColumn::SortKey, obj->getSortKey(), browseColMap);

        std::vector<std::shared_ptr<AddUpdateTable<CdsObject>>> tables;
        auto ot = std::make_shared<Object2Table>(std::move(cdsObjectSql), Operation::Insert, browseColumnMapper);
        tables.push_back(std::move(ot));
        generateMetaDataDBOperations(obj, Operation::Insert, tables);

        for (auto&& table : tables) {
            if (table->getTableName() == CDS_OBJECT_TABLE) {
                auto qb = table->sqlForInsert(nullptr);
                log_debug("Generated insert: {}", qb);

                auto id = exec(qb, browseColumnMapper->mapQuoted(BrowseColumn::Id, true));
                if (id != obj->getID() && obj->getID() <= CDS_ID_ROOT) {
                    // work around autoincrement columns not accepting value
                    auto upd = fmt::format("UPDATE {0} SET {1} = {2} WHERE {1} = {3}", CDS_OBJECT_TABLE, identifier("id"), quote(obj->getID()), quote(id));
                    log_debug("Generated update: {}", upd);
                    execOnly(upd);
                }
            } else {
                auto qb = table->sqlForInsert(obj);
                log_debug("Generated insert: {}", qb);
                execOnly(qb);
            }
        }
    }
}

void SQLDatabase::upgradeDatabase(
    unsigned int dbVersion,
    const std::map<int, unsigned int>& hashies,
    ConfigVal upgradeOption,
    std::string_view updateVersionCommand,
    const std::map<ResourceDataType, std::string_view>& addResourceColumnCmd)
{
    /* --- load database upgrades from config file --- */
    auto self = std::dynamic_pointer_cast<SQLDatabase>(getSelf());
    auto migration = SQLMigration(self, browseColumnMapper, metaColumnMapper, resColumnMapper, addResourceColumnCmd);
    migration.upgradeDatabase(dbVersion, hashies, config->getOption(upgradeOption), updateVersionCommand, firstDBVersion, stringLimit);
}

void SQLDatabase::shutdown()
{
    shutdownDriver();
}

std::string SQLDatabase::getSortCapabilities()
{
    std::vector<std::string> sortKeys;
    for (auto&& [key, col] : browseSortMap) {
        if (std::find(sortKeys.begin(), sortKeys.end(), key) == sortKeys.end()) {
            sortKeys.push_back(key);
        }
    }
    sortKeys.reserve(to_underlying(MetadataFields::M_MAX) + to_underlying(ResourceAttribute::MAX));
    for (auto&& [field, meta] : MetaEnumMapper::mt_keys) {
        if (std::find(sortKeys.begin(), sortKeys.end(), meta) == sortKeys.end()) {
            sortKeys.emplace_back(meta);
        }
    }
    return fmt::format("{}", fmt::join(sortKeys, ","));
}

std::string SQLDatabase::quote(const std::string& value, std::size_t len) const
{
    if (len > 0 && value.length() > len) {
        return quote(limitString(len, value));
    }
    return quote(value);
}

std::string SQLDatabase::getSearchCapabilities()
{
    auto searchKeys = std::vector {
        std::string(UPNP_SEARCH_CLASS),
        std::string(UPNP_SEARCH_PLAY_COUNT),
        std::string(UPNP_SEARCH_LAST_PLAYED),
        std::string(UPNP_SEARCH_PLAY_GROUP),
    };
    searchKeys.reserve(to_underlying(MetadataFields::M_MAX) + to_underlying(ResourceAttribute::MAX));
    for (auto&& [field, meta] : MetaEnumMapper::mt_keys) {
        searchKeys.emplace_back(meta);
    }
    searchKeys.emplace_back("res");
    for (auto&& resAttrId : ResourceAttributeIterator()) {
        auto attrName = EnumMapper::getAttributeName(resAttrId);
        searchKeys.push_back(fmt::format("res@{}", attrName));
    }
    return fmt::format("{}", fmt::join(searchKeys, ","));
}

std::shared_ptr<CdsObject> SQLDatabase::checkRefID(const std::shared_ptr<CdsObject>& obj)
{
    if (!obj->isVirtual())
        throw DatabaseException("checkRefID called for a non-virtual object", LINE_MESSAGE);

    int refID = obj->getRefID();
    fs::path location = obj->getLocation();

    if (location.empty())
        throw DatabaseException("tried to check refID without a location set", LINE_MESSAGE);

    if (refID > CDS_ID_ROOT) {
        try {
            auto refObj = loadObject(refID);
            if (refObj && refObj->getLocation() == location)
                return refObj;
        } catch (const std::runtime_error&) {
            throw DatabaseException("illegal refID was set", LINE_MESSAGE);
        }
    }

    // This should never happen - but fail softly
    // It means that something doesn't set the refID correctly
#ifdef GERBERA_RELEASE
    log_debug("Failed to loadObject with refid: {}", refID);
#else
    log_warning("Failed to loadObject with refid: {}", refID);
#endif

    return findObjectByPath(location, UNUSED_CLIENT_GROUP);
}

std::vector<std::shared_ptr<AddUpdateTable<CdsObject>>> SQLDatabase::_addUpdateObject(
    const std::shared_ptr<CdsObject>& obj,
    Operation op,
    int* changedContainer)
{
    std::shared_ptr<CdsObject> refObj;
    bool hasReference = false;
    bool playlistRef = obj->hasFlag(ObjectFlag::PlaylistReference);
    if (playlistRef) {
        if (obj->isPureItem())
            throw DatabaseException("Tried to add pure item with PLAYLIST_REF flag set", LINE_MESSAGE);
        if (obj->getRefID() <= CDS_ID_ROOT)
            throw DatabaseException(fmt::format("PLAYLIST_REF flag set for '{}' but refId is <=0", obj->getLocation().c_str()), LINE_MESSAGE);
        refObj = loadObject(obj->getRefID());
        log_vdebug("Setting Playlist {} ref to {}", obj->getLocation().c_str(), refObj->getLocation().c_str());
        if (!refObj)
            throw DatabaseException("PLAYLIST_REF flag set but refId doesn't point to an existing object", LINE_MESSAGE);
    } else if (obj->isVirtual() && obj->isPureItem()) {
        hasReference = obj->getEntryType() != CdsEntryType::ExtraFile;
        refObj = checkRefID(obj);
        if (!refObj)
            throw DatabaseException("Tried to add or update a object with illegal reference id and an illegal location", LINE_MESSAGE);
        log_debug("refObj {}", refObj->getLocation().c_str());
    } else if (obj->getRefID() > CDS_ID_ROOT) {
        if (obj->hasFlag(ObjectFlag::OnlineService)) {
            hasReference = true;
            refObj = loadObject(obj->getRefID());
            if (!refObj)
                throw DatabaseException("OBJECT_FLAG_ONLINE_SERVICE and refID set but refID doesn't point to an existing object", LINE_MESSAGE);
        } else if (obj->isContainer()) {
            // in this case it's a playlist-container. that's ok
            // we don't need to do anything
        } else
            throw DatabaseException("refId set, but it makes no sense", LINE_MESSAGE);
    }

    std::map<BrowseColumn, std::string> cdsObjectSql;
    cdsObjectSql.emplace(BrowseColumn::ObjectType, quote(obj->getObjectType()));

    if ((hasReference || playlistRef) && refObj->getID() != obj->getID()) {
        cdsObjectSql.emplace(BrowseColumn::RefId, quote(refObj->getID()));
    } else if (op == Operation::Update)
        cdsObjectSql.emplace(BrowseColumn::RefId, SQL_NULL);

    if (!hasReference || refObj->getClass() != obj->getClass())
        cdsObjectSql.emplace(BrowseColumn::UpnpClass, quote(obj->getClass()));
    else if (op == Operation::Update)
        cdsObjectSql.emplace(BrowseColumn::UpnpClass, SQL_NULL);

    setCol(cdsObjectSql, BrowseColumn::DcTitle, obj->getTitle(), browseColMap);
    setCol(cdsObjectSql, BrowseColumn::SortKey, obj->getSortKey(), browseColMap);
    cdsObjectSql.emplace(BrowseColumn::Source, quote(int(obj->getSource())));
    cdsObjectSql.emplace(BrowseColumn::EntryType, quote(int(obj->getEntryType())));

    if (op == Operation::Update)
        cdsObjectSql.emplace(BrowseColumn::Auxdata, SQL_NULL);

    auto&& auxData = obj->getAuxData();
    if (!auxData.empty() && (!hasReference || auxData != refObj->getAuxData())) {
        cdsObjectSql.insert_or_assign(BrowseColumn::Auxdata, quote(URLUtils::dictEncode(auxData)));
    }

    const bool useResourceRef = obj->hasFlag(ObjectFlag::UseResourceReference);
    obj->clearFlag(ObjectFlag::UseResourceReference);
    cdsObjectSql.emplace(BrowseColumn::Flags, quote(obj->getFlags()));

    if (obj->getMTime() > std::chrono::seconds::zero()) {
        cdsObjectSql.emplace(BrowseColumn::LastModified, quote(obj->getMTime().count()));
    } else {
        cdsObjectSql.emplace(BrowseColumn::LastModified, SQL_NULL);
    }
    cdsObjectSql.emplace(BrowseColumn::LastUpdated, quote(currentTime().count()));

    int parentID = obj->getParentID();
    if (obj->isContainer() && op == Operation::Update) {
        std::string dbLocation = obj->getLocation();
        setCol(cdsObjectSql, BrowseColumn::Location, dbLocation, browseColMap);
        cdsObjectSql.emplace(BrowseColumn::LocationHash, quote(stringHash(dbLocation)));
    } else if (obj->isItem()) {
        auto item = std::static_pointer_cast<CdsItem>(obj);

        if (!hasReference) {
            fs::path loc = item->getLocation();
            if (loc.empty())
                throw DatabaseException("tried to create or update a non-referenced item without a location set", LINE_MESSAGE);
            setCol(cdsObjectSql, BrowseColumn::Location, loc, browseColMap);
            if (obj->isPureItem()) {
                if (parentID < CDS_ID_ROOT) { // parent is unset
                    parentID = ensurePathExistence(loc.parent_path(), changedContainer);
                    log_debug("ensurePathExistence {} -> {}", loc.parent_path().string(), parentID);
                    obj->setParentID(parentID);
                }
                cdsObjectSql.emplace(BrowseColumn::LocationHash, quote(stringHash(loc.c_str())));
            } else {
                // URLs
                cdsObjectSql.emplace(BrowseColumn::LocationHash, SQL_NULL);
            }
        }

        if (item->getTrackNumber() > 0) {
            cdsObjectSql.emplace(BrowseColumn::TrackNumber, quote(item->getTrackNumber()));
        } else if (op == Operation::Update) {
            cdsObjectSql.emplace(BrowseColumn::TrackNumber, SQL_NULL);
        }

        if (item->getPartNumber() > 0) {
            cdsObjectSql.emplace(BrowseColumn::PartNumber, quote(item->getPartNumber()));
        } else if (op == Operation::Update) {
            cdsObjectSql.emplace(BrowseColumn::PartNumber, SQL_NULL);
        }

        if (!item->getServiceID().empty()) {
            if (!hasReference || std::static_pointer_cast<CdsItem>(refObj)->getServiceID() != item->getServiceID())
                cdsObjectSql.emplace(BrowseColumn::ServiceId, quote(item->getServiceID()));
            else
                cdsObjectSql.emplace(BrowseColumn::ServiceId, SQL_NULL);
        } else if (op == Operation::Update) {
            cdsObjectSql.emplace(BrowseColumn::ServiceId, SQL_NULL);
        }

        setCol(cdsObjectSql, BrowseColumn::MimeType, item->getMimeType(), browseColMap);
    }

    if (obj->getParentID() == INVALID_OBJECT_ID) {
        throw DatabaseException(fmt::format("Tried to create or update an object {} with an illegal parent id {}", obj->getLocation().c_str(), obj->getParentID()), LINE_MESSAGE);
    }

    cdsObjectSql.emplace(BrowseColumn::ParentId, quote(parentID));

    std::vector<std::shared_ptr<AddUpdateTable<CdsObject>>> returnVal;
    // check for a duplicate (virtual) object
    if (hasReference && op != Operation::Update) {
        auto where = std::vector {
            browseColumnMapper->getClause(BrowseColumn::ParentId, fmt::format("{:d}", obj->getParentID()), true),
            browseColumnMapper->getClause(BrowseColumn::RefId, fmt::format("{:d}", refObj->getID()), true),
            browseColumnMapper->getClause(BrowseColumn::DcTitle, quote(obj->getTitle()), true),
        };
        if (obj->isItem() && obj->getMetaData(MetadataFields::M_CONTENT_CLASS) == UPNP_CLASS_PLAYLIST_ITEM) {
            auto item = std::static_pointer_cast<CdsItem>(obj);
            // A repeated file at a different playlist position is a separate entry.
            // Keep matching the same position so reimport remains idempotent.
            if (item->getTrackNumber() > 0)
                where.push_back(browseColumnMapper->getClause(BrowseColumn::TrackNumber, quote(item->getTrackNumber()), true));
        }
        auto res = select(fmt::format("SELECT {} FROM {} WHERE {} LIMIT 1",
            browseColumnMapper->mapQuoted(BrowseColumn::Id, true),
            browseColumnMapper->getTableName(),
            fmt::join(where, " AND ")));
        // if duplicate items is found - ignore
        if (res && res->getNumRows() > 0) {
            op = Operation::Update;
            auto row = res->nextRow();
            obj->setID(row->col_int(0, INVALID_OBJECT_ID));
            return returnVal;
        }
    }
    auto ot = std::make_shared<Object2Table>(std::move(cdsObjectSql), op, browseColumnMapper);
    returnVal.push_back(std::move(ot));

    if (!hasReference || obj->getMetaData() != refObj->getMetaData()) {
        generateMetaDataDBOperations(obj, op, returnVal);
    }

    if (!hasReference || (!useResourceRef && !refObj->resourcesEqual(obj))) {
        log_debug("Updating Resources {}", obj->getLocation().string());
        generateResourceDBOperations(obj, op, returnVal);
    }

    return returnVal;
}

void SQLDatabase::addObject(const std::shared_ptr<CdsObject>& obj, int* changedContainer)
{
    if (obj->getID() != INVALID_OBJECT_ID)
        throw DatabaseException("Tried to add an object with an object ID set", LINE_MESSAGE);

    bool useResourceReference = obj->hasFlag(ObjectFlag::UseResourceReference);
    auto tables = _addUpdateObject(obj, Operation::Insert, changedContainer);
    if (tables.empty() && obj->getID() != INVALID_OBJECT_ID && obj->isItem()
        && obj->getMetaData(MetadataFields::M_CONTENT_CLASS) == UPNP_CLASS_PLAYLIST_ITEM) {
        if (useResourceReference)
            obj->setFlag(ObjectFlag::UseResourceReference);
        updateObject(obj, changedContainer);
        return;
    }

    beginTransaction("addObject");
    AutoLock lock(objectWriteMutex);
    for (auto&& addUpdateTable : tables) {
        auto qb = addUpdateTable->sqlForInsert(obj);
        log_debug("Generated insert: {}", qb);

        if (!addUpdateTable->hasInsertResult().empty()) {
            int newId = exec(qb, addUpdateTable->hasInsertResult());
            obj->setID(newId);
        } else {
            execOnTable(CDS_OBJECT_TABLE, qb, obj->getID());
        }
    }
    commit("addObject");
}

void SQLDatabase::updateObject(const std::shared_ptr<CdsObject>& obj, int* changedContainer)
{
    std::vector<std::shared_ptr<AddUpdateTable<CdsObject>>> data;
    if (obj->getID() == CDS_ID_FS_ROOT) {
        std::map<BrowseColumn, std::string> cdsObjectSql;

        cdsObjectSql[BrowseColumn::DcTitle] = quote(obj->getTitle(), browseColMap.at(BrowseColumn::DcTitle).length);
        cdsObjectSql[BrowseColumn::UpnpClass] = quote(obj->getClass());

        auto ot = std::make_shared<Object2Table>(std::move(cdsObjectSql), Operation::Update, browseColumnMapper);
        data.push_back(std::move(ot));
    } else {
        if (IS_FORBIDDEN_CDS_ID(obj->getID()))
            throw DatabaseException(fmt::format("Tried to update an object with a forbidden ID ({})", obj->getID()), LINE_MESSAGE);
        data = _addUpdateObject(obj, Operation::Update, changedContainer);
    }

    beginTransaction("updateObject");
    AutoLock lock(objectWriteMutex);
    for (auto&& addUpdateTable : data) {
        Operation op = addUpdateTable->getOperation();
        auto qb = [&obj, op, &addUpdateTable] {
            switch (op) {
            case Operation::Insert:
                return addUpdateTable->sqlForInsert(obj);
            case Operation::InsertMulti:
                return addUpdateTable->sqlForMultiInsert(obj);
            case Operation::Update:
                return addUpdateTable->sqlForUpdate(obj);
            case Operation::Delete:
                return addUpdateTable->sqlForDelete(obj);
            }
            return std::string();
        }();

        log_debug("upd_query: {}", qb);
        switch (op) {
        case Operation::Insert:
        case Operation::InsertMulti:
        case Operation::Update:
            execOnTable(CDS_OBJECT_TABLE, qb, obj->getID());
            break;
        case Operation::Delete:
            del(addUpdateTable->getTableName(), qb, { obj->getID() });
            break;
        }
    }
    commit("updateObject");
}

void SQLDatabase::updateLayoutTitles(const std::vector<std::shared_ptr<CdsObject>>& objects)
{
    if (objects.empty())
        return;

    SqlAutoLock lock(sqlMutex);
    if (hasActiveTransaction())
        throw DatabaseException("Cannot update layout titles during an active database transaction", LINE_MESSAGE);

    std::vector<std::string> statements;
    std::unordered_set<int> objectIds;
    const auto titleKey = quote(std::string(MetaEnumMapper::getMetaFieldName(MetadataFields::M_TITLE)));
    const auto updated = quote(currentTime().count());
    for (const auto& obj : objects) {
        if (!obj || IS_FORBIDDEN_CDS_ID(obj->getID()) || !objectIds.insert(obj->getID()).second
            || (obj->getEntryType() != CdsEntryType::VirtualContainer && obj->getEntryType() != CdsEntryType::VirtualItem)
            || obj->getSource() != ObjectSource::Import || obj->getTitle().empty()
            || (obj->isContainer() && obj->getLocation().empty()))
            throw DatabaseException("Invalid object in layout title update", LINE_MESSAGE);

        std::map<BrowseColumn, std::string> fields { { BrowseColumn::LastUpdated, updated } };
        setCol(fields, BrowseColumn::DcTitle, obj->getTitle(), browseColMap);
        setCol(fields, BrowseColumn::SortKey, obj->getSortKey(), browseColMap);
        if (obj->isContainer()) {
            const auto location = obj->getLocation().string();
            setCol(fields, BrowseColumn::Location, location, browseColMap);
            fields.emplace(BrowseColumn::LocationHash, quote(stringHash(location)));
            if (obj->isSubClass(UPNP_CLASS_MUSIC_ALBUM))
                fields.emplace(BrowseColumn::Flags, flagExpression(ObjectFlag::Searchable, obj->hasFlag(ObjectFlag::Searchable)));
        }

        const Object2Table update(std::move(fields), Operation::Update, browseColumnMapper);
        statements.push_back(update.sqlForUpdate(obj));

        if (!obj->isContainer())
            continue;

        const Metadata2Table removeTitle({ { MetadataColumn::PropertyName, titleKey } }, Operation::Delete, metaColumnMapper);
        statements.push_back(fmt::format("DELETE FROM {} WHERE {}", removeTitle.getTableName(), removeTitle.sqlForDelete(obj)));
        for (const auto& title : obj->getMetaGroup(MetadataFields::M_TITLE)) {
            std::map<MetadataColumn, std::string> titleFields {
                { MetadataColumn::PropertyName, titleKey },
                { MetadataColumn::PropertyValue, quote(title, metaColMap.at(MetadataColumn::PropertyValue).length) },
            };
            const Metadata2Table insertTitle(std::move(titleFields), Operation::Insert, metaColumnMapper);
            statements.push_back(insertTitle.sqlForInsert(obj));
        }
    }
    execMultiStatement(statements);
}

std::shared_ptr<CdsObject> SQLDatabase::loadObject(
    int objectID,
    const std::string& group)
{
    if (dynamicContainers.find(objectID) != dynamicContainers.end()) {
        return dynamicContainers.at(objectID);
    }

    beginTransaction("loadObject");
    auto loadSql = fmt::format("SELECT {} FROM {} WHERE {}",
        sql_browse_columns,
        sql_browse_query,
        browseColumnMapper->getClause(BrowseColumn::Id, quote(objectID)));
    auto res = select(loadSql);
    if (res) {
        auto row = res->nextRow();
        if (row) {
            auto result = createObjectFromRow(group, row);
            if (result) {
                commit("loadObject");
                return result;
            }
        }
    }
    log_debug("sql_query = {}", loadSql);
    commit("loadObject");
    throw ObjectNotFoundException(fmt::format("Object not found: {}", objectID));
}

std::shared_ptr<CdsObject> SQLDatabase::loadObjectByServiceID(const std::string& serviceID, const std::string& group)
{
    auto loadSql = fmt::format("SELECT {} FROM {} WHERE {} = {}", sql_browse_columns, sql_browse_query, browseColumnMapper->mapQuoted(BrowseColumn::ServiceId), quote(serviceID));
    beginTransaction("loadObjectByServiceID");
    auto res = select(loadSql);
    if (res) {
        auto row = res->nextRow();
        if (row) {
            commit("loadObjectByServiceID");
            return createObjectFromRow(group, row);
        }
    }
    commit("loadObjectByServiceID");

    return {};
}

std::vector<std::shared_ptr<CdsObject>> SQLDatabase::findObjectByContentClass(
    const std::string& contentClass,
    int startIndex,
    int count,
    const std::string& group)
{
    auto srcParam = SearchParam(fmt::to_string(CDS_ID_ROOT),
        fmt::format("{} derivedfrom \"{}\"", MetaEnumMapper::getMetaFieldName(MetadataFields::M_CONTENT_CLASS), contentClass),
        "", startIndex, count, false, group, true, true);
    log_debug("Running content class search for '{}'", contentClass);
    auto result = this->search(srcParam);
    log_debug("Content class search {} returned {}", contentClass, srcParam.getTotalMatches());
    return result;
}

std::vector<int> SQLDatabase::getServiceObjectIDs(char servicePrefix)
{
    auto getSql = fmt::format("SELECT {} FROM {} WHERE {} LIKE {}",
        browseColumnMapper->mapQuoted(BrowseColumn::Id, true),
        browseColumnMapper->getTableName(),
        browseColumnMapper->mapQuoted(BrowseColumn::ServiceId, true), quote(std::string(1, servicePrefix) + WILDCARD));

    beginTransaction("getServiceObjectIDs");
    auto res = select(getSql);
    commit("getServiceObjectIDs");
    if (!res)
        throw DatabaseException(fmt::format("error selecting from {}", CDS_OBJECT_TABLE), LINE_MESSAGE);

    std::vector<int> objectIDs;
    objectIDs.reserve(res->getNumRows());
    std::unique_ptr<SQLRow> row;
    while ((row = res->nextRow())) {
        objectIDs.push_back(row->col_int(0, INVALID_OBJECT_ID));
    }

    return objectIDs;
}

std::vector<std::shared_ptr<CdsObject>> SQLDatabase::browse(BrowseParam& param)
{
    const auto parent = param.getObject();
    bool getContainers = param.getFlag(BROWSE_CONTAINERS);
    bool getItems = param.getFlag(BROWSE_ITEMS);
    const auto forbiddenDirectories = param.getForbiddenDirectories();
    log_vdebug("browse forbiddenDirectories {}", fmt::join(forbiddenDirectories, ","));

    if (param.getDynamicContainers() && parent && dynamicContainers.find(parent->getID()) != dynamicContainers.end()) {
        auto dynConfig = dynamicContentList->getKey(parent->getLocation());
        if (dynConfig) {
            auto reqCount = (param.getRequestedCount() <= 0 || param.getRequestedCount() > dynConfig->getMaxCount()) ? dynConfig->getMaxCount() : param.getRequestedCount();
            auto srcParam = SearchParam(fmt::to_string(parent->getParentID()), dynConfig->getFilter(), dynConfig->getSort(), // get params from config
                param.getStartingIndex(), reqCount, false, param.getGroup(),
                getContainers, getItems); // get params from browse
            srcParam.setForbiddenDirectories(forbiddenDirectories);
            log_debug("Running Dynamic search {} in {} '{}'", parent->getID(), parent->getParentID(), dynConfig->getFilter());
            auto result = this->search(srcParam);
            auto numMatches = srcParam.getTotalMatches() > dynConfig->getMaxCount() ? dynConfig->getMaxCount() : srcParam.getTotalMatches();
            log_debug("Dynamic search {} returned {}", parent->getID(), numMatches);
            param.setTotalMatches(numMatches);
            return result;
        }
        log_warning("Dynamic content {} error '{}'", parent->getID(), parent->getLocation().string());
    }

    bool hideFsRoot = param.getFlag(BROWSE_HIDE_FS_ROOT);
    int childCount = 1;
    std::vector<std::string> where;
    std::string orderBy;
    std::string limit;
    std::string addColumns;
    std::string addJoin;

    if (param.getSources().size() > 0) {
        where.push_back(fmt::format("{} IN ({})",
            browseColumnMapper->mapQuoted(BrowseColumn::Source),
            fmt::join(param.getSources(), ",")));

        orderBy = fmt::format(" ORDER BY {} ASC, {} DESC, {} ASC",
            browseColumnMapper->mapQuoted(BrowseColumn::ObjectType),
            browseColumnMapper->mapQuoted(BrowseColumn::Source),
            browseColumnMapper->mapQuoted(BrowseColumn::Location));

    } else if (param.getFlag(BROWSE_DIRECT_CHILDREN) && parent->isContainer()) {
        auto childCounts = getChildCounts({ parent->getID() }, getContainers, getItems, hideFsRoot);
        childCount = childCounts.empty() ? 0 : childCounts.at(parent->getID());
        param.setTotalMatches(childCount);

        where.push_back(fmt::format("{} = {}", browseColumnMapper->mapQuoted(BrowseColumn::ParentId), parent->getID()));

        if (parent->getID() == CDS_ID_ROOT && hideFsRoot)
            where.push_back(fmt::format("{} != {:d}", browseColumnMapper->mapQuoted(BrowseColumn::Id), CDS_ID_FS_ROOT));

        if (getItems && !forbiddenDirectories.empty()) {
            std::vector<std::string> forbiddenList;
            for (auto&& forbDir : forbiddenDirectories) {
                forbiddenList.push_back(fmt::format("({0} is not null AND {0} like {1})", browseColumnMapper->mapQuoted(BrowseColumn::RefLocation), quote(forbDir + WILDCARD)));
                forbiddenList.push_back(fmt::format("({0} is not null AND {0} like {1})", browseColumnMapper->mapQuoted(BrowseColumn::Location), quote(forbDir + WILDCARD)));
            }
            where.push_back(fmt::format("(NOT (({0} & {1}) = {1} AND ({2})) OR ({0} & {1}) != {1})", browseColumnMapper->mapQuoted(BrowseColumn::ObjectType), OBJECT_TYPE_ITEM, fmt::join(forbiddenList, " OR ")));
        }

        // order by code..
        auto orderByCode = [&]() {
            std::vector<std::string> orderQb;
            if (param.getFlag(BROWSE_TRACK_SORT)) {
                orderQb.push_back(browseColumnMapper->mapQuoted(BrowseColumn::PartNumber));
                orderQb.push_back(browseColumnMapper->mapQuoted(BrowseColumn::TrackNumber));
            } else if (!param.getSortCriteria().empty()) {
                SortParser sortParser(browseColumnMapper, playstatusColumnMapper, metaColumnMapper, param.getSortCriteria());
                auto sort = sortParser.parse(addColumns, addJoin);
                if (!sort.empty())
                    orderQb.push_back(sort);
            } else if (!sortDefault.empty()) {
                SortParser sortParser(browseColumnMapper, playstatusColumnMapper, metaColumnMapper, sortDefault);
                auto sort = sortParser.parse(addColumns, addJoin);
                if (!sort.empty())
                    orderQb.push_back(sort);
            }
            if (orderQb.empty()) {
                // Sorting by UpnpClass will avoid mixing different types of containers
                // "Special" containers like "All Songs" (which are of upnp_class 'object.container') will be displayed before
                // albums (which are of upnp_class 'object.container.album.musicAlbum')
                orderQb.push_back(browseColumnMapper->mapQuoted(BrowseColumn::UpnpClass));
                if (sortKeyEnabled)
                    orderQb.push_back(browseColumnMapper->mapQuoted(BrowseColumn::SortKey));
                else
                    orderQb.push_back(browseColumnMapper->mapQuoted(BrowseColumn::DcTitle));
            }
            return orderQb;
        };

        auto limitCode = [](int startingIndex, int requestedCount) {
            if (startingIndex > 0 && requestedCount > 0) {
                return fmt::format(" LIMIT {} OFFSET {}", requestedCount, startingIndex);
            } else if (startingIndex > 0) {
                return fmt::format(" LIMIT ~0 OFFSET {}", startingIndex);
            } else if (requestedCount > 0) {
                return fmt::format(" LIMIT {}", requestedCount);
            }
            return std::string();
        };

        if (!getContainers && !getItems) {
            auto zero = std::string("0 = 1");
            where.push_back(std::move(zero));
        } else if (getContainers && !getItems) {
            where.push_back(fmt::format("{} = {:d}", browseColumnMapper->mapQuoted(BrowseColumn::ObjectType), OBJECT_TYPE_CONTAINER));
            orderBy = fmt::format(" ORDER BY {}", fmt::join(orderByCode(), ", "));
        } else if (!getContainers && getItems) {
            where.push_back(fmt::format("({0} & {1:d}) = {1:d}", browseColumnMapper->mapQuoted(BrowseColumn::ObjectType), OBJECT_TYPE_ITEM));
            orderBy = fmt::format(" ORDER BY {}", fmt::join(orderByCode(), ", "));
        } else {
            // ORDER BY (object_type = OBJECT_TYPE_CONTAINER) ensures that containers are returned before items
            auto orderQb = orderByCode();
            orderQb.insert(orderQb.begin(), fmt::format("({} = {:d}) DESC", browseColumnMapper->mapQuoted(BrowseColumn::ObjectType), OBJECT_TYPE_CONTAINER));
            orderBy = fmt::format(" ORDER BY {}", fmt::join(orderQb, ", "));
        }

        limit = limitCode(param.getStartingIndex(), param.getRequestedCount());
    } else { // metadata
        param.setTotalMatches(1);
        where.push_back(fmt::format("{} = {}", browseColumnMapper->mapQuoted(BrowseColumn::Id), parent->getID()));
        limit = " LIMIT 1";
    }

    auto qb = fmt::format("SELECT {} {} FROM {} {} WHERE {}{}{}", sql_browse_columns, addColumns, sql_browse_query, addJoin, fmt::join(where, " AND "), orderBy, limit);
    log_debug("QUERY: {}", qb);
    beginTransaction("browse");
    std::shared_ptr<SQLResult> sqlResult = select(qb);
    commit("browse");

    std::vector<std::shared_ptr<CdsObject>> result;
    std::vector<std::shared_ptr<CdsContainer>> containers;
    std::unordered_set<int> removed;
    result.reserve(sqlResult->getNumRows());
    std::unique_ptr<SQLRow> row;
    while ((row = sqlResult->nextRow())) {
        auto obj = createObjectFromRow(param.getGroup(), row);
        if (!obj) {
            removed.insert(std::stoi(getCol(row, BrowseColumn::Id)));
            continue;
        }
        if (obj->isContainer()) {
            containers.push_back(std::static_pointer_cast<CdsContainer>(obj));
        }
        result.push_back(std::move(obj));
    }

    if (!removed.empty()) {
        childCount = std::max(0, childCount - static_cast<int>(removed.size()));
        param.setTotalMatches(childCount);
    }

    // update childCount fields of containers (query all containers in one batch)
    if (!containers.empty()) {
        std::vector<int> contIds;
        contIds.reserve(containers.size());
        std::transform(containers.begin(), containers.end(), std::back_inserter(contIds),
            [](auto&& container) { return container->getID(); });

        const auto childCounts = getChildCounts(contIds, getContainers, getItems, hideFsRoot);
        for (auto&& cont : containers) {
            auto it = childCounts.find(cont->getID());
            if (it != childCounts.end())
                cont->setChildCount(it->second);
            else
                cont->setChildCount(0);
        }
    }

    if (param.getDynamicContainers() && dynamicContentEnabled && getContainers && param.getStartingIndex() == 0 && param.getFlag(BROWSE_DIRECT_CHILDREN) && parent && parent->isContainer()) {
        if (dynamicContainers.size() < dynamicContentList->size()) {
            initDynContainers(parent);
        }
        for (auto&& [dynId, dynFolder] : dynamicContainers) {
            if (dynFolder->getParentID() == parent->getID()) {
                result.push_back(dynFolder);
                childCount++;
            }
        }
        param.setTotalMatches(childCount);
    } else if (param.getSources().size() > 0) {
        param.setTotalMatches(result.size());
    }
    return result;
}

void SQLDatabase::initDynContainers(const std::shared_ptr<CdsObject>& sParent)
{
    if (dynamicContentEnabled && dynamicContentList && dynamicContainers.size() < dynamicContentList->size()) {
        bool hasCaseSensitiveNames = config->getBoolOption(ConfigVal::IMPORT_CASE_SENSITIVE_TAGS);
        for (std::size_t count = 0; count < dynamicContentList->size(); count++) {
            auto dynConfig = dynamicContentList->get(count);
            auto location = dynConfig->getLocation().parent_path();
            if (!hasCaseSensitiveNames) {
                location = toLower(location);
            }
            auto parent = location != FS_ROOT_DIRECTORY ? findObjectByPath(location, UNUSED_CLIENT_GROUP, DbFileType::Virtual) : loadObject(CDS_ID_ROOT);
            if (sParent && (sParent->getLocation() == location || (sParent->getLocation().empty() && location == FS_ROOT_DIRECTORY))) {
                parent = sParent;
            }
            if (!parent)
                parent = findObjectByPath(location, UNUSED_CLIENT_GROUP, DbFileType::Directory);
            auto dynId = parent ? static_cast<std::int32_t>(static_cast<std::int64_t>(-(parent->getID() + 1)) * 10000 - count) : INVALID_OBJECT_ID;
            // create runtime container
            if (parent && dynamicContainers.find(dynId) == dynamicContainers.end()) {
                auto dynFolder = std::make_shared<CdsContainer>(CdsEntryType::DynamicFolder);
                dynFolder->setTitle(dynConfig->getTitle());
                dynFolder->setID(dynId);
                dynFolder->setParentID(parent->getID());
                location = dynConfig->getLocation();
                if (!hasCaseSensitiveNames) {
                    location = toLower(location);
                    dynConfig->setLocation(location); // use lowercase for current run
                }
                dynFolder->setLocation(location, CdsEntryType::DynamicFolder);
                dynFolder->setClass(UPNP_CLASS_DYNAMIC_CONTAINER);
                dynFolder->setUpnpShortcut(dynConfig->getUpnpShortcut());

                auto image = dynConfig->getImage();
                std::error_code ec;
                if (!image.empty() && isRegularFile(image, ec)) {
                    auto resource = std::make_shared<CdsResource>(ContentHandler::CONTAINERART, ResourcePurpose::Thumbnail);
                    std::string type = image.extension().string().substr(1);
                    auto mimeType = mime->getMimeType(image, fmt::format("image/{}", type));
                    if (!mimeType.second.empty()) {
                        resource->addAttribute(ResourceAttribute::PROTOCOLINFO, renderProtocolInfo(mimeType.second));
                        resource->addAttribute(ResourceAttribute::RESOURCE_FILE, image);
                    }
                    dynFolder->addResource(resource);
                }
                dynamicContainers.emplace(dynId, std::move(dynFolder));
            }
        }
    }
}

std::vector<std::shared_ptr<CdsObject>> SQLDatabase::search(SearchParam& param)
{
    return search(param, true);
}

std::vector<std::shared_ptr<CdsObject>> SQLDatabase::search(SearchParam& param, bool countMatches)
{
    // Metadata aliases and JOINs are built incrementally and belong to this search.
    DefaultSQLEmitter sqlEmitter(shared_from_this(), searchColumnMapper, createMetadataMapper(), resourceColumnMapper, playstatusColumnMapper);
    auto searchParser = SearchParser(sqlEmitter, param.getSearchCriteria(), config->getIntOption(ConfigVal::UPNP_SEARCH_NESTING_LIMIT));
    std::shared_ptr<ASTNode> rootNode = searchParser.parse();
    if (!rootNode)
        throw SearchParseException("failed to parse search criteria", LINE_MESSAGE);
    auto sql = rootNode->emitSQL();
    std::string searchSQL(sql.first);
    std::string coreSQL = fmt::format("{} {}", sql_search_query, sql.second);
    if (searchSQL.empty())
        throw DatabaseException("failed to generate SQL for search", LINE_MESSAGE);

    bool getContainers = param.getContainers();
    bool getItems = param.getItems();
    if (getContainers && !getItems) {
        searchSQL.append(fmt::format(" AND ({} = {:d})", searchColumnMapper->mapQuoted(SearchColumn::ObjectType), OBJECT_TYPE_CONTAINER));
    } else if (!getContainers && getItems) {
        searchSQL.append(fmt::format(" AND (({0} & {1}) = {1})", searchColumnMapper->mapQuoted(SearchColumn::ObjectType), OBJECT_TYPE_ITEM));
    }
    if (param.getSearchableContainers()) {
        searchSQL.append(fmt::format(" AND ({0} & {1} = {1} OR {2} != {3})",
            searchColumnMapper->mapQuoted(SearchColumn::Flags), CdsObject::getFlag(ObjectFlag::Searchable), searchColumnMapper->mapQuoted(SearchColumn::ObjectType), OBJECT_TYPE_CONTAINER));
    }

    const auto forbiddenDirectories = param.getForbiddenDirectories();
    log_vdebug("search forbiddenDirectories {}", fmt::join(forbiddenDirectories, ","));
    if (getItems && !forbiddenDirectories.empty()) {
        std::vector<std::string> forbiddenList;
        forbiddenList.reserve(forbiddenDirectories.size());
        for (auto&& forbDir : forbiddenDirectories) {
            forbiddenList.push_back(fmt::format("({0} is not null AND {0} like {1})", searchColumnMapper->mapQuoted(SearchColumn::Location), quote(forbDir + WILDCARD)));
        }
        searchSQL.append(fmt::format(" AND (NOT (({0} & {1}) = {1} AND ({2})) OR ({0} & {1}) != {1})", searchColumnMapper->mapQuoted(SearchColumn::ObjectType), OBJECT_TYPE_ITEM, fmt::join(forbiddenList, " OR ")));
    }
    log_debug("Search query resolves to SQL [\n{}\n]", searchSQL);

    bool rootContainer = param.getContainerID() == 0;

    if (countMatches) {
        std::string countSQL;
        if (rootContainer) {
            // Use faster, non-recursive search for root container
            countSQL = fmt::format("SELECT COUNT(DISTINCT {}) FROM {} WHERE {}", searchColumnMapper->mapQuoted(UPNP_SEARCH_ID), coreSQL, searchSQL);
        } else {
            // Use recursive container search
            const std::string countSelect = fmt::format("COUNT(DISTINCT {})", searchColumnMapper->mapQuoted(UPNP_SEARCH_ID));
            countSQL = fmt::format(sql_search_container_query_format, param.getContainerID(), countSelect);
            countSQL += fmt::format(" {} WHERE {}", sql.second, searchSQL);
        }

        log_debug("Search count resolves to SQL [\n{}\n]", countSQL);
        beginTransaction("search");
        auto sqlResult = select(countSQL);
        commit("search");

        auto countRow = sqlResult->nextRow();
        if (countRow) {
            param.setTotalMatches(countRow->col_int(0, 0));
        }
    }

    std::string addColumns;
    std::string addJoin;
    SortParser sortParser(searchColumnMapper, playstatusColumnMapper, metaColumnMapper, param.getSortCriteria());
    const auto defaultColumn = searchColumnMapper->mapQuoted(sortKeyEnabled ? SearchColumn::SortKey : SearchColumn::DcTitle);
    auto orderBy = fmt::format(" ORDER BY {}", sortParser.parse(addColumns, addJoin, defaultColumn, searchTextOrder));

    auto startingIndex = param.getStartingIndex();
    auto requestedCount = param.getRequestedCount();
    auto limitCode = [&]() {
        if (startingIndex > 0 && requestedCount > 0) {
            return fmt::format(" LIMIT {} OFFSET {}", requestedCount, startingIndex);
        } else if (startingIndex > 0) {
            return fmt::format(" LIMIT ~0 OFFSET {}", startingIndex);
        } else if (requestedCount > 0) {
            return fmt::format(" LIMIT {}", requestedCount);
        }
        return std::string();
    };

    std::string limit = limitCode();
    log_vdebug("limitCode {}", limit);

    std::string retrievalSQL;
    if (rootContainer) {
        // Use faster, non-recursive search for root container
        retrievalSQL = fmt::format("SELECT DISTINCT {} {} FROM {} {} WHERE {}{}{}", sql_search_columns, addColumns, coreSQL, addJoin, searchSQL, orderBy, limit);
    } else {
        // Use recursive container search
        const std::string retrievalSelect = fmt::format("DISTINCT {} {}", sql_search_columns, addColumns);
        retrievalSQL = fmt::format(sql_search_container_query_format, param.getContainerID(), retrievalSelect);
        retrievalSQL += fmt::format(" {} {} WHERE {}{}{}", addJoin, sql.second, searchSQL, orderBy, limit);
    }

    log_debug("Search statement resolves to SQL [\n{}\n]", retrievalSQL);
    beginTransaction("search 2");
    auto sqlResult = select(retrievalSQL);
    commit("search 2");

    std::vector<std::shared_ptr<CdsObject>> result;
    std::unordered_set<int> removed;
    const auto selected = sqlResult->getNumRows();
    result.reserve(selected);
    std::unique_ptr<SQLRow> row;
    while ((row = sqlResult->nextRow())) {
        auto obj = createObjectFromSearchRow(param.getGroup(), row);
        if (obj)
            result.push_back(std::move(obj));
        else
            removed.insert(std::stoi(getCol(row, SearchColumn::Id)));
    }

    // A concurrent deletion can shorten a full page without making it the last page.
    if (countMatches && !removed.empty())
        param.setTotalMatches(std::max(0, param.getTotalMatches() - static_cast<int>(removed.size())));
    if (static_cast<long long>(selected) < requestedCount) {
        param.setTotalMatches(startingIndex + result.size()); // make sure we do not report too many hits
    }

    return result;
}

std::map<int, int> SQLDatabase::getChildCounts(
    const std::vector<int>& contId,
    bool containers,
    bool items,
    bool hideFsRoot)
{
    std::map<int, int> result;
    if (!containers && !items)
        return result;

    if (contId.empty())
        return result;

    auto where = std::vector {
        fmt::format("{} IN ({})", browseColumnMapper->mapQuoted(BrowseColumn::ParentId, true), fmt::join(contId, ","))
    };
    if (containers && !items)
        where.push_back(browseColumnMapper->getClause(BrowseColumn::ObjectType, OBJECT_TYPE_CONTAINER, true));
    else if (items && !containers)
        where.push_back(fmt::format("({0} & {1}) = {1}", browseColumnMapper->mapQuoted(BrowseColumn::ObjectType, true), OBJECT_TYPE_ITEM));
    if (hideFsRoot && std::find(contId.begin(), contId.end(), CDS_ID_ROOT) != contId.end()) {
        where.push_back(fmt::format("{} != {:d}", browseColumnMapper->mapQuoted(BrowseColumn::Id, true), CDS_ID_FS_ROOT));
    }

    beginTransaction("getChildCounts");
    auto res = select(fmt::format("SELECT {0}, COUNT(*) FROM {1} WHERE {2} GROUP BY {0} ORDER BY {0}",
        browseColumnMapper->mapQuoted(BrowseColumn::ParentId, true),
        browseColumnMapper->getTableName(),
        fmt::join(where, " AND ")));
    commit("getChildCounts");

    if (res) {
        std::unique_ptr<SQLRow> row;
        while ((row = res->nextRow())) {
            result.emplace_hint(result.end(), row->col_int(0, INVALID_OBJECT_ID), row->col_int(1, 0));
        }
    }
    return result;
}

std::vector<std::string> SQLDatabase::getMimeTypes()
{
    beginTransaction("getMimeTypes");
    auto res = select(fmt::format("SELECT DISTINCT {0} FROM {1} WHERE {0} IS NOT NULL ORDER BY {0}",
        browseColumnMapper->mapQuoted(BrowseColumn::MimeType, true),
        browseColumnMapper->getTableName()));
    commit("getMimeTypes");

    if (!res)
        throw DatabaseException(fmt::format("error selecting from {}", CDS_OBJECT_TABLE), LINE_MESSAGE);

    std::vector<std::string> arr;
    arr.reserve(res->getNumRows());
    std::unique_ptr<SQLRow> row;
    while ((row = res->nextRow())) {
        arr.push_back(row->col(0));
    }

    return arr;
}

std::map<std::string, std::shared_ptr<CdsContainer>> SQLDatabase::getShortcuts()
{
    auto srcParam = SearchParam(fmt::to_string(CDS_ID_ROOT),
        fmt::format("{} != \"\"", MetaEnumMapper::getMetaFieldName(MetadataFields::M_UPNP_SHORTCUT)),
        "", 0, 0, false, UNUSED_CLIENT_GROUP, true, false);
    std::map<std::string, std::shared_ptr<CdsContainer>> result;

    // All shortcuts are fetched in one page, so there is no need to count them first.
    auto searchResult = search(srcParam, false);
    log_debug("Shortcut search returned {}", searchResult.size());
    for (auto&& obj : searchResult) {
        if (obj->isContainer()) {
            auto cont = std::static_pointer_cast<CdsContainer>(obj);
            result[cont->getUpnpShortcut()] = cont;
        }
    }
    for (auto&& dynFolder : dynamicContainers) {
        auto shortcut = dynFolder.second->getUpnpShortcut();
        if (!shortcut.empty()) {
            result[shortcut] = dynFolder.second;
        }
    }

    return result;
}

std::shared_ptr<CdsObject> SQLDatabase::findObjectByPath(
    const fs::path& fullpath,
    const std::string& group,
    DbFileType fileType)
{
    std::vector<int> et;
    switch (fileType) {
    case DbFileType::Auto:
    default: {
        std::error_code ec;
        if (isRegularFile(fullpath, ec))
            et.push_back(int(CdsEntryType::File));
        else
            et.push_back(int(CdsEntryType::Directory));
        break;
    }
    case DbFileType::File:
        et.push_back(int(CdsEntryType::File));
        break;
    case DbFileType::Directory:
        et.push_back(int(CdsEntryType::Directory));
        break;
    case DbFileType::Virtual:
        et.push_back(int(CdsEntryType::VirtualContainer));
        break;
    case DbFileType::Any:
        et = std::vector<int> {
            int(CdsEntryType::File),
            int(CdsEntryType::Directory),
            int(CdsEntryType::VirtualContainer),
            int(CdsEntryType::PlaylistContainer),
        };
        break;
    case DbFileType::All:
        et = std::vector<int> {
            int(CdsEntryType::File),
            int(CdsEntryType::Directory),
            int(CdsEntryType::VirtualContainer),
            int(CdsEntryType::ExtraFile),
            int(CdsEntryType::ExtraDirectory),
            int(CdsEntryType::PlaylistContainer),
        };
        break;
    }
    auto where = std::vector {
        browseColumnMapper->getClause(BrowseColumn::LocationHash, quote(stringHash(fullpath.c_str()))),
        browseColumnMapper->getClause(BrowseColumn::Location, quote(fullpath)),
    };
    where.push_back(fmt::format("{} IN ({})", browseColumnMapper->mapQuoted(BrowseColumn::EntryType), fmt::join(et, ",")));

    auto countSQL = fmt::format("SELECT COUNT(*) FROM {} WHERE {}", sql_browse_query, fmt::join(where, " AND "));

    beginTransaction("countFind");
    auto sqlResult = select(countSQL);
    commit("countFind");

    auto countRow = sqlResult->nextRow();
    if (countRow && countRow->col_int(0, 0) > 1) {
        where.push_back(fmt::format("{} IS NULL", browseColumnMapper->mapQuoted(BrowseColumn::RefId)));
    }

    auto findSql = fmt::format("SELECT {} FROM {} WHERE {} LIMIT 1", sql_browse_columns, sql_browse_query, fmt::join(where, " AND "));

    beginTransaction("findObjectByPath");
    auto res = select(findSql);
    log_debug("{} -> res={} ({})", findSql, !!res, res ? res->getNumRows() : -1);
    if (!res) {
        commit("findObjectByPath");
        throw DatabaseException(fmt::format("error while doing select: {}", findSql), LINE_MESSAGE);
    }
    auto row = res->nextRow();
    if (row) {
        auto result = createObjectFromRow(group, row);
        commit("findObjectByPath");
        return result;
    }

    commit("findObjectByPath");
    return nullptr;
}

int SQLDatabase::ensurePathExistence(const fs::path& path, int* changedContainer)
{
    if (changedContainer)
        *changedContainer = INVALID_OBJECT_ID;

    if (path == std::string(1, DIR_SEPARATOR))
        return CDS_ID_FS_ROOT;

    auto obj = findObjectByPath(path, UNUSED_CLIENT_GROUP, DbFileType::Directory);
    if (obj)
        return obj->getID();

    int parentID = ensurePathExistence(path.parent_path(), changedContainer);

    if (changedContainer && *changedContainer == INVALID_OBJECT_ID)
        *changedContainer = parentID;

    std::vector<std::pair<std::string, std::string>> itemMetadata;
    itemMetadata.emplace_back(MetaEnumMapper::getMetaFieldName(MetadataFields::M_DATE), grbLocaltime(toSeconds(fs::last_write_time(path))));

    auto f2i = converterManager->f2i();
    auto [mval, err] = f2i->convert(path.filename());
    if (!err.empty()) {
        log_warning("{}: {}", path.filename().string(), err);
    }
    return createContainer(parentID, mval, "", path, CdsObject::getFlag(ObjectFlag::Restricted), false, "", INVALID_OBJECT_ID, ObjectSource::Import, itemMetadata);
}

int SQLDatabase::createContainer(
    int parentID,
    const std::string& name,
    const std::string& sortKey,
    const std::string& virtualPath,
    int flags,
    bool isVirtual,
    const std::string& upnpClass,
    int refID,
    ObjectSource source,
    const std::vector<std::pair<std::string, std::string>>& itemMetadata,
    const std::vector<std::shared_ptr<CdsResource>>& itemResources)
{
    log_debug("Creating Container: parent: {}, name: '{}', path '{}', flags: {}, isVirt: {}, upnpClass: '{}', refId: {}",
        parentID, name, virtualPath, flags, isVirtual, upnpClass, refID);
    if (refID > CDS_ID_ROOT) {
        auto refObj = loadObject(refID);
        if (!refObj)
            throw DatabaseException("tried to create container with refID set, but refID doesn't point to an existing object", LINE_MESSAGE);
    }

    auto dict = std::map<BrowseColumn, std::string> {
        { BrowseColumn::ParentId, fmt::to_string(parentID) },
        { BrowseColumn::ObjectType, fmt::to_string(OBJECT_TYPE_CONTAINER) },
        { BrowseColumn::Flags, fmt::to_string(flags) },
        { BrowseColumn::UpnpClass, !upnpClass.empty() ? quote(upnpClass) : quote(UPNP_CLASS_CONTAINER) },
        { BrowseColumn::DcTitle, quote(name) },
        { BrowseColumn::SortKey, quote(sortKey.empty() ? name : sortKey) },
        { BrowseColumn::Location, quote(virtualPath) },
        { BrowseColumn::LocationHash, quote(stringHash(virtualPath)) },
        { BrowseColumn::Source, quote(int(source)) },
        { BrowseColumn::EntryType, quote(int(isVirtual ? CdsEntryType::VirtualContainer : CdsEntryType::Directory)) },
        { BrowseColumn::RefId, (refID > CDS_ID_ROOT) ? quote(refID) : SQL_NULL },
    };
    beginTransaction("createContainer");
    Object2Table ot(std::move(dict), Operation::Insert, browseColumnMapper);
    int newId = exec(ot.sqlForInsert(nullptr), browseColumnMapper->mapQuoted(BrowseColumn::Id, true)); // get last id#
    log_debug("Created object row, id: {}", newId);

    const std::string newIdStr = quote(newId);
    if (!itemMetadata.empty()) {
        std::vector<std::map<MetadataColumn, std::string>> multiDict;
        multiDict.reserve(itemMetadata.size());
        for (auto&& [key, val] : itemMetadata) {
            auto mDict = std::map<MetadataColumn, std::string> {
                { MetadataColumn::ItemId, newIdStr },
                { MetadataColumn::PropertyName, quote(key) },
                { MetadataColumn::PropertyValue, quote(val) },
            };
            multiDict.push_back(std::move(mDict));
        }
        Metadata2Table mt(std::move(multiDict), metaColumnMapper);
        execOnTable(METADATA_TABLE, mt.sqlForMultiInsert(nullptr), newId);
        log_debug("Wrote metadata for cds_object {}", newId);
    }

    if (!itemResources.empty()) {
        int resId = 0;
        for (auto&& resource : itemResources) {
            auto rDict = std::map<ResourceColumn, std::string> {
                { ResourceColumn::ItemId, quote(newId) },
                { ResourceColumn::ResId, quote(resId) },
                { ResourceColumn::HandlerType, quote(to_underlying(resource->getHandlerType())) },
                { ResourceColumn::Purpose, quote(to_underlying(resource->getPurpose())) },
            };
            auto&& options = resource->getOptions();
            if (!options.empty()) {
                rDict[ResourceColumn::Options] = quote(URLUtils::dictEncode(options));
            }
            auto&& parameters = resource->getParameters();
            if (!parameters.empty()) {
                rDict[ResourceColumn::Parameters] = quote(URLUtils::dictEncode(parameters));
            }
            std::map<ResourceAttribute, std::string> rAttr;
            for (auto&& [key, val] : resource->getAttributes()) {
                rAttr[key] = quote(val);
            }
            Resource2Table rt(std::move(rDict), std::move(rAttr), Operation::Insert, resColumnMapper);
            execOnTable(RESOURCE_TABLE, rt.sqlForInsert(nullptr), newId);
            resId++;
        }
        log_debug("Wrote resources for cds_object {}", newId);
    }
    commit("createContainer");

    return newId;
}

void SQLDatabase::deleteAll(std::string_view tableName)
{
    del(tableName, "", {});
}

void SQLDatabase::deleteRows(std::string_view tableName, const std::string& key, const std::vector<int>& values)
{
    del(tableName, fmt::format("{} IN ({})", identifier(key), fmt::join(values, ",")), values);
}

fs::path SQLDatabase::buildContainerPath(int parentID, const std::string& title)
{
    if (parentID == CDS_ID_ROOT)
        return title;

    beginTransaction("buildContainerPath");
    auto res = select(fmt::format("SELECT {}, {} FROM {} WHERE {} LIMIT 1",
        browseColumnMapper->mapQuoted(BrowseColumn::Location, true),
        browseColumnMapper->mapQuoted(BrowseColumn::EntryType, true),
        browseColumnMapper->getTableName(),
        browseColumnMapper->getClause(BrowseColumn::Id, parentID, true)));
    commit("buildContainerPath");
    if (!res)
        return {};

    auto row = res->nextRow();
    if (!row)
        return {};

    if (CdsEntryType(row->col_int(1, int(CdsEntryType::Unset))) != CdsEntryType::VirtualContainer)
        throw DatabaseException("Tried to build a virtual container path with an non-virtual parentID", LINE_MESSAGE);
    fs::path path = fmt::format("{}{}{}", row->col(0), VIRTUAL_CONTAINER_SEPARATOR, title);

    return path.relative_path();
}

bool SQLDatabase::addContainer(
    int parentContainerId,
    std::string virtualPath,
    const std::shared_ptr<CdsContainer>& cont,
    int* containerID)
{
    log_debug("Adding container for path: {}, lastRefId: {}, containerId: {}", virtualPath.c_str(), cont->getRefID(), containerID ? *containerID : -999);

    if (parentContainerId == INVALID_OBJECT_ID) {
        *containerID = INVALID_OBJECT_ID;
        return false;
    }

    reduceString(virtualPath, VIRTUAL_CONTAINER_SEPARATOR);
    if (virtualPath == std::string(1, VIRTUAL_CONTAINER_SEPARATOR)) {
        *containerID = CDS_ID_ROOT;
        return false;
    }

    beginTransaction("addContainer");
    auto where = std::vector {
        browseColumnMapper->getClause(BrowseColumn::EntryType, quote(int(cont->getEntryType())), true),
        browseColumnMapper->getClause(BrowseColumn::Location, quote(virtualPath), true),
        browseColumnMapper->getClause(BrowseColumn::LocationHash, quote(stringHash(virtualPath)), true),
    };
    auto res = select(fmt::format("SELECT {} FROM {} WHERE {} LIMIT 1",
        browseColumnMapper->mapQuoted(BrowseColumn::Id, true),
        browseColumnMapper->getTableName(),
        fmt::join(where, " AND ")));
    if (res) {
        auto row = res->nextRow();
        if (row) {
            if (containerID) {
                *containerID = row->col_int(0, INVALID_OBJECT_ID);
                log_debug("Found container for path: {}, lastRefId: {} -> containerId: {}", virtualPath.c_str(), cont->getRefID(), *containerID);
            }
            commit("addContainer");
            return false;
        }
    }
    commit("addContainer");

    if (cont->getMetaData(MetadataFields::M_DATE).empty())
        cont->addMetaData(MetadataFields::M_DATE, grbLocaltime(cont->getMTime()));

    *containerID = createContainer(parentContainerId,
        cont->getTitle(), cont->getSortKey(), virtualPath, cont->getFlags(), cont->isVirtual(), cont->getClass(),
        cont->hasFlag(ObjectFlag::PlaylistReference) ? cont->getRefID() : INVALID_OBJECT_ID,
        cont->getSource(), cont->getMetaData(), cont->getResources());
    return true;
}

template <typename Column>
std::shared_ptr<CdsObject> SQLDatabase::createObjectFromColumns(const SQLRow& row)
{
    auto entryType = CdsEntryType(std::stoi(getCol(&row, Column::EntryType)));
    auto obj = CdsObject::createObject(entryType);

    obj->setID(std::stoi(getCol(&row, Column::Id)));
    obj->setRefID(stoiString(getCol(&row, Column::RefId)));
    obj->setParentID(std::stoi(getCol(&row, Column::ParentId)));
    obj->setTitle(getCol(&row, Column::DcTitle));
    obj->setSortKey(getCol(&row, Column::SortKey));
    obj->setFlags(std::stoi(getCol(&row, Column::Flags)));
    obj->setSource(ObjectSource(std::stoi(getCol(&row, Column::Source))));
    obj->setEntryType(entryType);
    obj->setMTime(std::chrono::seconds(stoulString(getCol(&row, Column::LastModified))));
    obj->setUTime(std::chrono::seconds(stoulString(getCol(&row, Column::LastUpdated))));
    return obj;
}

bool SQLDatabase::loadObjectResources(const std::shared_ptr<CdsObject>& obj)
{
    const auto readResources = [this, &obj] {
        auto resources = retrieveResourcesForObject(obj->getID());
        if (resources.empty() && obj->getRefID() != CDS_ID_ROOT)
            resources = retrieveResourcesForObject(obj->getRefID());
        return resources;
    };
    auto resources = readResources();
    if (resources.empty()) {
        if (!obj->isItem())
            return true;
        // A new row can already be visible while its resources are being written.
        // Only a miss needs to wait for the writer and retry the lookup.
        AutoLock lock(objectWriteMutex);
        resources = readResources();
    }
    if (resources.empty()) {
        // Browse and Search fetch resources after selecting the matching rows.
        // A concurrent removal can delete the item between those two reads.
        const auto row = select(fmt::format(SQL_ROW_EXISTS,
            browseColumnMapper->getTableName(),
            browseColumnMapper->getClause(BrowseColumn::Id, obj->getID(), true)));
        const bool removed = row && row->getNumRows() == 0;
        if (removed)
            return false;
        throw DatabaseException(fmt::format("Media item {} ({}) has no resource", obj->getID(), obj->getTitle()), LINE_MESSAGE);
    }
    obj->setResources(std::move(resources));
    return true;
}

std::shared_ptr<CdsObject> SQLDatabase::createObjectFromRow(
    const std::string& group,
    const std::unique_ptr<SQLRow>& row)
{
    auto obj = createObjectFromColumns<BrowseColumn>(*row);
    const auto entryType = obj->getEntryType();
    int objectType = std::stoi(getCol(row, BrowseColumn::ObjectType));
    obj->setClass(fallbackString(getCol(row, BrowseColumn::UpnpClass), getCol(row, BrowseColumn::RefUpnpClass)));

    // handle metadata
    auto metaData = retrieveMetaDataForObject(obj->getID());
    if (!metaData.empty()) {
        obj->setMetaData(std::move(metaData));
    } else if (obj->getRefID() != CDS_ID_ROOT) {
        metaData = retrieveMetaDataForObject(obj->getRefID());
        if (!metaData.empty())
            obj->setMetaData(std::move(metaData));
    }

    // handle aux data
    std::string auxdataStr = fallbackString(getCol(row, BrowseColumn::Auxdata), getCol(row, BrowseColumn::RefAuxdata));
    std::map<std::string, std::string> aux = URLUtils::dictDecode(auxdataStr);
    obj->setAuxData(aux);

    const bool available = loadObjectResources(obj);
    if (!available)
        return {};

    obj->setVirtual(entryType == CdsEntryType::VirtualContainer || entryType == CdsEntryType::VirtualItem || entryType == CdsEntryType::ExternalUrl);

    bool matchedType = false;

    obj->setLocation(fallbackString(getCol(row, BrowseColumn::Location), getCol(row, BrowseColumn::RefLocation)), entryType);
    if (obj->isContainer()) {
        // set container properties
        auto cont = std::static_pointer_cast<CdsContainer>(obj);
        cont->setUpdateID(std::stoi(getCol(row, BrowseColumn::UpdateId)));
        auto location = getCol(row, BrowseColumn::Location);
        cont->setLocation(location, entryType);

        std::string autoscanPersistent = getCol(row, BrowseColumn::AsPersistent);
        if (!autoscanPersistent.empty()) {
            if (remapBool(autoscanPersistent))
                cont->setAutoscanType(AutoscanType::Config);
            else
                cont->setAutoscanType(AutoscanType::Ui);
        } else
            cont->setAutoscanType(AutoscanType::None);
        matchedType = true;
    } else if (obj->isItem()) {
        // set item properties
        auto item = std::static_pointer_cast<CdsItem>(obj);
        item->setMimeType(fallbackString(getCol(row, BrowseColumn::MimeType), getCol(row, BrowseColumn::RefMimeType)));
        if (obj->isPureItem()) {
            if (!obj->isVirtual())
                item->setLocation(getCol(row, BrowseColumn::Location), entryType);
            else
                item->setLocation(getCol(row, BrowseColumn::RefLocation), entryType);
        }

        item->setTrackNumber(stoiString(getCol(row, BrowseColumn::TrackNumber)));
        item->setPartNumber(stoiString(getCol(row, BrowseColumn::PartNumber)));

        if (!getCol(row, BrowseColumn::RefServiceId).empty())
            item->setServiceID(getCol(row, BrowseColumn::RefServiceId));
        else
            item->setServiceID(getCol(row, BrowseColumn::ServiceId));

        if (!group.empty()) {
            auto playStatus = getPlayStatus(group, obj->getID());
            if (playStatus)
                item->setPlayStatus(playStatus);
        }
        matchedType = true;
    }

    if (!matchedType) {
        throw DatabaseException(fmt::format("Unknown object type: {}", objectType), LINE_MESSAGE);
    }

    return obj;
}

std::shared_ptr<CdsObject> SQLDatabase::createObjectFromSearchRow(const std::string& group, const std::unique_ptr<SQLRow>& row)
{
    auto obj = createObjectFromColumns<SearchColumn>(*row);
    const auto entryType = obj->getEntryType();
    int objectType = std::stoi(getCol(row, SearchColumn::ObjectType));
    obj->setClass(getCol(row, SearchColumn::UpnpClass));

    // handle metadata
    auto metaData = retrieveMetaDataForObject(obj->getID());
    if (!metaData.empty())
        obj->setMetaData(std::move(metaData));

    const bool available = loadObjectResources(obj);
    if (!available)
        return {};

    obj->setLocation(getCol(row, SearchColumn::Location), entryType);
    if (obj->isItem()) {
        // set item properties
        auto item = std::static_pointer_cast<CdsItem>(obj);
        item->setMimeType(getCol(row, SearchColumn::MimeType));

        item->setPartNumber(stoiString(getCol(row, SearchColumn::PartNumber)));
        item->setTrackNumber(stoiString(getCol(row, SearchColumn::TrackNumber)));

        auto playStatus = getPlayStatus(group, obj->getID());
        if (playStatus)
            item->setPlayStatus(playStatus);
    } else if (!obj->isContainer()) {
        throw DatabaseException(fmt::format("Unknown object type: {}", objectType), LINE_MESSAGE);
    }

    return obj;
}

std::shared_ptr<SQLResult> SQLDatabase::selectMetaData(int objectId)
{
    return select(fmt::format("{} FROM {} WHERE {} ORDER BY {}", sql_meta_query, metaColumnMapper->getTableName(),
        metaColumnMapper->getClause(MetadataColumn::ItemId, objectId, true), metaColumnMapper->mapQuoted(MetadataColumn::Id, true)));
}

std::vector<std::pair<std::string, std::string>> SQLDatabase::retrieveMetaDataForObject(int objectId)
{
    auto res = selectMetaData(objectId);
    if (!res)
        return {};

    std::vector<std::pair<std::string, std::string>> metaData;
    metaData.reserve(res->getNumRows());

    std::unique_ptr<SQLRow> row;
    while ((row = res->nextRow())) {
        metaData.emplace_back(getCol(row, MetadataColumn::PropertyName), getCol(row, MetadataColumn::PropertyValue));
    }
    return metaData;
}

long long SQLDatabase::getFileStats(const StatsParam& stats)
{
    auto where = std::vector {
        fmt::format("{} != {:d}", searchColumnMapper->mapQuoted(SearchColumn::ObjectType), OBJECT_TYPE_CONTAINER),
    };
    if (!stats.getMimeType().empty()) {
        where.push_back(fmt::format("{} LIKE {}", searchColumnMapper->mapQuoted(SearchColumn::MimeType), quote(fmt::format("{}" WILDCARD, stats.getMimeType()))));
    }
    if (!stats.getUpnpClass().empty()) {
        where.push_back(fmt::format("{} LIKE {}", searchColumnMapper->mapQuoted(SearchColumn::UpnpClass), quote(fmt::format("{}" WILDCARD, stats.getUpnpClass()))));
    }
    auto fileTypes = (stats.getVirtual())
        ? std::vector<int> { int(CdsEntryType::VirtualContainer), int(CdsEntryType::VirtualItem), int(CdsEntryType::ExternalUrl) }
        : std::vector<int> { int(CdsEntryType::File), int(CdsEntryType::Directory) };
    where.push_back(fmt::format("{} IN ({})", searchColumnMapper->mapQuoted(SearchColumn::EntryType), fmt::join(fileTypes, ",")));

    std::string mode;
    std::string join;
    switch (stats.getMode()) {
    case StatsParam::StatsMode::Count:
        mode = "COUNT(*)";
        break;
    case StatsParam::StatsMode::Size: {
        join = fmt::format("LEFT JOIN {} ON {} = {}", resourceColumnMapper->tableQuoted(), searchColumnMapper->mapQuoted(UPNP_SEARCH_ID), resourceColumnMapper->mapQuoted(UPNP_SEARCH_ID));
        mode = fmt::format("SUM({}.{})", resourceColumnMapper->getAlias(), identifier("size")); // size is a ResourceAttribute converted to a column
        break;
    }
    }
    auto query = fmt::format("SELECT {} FROM {} {} WHERE {}", mode, searchColumnMapper->tableQuoted(), join, fmt::join(where, " AND "));
    log_debug(query);
    auto res = select(query);
    std::unique_ptr<SQLRow> row;
    if (res && (row = res->nextRow())) {
        log_debug("-> {}", row->col(0));
        return row->col_long(0, 0);
    }
    return 0;
}

std::map<std::string, long long> SQLDatabase::getGroupStats(const StatsParam& stats)
{
    auto where = std::vector {
        fmt::format("{} != {:d}", searchColumnMapper->mapQuoted(SearchColumn::ObjectType), OBJECT_TYPE_CONTAINER),
    };
    if (!stats.getMimeType().empty()) {
        where.push_back(fmt::format("{} LIKE {}", searchColumnMapper->mapQuoted(SearchColumn::MimeType), quote(fmt::format("{}" WILDCARD, stats.getMimeType()))));
    }
    if (!stats.getUpnpClass().empty()) {
        where.push_back(fmt::format("{} LIKE {}", searchColumnMapper->mapQuoted(SearchColumn::UpnpClass), quote(fmt::format("{}" WILDCARD, stats.getUpnpClass()))));
    }
    auto fileTypes = (stats.getVirtual())
        ? std::vector<int> { int(CdsEntryType::VirtualContainer), int(CdsEntryType::VirtualItem), int(CdsEntryType::ExternalUrl) }
        : std::vector<int> { int(CdsEntryType::File), int(CdsEntryType::Directory) };
    where.push_back(fmt::format("{} IN ({})", searchColumnMapper->mapQuoted(SearchColumn::EntryType), fmt::join(fileTypes, ",")));

    std::string mode;
    std::string join;
    switch (stats.getMode()) {
    case StatsParam::StatsMode::Count:
        mode = "COUNT(*)";
        break;
    case StatsParam::StatsMode::Size: {
        join = fmt::format("LEFT JOIN {} ON {} = {}", resourceColumnMapper->tableQuoted(), searchColumnMapper->mapQuoted(UPNP_SEARCH_ID), resourceColumnMapper->mapQuoted(UPNP_SEARCH_ID));
        mode = fmt::format("SUM({}.{})", resourceColumnMapper->getAlias(), identifier("size"));
        break;
    }
    }
    auto query = fmt::format("SELECT {}, {} FROM {}{} WHERE {} GROUP BY {}", searchColumnMapper->mapQuoted(SearchColumn::UpnpClass), mode, searchColumnMapper->tableQuoted(), join, fmt::join(where, " AND "), searchColumnMapper->mapQuoted(SearchColumn::UpnpClass));
    log_debug(query);
    auto res = select(query);
    std::unique_ptr<SQLRow> row;
    std::map<std::string, long long> result;
    if (res) {
        while ((row = res->nextRow())) {
            log_debug("-> {}={}", row->col(0), row->col_long(1, 0));
            result[row->col(0)] = row->col_long(1, 0);
        }
    }
    return result;
}

std::string SQLDatabase::incrementUpdateIDs(const std::unordered_set<int>& ids)
{
    if (ids.empty())
        return {};

    beginTransaction("incrementUpdateIDs");

    exec(fmt::format("UPDATE {0} SET {1} = {1} + 1 WHERE {2} IN ({3})",
        browseColumnMapper->getTableName(),
        browseColumnMapper->mapQuoted(BrowseColumn::UpdateId, true),
        browseColumnMapper->mapQuoted(BrowseColumn::Id, true), fmt::join(ids, ",")));

    auto res = select(fmt::format("SELECT {0}, {1} FROM {2} WHERE {0} IN ({3})",
        browseColumnMapper->mapQuoted(BrowseColumn::Id, true),
        browseColumnMapper->mapQuoted(BrowseColumn::UpdateId, true),
        browseColumnMapper->getTableName(),
        fmt::join(ids, ",")));
    if (!res) {
        rollback("incrementUpdateIDs 2");
        throw DatabaseException("Error while fetching update ids", LINE_MESSAGE);
    }
    commit("incrementUpdateIDs 2");

    std::unique_ptr<SQLRow> row;
    std::vector<std::string> rows;
    rows.reserve(res->getNumRows());
    while ((row = res->nextRow())) {
        rows.push_back(fmt::format("{},{}", row->col(0), row->col(1)));
    }

    if (rows.empty())
        return {};

    return fmt::format("{}", fmt::join(rows, ","));
}

std::size_t SQLDatabase::getObjects(
    int parentID,
    bool withoutContainer,
    std::unordered_set<int>& ret,
    bool full,
    int refID)
{
    auto where = std::vector {
        browseColumnMapper->getClause(BrowseColumn::ParentId, parentID, true),
    };
    if (refID > INVALID_OBJECT_ID) {
        where.push_back(browseColumnMapper->getClause(BrowseColumn::RefId, refID, true));
    } else {
        where.push_back(fmt::format("{} IN ({},{})", browseColumnMapper->mapQuoted(BrowseColumn::EntryType, true), int(CdsEntryType::File), int(CdsEntryType::Directory)));
    }
    auto getSql = fmt::format("SELECT {}, {} FROM {} WHERE {}",
        browseColumnMapper->mapQuoted(BrowseColumn::Id, true),
        browseColumnMapper->mapQuoted(BrowseColumn::ObjectType, true),
        browseColumnMapper->getTableName(),
        fmt::join(where, " AND "));
    auto res = select(getSql);
    if (!res)
        throw DatabaseException(fmt::format("error selecting from {}", browseColumnMapper->getTableName()), LINE_MESSAGE);

    if (res->getNumRows() == 0)
        return 0;

    std::unique_ptr<SQLRow> row;
    while ((row = res->nextRow())) {
        auto id = row->col_int(0, INVALID_OBJECT_ID);
        if ((!withoutContainer && !full) || row->col_int(1, OBJECT_TYPE_CONTAINER) != OBJECT_TYPE_CONTAINER)
            ret.insert(id);
        else if (!withoutContainer && full) {
            ret.insert(id);
            getObjects(id, withoutContainer, ret, full, refID);
        }
    }
    log_debug("found {} child objects of {}", ret.size(), parentID);
    return ret.size();
}

std::vector<int> SQLDatabase::getRefObjects(
    int objectId,
    CdsEntryType entryType)
{
    auto getSql = fmt::format("SELECT {}, {} FROM {} WHERE {} AND {} = {}",
        browseColumnMapper->mapQuoted(BrowseColumn::Id, true),
        browseColumnMapper->mapQuoted(BrowseColumn::LastUpdated, true),
        browseColumnMapper->getTableName(),
        browseColumnMapper->getClause(BrowseColumn::RefId, objectId, true),
        browseColumnMapper->mapQuoted(BrowseColumn::EntryType, true), int(entryType));

    auto res = select(getSql);
    if (!res)
        throw DatabaseException(fmt::format("error selecting from {}", browseColumnMapper->getTableName()), LINE_MESSAGE);

    std::vector<int> result;
    if (res->getNumRows() == 0)
        return result;

    std::unique_ptr<SQLRow> row;
    while ((row = res->nextRow())) {
        result.emplace_back(row->col_int(0, INVALID_OBJECT_ID));
    }
    return result;
}

std::string SQLDatabase::getUnreferencedQuery(const std::string& table)
{
    auto colId = browseColumnMapper->mapQuoted(BrowseColumn::Id, true);
    auto colRefId = browseColumnMapper->mapQuoted(BrowseColumn::RefId, true);
    return fmt::format("SELECT {} FROM {} WHERE {} IS NOT NULL AND {} NOT IN (SELECT {} FROM {})", colId, table, colRefId, colRefId, colId, table);
}

std::unordered_set<int> SQLDatabase::getUnreferencedObjects()
{
    auto table = browseColumnMapper->getTableName();
    auto getSql = getUnreferencedQuery(table);
    log_debug("getSql {}", getSql);
    auto res = select(getSql);
    if (!res)
        throw DatabaseException(fmt::format("error selecting from {}", table), LINE_MESSAGE);

    std::unordered_set<int> ret;
    if (res->getNumRows() == 0)
        return ret;

    std::unique_ptr<SQLRow> row;
    while ((row = res->nextRow())) {
        ret.insert(row->col_int(0, INVALID_OBJECT_ID));
    }
    return ret;
}

std::unique_ptr<Database::ChangedContainers> SQLDatabase::removeObjects(const std::unordered_set<int>& list, bool all)
{
    std::size_t count = list.size();
    if (count == 0)
        return nullptr;

    auto it = std::find_if(list.begin(), list.end(), IS_FORBIDDEN_CDS_ID);
    if (it != list.end()) {
        throw DatabaseException(fmt::format("Tried to delete a forbidden ID ({})", *it), LINE_MESSAGE);
    }

    auto res = select(fmt::format("SELECT {0}, {1} FROM {2} WHERE {0} IN ({3})",
        browseColumnMapper->mapQuoted(BrowseColumn::Id, true),
        browseColumnMapper->mapQuoted(BrowseColumn::ObjectType, true),
        browseColumnMapper->getTableName(),
        fmt::join(list, ",")));
    if (!res)
        throw DatabaseException(fmt::format("error selecting from {}", CDS_OBJECT_TABLE), LINE_MESSAGE);

    std::vector<std::int32_t> items;
    std::vector<std::int32_t> containers;
    std::unique_ptr<SQLRow> row;
    while ((row = res->nextRow())) {
        const std::int32_t objectID = row->col_int(0, INVALID_OBJECT_ID);
        const int objectType = row->col_int(1, 0);
        if (IS_CDS_CONTAINER(objectType))
            containers.push_back(objectID);
        else
            items.push_back(objectID);
    }

    auto rr = _recursiveRemove(items, containers, all);
    return _purgeEmptyContainers(rr);
}

void SQLDatabase::_removeObjects(const std::vector<std::int32_t>& objectIDs)
{
    auto sel = fmt::format("SELECT {}, {}, {} FROM {} JOIN {} ON {} = {} WHERE {} IN ({})",
        asColumnMapper->mapQuoted(ASColumn::Id),
        asColumnMapper->mapQuoted(ASColumn::Persistent),
        browseColumnMapper->mapQuoted(BrowseColumn::Location),
        asColumnMapper->tableQuoted(),
        browseColumnMapper->tableQuoted(),
        browseColumnMapper->mapQuoted(BrowseColumn::Id),
        asColumnMapper->mapQuoted(ASColumn::ObjId),
        browseColumnMapper->mapQuoted(BrowseColumn::Id),
        fmt::join(objectIDs, ","));
    log_debug("{}", sel);

    beginTransaction("_removeObjects");
    auto res = select(sel);
    if (res) {
        log_debug("relevant autoscans!");
        std::vector<int> deleteAs;
        std::unique_ptr<SQLRow> row;
        while ((row = res->nextRow())) {
            const int colId = row->col_int(0, INVALID_OBJECT_ID); // ASColumn::id
            bool persistent = remapBool(row->col_int(1, 0));
            if (persistent) {
                auto location = row->col(2);
                auto fields = std::map<AutoscanColumn, std::string> {
                    { AutoscanColumn::Id, quote(colId) },
                    { AutoscanColumn::ObjId, SQL_NULL },
                    { AutoscanColumn::Location, quote(location) },
                };
                Autoscan2Table at(fields, Operation::Update, autoscanColumnMapper);
                execOnTable(AUTOSCAN_TABLE, at.sqlForUpdate(nullptr), colId);
            } else {
                deleteAs.push_back(colId);
            }
            log_debug("relevant autoscan: {}; persistent: {}", colId, persistent);
        }

        if (!deleteAs.empty()) {
            deleteRows(AUTOSCAN_TABLE, "id", deleteAs);
            log_debug("deleting autoscans: {}", fmt::to_string(fmt::join(deleteAs, ", ")));
        }
    }

    deleteRows(CDS_OBJECT_TABLE, "id", objectIDs);
    del(RESOURCE_TABLE, fmt::format("{} IN ('{}')", identifier(EnumMapper::getAttributeName(ResourceAttribute::FANART_OBJ_ID)), fmt::join(objectIDs, "','")), objectIDs);
    commit("_removeObjects");
}

std::unique_ptr<Database::ChangedContainers> SQLDatabase::removeObject(int objectID, const fs::path& path, bool all)
{
    auto res = select(fmt::format("SELECT {}, {} FROM {} WHERE {} LIMIT 1",
        browseColumnMapper->mapQuoted(BrowseColumn::ObjectType, true),
        browseColumnMapper->mapQuoted(BrowseColumn::RefId, true),
        browseColumnMapper->getTableName(),
        browseColumnMapper->getClause(BrowseColumn::Id, objectID, true)));
    if (!res)
        return nullptr;

    auto row = res->nextRow();
    if (!row)
        return nullptr;

    const int objectType = row->col_int(0, 0);
    bool isContainer = IS_CDS_CONTAINER(objectType);
    log_vdebug("Removing {} from {}", row->col(2), row->col(3));
    if (all && !isContainer) {
        if (!row->isNullOrEmpty(1)) {
            const int refId = row->col_int(1, INVALID_OBJECT_ID);
            if (!IS_FORBIDDEN_CDS_ID(refId))
                objectID = refId;
        }
    }
    if (IS_FORBIDDEN_CDS_ID(objectID))
        throw DatabaseException(fmt::format("Tried to delete a forbidden ID ({})", objectID), LINE_MESSAGE);
    std::vector<std::int32_t> itemIds;
    std::vector<std::int32_t> containerIds;
    if (isContainer) {
        containerIds.push_back(objectID);
    } else {
        itemIds.push_back(objectID);
    }
    auto changedContainers = _recursiveRemove(itemIds, containerIds, all);
    if (!path.empty())
        del(RESOURCE_TABLE, fmt::format("{} = {}", identifier(EnumMapper::getAttributeName(ResourceAttribute::RESOURCE_FILE)), quote(path.string())), {});
    return _purgeEmptyContainers(changedContainers);
}

Database::ChangedContainers SQLDatabase::_recursiveRemove(
    const std::vector<std::int32_t>& items,
    const std::vector<std::int32_t>& containers,
    bool all)
{
    log_debug("start");

    ChangedContainers changedContainers;

    std::shared_ptr<SQLResult> res;
    std::unique_ptr<SQLRow> row;

    auto itemIds = std::vector(items);
    auto containerIds = std::vector(containers);
    auto parentIds = std::vector(items);
    auto removeIds = std::vector(containers);

    // select statements
    auto parentSql = fmt::format("SELECT DISTINCT {} FROM {} WHERE {} IN",
        browseColumnMapper->mapQuoted(BrowseColumn::ParentId, true),
        browseColumnMapper->getTableName(),
        browseColumnMapper->mapQuoted(BrowseColumn::Id, true));
    auto itemSql = fmt::format("SELECT DISTINCT {}, {} FROM {} WHERE {} IN",
        browseColumnMapper->mapQuoted(BrowseColumn::Id, true),
        browseColumnMapper->mapQuoted(BrowseColumn::ParentId, true),
        browseColumnMapper->getTableName(),
        browseColumnMapper->mapQuoted(BrowseColumn::RefId, true));
    auto containersSql = all //
        ? fmt::format("SELECT DISTINCT {}, {}, {} FROM {} WHERE {} IN",
              browseColumnMapper->mapQuoted(BrowseColumn::Id, true),
              browseColumnMapper->mapQuoted(BrowseColumn::ObjectType, true),
              browseColumnMapper->mapQuoted(BrowseColumn::RefId, true),
              browseColumnMapper->getTableName(),
              browseColumnMapper->mapQuoted(BrowseColumn::ParentId, true)) //
        : fmt::format("SELECT DISTINCT {}, {} FROM {} WHERE {} IN",
              browseColumnMapper->mapQuoted(BrowseColumn::Id, true),
              browseColumnMapper->mapQuoted(BrowseColumn::ObjectType, true),
              browseColumnMapper->getTableName(),
              browseColumnMapper->mapQuoted(BrowseColumn::ParentId, true));

    // collect container for update signals
    if (!containers.empty()) {
        std::copy(containers.begin(), containers.end(), std::back_inserter(parentIds));
        auto sql = fmt::format("{} ({})", parentSql, fmt::join(parentIds, ","));
        res = select(sql);
        if (!res)
            throw DatabaseException(fmt::format("Sql error: {}", sql), LINE_MESSAGE);
        parentIds.clear();
        while ((row = res->nextRow())) {
            changedContainers.ui.push_back(row->col_int(0, INVALID_OBJECT_ID));
        }
    }

    int count = 0;
    while (!itemIds.empty() || !parentIds.empty() || !containerIds.empty()) {
        // collect child entries
        if (!parentIds.empty()) {
            // add ids to remove
            std::copy(parentIds.begin(), parentIds.end(), std::back_inserter(removeIds));
            auto sql = fmt::format("{} ({})", parentSql, fmt::join(parentIds, ","));
            res = select(sql);
            if (!res)
                throw DatabaseException(fmt::format("Sql error: {}", sql), LINE_MESSAGE);
            parentIds.clear();
            while ((row = res->nextRow())) {
                changedContainers.upnp.push_back(row->col_int(0, INVALID_OBJECT_ID));
            }
        }

        // collect entries
        if (!itemIds.empty()) {
            auto sql = fmt::format("{} ({})", itemSql, fmt::join(itemIds, ","));
            res = select(sql);
            if (!res)
                throw DatabaseException(fmt::format("Sql error: {}", sql), LINE_MESSAGE);
            itemIds.clear();
            while ((row = res->nextRow())) {
                removeIds.push_back(row->col_int(0, INVALID_OBJECT_ID));
                changedContainers.upnp.push_back(row->col_int(1, INVALID_OBJECT_ID));
            }
        }

        // collect entries in container
        if (!containerIds.empty()) {
            auto sql = fmt::format("{} ({})", containersSql, fmt::join(containerIds, ","));
            res = select(sql);
            if (!res)
                throw DatabaseException(fmt::format("Sql error: {}", sql), LINE_MESSAGE);
            containerIds.clear();
            while ((row = res->nextRow())) {
                const int objId = row->col_int(0, INVALID_OBJECT_ID);
                const int objType = row->col_int(1, 0);
                if (IS_CDS_CONTAINER(objType)) {
                    containerIds.push_back(objId);
                    removeIds.push_back(objId);
                } else {
                    if (all) {
                        if (!row->isNullOrEmpty(2)) {
                            const std::int32_t refId = row->col_int(2, INVALID_OBJECT_ID);
                            parentIds.push_back(refId);
                            itemIds.push_back(refId);
                            removeIds.push_back(refId);
                        } else {
                            removeIds.push_back(objId);
                            itemIds.push_back(objId);
                        }
                    } else {
                        removeIds.push_back(objId);
                        itemIds.push_back(objId);
                    }
                }
            }
        }

        // remove entries found
        if (removeIds.size() > MAX_REMOVE_SIZE) {
            _removeObjects(removeIds);
            removeIds.clear();
        }

        if (count++ > MAX_REMOVE_RECURSION)
            throw DatabaseException("There seems to be an infinite loop...", LINE_MESSAGE);
    }

    if (!removeIds.empty())
        _removeObjects(removeIds);
    log_debug("end");
    return changedContainers;
}

std::unique_ptr<Database::ChangedContainers> SQLDatabase::_purgeEmptyContainers(const ChangedContainers& maybeEmpty)
{
    log_debug("start upnp: {}; ui: {}", fmt::to_string(fmt::join(maybeEmpty.upnp, ",")), fmt::to_string(fmt::join(maybeEmpty.ui, ",")));
    auto changedContainers = std::make_unique<ChangedContainers>();
    if (maybeEmpty.upnp.empty() && maybeEmpty.ui.empty())
        return changedContainers;

    // Create temporary mapper
    constexpr const char* folAlias = "fol";
    constexpr const char* cldAlias = "cld";
    static const std::map<BrowseColumn, SearchProperty> purgeColMap {
        { BrowseColumn::Id, { folAlias, browseColMap.at(BrowseColumn::Id).field } },
        { BrowseColumn::ParentId, { folAlias, browseColMap.at(BrowseColumn::ParentId).field } },
        { BrowseColumn::ObjectType, { folAlias, browseColMap.at(BrowseColumn::ObjectType).field } },
        { BrowseColumn::Flags, { folAlias, browseColMap.at(BrowseColumn::Flags).field } },
        { BrowseColumn::RefId, { cldAlias, browseColMap.at(BrowseColumn::ParentId).field } }, // use RefId to store cld.parent_id
    };
    static const std::vector<std::pair<std::string, BrowseColumn>> purgeSortMap {};
    auto pcm = EnumColumnMapper<BrowseColumn>(table_quote_begin, table_quote_end, folAlias, CDS_OBJECT_TABLE, purgeSortMap, purgeColMap);

    auto fields = std::vector {
        pcm.mapQuoted(BrowseColumn::Id),
        fmt::format("COUNT({})", pcm.mapQuoted(BrowseColumn::RefId)),
        pcm.mapQuoted(BrowseColumn::ParentId),
        pcm.mapQuoted(BrowseColumn::Flags),
    };
    // prepare select statement
    std::string selectSql = fmt::format("SELECT {0} FROM {1} {2} LEFT JOIN {1} {3} ON {4} = {5} WHERE {6} AND {4}",
        fmt::join(fields, ","),
        pcm.getTableName(),
        folAlias,
        cldAlias,
        pcm.mapQuoted(BrowseColumn::Id),
        pcm.mapQuoted(BrowseColumn::RefId),
        pcm.getClause(BrowseColumn::ObjectType, quote(OBJECT_TYPE_CONTAINER)));

    std::vector<std::int32_t> del;
    std::unique_ptr<SQLRow> row;

    auto selUi = std::vector(maybeEmpty.ui);
    auto selUpnp = std::vector(maybeEmpty.upnp);

    bool again;
    int count = 0;
    static const auto OBJECT_FLAG_PERSISTENT_CONTAINER = CdsObject::getFlag(ObjectFlag::PersistentContainer);
    do {
        again = false;

        // find deletable containers for upnp
        if (!selUpnp.empty()) {
            auto sql = fmt::format("{} IN ({}) GROUP BY {}", selectSql, fmt::join(selUpnp, ","), pcm.mapQuoted(BrowseColumn::Id));
            log_debug("upnp-sql: {}", sql);
            std::shared_ptr<SQLResult> res = select(sql);
            selUpnp.clear();
            if (!res)
                throw DatabaseException(fmt::format("error selecting from {}", CDS_OBJECT_TABLE), LINE_MESSAGE);
            while ((row = res->nextRow())) {
                const int flags = row->col_int(3, 0);
                if (flags & OBJECT_FLAG_PERSISTENT_CONTAINER)
                    changedContainers->upnp.push_back(row->col_int(0, INVALID_OBJECT_ID));
                else if (row->col(1) == "0") {
                    del.push_back(row->col_int(0, INVALID_OBJECT_ID));
                    selUi.push_back(row->col_int(2, INVALID_OBJECT_ID));
                } else {
                    selUpnp.push_back(row->col_int(0, INVALID_OBJECT_ID));
                }
            }
        }

        // find deletable containers from ui
        if (!selUi.empty()) {
            auto sql = fmt::format("{} IN ({}) GROUP BY {}", selectSql, fmt::join(selUi, ","), pcm.mapQuoted(BrowseColumn::Id));
            log_debug("ui-sql: {}", sql);
            std::shared_ptr<SQLResult> res = select(sql);
            selUi.clear();
            if (!res)
                throw DatabaseException(fmt::format("error selecting from {}", CDS_OBJECT_TABLE), LINE_MESSAGE);
            while ((row = res->nextRow())) {
                const int flags = row->col_int(3, 0);
                if (flags & OBJECT_FLAG_PERSISTENT_CONTAINER) {
                    changedContainers->ui.push_back(row->col_int(0, INVALID_OBJECT_ID));
                    changedContainers->upnp.push_back(row->col_int(0, INVALID_OBJECT_ID));
                } else if (row->col(1) == "0") {
                    del.push_back(row->col_int(0, INVALID_OBJECT_ID));
                    selUi.push_back(row->col_int(2, INVALID_OBJECT_ID));
                } else {
                    selUi.push_back(row->col_int(0, INVALID_OBJECT_ID));
                }
            }
        }

        // delete everything
        log_vdebug("selecting: {}; removing: {}", selectSql, fmt::join(del, ","));
        if (!del.empty()) {
            _removeObjects(del);
            del.clear();
            if (!selUi.empty() || !selUpnp.empty())
                again = true;
        }
        if (count++ >= MAX_REMOVE_RECURSION)
            throw DatabaseException("there seems to be an infinite loop...", LINE_MESSAGE);
    } while (again);

    // get list of updated containers
    auto& changedUi = changedContainers->ui;
    auto& changedUpnp = changedContainers->upnp;
    if (!selUi.empty()) {
        std::copy(selUi.begin(), selUi.end(), std::back_inserter(changedUi));
        std::copy(selUi.begin(), selUi.end(), std::back_inserter(changedUpnp));
    }
    if (!selUpnp.empty()) {
        std::copy(selUpnp.begin(), selUpnp.end(), std::back_inserter(changedUpnp));
    }
    log_vdebug("end; changedContainers (upnp): {}", fmt::join(changedUpnp, ","));
    log_debug("end; changedContainers (upnp): {}", changedUpnp.size());
    log_vdebug("end; changedContainers (ui): {}", fmt::join(changedUi, ","));
    log_debug("end; changedContainers (ui): {}", changedUi.size());

    return changedContainers;
}

std::string SQLDatabase::getInternalSetting(const std::string& key)
{
    auto res = select(fmt::format("SELECT {0} FROM {1} WHERE {2} = {3} LIMIT 1",
        identifier("value"), identifier(INTERNAL_SETTINGS_TABLE), identifier("key"), quote(key)));
    if (!res)
        return {};

    auto row = res->nextRow();
    if (!row)
        return {};
    return row->col(0);
}

/* config methods */
std::vector<ConfigValue> SQLDatabase::getConfigValues()
{
    std::vector<std::string> fields;
    fields.reserve(configColumnMap.size());
    for (auto&& [key, col] : configColumnMap) {
        fields.push_back(fmt::format("{}.{}", identifier(col.alias), identifier(col.field)));
    }
    std::vector<ConfigValue> result;
    auto res = select(fmt::format("SELECT {} FROM {}", fmt::join(fields, ", "), configColumnMapper->tableQuoted()));
    if (!res)
        return result;

    result.reserve(res->getNumRows());
    std::unique_ptr<SQLRow> row;
    while ((row = res->nextRow())) {
        result.push_back({ //
            getCol(row, ConfigColumn::Key),
            getCol(row, ConfigColumn::Item),
            getCol(row, ConfigColumn::ItemValue),
            getCol(row, ConfigColumn::Status),
            getCol(row, ConfigColumn::OriginalKey) });
    }

    log_debug("loaded {} items from {}", result.size(), CONFIG_VALUE_TABLE);
    return result;
}

void SQLDatabase::removeConfigValue(const std::string& item)
{
    log_info("Deleting config item '{}'", item);
    if (item == "*") {
        deleteAll(CONFIG_VALUE_TABLE);
    } else {
        deleteRow(CONFIG_VALUE_TABLE, "item", item);
    }
}

void SQLDatabase::updateConfigValue(
    const std::string& key,
    const std::string& item,
    const std::string& value,
    const std::string& status,
    const std::string& originalKey)
{
    auto res = select(fmt::format(SQL_ROW_EXISTS,
        configColumnMapper->getTableName(),
        configColumnMapper->getClause(ConfigColumn::Item, quote(item), true)));
    if (!res || res->getNumRows() == 0) {
        auto dict = std::map<ConfigColumn, std::string> {
            { ConfigColumn::Key, quote(key) },
            { ConfigColumn::Item, quote(item) },
            { ConfigColumn::ItemValue, quote(value) },
            { ConfigColumn::Status, quote(status) },
            { ConfigColumn::OriginalKey, quote(originalKey) },
        };
        Config2Table ct(std::move(dict), Operation::Insert, configColumnMapper);
        execOnly(ct.sqlForInsert(nullptr));
        log_debug("inserted for {} as {} = {}", key, item, value);
    } else {
        auto dict = std::map<ConfigColumn, std::string> {
            { ConfigColumn::Item, quote(item) },
            { ConfigColumn::ItemValue, quote(value) },
            { ConfigColumn::OriginalKey, quote(originalKey) },
        };
        if (!originalKey.empty() && status == STATUS_REMOVED)
            dict.emplace(ConfigColumn::Status, quote(status));
        Config2Table ct(std::move(dict), Operation::Update, configColumnMapper);
        execOnly(ct.sqlForUpdate(nullptr));
        log_debug("updated for {} as {} = {}", key, item, value);
    }
}

/* clients methods */
std::vector<ClientObservation> SQLDatabase::getClients()
{
    std::vector<std::string> fields;
    fields.reserve(clientColumnMap.size());
    for (auto&& [key, col] : clientColumnMap) {
        fields.push_back(fmt::format("{}", identifier(col.field)));
    }

    std::vector<ClientObservation> result;
    auto res = select(fmt::format("SELECT {} FROM {}", fmt::join(fields, ", "), clientColumnMapper->getTableName()));
    if (!res)
        return result;

    result.reserve(res->getNumRows());
    std::unique_ptr<SQLRow> row;
    while ((row = res->nextRow())) {
        auto net = std::make_shared<GrbNet>(getCol(row, ClientColumn::Addr), getColInt(row, ClientColumn::AddrFamily, AF_INET));
        net->setPort(getColInt(row, ClientColumn::Port, 0));
        result.emplace_back(net,
            getCol(row, ClientColumn::UserAgent),
            std::chrono::seconds(getColInt(row, ClientColumn::Last, 0)),
            std::chrono::seconds(getColInt(row, ClientColumn::Age, 0)),
            nullptr,
            nullptr);
    }

    log_debug("Loaded {} items from {}", result.size(), CLIENTS_TABLE);
    return result;
}

void SQLDatabase::saveClients(const std::vector<ClientObservation>& cache)
{
    deleteAll(CLIENTS_TABLE);
    auto multiDict = std::vector<std::map<ClientColumn, std::string>>();
    for (auto& client : cache) {
        auto dict = std::map<ClientColumn, std::string> {
            { ClientColumn::Addr, quote(client.addr->getNameInfo(false)) },
            { ClientColumn::Port, quote(client.addr->getPort()) },
            { ClientColumn::AddrFamily, quote(client.addr->getAdressFamily()) },
            { ClientColumn::UserAgent, quote(client.userAgent) },
            { ClientColumn::Last, quote(client.last.count()) },
            { ClientColumn::Age, quote(client.age.count()) },
        };
        multiDict.push_back(std::move(dict));
    }
    Client2Table ct(std::move(multiDict), clientColumnMapper);
    execOnly(ct.sqlForMultiInsert(nullptr));
}

std::shared_ptr<ClientStatusDetail> SQLDatabase::getPlayStatus(const std::string& group, int objectId)
{
    std::vector<std::string> fields;
    fields.reserve(playstatusColMap.size());
    for (auto&& [key, col] : playstatusColMap) {
        fields.push_back(fmt::format("{}", playstatusColumnMapper->mapQuoted(key)));
    }
    std::vector<std::string> where {
        playstatusColumnMapper->getClause(PlaystatusColumn::Group, quote(group)),
        playstatusColumnMapper->getClause(PlaystatusColumn::ItemId, quote(objectId)),
    };
    auto res = select(fmt::format("SELECT {} FROM {} WHERE {}",
        fmt::join(fields, ", "),
        playstatusColumnMapper->tableQuoted(),
        fmt::join(where, " AND ")));
    if (!res)
        return {};

    std::unique_ptr<SQLRow> row;
    if ((row = res->nextRow())) {
        log_debug("Loaded {},{} items from {}", group, objectId, PLAYSTATUS_TABLE);
        return std::make_shared<ClientStatusDetail>(
            getCol(row, PlaystatusColumn::Group),
            getColInt(row, PlaystatusColumn::ItemId, objectId),
            getColInt(row, PlaystatusColumn::PlayCount, 0),
            getColInt(row, PlaystatusColumn::LastPlayed, 0),
            getColInt(row, PlaystatusColumn::LastPlayedPosition, 0),
            getColInt(row, PlaystatusColumn::BookMarkPosition, 0));
    }

    return {};
}

std::vector<std::shared_ptr<ClientStatusDetail>> SQLDatabase::getPlayStatusList(int objectId)
{
    std::vector<std::string> fields;
    fields.reserve(playstatusColMap.size());
    for (auto&& [key, col] : playstatusColMap) {
        fields.push_back(fmt::format("{}", playstatusColumnMapper->mapQuoted(key)));
    }
    std::vector<std::string> where {
        playstatusColumnMapper->getClause(PlaystatusColumn::ItemId, quote(objectId)),
    };
    auto res = select(fmt::format("SELECT {} FROM {} WHERE {}",
        fmt::join(fields, ", "),
        playstatusColumnMapper->tableQuoted(),
        fmt::join(where, " AND ")));
    if (!res)
        return {};

    std::vector<std::shared_ptr<ClientStatusDetail>> result;
    std::unique_ptr<SQLRow> row;
    while ((row = res->nextRow())) {
        log_debug("Loaded {},{} items from {}", row->col(0), objectId, PLAYSTATUS_TABLE);
        auto status = std::make_shared<ClientStatusDetail>(
            getCol(row, PlaystatusColumn::Group),
            getColInt(row, PlaystatusColumn::ItemId, objectId),
            getColInt(row, PlaystatusColumn::PlayCount, 0),
            getColInt(row, PlaystatusColumn::LastPlayed, 0),
            getColInt(row, PlaystatusColumn::LastPlayedPosition, 0),
            getColInt(row, PlaystatusColumn::BookMarkPosition, 0));
        result.push_back(std::move(status));
    }

    return result;
}

void SQLDatabase::savePlayStatus(const std::shared_ptr<ClientStatusDetail>& detail)
{
    beginTransaction("savePlayStatus");

    std::vector<std::string> where {
        playstatusColumnMapper->getClause(PlaystatusColumn::Group, quote(detail->getGroup()), true),
        playstatusColumnMapper->getClause(PlaystatusColumn::ItemId, quote(detail->getItemId()), true),
    };
    auto res = select(fmt::format(SQL_ROW_EXISTS,
        playstatusColumnMapper->getTableName(),
        fmt::join(where, " AND ")));
    auto doUpdate = res && res->getNumRows() > 0;

    if (doUpdate) {
        auto dict = std::map<PlaystatusColumn, std::string> {
            { PlaystatusColumn::Group, quote(detail->getGroup()) },
            { PlaystatusColumn::PlayCount, quote(detail->getPlayCount()) },
            { PlaystatusColumn::LastPlayed, quote(detail->getLastPlayed().count()) },
            { PlaystatusColumn::LastPlayedPosition, quote(detail->getLastPlayedPosition().count()) },
            { PlaystatusColumn::BookMarkPosition, quote(detail->getBookMarkPosition().count()) },
        };
        Playstatus2Table pt(std::move(dict), Operation::Update, playstatusColumnMapper);
        execOnly(pt.sqlForUpdate(detail));
    } else {
        auto dict = std::map<PlaystatusColumn, std::string> {
            { PlaystatusColumn::Group, quote(detail->getGroup()) },
            { PlaystatusColumn::ItemId, quote(detail->getItemId()) },
            { PlaystatusColumn::PlayCount, quote(detail->getPlayCount()) },
            { PlaystatusColumn::LastPlayed, quote(detail->getLastPlayed().count()) },
            { PlaystatusColumn::LastPlayedPosition, quote(detail->getLastPlayedPosition().count()) },
            { PlaystatusColumn::BookMarkPosition, quote(detail->getBookMarkPosition().count()) },
        };
        Playstatus2Table pt(std::move(dict), Operation::Insert, playstatusColumnMapper);
        execOnly(pt.sqlForInsert(detail));
    }

    commit("savePlayStatus");
}

std::vector<std::map<std::string, std::string>> SQLDatabase::getClientGroupStats()
{
    auto res = select(fmt::format("SELECT {}, COUNT(*), SUM({}), MAX({}), COUNT(NULLIF({},0)) FROM {} GROUP BY {}",
        playstatusColumnMapper->mapQuoted(PlaystatusColumn::Group),
        playstatusColumnMapper->mapQuoted(PlaystatusColumn::PlayCount),
        playstatusColumnMapper->mapQuoted(PlaystatusColumn::LastPlayed),
        playstatusColumnMapper->mapQuoted(PlaystatusColumn::BookMarkPosition),
        playstatusColumnMapper->tableQuoted(),
        playstatusColumnMapper->mapQuoted(PlaystatusColumn::Group)));
    if (!res)
        return {};

    std::vector<std::map<std::string, std::string>> result;
    std::unique_ptr<SQLRow> row;
    while ((row = res->nextRow())) {
        log_debug("Loaded {} stats from {}", row->col(0), PLAYSTATUS_TABLE);
        std::map<std::string, std::string> stats;
        stats["name"] = row->col(0);
        stats["count"] = fmt::format("{}", row->col_int(1, -1));
        stats["playCount"] = fmt::format("{}", row->col_int(2, -1));
        stats["last"] = grbLocaltime("{:%a %b %d %H:%M:%S %Y}", std::chrono::seconds(row->col_int(3, 0)));
        stats["bookmarks"] = fmt::format("{}", row->col_int(4, -1));
        result.push_back(std::move(stats));
    }
    return result;
}

void SQLDatabase::updateAutoscanList(AutoscanScanMode scanmode, const std::shared_ptr<AutoscanList>& list)
{
    log_debug("Setting persistent autoscans untouched - scanmode: {};", AutoscanDirectory::mapScanmode(scanmode));

    beginTransaction("updateAutoscanList");
    auto dict = std::map<AutoscanColumn, std::string> {
        { AutoscanColumn::Touched, quote(false) },
    };
    auto whereDict = std::map<AutoscanColumn, std::string> {
        { AutoscanColumn::Persistent, quote(true) },
        { AutoscanColumn::ScanMode, quote(AutoscanDirectory::mapScanmode(scanmode)) },
    };
    Autoscan2Table at(dict, Operation::Update, autoscanColumnMapper);
    exec(at.sqlForUpdateAll(whereDict));
    commit("updateAutoscanList");

    std::size_t listSize = list->size();
    log_debug("updating/adding persistent autoscans (count: {})", listSize);
    for (std::size_t i = 0; i < listSize; i++) {
        log_debug("getting ad {} from list..", i);
        auto ad = list->get(i);
        if (!ad)
            continue;

        // only persistent asD should be given to getAutoscanList
        assert(ad->persistent());
        // the scanmode should match the given parameter
        assert(ad->getScanMode() == scanmode);

        fs::path location = ad->getLocation();
        if (location.empty())
            throw DatabaseException("AutoscanDirectoy with illegal location given to SQLDatabase::updateAutoscanPersistentList", LINE_MESSAGE);

        auto object = findObjectByPath(location, UNUSED_CLIENT_GROUP, DbFileType::Auto);
        log_debug("objectID = {}", object ? object->getID() : INVALID_OBJECT_ID);
        auto where = (!object)
            ? autoscanColumnMapper->getClause(AutoscanColumn::Location, quote(location))
            : autoscanColumnMapper->getClause(AutoscanColumn::ObjId, quote(object->getID()));

        beginTransaction("updateAutoscanList x");
        auto res = select(fmt::format("SELECT {0} FROM {1} WHERE {2} LIMIT 1",
            autoscanColumnMapper->mapQuoted(AutoscanColumn::Id), autoscanColumnMapper->tableQuoted(), where));
        if (!res) {
            rollback("updateAutoscanList x");
            throw DatabaseException("query error while selecting from autoscan list", LINE_MESSAGE);
        }
        commit("updateAutoscanList x");

        auto row = res->nextRow();
        if (row) {
            ad->setDatabaseID(row->col_int(0, INVALID_OBJECT_ID));
            updateAutoscanDirectory(ad);
        } else
            addAutoscanDirectory(ad);
    }

    beginTransaction("updateAutoscanList delete");
    whereDict = std::map<AutoscanColumn, std::string> {
        { AutoscanColumn::Touched, quote(false) },
        { AutoscanColumn::ScanMode, quote(AutoscanDirectory::mapScanmode(scanmode)) },
    };
    dict = {};
    at = Autoscan2Table(dict, Operation::Delete, autoscanColumnMapper);
    del(AUTOSCAN_TABLE, at.sqlForDeleteAll(whereDict), {});
    commit("updateAutoscanList delete");
}

std::shared_ptr<AutoscanList> SQLDatabase::getAutoscanList(AutoscanScanMode scanmode)
{
    std::string selectSql = fmt::format("{} WHERE {}",
        sql_autoscan_query,
        autoscanColumnMapper->getClause(AutoscanColumn::ScanMode, quote(AutoscanDirectory::mapScanmode(scanmode))));

    auto res = select(selectSql);
    if (!res)
        throw DatabaseException("query error while fetching autoscan list", LINE_MESSAGE);

    auto ret = std::make_shared<AutoscanList>();
    std::unique_ptr<SQLRow> row;
    while ((row = res->nextRow())) {
        auto adir = _fillAutoscanDirectory(row);
        if (!adir)
            _removeAutoscanDirectory(row->col_int(0, INVALID_OBJECT_ID));
        else
            ret->add(adir);
    }
    return ret;
}

std::shared_ptr<AutoscanDirectory> SQLDatabase::getAutoscanDirectory(int objectID)
{
    std::string selectSql = fmt::format("{} WHERE {}", sql_autoscan_query, autoscanColumnMapper->getClause(AutoscanColumn::ItemId, quote(objectID)));

    auto res = select(selectSql);
    if (!res)
        throw DatabaseException("query error while fetching autoscan", LINE_MESSAGE);

    auto row = res->nextRow();
    if (!row)
        return nullptr;

    return _fillAutoscanDirectory(row);
}

std::shared_ptr<AutoscanDirectory> SQLDatabase::_fillAutoscanDirectory(const std::unique_ptr<SQLRow>& row)
{
    int objectID = INVALID_OBJECT_ID;
    std::string objectIDstr = getCol(row, AutoscanColumn::ObjId);
    if (!objectIDstr.empty())
        objectID = std::stoi(objectIDstr);
    int databaseID = std::stoi(getCol(row, AutoscanColumn::Id));
    CdsEntryType entryType = CdsEntryType(std::stoi(getCol(row, AutoscanColumn::EntryType)));

    fs::path location;
    if (objectID == INVALID_OBJECT_ID) {
        location = getCol(row, AutoscanColumn::Location);
    } else {
        if (entryType != CdsEntryType::Directory)
            return nullptr;
        location = getCol(row, AutoscanColumn::ObjLocation);
    }

    AutoscanScanMode mode = AutoscanDirectory::remapScanmode(getCol(row, AutoscanColumn::ScanMode));
    ImportMode importMode = AutoscanDirectory::remapImportMode(getCol(row, AutoscanColumn::ImportMode));
    bool recursive = remapBool(getCol(row, AutoscanColumn::Recursive));
    int mt = getColInt(row, AutoscanColumn::MediaType, 0);
    bool hidden = remapBool(getCol(row, AutoscanColumn::Hidden));
    bool followSymlinks = remapBool(getCol(row, AutoscanColumn::FollowSymlinks));
    bool persistent = remapBool(getCol(row, AutoscanColumn::Persistent));
    int retryCount = getColInt(row, AutoscanColumn::RetryCount, 0);
    bool dirTypes = remapBool(getCol(row, AutoscanColumn::DirTypes));
    bool forceRescan = remapBool(getCol(row, AutoscanColumn::ForceRescan));
    auto containerMap = AutoscanDirectory::ContainerTypesDefaults;
    containerMap[AutoscanMediaMode::Audio] = getCol(row, AutoscanColumn::CtAudio);
    containerMap[AutoscanMediaMode::Image] = getCol(row, AutoscanColumn::CtImage);
    containerMap[AutoscanMediaMode::Video] = getCol(row, AutoscanColumn::CtVideo);
    int interval = 0;
    if (mode == AutoscanScanMode::Timed)
        interval = std::stoi(getCol(row, AutoscanColumn::Interval));
    auto lastModified = std::chrono::seconds(std::stol(getCol(row, AutoscanColumn::LastModified)));

    log_info("Loading autoscan location: {}; recursive: {}, mt: {}/{}, last_modified: {}", location.c_str(), recursive, mt, AutoscanDirectory::mapMediaType(mt), lastModified > std::chrono::seconds::zero() ? grbLocaltime("{:%Y-%m-%d %H:%M:%S}", lastModified) : "unset");

    auto dir = std::make_shared<AutoscanDirectory>(location, mode, recursive, persistent, interval, hidden, followSymlinks, mt, containerMap);
    dir->setLayoutMode(importMode);
    dir->setObjectID(objectID);
    dir->setDatabaseID(databaseID);
    dir->setRetryCount(retryCount);
    dir->setDirTypes(dirTypes);
    dir->setForceRescan(forceRescan);
    dir->setCurrentLMT("", lastModified);
    if (lastModified > std::chrono::seconds::zero()) {
        dir->setCurrentLMT(location, lastModified);
    }
    dir->updateLMT();
    return dir;
}

void SQLDatabase::addAutoscanDirectory(const std::shared_ptr<AutoscanDirectory>& adir)
{
    if (!adir)
        throw DatabaseException("addAutoscanDirectory called with adir==nullptr", LINE_MESSAGE);
    if (adir->getDatabaseID() >= 0)
        throw DatabaseException("tried to add autoscan directory with a database id set", LINE_MESSAGE);
    auto object = (adir->getLocation() == FS_ROOT_DIRECTORY)
        ? loadObject(CDS_ID_FS_ROOT)
        : findObjectByPath(adir->getLocation(), UNUSED_CLIENT_GROUP, DbFileType::Auto);
    if (!adir->persistent() && !object)
        throw DatabaseException("tried to add non-persistent autoscan directory with an illegal objectID or location", LINE_MESSAGE);

    auto pathIds = _checkOverlappingAutoscans(adir);

    auto objectID = object->getID();
    _autoscanChangePersistentFlag(objectID, true);

    auto fields = std::map<AutoscanColumn, std::string> {
        { AutoscanColumn::ObjId, objectID >= CDS_ID_ROOT ? quote(objectID) : SQL_NULL },
        { AutoscanColumn::ScanMode, quote(AutoscanDirectory::mapScanmode(adir->getScanMode())) },
        { AutoscanColumn::ImportMode, quote(AutoscanDirectory::mapImportMode(adir->getLayoutMode()).data()) },
        { AutoscanColumn::Recursive, quote(adir->getRecursive()) },
        { AutoscanColumn::MediaType, quote(adir->getMediaType()) },
        { AutoscanColumn::Hidden, quote(adir->getHidden()) },
        { AutoscanColumn::FollowSymlinks, quote(adir->getFollowSymlinks()) },
        { AutoscanColumn::CtAudio, quote(adir->getContainerTypes().at(AutoscanMediaMode::Audio)) },
        { AutoscanColumn::CtImage, quote(adir->getContainerTypes().at(AutoscanMediaMode::Image)) },
        { AutoscanColumn::CtVideo, quote(adir->getContainerTypes().at(AutoscanMediaMode::Video)) },
        { AutoscanColumn::Interval, quote(adir->getInterval().count()) },
        { AutoscanColumn::LastModified, quote(adir->getPreviousLMT().count()) },
        { AutoscanColumn::Persistent, quote(adir->persistent()) },
        { AutoscanColumn::Location, objectID >= CDS_ID_ROOT ? SQL_NULL : quote(adir->getLocation()) },
        { AutoscanColumn::PathIds, pathIds.empty() ? SQL_NULL : quote(fmt::format(",{},", fmt::join(pathIds, ","))) },
        { AutoscanColumn::RetryCount, quote(adir->getRetryCount()) },
        { AutoscanColumn::DirTypes, quote(adir->hasDirTypes()) },
        { AutoscanColumn::ForceRescan, quote(adir->getForceRescan()) },
    };
    if (adir->getPreviousLMT() > std::chrono::seconds::zero()) {
        fields[AutoscanColumn::LastModified] = quote(adir->getPreviousLMT().count());
    }
    Autoscan2Table at(fields, Operation::Insert, autoscanColumnMapper);
    adir->setDatabaseID(exec(at.sqlForInsert(adir), autoscanColumnMapper->mapQuoted(AutoscanColumn::ObjId, true)));
}

void SQLDatabase::updateAutoscanDirectory(const std::shared_ptr<AutoscanDirectory>& adir)
{
    if (!adir)
        throw DatabaseException("updateAutoscanDirectory called with adir==nullptr", LINE_MESSAGE);

    log_debug("id: {}, obj_id: {}", adir->getDatabaseID(), adir->getObjectID());

    auto pathIds = _checkOverlappingAutoscans(adir);

    int objectID = adir->getObjectID();
    int objectIDold = _getAutoscanObjectID(adir->getDatabaseID());
    if (objectIDold != objectID) {
        if (objectIDold != INVALID_OBJECT_ID)
            _autoscanChangePersistentFlag(objectIDold, false);
        _autoscanChangePersistentFlag(objectID, true);
    }
    auto fields = std::map<AutoscanColumn, std::string> {
        { AutoscanColumn::ObjId, objectID >= CDS_ID_ROOT ? quote(objectID) : SQL_NULL },
        { AutoscanColumn::ScanMode, quote(AutoscanDirectory::mapScanmode(adir->getScanMode())) },
        { AutoscanColumn::ImportMode, quote(AutoscanDirectory::mapImportMode(adir->getLayoutMode()).data()) },
        { AutoscanColumn::Recursive, quote(adir->getRecursive()) },
        { AutoscanColumn::MediaType, quote(adir->getMediaType()) },
        { AutoscanColumn::Hidden, quote(adir->getHidden()) },
        { AutoscanColumn::FollowSymlinks, quote(adir->getFollowSymlinks()) },
        { AutoscanColumn::CtAudio, quote(adir->getContainerTypes().at(AutoscanMediaMode::Audio)) },
        { AutoscanColumn::CtImage, quote(adir->getContainerTypes().at(AutoscanMediaMode::Image)) },
        { AutoscanColumn::CtVideo, quote(adir->getContainerTypes().at(AutoscanMediaMode::Video)) },
        { AutoscanColumn::Interval, quote(adir->getInterval().count()) },
        { AutoscanColumn::Persistent, quote(adir->persistent()) },
        { AutoscanColumn::Location, objectID >= CDS_ID_ROOT ? SQL_NULL : quote(adir->getLocation()) },
        { AutoscanColumn::PathIds, pathIds.empty() ? SQL_NULL : quote(fmt::format(",{},", fmt::join(pathIds, ","))) },
        { AutoscanColumn::RetryCount, quote(adir->getRetryCount()) },
        { AutoscanColumn::DirTypes, quote(adir->hasDirTypes()) },
        { AutoscanColumn::ForceRescan, quote(adir->getForceRescan()) },
        { AutoscanColumn::Touched, quote(true) },
    };
    if (adir->getPreviousLMT() > std::chrono::seconds::zero()) {
        fields[AutoscanColumn::LastModified] = quote(adir->getPreviousLMT().count());
    }
    Autoscan2Table at(fields, Operation::Update, autoscanColumnMapper);
    execOnTable(AUTOSCAN_TABLE, at.sqlForUpdate(adir), adir->getDatabaseID());
}

void SQLDatabase::removeAutoscanDirectory(const std::shared_ptr<AutoscanDirectory>& adir)
{
    _removeAutoscanDirectory(adir->getDatabaseID());
}

void SQLDatabase::_removeAutoscanDirectory(int autoscanID)
{
    if (autoscanID == INVALID_OBJECT_ID) {
        log_warning("cannot delete autoscan with illegal ID");
        return;
    }
    int objectID = _getAutoscanObjectID(autoscanID);
    deleteRow(AUTOSCAN_TABLE, "id", autoscanID);
    if (objectID != INVALID_OBJECT_ID)
        _autoscanChangePersistentFlag(objectID, false);
}

int SQLDatabase::_getAutoscanObjectID(int autoscanID)
{
    auto res = select(fmt::format("SELECT {} FROM {} WHERE {} LIMIT 1",
        autoscanColumnMapper->mapQuoted(AutoscanColumn::ObjId, true),
        autoscanColumnMapper->getTableName(),
        autoscanColumnMapper->getClause(AutoscanColumn::Id, autoscanID, true)));
    if (!res)
        throw DatabaseException("error while doing select on autoscan", LINE_MESSAGE);
    auto row = res->nextRow();
    if (row && !row->isNullOrEmpty(0))
        return row->col_int(0, INVALID_OBJECT_ID);

    return INVALID_OBJECT_ID;
}

std::string SQLDatabase::flagExpression(ObjectFlag flag, bool enabled) const
{
    return fmt::format("({} {} {})", browseColumnMapper->mapQuoted(BrowseColumn::Flags, true), enabled ? "|" : "& ~", CdsObject::getFlag(flag));
}

void SQLDatabase::_autoscanChangePersistentFlag(int objectID, bool persistent)
{
    if (objectID == INVALID_OBJECT_ID) {
        log_warning("cannot change autoscan to persistent {} with illegal ID", persistent);
        return;
    }
    auto dict = std::map<BrowseColumn, std::string> {
        { BrowseColumn::Id, quote(objectID) },
        { BrowseColumn::Flags, flagExpression(ObjectFlag::PersistentContainer, persistent) }
    };
    auto ot = Object2Table(std::move(dict), Operation::Update, browseColumnMapper);
    exec(ot.sqlForUpdate(nullptr));
}

void SQLDatabase::checkOverlappingAutoscans(const std::shared_ptr<AutoscanDirectory>& adir)
{
    (void)_checkOverlappingAutoscans(adir);
}

std::vector<int> SQLDatabase::_checkOverlappingAutoscans(const std::shared_ptr<AutoscanDirectory>& adir)
{
    if (!adir)
        throw DatabaseException("_checkOverlappingAutoscans called with adir==nullptr", LINE_MESSAGE);
    int checkObjectID = adir->getObjectID();
    if (checkObjectID == INVALID_OBJECT_ID) {
        log_warning("cannot check autoscan with illegal ID");
        return {};
    }
    int databaseID = adir->getDatabaseID();

    std::unique_ptr<SQLRow> row;
    {
        auto where = std::vector {
            autoscanColumnMapper->getClause(AutoscanColumn::ObjId, checkObjectID, true),
        };
        if (databaseID >= 0)
            where.push_back(fmt::format("{} != {}", autoscanColumnMapper->mapQuoted(AutoscanColumn::Id, true), databaseID));

        auto res = select(fmt::format("SELECT {} FROM {} WHERE {}",
            autoscanColumnMapper->mapQuoted(AutoscanColumn::Id, true),
            autoscanColumnMapper->getTableName(),
            fmt::join(where, " AND ")));
        if (!res)
            throw DatabaseException(fmt::format("error selecting from {}", AUTOSCAN_TABLE), LINE_MESSAGE);

        row = res->nextRow();
        if (row) {
            auto obj = loadObject(checkObjectID);
            if (!obj)
                throw DatabaseException("Referenced object (by Autoscan) not found.", LINE_MESSAGE);
            log_error("There is already an Autoscan set on {}", obj->getLocation().c_str());
            throw DatabaseException(fmt::format("There is already an Autoscan set on {}", obj->getLocation().c_str()), LINE_MESSAGE);
        }
    }

    if (adir->getRecursive()) {
        auto where = std::vector {
            fmt::format("{} LIKE {}", autoscanColumnMapper->mapQuoted(AutoscanColumn::PathIds, true), quote(fmt::format(WILDCARD ",{}," WILDCARD, checkObjectID))),
        };
        if (databaseID >= 0)
            where.push_back(fmt::format("{} != {}", autoscanColumnMapper->mapQuoted(AutoscanColumn::Id, true), databaseID));
        auto qRec = fmt::format("SELECT {} FROM {} WHERE {} LIMIT 1",
            autoscanColumnMapper->mapQuoted(AutoscanColumn::ObjId, true),
            autoscanColumnMapper->getTableName(),
            fmt::join(where, " AND "));
        log_debug("------------ {}", qRec);
        auto res = select(qRec);
        if (!res)
            throw DatabaseException(fmt::format("error selecting from {}", AUTOSCAN_TABLE), LINE_MESSAGE);
        row = res->nextRow();
        if (row) {
            const int objectID = row->col_int(0, INVALID_OBJECT_ID);
            log_debug("-------------- {}", objectID);
            auto obj = loadObject(objectID);
            if (!obj)
                throw DatabaseException("Referenced object (by Autoscan) not found.", LINE_MESSAGE);
            log_error("Overlapping Autoscans are not allowed. There is already an Autoscan set on {}", obj->getLocation().c_str());
            throw DatabaseException(fmt::format("Overlapping Autoscans are not allowed. There is already an Autoscan set on {}", obj->getLocation().c_str()), LINE_MESSAGE);
        }
    }

    {
        auto pathIDs = getPathIDs(checkObjectID);
        if (pathIDs.empty())
            throw DatabaseException("getPathIDs returned empty", LINE_MESSAGE);

        auto where = std::vector {
            fmt::format("{} IN ({})", autoscanColumnMapper->mapQuoted(AutoscanColumn::ObjId, true), fmt::join(pathIDs, ",")),
            autoscanColumnMapper->getClause(AutoscanColumn::Recursive, quote(true), true),
        };
        if (databaseID >= 0)
            where.push_back(fmt::format("{} != {}", autoscanColumnMapper->mapQuoted(AutoscanColumn::Id, true), databaseID));
        auto res = select(fmt::format("SELECT {} FROM {} WHERE {} LIMIT 1",
            autoscanColumnMapper->mapQuoted(AutoscanColumn::ObjId, true),
            autoscanColumnMapper->getTableName(),
            fmt::join(where, " AND ")));
        if (!res)
            throw DatabaseException(fmt::format("error selecting from {}", AUTOSCAN_TABLE), LINE_MESSAGE);
        if (!(row = res->nextRow()))
            return pathIDs;
    }

    const int objectID = row->col_int(0, INVALID_OBJECT_ID);
    auto obj = loadObject(objectID);
    if (!obj) {
        throw DatabaseException("Referenced object (by Autoscan) not found.", LINE_MESSAGE);
    }
    log_error("Overlapping Autoscans are not allowed. There is already a recursive Autoscan set on {}", obj->getLocation().c_str());
    throw DatabaseException(fmt::format("Overlapping Autoscans are not allowed. There is already a recursive Autoscan set on {}", obj->getLocation().c_str()), LINE_MESSAGE);
}

std::vector<int> SQLDatabase::getPathIDs(int objectID)
{
    std::vector<int> pathIDs;
    if (objectID == INVALID_OBJECT_ID)
        return pathIDs;

    auto sel = fmt::format("SELECT {} FROM {} ",
        browseColumnMapper->mapQuoted(BrowseColumn::ParentId, true),
        browseColumnMapper->getTableName());

    while (objectID != CDS_ID_ROOT) {
        pathIDs.push_back(objectID);
        auto res = select(fmt::format("{} WHERE {} LIMIT 1", sel, browseColumnMapper->getClause(BrowseColumn::Id, objectID, true)));
        if (!res)
            break;
        auto row = res->nextRow();
        if (!row)
            break;
        objectID = row->col_int(0, INVALID_OBJECT_ID);
    }
    return pathIDs;
}

void SQLDatabase::generateMetaDataDBOperations(
    const std::shared_ptr<CdsObject>& obj,
    Operation op,
    std::vector<std::shared_ptr<AddUpdateTable<CdsObject>>>& operations)
{
    const auto& metadata = obj->getMetaData();
    operations.reserve(operations.size() + metadata.size());
    std::unordered_set<std::string> unchanged;
    if (op == Operation::Update && obj->getEntryType() == CdsEntryType::VirtualItem
        && obj->getMetaData(MetadataFields::M_CONTENT_CLASS) == UPNP_CLASS_PLAYLIST_ITEM) {
        // Readers identify playlist occurrences by contentClass, even while an import refreshes other tags.
        const auto result = selectMetaData(obj->getID());
        if (!result)
            throw DatabaseException("Could not read playlist occurrence metadata", LINE_MESSAGE);
        std::map<std::string, std::vector<std::pair<std::string, std::string>>> stored;
        while (auto row = result->nextRow())
            stored[getCol(row, MetadataColumn::PropertyName)].emplace_back(getCol(row, MetadataColumn::Id), getCol(row, MetadataColumn::PropertyValue));
        const auto incoming = obj->getMetaGroups();
        for (const auto& [name, rows] : stored) {
            const auto group = incoming.find(name);
            if (group != incoming.end() && std::equal(rows.begin(), rows.end(), group->second.begin(), group->second.end(), [](const auto& row, const auto& value) { return row.second == value; })) {
                unchanged.insert(name);
                continue;
            }
            for (const auto& row : rows) {
                std::map<MetadataColumn, std::string> fields { { MetadataColumn::Id, quote(row.first) } };
                operations.push_back(std::make_shared<Metadata2Table>(std::move(fields), Operation::Delete, metaColumnMapper));
            }
        }
    } else if (op != Operation::Insert) {
        operations.push_back(std::make_shared<Metadata2Table>(std::map<MetadataColumn, std::string>(), Operation::Delete, metaColumnMapper));
    }
    if (op == Operation::Delete)
        return;
    for (const auto& [key, value] : metadata) {
        if (unchanged.count(key))
            continue;
        std::map<MetadataColumn, std::string> fields {
            { MetadataColumn::PropertyName, quote(key) },
            { MetadataColumn::PropertyValue, quote(value, metaColMap.at(MetadataColumn::PropertyValue).length) },
        };
        operations.push_back(std::make_shared<Metadata2Table>(std::move(fields), Operation::Insert, metaColumnMapper));
    }
}

std::vector<std::shared_ptr<CdsResource>> SQLDatabase::retrieveResourcesForObject(int objectId)
{
    auto rsql = fmt::format("{} FROM {} WHERE {} ORDER BY {}",
        sql_resource_query,
        resColumnMapper->getTableName(),
        resColumnMapper->getClause(ResourceColumn::ItemId, objectId, true),
        resColumnMapper->mapQuoted(ResourceColumn::ResId, true));
    log_debug("SQLDatabase::retrieveResourcesForObject {}", rsql);
    auto&& res = select(rsql);

    if (!res)
        return {};

    std::vector<std::shared_ptr<CdsResource>> resources;
    resources.reserve(res->getNumRows());
    std::unique_ptr<SQLRow> row;
    while ((row = res->nextRow())) {
        auto resource = std::make_shared<CdsResource>(
            EnumMapper::remapContentHandler(std::stoi(getCol(row, ResourceColumn::HandlerType))),
            EnumMapper::remapPurpose(std::stoi(getCol(row, ResourceColumn::Purpose))),
            getCol(row, ResourceColumn::Options),
            getCol(row, ResourceColumn::Parameters));
        resource->setResId(resources.size());
        for (auto&& resAttrId : ResourceAttributeIterator()) {
            auto index = to_underlying(ResourceColumn::Attributes) + to_underlying(resAttrId);
            auto value = row->col_c_str(index);
            if (value) {
                resource->addAttribute(resAttrId, value);
            }
        }
        resources.push_back(std::move(resource));
    }

    return resources;
}

void SQLDatabase::generateResourceDBOperations(
    const std::shared_ptr<CdsObject>& obj,
    Operation op,
    std::vector<std::shared_ptr<AddUpdateTable<CdsObject>>>& operations)
{
    const auto& resources = obj->getResources();
    operations.reserve(operations.size() + resources.size());
    const auto dbResources = op == Operation::Insert ? std::vector<std::shared_ptr<CdsResource>> {} : retrieveResourcesForObject(obj->getID());

    std::size_t resId = 0;
    for (const auto& resource : resources) {
        const auto previous = resId < dbResources.size() ? dbResources[resId] : nullptr;
        std::map<ResourceColumn, std::string> resourceSql;
        resourceSql[ResourceColumn::ResId] = quote(resId);
        resourceSql[ResourceColumn::HandlerType] = quote(to_underlying(resource->getHandlerType()));
        resourceSql[ResourceColumn::Purpose] = quote(to_underlying(resource->getPurpose()));
        const auto& options = resource->getOptions();
        if (!options.empty())
            resourceSql[ResourceColumn::Options] = quote(URLUtils::dictEncode(options));
        else if (previous && !previous->getOptions().empty())
            resourceSql[ResourceColumn::Options] = SQL_NULL;

        const auto& parameters = resource->getParameters();
        if (!parameters.empty())
            resourceSql[ResourceColumn::Parameters] = quote(URLUtils::dictEncode(parameters));
        else if (previous && !previous->getParameters().empty())
            resourceSql[ResourceColumn::Parameters] = SQL_NULL;

        std::map<ResourceAttribute, std::string> resourceAttrs;
        for (const auto& [key, val] : resource->getAttributes())
            resourceAttrs[key] = quote(val);

        // Updating a resource replaces it, so attributes from its previous source must be cleared.
        if (previous) {
            for (const auto& [key, val] : previous->getAttributes())
                resourceAttrs.try_emplace(key, SQL_NULL);
        }

        auto operation = previous ? Operation::Update : Operation::Insert;
        operations.push_back(std::make_shared<Resource2Table>(std::move(resourceSql), std::move(resourceAttrs), operation, resColumnMapper));
        ++resId;
    }

    // Delete rows with no corresponding resource in the updated object.
    for (; resId < dbResources.size(); ++resId) {
        if (dbResources[resId]) {
            std::map<ResourceColumn, std::string> resourceSql;
            std::map<ResourceAttribute, std::string> resourceAttrs;
            resourceSql[ResourceColumn::ResId] = quote(resId);
            operations.push_back(std::make_shared<Resource2Table>(std::move(resourceSql), std::move(resourceAttrs), Operation::Delete, resColumnMapper));
        }
    }
}
