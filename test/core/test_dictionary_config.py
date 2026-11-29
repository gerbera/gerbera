#!/usr/bin/env python3
# Gerbera - https://gerbera.io/
# Copyright (C) 2026 Gerbera Contributors
#
# Gerbera is free software; you can redistribute it and/or modify it under
# the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.
#
# Gerbera is distributed in the hope that it will be useful, but WITHOUT ANY
# WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
# FOR A PARTICULAR PURPOSE. See the GNU General Public License for details.
#
# You should have received a copy of the GNU General Public License along
# with Gerbera; if not, see <http://www.gnu.org/licenses/>.
"""Keep dictionary changes attached to the same keys across a config upgrade."""

import argparse
from contextlib import closing, contextmanager
import json
from pathlib import Path
import re
import sqlite3
import subprocess
import tempfile
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET

from test_shutdown import free_port, local_ip, wait_for_port, write_config

MAPPINGS = "/import/mappings/mimetype-contenttype/treat"
FIELD = re.compile(re.escape(MAPPINGS) + r"\[(\d+)\]/attribute::(mimetype|as)")
HTTP = urllib.request.build_opener(urllib.request.ProxyHandler({}))


def api(url, req_type, **params):
    query = urllib.parse.urlencode({"req_type": req_type, **params})
    with HTTP.open(url + "?" + query, timeout=5) as response:
        data = json.load(response)
    assert data.get("success"), data.get("error")
    return data


@contextmanager
def server(binary, config):
    ip = local_ip()
    port = free_port(ip)
    with subprocess.Popen([binary, "-c", config, "-i", ip, "-p", str(port)]) as process:
        try:
            url = f"http://{ip}:{port}/interface"
            sid = wait_for_port(
                ip,
                port,
                process,
                ready=lambda: api(url, "auth", action="get_sid")["GerberaSID"],
            )
            assert sid, "Gerbera did not start"
            yield url, sid
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=15)
                except subprocess.TimeoutExpired:
                    process.kill()


def check_mappings(session, expected):
    url, sid = session
    items = api(url, "config_load", GerberaSID=sid)["values"]["item"]
    slots = {}
    for item in items:
        match = FIELD.fullmatch(item["item"])
        if match:
            slots.setdefault(match[1], {})[match[2]] = item
    entries = {}
    for fields in slots.values():
        key = fields["mimetype"]["value"]
        if key:
            assert key not in entries, f"duplicate key {key}"
            entries[key] = fields
    actual = {key: fields["as"]["value"] for key, fields in entries.items()}
    assert actual == expected, (actual, expected)
    return entries


def save(session, *edits):
    url, sid = session
    params = {}
    for index, (field, status, value) in enumerate(edits):
        change = {
            "item": field["item"],
            "id": field["id"],
            "status": status,
            "value": value,
            "origValue": field["origValue"] or field["value"],
        }
        for name, content in change.items():
            params[f"data[{index}][{name}]"] = content
    api(url, "config_save", GerberaSID=sid, changedCount=len(edits), **params)


def write_mappings(config, entries):
    tree = ET.parse(config)
    node = tree.find(".//{*}mimetype-contenttype")
    tag = node.tag.replace("mimetype-contenttype", "treat")
    node.clear()
    node.set("extend", "no")
    for key, value in entries.items():
        ET.SubElement(node, tag, {"mimetype": key, "as": value})
    tree.write(config, encoding="utf-8", xml_declaration=True)


def run(binary, source_root, root):
    config = write_config(binary, source_root, root)
    original = {
        "audio/flac": "flac",
        "audio/ogg": "ogg",
        "image/jpeg": "jpg",
        "video/mp4": "mp4",
    }
    write_mappings(config, original)
    with server(binary, config) as session:
        entries = check_mappings(session, original)
        removed = entries["image/jpeg"]
        save(
            session,
            (entries["audio/flac"]["as"], "changed", "pcm"),
            (entries["audio/ogg"]["mimetype"], "changed", "audio/custom-ogg"),
            (removed["mimetype"], "removed", "image/jpeg"),
            (removed["as"], "removed", "jpg"),
        )

    # Old releases stored the two attributes independently. Both old slots
    # become occupied when the upgraded configuration adds earlier keys.
    legacy = {"audio/aiff": "aiff", "video/webm": "manual-webm"}
    unresolved = [
        (f"{MAPPINGS}[3]/attribute::as", MAPPINGS, "unresolved-value", "changed"),
        (
            f"{MAPPINGS}[6]/attribute::mimetype",
            MAPPINGS,
            "audio/unresolved-name",
            "changed",
        ),
    ]
    with closing(sqlite3.connect(root / "db.sqlite")) as db, db:
        for index, (key, value) in enumerate(legacy.items(), start=len(original)):
            db.executemany(
                "INSERT INTO grb_config_value (item, key, item_value, status) VALUES (?, ?, ?, 'manual')",
                [
                    (f"{MAPPINGS}[{index}]/attribute::{attr}", MAPPINGS, text)
                    for attr, text in (("as", value), ("mimetype", key))
                ],
            )
        db.executemany(
            "INSERT INTO grb_config_value (item, key, item_value, status) VALUES (?, ?, ?, ?)",
            unresolved,
        )

    upgraded = {
        **original,
        "application/ogg": "ogg",
        "audio/mp4": "mp4",
        "video/webm": "mkv",
    }
    write_mappings(config, upgraded)
    expected = {**upgraded, **legacy, "audio/flac": "pcm", "audio/custom-ogg": "ogg"}
    del expected["audio/ogg"], expected["image/jpeg"]
    with server(binary, config) as session:
        entries = check_mappings(session, expected)
        save(session, (entries["audio/flac"]["as"], "changed", "mp3"))
        entries = check_mappings(session, {**expected, "audio/flac": "mp3"})
        save(
            session,
            (entries["audio/flac"]["as"], "reset", "flac"),
            (entries["audio/custom-ogg"]["mimetype"], "reset", "audio/ogg"),
            (removed["mimetype"], "reset", "image/jpeg"),
            (removed["as"], "reset", "jpg"),
        )
        check_mappings(session, {**upgraded, **legacy})
    with server(binary, config) as session:
        check_mappings(session, {**upgraded, **legacy})
    with closing(sqlite3.connect(root / "db.sqlite")) as db:
        for item, key, value, status in unresolved:
            stored = db.execute(
                "SELECT key, item_value, status FROM grb_config_value WHERE item = ?",
                (item,),
            )
            assert stored.fetchone() == (key, value, status), item


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--source-root", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        run(args.binary, args.source_root, Path(tmp))
