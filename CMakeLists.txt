# ~~~
# *GRB*
#
#  Gerbera - https://gerbera.io/
#
#  CMakeLists.txt - this file is part of Gerbera.
#
#  Copyright (C) 2016-2026 Gerbera Contributors
#
#  Gerbera is free software; you can redistribute it and/or modify
#  it under the terms of the GNU General Public License version 2
#  as published by the Free Software Foundation.
#
#  Gerbera is distributed in the hope that it will be useful,
#  but WITHOUT ANY WARRANTY; without even the implied warranty of
#  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
#  GNU General Public License for more details.
#
#  You should have received a copy of the GNU General Public License
#  along with Gerbera.  If not, see <http://www.gnu.org/licenses/>.
#
#  $Id$
# ~~~

cmake_minimum_required(VERSION 3.19 FATAL_ERROR)

# Only set for release tags. You should only see version "git" when built from a git snapshot
# tarball
set(GERBERA_VERSION "git")

project(
    Gerbera
    DESCRIPTION "UPnP Media Server"
    HOMEPAGE_URL "https://gerbera.io"
    LANGUAGES CXX C)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")

# Optimized unless asked otherwise
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE
        Release
        CACHE STRING "Build type" FORCE)
endif()

# cmake-format: off
# Install defaults, overridable with -D
set(CMAKE_INSTALL_BINDIR bin CACHE STRING "User executables")
set(CMAKE_INSTALL_DATADIR share/gerbera CACHE STRING "Read-only data")
set(CMAKE_INSTALL_MANDIR share/man/man1 CACHE STRING "Man pages")

option(WITH_NPUPNP            "Use npupnp instead of libupnp" OFF)
option(WITH_MAGIC             "Use libmagic to identify file mime types" ON)
option(WITH_MYSQL             "Store media information in MySQL DB" OFF)
option(WITH_PGSQL             "Store media information in PostgreSQL DB" OFF)
option(WITH_CURL              "CURL required for online services" ON)
option(WITH_INOTIFY           "Enable Inotify file monitoring support" ON)
option(WITH_JS                "Enable JavaScript for scripting" ON)
option(WITH_TAGLIB            "Use TagLib to extract audio file metadata" ON)
option(WITH_AVCODEC           "Use ffmpeg/libav to extract file metadata" OFF)
option(WITH_WAVPACK           "Use wavpack to extract audio file metadata" OFF)
option(WITH_FFMPEGTHUMBNAILER "Enable Thumbnail generation" OFF)
option(WITH_EXIF              "Use libexif to extract image metadata" ON)
option(WITH_EXIV2             "Use libexiv2 to extract image metadata" ON)
option(WITH_MATROSKA          "Use libmatroska to extract video/mkv metadata" ON)
option(WITH_SYSTEMD           "Install Systemd unit file and notify systemd" ON)
option(WITH_LASTFM            "Enable scrobbling to LastFM" OFF)
option(WITH_ICU               "Enable Support for transliteration" ON)
option(WITH_ZIP               "Enable zip for package download" ON)
option(WITH_ONLINE_SERVICES   "Enable support for Online Services" OFF) # currently there is no online service left, this enables compiling the empty shell
option(WITH_DEBUG             "Enables debug logging" ON)
option(WITH_DEBUG_OPTIONS     "Enables dedicated debug messages" ON)
option(WITH_TESTS             "Build unit tests" OFF)

option(INSTALL_DOC            "Install generated documentation into target" OFF)
option(INSTALL_ICONS          "Install additional container icons into target" ON)
option(BUILD_DOC              "Add 'doc' target to generate source documentation" OFF)
option(BUILD_CHANGELOG        "Build 'changelog.gz' file for Debian packages" OFF)

# For building packages without depending on the old system libupnp
option(STATIC_LIBUPNP         "Link to libupnp statically" OFF)

option(GERBERA_UNITY_BUILD    "Unity build of libgerbera, faster compile" OFF)
option(GERBERA_LTO            "Link time optimization" OFF)
# cmake-format: on

# Add the automatically determined parts of the RPATH which point to directories outside the build
# tree to the install RPATH. Must precede target creation.
set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)

# Leverage a modern C++ Set defaults here before we create targets
set(CMAKE_CXX_STANDARD 17)
# Cygwin requires extensions for a lot of the networking stuff.
if(CYGWIN)
    set(CMAKE_CXX_STANDARD_REQUIRED NO)
    set(CMAKE_CXX_EXTENSIONS YES)
else(CYGWIN)
    set(CMAKE_CXX_STANDARD_REQUIRED YES)
    set(CMAKE_CXX_EXTENSIONS NO)
endif(CYGWIN)

