/*GRB*

    Gerbera - https://gerbera.io/

    test_sql_generators.cc - this file is part of Gerbera.

    Copyright (C) 2021-2026 Gerbera Contributors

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

/// \file test_sql_generators.cc
#include "database/sql_database.h"

#include "database/db_param.h"
#include "database/sqlite3/sl_result.h"
#include "sqlite_config_fake.h"

#include <fmt/core.h>
#include <functional>
#include <gtest/gtest.h>

class TestDatabase : public SQLDatabase {
public:
    using SQLDatabase::identifier;
    using SQLDatabase::init;

    TestDatabase(const std::shared_ptr<Config>& config, const std::shared_ptr<Mime>& mime, const std::shared_ptr<ConverterManager>& converterManager)
        : SQLDatabase(config, mime, converterManager)
    {
        table_quote_begin = '[';
        table_quote_end = ']';
    }

    void storeInternalSetting(const std::string& key, const std::string& value) override { }

    bool threadCleanupRequired() const override { return false; }

    void threadCleanup() override { }

    std::shared_ptr<Database> getSelf() override { return this->shared_from_this(); }

    void shutdownDriver() override { }

    void dropTables() override { }

    std::string quote(const std::string& str) const override
    {
        if (onQuote)
            onQuote(str);
        return fmt::format("\"{}\"", str);
    }

    void del(std::string_view tableName, const std::string& clause, const std::vector<int>& values) override
    {
        auto query = clause.empty() ? fmt::format("DELETE FROM {}", identifier(std::string(tableName))) : fmt::format("DELETE FROM {} WHERE {}", identifier(std::string(tableName)), clause);
        lastStatement = query;
    }

    void execOnly(const std::string& query) override
    {
        lastStatement = query;
    }

    void execOnTable(std::string_view tableName, const std::string& query, int objId) override
    {
        lastStatement = query;
    }

    int exec(const std::string& query, const std::string& getLastInsertId = "") override
    {
        lastStatement = query;
        return 0;
    }

    void _exec(const std::string& query) override
    {
        lastStatement = query;
    }

    std::shared_ptr<SQLResult> select(const std::string& query) override
    {
        lastStatement = query;
        ++selectCount;
        return std::make_shared<Sqlite3Result>();
    }

    void execMultiStatement(const std::vector<std::string>&) override { }

    std::string lastStatement;
    int selectCount = 0;
    std::function<void(const std::string&)> onQuote;
};

class DatabaseTest : public ::testing::Test {
public:
    void SetUp() override
    {
        config = std::make_shared<SqliteConfigFake>();
        database = std::make_shared<TestDatabase>(config, mime, converterManager);
    }

    void TearDown() override
    {
        database = {};
    }

protected:
    std::shared_ptr<Config> config;
    std::shared_ptr<Mime> mime;
    std::shared_ptr<ConverterManager> converterManager;
    std::shared_ptr<TestDatabase> database;
};

TEST_F(DatabaseTest, BasicFormattingTest)
{
    EXPECT_EQ(database->quote("123"), "\"123\"");
    EXPECT_EQ(fmt::to_string(database->identifier("id")), "[id]");
}

TEST_F(DatabaseTest, OverlappingSearchesKeepMetadataJoins)
{
    database->init();
    bool nested = false;
    // Interleave a second search after the first has registered its metadata JOIN.
    database->onQuote = [&](const std::string& value) {
        if (value == "outer") {
            SearchParam inner { "0", R"(upnp:class = "object.item")", "", 0, 0, false, "" };
            database->search(inner);
            nested = true;
            EXPECT_EQ(database->lastStatement.find("meta_query"), std::string::npos);
        }
    };
    SearchParam outer { "0", R"(upnp:artist = "outer")", "", 0, 0, false, "" };
    database->search(outer);
    ASSERT_TRUE(nested);
    EXPECT_NE(database->lastStatement.find("LEFT JOIN [mt_metadata] [meta_query0] ON [c].[id] = [meta_query0].[item_id]"), std::string::npos);
    EXPECT_NE(database->lastStatement.find("[meta_query0].[property_name]='upnp:artist'"), std::string::npos);
}

TEST_F(DatabaseTest, SearchRestrictsMetadataJoinsBeforeFiltering)
{
    database->init();
    SearchParam param { "0", R"(upnp:artist contains "artist" or upnp:album exists false)", "", 0, 1, false, "" };
    database->search(param);

    const auto& sql = database->lastStatement;
    auto where = sql.find(" WHERE ");
    ASSERT_NE(where, std::string::npos);
    // Alias numbering depends on operand evaluation order.
    EXPECT_LT(sql.find("[property_name]='upnp:artist'"), where);
    EXPECT_LT(sql.find("[property_name]='upnp:album'"), where);
    EXPECT_NE(sql.find("[property_name]='upnp:album' AND ", where), std::string::npos);
    EXPECT_NE(sql.find("[property_value] IS NULL", where), std::string::npos);
}

TEST_F(DatabaseTest, ShortcutsSkipCountAndCaseFolding)
{
    database->init();
    const auto before = database->selectCount;
    database->getShortcuts();
    EXPECT_EQ(database->selectCount - before, 1);
    EXPECT_NE(database->lastStatement.find("[property_name]='upnp:shortcut' AND [meta_query0].[property_value]!=\"\""), std::string::npos);

    SearchParam param { "0", R"(upnp:artist = "" or upnp:album != "Live")", "", 0, 1, false, "" };
    database->search(param);
    EXPECT_EQ(database->selectCount - before, 3);
    EXPECT_NE(database->lastStatement.find("[property_value]=\"\""), std::string::npos);
    EXPECT_NE(database->lastStatement.find("!=LOWER(\"Live\")"), std::string::npos);
}

TEST_F(DatabaseTest, SearchOrdersTiesBeforePaging)
{
    database->init();
    SearchParam param { "0", R"(upnp:artist contains "Sven")", "", 7, 50, false, "" };
    database->search(param);
    EXPECT_NE(database->lastStatement.find(" COLLATE BINARY ASC, [c].[id] ASC LIMIT 50 OFFSET 7"), std::string::npos);

    SearchParam sorted { "1", R"(upnp:artist contains "Sven")", "-upnp:artist,+upnp:originalTrackNumber,-@id", 1, 5, false, "" };
    database->search(sorted);
    const auto& sql = database->lastStatement;
    EXPECT_NE(sql.find("[meta_prop0].[property_value] COLLATE BINARY DESC"), std::string::npos);
    EXPECT_NE(sql.find("[c].[part_number] ASC, ([c].[track_number] IS NOT NULL) ASC, [c].[track_number] ASC, [c].[id] DESC LIMIT 5 OFFSET 1"), std::string::npos);
}

TEST_F(DatabaseTest, UpdateTest)
{
    database->execOnly("UPDATE [Table] SET [a] = 4, [b] = 101 WHERE [id] = 1234");
    /*
        "Table",
        { ColumnUpdate(database->identifier("a"), "4"), ColumnUpdate(database->identifier("b"), "101") },
        "id", 1234;
    */
    EXPECT_EQ(database->lastStatement, "UPDATE [Table] SET [a] = 4, [b] = 101 WHERE [id] = 1234");
}

TEST_F(DatabaseTest, DeleteTest)
{
    database->deleteAll("Table");
    EXPECT_EQ(database->lastStatement, "DELETE FROM [Table]");

    database->deleteRow("Table", "id", 123);
    EXPECT_EQ(database->lastStatement, "DELETE FROM [Table] WHERE [id] = 123");

    database->deleteRow("Table", "id", std::string("Text"));
    EXPECT_EQ(database->lastStatement, "DELETE FROM [Table] WHERE [id] = \"Text\"");

    database->deleteRows("Table", "id", { 1, 2, 3 });
    EXPECT_EQ(database->lastStatement, "DELETE FROM [Table] WHERE [id] IN (1,2,3)");
}
