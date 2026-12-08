/*MT*

    MediaTomb - http://www.mediatomb.cc/

    mysql_database.cc - this file is part of MediaTomb.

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

/// @file database/mysql/mysql_database.cc
#define GRB_LOG_FAC GrbLogFacility::mysql

#ifdef HAVE_MYSQL
#include "mysql_database.h"

#include "cds/cds_enums.h"
#include "config/config_val.h"
#include "database/sql_table.h"
#include "exceptions.h"
#include "mysql_result.h"
#include "util/thread_runner.h"
#include "util/tools.h"

#include <netinet/in.h>

#define MYSQL_SET_VERSION "INSERT INTO `mt_internal_setting` VALUES ('db_version','{}')"
static constexpr auto mysqlUpdateVersion = std::string_view("UPDATE `mt_internal_setting` SET `value`='{}' WHERE `key`='db_version' AND `value`='{}'");
static const auto mysqlAddResourceAttr = std::map<ResourceDataType, std::string_view> {
    { ResourceDataType::String, R"(ALTER TABLE `grb_cds_resource` ADD COLUMN `{}` varchar(255) default NULL)" },
    { ResourceDataType::Number, R"(ALTER TABLE `grb_cds_resource` ADD COLUMN `{}` bigint(20) default NULL)" },
    { ResourceDataType::Text, R"(ALTER TABLE `grb_cds_resource` ADD COLUMN `{}` mediumtext default NULL)" },
};

MySQLDatabase::MySQLDatabase(const std::shared_ptr<Config>& config, const std::shared_ptr<Mime>& mime, const std::shared_ptr<ConverterManager>& converterManager)
    : SQLDatabase(config, mime, converterManager)
{
    table_quote_begin = '`';
    table_quote_end = '`';
    searchTextOrder = "CAST({} AS BINARY)";

    // if mysql.sql or mysql-upgrade.xml is changed hashies have to be updated
    hashies = {
        { 0, 490820009 }, // index 0 is used for create script mysql.sql = Version 1
        { 1, 928913698 },
        { 2, 1984244483 },
        { 3, 742641207 },
        { 4, 1748460509 },
        { 5, 2860006966 },
        { 6, 974692115 },
        { 7, 70310290 },
        { 8, 1863649106 },
        { 9, 4238128129 },
        { 10, 2979337694 },
        { 11, 1512596496 },
        { 12, 507706380 },
        { 13, 3545156190 },
        { 14, 31528140 },
        { 15, 372163748 },
        { 16, 2233365597 },
        { 17, 751952276 },
        { 18, 3893982139 },
        { 19, 798767550 },
        { 20, 2305803926 },
        { 21, 3643149536 },
        { 22, 4280737637 },
        { 23, 991351280 },
        { 24, 4129183594 },
        { 25, 966576288 },
        { 26, 1437624385 },
        { 27, 2132165886 },
        { 28, 1529766632 },
        { 29, 847020325 },
        { 30, 3203757702 },
        { 31, 3166010560 },
        { -1, 2131653758 }, // index -1 is used for drop script mysql-drop.sql
    };
}

MySQLDatabase::~MySQLDatabase()
{
    SqlAutoLock lock(sqlMutex); // just to ensure, that we don't close while another thread
    // is executing a query

    if (mysql_connection) {
        mysql_close(&db);
        mysql_connection = false;
    }
    log_debug("calling mysql_library_end ...");
    mysql_library_end();
    log_debug("...ok");
}

void MySQLDatabase::checkMysqlThreadInit() const
{
    if (!mysql_connection)
        throw_std_runtime_error("mysql connection is not open or already closed");
    if (!pthread_getspecific(mysql_init_key)) {
        if (mysql_thread_init())
            throw_std_runtime_error("error while calling mysql_thread_init()");
        if (pthread_setspecific(mysql_init_key, &mysql_init_val))
            throw_std_runtime_error("error while calling pthread_setspecific()");
    }
}

void MySQLDatabase::threadCleanup()
{
    if (pthread_getspecific(mysql_init_key)) {
        mysql_thread_end();
    }
}

void MySQLDatabase::run()
{
    if (!mysql_thread_safe()) {
        throw_std_runtime_error("mysql library is not thread safe");
    }

    // Desctructor function not necessary because no memory is allocated
    if (pthread_key_create(&mysql_init_key, nullptr)) {
        throw_std_runtime_error("could not create pthread_key");
    }
    mysql_library_init(0, nullptr, nullptr);
    pthread_setspecific(mysql_init_key, &mysql_init_val);

    {
        MYSQL* resMysql = mysql_init(&db);
        if (!resMysql) {
            throw_std_runtime_error("mysql_init() failed");
        }

        mysql_options(&db, MYSQL_SET_CHARSET_NAME, "utf8mb4");

        bool myBoolVar = true;
        mysql_options(&db, MYSQL_OPT_RECONNECT, &myBoolVar);
    }

    {
        std::string dbHost = config->getOption(ConfigVal::SERVER_STORAGE_MYSQL_HOST);
        std::string dbName = config->getOption(ConfigVal::SERVER_STORAGE_MYSQL_DATABASE);
        std::string dbUser = config->getOption(ConfigVal::SERVER_STORAGE_MYSQL_USERNAME);
        auto dbPort = in_port_t(config->getIntOption(ConfigVal::SERVER_STORAGE_MYSQL_PORT));
        std::string dbPass = config->getOption(ConfigVal::SERVER_STORAGE_MYSQL_PASSWORD);
        std::string dbSock = config->getOption(ConfigVal::SERVER_STORAGE_MYSQL_SOCKET);

        MYSQL* resMysql = mysql_real_connect(&db,
            dbHost.c_str(),
            dbUser.c_str(),
            (dbPass.empty() ? nullptr : dbPass.c_str()),
            dbName.c_str(),
            dbPort, // port
            (dbSock.empty() ? nullptr : dbSock.c_str()), // socket
            0 // flags
        );
        if (!resMysql) {
            throw_std_runtime_error("Connecting to database {}:{}/{} failed: {}", dbHost, dbPort, dbName, getError(&db));
        }
    }

    mysql_connection = true;
}

std::string MySQLDatabase::prepareDatabase()
{
    std::string dbVersion;
    try {
        dbVersion = getInternalSetting("db_version");
    } catch (const std::runtime_error& e) {
        log_debug("{}", EX(e));
    }

    if (dbVersion.empty()) {
        log_info("Database doesn't seem to exist. Creating database...");
        auto sqlFilePath = fs::path(config->getOption(ConfigVal::SERVER_STORAGE_MYSQL_INIT_SQL_FILE));
        log_debug("Loading initialisation SQL from: {}", sqlFilePath.c_str());
        auto sql = GrbFile(std::move(sqlFilePath)).readTextFile();
        auto&& myHash = stringHash(sql);

        if (myHash == hashies.at(0)) {
            auto engine = config->getOption(ConfigVal::SERVER_STORAGE_MYSQL_ENGINE);
            auto charset = config->getOption(ConfigVal::SERVER_STORAGE_MYSQL_CHARSET);
            auto collation = config->getOption(ConfigVal::SERVER_STORAGE_MYSQL_COLLATION);
            for (auto&& statement : splitString(sql, ';')) {
                trimStringInPlace(statement);
                if (statement.empty()) {
                    continue;
                }
                replaceAllString(statement, STRING_LIMIT, fmt::to_string(stringLimit));
                replaceAllString(statement, "GRBENGINE", engine);
                replaceAllString(statement, "GRBCHARSET", charset);
                replaceAllString(statement, "GRBCOLLATION", collation);
                log_debug("executing statement: '{}'", statement);
                int ret = mysql_real_query(&db, statement.c_str(), statement.size());
                if (ret) {
                    std::string myError = getError(&db);
                    throw DatabaseException(myError, fmt::format("Mysql: error while creating db: {}", myError));
                }
            }
            _exec(fmt::format(MYSQL_SET_VERSION, DBVERSION));
            fillDatabase();
            storeInternalSetting("string_limit", fmt::to_string(stringLimit));
            storeInternalSetting("resource_attribute", "");
            storeInternalSetting("engine", engine);
            storeInternalSetting("charset", charset);
            storeInternalSetting("collation", collation);
        } else {
            log_warning("Wrong hash for create script {}: {} != {}", DBVERSION, myHash, hashies.at(0));
            throw_std_runtime_error("Wrong hash for create script {}", DBVERSION);
        }
        dbVersion = getInternalSetting("db_version");
        if (dbVersion.empty()) {
            shutdown();
            throw_std_runtime_error("error while creating database");
        }
        log_info("Database created successfully!");
    }
    return dbVersion;
}

void MySQLDatabase::init()
{
    log_debug("start");
    SQLDatabase::init();

    std::unique_lock<decltype(sqlMutex)> lock(sqlMutex);

    auto dbVersion = prepareDatabase();
    upgradeDatabase(std::stoul(dbVersion), hashies, ConfigVal::SERVER_STORAGE_MYSQL_UPGRADE_FILE, mysqlUpdateVersion, mysqlAddResourceAttr);

    const auto engines = MySQLDatabase::select(fmt::format(
        "SELECT COUNT(*) FROM information_schema.TABLES t "
        "JOIN information_schema.ENGINES e ON t.ENGINE = e.ENGINE "
        "WHERE t.TABLE_SCHEMA = DATABASE() AND t.TABLE_NAME IN ({}, {}) AND e.TRANSACTIONS = 'YES'",
        quote(CDS_OBJECT_TABLE), quote(METADATA_TABLE)));
    const auto row = engines ? engines->nextRow() : nullptr;
    transactionalTables = row && row->col_int(0, 0) == 2;

    auto dbLimit = getInternalSetting("string_limit");
    if (!dbLimit.empty() && std::stoul(dbLimit) > stringLimit)
        log_warning("Your database was created with string length {} but your current config value is {}", dbLimit, stringLimit);
    else if (dbLimit.empty()) {
        log_info("Saving string limit {}", stringLimit);
        storeInternalSetting("string_limit", fmt::to_string(stringLimit));
    }
    initDynContainers();

    lock.unlock();

    log_debug("end");
}

void MySQLDatabase::dropTables()
{
    SqlAutoLock lock(sqlMutex);
    checkMysqlThreadInit();
    auto sqlFilePath = fs::path(config->getOption(ConfigVal::SERVER_STORAGE_MYSQL_DROP_FILE));
    log_info("Dropping tables with {}", sqlFilePath.c_str());
    auto sql = GrbFile(std::move(sqlFilePath)).readTextFile();
    auto&& myHash = stringHash(sql);
    if (myHash == hashies.at(DBVERSION)) {
        for (auto&& statement : splitString(sql, ';')) {
            trimStringInPlace(statement);
            if (statement.empty()) {
                continue;
            }
            log_debug("executing statement: '{}'", statement);
            int ret = mysql_real_query(&db, statement.c_str(), statement.size());
            if (ret) {
                std::string myError = getError(&db);
                throw DatabaseException(myError, fmt::format("Mysql: error while dropping tables: {}", myError));
            }
        }
    } else {
        log_warning("Wrong hash for drop script {}: {} != {}", DBVERSION, myHash, hashies.at(DBVERSION));
        throw_std_runtime_error("Wrong hash for drop script {}", DBVERSION);
    }
    log_info("Database tables dropped successfully.");
}

std::shared_ptr<Database> MySQLDatabase::getSelf()
{
    return shared_from_this();
}

std::string MySQLDatabase::quote(const std::string& value) const
{
    SqlAutoLock lock(sqlMutex);
    checkMysqlThreadInit();
    /* note: mysql_real_escape_string returns a maximum of (length * 2 + 1)
     * chars; we need +1 for the first ' - the second ' will be written over
     * the \0; then the string won't be null-terminated, but that doesn't matter,
     * because we give the correct length to std::string()
     */
    auto q = new char[value.length() * 2 + 2];
    *q = '\'';
    auto size = mysql_real_escape_string(const_cast<MYSQL*>(&db), q + 1, value.c_str(), value.length());
    q[size + 1] = '\'';
    auto ret = std::string(q, size + 2);
    delete[] q;
    return ret;
}

