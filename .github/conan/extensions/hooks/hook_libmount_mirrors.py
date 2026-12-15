# SPDX-License-Identifier: GPL-2.0-only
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
