/*GRB*
    Gerbera - https://gerbera.io/

    postgres_database.h - this file is part of Gerbera.

    Copyright (C) 2025-2026 Gerbera Contributors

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

/// @file database/postgres/postgres_database.h
/// @brief Definitions of the PostgresDatabase, PostgresSQLResult and PostgresSQLRow classes.

#ifndef __POSTGRES_DATABASE_H__
#define __POSTGRES_DATABASE_H__

#include "database/sql_database.h"
#include "util/thread_runner.h"
#include "util/timer.h"

#include <pqxx/pqxx>
#include <queue>

class PostgresSQLResult;
class PostgresSQLRow;
class PGTask;

/// @brief The Database class implementation for using Postgres
class PostgresDatabase
    : public SQLDatabase {
public:
    PostgresDatabase(
        std::shared_ptr<Config> config,
        std::shared_ptr<Mime> mime,
        std::shared_ptr<ConverterManager> converterManager);
    ~PostgresDatabase() override;

    void dropTables() override;

protected:
    void _exec(const std::string& query) override;
    void execMultiStatement(const std::vector<std::string>& statements) override;
    void execChecked(const std::string& query);
    std::string prepareDatabase();
    std::string getUnreferencedQuery(const std::string& table) override;

private:
    void run() override;
    void init() override;
    void shutdownDriver() override;
    std::shared_ptr<Database> getSelf() override;

    std::string quote(const std::string& value) const override;

    std::shared_ptr<SQLResult> select(const std::string& query) override;
    void del(std::string_view tableName, const std::string& clause, const std::vector<int>& ids) override;
    void execOnTable(std::string_view tableName, const std::string& query, int objId) override;
    int exec(const std::string& query, const std::string& getLastInsertId = "") override;
    void execOnly(const std::string& query) override;

    /// @brief Implement common behaviour on exceptions while calling the database
    /// @param exc Target Exception to handle
    /// @param lineMessage Text containing the source line of the exception
    /// @param recoverable roll back and rethrow instead of shutting down
    void handleException(
        const std::exception& exc,
        const std::string& lineMessage,
        bool recoverable = false);

    void storeInternalSetting(const std::string& key, const std::string& value) override;

    /// @brief database thread loop
    void threadProc();

    /// @brief schedule new task
    void addTask(const std::shared_ptr<PGTask>& task, bool onlyIfDirty = false);

    void threadCleanup() override { }
    bool threadCleanupRequired() const override { return false; }

    std::string startupError;
    std::unique_ptr<StdThreadRunner> threadRunner;
    std::unique_ptr<pqxx::connection> conn;
    std::shared_ptr<Timer> timer;
    /// @brief increased by shutdown attempt if the sqlite3 thread should terminate
    int shutdownFlag { 0 };
    /// @brief the tasks to be done by the sqlite3 thread
    std::queue<std::shared_ptr<PGTask>> taskQueue;
    bool taskQueueOpen {};
    bool dirty {};
    bool dbInitDone {};
    /// @brief maximum number of attempts to terminate gracefully
    int shutdownAttempts { 5 };
};

/// @brief The Database class for using Postgres with transactions
class PostgresDatabaseWithTransactions : public SqlWithTransactions, public PostgresDatabase {
public:
    PostgresDatabaseWithTransactions(
        const std::shared_ptr<Config>& config,
        const std::shared_ptr<Mime>& mime,
        const std::shared_ptr<ConverterManager>& converterManager);

    bool hasActiveTransaction() const override { return SqlWithTransactions::hasActiveTransaction(); }
    void beginTransaction(std::string_view tName) override;
    void rollback(std::string_view tName) override;
    void commit(std::string_view tName) override;
};

#endif // __POSTGRES_DATABASE_H__
