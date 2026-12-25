/*
 *      Copyright (c) 2018~now Palo Kisa <palo.kisa@gmail.com>
 *
 *      Copyright (C) 2014 Josef Rokos
 *      http://github.com/PepaRokos/xbmc-pvr-addons/
 *
 *      Copyright (C) 2011 Pulse-Eight
 *      http://www.pulse-eight.com/
 *
 *  This Program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 *
 *  This Program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this addon; see the file COPYING.  If not, write to
 *  the Free Software Foundation, 675 Mass Ave, Cambridge, MA 02139, USA.
 *  http://www.gnu.org/copyleft/gpl.html
 *
 */

#include <set>
#include <sstream>
#include <string>
#include <fstream>
#include <iostream>
#include <json/json.h>
#include <chrono>
#include <cstdlib>
#include <algorithm>
#include <functional>

#include "Data.h"
#include "CallLimiter.hh"
#include "base64.hpp"
#include "kodi/General.h"
#include "kodi/Filesystem.h"
#include "kodi/gui/General.h"
#include "kodi/gui/dialogs/Numeric.h"
#include "kodi/gui/dialogs/Select.h"

#if defined(TARGET_WINDOWS)
# define LOCALTIME_R(src, dst) localtime_s(dst, src)
# define GMTIME_R(src, dst) gmtime_s(dst, src)
#else
# define LOCALTIME_R(src, dst) localtime_r(src, dst)
# define GMTIME_R(src, dst) gmtime_r(src, dst)
#endif

namespace sledovanitvcz
{

// Timer type ids; 1-3 are the sledovanitv.cz cloud types (kept as before), 4 records to the NAS.
static constexpr unsigned TIMER_TYPE_NAS = 4;
// Client indexes of NAS timers; far above the sledovanitv.cz record ids so the two never collide.
static constexpr unsigned NAS_TIMER_INDEX_BASE = 0x70000000;
static const char NAS_RECORDING_PREFIX[] = "nas-";

// localized strings (resources/language/*/strings.po)
static constexpr int STR_TYPE_CLOUD_MANUAL = 30311;
static constexpr int STR_TYPE_CLOUD_ONCE = 30312;
static constexpr int STR_TYPE_CLOUD_REPEATING = 30313;
static constexpr int STR_TYPE_NAS = 30310;
static constexpr int STR_NAS_DRM = 30322;
static constexpr int STR_NAS_NOT_IN_ARCHIVE = 30323;
static constexpr int STR_NAS_LOCKED = 30324;
static constexpr int STR_NAS_DIRECTORY = 30325;
static constexpr int STR_MENU_SAVE_ONE = 30330;
static constexpr int STR_MENU_SAVE_ALL = 30331;
static constexpr int STR_SAVING = 30332;
static constexpr int STR_QUEUED = 30333;
static constexpr int STR_ALREADY_QUEUED = 30334;
static constexpr int STR_CANNOT_SAVE = 30335;
static constexpr int STR_IS_NAS = 30336;
static constexpr int STR_NOTHING_NEW = 30337;
static constexpr int STR_SAVED_MARK = 30338;
static constexpr int STR_MENU_FILE = 30350;
static constexpr int STR_TARGET_HEADING = 30351;
static constexpr int STR_TARGET_MOVIE_KIDS = 30352;
static constexpr int STR_TARGET_MOVIE_GROWNUPS = 30353;
static constexpr int STR_TARGET_SHOW_KIDS = 30354;
static constexpr int STR_TARGET_SHOW_GROWNUPS = 30355;
static constexpr int STR_TARGET_RECORDINGS = 30356;
static constexpr int STR_HANDED_OVER = 30357;
static constexpr int STR_ONLY_NAS = 30358;
static constexpr int STR_CANNOT_FILE = 30359;
// ids of the recording menu hooks
static constexpr unsigned MENUHOOK_SAVE_ONE = 1;
static constexpr unsigned MENUHOOK_SAVE_ALL = 2;
static constexpr unsigned MENUHOOK_FILE = 3;

static unsigned DiffBetweenUtcAndLocalTime(const time_t * when = nullptr, int * isdst = nullptr)
{
  time_t tloc;
  if (0 == when)
    time(&tloc);
  else
    tloc = *when;

  struct tm tm1;
  LOCALTIME_R(&tloc, &tm1);
  auto l_isdst = tm1.tm_isdst;
  if (isdst)
    *isdst = l_isdst;
  GMTIME_R(&tloc, &tm1);
  tm1.tm_isdst = l_isdst;
  time_t t2 = mktime(&tm1);

  return tloc - t2;
}

static inline unsigned DiffBetweenPragueAndLocalTime(const time_t * when = nullptr)
{
  int isdst = -1;
  auto diff =  DiffBetweenUtcAndLocalTime(when, &isdst);
  // Note: Prague(Czech) is in Central Europe Time -> CET or CEST == UTC+1 or UTC+2 == +3600 or +7200
  return diff - (isdst > 0 ? 7200 : 3600);
}

Data::Data(const kodi::addon::IInstanceInfo& instance)
  : kodi::addon::CInstancePVRClient{instance}
  , m_bKeepAlive{true}
  , m_bLoadRecordings{true}
  , m_bLoadPlayList{true}
  , m_bChannelsLoaded{false}
  , m_groups{std::make_shared<group_container_t>()}
  , m_channels{std::make_shared<channel_container_t>()}
  , m_epg{std::make_shared<epg_container_t>()}
  , m_recordings{std::make_shared<recording_container_t>()}
  , m_timers{std::make_shared<timer_container_t>()}
  , m_recordingAvailableDuration{0}
  , m_recordingRecordedDuration{0}
  , m_epgMinTime{time(nullptr)}
  , m_epgMaxTime{time(nullptr) + 3600}
  , m_epgMaxFutureDays{EpgMaxFutureDays()}
  , m_epgMaxPastDays{EpgMaxPastDays()}
  , m_bEGPLoaded{false}
  , m_iLastStart{0}
  , m_iLastEnd{0}
  , m_manager{
    GetInstanceSettingEnum<ApiManager::ServiceProvider_t>("serviceProvider", ApiManager::SP_DEFAULT)
    , GetInstanceSettingString("userName")
    , GetInstanceSettingString("password")
    , GetInstanceSettingString("deviceId")
    , GetInstanceSettingString("productId")
    , GetInstanceSettingString("userAgent")
    , instance.GetNumber()
  }
{
  if (!kodi::vfs::DirectoryExists(UserPath()))
  {
    kodi::vfs::CreateDirectory(UserPath());
  }

  SetEPGMaxDays(m_epgMaxFutureDays, m_epgMaxPastDays);

  m_streamQuality = GetInstanceSettingEnum<ApiManager::StreamQuality_t>("streamQuality", ApiManager::SQ_DEFAULT);
  m_fullChannelEpgRefresh = GetInstanceSettingInt("fullChannelEpgRefresh", 24) * 3600; // make it seconds
  m_loadingsRefresh = GetInstanceSettingInt("loadingsRefresh", 10) * 60; // make it seconds
  m_keepAliveDelay = GetInstanceSettingInt("keepAliveDelay", 120) * 60;  // make it seconds
  m_epgCheckDelay = GetInstanceSettingInt("epgCheckDelay", 10) * 60; // make it seconds
  m_useH265 = GetInstanceSettingBoolean("useH265", false);
  m_useAdaptive = GetInstanceSettingBoolean("useAdaptive", false);
  m_manager.setUseSubtitles(GetInstanceSettingBoolean("useSubtitles", false));
  m_showLockedChannels = GetInstanceSettingBoolean("showLockedChannels", true);
  m_showLockedOnlyPin = GetInstanceSettingBoolean("showLockedOnlyPin", true);
  kodi::Log(ADDON_LOG_DEBUG, "loadingsRefresh: %d, keepAliveDelay: %d, epgCheckDelay: %d, useHa265: %d, useAdaptive: %d, showLockedChannels: %d, showLockedOnlyPin: %d"
      , m_loadingsRefresh, m_keepAliveDelay, m_epgCheckDelay, m_useH265, m_useAdaptive, m_showLockedChannels, m_showLockedOnlyPin);

  NasRecorder::Config nas;
  nas.nasPath = GetInstanceSettingString("nasPath");
  // the master profile's folder: shared by all Kodi profiles, which therefore all see the same timers/recordings
  nas.storePath = kodi::vfs::TranslateSpecialProtocol("special://masterprofile/addon_data/pvr.sledovanitv.cz/nas.json");
  nas.userAgent = m_manager.userAgent();
  nas.maxRate = static_cast<long>(GetInstanceSettingInt("nasQuality", 0)) * 1000; // setting is in kbit/s
  m_nasDefault = GetInstanceSettingBoolean("nasDefault", false);
  m_nasAutoSaveDays = GetInstanceSettingInt("nasAutoSaveDays", 0);
  m_nasPauseWhileWatching = GetInstanceSettingBoolean("nasPauseWhileWatching", true);
  m_nasDeleteCloud = GetInstanceSettingBoolean("nasDeleteCloud", true);
  NasRecorder::Hooks hooks;
  hooks.source = [this](const NasTimer & timer, NasRecorder::SourceInfo & info, std::string & error) {
    if (!timer.recordId.empty())
    {
      // a finished cloud recording
      std::string channel;
      bool isDrm = false;
      info.url = m_manager.getRecordingUrl(timer.recordId, channel, isDrm);
      info.drm = isDrm;
      if (info.url.empty())
      {
        error = "the cloud recording is not available";
        return false;
      }
      return true;
    }
    ApiManager::EventTimeShift ts;
    if (!m_manager.getEventTimeShift(timer.eventId, ts, error))
      return false;
    info.url = ts.url;
    info.actualEnd = ts.actualEndTime.empty() ? 0 : ParseDateTime(ts.actualEndTime);
    return true;
  };
  hooks.detail = [this](const std::string & eventId, const std::string & title, NasMeta & meta) {
    return FetchMeta(eventId, title, meta);
  };
  hooks.watching = [this] {
    return m_nasPauseWhileWatching && NasIsWatchingWindow(kodi::gui::GetCurrentWindowId());
  };
  hooks.changed = [this] {
    TriggerTimerUpdate();
    TriggerRecordingUpdate();
  };
  m_nas.reset(new NasRecorder{std::move(nas), std::move(hooks)});
  if (NasEnabled())
  {
    // context menu of a recording; Kodi requires hooks to be added in the constructor
    AddMenuHook(kodi::addon::PVRMenuhook(MENUHOOK_SAVE_ONE, STR_MENU_SAVE_ONE, PVR_MENUHOOK_RECORDING));
    AddMenuHook(kodi::addon::PVRMenuhook(MENUHOOK_SAVE_ALL, STR_MENU_SAVE_ALL, PVR_MENUHOOK_RECORDING));
    AddMenuHook(kodi::addon::PVRMenuhook(MENUHOOK_FILE, STR_MENU_FILE, PVR_MENUHOOK_RECORDING));
  }

  // last: the job thread uses m_nas
  m_thread = std::thread{[this] { Process(); }};
}

template<typename Job>
bool Data::SimpleLoadJob(bool & jobGuard, const Job & job)
{
  if (!KeepAlive())
    return false;

  bool load = false;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    if (jobGuard)
    {
      load = true;
      jobGuard = false;
    }
  }
  if (load)
  {
    job();
  }
  return load;
}

