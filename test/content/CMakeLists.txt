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

add_executable(
    testcontent
    main.cc #
    test_autoscan_list.cc #
    test_builtin_layout.cc #
    test_playlist_update.cc #
    test_playlist_parser_script.cc #
    test_resolution.cc #
)

if(NOT TARGET GTest::gmock)
    target_link_libraries(testcontent PRIVATE libgerbera GTest::GTest)
else()
    target_link_libraries(testcontent PRIVATE libgerbera GTest::gmock)
endif()
# Tests run the gerbera binary
add_dependencies(testcontent gerbera)

target_compile_definitions(
    testcontent
    PRIVATE XML_PLAYLIST_FIXTURES="${CMAKE_SOURCE_DIR}/test/scripting/fixtures/xml-playlists")

if((WITH_TAGLIB OR WITH_AVCODEC) AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(testcontent PRIVATE playlist_import_test.cc test_playlist_file_classes.cc
                                       test_writable_playlist.cc)
    target_compile_definitions(testcontent PRIVATE GERBERA_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

    if(WITH_JS)
        target_sources(testcontent PRIVATE test_cuesheet_import.cc)
    endif()

    if(WITH_JS AND WITH_CURL)
        target_sources(testcontent PRIVATE test_writable_playlist_service.cc)
    endif()

    if(WITH_JS AND WITH_AVCODEC)
        target_sources(testcontent PRIVATE test_xml_playlist_import.cc test_asx_import.cc
                                           test_inotify_import.cc)
    endif()
endif()

include(GoogleTest)
gtest_discover_tests(
    testcontent DISCOVERY_TIMEOUT 60
    TEST_LIST GRB_CONTENT_TESTS
    PROPERTIES
    TIMEOUT 240)

if(WITH_INOTIFY AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set_property(
        DIRECTORY
        APPEND
        PROPERTY TEST_INCLUDE_FILES ${CMAKE_CURRENT_LIST_DIR}/CTestManip.cmake)
endif()

if(WITH_JS
   AND WITH_INOTIFY
   AND (WITH_TAGLIB OR WITH_AVCODEC)
   AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME PlaylistUpdateIntegration
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_playlist_updates.py
                         --binary $<TARGET_FILE:gerbera> --source-root ${CMAKE_SOURCE_DIR})
        set_tests_properties(PlaylistUpdateIntegration PROPERTIES RUN_SERIAL TRUE TIMEOUT 240)
    endif()
endif()