std::string MySQLDatabase::getError(MYSQL* db)
{
    auto res = fmt::format("mysql_error ({}): \"{}\"", mysql_errno(db), mysql_error(db));
    log_debug("{}", res);
    return res;
}

MySQLDatabaseWithTransactions::MySQLDatabaseWithTransactions(const std::shared_ptr<Config>& config, const std::shared_ptr<Mime>& mime, const std::shared_ptr<ConverterManager>& converterManager)
    : SqlWithTransactions(config)
    , MySQLDatabase(config, mime, converterManager)
{
}

void MySQLDatabaseWithTransactions::beginTransaction(std::string_view tName)
{
    log_debug("START TRANSACTION {} {}", tName, hasActiveTransaction());
    StdThreadRunner::waitFor(
        "MySqlDatabase", [this] { return !inTransaction; }, 100);
    inTransaction = true;
    log_debug("START TRANSACTION {}", tName);
    SqlAutoLock lock(sqlMutex);
    if (use_transaction) {
        try {
            checkMysqlThreadInit();
            _exec("START TRANSACTION");
        } catch (...) {
            inTransaction = false;
            throw;
        }
    }
}

void MySQLDatabaseWithTransactions::rollback(std::string_view tName)
{
    log_debug("ROLLBACK {}", tName);
    SqlAutoLock lock(sqlMutex);
    if (use_transaction && inTransaction) {
        checkMysqlThreadInit();
        if (mysql_rollback(&db)) {
            std::string myError = getError(&db);
            throw DatabaseException(myError, fmt::format("Mysql: error while rolling back db: {}", myError));
        }
    }
    inTransaction = false;
}

