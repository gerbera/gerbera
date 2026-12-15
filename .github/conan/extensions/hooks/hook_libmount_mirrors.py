# SPDX-License-Identifier: GPL-2.0-only
#
# Gerbera - https://gerbera.io/
#
# hook_libmount_mirrors.py - this file is part of Gerbera.
#
# Copyright (C) 2016-2026 Gerbera Contributors
#
# Gerbera is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License version 2
# as published by the Free Software Foundation.
#
# Gerbera is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with Gerbera.  If not, see <http://www.gnu.org/licenses/>.

"""Provide mirrors for the libmount recipe while its kernel.org URL returns 404."""


def pre_source(conanfile):
    if conanfile.name != "libmount":
        return

    source = conanfile.conan_data.get("sources", {}).get(str(conanfile.version), {})
    url = source.get("url")
    prefix = "https://mirrors.edge.kernel.org/pub/linux/utils/util-linux/"
    if isinstance(url, str) and url.startswith(prefix) and source.get("sha256"):
        # Conan tries each URL in order and verifies the recipe's original digest.
        source["url"] = [url, url.replace("mirrors.edge", "cdn", 1), url.replace("mirrors.edge", "www", 1)]