add_library(
    libgerbera STATIC
    src/action_request.cc
    src/action_request.h
    src/cds/cds_container.cc
    src/cds/cds_container.h
    src/cds/cds_enums.cc
    src/cds/cds_enums.h
    src/cds/cds_item.cc
    src/cds/cds_item.h
    src/cds/cds_objects.cc
    src/cds/cds_objects.h
    src/cds/cds_resource.cc
    src/cds/cds_resource.h
    src/common.h
    src/config/config_definition.cc
    src/config/config_definition.h
    src/config/config_generator.cc
    src/config/config_generator.h
    src/config/config_int_types.h
    src/config/config_manager.cc
    src/config/config_manager.h
    src/config/config_option_enum.h
    src/config/config_options.cc
    src/config/config_options.h
    src/config/config_setup.cc
    src/config/config_setup.h
    src/config/config_val.h
    src/config/grb_compile_info.cc
    src/config/grb_runtime.cc
    src/config/grb_runtime.h
    src/config/result/autoscan.cc
    src/config/result/autoscan.h
    src/config/result/box_layout.cc
    src/config/result/box_layout.h
    src/config/result/client_config.cc
    src/config/result/client_config.h
    src/config/result/directory_tweak.cc
    src/config/result/directory_tweak.h
    src/config/result/dynamic_content.cc
    src/config/result/dynamic_content.h
    src/config/result/edit_helper.h
    src/config/result/transcoding.cc
    src/config/result/transcoding.h
    src/config/setup/config_setup_array.cc
    src/config/setup/config_setup_array.h
    src/config/setup/config_setup_autoscan.cc
    src/config/setup/config_setup_autoscan.h
    src/config/setup/config_setup_bool.cc
    src/config/setup/config_setup_bool.h
    src/config/setup/config_setup_boxlayout.cc
    src/config/setup/config_setup_boxlayout.h
    src/config/setup/config_setup_client.cc
    src/config/setup/config_setup_client.h
    src/config/setup/config_setup_dictionary.cc
    src/config/setup/config_setup_dynamic.cc
    src/config/setup/config_setup_dynamic.h
    src/config/setup/config_setup_enum.h
    src/config/setup/config_setup_int.cc
    src/config/setup/config_setup_int.h
    src/config/setup/config_setup_path.cc
    src/config/setup/config_setup_path.h
    src/config/setup/config_setup_string.cc
    src/config/setup/config_setup_string.h
    src/config/setup/config_setup_time.cc
    src/config/setup/config_setup_time.h
    src/config/setup/config_setup_transcoding.cc
    src/config/setup/config_setup_transcoding.h
    src/config/setup/config_setup_tweak.cc
    src/config/setup/config_setup_tweak.h
    src/config/setup/config_setup_vector.cc
    src/config/setup/config_setup_vector.h
    src/config/setup/config_setup_writable_directories.cc
    src/config/setup/config_setup_writable_directories.h
    src/config/setup/setup_util.h
    src/content/autoscan_list.cc
    src/content/autoscan_list.h
    src/content/autoscan_setting.cc
    src/content/autoscan_setting.h
    src/content/cm_task.cc
    src/content/cm_task.h
    src/content/content.h
    src/content/content_manager.cc
    src/content/content_manager.h
    src/content/import_service.cc
    src/content/import_service.h
    src/content/inotify/autoscan_inotify.cc
    src/content/inotify/autoscan_inotify.h
    src/content/inotify/directory_watch.cc
    src/content/inotify/directory_watch.h
    src/content/inotify/inotify_handler.cc
    src/content/inotify/inotify_handler.h
    src/content/inotify/inotify_manager_cc.h
    src/content/inotify/inotify_manager.h
    src/content/inotify/inotify_types.cc
    src/content/inotify/inotify_types.h
    src/content/inotify/mt_inotify.cc
    src/content/inotify/mt_inotify.h
    src/content/inotify/scripting_inotify.cc
    src/content/inotify/scripting_inotify.h
    src/content/inotify/watch.h
    src/content/layout/builtin_layout.cc
    src/content/layout/builtin_layout.h
    src/content/layout/js_layout.cc
    src/content/layout/js_layout.h
    src/content/layout/layout.cc
    src/content/layout/layout_refresh.cc
    src/content/layout/layout.h
    src/content/onlineservice/curl_online_service.cc
    src/content/onlineservice/curl_online_service.h
    src/content/onlineservice/lastfm_scrobbler.cc
    src/content/onlineservice/lastfm_scrobbler.h
    src/content/onlineservice/lastfmlib.cc
    src/content/onlineservice/lastfmlib.h
    src/content/onlineservice/online_service.cc
    src/content/onlineservice/online_service.h
    src/content/onlineservice/online_service_helper.cc
    src/content/onlineservice/online_service_helper.h
    src/content/onlineservice/task_processor.cc
    src/content/onlineservice/task_processor.h
    src/content/scripting/cuesheet_parser_script.cc
    src/content/scripting/cuesheet_parser_script.h
    src/content/scripting/duk_compat.h
    src/content/scripting/import_script.cc
    src/content/scripting/import_script.h
    src/content/scripting/js_functions.cc
    src/content/scripting/js_functions.h
    src/content/scripting/metafile_parser_script.cc
    src/content/scripting/metafile_parser_script.h
    src/content/scripting/parser_script.cc
    src/content/scripting/parser_script.h
    src/content/scripting/playlist_parser_script.cc
    src/content/scripting/playlist_parser_script.h
    src/content/scripting/script.cc
    src/content/scripting/script.h
    src/content/scripting/script_names.h
    src/content/scripting/script_property.cc
    src/content/scripting/script_property.h
    src/content/scripting/scripting_runtime.cc
    src/content/scripting/scripting_runtime.h
    src/content/scripting/asx_playlist.cc
    src/content/scripting/asx_playlist.h
    src/content/scripting/xml_playlist.cc
    src/content/scripting/xml_playlist.h
    src/content/update_manager.cc
    src/content/update_manager.h
    src/content/open_playlist.cc
    src/content/open_playlist.h
    src/content/writable_playlist.cc
    src/content/writable_playlist.h
    src/content/writable_playlist_catalog.cc
    src/content/writable_playlist_catalog.h
    src/context.cc
    src/context.h
    src/contrib/md5/md5.c
    src/contrib/md5/md5.h
    src/database/database.cc
    src/database/database.h
    src/database/db_param.h
    src/database/mysql/mysql_database.cc
    src/database/mysql/mysql_database.h
    src/database/mysql/mysql_result.cc
    src/database/mysql/mysql_result.h
    src/database/postgres/postgres_database.cc
    src/database/postgres/postgres_database.h
    src/database/postgres/pg_result.cc
    src/database/postgres/pg_result.h
    src/database/postgres/pg_task.cc
    src/database/postgres/pg_task.h
    src/database/search_handler.cc
    src/database/search_handler.h
    src/database/sql_database.cc
    src/database/sql_database.h
    src/database/sql_format.h
    src/database/sql_migration.cc
    src/database/sql_migration.h
    src/database/sql_result.h
    src/database/sql_table.cc
    src/database/sql_table.h
    src/database/sqlite3/sl_result.cc
    src/database/sqlite3/sl_result.h
    src/database/sqlite3/sl_task.cc
    src/database/sqlite3/sl_task.h
    src/database/sqlite3/sqlite_config.cc
    src/database/sqlite3/sqlite_config.h
    src/database/sqlite3/sqlite_database.cc
    src/database/sqlite3/sqlite_database.h
    src/exceptions.cc
    src/exceptions.h
    src/gerbera.h
    src/iohandler/buffered_io_handler.cc
    src/iohandler/buffered_io_handler.h
    src/iohandler/curl_io_handler.cc
    src/iohandler/curl_io_handler.h
    src/iohandler/file_io_handler.cc
    src/iohandler/file_io_handler.h
    src/iohandler/io_handler.cc
    src/iohandler/io_handler.h
    src/iohandler/io_handler_buffer_helper.cc
    src/iohandler/io_handler_buffer_helper.h
    src/iohandler/io_handler_chainer.cc
    src/iohandler/io_handler_chainer.h
    src/iohandler/mem_io_handler.cc
    src/iohandler/mem_io_handler.h
    src/iohandler/playback_file_io_handler.cc
    src/iohandler/playback_file_io_handler.h
    src/iohandler/process_io_handler.cc
    src/iohandler/process_io_handler.h
    src/iohandler/seekable_transcode_io_handler.cc
    src/iohandler/seekable_transcode_io_handler.h
    src/metadata/exiv2_handler.cc
    src/metadata/exiv2_handler.h
    src/metadata/ffmpeg_handler.cc
    src/metadata/ffmpeg_handler.h
    src/metadata/ffmpeg_thumbnailer_handler.cc
    src/metadata/ffmpeg_thumbnailer_handler.h
    src/metadata/libexif_handler.cc
    src/metadata/libexif_handler.h
    src/metadata/matroska_handler.cc
    src/metadata/matroska_handler.h
    src/metadata/metacontent_handler.cc
    src/metadata/metacontent_handler.h
    src/metadata/metadata_enums.cc
    src/metadata/metadata_enums.h
    src/metadata/metafile_handler.cc
    src/metadata/metafile_handler.h
    src/metadata/metadata_handler.cc
    src/metadata/metadata_handler.h
    src/metadata/metadata_service.cc
    src/metadata/metadata_service.h
    src/metadata/resolution.cc
    src/metadata/resolution.h
    src/metadata/taglib_handler.cc
    src/metadata/taglib_handler.h
    src/metadata/wavpack_handler.cc
    src/metadata/wavpack_handler.h
    src/request_handler/file_request_handler.cc
    src/request_handler/file_request_handler.h
    src/request_handler/device_description_handler.cc
    src/request_handler/device_description_handler.h
    src/request_handler/request_handler.cc
    src/request_handler/request_handler.h
    src/request_handler/ui_handler.cc
    src/request_handler/ui_handler.h
    src/request_handler/upnp_desc_handler.cc
    src/request_handler/upnp_desc_handler.h
    src/request_handler/url_request_handler.cc
    src/request_handler/url_request_handler.h
    src/server.cc
    src/server.h
    src/subscription_request.cc
    src/subscription_request.h
    src/transcoding/transcode_dispatcher.cc
    src/transcoding/transcode_dispatcher.h
    src/transcoding/transcode_ext_handler.cc
    src/transcoding/transcode_ext_handler.h
    src/transcoding/soundtrack_cache.cc
    src/transcoding/soundtrack_cache.h
    src/transcoding/soundtrack_reader.cc
    src/transcoding/soundtrack_reader.h
    src/transcoding/transcode_int_handler.cc
    src/transcoding/transcode_int_handler.h
    src/transcoding/transcode_int_util.cc
    src/transcoding/transcode_int_util.h
    src/transcoding/transcode_io_handler.cc
    src/transcoding/transcode_io_handler.h
    src/transcoding/transcode_handler.cc
    src/transcoding/transcode_handler.h
    src/upnp/client_manager.cc
    src/upnp/client_manager.h
    src/upnp/clients.h
    src/upnp/compat.cc
    src/upnp/compat.h
    src/upnp/conn_mgr_service.cc
    src/upnp/conn_mgr_service.h
    src/upnp/cont_dir_service.cc
    src/upnp/cont_dir_service.h
    src/upnp/playlist_write_request.cc
    src/upnp/playlist_write_request.h
    src/upnp/headers.cc
    src/upnp/headers.h
    src/upnp/mr_reg_service.cc
    src/upnp/mr_reg_service.h
    src/upnp/quirks.cc
    src/upnp/quirks.h
    src/upnp/upnp_common.h
    src/upnp/upnp_service.cc
    src/upnp/upnp_service.h
    src/upnp/xml_builder.cc
    src/upnp/xml_builder.h
    src/util/enum_iterator.h
    src/util/executor.h
    src/util/ffmpeg_compat.h
    src/util/fmt_compat.h
    src/util/generic_task.cc
    src/util/generic_task.h
    src/util/grb_fs.cc
    src/util/grb_fs.h
    src/util/grb_net.cc
    src/util/grb_net.h
    src/util/grb_time.cc
    src/util/grb_time.h
    src/util/jpeg_resolution.cc
    src/util/logger.cc
    src/util/logger.h
    src/util/mime.cc
    src/util/mime.h
    src/util/process_executor.cc
    src/util/process_executor.h
    src/util/string_converter.cc
    src/util/string_converter.h
    src/util/thread_executor.cc
    src/util/thread_executor.h
    src/util/thread_runner.h
    src/util/timer.cc
    src/util/timer.h
    src/util/tools.cc
    src/util/tools.h
    src/util/url.cc
    src/util/url.h
    src/util/url_utils.cc
    src/util/url_utils.h
    src/web/action.cc
    src/web/add.cc
    src/web/add_object.cc
    src/web/auth.cc
    src/web/clients.cc
    src/web/config_load.cc
    src/web/config_save.cc
    src/web/containers.cc
    src/web/directories.cc
    src/web/edit_load.cc
    src/web/edit_save.cc
    src/web/files.cc
    src/web/items.cc
    src/web/page_request.cc
    src/web/page_request.h
    src/web/pages.h
    src/web/remove.cc
    src/web/session_manager.cc
    src/web/session_manager.h
    src/web/sync.cc
    src/web/tasks.cc
    src/web/web_autoscan.cc
    src/web/web_request_handler.cc
    src/web/web_request_handler.h
    src/web/web_update.cc)