void Data::SetLoadRecordings()
{
  std::lock_guard<std::mutex> critical(m_mutex);
  m_bLoadRecordings = true;
}

void Data::SetLoadPlaylist()
{
  std::lock_guard<std::mutex> critical(m_mutex);
  m_bLoadPlayList = true;
  m_bChannelsLoaded = false;
}

void Data::TriggerFullRefresh()
{
  kodi::Log(ADDON_LOG_INFO, "%s triggering channels/EGP full refresh", __FUNCTION__);
  m_iLastEnd = 0;
  m_iLastStart = 0;

  int future_days = 0, past_days = 0;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    future_days = m_epgMaxFutureDays;
    past_days = m_epgMaxPastDays;
  }
  SetEPGMaxDays(future_days, past_days);
  LoadPlayList();
}

bool Data::LoadEPGJob()
{
  kodi::Log(ADDON_LOG_DEBUG, "%s will check if EGP loading needed", __FUNCTION__);
  time_t min_epg, max_epg;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    min_epg = m_epgMinTime;
    max_epg = m_epgMaxTime;
  }
  bool updated = false;
  if (KeepAlive() && 0 == m_iLastEnd)
  {
    // the first run...load just needed data as soon as posible
    LoadEPG(time(nullptr), true);
    updated = true;
  } else
  {
    if (KeepAlive() && max_epg > m_iLastEnd)
    {
      time_t start = m_iLastEnd + DiffBetweenUtcAndLocalTime(&m_iLastEnd);
      LoadEPG(start - (start % 86400) - DiffBetweenUtcAndLocalTime(&start), false);
      updated = true;
    }
    if (KeepAlive() && min_epg < m_iLastStart)
    {
      time_t start = m_iLastStart - 86400;
      start += DiffBetweenUtcAndLocalTime(&start);
      LoadEPG(start - (start % 86400) - DiffBetweenUtcAndLocalTime(&start), false);
      updated = true;
    }
  }
  if (KeepAlive())
    ReleaseUnneededEPG();
  return updated;
}

void Data::ReleaseUnneededEPG()
{
  decltype (m_epg) epg;
  time_t min_epg, max_epg;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    min_epg = m_epgMinTime;
    max_epg = m_epgMaxTime;
    epg = m_epg;
  }
  auto epg_copy = std::make_shared<epg_container_t>();
  kodi::Log(ADDON_LOG_DEBUG, "%s min_epg=%s max_epg=%s", __FUNCTION__, ApiManager::formatTime(min_epg).c_str(), ApiManager::formatTime(max_epg).c_str());

  for (const auto & epg_channel : *epg)
  {
    auto & epg_data = epg_channel.second.epg;
    std::vector<time_t> to_delete;
    for (auto entry_i = epg_data.cbegin(); entry_i != epg_data.cend(); ++entry_i)
    {
      const EpgEntry & entry = entry_i->second;
      if (entry_i->second.startTime > max_epg || entry_i->second.endTime < min_epg)
      {
        kodi::Log(ADDON_LOG_DEBUG, "Removing TV show: %s - %s, start=%s end=%s", epg_channel.second.strName.c_str(), entry.strTitle.c_str()
            , ApiManager::formatTime(entry.startTime).c_str(), ApiManager::formatTime(entry.endTime).c_str());
        // notify about the epg change...and delete it
        kodi::addon::PVREPGTag tag;
        tag.SetSeriesNumber(EPG_TAG_INVALID_SERIES_EPISODE);
        tag.SetEpisodeNumber(EPG_TAG_INVALID_SERIES_EPISODE);
        tag.SetEpisodePartNumber(EPG_TAG_INVALID_SERIES_EPISODE);
        tag.SetUniqueBroadcastId(entry.iBroadcastId);
        tag.SetUniqueChannelId(entry.iChannelId);
        EpgEventStateChange(tag, EPG_EVENT_DELETED);

        to_delete.push_back(entry_i->first);
      }
    }
    if (!to_delete.empty())
    {
      auto & epg_copy_channel = (*epg_copy)[epg_channel.first];
      epg_copy_channel = epg_channel.second;
      for (const auto key_delete : to_delete)
      {
        epg_copy_channel.epg.erase(key_delete);
      }
    }
  }

  // check if something deleted, if so make copy and atomically reassign
  if (!epg_copy->empty())
  {
    for (const auto & epg_channel : *epg)
    {
      if (epg_copy->count(epg_channel.first) <= 0)
        (*epg_copy)[epg_channel.first] = epg_channel.second;
    }

    {
      std::lock_guard<std::mutex> critical(m_mutex);
      m_epg = std::move(epg_copy);
    }
  }

  // narrow the loaded time info (if needed)
  m_iLastStart = std::max(m_iLastStart, min_epg);
  m_iLastEnd = std::min(m_iLastEnd, max_epg);
}

void Data::KeepAliveJob()
{
  if (!KeepAlive())
    return;

  kodi::Log(ADDON_LOG_DEBUG, "keepAlive:: trigger");
  if (!m_manager.keepAlive())
  {
    LoginLoop();
  }
}

void Data::LoginLoop()
{
  unsigned login_delay = 0;
  for ( ; KeepAlive(); --login_delay)
  {
    if (0 >= login_delay)
    {
      if (m_manager.login(m_useH265, m_useAdaptive))
      {
        registerDrm();
        ConnectionStateChange("Connected", PVR_CONNECTION_STATE_CONNECTED, "");
        break;
      }
      else
      {
        ConnectionStateChange("Disconnected", PVR_CONNECTION_STATE_DISCONNECTED, "");
        login_delay = 30; // try in 30 seconds
      }
    }
    std::this_thread::sleep_for(std::chrono::seconds{1});
  }
}

void Data::registerDrm()
{
  std::string licenseUrl, certificate;
  if (!m_manager.registerDrm(licenseUrl, certificate))
  {
    kodi::Log(ADDON_LOG_WARNING, "DRM registration failed. DRM may not work");
  }
  static constexpr char url_placeholder[] = "={streamURL|base64}";
  auto pos = licenseUrl.rfind(url_placeholder);
  if (pos == licenseUrl.size() - sizeof(url_placeholder) + 1)
    licenseUrl.erase(pos + 1);
  else
      kodi::Log(ADDON_LOG_WARNING, "Expecting DRM licenseUrl in form '...&streamURL%s', got %s. DRM may not work", url_placeholder, licenseUrl.c_str());
  certificate = base64::to_base64(certificate);
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    m_drmCertificate = std::make_shared<std::string>(std::move(certificate));
    m_drmLicenseUrl = std::make_shared<std::string>(std::move(licenseUrl));
  }
}

bool Data::WaitForChannels() const
{
  std::unique_lock<std::mutex> critical(m_mutex);
  return m_waitCond.wait_for(critical, std::chrono::seconds{5}, [this] { return m_bChannelsLoaded; });
}

void Data::Process(void)
{
  kodi::Log(ADDON_LOG_DEBUG, "keepAlive:: thread started");

  LoginLoop();

  bool epg_updated = false;

  auto keep_alive_job = getCallLimiter(std::bind(&Data::KeepAliveJob, this), std::chrono::seconds{m_keepAliveDelay}, true);
  auto trigger_full_refresh = getCallLimiter(std::bind(&Data::TriggerFullRefresh, this), std::chrono::seconds{m_fullChannelEpgRefresh}, true);
  auto trigger_load_recordings = getCallLimiter(std::bind(&Data::SetLoadRecordings, this), std::chrono::seconds{m_loadingsRefresh}, true);
  auto epg_dummy_trigger = getCallLimiter([] {}, std::chrono::seconds{m_epgCheckDelay}, false); // using the CallLimiter just to test if the epg should be done
  auto load_playlist_job = std::bind(&Data::LoadPlayList, this);
  auto load_recordings_job = std::bind(&Data::LoadRecordings, this);

  bool work_done = true;
  while (KeepAlive())
  {
    if (!work_done)
      std::this_thread::sleep_for(std::chrono::seconds{1});

    work_done = false;

    work_done |= SimpleLoadJob(m_bLoadPlayList, load_playlist_job);
    work_done |= SimpleLoadJob(m_bLoadRecordings, load_recordings_job);
    // trigger full refresh once a time
    work_done |= trigger_full_refresh.Call();
    // trigger loading of recordings once a time
    work_done |= trigger_load_recordings.Call();

    if (epg_dummy_trigger.Call() || epg_updated)
    {
      // perform epg loading in next cycle if something updated in this one
      epg_updated = LoadEPGJob();
      work_done = true;
    } else
    {
      epg_updated = false;
    }

    // do keep alive call once a time
    work_done |= keep_alive_job.Call();
  }
  kodi::Log(ADDON_LOG_DEBUG, "keepAlive:: thread stopped");
}

Data::~Data(void)
{
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    m_bKeepAlive = false;
  }
  m_thread.join();
  kodi::Log(ADDON_LOG_DEBUG, "%s destructed", __FUNCTION__);
}

ADDON_STATUS Data::SetInstanceSetting(const std::string & settingName, const kodi::addon::CSettingValue & settingValue)
{
  // just force our data to be re-created
  return ADDON_STATUS_NEED_RESTART;
}

