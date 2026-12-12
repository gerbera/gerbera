/*GRB*

    Gerbera - https://gerbera.io/

    config_options.cc - this file is part of Gerbera.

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

/// @file config/config_options.cc

#define GRB_LOG_FAC GrbLogFacility::config
#include "config_options.h" // API

#include "config_setup.h"
#include "util/fmt_compat.h"

#include <algorithm>
#include <string_view>

// ConfigLoad strips the five-digit slot prefix after the map has sorted the rows.
static std::string dictionaryEditKey(std::size_t index, std::string_view key = "")
{
    return fmt::format("{:05d}{}", index, key);
}

std::size_t DictionaryOption::getEditSize() const
{
    return indexMap.empty() ? 0 : indexMap.rbegin()->first + 1;
}

std::map<std::string, std::string> DictionaryOption::getDictionaryOption(bool forEdit) const
{
    if (!forEdit)
        return option;

    std::map<std::string, std::string> editOption;
    auto editSize = getEditSize();
    for (std::size_t i = 0; i < editSize; i++) {
        const auto key = getKey(i);
        const auto value = option.find(key);
        if (!key.empty() && value != option.end()) {
            editOption[dictionaryEditKey(i, key)] = value->second;
        } else {
            editOption[dictionaryEditKey(i)] = "";
        }
    }
    return editOption;
}

// Keep the stored editor slot attached to its key when XML or built-in defaults move.
bool DictionaryOption::bindKey(std::size_t index, const std::string& key)
{
    auto& slot = indexMap[index];
    if (slot == key)
        return !key.empty();
    auto existing = std::find_if(indexMap.begin(), indexMap.end(), [&](const auto& entry) { return entry.second == key; });
    if (!key.empty() && existing != indexMap.end()) {
        slot.swap(existing->second);
        return true;
    }
    if (!slot.empty())
        indexMap[getEditSize()] = std::move(slot);
    slot = key;
    if (!key.empty())
        option.try_emplace(key);
    return false;
}

void DictionaryOption::setKey(std::size_t keyIndex, const std::string& newKey)
{
    auto& key = indexMap[keyIndex];
    if (newKey.empty()) {
        option.erase(key);
        key.clear(); // Keep the editor slot available for reset.
        return;
    }
    auto old = option.extract(key);
    key = newKey;
    option[newKey] = old.empty() ? std::string() : std::move(old.mapped());
}

void DictionaryOption::setValue(std::size_t keyIndex, std::string value)
{
    if (!indexMap.at(keyIndex).empty()) {
        option[indexMap.at(keyIndex)] = std::move(value);
    }
}

std::map<std::string, std::string> WritableDirectoryOption::getDictionaryOption(bool forEdit) const
{
    std::map<std::string, std::string> result;
    std::size_t next = 0;
    for (const auto& [index, entry] : entries) {
        if (forEdit) {
            // ConfigLoad enumerates these values consecutively, including removed slots.
            for (; next < index; ++next)
                result.emplace(dictionaryEditKey(next), NO);
            result.emplace(dictionaryEditKey(index, entry.path), entry.recursive ? YES : NO);
            next = index + 1;
        } else if (!entry.path.empty()) {
            if (entry.recursive)
                result[entry.path] = YES;
            else
                result.try_emplace(entry.path, NO);
        }
    }
    return result;
}

std::vector<std::vector<std::pair<std::string, std::string>>> VectorOption::getVectorOption(bool forEdit) const
{
    if (!forEdit)
        return option;

    std::vector<std::vector<std::pair<std::string, std::string>>> editOption;
    auto editSize = getEditSize();
    editOption.reserve(editSize);
    for (std::size_t i = 0; i < editSize; i++) {
        editOption.push_back((indexMap.find(i) != indexMap.end() && indexMap.at(i) < std::numeric_limits<std::size_t>::max()) ? option.at(indexMap.at(i)) : std::vector<std::pair<std::string, std::string>>());
    }
    return editOption;
}

std::size_t VectorOption::getEditSize() const
{
    if (indexMap.empty()) {
        return 0;
    }
    return std::max_element(indexMap.begin(), indexMap.end(), [](auto a, auto b) { return (a.first < b.first); })->first + 1;
}

void VectorOption::setKey(std::size_t optionIndex, std::size_t entryIndex, std::string key)
{
    if (optionIndex < indexMap.size() && entryIndex < option.at(indexMap.at(optionIndex)).size()) {
        option.at(indexMap.at(optionIndex)).at(entryIndex).first = std::move(key);
    }
}

void VectorOption::setValue(std::size_t optionIndex, std::size_t entryIndex, std::string value)
{
    if (optionIndex < indexMap.size() && entryIndex < option.at(indexMap.at(optionIndex)).size()) {
        option.at(indexMap.at(optionIndex)).at(entryIndex).second = std::move(value);
    }
}

std::vector<std::string> ArrayOption::getArrayOption(bool forEdit) const
{
    if (!forEdit)
        return option;

    auto editSize = getEditSize();
    std::vector<std::string> editOption;
    editOption.reserve(editSize);
    for (std::size_t i = 0; i < editSize; i++) {
        editOption.push_back((indexMap.find(i) != indexMap.end() && indexMap.at(i) < std::numeric_limits<std::size_t>::max()) ? option[indexMap.at(i)] : "");
    }
    return editOption;
}

void ArrayOption::setItem(std::size_t index, const std::string& value)
{
    auto editSize = getEditSize();
    if (indexMap.find(index) != indexMap.end() && value.empty()) {
        option.erase(option.begin() + indexMap[index]);
        indexMap[index] = std::numeric_limits<std::size_t>::max();
        for (std::size_t i = index + 1; i < editSize; i++) {
            if (indexMap[i] < std::numeric_limits<std::size_t>::max()) {
                indexMap[i]--;
            }
        }
        for (std::size_t i = editSize - 1; i >= origSize; i--) {
            if (indexMap[i] == std::numeric_limits<std::size_t>::max())
                indexMap.erase(i);
            else {
                break;
            }
        }
    } else if (indexMap.find(index) != indexMap.end()) {
        if (indexMap[index] == std::numeric_limits<std::size_t>::max()) {
            for (std::size_t i = editSize - 1; i > index; i--) {
                if (indexMap[i] < std::numeric_limits<std::size_t>::max()) {
                    indexMap[index] = indexMap[i];
                    indexMap[i]++;
                }
            }
            if (indexMap[index] == std::numeric_limits<std::size_t>::max()) {
                for (std::size_t i = 0; i < index; i++) {
                    if (indexMap[i] < std::numeric_limits<std::size_t>::max()) {
                        indexMap[index] = indexMap[i] + 1;
                    }
                }
            }
            if (indexMap[index] == std::numeric_limits<std::size_t>::max() || indexMap[index] > option.size()) {
                indexMap[index] = option.size();
            }
            option.insert(option.begin() + indexMap[index], value);
        } else {
            if (indexMap.find(index) == indexMap.end() || indexMap[index] == std::numeric_limits<std::size_t>::max() || indexMap[index] >= option.size()) {
                indexMap[index] = option.size();
                option.push_back(value);
            } else {
                option.at(indexMap[index]) = value;
            }
        }
    } else if (!value.empty()) {
        option.push_back(value);
        indexMap[index] = option.size() - 1;
    }
}

std::size_t ArrayOption::getEditSize() const
{
    if (indexMap.empty()) {
        return 0;
    }
    return std::max_element(indexMap.begin(), indexMap.end(), [](auto a, auto b) { return (a.first < b.first); })->first + 1;
}