target_include_directories(libgerbera PUBLIC "${CMAKE_SOURCE_DIR}/src")
# Avoid duplicate "lib" prefix
set_target_properties(libgerbera PROPERTIES PREFIX "" UNITY_BUILD ${GERBERA_UNITY_BUILD})
set_target_properties(libgerbera PROPERTIES UNITY_BUILD_CODE_BEFORE_INCLUDE "#undef GRB_LOG_FAC")

add_executable(
    gerbera
    src/main.cc)
target_link_libraries(
    gerbera
    PRIVATE libgerbera)

if(GERBERA_LTO)
    include(CheckIPOSupported)
    check_ipo_supported()
    set_property(TARGET libgerbera gerbera PROPERTY INTERPROCEDURAL_OPTIMIZATION ON)
endif()

# Warnings are nice
target_compile_options(gerbera PRIVATE -Wall)
target_compile_options(libgerbera PRIVATE -Wall)

# System specific stuff
if(${CMAKE_SYSTEM_NAME} MATCHES ".*(SunOS|Solaris).*")
    target_compile_definitions(libgerbera PUBLIC SOLARIS)
elseif(${CMAKE_SYSTEM_NAME} MATCHES ".*BSD.*")
    target_compile_definitions(libgerbera PUBLIC BSD)
endif()

# Generate Compile Information
include("GenCompileInfo")
generate_compile_info()
# Per-commit values only where used, keeps other command lines cacheable
set_property(
    SOURCE src/config/grb_compile_info.cc
    PROPERTY COMPILE_DEFINITIONS COMPILE_INFO="${COMPILE_INFO}" GIT_BRANCH="${GIT_BRANCH}"
             GIT_COMMIT_HASH="${GIT_COMMIT_HASH}")