PVR_ERROR Data::GetCapabilities(kodi::addon::PVRCapabilities& capabilities)
{
  kodi::Log(ADDON_LOG_DEBUG, "%s", __FUNCTION__);

  capabilities.SetSupportsEPG(true);
  capabilities.SetSupportsTV(true);
  capabilities.SetSupportsRadio(true);
  capabilities.SetSupportsRecordings(true);
  capabilities.SetSupportsRecordingsDelete(true);
  capabilities.SetSupportsRecordingsUndelete(false);
  capabilities.SetSupportsTimers(true);
  capabilities.SetSupportsChannelGroups(true);
  capabilities.SetSupportsChannelScan(false);
  capabilities.SetSupportsChannelSettings(false);
  capabilities.SetHandlesInputStream(false);
  capabilities.SetHandlesDemuxing(false);
  capabilities.SetSupportsRecordingPlayCount(false);
  capabilities.SetSupportsLastPlayedPosition(false);
  capabilities.SetSupportsRecordingEdl(false);
  capabilities.SetSupportsRecordingsRename(false);
  capabilities.SetSupportsRecordingsLifetimeChange(false);
  capabilities.SetSupportsDescrambleInfo(false);

  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::GetBackendName(std::string& name)
{
  name = "PVR sledovanitv.cz (unofficial)";
  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::GetBackendVersion(std::string& version)
{
  version = "";
  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::GetConnectionString(std::string& connection)
{
  connection = "connected";
  return PVR_ERROR_NO_ERROR;
}

bool Data::KeepAlive()
{
  std::lock_guard<std::mutex> critical(m_mutex);
  return m_bKeepAlive;
}

bool Data::LoadEPG(time_t iStart, bool bSmallStep)
{
  const int step = bSmallStep ? 3600 : 86400;
  kodi::Log(ADDON_LOG_DEBUG, "%s last start %s, start %s, last end %s, end %s", __FUNCTION__, ApiManager::formatTime(m_iLastStart).c_str()
      , ApiManager::formatTime(iStart).c_str(), ApiManager::formatTime(m_iLastEnd).c_str(), ApiManager::formatTime(iStart + step).c_str());
  if (m_bEGPLoaded && m_iLastStart != 0 && iStart >= m_iLastStart && iStart + step <= m_iLastEnd)
    return false;

  Json::Value root;

  if (!m_manager.getEpg(iStart, bSmallStep, std::string() /*ChannelsList()*/, root))
  {
    kodi::Log(ADDON_LOG_INFO, "Cannot parse EPG data. EPG not loaded.");
    m_bEGPLoaded = true;
    return false;
  }

  if (m_iLastEnd == 0)
  {
    // the first run
    m_iLastStart = m_iLastEnd = iStart;
  } else
  {
    if (m_iLastStart > iStart)
      m_iLastStart = iStart;
    if (iStart + step > m_iLastEnd)
      m_iLastEnd = iStart + step;
  }

  decltype (m_channels) channels;
  decltype (m_epg) epg;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    channels = m_channels;
    epg = m_epg;
    // extend min/max (if needed)
    m_epgMinTime = std::min(m_epgMinTime, m_iLastStart);
    m_epgMaxTime = std::max(m_epgMaxTime, m_iLastEnd);
  }

  auto epg_copy = std::make_shared<epg_container_t>(*epg);

  Json::Value json_channels = root["channels"];
  Json::Value::Members chIds = json_channels.getMemberNames();
  for (Json::Value::Members::iterator i = chIds.begin(); i != chIds.end(); i++)
  {
    std::string strChId = *i;

    const auto channel_i = std::find_if(channels->cbegin(), channels->cend(), [&strChId] (const Channel & ch) { return ch.strId == strChId; });
    if (channel_i != channels->cend())
    {
      EpgChannel & epgChannel = (*epg_copy)[strChId];
      epgChannel.strId = strChId;

      Json::Value epgData = json_channels[strChId];
      for (unsigned int j = 0; j < epgData.size(); j++)
      {
        Json::Value epgEntry = epgData[j];

        const time_t start_time = ParseDateTime(epgEntry.get("startTime", "").asString());
        const time_t end_time = ParseDateTime(epgEntry.get("endTime", "").asString());
        EpgEntry iptventry;
        iptventry.iBroadcastId = start_time; // unique id for channel (even if time_t is wider, int should be enough for short period of time)
        iptventry.iGenreType = 0;
        iptventry.iGenreSubType = 0;
        iptventry.iChannelId = channel_i->iUniqueId;
        iptventry.strTitle = epgEntry.get("title", "").asString();
        iptventry.strPlot = epgEntry.get("description", "").asString();
        iptventry.startTime = start_time;
        iptventry.endTime = end_time;
        iptventry.strEventId = epgEntry.get("eventId", "").asString();
        iptventry.strIconPath = epgEntry.get("poster", "").asString();
        std::string availability = epgEntry.get("availability", "none").asString();
        iptventry.availableTimeshift = availability == "timeshift" || availability == "pvr";
        iptventry.strRecordId = epgEntry["recordId"].asString();
        const std::string available_to = epgEntry.get("availableTo", "").asString();
        iptventry.availableTo = available_to.empty() ? 0 : ParseDateTime(available_to);
        iptventry.starRating = round(epgEntry.get("score", 0.0).asDouble());
        const Json::Value parent_rating{epgEntry.get("ratingAge", Json::nullValue)};
        iptventry.parentalRating = parent_rating.isNumeric() ? parent_rating.asInt() : 0;

        kodi::Log(ADDON_LOG_DEBUG, "Loading TV show: %s - %s, start=%s(epoch=%llu)", strChId.c_str(), iptventry.strTitle.c_str()
            , epgEntry.get("startTime", "").asString().c_str(), static_cast<long long unsigned>(start_time));

        // notify about the epg change...and store it
        kodi::addon::PVREPGTag tag;
        tag.SetSeriesNumber(EPG_TAG_INVALID_SERIES_EPISODE);
        tag.SetEpisodeNumber(EPG_TAG_INVALID_SERIES_EPISODE);
        tag.SetEpisodePartNumber(EPG_TAG_INVALID_SERIES_EPISODE);

        tag.SetUniqueBroadcastId(iptventry.iBroadcastId);
        tag.SetUniqueChannelId(iptventry.iChannelId);
        tag.SetTitle(iptventry.strTitle);
        tag.SetStartTime(iptventry.startTime);
        tag.SetEndTime(iptventry.endTime);
        tag.SetPlotOutline(iptventry.strPlotOutline);
        tag.SetPlot(iptventry.strPlot);
        tag.SetIconPath(iptventry.strIconPath);
        tag.SetGenreType(EPG_GENRE_USE_STRING);        //iptventry.iGenreType;
        tag.SetGenreSubType(0);                        //iptventry.iGenreSubType;
        tag.SetGenreDescription(iptventry.strGenreString);
        tag.SetStarRating(iptventry.starRating);
        tag.SetParentalRating(iptventry.parentalRating);

        auto result = epgChannel.epg.emplace(iptventry.startTime, iptventry);
        bool value_changed = !result.second;
        if (value_changed)
        {
          epgChannel.epg[iptventry.startTime] = std::move(iptventry);
        }

        EpgEventStateChange(tag, value_changed ? EPG_EVENT_UPDATED : EPG_EVENT_CREATED);
      }
    }
  }

  // atomic assign new version of the epg all epgs
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    m_epg = epg_copy;
  }

  m_bEGPLoaded = true;
  kodi::Log(ADDON_LOG_INFO, "EPG Loaded.");

  return true;
}

bool Data::LoadRecordings()
{
  decltype (m_channels) channels;
  decltype (m_recordings) recordings;
  decltype (m_timers) timers;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    channels = m_channels;
    recordings = m_recordings;
    timers = m_timers;
  }

  auto new_recordings = std::make_shared<recording_container_t>();
  auto new_timers = std::make_shared<timer_container_t>();
  long long available_duration = 0;
  long long recorded_duration = 0;

  Json::Value root;

  if (!m_manager.getPvr(root))
  {
    kodi::Log(ADDON_LOG_INFO, "Cannot parse recordings.");
    return false;
  }

  available_duration = root["summary"].get("availableDuration", 0).asInt() / 60 * 1024; //report minutes as MB
  recorded_duration = root["summary"].get("recordedDuration", 0).asInt() / 60 * 1024;

  std::set<std::string> cloud_ids;
  Json::Value records = root["records"];
  for (unsigned int i = 0; i < records.size(); i++)
  {
    Json::Value record = records[i];
    cloud_ids.insert(std::to_string(record.get("id", 0).asInt()));
    const std::string title = record.get("title", "").asString();
    const std::string locked = record.get("channelLocked", "none").asString();
    std::string directory;
    if (locked != "none")
    {
      directory = kodi::addon::GetLocalizedString(30201);
      directory += " - ";
      directory += locked;
      kodi::Log(ADDON_LOG_INFO, "Timer/recording '%s' is locked(%s)", title.c_str(), locked.c_str());
    }
    std::string str_ch_id = record.get("channel", "").asString();
    const auto channel_i = std::find_if(channels->cbegin(), channels->cend(), [&str_ch_id] (const Channel & ch) { return ch.strId == str_ch_id; });
    Recording iptvrecording;
    Timer iptvtimer;
    time_t startTime = ParseDateTime(record.get("startTime", "").asString());
    int duration = record.get("duration", 0).asInt();
    time_t now;
    time(&now);

    if ((startTime + duration) < now)
    {
      char buf[256];
      sprintf(buf, "%d", record.get("id", 0).asInt());
      iptvrecording.strRecordId = buf;
      iptvrecording.strTitle = std::move(title);

      if (channel_i != channels->cend())
      {
        iptvrecording.strChannelName = channel_i->strChannelName;
        iptvrecording.iChannelUid = channel_i->iUniqueId;
      } else
      {
        iptvrecording.iChannelUid = PVR_CHANNEL_INVALID_UID;
      }
      iptvrecording.startTime = startTime;
      iptvrecording.strPlotOutline = record.get("event", "").get("description", "").asString();
      iptvrecording.duration = duration;
      iptvrecording.bRadio = channel_i != channels->cend() && channel_i->bIsRadio;
      iptvrecording.strChannelId = str_ch_id;
      iptvrecording.strEventId = record["event"].isObject() ? record["event"].get("eventId", "").asString() : std::string();
      iptvrecording.strRuleId = record["ruleId"].isNumeric() ? std::to_string(record["ruleId"].asInt64()) : std::string();
      const std::string expires = record.get("expires", "").asString();
      iptvrecording.expiresAt = expires.empty() ? 0 : ParseDateTime(expires + " 23:59");
      iptvrecording.bIsDrm = record.get("drm", 0).asInt() != 0;
      iptvrecording.bIsLocked = locked != "none";
      iptvrecording.iLifeTime = (ParseDateTime(record.get("expires", "").asString() + "00:00") - now) / 86400;
      iptvrecording.strDirectory = std::move(directory);
      iptvrecording.bIsPinLocked = locked == "pin";

      kodi::Log(ADDON_LOG_DEBUG, "Loading recording '%s'", iptvrecording.strTitle.c_str());

      new_recordings->push_back(iptvrecording);
    }
    else
    {
      iptvtimer.iClientIndex = record.get("id", 0).asInt();
      if (channel_i != channels->cend())
      {
        iptvtimer.iClientChannelUid = channel_i->iUniqueId;
      }
      iptvtimer.startTime = ParseDateTime(record.get("startTime", "").asString());
      iptvtimer.endTime = iptvtimer.startTime + record.get("duration", 0).asInt();

      if (startTime < now && (startTime + duration) >= now)
      {
        iptvtimer.state = PVR_TIMER_STATE_RECORDING;
      }
      else
      {
        iptvtimer.state = PVR_TIMER_STATE_SCHEDULED;
      }
      iptvtimer.strTitle = std::move(title);
      iptvtimer.iLifeTime = (ParseDateTime(record.get("expires", "").asString() + "00:00") - now) / 86400;
      iptvtimer.strDirectory = std::move(directory);

      kodi::Log(ADDON_LOG_DEBUG, "Loading timer '%s'", iptvtimer.strTitle.c_str());

      new_timers->push_back(iptvtimer);
    }

  }

  bool changed_r = new_recordings->size() != recordings->size();
  for (size_t i = 0; !changed_r && i < new_recordings->size(); ++i)
  {
    const auto & old_rec = (*recordings)[i];
    const auto & new_rec = (*new_recordings)[i];
    if (new_rec.strRecordId != old_rec.strRecordId)
    {
      changed_r = true;
      break;
    }
  }
  bool changed_t = new_timers->size() != timers->size();
  for (size_t i = 0; !changed_t && i < new_timers->size(); ++i)
  {
    const auto & old_timer = (*timers)[i];
    const auto & new_timer = (*new_timers)[i];
    if (new_timer.iClientIndex != old_timer.iClientIndex)
    {
      changed_t = true;
      break;
    }
  }
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    if (changed_r)
    {
      m_recordings = std::move(new_recordings);
      TriggerRecordingUpdate();
    }

    if (changed_t)
    {
      m_timers = std::move(new_timers);
      TriggerTimerUpdate();
    }
    m_recordingAvailableDuration = available_duration;
    m_recordingRecordedDuration = recorded_duration;
  }

  if (NasEnabled())
  {
    m_nas->Store().PruneHandled(cloud_ids);
    AutoSaveCloud();
    ClearCloudCopies();
  }

  return true;
}

