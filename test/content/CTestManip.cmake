# ~~~
# *GRB*
#
#  Gerbera - https://gerbera.io/
#
#  CTestManip.cmake - this file is part of Gerbera.
#
#  Copyright (C) 2026 Gerbera Contributors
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

# These tests restart UPnP between scans. Separate HTTP ports still share SSDP traffic.
foreach(content_test IN LISTS GRB_CONTENT_TESTS)
    if(content_test MATCHES
       "/PlaylistFileClassTest[.]UpdatesKeepPhysicalIdentityAndCompletePlaylistViews/")
        set_tests_properties("${content_test}" PROPERTIES RUN_SERIAL TRUE)
    endif()
endforeach()
