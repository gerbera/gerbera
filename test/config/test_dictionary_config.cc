/*GRB*

    Gerbera - https://gerbera.io/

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
*/

#include "playlist_import_test.h"

#include "config/config.h"
#include "config/config_definition.h"
#include "config/config_setup.h"
#include "config/config_val.h"
#include "content/content.h"
#include "context.h"
#include "database/sql_database.h"
#include "upnp/xml_builder.h"
#include "util/tools.h"
#include "util/url_utils.h"
#include "web/web_request_handler.h"

#include <algorithm>
#include <exception>
#include <fmt/format.h>
#include <gtest/gtest.h>
#include <initializer_list>
#include <json/json.h>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class DictionaryConfigUpgrade : public PlaylistImportTest {
protected:
    using Mappings = std::map<std::string, std::string>;
    const std::string path = "/import/mappings/mimetype-contenttype/treat";
    std::string sid;

    Json::Value request(Mappings params) const
    {
        if (!sid.empty())
            params.emplace(Web::SID, sid);
        const auto target = fmt::format("/{}?{}", CONTENT_UI_HANDLER, URLUtils::dictEncode(params));
        std::string body;
        try {
            body = webResponse(target);
            std::istringstream input(body);
            Json::Value result;
            input >> result;
            if (!result["success"].asBool())
                throw std::runtime_error(result["error"]["text"].asString());
            return result;
        } catch (const std::exception& error) {
            throw std::runtime_error(fmt::format("{} failed ({} response bytes): {}", params.at("req_type"), body.size(), error.what()));
        }
    }

    void openEditor(const Mappings& mappings)
    {
        auto node = document.select_node("/config/import/mappings/mimetype-contenttype").node();
        ASSERT_TRUE(node);
        node.remove_children();
        auto extend = node.attribute("extend");
        (extend ? extend : node.append_attribute("extend")).set_value("no");
        for (const auto& [key, value] : mappings) {
            auto treat = node.append_child("treat");
            treat.append_attribute("mimetype") = key.c_str();
            treat.append_attribute("as") = value.c_str();
        }
        start("grb");
        sid.clear();
        sid = request({ { "req_type", "auth" }, { "action", "get_sid" } })[Web::SID].asString();
        ASSERT_FALSE(sid.empty());
    }

    std::map<std::string, Json::Value> loadSlots(const std::string& root) const
    {
        const auto items = request({ { "req_type", "config_load" } })["values"]["item"];
        std::map<std::string, Json::Value> slots;
        for (const auto& field : items) {
            const auto item = field["item"].asString();
            if (!startswith(item, root + "[") || startswith(item, root + "[_]"))
                continue;
            constexpr std::string_view separator = "/attribute::";
            const auto attr = item.find(separator);
            if (attr != std::string::npos)
                slots[item.substr(0, attr)][item.substr(attr + separator.size())] = field;
        }
        return slots;
    }

    std::map<std::string, Json::Value> checkMappings(const Mappings& expected) const
    {
        std::map<std::string, Json::Value> entries;
        Mappings actual;
        for (const auto& [slot, fields] : loadSlots(path)) {
            const auto key = fields["mimetype"]["value"].asString();
            if (!key.empty()) {
                EXPECT_TRUE(entries.emplace(key, fields).second) << slot;
                actual[key] = fields["as"]["value"].asString();
            }
        }
        EXPECT_EQ(actual, expected);
        return entries;
    }

    struct Edit {
        Json::Value field;
        std::string status;
        std::string value;
    };

    void save(std::initializer_list<Edit> edits) const
    {
        Mappings params { { "req_type", "config_save" }, { "changedCount", std::to_string(edits.size()) } };
        std::size_t index = 0;
        for (const auto& [field, status, value] : edits) {
            const auto prefix = fmt::format("data[{}]", index++);
            params[prefix + "[id]"] = field["id"].asString();
            params[prefix + "[item]"] = field["item"].asString();
            params[prefix + "[status]"] = status;
            params[prefix + "[value]"] = value;
            const auto original = field["origValue"].asString();
            params[prefix + "[origValue]"] = original.empty() ? field["value"].asString() : original;
        }
        request(std::move(params));
    }
};

