/*GRB*

    Gerbera - https://gerbera.io/

    test_resource_digest.cc - this file is part of Gerbera.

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

    $Id$
*/

/// @file test/core/test_resource_digest.cc

#include "../mock/config_mock.h"
#include "../mock/database_mock.h"
#include "cds/cds_container.h"
#include "cds/cds_item.h"
#include "cds/cds_resource.h"
#include "config/config_definition.h"
#include "content/content_manager.h"
#include "context.h"
#include "metadata/metadata_service.h"
#include "request_handler/file_request_handler.h"
#include "upnp/headers.h"
#include "upnp/upnp_common.h"
#include "upnp/xml_builder.h"
#include "util/mime.h"
#include "util/string_converter.h"

#include <gtest/gtest.h>
#include <map>
#include <memory>
#include <string>

namespace {
class DigestConfig final : public ConfigMock {
public:
    std::string getOption(ConfigVal) const override { return {}; }

#ifdef HAVE_TAGLIB
    bool getBoolOption(ConfigVal option) const override
    {
        return option == ConfigVal::IMPORT_LIBOPTS_ID3_ENABLED || ConfigMock::getBoolOption(option);
    }
#endif
};

class DigestDatabase final : public DatabaseMock {
public:
    using DatabaseMock::DatabaseMock;
    std::map<int, std::shared_ptr<CdsObject>> objects;

    std::shared_ptr<CdsObject> loadObject(int id, const std::string&) override { return objects.at(id); }
};
}

TEST(ResourceDigestTest, NegotiatesEachRequestedRepresentationIndependently)
{
    auto config = std::make_shared<DigestConfig>();
    auto database = std::make_shared<DigestDatabase>(config);
    auto definition = std::make_shared<ConfigDefinition>();
    definition->init(definition);
    auto context = std::make_shared<Context>(definition, config, nullptr, std::make_shared<Mime>(config), database, nullptr, std::make_shared<ConverterManager>(config));
    std::shared_ptr<Content> content = std::make_shared<ContentManager>(context, nullptr, nullptr);
    FileRequestHandler handler(content, std::make_shared<UpnpXMLBuilder>(context, ""), nullptr, std::make_shared<MetadataService>(context, content));

    auto track = std::make_shared<CdsItem>(CdsEntryType::File);
    track->setID(7);
    track->setLocation(fs::absolute("fixtures/bpm-accuracy.m4a"), CdsEntryType::File);
    track->setClass(UPNP_CLASS_MUSIC_TRACK);
    track->setMimeType("audio/mp4");
    track->addResource(std::make_shared<CdsResource>(ContentHandler::DEFAULT, ResourcePurpose::Content));
    database->objects.emplace(track->getID(), track);

    const auto expectDigest = [&](const std::string& url, const std::string& want, const std::string& expected, off_t length) {
        SCOPED_TRACE(url + " Want-Repr-Digest: " + want);
        Headers request;
        request.addHeader("want-repr-digest", want);
#ifdef USING_NPUPNP
        auto info = std::make_unique<UpnpFileInfo>();
        info->request_headers = request.getHeaders();
#else
        std::unique_ptr<UpnpFileInfo, decltype(&UpnpFileInfo_delete)> info(UpnpFileInfo_new(), UpnpFileInfo_delete);
        ASSERT_NE(info, nullptr);
        request.writeHeaders(info.get());
#endif
        ASSERT_NO_THROW(handler.getInfo(url.c_str(), info.get()));
#ifdef USING_NPUPNP
        EXPECT_EQ(info->file_length, length);
        const std::map<std::string, std::string> response(info->response_headers.begin(), info->response_headers.end());
#else
        EXPECT_EQ(UpnpFileInfo_get_FileLength(info.get()), length);
        const auto response = Headers(info.get()).getHeaders();
#endif
        if (expected.empty()) {
            EXPECT_EQ(response.count(HTTP_HEADER_REPR_DIGEST), 0u);
            EXPECT_EQ(response.count(HTTP_HEADER_ETAG), 0u);
        } else {
            ASSERT_EQ(response.count(HTTP_HEADER_REPR_DIGEST), 1u);
            EXPECT_EQ(response.at(HTTP_HEADER_REPR_DIGEST), "sha-256=:" + expected + ":");
            ASSERT_EQ(response.count(HTTP_HEADER_ETAG), 1u);
            EXPECT_EQ(response.at(HTTP_HEADER_ETAG), "\"" + expected + "\"");
        }
    };

    const std::string audio = "/media/object_id/7/res_id/0";
    const std::string want = "sha-256=10";
#ifdef HAVE_RESOURCE_DIGEST
    // Independent SHA-256 vectors for the M4A, external JPEG and embedded covr payload.
    const std::string audioDigest = "tF4IuhAAHE6Dl2EhOfhXBwIF2Q5vH4wnBwVAmcaJQM0=";
    expectDigest(audio, want, audioDigest, 2772);
    expectDigest(audio, "sha-512=10, sha-256=1", audioDigest, 2772);

    auto cover = std::make_shared<CdsResource>(ContentHandler::FANART, ResourcePurpose::Thumbnail);
    cover->addAttribute(ResourceAttribute::RESOURCE_FILE, fs::absolute("fixtures/cover.jpg").string());
    cover->addAttribute(ResourceAttribute::PROTOCOLINFO, "http-get:*:image/jpeg:*");
    cover->addAttribute(ResourceAttribute::SIZE, 23388);
    track->addResource(cover);
    const std::string coverDigest = "9u5x0LrrLUJ78lH9Yx77hvkhQLw/sqF8DalfDevP87U=";
    expectDigest("/media/object_id/7/res_id/1", want, coverDigest, 23388);

    auto album = std::make_shared<CdsContainer>("Album", UPNP_CLASS_MUSIC_ALBUM);
    album->setID(8);
    auto reference = std::make_shared<CdsResource>(ContentHandler::FANART, ResourcePurpose::Thumbnail);
    reference->addAttribute(ResourceAttribute::FANART_OBJ_ID, track->getID());
    reference->addAttribute(ResourceAttribute::FANART_RES_ID, cover->getResId());
    album->addResource(reference);
    database->objects.emplace(album->getID(), album);
    expectDigest("/media/object_id/8/res_id/0", want, coverDigest, 23388);
#ifdef HAVE_TAGLIB
    auto embedded = std::make_shared<CdsResource>(ContentHandler::ID3, ResourcePurpose::Thumbnail);
    embedded->addAttribute(ResourceAttribute::PROTOCOLINFO, "http-get:*:image/jpeg:*");
    track->addResource(embedded);
    const std::string embeddedDigest = "whZnKWzya6Jm3hg8u6z3x7j84vlqBfmlI4oeQfKopVo=";
    expectDigest("/media/object_id/7/res_id/2", want, embeddedDigest, 222);
    reference->addAttribute(ResourceAttribute::FANART_RES_ID, embedded->getResId());
    expectDigest("/media/object_id/8/res_id/0", want, embeddedDigest, 222);
#endif
#else
    expectDigest(audio, want, "", 2772);
#endif
    for (const auto& preference : { "", "sha-256=0", "sha-512=10", "sha-256=11", "sha-256=1x" })
        expectDigest(audio, preference, "", 2772);
}
