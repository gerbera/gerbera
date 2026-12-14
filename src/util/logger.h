/*MT*

    MediaTomb - http://www.mediatomb.cc/

    logger.h - this file is part of MediaTomb.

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

/// @file util/logger.h

#ifndef __LOGGER_H__
#define __LOGGER_H__

#include "util/fmt_compat.h"

#include <spdlog/spdlog.h>
#include <type_traits>

#ifdef GRBDEBUG
#include <array>
#include <map>
#endif

// Skip argument evaluation when disabled
#define log_debug(...) (spdlog::should_log(spdlog::level::trace) ? SPDLOG_TRACE(__VA_ARGS__) : void())
#define log_vdebug(...) (void)0
#define log_none(...) (void)0
#define log_dbg SPDLOG_TRACE
#define log_faci SPDLOG_DEBUG
#define log_info SPDLOG_INFO
#define log_warning SPDLOG_WARN
#define log_error SPDLOG_ERROR

enum class GrbLogFacility : unsigned int {
    thread,
    sqlite3,
    cds,
    server,
    config,
    content,
    update,
    mysql,
    sqldatabase,
    proc,
    autoscan,
    script,
    web,
    layout,
    exif,
    exiv2,
    transcoding,
    taglib,
    ffmpeg,
    wavpack,
    requests,
    device,
    connmgr,
    mrregistrar,
    xml,
    clients,
    iohandler,
    online,
    metadata,
    matroska,
    curl,
    util,
    inotify,
    thumbnailer,
    postgres,
    verbose,

    log_MAX,
};

#ifndef __cpp_lib_to_underlying
template <typename E>
constexpr auto to_underlying(E e) noexcept
{
    return static_cast<std::underlying_type_t<E>>(e);
}
#else
using std::to_underlying;
#endif

#ifdef GRBDEBUG
class GrbLogger {
public:
    static GrbLogger Logger;

    void init(unsigned long long debugMode);
    bool isDebugging(GrbLogFacility facility)
    {
        return GrbLogger::Logger.hasDebugging[to_underlying(facility)];
    }
    bool isDebugging(GrbLogFacility facility, GrbLogFacility facility2)
    {
        return GrbLogger::Logger.hasDebugging[to_underlying(facility)] && GrbLogger::Logger.hasDebugging[to_underlying(facility2)];
    }
    static std::string_view mapFacility(GrbLogFacility facility)
    {
        return GrbLogger::facilities[facility];
    }
    static std::string printFacility(unsigned long long facility);
    static unsigned long long remapFacility(const std::string& flag);
    static unsigned long long makeFacility(const std::string& optValue);

    bool isDebugLogging() { return debug; }
    void setDebugLogging(bool deb) { debug = deb; }

private:
    static std::map<GrbLogFacility, std::string_view> facilities;
    bool debug;

    std::array<bool, to_underlying(GrbLogFacility::log_MAX)> hasDebugging {};
};

#define log_facility(fac, ...) GrbLogger::Logger.isDebugging((fac)) ? log_faci(__VA_ARGS__) : log_dbg(__VA_ARGS__)
#define log_facility2(fac, fac2, ...) GrbLogger::Logger.isDebugging((fac), (fac2)) ? log_faci(__VA_ARGS__) : log_none(__VA_ARGS__)

// Default facility, keeps unity builds independent of include order
#ifndef GRB_LOG_FAC
#define GRB_LOG_FAC GrbLogFacility::util
#endif

#ifdef GRB_LOG_FAC

#undef log_debug
#undef log_vdebug

#define IS_DEBUGGING GrbLogger::Logger.isDebugging(GRB_LOG_FAC)
#define log_debug(...) ((IS_DEBUGGING ? spdlog::should_log(spdlog::level::debug) : spdlog::should_log(spdlog::level::trace)) ? (log_facility(GRB_LOG_FAC, __VA_ARGS__)) : void())
#define log_vdebug(...) log_facility2(GRB_LOG_FAC, GrbLogFacility::verbose, __VA_ARGS__)

#else

#define IS_DEBUGGING false

#endif

#else
class GrbLogger {
public:
    static GrbLogger Logger;

    bool isDebugLogging() const { return debug; }
    void setDebugLogging(bool deb) { debug = deb; }

private:
    bool debug;
};
#define log_facility(fac, ...) log_debug(__VA_ARGS__)
#define IS_DEBUGGING false

#endif

#define log_threading(...) log_facility(GrbLogFacility::thread, __VA_ARGS__)

#if FMT_VERSION >= 80100
template <typename T>
struct fmt::formatter<T, std::enable_if_t<std::is_enum_v<T>, char>>
    : formatter<std::underlying_type_t<T>> {
    template <typename FormatContext>
    auto format(const T& value, FormatContext& ctx) const -> decltype(ctx.out())
    {
        return fmt::formatter<std::underlying_type_t<T>>::format(
            static_cast<std::underlying_type_t<T>>(value), ctx);
    }
};
#endif

#endif // __LOGGER_H__
