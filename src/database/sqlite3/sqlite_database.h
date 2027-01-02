/*MT*

    MediaTomb - http://www.mediatomb.cc/

    sqlite_database.h - this file is part of MediaTomb.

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

/// @file database/sqlite3/sqlite_database.h
/// @brief Definitions of the Sqlite3Database, Sqlite3Result and Sqlite3Row classes.

#ifndef __SQLITE3_STORAGE_H__
#define __SQLITE3_STORAGE_H__

#include "database/sql_database.h"
#include "util/thread_runner.h"
#include "util/timer.h"

#include <mutex>
#include <queue>

class Sqlite3Database;
class Sqlite3Result;
class SLTask;

extern "C" {
struct sqlite3;
}

#define DELETE_CACHE_MAX_SIZE 500 // remove entries, if cache has more than 500 (default)

/// @brief The Database class implementation for using SQLite3
class Sqlite3Database
    : public Timer::Subscriber,
      public SQLDatabase {
public:
    Sqlite3Database(
        const std::shared_ptr<Config>& config,
        const std::shared_ptr<Mime>& mime,
        const std::shared_ptr<ConverterManager>& converterManager,
        std::shared_ptr<Timer> timer);

    /// @brief Generate Error Message and Set status
    std::string handleError(
        const std::string& query,
        const std::string& error,
        sqlite3* db,
        int errorCode);
    void timerNotify(const std::shared_ptr<Timer::Parameter>& param) override;

    void dropTables() override;

protected:
    void _exec(const std::string& query) override;
    void execMultiStatement(const std::vector<std::string>& statements) override;
    void execChecked(const std::string& query);
    std::string prepareDatabase(const fs::path& dbFilePath, GrbFile& dbFile);

private:
    void prepare();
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
    void handleException(const std::exception& exc, const std::string& lineMessage, bool recoverable = false);

    void storeInternalSetting(const std::string& key, const std::string& value) override;

    /// @brief database thread loop
    void threadProc();

    /// @brief schedule new task
    void addTask(const std::shared_ptr<SLTask>& task, bool onlyIfDirty = false);

    void threadCleanup() override { }
    bool threadCleanupRequired() const override { return false; }

    std::string startupError;

    std::unique_ptr<StdThreadRunner> threadRunner;

    std::shared_ptr<Timer> timer;

    /// @brief increased by shutdown attempt if the sqlite3 thread should terminate
    int shutdownFlag { 0 };

    /// @brief the tasks to be done by the sqlite3 thread
    std::queue<std::shared_ptr<SLTask>> taskQueue;
    bool taskQueueOpen {};

    mutable std::mutex del_mutex;
    using DelAutoLock = std::scoped_lock<std::mutex>;
    mutable std::vector<std::string> deletedEntries;
    std::size_t maxDeleteCount { DELETE_CACHE_MAX_SIZE };
    std::chrono::seconds lastDelete;

    bool dirty {};
    bool dbInitDone {};
    bool hasBackupTimer {};
    int sqliteStatus {};
    /// @brief maximum number of attempts to terminate gracefully
    int shutdownAttempts { 5 };
    fs::path dbFilePath;
};

/// @brief The Database class for using SQLite3 with transactions
class Sqlite3DatabaseWithTransactions : public SqlWithTransactions, public Sqlite3Database {
public:
    Sqlite3DatabaseWithTransactions(
        const std::shared_ptr<Config>& config,
        const std::shared_ptr<Mime>& mime,
        const std::shared_ptr<ConverterManager>& converterManager,
        const std::shared_ptr<Timer>& timer);

    bool hasActiveTransaction() const override { return SqlWithTransactions::hasActiveTransaction(); }
    void beginTransaction(std::string_view tName) override;
    void rollback(std::string_view tName) override;
    void commit(std::string_view tName) override;
};

#endif // __SQLITE3_STORAGE_H__
