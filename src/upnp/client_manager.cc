/*GRB*

    Gerbera - https://gerbera.io/

    upnp/client_manager.cc - this file is part of Gerbera.

    Copyright (C) 2020-2026 Gerbera Contributors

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

/// @file upnp/client_manager.cc
/// client info initially taken from https://sourceforge.net/p/minidlna/git/ci/master/tree/clients.cc
#define GRB_LOG_FAC GrbLogFacility::clients

#include "client_manager.h" // API

#include "clients.h"
#include "config/config.h"
#include "config/config_val.h"
#include "config/result/client_config.h"
#include "database/database.h"
#include "gerbera.h"
#include "upnp/compat.h"
#include "util/grb_net.h"
#include "util/logger.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <pugixml.hpp>
#include <sys/socket.h>

ClientManager::ClientManager(
    std::shared_ptr<Config> config,
    std::shared_ptr<Database> database,
    std::shared_ptr<Gerbera> server)
    : database(std::move(database))
    , config(std::move(config))
    , server(std::move(server))
    , cacheThreshold(this->config->getLongOption(ConfigVal::CLIENTS_CACHE_THRESHOLD))
{
    refresh();
    if (this->database) {
        auto dbCache = this->database->getClients();
        for (auto&& entry : dbCache) {
            auto info = getInfoByAddr(entry.addr);
            if (!info) {
                info = getInfoByType(entry.userAgent, ClientMatchType::UserAgent);
            }
            if (!info) {
                assert(clientProfile.at(0).type == ClientType::Unknown);
                info = &(clientProfile.at(0));
            }
            entry.pInfo = info;
            cache.push_back(std::make_shared<ClientObservation>(std::move(entry)));
        }
    }
}

void ClientManager::refresh()
{
    // table of supported clients (reverse search, sequence of entries matters!)
    clientProfile = {
        // Used for not explicitly listed clients, must be first entry
        {
            "Unknown",
            DEFAULT_CLIENT_GROUP,
            ClientType::Unknown,
            ClientConfig::getFlags({ Quirk::None }),
            ClientMatchType::None,
            "",
        },

        // Gerbera, FRITZ!Box, Windows 10, etc...
        // User-Agent(actionReq): Linux/5.4.0-4-amd64, UPnP/1.0, Portable SDK for UPnP devices/1.8.6
        // User-Agent(actionReq): FRITZ!Box 5490 UPnP/1.0 AVM FRITZ!Box 5490 151.07.12
        // User-Agent(actionReq): Microsoft-Windows/10.0 UPnP/1.0 Microsoft-DLNA DLNADOC/1.50
        {
            "Standard UPnP",
            DEFAULT_CLIENT_GROUP,
            ClientType::StandardUPnP,
            ClientConfig::getFlags({ Quirk::None }),
            ClientMatchType::UserAgent,
            "UPnP/1.0",
        },

        // User-Agent(discovery): Linux/3.18.91-14843133-QB28034466 UPnP/1.0 BubbleUPnP/3.4.4
        // User-Agent(fileInfo ): BubbleUPnP UPnP/1.1
        // User-Agent(actionReq): Android/8.0.0 UPnP/1.0 BubbleUPnP/3.4.4
        {
            "BubbleUPnP",
            DEFAULT_CLIENT_GROUP,
            ClientType::BubbleUPnP,
            ClientConfig::getFlags({ Quirk::None }),
            ClientMatchType::UserAgent,
            "BubbleUPnP",
            false,
        },

        // User-Agent(actionReq): DLNADOC/1.50 SEC_HHP_[TV]UE40D7000/1.0
        // User-Agent(actionReq): DLNADOC/1.50 SEC_HHP_ Family TV/1.0
        // User-Agent(actionReq): DLNADOC/1.50 SEC_HHP_[TV] UE65JU7000/1.0 UPnP/1.0
        {
            "Samsung Series [CDEFJ] TVs",
            DEFAULT_CLIENT_GROUP,
            ClientType::SamsungSeriesCDE,
            ClientConfig::getFlags({ Quirk::Samsung, Quirk::SamsungFeatures, Quirk::SamsungHideDynamic, Quirk::DCM10, Quirk::CaptionProtocol, Quirk::SamsungBookmarkSeconds }),
            ClientMatchType::UserAgent,
            "SEC_HHP_",
        },

        // This is AllShare running on a PC. We don't want to respond with Samsung capabilities, or Windows (and AllShare) might get grumpy.
        // User-Agent(actionReq): DLNADOC/1.50 SEC_HHP_[PC]LPC001/1.0  MS-DeviceCaps/1024
        {
            "Samsung AllShare",
            DEFAULT_CLIENT_GROUP,
            ClientType::SamsungAllShare,
            ClientConfig::getFlags({ Quirk::None }),
            ClientMatchType::UserAgent,
            "SEC_HHP_[PC]",
            false,
        },

        // User-Agent(actionReq): DLNADOC/1.50 SEC_HHP_[TV] Samsung Q7 Series (49)/1.0
        {
            "Samsung Series [Q] TVs",
            DEFAULT_CLIENT_GROUP,
            ClientType::SamsungSeriesQ,
            ClientConfig::getFlags({ Quirk::Samsung, Quirk::SamsungFeatures, Quirk::SamsungHideDynamic, Quirk::DCM10, Quirk::CaptionProtocol, Quirk::SamsungBookmarkMilliSeconds }),
            ClientMatchType::UserAgent,
            "SEC_HHP_[TV] Samsung Q",
        },

        // User-Agent: DLNADOC/1.50 SEC_HHP_Samsung QN90AA 50 TV/1.0
        {
            "Samsung Series [QN] TVs",
            DEFAULT_CLIENT_GROUP,
            ClientType::SamsungSeriesQN,
            ClientConfig::getFlags({ Quirk::Samsung, Quirk::SamsungFeatures, Quirk::SamsungHideDynamic, Quirk::DCM10, Quirk::CaptionProtocol, Quirk::SamsungBookmarkMilliSeconds }),
            ClientMatchType::UserAgent,
            "SEC_HHP_Samsung QN",
        },

        // User-Agent: ?
        {
            "Samsung Series A TVs",
            DEFAULT_CLIENT_GROUP,
            ClientType::SamsungSeriesA,
            ClientConfig::getFlags({ Quirk::Samsung, Quirk::SamsungFeatures }),
            ClientMatchType::UserAgent,
            "SamsungWiselinkPro",
        },

        // User-Agent: ?
        {
            "Samsung Series B TVs",
            DEFAULT_CLIENT_GROUP,
            ClientType::SamsungSeriesB,
            ClientConfig::getFlags({ Quirk::Samsung, Quirk::SamsungFeatures }),
            ClientMatchType::UserAgent,
            "Samsung DTV DMR",
        },

        // User-Agent(actionReq): DLNADOC/1.50 SEC_HHP_BD-D5100/1.0
        {
            "Samsung Blu-ray Player BD-D5100",
            DEFAULT_CLIENT_GROUP,
            ClientType::SamsungBDP,
            ClientConfig::getFlags({ Quirk::Samsung, Quirk::SamsungFeatures }),
            ClientMatchType::UserAgent,
            "SEC_HHP_BD",
        },

        // User-Agent: ?
        {
            "Samsung Blu-ray Player J5500",
            DEFAULT_CLIENT_GROUP,
            ClientType::SamsungBDJ5500,
            ClientConfig::getFlags({ Quirk::Samsung, Quirk::SamsungFeatures, Quirk::CaptionProtocol }),
            ClientMatchType::UserAgent,
            "[BD]J5500",
        },

        // User-Agent: ?
        {
            "Dual CR 510",
            DEFAULT_CLIENT_GROUP,
            ClientType::IRadio,
            ClientConfig::getFlags({ Quirk::NoXmlDeclaration }),
            ClientMatchType::UserAgent,
            "EC-IRADIO/1.0",
        },

        // User-Agent: FSL DLNADOC/1.50 UPnP Stack/1.0
        {
            "Technisat DigitRadio 580",
            DEFAULT_CLIENT_GROUP,
            ClientType::FSL,
            ClientConfig::getFlags({ Quirk::SimpleDate }),
            ClientMatchType::UserAgent,
            "FSL DLNADOC/1.50",
        },

        // User-Agent(actionReq): Panasonic MIL DLNA CP UPnP/1.0 DLNADOC/1.50
        {
            "Panasonic TV",
            DEFAULT_CLIENT_GROUP,
            ClientType::PanasonicTV,
            ClientConfig::getFlags({ Quirk::ForceSortCriteriaTitle }),
            ClientMatchType::UserAgent,
            "Panasonic MIL DLNA CP",
        },

        // User-Agent(actionReq): Allegro-Software-WebClient/5.40b1 DLNADOC/1.50
        {
            "Bose Soundtouch",
            DEFAULT_CLIENT_GROUP,
            ClientType::BoseSoundtouch,
            ClientConfig::getFlags({ Quirk::StrictXML }),
            ClientMatchType::UserAgent,
            "Allegro-Software-WebClient",
        },

        // User-Agent(actionReq): KnOS/3.2 UPnP/1.0 DMP/3.5
        {
            "Yamaha RX",
            DEFAULT_CLIENT_GROUP,
            ClientType::YamahaRX,
            ClientConfig::getFlags({ Quirk::AsciiXML }),
            ClientMatchType::UserAgent,
            "KnOS/3.2",
        },

        // User-Agent(actionReq): Linux/2.6 UPnP/1.0 fbxupnpav/6.0
        {
            "Freebox Player",
            DEFAULT_CLIENT_GROUP,
            ClientType::Freebox,
            ClientConfig::getFlags({ Quirk::ForceNoConversion }),
            ClientMatchType::UserAgent,
            "fbxupnpav/6.0",
        },

        // User-Agent(actionReq): Linux/2.6 UPnP/1.0 fbxupnpav/6.0
        {
            "Universum DAB+ Internet Radio",
            DEFAULT_CLIENT_GROUP,
            ClientType::Universum,
            ClientConfig::getFlags({ Quirk::NoSecNamespace }),
            ClientMatchType::UserAgent,
            "IR 500/1.0",
        },

        // User-Agent(actionReq): dLeyna/0.8.3 GUPnP/1.6.6 DLNADOC/1.50
        // dleyna-server frees the action of a successful GetSortExtensionCapabilities
        // call twice and crashes with heap corruption
        {
            "dLeyna",
            DEFAULT_CLIENT_GROUP,
            ClientType::StandardUPnP,
            ClientConfig::getFlags({ Quirk::NoSortExtensionCapabilities }),
            ClientMatchType::UserAgent,
            "dLeyna/",
            false,
        },
    };

    auto configList = config->getClientConfigListOption(ConfigVal::CLIENTS_LIST);
    if (!configList)
        return;

    auto defaultGroup = configList->getGroup(DEFAULT_CLIENT_GROUP);
    if (defaultGroup) {
        for (auto&& cp : clientProfile) {
            cp.groupConfig = defaultGroup;
            cp.isAllowed = defaultGroup->getAllowed();
        }
    }
    auto clientConfigList = EDIT_CAST(EditHelperClientConfig, configList);
    for (std::size_t i = 0; i < clientConfigList->size(); i++) {
        auto clientConfig = clientConfigList->get(i);
        clientProfile.push_back(clientConfig->getClientProfile());
    }
    ClientProfile serverProfile;

    serverProfile.flags = this->config->getUIntOption(ConfigVal::UPNP_DYNAMIC_SERVER_FLAGS);
    serverProfile.type = ClientType::Server;
    serverProfile.matchType = ClientMatchType::IP;
    serverProfile.match = server ? server->getIp() : "127.0.0.1";
    serverProfile.name = config->getOption(ConfigVal::SERVER_NAME);
    serverProfile.groupConfig = defaultGroup;
    serverProfile.isAllowed = true;
    serverProfile.isUnique = false;
    clientProfile.push_back(serverProfile);
}

static constexpr std::array matchTypes {
    std::pair(ClientMatchType::FriendlyName, "friendlyName"),
    std::pair(ClientMatchType::ModelName, "modelName"),
    std::pair(ClientMatchType::Manufacturer, "manufacturer"),
};

void ClientManager::addClientByDiscovery(
    const std::shared_ptr<GrbNet>& addr,
    const std::string& userAgent,
    const std::string& descLocation)
{
    const ClientObservation* client = getInfo(addr, userAgent, nullptr);
    if (!client || (client->pInfo && client->pInfo->matchType == ClientMatchType::None)) {
        auto descXml = downloadDescription(descLocation);
        if (descXml) {
            pugi::xpath_node rootNode = descXml->document_element();
            if (rootNode.node() && std::string(rootNode.node().name()) == "root") {
                pugi::xpath_node deviceNode = rootNode.node().select_node("device");
                if (deviceNode && deviceNode.node()) {
                    for (auto&& [mType, mNode] : matchTypes) {
                        pugi::xpath_node deviceProp = deviceNode.node().select_node(mNode);
                        if (deviceProp && deviceProp.node()) {
                            auto info = getInfoByType(deviceProp.node().text().as_string(), mType);
                            if (info) {
                                log_debug("discovery {}({}, {}) for {} = {}", addr->getNameInfo(false), userAgent, descLocation, mNode, deviceProp.node().text().as_string());
                                updateCache(addr, userAgent, nullptr, info);
                            }
                        }
                    }
                }
            }
        }
    }
}

const ClientObservation* ClientManager::getInfo(
    const std::shared_ptr<GrbNet>& addr,
    const std::string& userAgent,
    const std::shared_ptr<Headers>& headers) const
{
    // 1. by IP address
    auto info = getInfoByAddr(addr);
    if (!info) {
        // 2. by User-Agent
        info = getInfoByType(userAgent, ClientMatchType::UserAgent);
    }

    // update IP or User-Agent match in cache
    if (info) {
        return updateCache(addr, userAgent, headers, info);
    }
    // 3. by cache
    // HINT: most clients do not report exactly the same User-Agent for UPnP services and file request.
    auto client = getInfoByCache(addr, userAgent);

    if (client) {
        return client;
    }

    log_debug("no client");

    // always return something, 'Unknown' if we do not know better
    assert(clientProfile.at(0).type == ClientType::Unknown);
    info = &(clientProfile.at(0));

    // also add to cache, for web-ui proposes only
    return updateCache(addr, userAgent, headers, info);
}

const ClientProfile* ClientManager::getInfoByAddr(const std::shared_ptr<GrbNet>& addr) const
{
    auto it = std::find_if(clientProfile.begin(), clientProfile.end(), [=](auto&& c) {
        log_debug("checking client by IP (ip='{}')", c.match);
        if (c.matchType != ClientMatchType::IP)
            return false;
        return addr->equals(c.match);
    });

    if (it != clientProfile.end()) {
        log_debug("found client by IP (ip='{}')", addr->getNameInfo(false));
        return &(*it);
    }

    return nullptr;
}

const ClientProfile* ClientManager::getInfoByType(const std::string& match, ClientMatchType type) const
{
    if (!match.empty()) {
        auto it = std::find_if(clientProfile.rbegin(), clientProfile.rend(), [=](auto&& c) //
            { return c.matchType == type && match.find(c.match) != std::string::npos; });
        if (it != clientProfile.rend()) {
            log_debug("found client by type (match='{}')", match);
            return &(*it);
        }
    }

    return nullptr;
}

const ClientObservation* ClientManager::getInfoByCache(
    const std::shared_ptr<GrbNet>& addr,
    const std::string& userAgent) const
{
    AutoLock lock(mutex);

    auto it = std::find_if(cache.begin(), cache.end(), [=](auto&& entry) //
        { return entry->addr->equals(addr) && (entry->pInfo->isUnique || entry->userAgent == userAgent); });

    if (it != cache.end()) {
        log_debug("found client by cache (ip='{}')", (*it)->addr ? (*it)->addr->getNameInfo(false) : "");
        return it->get();
    }

    return nullptr;
}

std::vector<ClientObservation> ClientManager::copyCache() const
{
    std::vector<ClientObservation> result;
    result.reserve(cache.size());
    for (auto&& entry : cache)
        result.push_back(*entry);
    return result;
}

std::vector<ClientObservation> ClientManager::getClientList() const
{
    AutoLock lock(mutex);
    return copyCache();
}

void ClientManager::removeClient(
    const std::string& clientIp,
    const std::string& userAgent)
{
    AutoLock lock(mutex);

    cache.erase(std::remove_if(cache.begin(), cache.end(),
                    [clientIp, userAgent](auto&& entry) { return entry->addr && entry->addr->equals(clientIp) && (entry->pInfo->isUnique || entry->userAgent == userAgent); }),
        cache.end());

    if (this->database && (!this->server || this->server->isRunning()))
        this->database->saveClients(copyCache());
}

const ClientObservation* ClientManager::updateCache(
    const std::shared_ptr<GrbNet>& addr,
    const std::string& userAgent,
    const std::shared_ptr<Headers>& headers,
    const ClientProfile* pInfo) const
{
    AutoLock lock(mutex);

    log_debug("Start {}", this->database && (!this->server || this->server->isRunning()));
    // house cleaning, remove old entries
    auto now = currentTime();
    cache.erase(std::remove_if(cache.begin(), cache.end(),
                    [this, now](auto&& entry) { return entry->last + cacheThreshold < now; }),
        cache.end());

    auto it = std::find_if(cache.begin(), cache.end(), [=](auto&& entry) //
        { return entry->addr->equals(addr) && (entry->pInfo->isUnique || entry->userAgent == userAgent); });

    if (it != cache.end()) {
        log_debug("cache {}", userAgent);
        auto&& entry = *it;
        entry->last = now;
        if (entry->pInfo != pInfo) {
            // client info changed, update all
            entry->age = now;
            entry->userAgent = userAgent;
            if (headers)
                entry->headers = headers;
            entry->pInfo = pInfo;
        }
    } else {
        // add new client
        cache.push_back(std::make_shared<ClientObservation>(addr, userAgent, now, now, headers, pInfo));
        it = std::prev(cache.end());
    }
    if (this->database && (!this->server || this->server->isRunning()))
        this->database->saveClients(copyCache());
    log_debug("client info: {} '{}' -> '{}' as {} with {}", addr ? addr->getNameInfo() : "", userAgent, pInfo ? pInfo->name : "", ClientConfig::mapClientType(pInfo->type), pInfo ? ClientConfig::mapFlags(pInfo->flags) : "");
    return it->get();
}

std::unique_ptr<pugi::xml_document> ClientManager::downloadDescription(const std::string& location)
{
    auto xml = std::make_unique<pugi::xml_document>();
#if defined(USING_NPUPNP)
    std::string description, ct;
    int errCode = UpnpDownloadUrlItem(location, description, ct);
    if (errCode != UPNP_E_SUCCESS) {
        log_debug("Error obtaining client description from {} -- error = {}", location, errCode);
        return xml;
    }
    auto ret = xml->load_string(description.c_str());
#else
    IXML_Document* descDoc = nullptr;
    int errCode = UpnpDownloadXmlDoc(location.c_str(), &descDoc);
    if (errCode != UPNP_E_SUCCESS) {
        log_debug("Error obtaining client description from {} -- error = {}", location, errCode);
        return xml;
    }

    DOMString cxml = ixmlPrintDocument(descDoc);
    auto ret = xml->load_string(cxml);

    ixmlFreeDOMString(cxml);
    ixmlDocument_free(descDoc);
#endif

    if (ret.status != pugi::xml_parse_status::status_ok) {
        log_debug("Unable to parse xml client description from {}", location);
    }

    return xml;
}
