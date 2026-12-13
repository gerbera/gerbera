/*GRB*

    Gerbera - https://gerbera.io/

    config_setup_writable_directories.cc - this file is part of Gerbera.

    Copyright (C) 2026 Gerbera Contributors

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

/// @file config/setup/config_setup_writable_directories.cc
#define GRB_LOG_FAC GrbLogFacility::config

#include "config_setup_writable_directories.h" // API

#include "config/config_definition.h"
#include "config/config_options.h"
#include "config/config_val.h"
#include "config_setup_bool.h"
#include "exceptions.h"
#include "util/logger.h"

#include <filesystem>
#include <pugixml.hpp>
#include <utility>

static bool validWritableDirectory(const std::string& path)
{
    return path == "*" || std::filesystem::path(path).is_absolute();
}

void ConfigWritableDirectoriesSetup::makeOption(
    const pugi::xml_node& root,
    const std::shared_ptr<Config>& config,
    const std::optional<std::map<std::string, std::string>>)
{
    auto directories = std::make_shared<WritableDirectoryOption>();
    auto section = getXmlElement(root);
    if (section) {
        definition->findConfigSetup<ConfigBoolSetup>(ConfigVal::A_LIST_EXTEND)->getXmlContent(section, config);
        config->registerNode(section.path());
        auto name = definition->findConfigSetup(keyOption);
        auto recursive = definition->findConfigSetup<ConfigBoolSetup>(valOption);
        std::size_t index = 0;
        for (auto child : section.children(definition->mapConfigOption(nodeOption))) {
            auto path = name->getXmlContent(child, config, false);
            if (!validWritableDirectory(path))
                throw_std_runtime_error("Invalid writable playlist directory '{}'", path);
            directories->getOrCreateEntry(index++) = { std::move(path), recursive->getXmlContent(child, config) };
        }
    }
    optionValue = std::move(directories);
    setOption(config);
}

void ConfigWritableDirectoriesSetup::makeOption(
    std::string,
    const std::shared_ptr<Config>&,
    const std::optional<std::map<std::string, std::string>>)
{
    throw_std_runtime_error("{} requires add-path entries", xpath);
}

bool ConfigWritableDirectoriesSetup::updateDetail(
    const std::string& item,
    std::string& value,
    const std::shared_ptr<Config>& config,
    const std::optional<std::map<std::string, std::string>> arguments)
{
    const auto indices = extractIndexList(item);
    if (indices.size() != 1 || !optionValue)
        return false;
    const auto index = indices.front();
    const auto parent = fmt::format("{}[{}]", getItemPathRoot(), index);
    const auto name = getItemPath(indices, { keyOption });
    const auto recursive = getItemPath(indices, { valOption });
    const bool row = item == parent || item == parent + "/";
    if (!row && item != name && item != recursive)
        return false;
    const auto status = arguments ? getItemStatus(*arguments) : std::string();
    const bool removed = status == STATUS_KILLED || status == STATUS_REMOVED;
    if (row && !removed && status != STATUS_RESET)
        return status == STATUS_MANUAL || status == STATUS_ADDED;
    if (!removed && item == name && !validWritableDirectory(value) && !(value.empty() && status == STATUS_RESET))
        return false;
    const bool enabled = !removed && item == recursive && definition->findConfigSetup<ConfigBoolSetup>(valOption)->checkValue(value);
    auto directories = std::static_pointer_cast<WritableDirectoryOption>(optionValue);
    auto& entry = directories->getOrCreateEntry(index);
    if (removed || item == name)
        config->setOrigValue(name, entry.path);
    if (removed || item == recursive)
        config->setOrigValue(recursive, std::string(entry.recursive ? YES : NO));
    if (removed) {
        entry = {};
    } else if (row) {
        entry.path = config->getOrigValue(name);
        entry.recursive = ConfigBoolSetup::isTrue(config->getOrigValue(recursive));
    } else if (item == name) {
        entry.path = value;
    } else {
        entry.recursive = enabled;
    }
    return true;
}
