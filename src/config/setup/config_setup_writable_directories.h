/*GRB*

    Gerbera - https://gerbera.io/

    config_setup_writable_directories.h - this file is part of Gerbera.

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

/// @file config/setup/config_setup_writable_directories.h
/// @brief Definition of the ConfigWritableDirectoriesSetup class.

#ifndef __CONFIG_SETUP_WRITABLE_DIRECTORIES_H__
#define __CONFIG_SETUP_WRITABLE_DIRECTORIES_H__

#include "config_setup_dictionary.h"

/// @brief Writable physical directories, retaining the editor slots of the legacy path array.
class ConfigWritableDirectoriesSetup : public ConfigDictionarySetup {
public:
    using ConfigDictionarySetup::ConfigDictionarySetup;
    // Keep the database key of the original path array.
    std::string getUniquePath() const override { return ConfigSetup::getUniquePath(); }
    void makeOption(
        const pugi::xml_node& root,
        const std::shared_ptr<Config>& config,
        const std::optional<std::map<std::string, std::string>> arguments = {}) override;
    void makeOption(
        std::string value,
        const std::shared_ptr<Config>& config,
        const std::optional<std::map<std::string, std::string>> arguments = {}) override;
    bool updateDetail(
        const std::string& item,
        std::string& value,
        const std::shared_ptr<Config>& config,
        const std::optional<std::map<std::string, std::string>> arguments = {}) override;
};

#endif // __CONFIG_SETUP_WRITABLE_DIRECTORIES_H__