void MySQLDatabaseWithTransactions::commit(std::string_view tName)
{
    log_debug("COMMIT {}", tName);
    SqlAutoLock lock(sqlMutex);
    if (use_transaction && inTransaction) {
        checkMysqlThreadInit();
        if (mysql_commit(&db)) {
            std::string myError = getError(&db);
            throw DatabaseException(myError, fmt::format("Mysql: error while committing db: {}", myError));
        }
    }
    inTransaction = false;
}

std::shared_ptr<SQLResult> MySQLDatabaseWithTransactions::select(const std::string& query)
{
    log_debug("{}", query);

    SqlAutoLock lock(sqlMutex);
    checkMysqlThreadInit();
    bool myTransaction = false;
    if (!inTransaction) { // protect calls outside transactions
        inTransaction = true;
        myTransaction = true;
    }
    auto res = mysql_real_query(&db, query.c_str(), query.size());
    if (res) {
        std::string myError = getError(&db);
        rollback("");
        throw DatabaseException(myError, fmt::format("Mysql: mysql_real_query() failed: {}; query: {}", myError, query));
    }

    MYSQL_RES* mysqlRes = mysql_store_result(&db);
    if (!mysqlRes && mysql_field_count(&db)) {
        std::string myError = getError(&db);
        rollback("");
        throw DatabaseException(myError, fmt::format("Mysql: mysql_store_result() failed: {}; query: {}", myError, query));
    }
    if (myTransaction) {
        inTransaction = false;
    }

    return std::make_shared<MysqlResult>(mysqlRes);
}