if((${GERBERA_VERSION} STREQUAL "git") AND (NOT "${GIT_TAG}" STREQUAL ""))
    # Master/git build so use git info
    set(GERBERA_VERSION ${GIT_TAG})
else()
    target_compile_definitions(libgerbera PUBLIC GERBERA_RELEASE)
endif()
message(STATUS "Gerbera Version: ${GERBERA_VERSION}")
set_property(
    SOURCE src/server.cc src/config/grb_runtime.cc src/config/config_definition.cc src/web/auth.cc
    PROPERTY COMPILE_DEFINITIONS GERBERA_VERSION="${GERBERA_VERSION}")
# Absolute overrides stay absolute
get_filename_component(GERBERA_FULL_DATADIR "${CMAKE_INSTALL_DATADIR}" ABSOLUTE BASE_DIR
                       "${CMAKE_INSTALL_PREFIX}")
get_filename_component(GERBERA_FULL_BINDIR "${CMAKE_INSTALL_BINDIR}" ABSOLUTE BASE_DIR
                       "${CMAKE_INSTALL_PREFIX}")
target_compile_definitions(libgerbera PRIVATE PACKAGE_DATADIR="${GERBERA_FULL_DATADIR}")

if(WITH_DEBUG)
    target_compile_definitions(libgerbera PUBLIC TOMBDEBUG)
    if(WITH_DEBUG_OPTIONS)
        target_compile_definitions(libgerbera PUBLIC GRBDEBUG)
        target_compile_definitions(libgerbera PUBLIC SPDLOG_ACTIVE_LEVEL=SPDLOG_LEVEL_TRACE)
    else()
        target_compile_definitions(libgerbera PUBLIC SPDLOG_ACTIVE_LEVEL=SPDLOG_LEVEL_DEBUG)
    endif()
else()
    target_compile_definitions(libgerbera PUBLIC SPDLOG_ACTIVE_LEVEL=SPDLOG_LEVEL_INFO)
endif()

find_package(Threads REQUIRED)
target_link_libraries(
    libgerbera
    PUBLIC Threads::Threads)

include(CheckLibraryExists)
include(CheckCSourceCompiles)
check_library_exists(atomic __atomic_fetch_add_4 "" HAVE_ATOMIC)
if(HAVE_ATOMIC)
    target_link_libraries(libgerbera PUBLIC atomic)
endif(HAVE_ATOMIC)

find_package(Filesystem REQUIRED)
target_link_libraries(
    libgerbera
    PUBLIC std::filesystem)

check_c_source_compiles(
    "
#define LIBICONV_PLUG 1 /* in case libiconv header is in include path */
#include <stddef.h>
#include <iconv.h>
int main(int argc, char **argv) {
  return !iconv_open(NULL,NULL);
}"
    ICONV_IN_LIBC)

if(NOT ICONV_IN_LIBC)
    find_package(Iconv REQUIRED)
    target_link_libraries(libgerbera PUBLIC Iconv::Iconv)
    set(CMAKE_REQUIRED_LIBRARIES Iconv::Iconv)
else()
    target_compile_definitions(libgerbera PUBLIC LIBICONV_PLUG=1)
endif()

include(CheckPrototypeDefinition)
check_prototype_definition(
    iconv "size_t iconv(iconv_t cd, const char **src, size_t *srcl, char **dst, size_t *dstl)" 0
    "iconv.h" ICONV_SRC_CONST)
if(ICONV_SRC_CONST AND NOT CMAKE_SYSTEM_NAME MATCHES ".*(SunOS|Solaris).*")
    target_compile_definitions(libgerbera PRIVATE ICONV_CONST)
endif()
unset(CMAKE_REQUIRED_LIBRARIES)

find_package(UUID REQUIRED)
target_link_libraries(
    libgerbera
    PUBLIC UUID::UUID)

find_package(LFS REQUIRED)
target_compile_definitions(libgerbera PUBLIC ${LFS_DEFINITIONS})
target_compile_options(libgerbera PUBLIC ${LFS_COMPILE_OPTIONS})
target_link_libraries(
    libgerbera
    PUBLIC ${LFS_LIBRARIES})

if(WITH_NPUPNP)
    set(REQ_NPUPNP_VERSION 4.2.1)

    find_package(NPUPNP ${REQ_NPUPNP_VERSION} QUIET)

    if(NOT TARGET NPUPNP::NPUPNP)
        find_package(npupnp ${REQ_NPUPNP_VERSION} QUIET)
        if(TARGET npupnp::npupnp)
            add_library(NPUPNP::NPUPNP ALIAS npupnp::npupnp)
        endif()
    endif()
    if(NOT TARGET NPUPNP::NPUPNP)
        message(
            FATAL_ERROR
                "Gerbera failed to find libnpupnp! at least version ${REQ_UPNP_VERSION} is needed.")
    endif()
    # Conan autogenerated targets dont set a version, but to set name_VERSION var
    get_target_property(_UPNP_VERSION NPUPNP::NPUPNP VERSION)
    if(NOT _UPNP_VERSION)
        set(_UPNP_VERSION ${npupnp_VERSION})
    endif()
    get_target_property(_UPNP_LIB NPUPNP::NPUPNP LOCATION)

    # Check and warn for libnpupnp features
    include(CheckCXXSymbolExists)
    get_target_property(UPNP_INCLUDE_DIR NPUPNP::NPUPNP INTERFACE_INCLUDE_DIRECTORIES)
    check_cxx_symbol_exists(UPNP_ENABLE_IPV6 "${UPNP_INCLUDE_DIR}/upnpconfig.h" UPNP_HAS_IPV6)
    if(NOT UPNP_HAS_IPV6)
        message(FATAL_ERROR "Gerbera requires libnpupnp with IPv6 support.")
    endif()

    check_cxx_symbol_exists(UPNP_HAVE_TOOLS "${UPNP_INCLUDE_DIR}/upnpconfig.h" UPNP_HAS_TOOLS)
    if(NOT UPNP_HAS_TOOLS)
        message(WARNING [=[
    !! It is strongly recommended to build libupnp with --enable-tools !!
        ]=])
    endif()

    message(STATUS "Found libnpupnp: ${_UPNP_LIB} (found version ${_UPNP_VERSION})")

    target_compile_definitions(libgerbera PUBLIC USING_NPUPNP)
    target_link_libraries(libgerbera PUBLIC NPUPNP::NPUPNP)
