#!/usr/bin/env python3
# Gerbera - https://gerbera.io/
# Copyright (C) 2026 Gerbera Contributors
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise real file changes and ContentDirectory results on an isolated Gerbera."""

import argparse
import contextlib
import hashlib
import io
import json
import os
from pathlib import Path
import signal
import socket
import struct
import subprocess
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
import wave
import xml.etree.ElementTree as ET

DC = "{http://purl.org/dc/elements/1.1/}"
UP = "{urn:schemas-upnp-org:metadata-1-0/upnp/}"
PLAYLIST_CLASS = "object.container.playlistContainer"
SERVICE = "urn:schemas-upnp-org:service:ContentDirectory:1"
REORDER = "X_gerbera.io_ReorderPlaylist"
HTTP = urllib.request.build_opener(urllib.request.ProxyHandler({}))


def wav_bytes(title, frames=800):
    data = io.BytesIO()
    with wave.open(data, "wb") as stream:
        stream.setnchannels(1)
        stream.setsampwidth(2)
        stream.setframerate(8000)
        stream.writeframes(b"\0\0" * frames)
    result = data.getvalue()
    text = title.encode() + b"\0"
    chunk = b"INAM" + struct.pack("<I", len(text)) + text + b"\0" * (len(text) % 2)
    info = b"INFO" + chunk
    result += b"LIST" + struct.pack("<I", len(info)) + info
    return result[:4] + struct.pack("<I", len(result) - 8) + result[8:]


def wait_for(check, timeout=20):
    end = time.monotonic() + timeout
    last = None
    while time.monotonic() < end:
        try:
            value = check()
            if value:
                return value
        except (OSError, ValueError, AssertionError, ET.ParseError) as error:
            last = error
        time.sleep(0.15)
    raise AssertionError(f"Timed out: {last}")


@contextlib.contextmanager
def soap_fault(code):
    try:
        yield
    except urllib.error.HTTPError as error:
        assert ET.fromstring(error.read()).findtext(".//{*}errorCode") == code
    else:
        raise AssertionError(f"Expected ContentDirectory error {code}")


class Fixture:
    def __init__(
        self, args, root, import_mode, scan_mode="inotify", legacy_wrapper=False
    ):
        self.root = root
        self.src = root / "src"
        self.audio = self.src / "audio"
        self.playlists = self.src / "pl"
        self.audio.mkdir(parents=True)
        self.playlists.mkdir()
        self.files = {"A": self.audio / "a.wav", "B": self.audio / "b.wav"}
        self.titles = {"A": "Track A", "B": "Track B"}
        self.frames = {"A": 800, "B": 800}
        for key, path in self.files.items():
            path.write_bytes(wav_bytes(self.titles[key]))
        self.order = ["A", "B", "A"]
        self.names = {"one": "m3u", "two": "m3u8", "three": "pls", "four": "asx"}
        self.empty = set()
        self.write_playlists()
        self.binary = args.binary
        self.debug = args.debug
        self.ip = args.ip or socket.gethostbyname(socket.gethostname())
        for port in range(49170, 49270):
            with socket.socket() as probe:
                try:
                    probe.bind((self.ip, port))
                except OSError:
                    continue
                self.host = f"http://{self.ip}:{port}"
                self.port = port
                break
        else:
            raise RuntimeError("No fixture port available")
        xml = subprocess.check_output([str(self.binary), "--create-config"]).decode()
        config = ET.fromstring(xml[xml.index("<?xml") :])
        ns = config.tag.split("}")[0][1:]
        ET.register_namespace("", ns)

        def set_value(path, value):
            node = config
            for part in path.split("/"):
                tag = "{" + ns + "}" + part
                child = node.find(tag)
                if child is None:
                    child = ET.SubElement(node, tag)
                node = child
            node.text = str(value)
            return node

        set_value("server/home", root)
        set_value("server/webroot", args.source_root / "web")
        set_value("server/storage/sqlite3/database-file", root / "db.sqlite")
        set_value(
            "server/storage/sqlite3/init-sql-file",
            args.source_root / "src/database/sqlite3/sqlite3.sql",
        )
        set_value(
            "server/storage/sqlite3/upgrade-file",
            args.source_root / "src/database/sqlite3/sqlite3-upgrade.xml",
        )
        set_value(
            "server/storage/sqlite3/drop-file",
            args.source_root / "src/database/sqlite3/sqlite3-drop.sql",
        )
        set_value("server/storage/sqlite3/backup", "").set("enabled", "no")
        set_value("server/ui", "").set("enabled", "yes")
        set_value("server/ui/accounts", "").set("enabled", "no")
        set_value("import/filesystem-charset", "UTF-8")
        set_value("import/playlist-charset", "UTF-8")
        set_value(
            "import/scripting/script-folder/common", args.source_root / "scripts/js"
        )
        if legacy_wrapper:
            custom = root / "js"
            custom.mkdir()
            (custom / "legacy.js").write_text(
                "function legacyPlaylist(obj, cont, root, id, type) { importPlaylist(obj, cont, root, id, type); }",
                encoding="utf-8",
            )
            set_value("import/scripting/script-folder/custom", custom)
            set_value("import/scripting/import-function/playlist", "legacyPlaylist")
        autoscan = set_value("import/autoscan", "")
        autoscan.set("use-inotify", "yes" if scan_mode == "inotify" else "no")
        autoscan.set("inotify-attrib", "no")
        ET.SubElement(
            autoscan,
            "{" + ns + "}directory",
            {
                "location": str(self.src),
                "mode": scan_mode,
                "interval": "3600",
                "recursive": "yes",
                "import-mode": import_mode,
                "hidden-files": "no",
            },
        )
        extension = set_value("import/mappings/extension-mimetype", "")
        extension.set("ignore-unknown", "no")
        ET.SubElement(
            extension, "{" + ns + "}map", {"from": "asx", "to": "video/x-ms-asx"}
        )
        self.config = root / "config.xml"
        ET.ElementTree(config).write(
            self.config, encoding="utf-8", xml_declaration=True
        )
        self.process = None
        self.playlist_root = None
        self.checks = []

    def write_playlists(self):
        for name, ext in self.names.items():
            paths = (
                ["../audio/" + self.files[key].name for key in self.order]
                if name not in self.empty
                else []
            )
            if ext in ("m3u", "m3u8"):
                data = "\n".join(paths) + "\n"
            elif ext == "pls":
                data = "[playlist]\n" + "".join(
                    f"File{i}={p}\n" for i, p in enumerate(paths, 1)
                )
                data += f"NumberOfEntries={len(paths)}\nVersion=2\n"
            else:
                tree = ET.Element("asx", version="3.0")
                for path in paths:
                    ET.SubElement(ET.SubElement(tree, "entry"), "ref", href=path)
                data = ET.tostring(tree, encoding="unicode")
            (self.playlists / (name + "." + ext)).write_text(data, encoding="utf-8")

    def api(self, **params):
        url = self.host + "/interface?" + urllib.parse.urlencode(params)
        with HTTP.open(url, timeout=5) as response:
            result = json.load(response)
        assert result.get("success"), result
        return result

    def action(self, action, params):
        envelope = ET.Element("{http://schemas.xmlsoap.org/soap/envelope/}Envelope")
        body = ET.SubElement(
            envelope, "{http://schemas.xmlsoap.org/soap/envelope/}Body"
        )
        call = ET.SubElement(body, "{" + SERVICE + "}" + action)
        for key, value in params.items():
            ET.SubElement(call, key).text = str(value)
        request = urllib.request.Request(
            self.host + "/upnp/control/cds",
            data=ET.tostring(envelope),
            headers={
                "Content-Type": "text/xml; charset=utf-8",
                "SOAPAction": '"' + SERVICE + "#" + action + '"',
            },
        )
        with HTTP.open(request, timeout=5) as response:
            return ET.fromstring(response.read())

    def soap(self, action, params):
        result = self.action(action, params).findtext(".//Result")
        return list(ET.fromstring(result))

    def search(self, container, criteria):
        return self.soap(
            "Search",
            dict(
                ContainerID=container,
                SearchCriteria=criteria,
                Filter="*",
                StartingIndex=0,
                RequestedCount=1000,
                SortCriteria="",
            ),
        )

    def browse(self, oid):
        return self.soap(
            "Browse",
            dict(
                ObjectID=oid,
                BrowseFlag="BrowseDirectChildren",
                Filter="*",
                StartingIndex=0,
                RequestedCount=1000,
                SortCriteria="",
            ),
        )

    def sources(self):
        items = self.search(2, 'upnp:class derivedfrom "object.item.audioItem"')
        return {x.findtext(DC + "title"): x.get("id") for x in items}

    def metadata(self, oid):
        return self.soap(
            "Browse",
            dict(
                ObjectID=oid,
                BrowseFlag="BrowseMetadata",
                Filter="*",
                StartingIndex=0,
                RequestedCount=1,
                SortCriteria="",
            ),
        )[0]

    def create_playlist(self, parent, title):
        didl = "{urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/}"
        root = ET.Element(didl + "DIDL-Lite")
        node = ET.SubElement(
            root, didl + "container", id="", parentID=parent, restricted="0"
        )
        ET.SubElement(node, DC + "title").text = title
        ET.SubElement(node, UP + "class").text = PLAYLIST_CLASS
        result = self.action(
            "CreateObject",
            {"ContainerID": parent, "Elements": ET.tostring(root, encoding="unicode")},
        )
        pid = result.findtext(".//ObjectID")
        created = ET.fromstring(result.findtext(".//Result"))[0]
        assert (
            created.get("id"),
            created.get("parentID"),
            created.findtext(UP + "class"),
        ) == (pid, parent, PLAYLIST_CLASS)
        assert self.browse(pid) == []
        return pid

    def append_track(self, playlist, track):
        result = self.action(
            "CreateReference", {"ContainerID": playlist, "ObjectID": track}
        )
        entry = self.metadata(result.findtext(".//NewID"))
        assert entry.get("id") != track
        original = self.metadata(track).get("refID", track)
        assert (entry.get("parentID"), entry.get("refID")) == (playlist, original)

    @contextlib.contextmanager
    def writing_in(self, *paths):
        # Keep the same indexed library across restarts to exercise policy changes.
        config = ET.parse(self.config)
        ns = config.getroot().tag.split("}")[0] + "}"
        parent = config.find(ns + "import")
        section = parent.find(ns + "writable-playlist-directories")
        if section is None:
            section = ET.SubElement(parent, ns + "writable-playlist-directories")
        section.clear()
        for path in paths:
            ET.SubElement(section, ns + "add-path", name=str(path))
        config.write(self.config, encoding="utf-8", xml_declaration=True)
        try:
            self.start()
            with HTTP.open(self.host + "/upnp/cds.xml", timeout=5) as response:
                names = {
                    n.text for n in ET.parse(response).findall(".//{*}action/{*}name")
                }
            actions = {"CreateObject", "CreateReference", "DestroyObject", REORDER}
            assert names & actions == (actions if paths else set()), names
            yield
        finally:
            self.stop()

    def check_write_scope(self, folders, allowed):
        for folder, object_id in folders.items():
            node = self.metadata(object_id)
            assert (node.get("restricted") in ("0", "false")) == (
                folder in allowed
            ), folder
            advertised = [n.text for n in node.findall(UP + "createClass")]
            assert (PLAYLIST_CLASS in advertised) == (folder in allowed), folder

    def named_playlists(self, parent, title):
        return [
            node.get("id")
            for node in self.browse(parent)
            if node.findtext(DC + "title") == title
            and node.findtext(UP + "class") == PLAYLIST_CLASS
        ]

    def run_writes(self):
        title = "Grüße & Mix"
        playlist = self.playlists / (title + ".m3u8")
        # Two occurrences of the same track carry different per-entry labels.
        original = self.playlists / "two.m3u8"
        header = b"#EXTM3U\r\n"
        entries = [
            f"#EXTINF:-1,Occurrence {i}\r\n../audio/{key.lower()}.wav\r\n".encode()
            for i, key in enumerate(self.order, 1)
        ]
        original.write_bytes(header + b"".join(entries))
        nested = self.playlists / "nested"
        nested.mkdir()
        (nested / "nested.wav").write_bytes(wav_bytes("Nested track"))
        with self.writing_in():
            wait_for(lambda: len(self.sources()) == 3)
            tracks = self.sources()
            audio = self.metadata(tracks["Track A"]).get("parentID")
            subdir = self.metadata(tracks["Nested track"]).get("parentID")
            lists = self.metadata(subdir).get("parentID")
            scan_root = self.metadata(audio).get("parentID")
            ancestor = self.metadata(scan_root).get("parentID")
            folders = {
                self.audio: audio,
                self.playlists: lists,
                nested: subdir,
                self.root: ancestor,
            }
            self.check_write_scope(folders, [])
            with soap_fault("401"):
                self.create_playlist(lists, title)
            assert not playlist.exists()

        with self.writing_in(self.playlists):
            self.check_write_scope(folders, [self.playlists])
            with soap_fault("713"):
                self.create_playlist(subdir, title)
            assert not (nested / playlist.name).exists()
            playlist_id = self.create_playlist(lists, title)
            assert playlist.read_bytes() == b"#EXTM3U\n"
            for key in self.order:
                self.append_track(playlist_id, tracks[self.titles[key]])

        with self.writing_in(self.playlists, self.audio):
            self.check_write_scope(folders, [self.playlists, self.audio])
            other = self.create_playlist(audio, title)
            playing = self.browse(playlist_id)[1]
            assert playing.get("refID") == tracks["Track B"]
            self.append_track(other, playing.get("id"))
            assert (self.audio / playlist.name).read_text(
                encoding="utf-8"
            ).splitlines() == ["#EXTM3U", "b.wav"]

        with self.writing_in("*"):
            self.check_write_scope(folders, [self.playlists, self.audio, nested])
            with soap_fault("713"):
                self.create_playlist(ancestor, title)
            assert not (self.root / playlist.name).exists()
            self.create_playlist(subdir, title)
            self.rescan()
            self.check_playlist_edits(
                lists, original, header, entries, tracks["Track A"]
            )
            assert self.named_playlists(lists, title) == [playlist_id]
            assert [e.findtext(DC + "title") for e in self.browse(playlist_id)] == [
                self.titles[key] for key in self.order
            ]
            assert playlist.read_text(encoding="utf-8").splitlines() == [
                "#EXTM3U",
                "../audio/a.wav",
                "../audio/b.wav",
                "../audio/a.wav",
            ]

        with self.writing_in():
            with soap_fault("401"):
                self.append_track(playlist_id, tracks["Track B"])
            assert (
                playlist.read_text(encoding="utf-8").splitlines()[-1]
                == "../audio/a.wav"
            )

    def check_playlist_edits(self, parent, path, header, entries, audio_id):
        [playlist] = wait_for(lambda: self.named_playlists(parent, path.stem))
        children = self.browse(playlist)
        order = [n.get("id") for n in children]
        assert len(order) == len(set(order)) == len(entries)
        assert children[0].get("refID") == children[2].get("refID") == audio_id
        new_order = [order[2], order[0], order[1]]

        def reorder(expected, proposed):
            self.action(
                REORDER,
                dict(
                    ContainerID=playlist,
                    ExpectedOrder=",".join(expected),
                    NewOrder=",".join(proposed),
                ),
            )

        for invalid in [
            order[:-1],
            [order[0], order[1], order[0]],
            [*order[:-1], audio_id],
        ]:
            with soap_fault("402"):
                reorder(order, invalid)
        assert path.read_bytes() == header + b"".join(entries)
        reorder(order, new_order)
        expected_bytes = header + entries[2] + entries[0] + entries[1]
        assert path.read_bytes() == expected_bytes
        with soap_fault("800"):
            reorder(order, list(reversed(order)))
        assert path.read_bytes() == expected_bytes
        reordered = self.browse(playlist)
        assert [n.get("id") for n in reordered] == new_order
        assert [n.get("refID") for n in reordered] == [
            children[i].get("refID") for i in (2, 0, 1)
        ]

        originals = {p: p.read_bytes() for p in self.files.values()}
        with soap_fault("711"):
            self.action("DestroyObject", {"ObjectID": audio_id})
        self.action("DestroyObject", {"ObjectID": playlist})
        assert not path.exists()
        assert not self.named_playlists(parent, path.stem)
        assert all(p.read_bytes() == data for p, data in originals.items())

    def assert_views(self):
        if self.playlist_root is None:
            found = self.search(
                0, 'upnp:class derivedfrom "object.container.playlistContainer"'
            )
            if not found:
                return False
            parent = self.metadata(found[0].get("parentID"))
            self.playlist_root = parent.get("parentID")
        pending = [self.playlist_root]
        views = []
        while pending:
            for node in self.browse(pending.pop()):
                if node.findtext(UP + "class") == PLAYLIST_CLASS:
                    views.append(node)
                elif node.tag.endswith("}container"):
                    pending.append(node.get("id"))
        actual_names = [x.findtext(DC + "title") for x in views]
        assert set(actual_names) <= set(self.names), actual_names
        for name in self.names:
            assert actual_names.count(name) == 2 or (
                name in self.empty and actual_names.count(name) == 0
            ), actual_names
        for view in views:
            items = self.browse(view.get("id"))
            order = self.order if view.findtext(DC + "title") not in self.empty else []
            assert [x.findtext(DC + "title") for x in items] == [
                self.titles[k] for k in order
            ], [(x.get("id"), x.findtext(DC + "title")) for x in items]
            for item, key in zip(items, order):
                element = next(x for x in item if x.tag.endswith("}res"))
                assert int(element.get("size")) == self.files[key].stat().st_size
                duration = element.get("duration").split(":")
                seconds = (
                    int(duration[0]) * 3600 + int(duration[1]) * 60 + float(duration[2])
                )
                assert abs(seconds - self.frames[key] / 8000) < 0.002, element.attrib
                resource = element.text
                with HTTP.open(resource, timeout=5) as response:
                    payload = response.read()
                assert (
                    hashlib.sha256(payload).digest()
                    == hashlib.sha256(self.files[key].read_bytes()).digest()
                )
        return True

    def record(self, name, check=None):
        wait_for(check or self.assert_views)
        self.checks.append(name)
        print(name, "PASS", flush=True)

    def start(self):
        self.log = (self.root / ("server-" + str(len(self.checks)) + ".log")).open("wb")
        command = [
            str(self.binary),
            "-c",
            str(self.config),
            "-i",
            self.ip,
            "-p",
            str(self.port),
        ]
        if self.debug:
            command += ["--debug", "--debug-mode", "autoscan,content,layout"]
        self.process = subprocess.Popen(
            command, stdout=self.log, stderr=subprocess.STDOUT
        )
        wait_for(lambda: self.browse(0))

    def stop(self):
        if self.process is not None:
            self.process.send_signal(signal.SIGTERM)
            try:
                self.process.wait(timeout=15)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
            self.log.close()
            self.process = None

    def rescan(self):
        sid = self.api(req_type="auth", action="get_sid")["GerberaSID"]
        scan = next(
            x
            for x in self.api(req_type="autoscan", action="list", GerberaSID=sid)[
                "autoscans"
            ]
            if x["location"] == str(self.src)
        )
        self.api(
            req_type="autoscan",
            action="as_run",
            object_id=scan["objectID"],
            from_fs="false",
            GerberaSID=sid,
        )
        time.sleep(0.5)

    def run_compat(self):
        try:
            self.start()
            self.record("legacy wrapper without returned IDs initially imports")
            ids = self.sources()
            with self.files["B"].open("r+b") as stream:
                stream.read()
            time.sleep(0.5)
            self.record(
                "legacy wrapper without returned IDs does not prune existing positions"
            )
            assert self.sources() == ids
            return self.checks
        finally:
            self.stop()

    def run_timed(self):
        try:
            self.start()
            self.record("initial timed import")
            ids = self.sources()
            time.sleep(1.1)
            self.titles["B"] = "Scanned B"
            self.files["B"].write_bytes(wav_bytes(self.titles["B"], self.frames["B"]))
            self.rescan()
            self.record(
                "rescan updates music metadata and dependent playlists without inotify"
            )
            assert self.sources()[self.titles["B"]] == ids["Track B"]
            assert self.sources()["Track A"] == ids["Track A"]
            self.order = ["B", "A", "B", "A"]
            self.write_playlists()
            self.rescan()
            self.record(
                "rescan imports playlist reorder and repetitions without inotify"
            )
            self.rescan()
            self.record("repeated timed-directory rescan is idempotent")
            self.stop()
            self.start()
            self.record("restart retains timed-directory playlist contents")
            assert self.sources()[self.titles["B"]] == ids["Track B"]
            assert self.sources()["Track A"] == ids["Track A"]
            self.files["B"].unlink()
            self.order = ["A", "A"]
            self.rescan()
            self.record(
                "rescan removes deleted music and its playlist positions without inotify"
            )
            return self.checks
        finally:
            self.stop()

    def run(self):
        try:
            self.start()
            self.record(
                "initial import: four formats, repeated tracks, both views and full resources"
            )
            ids = self.sources()
            before = self.files["B"].read_bytes(), self.files["B"].stat().st_mtime_ns
            with self.files["B"].open("rb") as stream:
                stream.read()
            time.sleep(0.5)
            self.record("read-only close")
            with self.files["B"].open("r+b") as stream:
                stream.read()
            time.sleep(0.5)
            self.record("writable close without writes")
            assert self.sources() == ids
            assert before == (
                self.files["B"].read_bytes(),
                self.files["B"].stat().st_mtime_ns,
            )
            self.titles["B"] = "Changed B"
            self.files["B"].write_bytes(wav_bytes(self.titles["B"], self.frames["B"]))
            self.record("in-place music title change")
            assert self.sources()[self.titles["B"]] == ids["Track B"]
            self.order = ["B", "A", "B", "A", "A"]
            self.write_playlists()
            self.record("playlist reorder, addition and multiple repetitions")
            self.order = ["A", "B"]
            self.write_playlists()
            self.record("playlist entry removal")
            old_mtime = self.files["B"].stat().st_mtime_ns
            self.titles["B"] = "Atomic B"
            replacement = self.root / ".replacement"
            self.frames["B"] = 1600
            replacement.write_bytes(wav_bytes(self.titles["B"], self.frames["B"]))
            os.utime(replacement, ns=(old_mtime, old_mtime))
            replacement.replace(self.files["B"])
            self.record("atomic music replacement with preserved mtime")
            assert self.sources()[self.titles["B"]] == ids["Track B"]
            for i in range(2):
                self.rescan()
                self.record(f"normal rescan {i + 1}")
                assert self.sources()[self.titles["B"]] == ids["Track B"]
            self.stop()
            self.titles["B"] = "Offline B"
            time.sleep(1.1)
            self.files["B"].write_bytes(wav_bytes(self.titles["B"], self.frames["B"]))
            self.start()
            self.record("restart after offline music change")
            assert self.sources()[self.titles["B"]] == ids["Track B"]
            self.files["C"] = self.audio / "c.wav"
            self.titles["C"] = "Track C"
            self.frames["C"] = 800
            self.files["C"].write_bytes(wav_bytes(self.titles["C"]))
            self.order = ["C", "B", "A", "C"]
            self.write_playlists()
            self.record("new music file and playlist references to it")
            self.names["five"] = "m3u8"
            self.write_playlists()
            self.record("new playlist file")
            self.names["renamed"] = self.names.pop("one")
            (self.playlists / "one.m3u").rename(self.playlists / "renamed.m3u")
            self.record("playlist file rename removes old view")
            self.empty.add("renamed")
            self.write_playlists()
            self.record("empty playlist clears former contents")
            self.empty.clear()
            self.write_playlists()
            self.record("refill empty playlist")
            self.names.pop("three")
            (self.playlists / "three.pls").unlink()
            self.record("playlist file deletion")
            self.files["B"].unlink()
            self.order = [key for key in self.order if key != "B"]
            self.record("real music deletion removes unavailable entries")
            self.rescan()
            self.record("rescan does not resurrect deleted files")
            return self.checks
        except BaseException:
            self.log.flush()
            print(Path(self.log.name).read_text(errors="replace")[-5000:], flush=True)
            raise
        finally:
            self.stop()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--source-root", type=Path, required=True)
    parser.add_argument("--ip")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--work-directory", type=Path)
    parser.add_argument("--debug", action="store_true")
    parser.add_argument("--writable", action="store_true")
    args = parser.parse_args()
    results = {}
    workspace = (
        contextlib.nullcontext(str(args.work_directory))
        if args.work_directory
        else tempfile.TemporaryDirectory(prefix="grb-pl-")
    )
    with workspace as work:
        Path(work).mkdir(parents=True, exist_ok=True)
        if args.writable:
            Fixture(args, Path(work), "grb").run_writes()
            return
        for mode in ("mt", "grb"):
            root = Path(work) / mode
            root.mkdir()
            results[mode + "-inotify"] = Fixture(args, root, mode).run()
            timed = Path(work) / (mode + "-timed")
            timed.mkdir()
            results[mode + "-timed"] = Fixture(args, timed, mode, "timed").run_timed()
            legacy = Path(work) / (mode + "-legacy")
            legacy.mkdir()
            results[mode + "-legacy"] = Fixture(
                args, legacy, mode, legacy_wrapper=True
            ).run_compat()
    if args.output:
        args.output.write_text(json.dumps(results, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