std::shared_ptr<SQLResult> MySQLDatabase::select(const std::string& query)
{
    log_debug("{}", query);

    SqlAutoLock lock(sqlMutex);
    checkMysqlThreadInit();
    auto res = mysql_real_query(&db, query.c_str(), query.size());
    if (res) {
        std::string myError = getError(&db);
        throw DatabaseException(myError, fmt::format("Mysql: mysql_real_query() failed: {}; query: {}", myError, query));
    }

    MYSQL_RES* mysqlRes = mysql_store_result(&db);
    if (!mysqlRes && mysql_field_count(&db)) {
        std::string myError = getError(&db);
        throw DatabaseException(myError, fmt::format("Mysql: mysql_store_result() failed: {}; query: {}", myError, query));
    }

    return std::make_shared<MysqlResult>(mysqlRes);
}

void MySQLDatabase::del(std::string_view tableName, const std::string& clause, const std::vector<int>& ids)
{
    auto query = clause.empty() //
        ? fmt::format("DELETE FROM {}", identifier(std::string(tableName))) //
        : fmt::format("DELETE FROM {} WHERE {}", identifier(std::string(tableName)), clause);
    log_debug("{}", query);

    SqlAutoLock lock(sqlMutex);
    checkMysqlThreadInit();
    auto res = mysql_real_query(&db, query.c_str(), query.size());
    if (res) {
        std::string myError = getError(&db);
        rollback("");
        throw DatabaseException(myError, fmt::format("Mysql: mysql_real_query() failed: {}; query: {}", myError, query));
    }
}

