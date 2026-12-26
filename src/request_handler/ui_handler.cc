/*GRB*

    Gerbera - https://gerbera.io/

    ui_handler.cc - this file is part of Gerbera.

    Copyright (C) 2024-2026 Gerbera Contributors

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

/// @file request_handler/ui_handler.cc
#define GRB_LOG_FAC GrbLogFacility::requests

#include "ui_handler.h" // API

#include "config/config.h"
#include "config/config_val.h"
#include "context.h"
#include "gerbera.h"
#include "iohandler/file_io_handler.h"
#include "upnp/headers.h"
#include "upnp/quirks.h"
#include "util/grb_time.h"
#include "util/logger.h"
#include "util/mime.h"
#include "util/tools.h"
#include "util/url_utils.h"

UIHandler::UIHandler(
    const std::shared_ptr<Content>& content,
    const std::shared_ptr<UpnpXMLBuilder>& xmlBuilder,
    const std::shared_ptr<Quirks>& quirks,
    std::shared_ptr<Gerbera> server)
    : RequestHandler(content, xmlBuilder, quirks)
    , webRoot(config->getOption(ConfigVal::SERVER_WEBROOT))
    , uiEnabled(config->getBoolOption(ConfigVal::SERVER_UI_ENABLED))
    , csp(config->getOption(ConfigVal::SERVER_UI_CONTENT_SECURITY_POLICY))
    , defaultMimetype(config->getOption(ConfigVal::SERVER_UI_EXTENSION_MIMETYPE_DEFAULT))
    , extensionMimetypeMapping(config->getDictionaryOption(ConfigVal::SERVER_UI_EXTENSION_MIMETYPE_MAPPING))
    , server(std::move(server))
{
    replaceAllString(csp, "%HOSTS%", fmt::format("{}", fmt::join(this->server->getCorsHosts(), " ")));
}

std::string UIHandler::decode(const std::string_view& filename) const
{
    std::string path = filename.data();
    if (path == "/") {
        path = "/index.html";
    }

    return path;
}

std::string UIHandler::getMimeType(const fs::path& path) const
{
    auto extension = path.extension().string();
    if (!extension.empty() && extension.at(0) == '.')
        extension.erase(0, 1); // remove leading .
    std::string mimeType = getValueOrDefault(extensionMimetypeMapping, extension, "");
    if (!mimeType.empty()) {
        return mimeType;
    }
    auto [err, mimeTypeServer] = mime->getMimeType(path, defaultMimetype);
    if (!err && !mimeTypeServer.empty()) {
        return mimeTypeServer;
    }
    return defaultMimetype;
}

bool UIHandler::isValidDir(const fs::path& webFile) const
{
    static const auto docRoot = fs::weakly_canonical(webRoot / "doc");
    static const auto devRoot = fs::weakly_canonical(webRoot / "dev");
    static const auto devWeb = config->getOption(ConfigVal::SERVER_UI_DOCUMENTATION_SOURCE);
    static const auto docWeb = config->getOption(ConfigVal::SERVER_UI_DOCUMENTATION_USER);
    return isSubDir(webFile, webRoot) || isSubDir(webFile, docRoot) || isSubDir(webFile, devRoot) || (!devWeb.empty() && !startswith(devWeb, "http") && isSubDir(webFile, devWeb)) || (!docWeb.empty() && !startswith(docWeb, "http") && isSubDir(webFile, docWeb));
}

bool UIHandler::getInfo(const std::string& filename, UpnpFileInfo* info)
{
    auto headers = Headers();
    headers.addHeader("Content-Security-Policy", csp);
    headers.addHeader("SameSite", "Lax");
    headers.addHeader("Vary", "Origin");
    if (quirks)
        quirks->updateHeaders(headers);
    headers.writeHeaders(info);

    auto webFile = fs::weakly_canonical(fmt::format("{}{}", webRoot.string(), URLUtils::getFile(filename)));
    if (!uiEnabled && !isSubDir(webFile, webRoot / "icons")) {
        log_warning("UI is disabled!");
        UpnpFileInfo_set_FileLength(info, -1);
        UpnpFileInfo_set_ContentType(info, "text/html");
        UpnpFileInfo_set_IsReadable(info, -1);
        UpnpFileInfo_set_IsDirectory(info, -1);
        UpnpFileInfo_set_LastModified(info, currentTime().count());
        return quirks && quirks->getClient();
    }
    if (!isValidDir(webFile)) {
        log_error("Security Attack: File access blocked! {}", webFile.string());
        UpnpFileInfo_set_FileLength(info, -1);
        UpnpFileInfo_set_ContentType(info, "text/html");
        UpnpFileInfo_set_IsReadable(info, -1);
        UpnpFileInfo_set_IsDirectory(info, -1);
        UpnpFileInfo_set_LastModified(info, currentTime().count());
        return quirks && quirks->getClient();
    }

    log_debug("UI: file: {}", webFile.string());

    auto mime = getMimeType(webFile);
    log_debug("Got mime: {}", mime);

    // We should be able to do the generation here, but libupnp doesn't support the request cookies yet
    UpnpFileInfo_set_FileLength(info, -1);
    UpnpFileInfo_set_ContentType(info, mime.c_str());
    UpnpFileInfo_set_IsReadable(info, 1);
    UpnpFileInfo_set_IsDirectory(info, 0);
    UpnpFileInfo_set_LastModified(info, currentTime().count());

    return quirks && quirks->getClient();
}

std::unique_ptr<IOHandler> UIHandler::open(
    const std::string& filename,
    const std::shared_ptr<Quirks>& quirks,
    UpnpOpenFileMode_t mode)
{
    log_debug("UI: requested {}", filename);

    auto webFile = fs::weakly_canonical(fmt::format("{}{}", webRoot.string(), URLUtils::getFile(filename)));
    if (!uiEnabled && !isSubDir(webFile, webRoot / "icons")) {
        log_warning("UI is disabled!");
        return {};
    }
    if (!isValidDir(webFile)) {
        log_error("Security Attack: File access blocked! {}", webFile.string());
        return {};
    }
    log_debug("UI: file: {}", webFile.string());

    auto ioHandler = std::make_unique<FileIOHandler>(webFile);
    ioHandler->open(mode);
    return ioHandler;
}