else()
    set(REQ_UPNP_VERSION 1.14.6)
    if(CMAKE_SYSTEM_NAME MATCHES "Darwin")
        # Determine processor type as there are different paths for "brew" installation.
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64") # "arm64" -> Apple Silicon
            set(ENV{PKG_CONFIG_PATH}
                "$ENV{PKG_CONFIG_PATH}:/opt/homebrew/Cellar/libupnp/lib/pkgconfig")
            list(APPEND CMAKE_PREFIX_PATH "/opt/homebrew/Cellar/libupnp")
            list(APPEND CMAKE_PKG_CONFIG_PC_LIB_DIRS "/opt/homebrew/Cellar/libupnp/lib/pkgconfig")
        else() # "x86_64" -> Intel (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64")
            set(ENV{PKG_CONFIG_PATH}
                "$ENV{PKG_CONFIG_PATH}:/usr/local/Cellar/libupnp/lib/pkgconfig")
            list(APPEND CMAKE_PREFIX_PATH "/usr/local/opt/libupnp")
            list(APPEND CMAKE_PKG_CONFIG_PC_LIB_DIRS "/usr/local/Cellar/libupnp/lib/pkgconfig")
        endif()
    endif()
    # LibUPnP official target since 1.16 (Lib version 18) This will prefer the provided
    # UPNPConfig.cmake if found, if not, it will fall back our FindUPNP.cmake
    find_package(UPNP ${REQ_UPNP_VERSION} QUIET)
    if(NOT TARGET UPNP::UPNP)
        # Conan packages have autogenerated CMake packages under pupnp::pupnp
        find_package(pupnp ${REQ_UPNP_VERSION} QUIET)
        if(TARGET pupnp::pupnp) #
            add_library(UPNP::UPNP ALIAS pupnp::pupnp)
        endif()
    endif()
    if(NOT TARGET UPNP::UPNP)
        message(
            FATAL_ERROR
                "Gerbera failed to find libupnp! at least version ${REQ_UPNP_VERSION} is needed.")
    endif()
    # Conan autogenerated targets dont set a version, but to set name_VERSION var
    get_target_property(_UPNP_VERSION UPNP::UPNP VERSION)
    if(NOT _UPNP_VERSION)
        set(_UPNP_VERSION ${pupnp_VERSION})
    endif()
    get_target_property(_UPNP_LIB UPNP::UPNP LOCATION)
    # Provide our own status message as we search QUIET-ly
    message(STATUS "Found libupnp: ${_UPNP_LIB} (found version ${_UPNP_VERSION})")

    # Check and warn for libupnp features
    include(CheckCXXSymbolExists)
    get_target_property(UPNP_INCLUDE_DIR UPNP::UPNP INTERFACE_INCLUDE_DIRECTORIES)
    check_cxx_symbol_exists(UPNP_ENABLE_IPV6 "${UPNP_INCLUDE_DIR}/upnpconfig.h" UPNP_HAS_IPV6)
    if(NOT UPNP_HAS_IPV6)
        message(FATAL_ERROR "Gerbera requires libupnp with IPv6 support.")
    endif()

    check_cxx_symbol_exists(UPNP_MINISERVER_REUSEADDR "${UPNP_INCLUDE_DIR}/upnpconfig.h"
                            UPNP_HAS_REUSEADDR)
    if(NOT UPNP_HAS_REUSEADDR)
        message(WARNING [=[
    !! It is strongly recommended to build libupnp with --enable-reuseaddr !!
    Without this option Gerbera will be unable to restart with the same port number.]=])
    endif()

    check_cxx_symbol_exists(UPNP_ENABLE_BLOCKING_TCP_CONNECTIONS "${UPNP_INCLUDE_DIR}/upnpconfig.h"
                            UPNP_HAS_BLOCKING_TCP)
    if(UPNP_HAS_BLOCKING_TCP)
        message(WARNING [=[
    !! It is strongly recommended to build libupnp with --disable-blocking-tcp-connections !!
    Without this option non-responsive control points can cause libupnp to hang.]=])
    endif()

    check_cxx_symbol_exists(UPNP_HAVE_TOOLS "${UPNP_INCLUDE_DIR}/upnpconfig.h" UPNP_HAS_TOOLS)
    if(NOT UPNP_HAS_TOOLS)
        message(WARNING [=[
    !! It is strongly recommended to build libupnp with --enable-tools !!
        ]=])
    endif()

    target_link_libraries(libgerbera PUBLIC UPNP::UPNP)
endif()

find_package(fmt 7.1.3 REQUIRED)
target_link_libraries(
    libgerbera
    PUBLIC fmt::fmt)

find_package(spdlog 1.8.1 REQUIRED)
target_link_libraries(
    libgerbera
    PUBLIC spdlog::spdlog)

find_package(jsoncpp REQUIRED)
target_link_libraries(
    libgerbera
    PUBLIC jsoncpp::jsoncpp)

if(WITH_ZIP)
    find_package(libzippp REQUIRED)
    target_link_libraries(libgerbera PUBLIC zippp::zippp)
    target_compile_definitions(libgerbera PUBLIC LIBZIPPP_VERSION="${ZIPPP_VERSION}")
    target_compile_definitions(libgerbera PUBLIC HAVE_ZIP)

    find_package(libzip REQUIRED)
    target_link_libraries(libgerbera PUBLIC zip::zip)
endif()

find_package(pugixml REQUIRED)
target_link_libraries(
    libgerbera
    PUBLIC pugixml::pugixml)

find_package(SQLite3 3.7.11 REQUIRED)
target_link_libraries(
    libgerbera
    PUBLIC SQLite::SQLite3)

find_package(cxxopts 3.2.0 REQUIRED)
target_include_directories(libgerbera PUBLIC ${CXXOPTS_INCLUDE_DIRS})

# We should probably move these two out to their own FindLocale
include(CheckFunctionExists)
check_function_exists(nl_langinfo HAVE_NL_LANGINFO)
if(HAVE_NL_LANGINFO)
    target_compile_definitions(libgerbera PUBLIC HAVE_NL_LANGINFO)
endif()
check_function_exists(setlocale HAVE_SETLOCALE)
if(HAVE_SETLOCALE)
    target_compile_definitions(libgerbera PUBLIC HAVE_SETLOCALE)
endif()

# Link to the socket library if it exists. This is something you need on Solaris/OmniOS/Joyent
find_library(
    SOCKET_LIBRARY socket)
if(SOCKET_LIBRARY)
    target_link_libraries(libgerbera PUBLIC ${SOCKET_LIBRARY})
endif()

# Link to the network library if it exists. This is something you need on Haiku
find_library(
    NETWORK_LIBRARY network)
if(NETWORK_LIBRARY)
    target_link_libraries(libgerbera PUBLIC ${NETWORK_LIBRARY})
endif()

# Link to libnsl (Network services library) if it exists. This is something you need on
# Solaris/OmniOS/Joyent
find_library(
    NSL_LIBRARY nsl)