void MySQLDatabase::execOnTable(std::string_view tableName, const std::string& query, int objId)
{
    log_debug("{}", query);

    SqlAutoLock lock(sqlMutex);
    checkMysqlThreadInit();
    auto res = mysql_real_query(&db, query.c_str(), query.size());
    if (res) {
        std::string myError = getError(&db);
        rollback("");
        throw DatabaseException(myError, fmt::format("Mysql: mysql_real_query() failed: {}; query: {}", myError, query));
    }
}

int MySQLDatabase::exec(const std::string& query, const std::string& getLastInsertId)
{
    log_debug("{}", query);

    SqlAutoLock lock(sqlMutex);
    checkMysqlThreadInit();
    auto res = mysql_real_query(&db, query.c_str(), query.size());
    if (res) {
        std::string myError = getError(&db);
        rollback("");
        throw DatabaseException(myError, fmt::format("Mysql: mysql_real_query() failed: {}; query: {}", myError, query));
    }
    int insertId = -1;
    if (!getLastInsertId.empty())
        insertId = mysql_insert_id(&db);
    return insertId;
}

void MySQLDatabase::execOnly(const std::string& query)
{
    log_debug("{}", query);

    SqlAutoLock lock(sqlMutex);
    checkMysqlThreadInit();
    auto res = mysql_real_query(&db, query.c_str(), query.size());
    if (res) {
        std::string myError = getError(&db);
        log_error("{}\n{}", myError, fmt::format("Mysql: mysql_real_query() failed: {}; query: {}", myError, query));
    }
}

void MySQLDatabase::execMultiStatement(const std::vector<std::string>& statements)
{
    checkMysqlThreadInit();
    if (!transactionalTables)
        throw DatabaseException("Atomic batches require transactional MySQL tables", LINE_MESSAGE);

    // A reconnect mid-batch would silently lose the transaction.
    bool reconnect = false;
    const bool disabled = false;
    if (mysql_get_option(&db, MYSQL_OPT_RECONNECT, &reconnect)
        || (reconnect && mysql_options(&db, MYSQL_OPT_RECONNECT, &disabled)))
        throw DatabaseException("Cannot disable automatic MySQL reconnect for an atomic batch", LINE_MESSAGE);

    const auto restoreReconnect = [&] {
        if (reconnect && mysql_options(&db, MYSQL_OPT_RECONNECT, &reconnect))
            log_error("Failed to restore automatic MySQL reconnect: {}", getError(&db));
    };

    try {
        _exec("START TRANSACTION");
        for (const auto& statement : statements)
            _exec(statement);
        _exec("COMMIT");
    } catch (...) {
        if (mysql_rollback(&db)) {
            log_error("Failed to roll back MySQL batch: {}", getError(&db));
            // Prevent subsequent work from committing any remaining changes.
            mysql_close(&db);
            mysql_connection = false;
        } else {
            restoreReconnect();
        }
        throw;
    }
    restoreReconnect();
}

void MySQLDatabase::shutdownDriver()
{
}

void MySQLDatabase::storeInternalSetting(const std::string& key, const std::string& value)
{
    exec(fmt::format("INSERT INTO `{0}` (`key`, `value`) VALUES ({1}, {2}) ON DUPLICATE KEY UPDATE `value` = {2}",
        INTERNAL_SETTINGS_TABLE, quote(key), quote(value)));
}

void MySQLDatabase::_exec(const std::string& query)
{
    if (mysql_real_query(&db, query.c_str(), query.size())) {
        std::string myError = getError(&db);
        throw DatabaseException(myError, fmt::format("Mysql: error while updating db: {}; query: {}", myError, query));
    }
}

#endif // HAVE_MYSQL
