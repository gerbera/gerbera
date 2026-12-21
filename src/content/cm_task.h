/*GRB*

    Gerbera - https://gerbera.io/

    cm_task.h - this file is part of Gerbera.

    Copyright (C) 2023-2026 Gerbera Contributors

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

/// @file content/cm_task.h
#ifndef __CM_TASK_H__
#define __CM_TASK_H__

#include "autoscan_setting.h"
#include "util/generic_task.h"
#include "util/grb_fs.h"

class AutoDirectory;
class CdsObject;
class ContentManager;
class Layout;
class TaskProcessor;
class Timer;

#ifdef ONLINE_SERVICES
class OnlineService;
#endif // ONLINE_SERVICES

/// @brief Task to add an entry to the database
class CMAddFileTask : public GenericTask, public std::enable_shared_from_this<CMAddFileTask> {
protected:
    std::shared_ptr<ContentManager> content;
    fs::directory_entry dirEnt;
    fs::path rootpath;
    AutoScanSetting asSetting;

public:
    CMAddFileTask(
        std::shared_ptr<ContentManager> content,
        fs::directory_entry dirEnt,
        fs::path rootpath,
        AutoScanSetting asSetting,
        bool cancellable = true);
    fs::path getPath() const;
    fs::path getRootPath() const;
    void run() override;
};

/// @brief Task to remove an entry from the database
class CMRemoveObjectTask : public GenericTask {
protected:
    std::shared_ptr<ContentManager> content;
    std::shared_ptr<AutoscanDirectory> adir;
    std::shared_ptr<CdsObject> object;
    fs::path path;
    bool all;
    bool rescanResource;

public:
    CMRemoveObjectTask(
        std::shared_ptr<ContentManager> content,
        std::shared_ptr<AutoscanDirectory> adir,
        std::shared_ptr<CdsObject> object,
        fs::path path,
        bool rescanResource,
        bool all);
    void run() override;
};

/// @brief Task to run a full rescan of a container
class CMRescanDirectoryTask : public GenericTask, public std::enable_shared_from_this<CMRescanDirectoryTask> {
protected:
    std::shared_ptr<ContentManager> content;
    std::shared_ptr<AutoscanDirectory> adir;
    int containerID;
    bool refreshExisting;

public:
    CMRescanDirectoryTask(
        std::shared_ptr<ContentManager> content,
        std::shared_ptr<AutoscanDirectory> adir,
        int containerId,
        bool cancellable,
        bool refreshExisting);
    std::shared_ptr<AutoscanDirectory> getAutoscanDirectory() const { return adir; }
    void run() override;
};

/// @brief Task to update audio display names before a normal library scan.
class CMRescanNameUpdatesTask : public GenericTask {
    std::shared_ptr<ContentManager> content;

public:
    explicit CMRescanNameUpdatesTask(std::shared_ptr<ContentManager> content);
    void run() override;
};

#ifdef ONLINE_SERVICES
/// @brief Task to update references to o line content
class CMFetchOnlineContentTask : public GenericTask {
protected:
    std::shared_ptr<ContentManager> content;
    std::shared_ptr<TaskProcessor> task_processor;
    std::shared_ptr<Timer> timer;
    std::shared_ptr<OnlineService> service;
    std::shared_ptr<Layout> layout;
    bool unscheduled_refresh;

public:
    CMFetchOnlineContentTask(
        std::shared_ptr<ContentManager> content,
        std::shared_ptr<TaskProcessor> taskProcessor,
        std::shared_ptr<Timer> timer,
        std::shared_ptr<OnlineService> service,
        std::shared_ptr<Layout> layout,
        bool cancellable,
        bool unscheduledRefresh);
    void run() override;
};
#endif

#endif