void Data::ClearCloudCopies()
{
  if (!m_nasDeleteCloud)
    return;
  decltype (m_recordings) recordings;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    recordings = m_recordings;
  }
  static const int MAX_AT_ONCE = 20; // the rest follows with the next refresh
  int deleted = 0;
  for (const auto & rec : *recordings)
  {
    if (deleted >= MAX_AT_ONCE)
      break;
    if (!m_nas->Store().IsCopyFinished(rec.strRecordId))
      continue;
    if (!m_manager.deleteRecord(rec.strRecordId))
    {
      kodi::Log(ADDON_LOG_WARNING, "NAS: cannot delete the cloud recording %s '%s', trying again later", rec.strRecordId.c_str(), rec.strTitle.c_str());
      break;
    }
    kodi::Log(ADDON_LOG_INFO, "NAS: cloud recording %s '%s' deleted, its copy is on the NAS", rec.strRecordId.c_str(), rec.strTitle.c_str());
    ++deleted;
  }
}

int Data::PersistRefusal(const Recording & recording) const
{
  if (recording.bIsDrm || recording.bIsLocked)
    return STR_CANNOT_SAVE;
  if (m_nas->Store().HasSource(recording.strRecordId))
    return STR_ALREADY_QUEUED;
  return 0;
}

int Data::QueuePersist(const Recording & recording, const std::string & target)
{
  if (const int refusal = PersistRefusal(recording))
    return refusal;

  NasTimer job;
  job.recordId = recording.strRecordId;
  job.eventId = recording.strEventId;
  job.target = NasIsTarget(target) ? target : std::string();
  job.showName = NasShowName(recording.strTitle);
  job.title = recording.strTitle;
  job.plot = recording.strPlotOutline;
  job.channelId = recording.strChannelId;
  job.channelName = recording.strChannelName;
  job.channelUid = recording.iChannelUid;
  job.start = recording.startTime;
  job.end = recording.startTime + recording.duration;
  job.availableTo = recording.expiresAt; // the cloud copy is gone after that, no point in retrying
  job.padAfter = 0;
  m_nas->Store().AddTimer(std::move(job));
  m_nas->Store().MarkHandled(recording.strRecordId);
  kodi::Log(ADDON_LOG_INFO, "NAS: queued cloud recording %s '%s' (%s)", recording.strRecordId.c_str(), recording.strTitle.c_str()
      , target.empty() ? "target guessed later" : target.c_str());
  return 0;
}

bool Data::FetchMeta(const std::string & eventId, const std::string & title, NasMeta & meta)
{
  if (eventId.empty())
    return false;
  std::string response, error;
  if (!m_manager.getEventDetail(eventId, response, error))
  {
    kodi::Log(ADDON_LOG_WARNING, "NAS: no details for event %s: %s", eventId.c_str(), error.c_str());
    return false;
  }
  return NasParseEpgEvent(response, title, meta);
}

std::string Data::ChooseTarget(const std::string & show, const std::string & guess)
{
  static const char * const targets[] = {NAS_TARGET_MOVIE_KIDS, NAS_TARGET_MOVIE_GROWNUPS, NAS_TARGET_SHOW_KIDS, NAS_TARGET_SHOW_GROWNUPS, NAS_TARGET_RECORDINGS};
  static const int labels[] = {STR_TARGET_MOVIE_KIDS, STR_TARGET_MOVIE_GROWNUPS, STR_TARGET_SHOW_KIDS, STR_TARGET_SHOW_GROWNUPS, STR_TARGET_RECORDINGS};
  std::vector<std::string> entries;
  int selected = 4;
  for (size_t i = 0; i < 5; ++i)
  {
    entries.push_back(kodi::addon::GetLocalizedString(labels[i]));
    if (guess == targets[i])
      selected = static_cast<int>(i);
  }
  const int choice = kodi::gui::dialogs::Select::Show(kodi::addon::GetLocalizedString(STR_TARGET_HEADING) + ": " + show, entries, selected);
  return choice >= 0 && choice < 5 ? targets[choice] : std::string();
}

PVR_ERROR Data::FileNasRecording(int id)
{
  NasRecording rec;
  if (!m_nas->Store().GetRecording(id, rec))
    return PVR_ERROR_INVALID_PARAMETERS;

  // the cloud recording this is a copy of knows the event and the channel (a copy made before 21.99.2 does not)
  if (!rec.sourceId.empty())
  {
    decltype (m_recordings) recordings;
    {
      std::lock_guard<std::mutex> critical(m_mutex);
      recordings = m_recordings;
    }
    const auto cloud = std::find_if(recordings->cbegin(), recordings->cend(), [&rec] (const Recording & r) { return r.strRecordId == rec.sourceId; });
    if (cloud != recordings->cend())
    {
      if (rec.eventId.empty())
        rec.eventId = cloud->strEventId;
      if (rec.channelId.empty())
        rec.channelId = cloud->strChannelId;
    }
  }
  if (rec.showName.empty())
    rec.showName = NasShowName(rec.title);
  if (!rec.meta.valid)
    FetchMeta(rec.eventId, rec.title, rec.meta);

  const std::string target = ChooseTarget(rec.showName, NasGuessTarget(rec.meta, rec.channelId));
  if (target.empty())
    return PVR_ERROR_NO_ERROR; // cancelled

  std::string error;
  if (!m_nas->FileRecording(rec, target, error))
  {
    kodi::Log(ADDON_LOG_WARNING, "NAS: cannot file '%s': %s", rec.title.c_str(), error.c_str());
    kodi::QueueNotification(QUEUE_WARNING, rec.title, kodi::addon::GetLocalizedString(STR_CANNOT_FILE));
    return PVR_ERROR_NO_ERROR;
  }
  kodi::QueueNotification(QUEUE_INFO, rec.title, kodi::addon::GetLocalizedString(STR_HANDED_OVER));
  return PVR_ERROR_NO_ERROR;
}

void Data::AutoSaveCloud()
{
  if (!NasEnabled() || m_nasAutoSaveDays <= 0)
    return;

  decltype (m_recordings) recordings;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    recordings = m_recordings; // finished cloud recordings only (the unfinished ones are timers)
  }
  std::vector<CloudRecordInfo> infos;
  for (const auto & rec : *recordings)
  {
    CloudRecordInfo info;
    info.id = rec.strRecordId;
    info.start = rec.startTime;
    info.expires = rec.expiresAt;
    info.finished = true;
    info.drm = rec.bIsDrm;
    info.locked = rec.bIsLocked;
    infos.push_back(std::move(info));
  }
  const auto ids = NasPickAutoSave(infos, time(nullptr), m_nasAutoSaveDays, [this](const std::string & id) {
    return m_nas->Store().IsHandled(id) || m_nas->Store().HasSource(id);
  });

  int queued = 0;
  for (const auto & id : ids)
  {
    const auto rec_i = std::find_if(recordings->cbegin(), recordings->cend(), [&id] (const Recording & r) { return r.strRecordId == id; });
    if (rec_i != recordings->cend() && QueuePersist(*rec_i, std::string()) == 0)
      ++queued;
  }
  if (queued > 0)
  {
    kodi::Log(ADDON_LOG_INFO, "NAS: auto-save queued %d cloud recordings that expire within %d days", queued, m_nasAutoSaveDays);
    kodi::QueueNotification(QUEUE_INFO, kodi::addon::GetLocalizedString(STR_NAS_DIRECTORY)
        , std::to_string(queued) + " " + kodi::addon::GetLocalizedString(STR_QUEUED));
    m_nas->Wake();
    TriggerTimerUpdate();
  }
}

