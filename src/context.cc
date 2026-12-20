/*GRB*

    Gerbera - https://gerbera.io/

    context.cc - this file is part of Gerbera.

    Copyright (C) 2021-2026 Gerbera Contributors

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

/// @file context.cc
#define GRB_LOG_FAC GrbLogFacility::content
#include "context.h" // API

#ifdef HAVE_FFMPEG
#include "transcoding/soundtrack_cache.h"
#endif

#ifdef HAVE_JS
#include "content/writable_playlist_catalog.h"
#endif

Context::Context(
    std::shared_ptr<ConfigDefinition> definition,
    std::shared_ptr<Config> config,
    std::shared_ptr<ClientManager> clients,
    std::shared_ptr<Mime> mime,
    std::shared_ptr<Database> database,
    std::shared_ptr<Web::SessionManager> sessionManager,
    std::shared_ptr<ConverterManager> converterManager)
    : definition(std::move(definition))
    , config(std::move(config))
    , clients(std::move(clients))
    , mime(std::move(mime))
    , database(std::move(database))
    , session_manager(std::move(sessionManager))
    , converterManager(std::move(converterManager))
#ifdef HAVE_JS
    , writablePlaylists(std::make_shared<WritablePlaylistCatalog>(this->config, this->database))
#endif
#ifdef HAVE_FFMPEG
    , soundtracks(std::make_shared<SoundtrackCache>())
#endif
{
}
