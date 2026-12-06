/*
 *  Copyright (C) 2026 Team Kodi (https://kodi.tv)
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSE.md for more information.
 */

#include "XtreamCodes.h"

#include "utilities/FileUtils.h"
#include "utilities/Logger.h"
#include "utilities/WebUtils.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <map>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include <kodi/tools/StringUtils.h>
#include <nlohmann/json.hpp>

using namespace kodi::tools;
using namespace iptvsimple;
using namespace iptvsimple::utilities;
using json = nlohmann::json;

namespace
{

constexpr int CONNECTION_WAIT_SECS = 10;

// Anything built with the login is kept out of the log
std::string GetCredentialsQuery(const std::shared_ptr<InstanceSettings>& settings)
{
  const std::string query = "username=" + WebUtils::UrlEncode(settings->GetXtreamUsername()) +
                            "&password=" + WebUtils::UrlEncode(settings->GetXtreamPassword());
  Logger::GetInstance().AddRedaction(query, "username=USERNAME&password=PASSWORD");
  return query;
}

std::string GetCredentialsPath(const std::shared_ptr<InstanceSettings>& settings)
{
  const std::string path = "/" + WebUtils::UrlEncode(settings->GetXtreamUsername()) + "/" +
                           WebUtils::UrlEncode(settings->GetXtreamPassword()) + "/";
  Logger::GetInstance().AddRedaction(path, "/USERNAME/PASSWORD/");
  return path;
}

const json& GetField(const json& object, const std::string& key)
{
  static const json null;
  if (object.is_object())
  {
    auto it = object.find(key);
    if (it != object.end())
      return *it;
  }
  return null;
}

// Servers are inconsistent about sending numbers as JSON numbers or strings
std::string GetString(const json& object, const std::string& key)
{
  const json& value = GetField(object, key);
  if (value.is_string())
    return value.get<std::string>();
  if (value.is_number_integer())
    return std::to_string(value.get<long long>());
  return {};
}

// A double quote would end the M3U attribute or hide the channel name from the parser
std::string GetM3UString(const json& object, const std::string& key)
{
  std::string value = GetString(object, key);
  std::replace(value.begin(), value.end(), '"', '\'');
  return value;
}

bool GetJson(const std::string& url, json& result)
{
  std::string content;
  if (FileUtils::GetFileContents(url, content) == 0)
    return false;

  result = json::parse(content, nullptr, false);
  return !result.is_discarded();
}

} // unnamed namespace

std::string XtreamCodes::NormaliseServer(std::string server)
{
  StringUtils::Trim(server);
  StringUtils::TrimRight(server, "/");
  if (server.find("://") == std::string::npos)
    server = HTTP_PREFIX + server;
  return server;
}

std::vector<std::string> XtreamCodes::GetServers(const std::shared_ptr<InstanceSettings>& settings)
{
  std::vector<std::string> servers{NormaliseServer(settings->GetXtreamServer())};
  for (std::string backup : StringUtils::Split(settings->GetXtreamBackupServers(), ","))
  {
    StringUtils::Trim(backup);
    if (backup.empty())
      continue;
    backup = NormaliseServer(backup);
    if (std::find(servers.begin(), servers.end(), backup) == servers.end())
      servers.emplace_back(backup);
  }
  return servers;
}

std::string XtreamCodes::GetBaseUrl(const std::shared_ptr<InstanceSettings>& settings)
{
  const std::vector<std::string> servers = GetServers(settings);
  std::lock_guard<std::mutex> lock(m_activeServerMutex);
  auto it = m_activeServers.find(settings.get());
  if (it != m_activeServers.end() && it->second.first == servers)
    return it->second.second;
  return servers.front();
}

void XtreamCodes::SetActiveServer(const std::shared_ptr<InstanceSettings>& settings, const std::string& server)
{
  std::vector<std::string> servers = GetServers(settings);
  std::lock_guard<std::mutex> lock(m_activeServerMutex);
  m_activeServers[settings.get()] = {std::move(servers), server};
}

std::vector<std::string> XtreamCodes::GetServersToTry(const std::shared_ptr<InstanceSettings>& settings)
{
  std::vector<std::string> servers = GetServers(settings);
  auto active = std::find(servers.begin(), servers.end(), GetBaseUrl(settings));
  if (active != servers.end())
    std::rotate(servers.begin(), active, active + 1);
  return servers;
}

std::string XtreamCodes::GetApiUrl(const std::shared_ptr<InstanceSettings>& settings, const std::string& server)
{
  return server + "/player_api.php?" + GetCredentialsQuery(settings);
}

std::string XtreamCodes::GetApiUrl(const std::shared_ptr<InstanceSettings>& settings)
{
  return GetApiUrl(settings, GetBaseUrl(settings));
}

bool XtreamCodes::SelectReachableServer(const std::shared_ptr<InstanceSettings>& settings, int connectionTimeoutSecs)
{
  const std::vector<std::string> servers = GetServers(settings);
  if (servers.size() < 2)
    return false;

  for (const auto& server : GetServersToTry(settings))
  {
    if (WebUtils::Check(GetApiUrl(settings, server), connectionTimeoutSecs))
    {
      if (server != GetBaseUrl(settings))
        Logger::Log(LEVEL_INFO, "%s - Switching to Xtream Codes server '%s'", __FUNCTION__, server.c_str());
      SetActiveServer(settings, server);
      return true;
    }
  }
  return false;
}