PVR_ERROR Data::CallRecordingMenuHook(const kodi::addon::PVRMenuhook& menuhook, const kodi::addon::PVRRecording& item)
{
  if (!NasEnabled())
    return PVR_ERROR_NO_ERROR;

  const std::string recordingId = item.GetRecordingId();
  const bool isNas = recordingId.compare(0, sizeof(NAS_RECORDING_PREFIX) - 1, NAS_RECORDING_PREFIX) == 0;
  if (menuhook.GetHookId() == MENUHOOK_FILE)
  {
    if (!isNas)
    {
      kodi::QueueNotification(QUEUE_INFO, item.GetTitle(), kodi::addon::GetLocalizedString(STR_ONLY_NAS));
      return PVR_ERROR_NO_ERROR;
    }
    return FileNasRecording(std::atoi(recordingId.c_str() + sizeof(NAS_RECORDING_PREFIX) - 1));
  }
  if (isNas)
  {
    kodi::QueueNotification(QUEUE_INFO, item.GetTitle(), kodi::addon::GetLocalizedString(STR_IS_NAS));
    return PVR_ERROR_NO_ERROR;
  }

  decltype (m_recordings) recordings;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    recordings = m_recordings;
  }
  const auto rec_i = std::find_if(recordings->cbegin(), recordings->cend(), [&recordingId] (const Recording & r) { return r.strRecordId == recordingId; });
  if (rec_i == recordings->cend())
    return PVR_ERROR_INVALID_PARAMETERS;
  const Recording & chosen = *rec_i;
  const std::string show = NasShowName(chosen.strTitle);

  if (menuhook.GetHookId() == MENUHOOK_SAVE_ONE)
  {
    if (const int refusal = PersistRefusal(chosen))
    {
      kodi::QueueNotification(QUEUE_WARNING, chosen.strTitle, kodi::addon::GetLocalizedString(refusal));
      return PVR_ERROR_NO_ERROR;
    }
  }

  // where the copy belongs: the user decides, with what the backend knows about the show as the suggestion
  NasMeta meta;
  FetchMeta(chosen.strEventId, chosen.strTitle, meta);
  const std::string target = ChooseTarget(show, NasGuessTarget(meta, chosen.strChannelId));
  if (target.empty())
    return PVR_ERROR_NO_ERROR; // cancelled

  int queued = 0;
  if (menuhook.GetHookId() == MENUHOOK_SAVE_ALL)
  {
    // the same show: the same recording rule, else the same show name (oldest first = earliest to expire)
    std::vector<const Recording *> same;
    for (const auto & rec : *recordings)
    {
      const bool sameShow = !chosen.strRuleId.empty() ? rec.strRuleId == chosen.strRuleId
        : rec.strRuleId.empty() && NasShowName(rec.strTitle) == show;
      if (sameShow)
        same.push_back(&rec);
    }
    std::sort(same.begin(), same.end(), [] (const Recording * a, const Recording * b) { return a->startTime < b->startTime; });
    for (const Recording * rec : same)
      if (QueuePersist(*rec, target) == 0)
        ++queued;
    if (queued > 0)
      kodi::QueueNotification(QUEUE_INFO, show, std::to_string(queued) + " " + kodi::addon::GetLocalizedString(STR_QUEUED));
    else
      kodi::QueueNotification(QUEUE_INFO, show, kodi::addon::GetLocalizedString(STR_NOTHING_NEW));
  }
  else
  {
    const int refused = QueuePersist(chosen, target);
    if (refused == 0)
    {
      ++queued;
      kodi::QueueNotification(QUEUE_INFO, chosen.strTitle, kodi::addon::GetLocalizedString(STR_SAVING));
    }
    else
      kodi::QueueNotification(QUEUE_WARNING, chosen.strTitle, kodi::addon::GetLocalizedString(refused));
  }
  if (queued > 0)
  {
    m_nas->Wake();
    TriggerTimerUpdate();
  }
  return PVR_ERROR_NO_ERROR;
}

bool Data::LoadPlayList(void)
{
  if (!KeepAlive())
    return false;

  Json::Value root;

  if (!m_manager.getPlaylist(m_streamQuality, m_useH265, m_useAdaptive, root))
  {
    kodi::Log(ADDON_LOG_INFO, "Cannot get/parse playlist.");
    return false;
  }

  /*
  std::string qualities = m_manager.getStreamQualities();
  kodi::Log(ADDON_LOG_DEBUG, "Stream qualities: %s", qualities.c_str());
  */

  //channels
  auto new_channels = std::make_shared<channel_container_t>();
  Json::Value channels = root["channels"];
  for (unsigned int i = 0; i < channels.size(); i++)
  {
    Json::Value channel = channels[i];
    const std::string locked = channel.get("locked", "none").asString();
    if (locked != "none")
    {
      if (!m_showLockedChannels || (m_showLockedOnlyPin && locked != "pin"))
      {
        kodi::Log(ADDON_LOG_INFO, "Skipping locked(%s) channel#%u %s", locked.c_str(), i + 1, channel.get("name", "").asString().c_str());
        continue;
      }
    }

    Channel iptvchan;

    iptvchan.strId = channel.get("id", "").asString();
    iptvchan.strChannelName = channel.get("name", "").asString();
    iptvchan.strGroupId = channel.get("group", "").asString();
    iptvchan.strStreamURL = channel.get("url", "").asString();
    iptvchan.strStreamType = channel.get("streamType", "").asString();
    iptvchan.bIsDrm = channel.get("drm", "0").asInt() != 0;
    iptvchan.iTimeshiftAfter = channel.get("timeshiftAfterEvent", 0).asInt();
    iptvchan.iUniqueId = i + 1;
    iptvchan.iChannelNumber = i + 1;
    kodi::Log(ADDON_LOG_DEBUG, "Channel#%d %s, URL: %s", iptvchan.iUniqueId, iptvchan.strChannelName.c_str(), iptvchan.strStreamURL.c_str());
    iptvchan.strIconPath = channel.get("logoUrl", "").asString();
    iptvchan.bIsRadio = channel.get("type", "").asString() != "tv";
    iptvchan.bIsPinLocked = locked == "pin";

    new_channels->push_back(iptvchan);
  }

  auto new_groups = std::make_shared<group_container_t>();
  Json::Value groups = root["groups"];
  for (const auto & group_id : groups.getMemberNames())
  {
    ChannelGroup group;
    group.bRadio = false; // currently there is no way to distinguish group types in the returned json
    group.strGroupId = group_id;
    group.strGroupName = groups[group_id].asString();
    for (const auto & channel : *new_channels)
    {
      if (channel.strGroupId == group_id && !channel.bIsRadio)
        group.members.push_back(channel.iUniqueId);
    }
    new_groups->push_back(std::move(group));
  }

  kodi::Log(ADDON_LOG_INFO, "Loaded %d channels.", new_channels->size());
  kodi::QueueFormattedNotification(QUEUE_INFO, "%s - %d channels loaded.", GetInstanceSettingString("kodi_addon_instance_name").c_str(), new_channels->size());

  {
    std::lock_guard<std::mutex> critical(m_mutex);
    m_channels = std::move(new_channels);
    m_groups = std::move(new_groups);
    m_bChannelsLoaded = true;
  }
  m_waitCond.notify_all();
  TriggerChannelUpdate();
  TriggerChannelGroupsUpdate();

  return true;
}