if(NSL_LIBRARY)
    target_link_libraries(libgerbera PUBLIC ${NSL_LIBRARY})
endif()

find_path(
    EXECINFO_INCLUDE_DIR
    NAMES execinfo.h)
if(EXECINFO_INCLUDE_DIR)
    target_compile_definitions(libgerbera PUBLIC HAVE_EXECINFO)
    find_library(EXECINFO_LIBRARY execinfo)
    if(EXECINFO_LIBRARY)
        target_link_libraries(libgerbera PUBLIC ${EXECINFO_LIBRARY})
    endif()
endif()

if(WITH_INOTIFY)
    find_package(Inotify REQUIRED)
    target_link_libraries(libgerbera PUBLIC Inotify::Inotify)
    target_compile_definitions(libgerbera PUBLIC HAVE_INOTIFY)
endif()

if(WITH_JS)
    find_package(duktape REQUIRED)
    target_link_libraries(libgerbera PUBLIC duktape::duktape)
    target_compile_definitions(libgerbera PUBLIC HAVE_JS)
endif()

if(WITH_MYSQL)
    find_package(mariadb-connector-c QUIET)
    if(mariadb-connector-c_FOUND)
        target_include_directories(libgerbera PUBLIC ${mariadb-connector-c_INCLUDE_DIRS})
        target_link_libraries(libgerbera PUBLIC ${mariadb-connector-c_LIBS}
                                                ${mariadb-connector-c_LIBRARIES})
        target_compile_definitions(libgerbera PUBLIC HAVE_MYSQL)

        if(NOT TARGET openssl::openssl)
            # automatically included by CONAN
            find_package(OpenSSL REQUIRED)
            target_link_libraries(libgerbera PUBLIC OpenSSL::SSL OpenSSL::Crypto)
        endif()
    else()
        find_package(MySQL REQUIRED)
        target_include_directories(libgerbera PUBLIC ${MYSQL_INCLUDE_DIRS})
        target_link_libraries(libgerbera PUBLIC ${MYSQL_CLIENT_LIBS})
        target_compile_definitions(libgerbera PUBLIC HAVE_MYSQL)
    endif()
endif()

# Reuse the crypto provider supplied by Conan or the system, when available.
if(NOT TARGET openssl::openssl AND NOT TARGET OpenSSL::Crypto)
    find_package(OpenSSL 1.1 QUIET COMPONENTS Crypto)
endif()
if(TARGET openssl::openssl OR TARGET OpenSSL::Crypto)
    if(TARGET openssl::openssl)
        target_link_libraries(libgerbera PRIVATE openssl::openssl)
    else()
        target_link_libraries(libgerbera PRIVATE OpenSSL::Crypto)
    endif()
    target_compile_definitions(libgerbera PUBLIC HAVE_RESOURCE_DIGEST)
endif()

if(WITH_PGSQL)
    find_package(libpqxx REQUIRED)
    if(libpqxx_FOUND)
        # libpqxx 8.x headers require C++20; keep it to the sources including pqxx headers so the
        # rest stays on the default (C++17). (CXX_STANDARD is target-only, hence per-source
        # COMPILE_OPTIONS. test/database/test_database.cc is covered in
        # test/database/CMakeLists.txt.)
        if(libpqxx_VERSION VERSION_GREATER_EQUAL "8.0")
            set_property(
                SOURCE src/database/database.cc src/database/postgres/pg_result.cc
                       src/database/postgres/pg_task.cc src/database/postgres/postgres_database.cc
                APPEND
                PROPERTY COMPILE_OPTIONS "-std=c++20")
        endif()
        target_include_directories(libgerbera PUBLIC ${libpqxx_INCLUDE_DIRS})
        target_link_libraries(libgerbera PUBLIC ${libpqxx_LIBS} ${libpqxx_LIBRARIES})
        target_link_libraries(libgerbera PUBLIC libpqxx::pqxx)
        target_compile_definitions(libgerbera PUBLIC HAVE_PGSQL)
    endif()
    find_package(PostgreSQL REQUIRED)
    if(PostgreSQL_FOUND)
        target_link_libraries(libgerbera PUBLIC PostgreSQL::PostgreSQL)
    endif()
endif()

if(WITH_CURL)
    find_package(CURL REQUIRED)
    target_link_libraries(libgerbera PUBLIC CURL::libcurl)

    target_compile_definitions(libgerbera PUBLIC HAVE_CURL)

    if(WITH_ONLINE_SERVICES)
        target_compile_definitions(libgerbera PUBLIC ONLINE_SERVICES)
    endif()
endif()

if(WITH_TAGLIB)
    find_package(Taglib 1.12 REQUIRED)
    if(NOT TARGET taglib::taglib)
        target_link_libraries(libgerbera PUBLIC Taglib::Taglib)
    else()
        target_link_libraries(libgerbera PUBLIC taglib::taglib)
    endif()
    target_compile_definitions(libgerbera PUBLIC HAVE_TAGLIB)
endif()

if(WITH_WAVPACK)
    if(CMAKE_SYSTEM_NAME MATCHES "Darwin")
        # Determine processor type as there are different paths for "brew" installation.
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64") # "arm64" -> Apple Silicon
            set(ENV{PKG_CONFIG_PATH}
                "$ENV{PKG_CONFIG_PATH}:/opt/homebrew/Cellar/wavpack/lib/pkgconfig")
            list(APPEND CMAKE_PREFIX_PATH "/opt/homebrew/Cellar/wavpack")
            list(APPEND CMAKE_PKG_CONFIG_PC_LIB_DIRS "/opt/homebrew/Cellar/wavpack/lib/pkgconfig")
        else() # "x86_64" -> Intel (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64")
            set(ENV{PKG_CONFIG_PATH}
                "$ENV{PKG_CONFIG_PATH}:/usr/local/Cellar/wavpack/lib/pkgconfig")
            list(APPEND CMAKE_PREFIX_PATH "/usr/local/Cellar/wavpack")
            list(APPEND CMAKE_PKG_CONFIG_PC_LIB_DIRS "/usr/local/Cellar/wavpack/lib/pkgconfig")
        endif()
    endif()
    find_package(wavpack 5.1.0 REQUIRED)
    target_include_directories(libgerbera PUBLIC ${wavpack_INCLUDE_DIRS})
    target_link_libraries(libgerbera PUBLIC wavpack::wavpack)
    target_compile_definitions(libgerbera PUBLIC HAVE_WAVPACK)
endif()

if(WITH_MAGIC)
    find_package(LibMagic REQUIRED)
    target_include_directories(libgerbera PUBLIC ${LibMagic_INCLUDE_DIRS})
    target_link_libraries(libgerbera PUBLIC ${LibMagic_LIBRARIES})
    target_compile_definitions(libgerbera PUBLIC HAVE_MAGIC)
