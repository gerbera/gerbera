/*GRB*

    Gerbera - https://gerbera.io/

    gerbera.h - this file is part of Gerbera.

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

/// @file gerbera.h
/// @brief Definitions of the server interface class.
#ifndef __GERBERA_H__
#define __GERBERA_H__

#include <memory>
#include <netinet/in.h>
#include <string>
#include <vector>

// forward declarations
class ConfigDefinition;
class Content;

/// @brief Provides methods to initialize and shutdown
/// and to retrieve various information about the server.
class Gerbera {
public:
    /// @brief Initializes the server.
    /// This function reads information from the config and initializes
    /// various variables (like server UDN and so forth).
    /// @param definition reference to configuration definitions
    /// @param offln start server in offline (without UPnP) mode to import
    /// @param dropDatabase start server to drop database (without any content operation)
    /// @param initLastFM get Last.FM session key
    virtual void init(
        const std::shared_ptr<ConfigDefinition>& definition,
        bool offln,
        bool dropDatabase,
        bool initLastFM)
        = 0;

    /// @brief Cleanup routine to shutdown the server.
    ///
    /// Unregisters the device with the SDK, shuts down the
    /// update manager task, database task, content manager.
    virtual void shutdown() = 0;

    /// @brief Initializes UPnP portion, only ip or interface can be given
    ///
    /// Reads information from the config and creates a
    /// device description document. Initializes the UPnP SDK,
    /// sets up the virtual web server directories and registers
    /// web callbacks. Starts the update manager task.
    virtual void run() = 0;

    /// @brief get content manager
    virtual std::shared_ptr<Content> getContent() const = 0;

    /// @brief Check if server is fully runnning
    virtual bool isRunning() const = 0;

    /// @brief get string for active ip
    virtual std::string getIp() const = 0;

    /// @brief get active port
    virtual in_port_t getPort() const = 0;

    /// @brief get host string for CORS header
    virtual std::vector<std::string> getCorsHosts() const = 0;

    virtual void sendSubscriptionUpdate(
        const std::string& updateString,
        const std::string& serviceId)
        = 0;
};

#endif // __GERBERA_H__
