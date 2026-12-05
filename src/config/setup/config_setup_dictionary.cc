/*GRB*

    Gerbera - https://gerbera.io/

    config_setup_dictionary.cc - this file is part of Gerbera.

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

/// @file config/setup/config_setup_dictionary.cc
#define GRB_LOG_FAC GrbLogFacility::config

#include "config_setup_dictionary.h" // API

#include "config/config_definition.h"
#include "config/config_options.h"
#include "config/config_val.h"
#include "config_setup_bool.h"
#include "exceptions.h"
#include "util/logger.h"
#include "util/tools.h"

#include <algorithm>
#include <filesystem>
#include <numeric>
#include <pugixml.hpp>
#include <set>

/// @brief Creates a dictionary from an XML nodeset.
bool ConfigDictionarySetup::createOptionFromNode(
    const std::shared_ptr<Config>& config,
    const pugi::xml_node& element,
    std::map<std::string, std::string>& result)
{
    if (element) {
        doExtend = definition->findConfigSetup<ConfigBoolSetup>(ConfigVal::A_LIST_EXTEND)->getXmlContent(element, config);
        const auto dictNodes = element.select_nodes(definition->mapConfigOption(nodeOption));
        auto keyAttr = definition->removeAttribute(keyOption);
        auto valAttr = definition->removeAttribute(valOption);
        if (config) {
            config->registerNode(element.path());
        }

        for (auto&& it : dictNodes) {
            auto child = it.node();
            if (config) {
                config->registerNode(child.path());
                config->registerNode(fmt::format("{}/attribute::{}", child.path(), keyAttr));
                config->registerNode(fmt::format("{}/attribute::{}", child.path(), valAttr));
            }
            std::string key = child.attribute(keyAttr.c_str()).as_string();
            std::string value = child.attribute(valAttr.c_str()).as_string();
            if (key.empty()) {
                log_debug("Empty or missing key '{}'", keyAttr);
            }
            if (value.empty()) {
                log_debug("Empty or missing value '{}'", valAttr);
            }
            if (!key.empty() && !value.empty()) {
                if (tolower) {
                    toLowerInPlace(key);
                }
                result[key] = std::move(value);
            } else if (itemNotEmpty) {
                return false;
            }
        }
    }
    return true;
}

void ConfigDictionarySetup::makeOption(const pugi::xml_node& root, const std::shared_ptr<Config>& config, const std::map<std::string, std::string>* arguments)
{
    if (arguments && arguments->find("tolower") != arguments->end()) {
        tolower = arguments->at("tolower") == "true";
    }
    newOption(getXmlContent(getXmlElement(root), config));
    setOption(config);
}

bool ConfigDictionarySetup::createNodeFromDefaults(const std::shared_ptr<pugi::xml_node>& result) const
{
    if (defaultEntries.empty())
        return false;

    auto section = definition->mapConfigOption(nodeOption);
    auto keyAttr = definition->removeAttribute(keyOption);
    auto valAttr = definition->removeAttribute(valOption);
    for (auto&& [key, val] : defaultEntries) {
        auto entry = result->append_child(section);
        entry.append_attribute(keyAttr.c_str()) = key.c_str();
        entry.append_attribute(valAttr.c_str()) = val.c_str();
    }
    return true;
}

bool ConfigDictionarySetup::updateItem(
    const std::vector<std::size_t>& indexList,
    const std::string& optItem,
    const std::shared_ptr<Config>& config,
    const std::shared_ptr<DictionaryOption>& value,
    const std::string& optKey,
    const std::string& optValue,
    const std::string& status) const
{
    auto i = indexList.at(0);
    auto keyIndex = getItemPath(indexList, { keyOption });
    auto valIndex = getItemPath(indexList, { valOption });
    auto configOption = config->getDictionaryOption(option);
    if (optItem == keyIndex || !status.empty()) {
        config->setOrigValue(keyIndex, optKey);
        if (status == STATUS_REMOVED && configOption.find(optKey) != configOption.end()) {
            config->setOrigValue(optItem, optKey);
            config->setOrigValue(valIndex, value->getDictionaryOption().at(optKey));
        }
        value->setKey(i, optValue);
        if (status == STATUS_RESET && !optValue.empty()) {
            value->setValue(i, config->getOrigValue(valIndex));
            log_debug("Reset Dictionary {} Value '{}'", valIndex, configOption.at(optKey));
        }
        log_debug("New Dictionary {} Key '{}'", keyIndex, optValue);
        return true;
    }
    if (optItem == valIndex) {
        if (status != STATUS_REMOVED && status != STATUS_KILLED && configOption.find(optKey) != configOption.end()) {
            config->setOrigValue(valIndex, value->getDictionaryOption().at(optKey));
            value->setValue(i, optValue);
            log_debug("New Dictionary {} Value '{}'", valIndex, config->getDictionaryOption(option).at(optKey));
        } else {
            value->setKey(i, ""); // key should already be removed
        }
        return true;
    }
    return false;
}

bool ConfigDictionarySetup::updateDetail(
    const std::string& optItem,
    std::string& optValue,
    const std::shared_ptr<Config>& config,
    const std::map<std::string, std::string>* arguments)
{
    if (startswith(optItem, xpath) && optionValue) {
        auto value = std::dynamic_pointer_cast<DictionaryOption>(optionValue);
        log_debug("Updating Dictionary Detail {} {} {}", xpath, optItem, optValue);

        auto indexList = extractIndexList(optItem);
        if (!indexList.empty()) {
            auto i = indexList.at(0);
            if (updateItem(indexList, optItem, config, value, value->getKey(i), optValue)) {
                return true;
            }
            std::string status = arguments && arguments->find("status") != arguments->end() ? arguments->at("status") : "";
            if (status == STATUS_REMOVED) {
                if (updateItem(indexList, optItem, config, value, value->getKey(i), "", status)) {
                    return true;
                }
            }
            if (status == STATUS_RESET) {
                if (updateItem(indexList, optItem, config, value, optValue, optValue, status)) {
                    return true;
                }
            }
            // new entry has parent xpath, value is in other entry
            if (status == STATUS_ADDED || status == STATUS_MANUAL) {
                return true;
            }
        } else {
            indexList.push_back(0);
        }

        std::size_t i = 0;
        for (auto&& [key, val] : value->getDictionaryOption()) {
            indexList[0] = i;
            if (updateItem(indexList, optItem, config, value, key, optValue)) {
                return true;
            }
            i++;
        }
    }
    return false;
}

std::string ConfigDictionarySetup::getItemPath(
    const std::vector<std::size_t>& indexList,
    const std::vector<ConfigVal>& propOptions,
    const std::string& propText) const
{
    auto opt = !propOptions.empty() ? definition->ensureAttribute(propOptions[0]) : "";
    if (indexList.empty()) {
        return fmt::format("{}/{}[_]/{}", xpath, definition->mapConfigOption(nodeOption), opt);
    }

    return fmt::format("{}/{}[{}]/{}", xpath, definition->mapConfigOption(nodeOption), indexList[0], opt);
}

std::string ConfigDictionarySetup::getItemPathRoot(bool prefix) const
{
    if (prefix)
        return xpath;
    return fmt::format("{}/{}", xpath, definition->mapConfigOption(nodeOption));
}

std::string ConfigDictionarySetup::getUniquePath() const
{
    if (!xpath)
        return fmt::format("{}", definition->mapConfigOption(nodeOption));
    return fmt::format("{}/{}", xpath, definition->mapConfigOption(nodeOption));
}

std::map<std::string, std::string> ConfigDictionarySetup::getXmlContent(
    const pugi::xml_node& optValue,
    const std::shared_ptr<Config>& config)
{
    std::map<std::string, std::string> result;
    if (initDict) {
        if (!initDict(optValue, result)) {
            throw_std_runtime_error("Init {} dictionary failed '{}'", xpath, optValue.name());
        }
    } else {
        if (!createOptionFromNode(config, optValue, result) && required) {
            throw_std_runtime_error("Init {} dictionary failed '{}'", xpath, optValue.name());
        }
    }
    if (result.empty()) {
        log_debug("{} assigning {} default values", xpath, defaultEntries.size());
        useDefault = true;
        result = defaultEntries;
    } else if (doExtend) {
        log_debug("{} extending by {} default values", xpath, defaultEntries.size());
        result.merge(defaultEntries);
    }
    if (notEmpty && result.empty()) {
        throw_std_runtime_error("Invalid dictionary {} empty '{}'", xpath, optValue.name());
    }
    return result;
}

std::string ConfigDictionarySetup::getCurrentValue() const
{
    auto dict = optionValue->getDictionaryOption();
    auto list = std::vector<std::string>();
    list.reserve(dict.size());
    for (auto&& [k, v] : dict)
        list.push_back(fmt::format("{}={}", k, v));
    return fmt::format("[{}]", fmt::join(list, ", "));
}

std::shared_ptr<ConfigOption> ConfigDictionarySetup::newOption(const std::map<std::string, std::string>& optValue)
{
    optionValue = std::make_shared<DictionaryOption>(optValue);
    return optionValue;
}

namespace {
// The web editor and persisted settings address XML rows by position. Keep even
// duplicate paths independent here; the catalog consumes their combined grants.
class WritableDirectoryOption : public ConfigOption {
public:
    struct Entry {
        std::string path;
        bool recursive {};
    };
    std::map<std::size_t, Entry> entries;

    std::map<std::string, std::string> getDictionaryOption(bool forEdit = false) const override
    {
        std::map<std::string, std::string> result;
        std::size_t next = 0;
        for (const auto& [index, entry] : entries) {
            if (forEdit) {
                // ConfigLoad enumerates these values consecutively, including removed slots.
                for (; next < index; ++next)
                    result.emplace(fmt::format("{:05d}", next), NO);
                result.emplace(fmt::format("{:05d}{}", index, entry.path), entry.recursive ? YES : NO);
                next = index + 1;
            } else if (!entry.path.empty()) {
                auto grant = result.try_emplace(entry.path, NO).first;
                if (entry.recursive)
                    grant->second = YES;
            }
        }
        return result;
    }
};

bool validWritableDirectory(const std::string& path)
{
    return path == "*" || std::filesystem::path(path).is_absolute();
}
}

void ConfigWritableDirectoriesSetup::makeOption(const pugi::xml_node& root, const std::shared_ptr<Config>& config,
    const std::map<std::string, std::string>* arguments)
{
    auto directories = std::make_shared<WritableDirectoryOption>();
    auto section = getXmlElement(root);
    if (section) {
        definition->findConfigSetup<ConfigBoolSetup>(ConfigVal::A_LIST_EXTEND)->getXmlContent(section, config);
        config->registerNode(section.path());
        auto name = definition->findConfigSetup(keyOption);
        auto recursive = definition->findConfigSetup<ConfigBoolSetup>(valOption);
        for (auto child : section.children(definition->mapConfigOption(nodeOption))) {
            auto path = name->getXmlContent(child, config, false);
            if (!validWritableDirectory(path))
                throw_std_runtime_error("Invalid writable playlist directory '{}'", path);
            directories->entries[directories->entries.size()] = { std::move(path), recursive->getXmlContent(child, config) };
        }
    }
    optionValue = directories;
    setOption(config);
}

void ConfigWritableDirectoriesSetup::makeOption(std::string, const std::shared_ptr<Config>&,
    const std::map<std::string, std::string>*)
{
    throw_std_runtime_error("{} requires add-path entries", xpath);
}

bool ConfigWritableDirectoriesSetup::updateDetail(const std::string& item, std::string& value, const std::shared_ptr<Config>& config,
    const std::map<std::string, std::string>* arguments)
{
    const auto indices = extractIndexList(item);
    if (indices.size() != 1 || !optionValue)
        return false;
    const auto index = indices.front();
    const auto parent = fmt::format("{}[{}]", getItemPathRoot(), index);
    const auto name = getItemPath(indices, { keyOption });
    const auto recursive = getItemPath(indices, { valOption });
    const auto statuses = arguments ? splitString(getValueOrDefault(*arguments, "status"), ',') : std::vector<std::string> {};
    const auto status = statuses.empty() ? std::string() : statuses.back();
    const bool row = item == parent || item == parent + "/";
    if (!row && item != name && item != recursive)
        return false;
    const bool removed = status == STATUS_KILLED || status == STATUS_REMOVED;
    if (row && !removed && status != STATUS_RESET)
        return status == STATUS_MANUAL || status == STATUS_ADDED;
    if (!removed && item == name && !validWritableDirectory(value) && !(value.empty() && status == STATUS_RESET))
        return false;
    const bool enabled = !removed && item == recursive && definition->findConfigSetup<ConfigBoolSetup>(valOption)->checkValue(value);
    auto directories = std::static_pointer_cast<WritableDirectoryOption>(optionValue);
    auto& entry = directories->entries[index];
    if (removed) {
        config->setOrigValue(name, entry.path);
        config->setOrigValue(recursive, std::string(entry.recursive ? YES : NO));
        entry = {};
        return true;
    }
    if (row) {
        entry.path = config->getOrigValue(name);
        entry.recursive = ConfigBoolSetup::isTrue(config->getOrigValue(recursive));
        return true;
    }
    if (item == name) {
        config->setOrigValue(item, entry.path);
        entry.path = value;
    } else {
        config->setOrigValue(item, std::string(entry.recursive ? YES : NO));
        entry.recursive = enabled;
    }
    return true;
}

std::string ConfigKeyedDictionarySetup::getOriginalKey(const std::string& item, const std::string& value)
{
    const auto indices = extractIndexList(item);
    if (indices.size() != 1 || !optionValue)
        return {};
    const auto index = indices.front();
    auto& key = originalKeys[index];
    if (key.empty()) {
        key = std::static_pointer_cast<DictionaryOption>(optionValue)->getKey(index);
        if (key.empty() && item == getItemPath(indices, { keyOption }))
            key = value;
    }
    return key;
}

void ConfigKeyedDictionarySetup::bindDatabaseKeys(std::vector<ConfigValue>& entries, const std::shared_ptr<Config>& config)
{
    const auto path = getUniquePath();
    originalKeys.clear();
    pendingValues.clear();
    std::map<std::size_t, std::vector<const ConfigValue*>> rows;
    for (const auto& entry : entries) {
        if (entry.key == path) {
            const auto indices = extractIndexList(entry.item);
            if (indices.size() == 1) {
                auto& fields = rows.try_emplace(indices.front()).first->second;
                fields.push_back(&entry);
            }
        }
    }
    auto dictionary = std::static_pointer_cast<DictionaryOption>(optionValue);
    std::set<std::string> bound;
    std::set<std::string> skipped;
    for (const auto& [index, fields] : rows) {
        const auto keyPath = getItemPath({ index }, { keyOption });
        std::string storedKey;
        std::string legacyKey;
        bool conflicting = false;
        for (const auto* field : fields) {
            if (!field->originalKey.empty()) {
                if (!storedKey.empty() && storedKey != field->originalKey)
                    conflicting = true;
                storedKey = field->originalKey;
            } else if (field->item == keyPath) {
                // Older added rows have a key attribute but no original_key column.
                const auto status = splitString(field->status, ',');
                if (!status.empty() && (status.back() == STATUS_MANUAL || status.back() == STATUS_ADDED || status.back() == STATUS_REMOVED || status.back() == STATUS_UNCHANGED))
                    legacyKey = field->value;
            }
        }
        originalKeys[index] = storedKey.empty() ? legacyKey : storedKey;
        auto& key = originalKeys.at(index);
        if (key.empty() || conflicting || bound.count(key)) {
            log_warning("Cannot identify a unique original dictionary key for {}[{}]; retaining its stored edits for correction", path, index);
            key.clear();
            for (const auto* field : fields)
                skipped.insert(field->item);
        } else {
            bound.insert(key);
        }
        if (!dictionary->bindKey(index, key)) {
            config->setOrigValue(keyPath, std::string());
            config->setOrigValue(getItemPath({ index }, { valOption }), std::string());
        }
    }
    entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const auto& entry) { return skipped.count(entry.item); }), entries.end());
}

bool ConfigKeyedDictionarySetup::updateDetail(const std::string& item, std::string& value, const std::shared_ptr<Config>& config,
    const std::map<std::string, std::string>* arguments)
{
    const auto indices = extractIndexList(item);
    if (indices.size() != 1 || !optionValue)
        return false;
    const auto index = indices.front();
    const auto keyPath = getItemPath(indices, { keyOption });
    const auto valPath = getItemPath(indices, { valOption });
    const auto parent = fmt::format("{}[{}]", getUniquePath(), index);
    if (item != keyPath && item != valPath && item != parent && item != parent + "/")
        return false;
    auto dictionary = std::static_pointer_cast<DictionaryOption>(optionValue);
    const auto key = dictionary->getKey(index);
    const auto statuses = arguments ? splitString(getValueOrDefault(*arguments, "status"), ',') : std::vector<std::string> {};
    const auto status = statuses.empty() ? std::string() : statuses.back();
    if (status == STATUS_REMOVED)
        return updateItem(indices, parent, config, dictionary, key, "", status);
    if (status == STATUS_KILLED || (status == STATUS_RESET && item != valPath)) {
        const auto original = config->getOrigValue(keyPath);
        dictionary->setKey(index, original);
        if (!original.empty() && (key.empty() || status == STATUS_KILLED))
            dictionary->setValue(index, config->getOrigValue(valPath));
        if (original.empty())
            originalKeys.erase(index);
        pendingValues.erase(index);
        return true;
    }
    if (item == parent || item == parent + "/")
        return status == STATUS_ADDED || status == STATUS_MANUAL;
    if (item == valPath && key.empty()) {
        pendingValues[index] = value;
        return true;
    }
    if (item == keyPath && key != value && config->getDictionaryOption(option).count(value)) {
        if (key.empty())
            originalKeys.erase(index);
        log_warning("Cannot rename {}: the destination mapping already exists", item);
        return false;
    }
    const bool updated = updateItem(indices, item, config, dictionary, key, value);
    auto pending = pendingValues.find(index);
    if (updated && item == keyPath && !value.empty() && pending != pendingValues.end()) {
        dictionary->setValue(index, std::move(pending->second));
        pendingValues.erase(pending);
    }
    return updated;
}