endif()

if(WITH_AVCODEC)
    find_package(FFMPEG REQUIRED)
    target_link_libraries(libgerbera PUBLIC PkgConfig::FFMPEG)
    target_compile_definitions(libgerbera PUBLIC HAVE_FFMPEG)

    include(CheckStructHasMember)
    set(CMAKE_REQUIRED_LIBRARIES PkgConfig::FFMPEG)
    check_struct_has_member("struct AVStream" codecpar libavformat/avformat.h
                            HAVE_AVSTREAM_CODECPAR LANGUAGE C)
    if(HAVE_AVSTREAM_CODECPAR)
        target_compile_definitions(libgerbera PUBLIC HAVE_AVSTREAM_CODECPAR)
    endif()
    unset(CMAKE_REQUIRED_LIBRARIES)
endif()

if(WITH_FFMPEGTHUMBNAILER)
    find_package(FFMpegThumbnailer REQUIRED)
    target_include_directories(libgerbera PUBLIC ${FFMPEGTHUMBNAILER_INCLUDE_DIR})
    target_link_libraries(libgerbera PUBLIC ${FFMPEGTHUMBNAILER_LIBRARIES})
    target_compile_definitions(libgerbera PUBLIC HAVE_FFMPEGTHUMBNAILER)
    target_compile_definitions(
        libgerbera PUBLIC FFMPEGTHUMBNAILER_VERSION="${FFMPEGTHUMBNAILER_VERSION_STRING}")
endif()

if(WITH_EXIF)
    find_package(EXIF REQUIRED)
    target_include_directories(libgerbera PUBLIC ${EXIF_INCLUDE_DIRS})
    target_link_libraries(libgerbera PUBLIC ${EXIF_LIBRARIES})
    target_compile_definitions(libgerbera PUBLIC HAVE_LIBEXIF)
    target_compile_definitions(libgerbera PUBLIC EXIF_VERSION="${EXIF_VERSION}")
endif()

if(WITH_EXIV2)
    find_package(LibExiv2 REQUIRED)
    target_link_libraries(libgerbera PUBLIC LibExiv2::LibExiv2)
    target_compile_definitions(libgerbera PUBLIC HAVE_EXIV2)
    # Exiv still uses std::auto_ptr
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_definitions(libgerbera PUBLIC _LIBCPP_ENABLE_CXX17_REMOVED_AUTO_PTR)
    endif()
endif()

if(WITH_MATROSKA)
    find_package(EBML REQUIRED)

    target_include_directories(libgerbera PUBLIC ${EBML_INCLUDE_DIRS})
    target_link_libraries(libgerbera PUBLIC ${EBML_LIBRARIES})

    find_package(Matroska REQUIRED)
    target_include_directories(libgerbera PUBLIC ${Matroska_INCLUDE_DIRS})
    target_link_libraries(libgerbera PUBLIC ${Matroska_LIBRARIES})

    target_compile_definitions(libgerbera PUBLIC HAVE_MATROSKA)
endif()

if(WITH_LASTFM)
    find_package(LastFMLib QUIET)
    if(LastFMLib_FOUND)
        target_include_directories(libgerbera PUBLIC ${LastFMLib_INCLUDE_DIRS})
        target_link_libraries(libgerbera PUBLIC ${LastFMLib_LIBRARIES})
        target_compile_definitions(libgerbera PUBLIC HAVE_LASTFMLIB)
        target_compile_definitions(libgerbera PUBLIC HAVE_LASTFM)
        message("-- Found LastFMLib ${LastFMLib_LIBRARIES}")
    else()
        if(WITH_CURL)
            message("-- Using GrbLastFMLib")
            target_compile_definitions(libgerbera PUBLIC HAVE_LASTFM)
        else()
            message(SEND_ERROR "-- GrbLastFMLib needs CURL")
            return()
        endif()
    endif()
endif()

#
# ICU for C/C++
#
if(WITH_ICU)
    if(CMAKE_SYSTEM_NAME MATCHES "Darwin")
        # Determine processor type as there are different paths for "brew" installation.
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64") # "arm64" -> Apple Silicon
            set(ENV{PKG_CONFIG_PATH} "$ENV{PKG_CONFIG_PATH}:/opt/homebrew/opt/icu4c/lib/pkgconfig")
            list(APPEND CMAKE_PREFIX_PATH "/opt/homebrew/opt/icu4c")
            list(APPEND CMAKE_PKG_CONFIG_PC_LIB_DIRS "/opt/homebrew/opt/icu4c/lib/pkgconfig")
        else() # "x86_64" -> Intel (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64")
            set(ENV{PKG_CONFIG_PATH} "$ENV{PKG_CONFIG_PATH}:/usr/local/opt/icu4c/lib/pkgconfig")
            list(APPEND CMAKE_PREFIX_PATH "/usr/local/opt/icu4c")
            list(APPEND CMAKE_PKG_CONFIG_PC_LIB_DIRS "/usr/local/opt/icu4c/lib/pkgconfig")
        endif()
    endif()
    find_package(ICU REQUIRED COMPONENTS i18n io uc)
    target_include_directories(libgerbera PUBLIC ${ICU_INCLUDE_DIRS})
    target_link_libraries(libgerbera PUBLIC ${ICU_LIBRARIES})
    target_compile_definitions(libgerbera PUBLIC HAVE_ICU)
endif()

find_package(ZLIB REQUIRED)
target_link_libraries(
    libgerbera
    PUBLIC ZLIB::ZLIB)

if(WITH_SYSTEMD AND (${CMAKE_SYSTEM_NAME} MATCHES "Linux"))
    find_package(Systemd)
    if(SYSTEMD_FOUND)
        set(SYSTEMD_DESCRIPTION "Gerbera Media Server with SQLite3")
        set(SYSTEMD_AFTER_TARGET "network.target network-online.target")
        if(WITH_MYSQL AND MYSQL_FOUND)
            set(SYSTEMD_AFTER_TARGET "mysql.target ${SYSTEMD_AFTER_TARGET}")
            set(SYSTEMD_DESCRIPTION "${SYSTEMD_DESCRIPTION} and MySQL")
        endif()
        if(WITH_PGSQL AND PostgreSQL_FOUND)
            set(SYSTEMD_AFTER_TARGET "postgresql.service ${SYSTEMD_AFTER_TARGET}")
            set(SYSTEMD_DESCRIPTION "${SYSTEMD_DESCRIPTION} and PostgreSQL")
        endif()
        set(SYSTEMD_WANTS_TARGET "network-online.target")

        configure_file(${CMAKE_SOURCE_DIR}/scripts/systemd/gerbera.service.cmake gerbera.service)
        message(STATUS "Configuring systemd unit file: gerbera.service")
        install(
            FILES ${CMAKE_CURRENT_BINARY_DIR}/gerbera.service
            DESTINATION ${SYSTEMD_UNIT_DIR}
            COMPONENT Gerbera)

        find_package(libsystemd)
        if(libsystemd_FOUND)
            target_include_directories(libgerbera PUBLIC ${LIBSYSTEMD_INCLUDE_DIRS})
            target_link_libraries(libgerbera PUBLIC ${LIBSYSTEMD_LIBRARIES})
            target_compile_definitions(libgerbera PUBLIC HAVE_SYSTEMD)
            target_compile_definitions(libgerbera PUBLIC LIBSYSTEMD_VERSION="${LIBSYSTEMD_VERSION}")
        else()
            message(FATAL_ERROR "libsystemd not found")
        endif()
    else()
        message(FATAL_ERROR "Systemd not found")
    endif()
