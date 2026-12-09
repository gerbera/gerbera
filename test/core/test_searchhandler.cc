/*GRB*

    Gerbera - https://gerbera.io/

    test_searchhandler.cc - this file is part of Gerbera.

    Copyright (C) 2018-2026 Gerbera Contributors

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

#include "../mock/database_mock.h"
#include "config/config_setup.h"
#include "database/search_handler.h"
#include "exceptions.h"
#include "metadata/metadata_enums.h"
#include "upnp/clients.h"

#include <gtest/gtest.h>
#include <regex>

using upVecUpST = std::unique_ptr<std::vector<std::unique_ptr<SearchToken>>>;
static decltype(auto) getAllTokens(const std::string& input)
{
    SearchLexer lexer { input };
    upVecUpST searchTokens = std::make_unique<std::vector<std::unique_ptr<SearchToken>>>();
    std::unique_ptr<SearchToken> searchToken = nullptr;
    bool gotToken;
    do {
        searchToken = lexer.nextToken();
        gotToken = !!searchToken;
        if (searchToken)
            searchTokens->push_back(std::move(searchToken));
    } while (gotToken);
    return searchTokens;
}

::testing::AssertionResult executeSearchLexerTest(const std::string& input,
    const std::vector<std::pair<std::string, TokenType>>& expectedTokens)
{
    auto tokens = getAllTokens(input);
    if (expectedTokens.size() != tokens->size())
        return ::testing::AssertionFailure() << "Expected " << expectedTokens.size() << " tokens, got " << tokens->size();
    for (unsigned i = 0; i < tokens->size(); i++) {
        if (expectedTokens.at(i).first != tokens->at(i)->getValue())
            return ::testing::AssertionFailure() << "Token " << i << ": expected ["
                                                 << expectedTokens.at(i).first
                                                 << "], got ["
                                                 << tokens->at(i)->getValue() << "]";

        if (expectedTokens.at(i).second != tokens->at(i)->getType())
            return ::testing::AssertionFailure() << "Token type " << i << ": expected ["
                                                 << static_cast<int>(expectedTokens.at(i).second)
                                                 << "], got ["
                                                 << static_cast<int>(tokens->at(i)->getType()) << "]";
    }
    return ::testing::AssertionSuccess();
}

TEST(SearchLexer, OneSimpleTokenRecognized)
{
    auto tokens = getAllTokens("=");
    EXPECT_EQ(1, tokens->size());
    EXPECT_EQ(SearchToken(TokenType::COMPAREOP, "="), *tokens->at(0));

    tokens = getAllTokens("!=");
    EXPECT_EQ(1, tokens->size());
    EXPECT_EQ(SearchToken(TokenType::COMPAREOP, "!="), *tokens->at(0));

    tokens = getAllTokens(">");
    EXPECT_EQ(1, tokens->size());
    EXPECT_EQ(SearchToken(TokenType::COMPAREOP, ">"), *tokens->at(0));

    tokens = getAllTokens("(");
    EXPECT_EQ(1, tokens->size());
    EXPECT_EQ(SearchToken(TokenType::LPAREN, "("), *tokens->at(0));
}

TEST(SearchLexer, OneComplexTokenRecognized)
{
    auto tokens = getAllTokens("\"");
    EXPECT_EQ(1, tokens->size());
    EXPECT_STREQ("\"", tokens->at(0)->getValue().c_str());
    EXPECT_EQ(1, tokens->at(0)->getValue().length());
    EXPECT_EQ(TokenType::DQUOTE, tokens->at(0)->getType());

    tokens = getAllTokens("true");
    EXPECT_EQ(1, tokens->size());
    EXPECT_EQ(SearchToken(TokenType::BOOLVAL, "true"), *tokens->at(0));

    tokens = getAllTokens("FALSE");
    EXPECT_EQ(1, tokens->size());
    EXPECT_EQ(SearchToken(TokenType::BOOLVAL, "FALSE"), *tokens->at(0));

    tokens = getAllTokens("and");
    EXPECT_EQ(1, tokens->size());
    EXPECT_EQ(SearchToken(TokenType::AND, "and"), *tokens->at(0));

    tokens = getAllTokens("OR");
    EXPECT_EQ(1, tokens->size());
    EXPECT_EQ(SearchToken(TokenType::OR, "OR"), *tokens->at(0));

    tokens = getAllTokens("exists");
    EXPECT_EQ(1, tokens->size());
    EXPECT_EQ(SearchToken(TokenType::EXISTS, "exists"), *tokens->at(0));

    tokens = getAllTokens("@id");
    EXPECT_EQ(1, tokens->size());
    EXPECT_STREQ("@id", tokens->at(0)->getValue().c_str());
    EXPECT_EQ(TokenType::PROPERTY, tokens->at(0)->getType());

    tokens = getAllTokens("res@size");
    EXPECT_EQ(1, tokens->size());
    EXPECT_STREQ("res@size", tokens->at(0)->getValue().c_str());
    EXPECT_EQ(TokenType::PROPERTY, tokens->at(0)->getType());

    tokens = getAllTokens("dc:title");
    EXPECT_EQ(1, tokens->size());
    EXPECT_STREQ("dc:title", tokens->at(0)->getValue().c_str());
    EXPECT_EQ(TokenType::PROPERTY, tokens->at(0)->getType());
}

TEST(SearchLexer, MultipleTokens)
{
    std::string input = "x=a";
    std::vector<std::pair<std::string, TokenType>> expectedTokens {
        { "x", TokenType::PROPERTY },
        { "=", TokenType::COMPAREOP },
        { "a", TokenType::PROPERTY }
    };
    EXPECT_TRUE(executeSearchLexerTest(input, expectedTokens));

    input = "x = a";
    expectedTokens = {
        { "x", TokenType::PROPERTY },
        { "=", TokenType::COMPAREOP },
        { "a", TokenType::PROPERTY }
    };
    EXPECT_TRUE(executeSearchLexerTest(input, expectedTokens));

    input = "xyz=abc";
    expectedTokens = {
        { "xyz", TokenType::PROPERTY },
        { "=", TokenType::COMPAREOP },
        { "abc", TokenType::PROPERTY }
    };
    EXPECT_TRUE(executeSearchLexerTest(input, expectedTokens));

    input = "xyz=abc fg >= hi";
    expectedTokens = {
        { "xyz", TokenType::PROPERTY },
        { "=", TokenType::COMPAREOP },
        { "abc", TokenType::PROPERTY },
        { "fg", TokenType::PROPERTY },
        { ">=", TokenType::COMPAREOP },
        { "hi", TokenType::PROPERTY }
    };
    EXPECT_TRUE(executeSearchLexerTest(input, expectedTokens));

    input = "x=\"a\"";
    expectedTokens = {
        { "x", TokenType::PROPERTY },
        { "=", TokenType::COMPAREOP },
        { "\"", TokenType::DQUOTE },
        { "a", TokenType::ESCAPEDSTRING },
        { "\"", TokenType::DQUOTE }
    };
    EXPECT_TRUE(executeSearchLexerTest(input, expectedTokens));

    input = "dc:creator = \"Kyuss\"";
    expectedTokens = {
        { "dc:creator", TokenType::PROPERTY },
        { "=", TokenType::COMPAREOP },
        { "\"", TokenType::DQUOTE },
        { "Kyuss", TokenType::ESCAPEDSTRING },
        { "\"", TokenType::DQUOTE }
    };
    EXPECT_TRUE(executeSearchLexerTest(input, expectedTokens));

    input = R"(dc:creator = "some band with \"a double-quote")";
    expectedTokens = {
        { "dc:creator", TokenType::PROPERTY },
        { "=", TokenType::COMPAREOP },
        { "\"", TokenType::DQUOTE },
        { "some band with \"a double-quote", TokenType::ESCAPEDSTRING },
        { "\"", TokenType::DQUOTE }
    };
    EXPECT_TRUE(executeSearchLexerTest(input, expectedTokens));

    input = R"(dc:creator = "some band with 'a single-quote")";
    expectedTokens = {
        { "dc:creator", TokenType::PROPERTY },
        { "=", TokenType::COMPAREOP },
        { "\"", TokenType::DQUOTE },
        { "some band with 'a single-quote", TokenType::ESCAPEDSTRING },
        { "\"", TokenType::DQUOTE }
    };
    EXPECT_TRUE(executeSearchLexerTest(input, expectedTokens));

    input = R"(dc:creator = "some band with \"a double-quote\"")";
    expectedTokens = {
        { "dc:creator", TokenType::PROPERTY },
        { "=", TokenType::COMPAREOP },
        { "\"", TokenType::DQUOTE },
        { "some band with \"a double-quote\"", TokenType::ESCAPEDSTRING },
        { "\"", TokenType::DQUOTE }
    };
    EXPECT_TRUE(executeSearchLexerTest(input, expectedTokens));

    input = R"(upnp:contentClass derivedfrom "object.item.audioItem")";
    expectedTokens = {
        { "upnp:contentClass", TokenType::PROPERTY },
        { "derivedfrom", TokenType::STRINGOP },
        { "\"", TokenType::DQUOTE },
        { "object.item.audioItem", TokenType::ESCAPEDSTRING },
        { "\"", TokenType::DQUOTE },
    };
    EXPECT_TRUE(executeSearchLexerTest(input, expectedTokens));

    input = R"(upnp:class derivedfrom "object.item.audioItem" and upnp:artist="King Krule")";
    expectedTokens = {
        { "upnp:class", TokenType::PROPERTY },
        { "derivedfrom", TokenType::STRINGOP },
        { "\"", TokenType::DQUOTE },
        { "object.item.audioItem", TokenType::ESCAPEDSTRING },
        { "\"", TokenType::DQUOTE },
        { "and", TokenType::AND },
        { "upnp:artist", TokenType::PROPERTY },
        { "=", TokenType::COMPAREOP },
        { "\"", TokenType::DQUOTE },
        { "King Krule", TokenType::ESCAPEDSTRING },
        { "\"", TokenType::DQUOTE },
    };
    EXPECT_TRUE(executeSearchLexerTest(input, expectedTokens));

    input = R"(upnp:class derivedfrom "object.item.audioItem" and (upnp:artist="King Krule" or dc:title="Heartattack and Vine"))";
    expectedTokens = {
        { "upnp:class", TokenType::PROPERTY },
        { "derivedfrom", TokenType::STRINGOP },
        { "\"", TokenType::DQUOTE },
        { "object.item.audioItem", TokenType::ESCAPEDSTRING },
        { "\"", TokenType::DQUOTE },
        { "and", TokenType::AND },
        { "(", TokenType::LPAREN },
        { "upnp:artist", TokenType::PROPERTY },
        { "=", TokenType::COMPAREOP },
        { "\"", TokenType::DQUOTE },
        { "King Krule", TokenType::ESCAPEDSTRING },
        { "\"", TokenType::DQUOTE },
        { "or", TokenType::OR },
        { "dc:title", TokenType::PROPERTY },
        { "=", TokenType::COMPAREOP },
        { "\"", TokenType::DQUOTE },
        { "Heartattack and Vine", TokenType::ESCAPEDSTRING },
        { "\"", TokenType::DQUOTE },
        { ")", TokenType::RPAREN },
    };
    EXPECT_TRUE(executeSearchLexerTest(input, expectedTokens));
}

enum class TestCol {
    Id = 0,
    ItemId,
    PropertyName,
    PropertyName2,
    PropertyValue,
    Number1,
    Number2,
    UpnpClass,
    RefId,
    Last7,
    LastUpdated,
};

std::string OTN = MetaEnumMapper::getMetaFieldName(MetadataFields::M_TRACKNUMBER);

class ParserTest : public ::testing::Test {
public:
    std::string otn;
    std::shared_ptr<Database> database;
    std::vector<std::pair<std::string, TestCol>> testSortMap;
    std::map<TestCol, SearchProperty> testColMap;
    std::shared_ptr<EnumColumnMapper<TestCol>> columnMapper;

    ParserTest() = default;
    ~ParserTest() override = default;

    void SetUp() override
    {
        database = std::make_shared<DatabaseMock>(nullptr);
        otn = MetaEnumMapper::getMetaFieldName(MetadataFields::M_TRACKNUMBER);

        testSortMap = {
            { "id", TestCol::Id },
            { UPNP_SEARCH_ID, TestCol::ItemId },
            { MetaEnumMapper::getMetaFieldName(MetadataFields::M_TRACKNUMBER), TestCol::Number1 },
            { MetaEnumMapper::getMetaFieldName(MetadataFields::M_TRACKNUMBER), TestCol::Number2 },
            { MetaEnumMapper::getMetaFieldName(MetadataFields::M_PARTNUMBER), TestCol::Number2 },
            { "double_name", TestCol::PropertyName },
            { META_NAME, TestCol::PropertyName },
            { META_NAME, TestCol::PropertyName2 },
            { META_VALUE, TestCol::PropertyValue },
            { UPNP_SEARCH_CLASS, TestCol::UpnpClass },
            { UPNP_SEARCH_REFID, TestCol::RefId },
            { UPNP_SEARCH_LAST_UPDATED, TestCol::LastUpdated },
        };
        testColMap = {
            { TestCol::Id, { "t", "id" } },
            { TestCol::ItemId, { "t", "item_id" } },
            { TestCol::PropertyName, { "t", "property_name" } },
            { TestCol::PropertyName2, { "t", "property_name2" } },
            { TestCol::Number1, { "t", "number1", FieldType::Integer } },
            { TestCol::Number2, { "t", "number2", FieldType::Integer } },
            { TestCol::PropertyValue, { "t", "property_value" } },
            { TestCol::UpnpClass, { "t", "upnp_class" } },
            { TestCol::RefId, { "t", "ref_id" } },
            { TestCol::LastUpdated, { "t", "last_updated", FieldType::Date } },
        };
        columnMapper = std::make_shared<EnumColumnMapper<TestCol>>('_', '_', "t", "TestTable", testSortMap, testColMap);
    }

    void TearDown() override { }

    ::testing::AssertionResult executeSearchParserTest(const std::string& input,
        const std::string& expectedOutput, const std::string& expectedRe = "")
    {
        try {
            DefaultSQLEmitter emitter(database, columnMapper, columnMapper, columnMapper, columnMapper);
            columnMapper->resetCnt();
            auto parser = SearchParser(emitter, input);
            auto rootNode = parser.parse();
            if (!rootNode)
                return ::testing::AssertionFailure() << "Failed to create AST";

            auto output = rootNode->emit();
            if (output != expectedOutput && !std::regex_match(output, std::regex(expectedRe, std::regex::ECMAScript))) {
                output = std::regex_replace(output, std::regex("_meta_query[0-9]+_", std::regex::ECMAScript), "_meta_query_");
                auto expOutput = std::regex_replace(expectedOutput, std::regex("_meta_query[0-9]+_", std::regex::ECMAScript), "_meta_query_");
                if (output != expOutput)
                    return ::testing::AssertionFailure() << "\nExpected [" << expectedOutput << "]\nActual   [" << output << "]\n";
            }

            return ::testing::AssertionSuccess();
        } catch (const std::runtime_error& e) {
            return ::testing::AssertionFailure() << e.what();
        }
    }

    ::testing::AssertionResult executeSortParserTest(const std::string& input,
        const std::string& expectedOutput)
    {
        try {
            auto parser = SortParser(columnMapper, columnMapper, columnMapper, input);
            std::string addColumns;
            std::string addJoin;
            auto output = parser.parse(addColumns, addJoin);
            if (output.empty())
                return ::testing::AssertionFailure() << "Failed to parse";

            if (output != expectedOutput)
                return ::testing::AssertionFailure() << "\nExpected [" << expectedOutput << "]\nActual   [" << output << "]\n";

            return ::testing::AssertionSuccess();
        } catch (const std::runtime_error& e) {
            return ::testing::AssertionFailure() << e.what();
        }
    }
};

TEST_F(ParserTest, SimpleSearchCriteriaUsingEqualsOperator)
{
    // equalsOpExpr
    EXPECT_TRUE(executeSearchParserTest(
        "dc:title=\"Hospital Roll Call\"",
        "(_meta_query0_._property_name_='dc:title' AND LOWER(_meta_query0_._property_value_)=LOWER('Hospital Roll Call'))"));

    // equalsOpExpr
    EXPECT_TRUE(executeSearchParserTest(
        "upnp:album=\"Scraps At Midnight\"",
        "(_meta_query0_._property_name_='upnp:album' AND LOWER(_meta_query0_._property_value_)=LOWER('Scraps At Midnight'))"));

    // equalsOpExpr or equalsOpExpr
    EXPECT_TRUE(executeSearchParserTest(
        "upnp:album=\"Scraps At Midnight\" or dc:title=\"Hospital Roll Call\"",
        "(_meta_query1_._property_name_='upnp:album' AND LOWER(_meta_query1_._property_value_)=LOWER('Scraps At Midnight')) OR (_meta_query0_._property_name_='dc:title' AND LOWER(_meta_query0_._property_value_)=LOWER('Hospital Roll Call'))"));

    // equalsOpExpr or equalsOpExpr or equalsOpExpr
    EXPECT_TRUE(executeSearchParserTest(
        "upnp:album=\"Scraps At Midnight\" or dc:title=\"Hospital Roll Call\" or upnp:artist=\"Deafheaven\"",
        "(_meta_query2_._property_name_='upnp:album' AND LOWER(_meta_query2_._property_value_)=LOWER('Scraps At Midnight')) OR (_meta_query1_._property_name_='dc:title' AND LOWER(_meta_query1_._property_value_)=LOWER('Hospital Roll Call')) OR (_meta_query0_._property_name_='upnp:artist' AND LOWER(_meta_query0_._property_value_)=LOWER('Deafheaven'))"));
}

TEST_F(ParserTest, SearchCriteriaUsingEqualsOperatorParenthesesForSqlite)
{
    // (equalsOpExpr)
    EXPECT_TRUE(executeSearchParserTest(
        "(upnp:album=\"Scraps At Midnight\")",
        "((_meta_query0_._property_name_='upnp:album' AND LOWER(_meta_query0_._property_value_)=LOWER('Scraps At Midnight')))"));

    // (equalsOpExpr or equalsOpExpr)
    EXPECT_TRUE(executeSearchParserTest(
        "(upnp:album=\"Scraps At Midnight\" or dc:title=\"Hospital Roll Call\")",
        "((_meta_query1_._property_name_='upnp:album' AND LOWER(_meta_query1_._property_value_)=LOWER('Scraps At Midnight')) OR (_meta_query0_._property_name_='dc:title' AND LOWER(_meta_query0_._property_value_)=LOWER('Hospital Roll Call')))"));

    // (equalsOpExpr or equalsOpExpr)
    EXPECT_TRUE(executeSearchParserTest(
        "(upnp:album=\"Scraps At Midnight\" or dc:title=\"Hospital 'Roll' Call\")",
        "((_meta_query1_._property_name_='upnp:album' AND LOWER(_meta_query1_._property_value_)=LOWER('Scraps At Midnight')) OR (_meta_query0_._property_name_='dc:title' AND LOWER(_meta_query0_._property_value_)=LOWER('Hospital \\'Roll\\' Call')))"));

    // (equalsOpExpr or equalsOpExpr) or equalsOpExpr
    EXPECT_TRUE(executeSearchParserTest(
        "(upnp:album=\"Scraps At Midnight\" or dc:title=\"Hospital Roll Call\") or upnp:artist=\"Deafheaven\"",
        "((_meta_query2_._property_name_='upnp:album' AND LOWER(_meta_query2_._property_value_)=LOWER('Scraps At Midnight')) OR (_meta_query1_._property_name_='dc:title' AND LOWER(_meta_query1_._property_value_)=LOWER('Hospital Roll Call'))) OR (_meta_query0_._property_name_='upnp:artist' AND LOWER(_meta_query0_._property_value_)=LOWER('Deafheaven'))"));

    // equalsOpExpr or (equalsOpExpr or equalsOpExpr)
    EXPECT_TRUE(executeSearchParserTest(
        "upnp:album=\"Scraps At Midnight\" or (dc:title=\"Hospital Roll Call\" or upnp:artist=\"Deafheaven\")",
        "(_meta_query2_._property_name_='upnp:album' AND LOWER(_meta_query2_._property_value_)=LOWER('Scraps At Midnight')) OR ((_meta_query1_._property_name_='dc:title' AND LOWER(_meta_query1_._property_value_)=LOWER('Hospital Roll Call')) OR (_meta_query0_._property_name_='upnp:artist' AND LOWER(_meta_query0_._property_value_)=LOWER('Deafheaven')))"));

    // equalsOpExpr and (equalsOpExpr or equalsOpExpr)
    EXPECT_TRUE(executeSearchParserTest(
        "upnp:album=\"Scraps At Midnight\" and (dc:title=\"Hospital Roll Call\" or upnp:artist=\"Deafheaven\")",
        "(_meta_query2_._property_name_='upnp:album' AND LOWER(_meta_query2_._property_value_)=LOWER('Scraps At Midnight')) AND ((_meta_query1_._property_name_='dc:title' AND LOWER(_meta_query1_._property_value_)=LOWER('Hospital Roll Call')) OR (_meta_query0_._property_name_='upnp:artist' AND LOWER(_meta_query0_._property_value_)=LOWER('Deafheaven')))"));

    // equalsOpExpr and (equalsOpExpr or equalsOpExpr or equalsOpExpr)
    EXPECT_TRUE(executeSearchParserTest(
        "upnp:album=\"Scraps At Midnight\" and (dc:title=\"Hospital Roll Call\" or upnp:artist=\"Deafheaven\" or upnp:artist=\"Pavement\")",
        "(_meta_query3_._property_name_='upnp:album' AND LOWER(_meta_query3_._property_value_)=LOWER('Scraps At Midnight')) AND ((_meta_query2_._property_name_='dc:title' AND LOWER(_meta_query2_._property_value_)=LOWER('Hospital Roll Call')) OR (_meta_query1_._property_name_='upnp:artist' AND LOWER(_meta_query1_._property_value_)=LOWER('Deafheaven')) OR (_meta_query0_._property_name_='upnp:artist' AND LOWER(_meta_query0_._property_value_)=LOWER('Pavement')))"));

    // (equalsOpExpr or equalsOpExpr or equalsOpExpr) and equalsOpExpr and equalsOpExpr
    EXPECT_TRUE(executeSearchParserTest(
        "(dc:title=\"Hospital Roll Call\" or upnp:artist=\"Deafheaven\" or upnp:artist=\"Pavement\") and upnp:album=\"Nevermind\" and upnp:album=\"Sunbather\"",
        "((_meta_query4_._property_name_='dc:title' AND LOWER(_meta_query4_._property_value_)=LOWER('Hospital Roll Call')) OR (_meta_query3_._property_name_='upnp:artist' AND LOWER(_meta_query3_._property_value_)=LOWER('Deafheaven')) OR (_meta_query2_._property_name_='upnp:artist' AND LOWER(_meta_query2_._property_value_)=LOWER('Pavement'))) AND (_meta_query1_._property_name_='upnp:album' AND LOWER(_meta_query1_._property_value_)=LOWER('Nevermind')) AND (_meta_query0_._property_name_='upnp:album' AND LOWER(_meta_query0_._property_value_)=LOWER('Sunbather'))"));
}

TEST_F(ParserTest, SearchCriteriaUsingContainsOperator)
{
    // (containsOpExpr)
    EXPECT_TRUE(executeSearchParserTest("upnp:album contains \"Midnight\"",
        "(_meta_query0_._property_name_='upnp:album' AND LOWER(_meta_query0_._property_value_) LIKE LOWER('%Midnight%'))"));

    // (containsOpExpr or containsOpExpr)
    EXPECT_TRUE(executeSearchParserTest("upnp:album contains \"Midnight\" OR upnp:artist contains \"HEAVE\"",
        "(_meta_query1_._property_name_='upnp:album' AND LOWER(_meta_query1_._property_value_) LIKE LOWER('%Midnight%')) OR (_meta_query0_._property_name_='upnp:artist' AND LOWER(_meta_query0_._property_value_) LIKE LOWER('%HEAVE%'))"));
}

TEST_F(ParserTest, SearchCriteriaUsingDoesNotContainOperator)
{
    // (containsOpExpr)
    EXPECT_TRUE(executeSearchParserTest("upnp:album doesnotcontain \"Midnight\"",
        "(_meta_query0_._property_name_='upnp:album' AND LOWER(_meta_query0_._property_value_) NOT LIKE LOWER('%Midnight%'))"));

    // (containsOpExpr or containsOpExpr)
    EXPECT_TRUE(executeSearchParserTest("upnp:album doesNotContain \"Midnight\" or upnp:artist doesnotcontain \"HEAVE\"",
        "(_meta_query1_._property_name_='upnp:album' AND LOWER(_meta_query1_._property_value_) NOT LIKE LOWER('%Midnight%')) OR (_meta_query0_._property_name_='upnp:artist' AND LOWER(_meta_query0_._property_value_) NOT LIKE LOWER('%HEAVE%'))"));
}

TEST_F(ParserTest, SearchCriteriaUsingStartsWithOperator)
{
    // (containsOpExpr)
    EXPECT_TRUE(executeSearchParserTest("upnp:album startswith \"Midnight\"",
        "(_meta_query0_._property_name_='upnp:album' AND LOWER(_meta_query0_._property_value_) LIKE LOWER('Midnight%'))"));

    // (containsOpExpr or containsOpExpr)
    EXPECT_TRUE(executeSearchParserTest("upnp:album startsWith \"Midnight\" or upnp:artist startswith \"HEAVE\"",
        "(_meta_query1_._property_name_='upnp:album' AND LOWER(_meta_query1_._property_value_) LIKE LOWER('Midnight%')) OR (_meta_query0_._property_name_='upnp:artist' AND LOWER(_meta_query0_._property_value_) LIKE LOWER('HEAVE%'))"));
}

TEST_F(ParserTest, SearchCriteriaUsingExistsOperator)
{
    // (containsOpExpr)
    EXPECT_TRUE(executeSearchParserTest("upnp:album exists true",
        "(_meta_query0_._property_name_='upnp:album' AND _meta_query0_._property_value_ IS NOT NULL)"));

    // (containsOpExpr or containsOpExpr)
    EXPECT_TRUE(executeSearchParserTest("upnp:album exists true or upnp:artist exists false",
        "(_meta_query1_._property_name_='upnp:album' AND _meta_query1_._property_value_ IS NOT NULL) OR (_meta_query0_._property_name_='upnp:artist' AND _meta_query0_._property_value_ IS NULL)"));
}

TEST_F(ParserTest, SearchCriteriaWithExtendsOperator)
{
    // derivedfromOpExpr
    EXPECT_TRUE(executeSearchParserTest("upnp:class derivedfrom \"object.item.audioItem\"",
        "(LOWER(_t_._upnp_class_) LIKE LOWER('object.item.audioItem%'))"));

    // derivedfromOpExpr and (containsOpExpr or containsOpExpr)
    EXPECT_TRUE(executeSearchParserTest("upnp:class derivedfrom \"object.item.audioItem\" and (dc:title contains \"britain\" or dc:creator contains \"britain\"",
        "(LOWER(_t_._upnp_class_) LIKE LOWER('object.item.audioItem%')) AND ((_meta_query1_._property_name_='dc:title' AND LOWER(_meta_query1_._property_value_) LIKE LOWER('%britain%')) OR (_meta_query0_._property_name_='dc:creator' AND LOWER(_meta_query0_._property_value_) LIKE LOWER('%britain%')))"));

    // derivedFromOpExpr and (containsOpExpr or containsOpExpr)
    EXPECT_TRUE(executeSearchParserTest("upnp:class derivedFrom \"object.item.audioItem\" and (dc:title contains \"britain\" or dc:creator contains \"britain\"",
        "(LOWER(_t_._upnp_class_) LIKE LOWER('object.item.audioItem%')) AND ((_meta_query1_._property_name_='dc:title' AND LOWER(_meta_query1_._property_value_) LIKE LOWER('%britain%')) OR (_meta_query0_._property_name_='dc:creator' AND LOWER(_meta_query0_._property_value_) LIKE LOWER('%britain%')))"));
}

TEST_F(ParserTest, SearchCriteriaWindowMedia)
{
    // derivedfromOpExpr
    EXPECT_TRUE(executeSearchParserTest("upnp:class derivedfrom \"object.item.videoItem\" and @refID exists false",
        "(LOWER(_t_._upnp_class_) LIKE LOWER('object.item.videoItem%')) AND (_t_._ref_id_ IS NULL)"));
}

TEST_F(ParserTest, SearchCriteriaDynamic)
{
    EXPECT_TRUE(executeSearchParserTest("upnp:class derivedfrom \"object.item\" and last_updated > \"@last7\"",
        "(LOWER(_t_._upnp_class_) LIKE LOWER('object.item%')) AND (_t_._last_updated_ > [0-9]+))",
        R"(\(LOWER\(_t_\._upnp_class_\) LIKE LOWER\('object\.item%'\)\) AND \(_t_\._last_updated_ > [0-9]+\))")); // regular expression because last7 is dynamic
}

TEST_F(ParserTest, SearchCriteriaCompare)
{
    EXPECT_TRUE(executeSearchParserTest("upnp:class derivedfrom \"object.item\" and last_updated > \"2024-09-12\"",
        "(LOWER(_t_._upnp_class_) LIKE LOWER('object.item%')) AND (_t_._last_updated_ > 1726092000)",
        R"(\(LOWER\(_t_\._upnp_class_\) LIKE LOWER\('object\.item%'\)\) AND \(_t_\._last_updated_ > [0-9]+\))")); // regular expression because date depends on localtime and architecture

    EXPECT_TRUE(executeSearchParserTest("upnp:class derivedfrom \"object.item\" and last_updated < \"2016-12-30\"",
        "(LOWER(_t_._upnp_class_) LIKE LOWER('object.item%')) AND (_t_._last_updated_ < 1481871180)",
        R"(\(LOWER\(_t_\._upnp_class_\) LIKE LOWER\('object\.item%'\)\) AND \(_t_\._last_updated_ < [0-9]+\))")); // regular expression because date depends on localtime and architecture

    EXPECT_TRUE(executeSearchParserTest("upnp:class derivedfrom \"object.item\" and upnp:originalTrackNumber > \"1\"",
        "(LOWER(_t_._upnp_class_) LIKE LOWER('object.item%')) AND _t_._number1_ > 1"));

    EXPECT_TRUE(executeSearchParserTest("upnp:class derivedfrom \"object.item\" and upnp:originalTrackNumber < \"10\"",
        "(LOWER(_t_._upnp_class_) LIKE LOWER('object.item%')) AND _t_._number1_ < 10"));
}

TEST_F(ParserTest, SearchCriteriaBroken)
{
    EXPECT_FALSE(executeSearchParserTest("upnp:class derivedfrom \"object.item.videoItem\" and last_updated > \"2024-09-12",
        ""));
    EXPECT_FALSE(executeSearchParserTest("upnp:class derivedfrom \"object.item.videoItem and last_updated > \"2024-09-12",
        ""));
}

TEST_F(ParserTest, SearchCriteriaMalformedRejected)
{
    // Malformed criteria used to return a null AST (dereferenced by SQLDatabase::search)
    // or to make the parser re-evaluate the same token forever. Both must now raise a
    // SearchParseException so the UPnP action answers with a fault instead of dying.
    DefaultSQLEmitter emitter(database, columnMapper, columnMapper, columnMapper, columnMapper);

    const std::vector<std::string> malformed {
        "and",
        "or",
        "\"",
        "and title = \"x\"",
        "(dc:title=\"x\" and",
        "dc:title exists",
        ")",
        "dc:title=\"x\" )",
        "(\"",
        "(=)",
        "(and dc:title=\"x\")",
    };
    for (const auto& criteria : malformed) {
        SCOPED_TRACE(criteria);
        columnMapper->resetCnt();
        auto parser = SearchParser(emitter, criteria);
        EXPECT_THROW(parser.parse(), SearchParseException);
    }
}

TEST_F(ParserTest, SearchCriteriaValidStillParses)
{
    // Regression guard: rejecting malformed input must not reject valid criteria.
    EXPECT_TRUE(executeSearchParserTest("dc:title=\"Hospital Roll Call\"",
        "(_meta_query0_._property_name_='dc:title' AND LOWER(_meta_query0_._property_value_)=LOWER('Hospital Roll Call'))"));

    EXPECT_TRUE(executeSearchParserTest("upnp:album exists true or dc:title contains \"Midnight\"",
        "(_meta_query1_._property_name_='upnp:album' AND _meta_query1_._property_value_ IS NOT NULL) OR (_meta_query0_._property_name_='dc:title' AND LOWER(_meta_query0_._property_value_) LIKE LOWER('%Midnight%'))"));

    EXPECT_TRUE(executeSearchParserTest("(dc:title=\"x\" and upnp:artist=\"y\")",
        "((_meta_query1_._property_name_='dc:title' AND LOWER(_meta_query1_._property_value_)=LOWER('x')) AND (_meta_query0_._property_name_='upnp:artist' AND LOWER(_meta_query0_._property_value_)=LOWER('y')))"));
}

TEST_F(ParserTest, SearchCriteriaWithNestedParentheses)
{
    // parenthesis nesting up to the parser limit is still handled
    std::string criteria = "dc:title=\"Hospital Roll Call\"";
    std::string expectedOutput = "(_meta_query0_._property_name_='dc:title' AND LOWER(_meta_query0_._property_value_)=LOWER('Hospital Roll Call'))";
    for (unsigned i = 0; i < 32; i++) {
        criteria = fmt::format("({})", criteria);
        expectedOutput = fmt::format("({})", expectedOutput);
    }
    EXPECT_TRUE(executeSearchParserTest(criteria, expectedOutput));
}

TEST_F(ParserTest, SearchCriteriaWithTooManyNestedParentheses)
{
    // deeply nested parentheses must raise a parse error instead of exhausting the stack
    auto criteria = std::string(10000, '(');

    DefaultSQLEmitter emitter(database, columnMapper, columnMapper, columnMapper, columnMapper);
    columnMapper->resetCnt();
    auto parser = SearchParser(emitter, criteria);
    EXPECT_THROW(parser.parse(), SearchParseException);
}

TEST_F(ParserTest, SearchCriteriaWithCustomParenthesisLimit)
{
    // the nesting limit is a constructor parameter, so it can become a config value
    DefaultSQLEmitter emitter(database, columnMapper, columnMapper, columnMapper, columnMapper);

    auto withinLimit = std::string(3, '(') + "dc:title=\"x\"" + std::string(3, ')');
    columnMapper->resetCnt();
    {
        auto parser = SearchParser(emitter, withinLimit, 3);
        EXPECT_NO_THROW(parser.parse());
    }

    auto beyondLimit = std::string(4, '(') + "dc:title=\"x\"" + std::string(4, ')');
    columnMapper->resetCnt();
    {
        auto parser = SearchParser(emitter, beyondLimit, 3);
        EXPECT_THROW(parser.parse(), SearchParseException);
    }
}

TEST_F(ParserTest, SortCriteria)
{
    EXPECT_TRUE(executeSortParserTest("+id,-name,+value",
        "_t_._id_ ASC, _t_._property_name_ DESC, _t_._property_name2_ DESC, _t_._property_value_ ASC"));
}

TEST_F(ParserTest, SortCriteriaDoubleName)
{
    EXPECT_TRUE(executeSortParserTest("+id,+name,-double_name,+value",
        "_t_._id_ ASC, _t_._property_name_ ASC, _t_._property_name2_ ASC, _t_._property_value_ ASC"));
}

TEST_F(ParserTest, SortCriteriaNoDir)
{
    EXPECT_TRUE(executeSortParserTest("+id,name,+value",
        "_t_._id_ ASC, _t_._property_name_ ASC, _t_._property_name2_ ASC, _t_._property_value_ ASC"));
}

TEST_F(ParserTest, SortCriteriaError)
{
    EXPECT_TRUE(executeSortParserTest("+id,nme,+value",
        "_t_._id_ ASC, _t_._property_value_ ASC"));
}

TEST_F(ParserTest, SortTrackNumber)
{
    EXPECT_TRUE(OTN == "unknown" || OTN == "upnp:originalTrackNumber");
    EXPECT_EQ(otn, "upnp:originalTrackNumber");
    EXPECT_EQ(MetaEnumMapper::getMetaFieldName(MetadataFields::M_TRACKNUMBER), "upnp:originalTrackNumber");
    EXPECT_TRUE(executeSortParserTest("+upnp:originalTrackNumber",
        "_t_._number1_ ASC, _t_._number2_ ASC"));
}
