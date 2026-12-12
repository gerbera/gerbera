/*GRB*
    Gerbera - https://gerbera.io/

    Copyright (C) 2026 Gerbera Contributors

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

#ifndef GERBERA_WRITABLE_PLAYLIST_TEST_H
#define GERBERA_WRITABLE_PLAYLIST_TEST_H

#include "playlist_import_test.h"
#include "upnp/upnp_common.h"

#include <string>

class WritablePlaylistTest : public PlaylistImportTest {
protected:
    void startWith(const std::vector<fs::path>& paths, const std::string& recursive = {});
    pugi::xml_document action(const std::string& name, const std::map<std::string, std::string>& params, int fault = 0) const;
    pugi::xml_document browse(const std::string& id, bool metadata = false) const;
    void expectDirectoryScope(const std::string& id, bool allowed, bool folders = true) const;
    std::vector<std::string> namedPlaylists(const std::string& parent, const std::string& title) const;
    std::string create(const std::string& parent, const std::string& title, int fault = 0, const std::string& objectClass = UPNP_CLASS_PLAYLIST_CONTAINER) const;
    std::string append(const std::string& parent, const std::string& item, int fault = 0) const;
};

#endif