TEST_F(DictionaryConfigUpgrade, RestoresSavedMappingsByKey)
{
    const Mappings original { { "audio/flac", "flac" }, { "audio/ogg", "ogg" }, { "image/jpeg", "jpg" }, { "video/mp4", "mp4" } };
    ASSERT_NO_FATAL_FAILURE(openEditor(original));
    auto entries = checkMappings(original);
    const auto removed = entries.at("image/jpeg");
    save({ { entries.at("audio/flac")["as"], "changed", "pcm" },
        { entries.at("audio/ogg")["mimetype"], "changed", "audio/custom-ogg" },
        { removed["mimetype"], "removed", "image/jpeg" }, { removed["as"], "removed", "jpg" } });

    // Old releases stored fields separately with no original_key. Two slots have no usable identity.
    const std::vector<ConfigValue> legacy {
        { path, path + "[4]/attribute::as", "aiff", "manual" },
        { path, path + "[4]/attribute::mimetype", "audio/aiff", "manual" },
        { path, path + "[5]/attribute::as", "manual-webm", "manual" },
        { path, path + "[5]/attribute::mimetype", "video/webm", "manual" },
        { path, path + "[3]/attribute::as", "unresolved-value", "changed" },
        { path, path + "[6]/attribute::mimetype", "audio/unresolved-name", "changed" },
    };
    {
        auto sql = std::static_pointer_cast<SQLDatabase>(database);
        for (const auto& row : legacy)
            sql->execOnly(fmt::format("INSERT INTO grb_config_value (item, key, item_value, status) VALUES ({}, {}, {}, {})",
                sql->quote(row.item), sql->quote(row.key), sql->quote(row.value), sql->quote(row.status)));
    }
    stop();

    auto upgraded = original;
    upgraded.insert({ { "application/ogg", "ogg" }, { "audio/mp4", "mp4" }, { "video/webm", "mkv" } });
    ASSERT_NO_FATAL_FAILURE(openEditor(upgraded));
    auto restored = upgraded;
    restored["audio/aiff"] = "aiff";
    restored["video/webm"] = "manual-webm";
    auto edited = restored;
    edited.erase("audio/ogg");
    edited.erase("image/jpeg");
    edited["audio/custom-ogg"] = "ogg";
    edited["audio/flac"] = "pcm";
    entries = checkMappings(edited);
    save({ { entries.at("audio/flac")["as"], "changed", "mp3" } });
    edited["audio/flac"] = "mp3";
    entries = checkMappings(edited);
    save({ { entries.at("audio/flac")["as"], "reset", "flac" }, { entries.at("audio/custom-ogg")["mimetype"], "reset", "audio/ogg" },
        { removed["mimetype"], "reset", "image/jpeg" }, { removed["as"], "reset", "jpg" } });
    checkMappings(restored);
    stop();

    ASSERT_NO_FATAL_FAILURE(openEditor(upgraded));
    checkMappings(restored);
    const auto stored = database->getConfigValues();
    for (const auto& row : legacy) {
        const auto match = std::find_if(stored.begin(), stored.end(), [&](const auto& entry) { return entry.item == row.item; });
        ASSERT_NE(match, stored.end()) << row.item;
        EXPECT_EQ(match->key, row.key);
        EXPECT_EQ(match->value, row.value);
        EXPECT_EQ(match->status, row.status);
        EXPECT_TRUE(match->originalKey.empty());
    }
}

#ifdef HAVE_JS
TEST_F(DictionaryConfigUpgrade, RestoresLegacyWritableDirectoriesAtTheirOriginalEditorSlots)
{
    const std::string option = "/import/writable-playlist-directories";
    const std::string rows = option + "/add-path";
    auto imports = document.child("config").child("import");
    imports.remove_child("writable-playlist-directories");
    auto paths = imports.append_child("writable-playlist-directories");
    paths.append_child("add-path").append_attribute("name") = "/z";
    auto sibling = paths.append_child("add-path");
    sibling.append_attribute("name") = "/a";
    sibling.append_attribute("recursive") = "yes";
    ASSERT_NO_FATAL_FAILURE(openEditor({}));
    database->updateConfigValue(option, rows + "[0]/attribute::name", "/changed", "changed");
    database->updateConfigValue(option, rows + "[3]/attribute::name", "/a", "manual");
    database->updateConfigValue(option, rows + "[4]/attribute::name", "/extra", "manual");
    stop();
    ASSERT_NO_FATAL_FAILURE(openEditor({}));
    const auto context = content->getContext();
    const auto activeConfig = context->getConfig();
    const auto id = ConfigVal::IMPORT_PLAYLISTS_WRITABLE_DIRECTORIES;
    Mappings expected { { "/a", "yes" }, { "/changed", "no" }, { "/extra", "no" } };
    EXPECT_EQ(activeConfig->getDictionaryOption(id), expected);

    const auto slots = loadSlots(rows);
    EXPECT_EQ(slots.at(rows + "[1]")["recursive"]["value"].asString(), "yes");
    EXPECT_EQ(slots.at(rows + "[2]")["name"]["value"].asString(), "");
    EXPECT_EQ(slots.at(rows + "[3]")["name"]["value"].asString(), "/a");
    EXPECT_EQ(slots.at(rows + "[3]")["recursive"]["value"].asString(), "no");
    const auto& extra = slots.at(rows + "[4]");
    EXPECT_EQ(extra["name"]["value"].asString(), "/extra");
    save({ { extra["recursive"], "changed", "yes" } });
    expected["/extra"] = "yes";
    EXPECT_EQ(activeConfig->getDictionaryOption(id), expected);

    auto setup = context->getDefinition()->findConfigSetup(id);
    const auto flag = rows + "[4]/attribute::recursive";
    const Mappings arguments { { "status", "" } };
    std::string value = "no";
    EXPECT_TRUE(setup->updateDetail(flag, value, activeConfig, &arguments));
    expected["/extra"] = "no";
    value = "relative";
    EXPECT_FALSE(setup->updateDetail(rows + "[0]/attribute::name", value, activeConfig, &arguments));
    value = "sometimes";
    EXPECT_THROW(setup->updateDetail(flag, value, activeConfig, &arguments), std::runtime_error);
    EXPECT_THROW(setup->makeOption(value, activeConfig), std::runtime_error);
    EXPECT_EQ(activeConfig->getDictionaryOption(id), expected);
}
#endif