endif()

if(BUILD_DOC)
    include(cmake/generateDoc.cmake)
    generate_documentation("${PROJECT_SOURCE_DIR}/doc/Doxyfile.in")
endif()

if(WITH_TESTS)
    message(STATUS "Configuring unit tests")
    # List tests at ctest time, not during build
    set(CMAKE_GTEST_DISCOVER_TESTS_DISCOVERY_MODE PRE_TEST)
    enable_testing()
    add_subdirectory(test)
endif()

include(GNUInstallDirs)

set(DEBIAN_EXTRA_FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/scripts/debian/postinst
    ${CMAKE_CURRENT_SOURCE_DIR}/scripts/debian/prerm
    ${CMAKE_CURRENT_SOURCE_DIR}/scripts/debian/postrm)

if(BUILD_CHANGELOG)
    add_custom_command(
        OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/changelog.gz"
        COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/scripts/debian/gitlog2changelog.sh Gerbera >
                "${CMAKE_CURRENT_BINARY_DIR}/changelog"
        COMMAND gzip -cn9 "${CMAKE_CURRENT_BINARY_DIR}/changelog" >
                "${CMAKE_CURRENT_BINARY_DIR}/changelog.gz"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        DEPENDS ChangeLog.md
        COMMENT "Building changelog")
    set(DEBIAN_EXTRA_FILES ${DEBIAN_EXTRA_FILES} "${CMAKE_CURRENT_BINARY_DIR}/changelog.gz")

    add_custom_target(changelog ALL DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/changelog.gz")

    install(
        FILES "${CMAKE_CURRENT_BINARY_DIR}/changelog.gz"
        DESTINATION "${CMAKE_INSTALL_DOCDIR}"
        COMPONENT Gerbera)
endif()

if(NOT CMAKE_SYSTEM_NAME MATCHES "Darwin")
    set(BASH_COMPLETION_DIR "${CMAKE_INSTALL_DATAROOTDIR}/bash-completion/completions")

    install(
        FILES scripts/gerbera-completion.sh
        DESTINATION "${BASH_COMPLETION_DIR}"
        RENAME gerbera
        COMPONENT Gerbera)
endif()

set(CMAKE_INSTALL_DEFAULT_COMPONENT_NAME "Gerbera")

install(
    TARGETS gerbera
    DESTINATION ${CMAKE_INSTALL_BINDIR}
    COMPONENT Gerbera)

if(INSTALL_ICONS)
    add_subdirectory(artwork/container-icons)
endif()

install(
    DIRECTORY ${PROJECT_SOURCE_DIR}/scripts/js
    DESTINATION ${CMAKE_INSTALL_DATADIR}
    COMPONENT Gerbera)
install(
    FILES ${PROJECT_SOURCE_DIR}/LICENSE.md
    DESTINATION ${CMAKE_INSTALL_DATADIR}/doc
    RENAME copyright
    COMPONENT Gerbera)
install(
    DIRECTORY ${PROJECT_SOURCE_DIR}/web
    DESTINATION ${CMAKE_INSTALL_DATADIR}
    COMPONENT Gerbera
    PATTERN web/dev EXCLUDE
    PATTERN web/doc EXCLUDE)

install(
    FILES config/config2.xsd
          src/database/mysql/mysql.sql
          src/database/mysql/mysql-drop.sql
          src/database/mysql/mysql-upgrade.xml
          src/database/sqlite3/sqlite3.sql
          src/database/sqlite3/sqlite3-drop.sql
          src/database/sqlite3/sqlite3-upgrade.xml
          src/database/postgres/postgres.sql
          src/database/postgres/postgres-drop.sql
          src/database/postgres/postgres-upgrade.xml
    DESTINATION ${CMAKE_INSTALL_DATADIR}
    COMPONENT Gerbera)
install(
    FILES ${PROJECT_SOURCE_DIR}/doc/gerbera.1
    DESTINATION ${CMAKE_INSTALL_MANDIR}
    COMPONENT Gerbera)

macro(makeLink root src dest comp)
    # Resolve DESTDIR and --prefix at install time, parent created in the same component
    install(CODE "set(link \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${root}/${dest}\")
              get_filename_component(link_dir \"\${link}\" DIRECTORY)
              file(MAKE_DIRECTORY \"\${link_dir}\")
              file(CREATE_LINK \"${src}\" \"\${link}\" SYMBOLIC)" COMPONENT "${comp}")
endmacro()

if(INSTALL_DOC)
    install(CODE "MESSAGE(\"${PROJECT_SOURCE_DIR}/doc/do_sphinx.sh\")" COMPONENT Documentation)
    install(CODE "EXECUTE_PROCESS(COMMAND ${PROJECT_SOURCE_DIR}/doc/do_sphinx.sh)"
            COMPONENT Documentation)
    install(
        DIRECTORY ${PROJECT_SOURCE_DIR}/doc/_build/dist/
        DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/dist
        COMPONENT Documentation)
    makelink(${CMAKE_INSTALL_DATADIR} ../doc/dist web/doc Documentation)

    if(BUILD_DOC)
        install(CODE "MESSAGE(\"${CMAKE_COMMAND} --build ${CMAKE_CURRENT_BINARY_DIR} -t doc\")")
        install(
            CODE "EXECUTE_PROCESS(COMMAND ${CMAKE_COMMAND} --build ${CMAKE_CURRENT_BINARY_DIR} -t doc)"
            COMPONENT SrcDoc)
        install(
            DIRECTORY ${PROJECT_SOURCE_DIR}/doc/_build/html/
            DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/dev
            COMPONENT SrcDoc)
        makelink(${CMAKE_INSTALL_DATADIR} ../doc/dev web/dev SrcDoc)
    endif()
endif()

include(packaging)