PVR_ERROR Data::GetChannelsAmount(int& amount)
{
  decltype (m_channels) channels;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    channels = m_channels;
  }

  amount = channels->size();
  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::GetChannels(bool radio, kodi::addon::PVRChannelsResultSet& results)
{
  kodi::Log(ADDON_LOG_DEBUG, "%s %s", __FUNCTION__, radio ? "radio" : "tv");
  WaitForChannels();

  decltype (m_channels) channels;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    channels = m_channels;
  }

  for (const auto & channel : *channels)
  {
    if (channel.bIsRadio == radio)
    {
      kodi::addon::PVRChannel kodiChannel;

      kodiChannel.SetUniqueId(channel.iUniqueId);
      kodiChannel.SetIsRadio(channel.bIsRadio);
      kodiChannel.SetChannelNumber(channel.iChannelNumber);
      kodiChannel.SetChannelName(channel.strChannelName);
      kodiChannel.SetEncryptionSystem(channel.iEncryptionSystem);
      kodiChannel.SetIconPath(channel.strIconPath);
      kodiChannel.SetIsHidden(false);

      results.Add(kodiChannel);
    }
  }

  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::GetChannelStreamProperties(const kodi::addon::PVRChannel& channel, std::vector<kodi::addon::PVRStreamProperty>& properties)
{
  std::string streamUrl, streamType;
  bool isDrm;
  PVR_ERROR ret = GetChannelStreamUrl(channel, streamUrl, streamType, isDrm);
  if (PVR_ERROR_NO_ERROR != ret)
    return ret;

  properties = StreamProperties(streamUrl, streamType, isDrm, true);
  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::GetSignalStatus(int channelUid, kodi::addon::PVRSignalStatus& signalStatus)
{
  signalStatus.SetAdapterName("sledovanitv.cz");
  signalStatus.SetAdapterStatus("OK");

  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::GetChannelStreamUrl(const kodi::addon::PVRChannel& channel, std::string & streamUrl, std::string & streamType, bool & isDrm)
{
  decltype (m_channels->cbegin()) channel_i;
  auto chan_getter = [this, &channel, &channel_i]() -> bool {
    decltype (m_channels) channels;
    {
      std::lock_guard<std::mutex> critical(m_mutex);
      channels = m_channels;
    }

    channel_i = std::find_if(channels->cbegin(), channels->cend(), [&channel] (const Channel & c) { return c.iUniqueId == channel.GetUniqueId(); });
    return channels->cend() != channel_i;
  };
  if (!chan_getter())
  {
    kodi::Log(ADDON_LOG_INFO, "%s can't find channel %d", __FUNCTION__, channel.GetUniqueId());
    return PVR_ERROR_INVALID_PARAMETERS;
  }

  bool unlocked_now = false;
  if (!PinCheckUnlock(channel_i->bIsPinLocked, unlocked_now))
    return PVR_ERROR_REJECTED;

  if (unlocked_now) {
    // reget the data
    if (!chan_getter())
      return PVR_ERROR_INVALID_PARAMETERS;
  }

  streamUrl = channel_i->strStreamURL;
  streamType = channel_i->strStreamType;
  isDrm = channel_i->bIsDrm;
  return PVR_ERROR_NO_ERROR;

}

PVR_ERROR Data::GetChannelGroupsAmount(int& amount)
{
  decltype (m_groups) groups;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    groups = m_groups;
  }
  amount = groups->size();
  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::GetChannelGroups(bool radio, kodi::addon::PVRChannelGroupsResultSet& results)
{
  kodi::Log(ADDON_LOG_DEBUG, "%s %s", __FUNCTION__, radio ? "radio" : "tv");
  WaitForChannels();

  decltype (m_groups) groups;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    groups = m_groups;
  }

  for (const auto & group : *groups)
  {
    if (group.bRadio == radio)
    {
      kodi::addon::PVRChannelGroup kodiGroup;

      kodiGroup.SetIsRadio(radio);
      kodiGroup.SetGroupName(group.strGroupName);

      results.Add(kodiGroup);
    }
  }

  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::GetChannelGroupMembers(const kodi::addon::PVRChannelGroup& group, kodi::addon::PVRChannelGroupMembersResultSet& results)
{
  kodi::Log(ADDON_LOG_DEBUG, "%s %s", __FUNCTION__, group.GetGroupName().c_str());
  WaitForChannels();

  decltype (m_groups) groups;
  decltype (m_channels) channels;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    groups = m_groups;
    channels = m_channels;
  }

  std::vector<kodi::addon::PVRChannelGroupMember> kodi_group_members;
  auto group_i = std::find_if(groups->cbegin(), groups->cend(), [&group] (ChannelGroup const & g) { return g.strGroupName == group.GetGroupName(); });
  if (group_i != groups->cend())
  {
    int order = 0;
    for (const auto & member : group_i->members)
    {
      if (member < 0 || member >= channels->size())
        continue;

      const Channel &channel = (*channels)[member];
      kodi::addon::PVRChannelGroupMember kodiGroupMember;

      kodiGroupMember.SetGroupName(group.GetGroupName());
      kodiGroupMember.SetChannelUniqueId(channel.iUniqueId);
      kodiGroupMember.SetChannelNumber(++order);

      kodi_group_members.push_back(std::move(kodiGroupMember));
    }
  }
  for (const auto & kodiGroupMember : kodi_group_members)
  {
    results.Add(kodiGroupMember);
  }

  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::GetEPGForChannel(int channelUid, time_t start, time_t end, kodi::addon::PVREPGTagsResultSet& results)
{
  kodi::Log(ADDON_LOG_DEBUG, "%s %i, from=%s to=%s", __FUNCTION__, channelUid, ApiManager::formatTime(start).c_str(), ApiManager::formatTime(end).c_str());
  std::lock_guard<std::mutex> critical(m_mutex);
  // Note: For future scheduled timers Kodi requests EPG (this function) with
  // start & end as given by the timer timespan. But we don't want to narrow
  // our EPG interval in such cases.
  m_epgMinTime = start < m_epgMinTime ? start : m_epgMinTime;
  m_epgMaxTime = end > m_epgMaxTime ? end : m_epgMaxTime;
  return PVR_ERROR_NO_ERROR;
}

static PVR_ERROR GetEPGData(const kodi::addon::PVREPGTag& tag
    , const channel_container_t * channels
    , const epg_container_t * epg
    , epg_entry_container_t::const_iterator & epg_i
    , bool * isChannelPinLocked = nullptr
    , bool * isChannelDrm = nullptr
    )
{
  auto channel_i = std::find_if(channels->cbegin(), channels->cend(), [tag] (const Channel & c) { return c.iUniqueId == tag.GetUniqueChannelId(); });
  if (channels->cend() == channel_i)
  {
    kodi::Log(ADDON_LOG_INFO, "%s can't find channel %d", __FUNCTION__, tag.GetUniqueChannelId());
    return PVR_ERROR_INVALID_PARAMETERS;
  }
  if (isChannelPinLocked)
    *isChannelPinLocked = channel_i->bIsPinLocked;
  if (isChannelDrm)
    *isChannelDrm = channel_i->bIsDrm;

  auto ch_epg_i = epg->find(channel_i->strId);

  if (epg->cend() == ch_epg_i || (epg_i = ch_epg_i->second.epg.find(tag.GetUniqueBroadcastId())) == ch_epg_i->second.epg.cend())
  {
    kodi::Log(ADDON_LOG_INFO, "%s can't find EPG data for channel %s, time %d", __FUNCTION__, channel_i->strId.c_str(), tag.GetUniqueBroadcastId());
    return PVR_ERROR_INVALID_PARAMETERS;
  }
  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::IsEPGTagPlayable(const kodi::addon::PVREPGTag& tag, bool& isPlayable)
{
  decltype (m_channels) channels;
  decltype (m_epg) epg;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    channels = m_channels;
    epg = m_epg;
  }

  epg_entry_container_t::const_iterator epg_i;
  PVR_ERROR ret = GetEPGData(tag, channels.get(), epg.get(), epg_i);
  if (PVR_ERROR_NO_ERROR != ret)
    return ret;

  isPlayable = epg_i->second.availableTimeshift && tag.GetStartTime() < time(nullptr);
  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::IsEPGTagRecordable(const kodi::addon::PVREPGTag& tag, bool& isRecordable)
{
  decltype (m_channels) channels;
  decltype (m_epg) epg;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    channels = m_channels;
    epg = m_epg;
  }

  bool isPinLocked = false, isDrm = false;
  epg_entry_container_t::const_iterator epg_i;
  PVR_ERROR ret = GetEPGData(tag, channels.get(), epg.get(), epg_i, &isPinLocked, &isDrm);
  if (PVR_ERROR_NO_ERROR != ret)
    return ret;

  const time_t now = time(nullptr);
  const EpgEntry & entry = epg_i->second;
  if (NasEnabled() && m_nas->Store().HasEvent(entry.strEventId))
  {
    // already scheduled for / saved on the NAS: don't offer a second copy
    isRecordable = false;
    return PVR_ERROR_NO_ERROR;
  }
  const bool cloud = entry.availableTimeshift && !RecordingExists(entry.strRecordId) && tag.GetStartTime() < now;
  // the NAS also takes shows that have not started yet; the archive must keep them and the channel must not be DRM/PIN locked
  const bool nas = NasEnabled() && entry.availableTimeshift && !entry.strEventId.empty() && !isDrm && !isPinLocked
    && (entry.availableTo == 0 || now < entry.availableTo);
  isRecordable = cloud || nas;
  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::GetEPGTagStreamProperties(const kodi::addon::PVREPGTag& tag, std::vector<kodi::addon::PVRStreamProperty>& properties)
{
  std::string streamUrl, streamType;
  bool isDrm;
  PVR_ERROR ret = GetEPGStreamUrl(tag, streamUrl, streamType, isDrm);
  if (PVR_ERROR_NO_ERROR != ret)
    return ret;

  properties = StreamProperties(streamUrl, streamType, isDrm, false);
  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::GetEPGStreamUrl(const kodi::addon::PVREPGTag& tag, std::string & streamUrl, std::string & streamType, bool & isDrm)
{
  decltype (m_channels) channels;
  decltype (m_epg) epg;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    channels = m_channels;
    epg = m_epg;
  }

  bool isPinLocked;
  epg_entry_container_t::const_iterator epg_i;
  PVR_ERROR ret = GetEPGData(tag, channels.get(), epg.get(), epg_i, &isPinLocked, &isDrm);
  if (PVR_ERROR_NO_ERROR != ret)
    return ret;

  bool unlocked_now = false;
  if (!PinCheckUnlock(isPinLocked, unlocked_now))
    return PVR_ERROR_REJECTED;

  if (RecordingExists(epg_i->second.strRecordId))
    return GetRecordingStreamUrl(epg_i->second.strRecordId, streamUrl, streamType, isDrm);

  std::string channel_id;
  int duration;
  if (!m_manager.getTimeShiftInfo(epg_i->second.strEventId, streamUrl, channel_id, duration))
    return PVR_ERROR_INVALID_PARAMETERS;
  // get the stream type based on channel
  streamType = ChannelStreamType(channel_id);

  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::SetEPGMaxFutureDays(int iFutureDays)
{
  return SetEPGMaxDays(iFutureDays, -1);
}

PVR_ERROR Data::SetEPGMaxPastDays(int iPastDays)
{
  return SetEPGMaxDays(-1, iPastDays);
}

PVR_ERROR Data::SetEPGMaxDays(int iFutureDays, int iPastDays)
{
  kodi::Log(ADDON_LOG_DEBUG, "%s iFutureDays=%d, iPastDays=%d", __FUNCTION__, iFutureDays, iPastDays);
  time_t now = time(nullptr);
  std::lock_guard<std::mutex> critical(m_mutex);
  m_epgMaxFutureDays = (iFutureDays == -1 ? m_epgMaxFutureDays : iFutureDays);
  m_epgMaxPastDays = (iPastDays == -1 ? m_epgMaxPastDays : iPastDays);
  m_epgMinTime = now - m_epgMaxPastDays * 86400;
  m_epgMaxTime = now + m_epgMaxFutureDays * 86400;

  return PVR_ERROR_NO_ERROR;
}

int Data::ParseDateTime(std::string strDate)
{
  struct tm timeinfo;
  memset(&timeinfo, 0, sizeof(tm));

  sscanf(strDate.c_str(), "%04d-%02d-%02d %02d:%02d", &timeinfo.tm_year, &timeinfo.tm_mon, &timeinfo.tm_mday, &timeinfo.tm_hour, &timeinfo.tm_min);
  timeinfo.tm_sec = 0;

  timeinfo.tm_mon  -= 1;
  timeinfo.tm_year -= 1900;
  timeinfo.tm_isdst = -1;

  time_t t = mktime(&timeinfo);
  return t - DiffBetweenPragueAndLocalTime(&t);
}

PVR_ERROR Data::GetRecordingsAmount(bool deleted, int& amount)
{
  decltype (m_recordings) recordings;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    recordings = m_recordings;
  }
  amount = recordings->size();
  if (NasEnabled())
  {
    for (const auto & rec : m_nas->Store().Recordings())
      if (!rec.filed)
        ++amount;
  }
  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::GetRecordings(bool deleted, kodi::addon::PVRRecordingsResultSet& results)
{
  decltype (m_recordings) recordings;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    recordings = m_recordings;
  }
  auto insert_lambda = [this, &results] (const Recording & rec)
  {
    kodi::addon::PVRRecording kodiRecord;

    kodiRecord.SetRecordingId(rec.strRecordId);
    kodiRecord.SetTitle(rec.strTitle);
    kodiRecord.SetDirectory(rec.strDirectory);
    kodiRecord.SetChannelName(rec.strChannelName);
    kodiRecord.SetRecordingTime(rec.startTime);
    kodiRecord.SetPlotOutline(rec.strPlotOutline);
    // say so when a copy is on the NAS (the cloud one disappears when it expires)
    kodiRecord.SetPlot(NasEnabled() && m_nas->Store().HasSavedCopy(rec.strRecordId)
        ? "[" + kodi::addon::GetLocalizedString(STR_SAVED_MARK) + "] " + rec.strPlotOutline : rec.strPlotOutline);
    kodiRecord.SetDuration(rec.duration);
    kodiRecord.SetLifetime(rec.iLifeTime);
    kodiRecord.SetChannelUid(rec.iChannelUid);
    kodiRecord.SetChannelType(rec.bRadio ? PVR_RECORDING_CHANNEL_TYPE_RADIO : PVR_RECORDING_CHANNEL_TYPE_TV);

    results.Add(kodiRecord);
  };

  std::for_each(recordings->cbegin(), recordings->cend(), insert_lambda);

  if (NasEnabled())
  {
    for (const auto & rec : m_nas->Store().Recordings())
    {
      if (rec.filed)
        continue; // the filer moved it into the movies/series folders, the library lists it
      kodi::addon::PVRRecording kodiRecord;
      kodiRecord.SetRecordingId(NAS_RECORDING_PREFIX + std::to_string(rec.id));
      kodiRecord.SetTitle(rec.title);
      kodiRecord.SetDirectory(kodi::addon::GetLocalizedString(STR_NAS_DIRECTORY));
      kodiRecord.SetChannelName(rec.channelName);
      kodiRecord.SetRecordingTime(rec.start);
      kodiRecord.SetPlotOutline(rec.plot);
      kodiRecord.SetPlot(rec.plot);
      kodiRecord.SetDuration(rec.duration);
      kodiRecord.SetLifetime(0);
      kodiRecord.SetChannelUid(PVR_CHANNEL_INVALID_UID); // only the name is stored; a numeric uid would go stale with the channel list
      kodiRecord.SetChannelType(PVR_RECORDING_CHANNEL_TYPE_TV);
      results.Add(kodiRecord);
    }
  }

  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::GetRecordingStreamProperties(const kodi::addon::PVRRecording& recording, std::vector<kodi::addon::PVRStreamProperty>& properties)
{
  const std::string recordingId = recording.GetRecordingId();
  if (recordingId.compare(0, sizeof(NAS_RECORDING_PREFIX) - 1, NAS_RECORDING_PREFIX) == 0)
  {
    NasRecording nasRecording;
    if (!NasEnabled() || !m_nas->Store().GetRecording(std::atoi(recordingId.c_str() + sizeof(NAS_RECORDING_PREFIX) - 1), nasRecording))
      return PVR_ERROR_INVALID_PARAMETERS;
    // a plain file on the NAS: no inputstream add-on, Kodi's own player reads it
    properties.emplace_back(PVR_STREAM_PROPERTY_STREAMURL, nasRecording.path);
    const bool matroska = nasRecording.path.size() > 4 && nasRecording.path.compare(nasRecording.path.size() - 4, 4, ".mkv") == 0;
    properties.emplace_back(PVR_STREAM_PROPERTY_MIMETYPE, matroska ? "video/x-matroska" : "video/mp2t");
    return PVR_ERROR_NO_ERROR;
  }

  std::string streamUrl, streamType;
  bool isDrm;
  PVR_ERROR ret = GetRecordingStreamUrl(recording.GetRecordingId(), streamUrl, streamType, isDrm);
  if (PVR_ERROR_NO_ERROR != ret)
    return ret;

  properties = StreamProperties(streamUrl, streamType, isDrm, false);
  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::GetRecordingStreamUrl(const std::string & recording, std::string & streamUrl, std::string & streamType, bool & isDrm)
{
  decltype (m_recordings) recordings;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    recordings = m_recordings;
  }
  auto rec_i = std::find_if(recordings->cbegin(), recordings->cend(), [recording] (const Recording & r) { return recording == r.strRecordId; });
  if (recordings->cend() == rec_i)
    return PVR_ERROR_INVALID_PARAMETERS;

  bool unlocked_now = false;
  if (!PinCheckUnlock(rec_i->bIsPinLocked, unlocked_now))
    return PVR_ERROR_REJECTED;

  std::string channel_id;
  streamUrl = m_manager.getRecordingUrl(rec_i->strRecordId, channel_id, isDrm);
  // get the stream type based on channel
  streamType = ChannelStreamType(channel_id);
  return PVR_ERROR_NO_ERROR;
}

bool Data::RecordingExists(const std::string & recordId) const
{
  decltype (m_recordings) recordings;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    recordings = m_recordings;
  }
  return recordings->cend() != std::find_if(recordings->cbegin(), recordings->cend(), [&recordId] (const Recording & r) { return recordId == r.strRecordId; });
}

PVR_ERROR Data::GetTimerTypes(std::vector<kodi::addon::PVRTimerType>& types)
{
  kodi::Log(ADDON_LOG_DEBUG, "%s", __FUNCTION__);

  const bool nas = NasEnabled();
  // with the NAS on, the types get names that tell the two apart
  auto describe = [nas](kodi::addon::PVRTimerType & type, int stringId) {
    type.SetDescription(nas ? kodi::addon::GetLocalizedString(stringId) : std::string());
  };

  int id = 0;
  kodi::addon::PVRTimerType type;
  std::vector<kodi::addon::PVRTimerType> cloud;

  type.SetId(++id);
  type.SetAttributes(PVR_TIMER_TYPE_IS_MANUAL | PVR_TIMER_TYPE_SUPPORTS_CHANNELS | PVR_TIMER_TYPE_SUPPORTS_START_TIME);
  describe(type, STR_TYPE_CLOUD_MANUAL);
  kodi::Log(ADDON_LOG_DEBUG, "%s - id %i attributes: 0x%x", __FUNCTION__, id, type.GetAttributes());
  cloud.push_back(type);

  type.SetId(++id);
  type.SetAttributes(PVR_TIMER_TYPE_REQUIRES_EPG_TAG_ON_CREATE | PVR_TIMER_TYPE_SUPPORTS_CHANNELS | PVR_TIMER_TYPE_SUPPORTS_START_TIME);
  describe(type, STR_TYPE_CLOUD_ONCE);
  kodi::Log(ADDON_LOG_DEBUG, "%s - id %i attributes: 0x%x", __FUNCTION__, id, type.GetAttributes());
  cloud.push_back(type);

  type.SetId(++id);
  type.SetAttributes(PVR_TIMER_TYPE_IS_REPEATING | PVR_TIMER_TYPE_REQUIRES_EPG_TAG_ON_CREATE | PVR_TIMER_TYPE_SUPPORTS_CHANNELS | PVR_TIMER_TYPE_SUPPORTS_START_TIME);
  describe(type, STR_TYPE_CLOUD_REPEATING);
  kodi::Log(ADDON_LOG_DEBUG, "%s - id %i attributes: 0x%x", __FUNCTION__, id, type.GetAttributes());
  cloud.push_back(type);

  if (nas)
  {
    // One-time, EPG based (the same attributes as the cloud type 2). Kodi's "Record" button takes the FIRST client
    // type that fits, so the order here decides where plain "Record" goes.
    kodi::addon::PVRTimerType nasType;
    nasType.SetId(TIMER_TYPE_NAS);
    nasType.SetAttributes(PVR_TIMER_TYPE_REQUIRES_EPG_TAG_ON_CREATE | PVR_TIMER_TYPE_SUPPORTS_CHANNELS | PVR_TIMER_TYPE_SUPPORTS_START_TIME);
    nasType.SetDescription(kodi::addon::GetLocalizedString(STR_TYPE_NAS));
    kodi::Log(ADDON_LOG_DEBUG, "%s - id %u (NAS) attributes: 0x%x, %s by default", __FUNCTION__, TIMER_TYPE_NAS, nasType.GetAttributes(), m_nasDefault ? "used" : "not used");
    if (m_nasDefault)
      types.push_back(nasType);
    types.insert(types.end(), cloud.begin(), cloud.end());
    if (!m_nasDefault)
      types.push_back(nasType);
  }
  else
    types = std::move(cloud);

  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::GetTimersAmount(int& amount)
{
  decltype (m_timers) timers;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    timers = m_timers;
  }
  amount = timers->size();
  if (NasEnabled())
    amount += m_nas->Store().Timers().size();
  return PVR_ERROR_NO_ERROR;
}

int Data::ChannelUidOf(const std::string & channelId, int fallback) const
{
  // Kodi's channel uid is the position in the current channel list, so it can change; look the channel up by id
  if (!channelId.empty())
  {
    decltype (m_channels) channels;
    {
      std::lock_guard<std::mutex> critical(m_mutex);
      channels = m_channels;
    }
    const auto channel_i = std::find_if(channels->cbegin(), channels->cend(), [&channelId] (const Channel & c) { return c.strId == channelId; });
    if (channel_i != channels->cend())
      return channel_i->iUniqueId;
  }
  return fallback;
}


PVR_ERROR Data::GetTimers(kodi::addon::PVRTimersResultSet& results)
{
  decltype (m_timers) timers;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    timers = m_timers;
  }

  for (const auto & timer : *timers)
  {
    kodi::addon::PVRTimer kodiTimer;

    kodiTimer.SetClientIndex(timer.iClientIndex);
    kodiTimer.SetClientChannelUid(timer.iClientChannelUid);
    kodiTimer.SetStartTime(timer.startTime);
    kodiTimer.SetEndTime(timer.endTime);
    kodiTimer.SetState(timer.state);
    kodiTimer.SetTimerType(1); // Note: this must match some type from GetTimerTypes()
    kodiTimer.SetLifetime(timer.iLifeTime);
    kodiTimer.SetTitle(timer.strTitle);
    kodiTimer.SetSummary(timer.strSummary);
    kodiTimer.SetDirectory(timer.strDirectory);

    results.Add(kodiTimer);
  }

  if (NasEnabled())
  {
    for (const auto & nasTimer : m_nas->Store().Timers())
    {
      kodi::addon::PVRTimer kodiTimer;

      kodiTimer.SetClientIndex(NAS_TIMER_INDEX_BASE + nasTimer.id);
      kodiTimer.SetClientChannelUid(ChannelUidOf(nasTimer.channelId, nasTimer.channelUid));
      kodiTimer.SetStartTime(nasTimer.start);
      kodiTimer.SetEndTime(nasTimer.end);
      kodiTimer.SetState(nasTimer.state == NasTimer::RECORDING ? PVR_TIMER_STATE_RECORDING
          : nasTimer.state == NasTimer::FAILED ? PVR_TIMER_STATE_ERROR : PVR_TIMER_STATE_SCHEDULED);
      kodiTimer.SetTimerType(TIMER_TYPE_NAS);
      kodiTimer.SetTitle(nasTimer.title);
      kodiTimer.SetSummary(nasTimer.lastError.empty() ? nasTimer.plot : nasTimer.lastError);
      kodiTimer.SetEPGUid(nasTimer.broadcastId);

      results.Add(kodiTimer);
    }
  }

  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::AddNasTimer(const kodi::addon::PVRTimer& timer)
{
  if (!NasEnabled())
    return PVR_ERROR_REJECTED;

  decltype (m_channels) channels;
  decltype (m_epg) epg;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    channels = m_channels;
    epg = m_epg;
  }

  const auto channel_i = std::find_if(channels->cbegin(), channels->cend(), [&timer] (const Channel & ch) { return ch.iUniqueId == timer.GetClientChannelUid(); });
  if (channel_i == channels->cend())
  {
    kodi::Log(ADDON_LOG_ERROR, "%s - channel not found", __FUNCTION__);
    return PVR_ERROR_SERVER_ERROR;
  }
  const auto epg_channel_i = epg->find(channel_i->strId);
  if (epg_channel_i == epg->cend())
  {
    kodi::Log(ADDON_LOG_ERROR, "%s - epg channel not found", __FUNCTION__);
    return PVR_ERROR_SERVER_ERROR;
  }
  const auto epg_i = epg_channel_i->second.epg.find(timer.GetStartTime());
  if (epg_i == epg_channel_i->second.epg.cend())
  {
    kodi::Log(ADDON_LOG_ERROR, "%s - event not found", __FUNCTION__);
    return PVR_ERROR_SERVER_ERROR;
  }
  const EpgEntry & entry = epg_i->second;

  if (channel_i->bIsDrm)
  {
    kodi::QueueNotification(QUEUE_WARNING, entry.strTitle, kodi::addon::GetLocalizedString(STR_NAS_DRM));
    return PVR_ERROR_REJECTED;
  }
  if (channel_i->bIsPinLocked)
  {
    kodi::QueueNotification(QUEUE_WARNING, entry.strTitle, kodi::addon::GetLocalizedString(STR_NAS_LOCKED));
    return PVR_ERROR_REJECTED;
  }
  if (!entry.availableTimeshift || entry.strEventId.empty())
  {
    kodi::QueueNotification(QUEUE_WARNING, entry.strTitle, kodi::addon::GetLocalizedString(STR_NAS_NOT_IN_ARCHIVE));
    return PVR_ERROR_REJECTED;
  }
  if (m_nas->Store().HasEvent(entry.strEventId))
    return PVR_ERROR_ALREADY_PRESENT;

  NasTimer nasTimer;
  nasTimer.eventId = entry.strEventId;
  nasTimer.channelId = channel_i->strId;
  nasTimer.channelName = channel_i->strChannelName;
  nasTimer.channelUid = channel_i->iUniqueId;
  nasTimer.broadcastId = entry.iBroadcastId;
  nasTimer.title = entry.strTitle;
  nasTimer.plot = entry.strPlot;
  nasTimer.start = entry.startTime;
  nasTimer.end = entry.endTime;
  nasTimer.availableTo = entry.availableTo;
  nasTimer.padAfter = channel_i->iTimeshiftAfter;
  const int id = m_nas->Store().AddTimer(std::move(nasTimer));
  kodi::Log(ADDON_LOG_INFO, "NAS timer %d added: %s on %s, %s", id, entry.strTitle.c_str(), channel_i->strChannelName.c_str(), ApiManager::formatTime(entry.startTime).c_str());
  m_nas->Wake();
  TriggerTimerUpdate();
  return PVR_ERROR_NO_ERROR;
}

PVR_ERROR Data::AddTimer(const kodi::addon::PVRTimer& timer)
{
  if (timer.GetTimerType() == TIMER_TYPE_NAS)
    return AddNasTimer(timer);

  decltype (m_channels) channels;
  decltype (m_epg) epg;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    channels = m_channels;
    epg = m_epg;
  }

  const auto channel_i = std::find_if(channels->cbegin(), channels->cend(), [&timer] (const Channel & ch) { return ch.iUniqueId == timer.GetClientChannelUid(); });
  if (channel_i == channels->cend())
  {
    kodi::Log(ADDON_LOG_ERROR, "%s - channel not found", __FUNCTION__);
    return PVR_ERROR_SERVER_ERROR;
  }
  const auto epg_channel_i = epg->find(channel_i->strId);
  if (epg_channel_i == epg->cend())
  {
    kodi::Log(ADDON_LOG_ERROR, "%s - epg channel not found", __FUNCTION__);
    return PVR_ERROR_SERVER_ERROR;
  }

  const auto epg_i = epg_channel_i->second.epg.find(timer.GetStartTime());
  if (epg_i == epg_channel_i->second.epg.cend())
  {
    kodi::Log(ADDON_LOG_ERROR, "%s - event not found", __FUNCTION__);
    return PVR_ERROR_SERVER_ERROR;
  }

  const EpgEntry & epg_entry = epg_i->second;
  std::string record_id;
  if (m_manager.addTimer(epg_entry.strEventId, record_id))
  {
    // update the record_id into EPG
    // Note: the m_epg/epg is read-only, so the keys must exist
    auto epg_copy = std::make_shared<epg_container_t>(*epg);
    (*epg_copy)[channel_i->strId].epg[timer.GetStartTime()].strRecordId = record_id;
    {
      std::lock_guard<std::mutex> critical(m_mutex);
      m_epg = epg_copy;
    }
    SetLoadRecordings();
    return PVR_ERROR_NO_ERROR;
  }
  return PVR_ERROR_SERVER_ERROR;
}

PVR_ERROR Data::DeleteRecording(const kodi::addon::PVRRecording& recording)
{
  const std::string recordingId = recording.GetRecordingId();
  if (recordingId.compare(0, sizeof(NAS_RECORDING_PREFIX) - 1, NAS_RECORDING_PREFIX) == 0)
  {
    if (NasEnabled() && m_nas->DeleteRecording(std::atoi(recordingId.c_str() + sizeof(NAS_RECORDING_PREFIX) - 1)))
    {
      TriggerRecordingUpdate();
      return PVR_ERROR_NO_ERROR;
    }
    return PVR_ERROR_SERVER_ERROR;
  }
  if (m_manager.deleteRecord(recording.GetRecordingId()))
  {
    SetLoadRecordings();
    return PVR_ERROR_NO_ERROR;
  }
  return PVR_ERROR_SERVER_ERROR;
}

PVR_ERROR Data::DeleteTimer(const kodi::addon::PVRTimer& timer, bool forceDelete)
{
  if (timer.GetClientIndex() >= NAS_TIMER_INDEX_BASE)
  {
    if (NasEnabled() && m_nas->DeleteTimer(static_cast<int>(timer.GetClientIndex() - NAS_TIMER_INDEX_BASE)))
    {
      TriggerTimerUpdate();
      return PVR_ERROR_NO_ERROR;
    }
    return PVR_ERROR_SERVER_ERROR;
  }
  if (m_manager.deleteRecord(std::to_string((timer.GetClientIndex()))))
  {
    SetLoadRecordings();
    return PVR_ERROR_NO_ERROR;
  }
  return PVR_ERROR_SERVER_ERROR;
}

PVR_ERROR Data::GetDriveSpace(uint64_t& total, uint64_t& used)
{
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    total = m_recordingAvailableDuration;
    used = m_recordingRecordedDuration;
  }
  return PVR_ERROR_NO_ERROR;
}

