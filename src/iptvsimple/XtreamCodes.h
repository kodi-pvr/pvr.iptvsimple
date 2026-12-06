/*
 *  Copyright (C) 2026 Team Kodi (https://kodi.tv)
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSE.md for more information.
 */

#pragma once

#include "InstanceSettings.h"

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace iptvsimple
{
  class ATTR_DLL_LOCAL XtreamCodes
  {
  public:
    static std::string GetApiUrl(const std::shared_ptr<iptvsimple::InstanceSettings>& settings);

    // Makes the first server that answers, main or backup, the one in use
    static bool SelectReachableServer(const std::shared_ptr<iptvsimple::InstanceSettings>& settings, int connectionTimeoutSecs);

    // A provider refuses a new stream while the account is at its connection limit, which
    // includes one that has just closed until the server notices
    static void WaitForFreeConnection(const std::shared_ptr<iptvsimple::InstanceSettings>& settings);

    // Builds an M3U playlist of the account's live streams from the player API
    static bool GetPlaylist(const std::shared_ptr<iptvsimple::InstanceSettings>& settings, std::string& playlist);

  private:
    static std::string NormaliseServer(std::string server);
    // The main server first, then the backups in the order given
    static std::vector<std::string> GetServers(const std::shared_ptr<iptvsimple::InstanceSettings>& settings);
    // The server in use first, then the others in order
    static std::vector<std::string> GetServersToTry(const std::shared_ptr<iptvsimple::InstanceSettings>& settings);
    static std::string GetBaseUrl(const std::shared_ptr<iptvsimple::InstanceSettings>& settings);
    static void SetActiveServer(const std::shared_ptr<iptvsimple::InstanceSettings>& settings, const std::string& server);
    static std::string GetApiUrl(const std::shared_ptr<iptvsimple::InstanceSettings>& settings, const std::string& server);

    static inline std::mutex m_activeServerMutex;
    // The server last found to answer for each instance, kept only while its server list is unchanged
    static inline std::map<const iptvsimple::InstanceSettings*, std::pair<std::vector<std::string>, std::string>> m_activeServers;
  };
} //namespace iptvsimple
