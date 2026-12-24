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

#include "playlist_import_test.h"

#include "metadata/metadata_enums.h"
#include "upnp/upnp_common.h"

#include <algorithm>
#include <gtest/gtest.h>
#include <memory>
#include <string>

class CuesheetImportTest : public PlaylistImportTest {
protected:
    std::shared_ptr<CdsObject> findChild(const fs::path& folder, const std::string& title) const
    {
        const auto parent = database->findObjectByPath(folder, "", DbFileType::Directory);
        if (!parent)
            return nullptr;
        const auto entries = children(parent->getID());
        const auto entry = std::find_if(entries.begin(), entries.end(),
            [&title](const auto& child) { return child->getTitle() == title; });
        return entry != entries.end() ? *entry : nullptr;
    }
};

// The script receives the parent folder of the cue sheet and stores a modified copy of it.
// Treating these containers as items is only detected reliably with AddressSanitizer.
TEST_F(CuesheetImportTest, CreatesAlbumFromParentContainer)
{
    const auto folder = source / "disc";
    fs::create_directories(folder);
    writeBytes(folder / "disc.cue",
        "PERFORMER \"Cue Artist\"\n"
        "TITLE \"Cue Album\"\n"
        "FILE \"disc.wav\" WAVE\n"
        "  TRACK 01 AUDIO\n"
        "    TITLE \"First\"\n"
        "    INDEX 01 00:00:00\n");

    // Cue sheets are only evaluated by this import mode.
    start("grb");
    ASSERT_TRUE(waitFor([&] { return importsIdle() && findChild(folder, "Cue Album"); }, "Cue sheet import"));

    const auto album = findChild(folder, "Cue Album");
    EXPECT_TRUE(album->isContainer());
    EXPECT_EQ(album->getClass(), UPNP_CLASS_MUSIC_ALBUM);
    EXPECT_EQ(album->getMetaData(MetadataFields::M_ALBUMARTIST), "Cue Artist");
    EXPECT_TRUE(album->getMetaData(MetadataFields::M_TRACKNUMBER).empty());
    EXPECT_TRUE(album->getMetaData(MetadataFields::M_PARTNUMBER).empty());
}