bool Data::LoggedIn() const
{
  return m_manager.loggedIn();
}

std::vector<kodi::addon::PVRStreamProperty> Data::StreamProperties(const std::string & url, const std::string & streamType, bool isDrm, bool isLive) const
{
  static const std::set<std::string> ADAPTIVE_TYPES = {"mpd", "ism", "hls"};

  std::vector<kodi::addon::PVRStreamProperty> properties;
  properties.emplace_back(PVR_STREAM_PROPERTY_STREAMURL, url);
  if (m_useAdaptive && 0 < ADAPTIVE_TYPES.count(streamType))
  {
    properties.emplace_back(PVR_STREAM_PROPERTY_INPUTSTREAM, "inputstream.adaptive");
    properties.emplace_back("inputstream.adaptive.live_delay", "30");
    // One quality for the whole playback. The playlists carry no CODECS, and after a change of quality
    // inputstream.adaptive 21.5 announces H.264 to Kodi although the stream is H.265: the picture freezes for good.
    properties.emplace_back("inputstream.adaptive.stream_selection_type", "fixed-res");
    if (isDrm)
    {
      decltype (m_drmCertificate) certificate;
      decltype (m_drmLicenseUrl) licenseUrl;
      {
        std::lock_guard<std::mutex> critical(m_mutex);
        certificate = m_drmCertificate;
        licenseUrl = m_drmLicenseUrl;
      }
      properties.emplace_back("inputstream.adaptive.license_type", "com.widevine.alpha");
      properties.emplace_back("inputstream.adaptive.server_certificate", *certificate);
      std::string license_url{*licenseUrl};
      license_url += ApiManager::urlEncode(base64::to_base64(url));
      properties.emplace_back("inputstream.adaptive.license_key", license_url);
    }
  }
  if (isLive)
    properties.emplace_back(PVR_STREAM_PROPERTY_ISREALTIMESTREAM, "true");
  return properties;
}