void XtreamCodes::WaitForFreeConnection(const std::shared_ptr<InstanceSettings>& settings)
{
  const std::string apiUrl = GetApiUrl(settings);

  for (int waitedSecs = 0; waitedSecs <= CONNECTION_WAIT_SECS; ++waitedSecs)
  {
    json account;
    if (!GetJson(apiUrl, account))
      return;

    const json& userInfo = GetField(account, "user_info");
    const int activeConnections = std::atoi(GetString(userInfo, "active_cons").c_str());
    const int maxConnections = std::atoi(GetString(userInfo, "max_connections").c_str());
    if (maxConnections <= 0 || activeConnections < maxConnections)
    {
      if (waitedSecs > 0)
        Logger::Log(LEVEL_INFO, "%s - A connection was free after %d s", __FUNCTION__, waitedSecs);
      return;
    }

    if (waitedSecs == 0)
      Logger::Log(LEVEL_INFO, "%s - Account is using %d of %d connections, waiting for one to close",
                  __FUNCTION__, activeConnections, maxConnections);
    if (waitedSecs < CONNECTION_WAIT_SECS)
      std::this_thread::sleep_for(std::chrono::seconds(1));
  }

  Logger::Log(LEVEL_WARNING, "%s - Account still at its connection limit after %d s, opening the stream anyway",
              __FUNCTION__, CONNECTION_WAIT_SECS);
}

bool XtreamCodes::GetPlaylist(const std::shared_ptr<InstanceSettings>& settings, std::string& playlist)
{
  const std::vector<std::string> servers = GetServers(settings);
  std::string baseUrl;
  json account;
  for (const auto& server : GetServersToTry(settings))
  {
    if (GetJson(GetApiUrl(settings, server), account))
    {
      baseUrl = server;
      break;
    }
    Logger::Log(LEVEL_ERROR, "%s - Unable to contact Xtream Codes server '%s'", __FUNCTION__, server.c_str());
  }
  if (baseUrl.empty())
    return false;

  if (baseUrl != servers.front())
    Logger::Log(LEVEL_INFO, "%s - Using backup Xtream Codes server '%s'", __FUNCTION__, baseUrl.c_str());
  SetActiveServer(settings, baseUrl);
  const std::string apiUrl = GetApiUrl(settings, baseUrl);

  const json& userInfo = GetField(account, "user_info");
  if (GetString(userInfo, "auth") != "1")
  {
    Logger::Log(LEVEL_ERROR, "%s - Xtream Codes login rejected by '%s'", __FUNCTION__, baseUrl.c_str());
    return false;
  }

  const std::string status = GetString(userInfo, "status");
  if (status != "Active")
  {
    Logger::Log(LEVEL_ERROR, "%s - Xtream Codes account status is '%s'", __FUNCTION__, status.c_str());
    return false;
  }

  std::map<std::string, std::string> categoryNames;
  json categories;
  if (GetJson(apiUrl + "&action=get_live_categories", categories) && categories.is_array())
  {
    for (const auto& category : categories)
      categoryNames[GetString(category, "category_id")] = GetM3UString(category, "category_name");
  }

  json streams;
  if (!GetJson(apiUrl + "&action=get_live_streams", streams) || !streams.is_array())
  {
    Logger::Log(LEVEL_ERROR, "%s - Unable to load live streams from '%s'", __FUNCTION__, baseUrl.c_str());
    return false;
  }

  // Only these two URL forms are recognised when generating Xtream Codes catchup sources
  const bool useHls = settings->GetXtreamStreamFormat() == XtreamStreamFormat::HLS;
  const std::string streamUrlPrefix = baseUrl + (useHls ? "/live" : "") + GetCredentialsPath(settings);
  const std::string streamUrlSuffix = useHls ? ".m3u8" : "";

  playlist = "#EXTM3U x-tvg-url=\"" + baseUrl + "/xmltv.php?" + GetCredentialsQuery(settings) + "\"\n";

  for (const auto& stream : streams)
  {
    const std::string streamId = GetString(stream, "stream_id");
    if (streamId.empty())
      continue;

    playlist += "#EXTINF:-1 tvg-id=\"" + GetM3UString(stream, "epg_channel_id") +
                "\" tvg-logo=\"" + GetM3UString(stream, "stream_icon") +
                "\" group-title=\"" + categoryNames[GetString(stream, "category_id")] + "\"";
    if (GetString(stream, "stream_type") == "radio_streams")
      playlist += " radio=\"true\"";
    if (GetString(stream, "tv_archive") == "1")
      playlist += " catchup=\"xc\" catchup-days=\"" + GetString(stream, "tv_archive_duration") + "\"";
    playlist += "," + GetM3UString(stream, "name") + "\n";
    playlist += streamUrlPrefix + streamId + streamUrlSuffix + "\n";
  }

  return true;
}
