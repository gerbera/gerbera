/*GRB*

    Gerbera - https://gerbera.io/

    test_autoscan_list.cc - this file is part of Gerbera.

    Copyright (C) 2016-2026 Gerbera Contributors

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

#include "config/result/autoscan.h"
#include "content/autoscan_list.h"

#include <gtest/gtest.h>

TEST(AutoscanListTest, create)
{
    auto list = AutoscanList();

    auto adir = std::make_shared<AutoscanDirectory>();
    adir->setLocation("/path/to/thing");

    list.add(adir);

    EXPECT_EQ(list.size(), 1);

    EXPECT_EQ(list.getKey("/path/to/thing"), adir);

    EXPECT_EQ(list.getKey("/path/to/other"), nullptr);
}

TEST(AutoscanListTest, RecursiveLookupPreservesExactRootLookup)
{
    AutoscanList list;
    auto scan = std::make_shared<AutoscanDirectory>("/music", AutoscanScanMode::Manual, true, false);
    list.add(scan);
    EXPECT_EQ(list.getKey("/music/child"), nullptr);
    EXPECT_EQ(list.getKey("/music/child", true), scan);
    EXPECT_EQ(list.getKey("/music-other", true), nullptr);

    list.remove(scan);
    auto root = std::make_shared<AutoscanDirectory>("/", AutoscanScanMode::Manual, true, false);
    list.add(root);
    EXPECT_EQ(list.getKey("/music/child", true), root);
}