std::string Data::ChannelsList() const
{
  decltype (m_channels) channels;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    channels = m_channels;
  }
  std::ostringstream os;
  bool first = true;
  std::for_each(channels->cbegin(), channels->cend(), [&os, &first] (channel_container_t::const_reference chan)
      {
        if (first)
          first = false;
        else
          os << ",";
        os << chan.strId;
      });
  return os.str();
}

std::string Data::ChannelStreamType(const std::string & channelId) const
{
  decltype (m_channels) channels;
  {
    std::lock_guard<std::mutex> critical(m_mutex);
    channels = m_channels;
  }

  std::string stream_type = "unknown";
  auto channel_i = std::find_if(channels->cbegin(), channels->cend(), [&channelId] (const Channel & c) { return c.strId == channelId; });
  if (channels->cend() == channel_i)
    kodi::Log(ADDON_LOG_INFO, "%s can't find channel %s", __FUNCTION__, channelId.c_str());
  else
    stream_type = channel_i->strStreamType;
  return stream_type;
}

bool Data::PinCheckUnlock(bool isPinLocked, bool & unlockedNow)
{
  unlockedNow = false;
  if (!isPinLocked)
    return true;

  if (!m_manager.pinUnlocked())
  {
    std::string pin;
    if (kodi::gui::dialogs::Numeric::ShowAndGetNumber(pin, kodi::addon::GetLocalizedString(30202)))
    {
      if (!m_manager.pinUnlock(pin))
      {
        kodi::Log(ADDON_LOG_ERROR, "PIN-unlocking failed");
        return false;
      }
      unlockedNow = true;
      SetLoadPlaylist();
      WaitForChannels();
    } else
    {
      kodi::Log(ADDON_LOG_ERROR, "PIN-entering cancelled");
      return false;
    }
  }
  // unlocking can lead to unlock of recordings
  SetLoadRecordings();
  return true;
}

} // namespace sledovanitvcz
