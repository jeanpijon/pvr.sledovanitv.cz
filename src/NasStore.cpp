/*
 *  This Program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 */

#include "NasStore.h"

#include <algorithm>
#include <memory>
#include <sstream>

#include <json/json.h>

#if defined(_WIN32)
# define NAS_LOCALTIME_R(src, dst) localtime_s(dst, src)
#else
# define NAS_LOCALTIME_R(src, dst) localtime_r(src, dst)
#endif

namespace sledovanitvcz
{

namespace
{

Json::Int64 ToJsonTime(time_t t) { return static_cast<Json::Int64>(t); }
time_t FromJsonTime(const Json::Value& v) { return static_cast<time_t>(v.asInt64()); }

Json::Value ToJson(const NasTimer& t)
{
  Json::Value v;
  v["id"] = t.id;
  v["eventId"] = t.eventId;
  v["channelId"] = t.channelId;
  v["channelName"] = t.channelName;
  v["channelUid"] = t.channelUid;
  v["broadcastId"] = t.broadcastId;
  v["title"] = t.title;
  v["plot"] = t.plot;
  v["start"] = ToJsonTime(t.start);
  v["end"] = ToJsonTime(t.end);
  v["availableTo"] = ToJsonTime(t.availableTo);
  v["padAfter"] = t.padAfter;
  v["state"] = static_cast<int>(t.state);
  v["attempts"] = t.attempts;
  v["nextTry"] = ToJsonTime(t.nextTry);
  v["lastError"] = t.lastError;
  return v;
}

NasTimer TimerFromJson(const Json::Value& v)
{
  NasTimer t;
  t.id = v.get("id", 0).asInt();
  t.eventId = v.get("eventId", "").asString();
  t.channelId = v.get("channelId", "").asString();
  t.channelName = v.get("channelName", "").asString();
  t.channelUid = v.get("channelUid", 0).asInt();
  t.broadcastId = v.get("broadcastId", 0).asUInt();
  t.title = v.get("title", "").asString();
  t.plot = v.get("plot", "").asString();
  t.start = FromJsonTime(v.get("start", 0));
  t.end = FromJsonTime(v.get("end", 0));
  t.availableTo = FromJsonTime(v.get("availableTo", 0));
  t.padAfter = v.get("padAfter", 0).asInt();
  const int state = v.get("state", 0).asInt();
  t.state = state == NasTimer::RECORDING ? NasTimer::RECORDING : state == NasTimer::FAILED ? NasTimer::FAILED : NasTimer::SCHEDULED;
  t.attempts = v.get("attempts", 0).asInt();
  t.nextTry = FromJsonTime(v.get("nextTry", 0));
  t.lastError = v.get("lastError", "").asString();
  return t;
}

Json::Value ToJson(const NasRecording& r)
{
  Json::Value v;
  v["id"] = r.id;
  v["eventId"] = r.eventId;
  v["title"] = r.title;
  v["plot"] = r.plot;
  v["channelName"] = r.channelName;
  v["channelUid"] = r.channelUid;
  v["start"] = ToJsonTime(r.start);
  v["duration"] = r.duration;
  v["path"] = r.path;
  return v;
}

NasRecording RecordingFromJson(const Json::Value& v)
{
  NasRecording r;
  r.id = v.get("id", 0).asInt();
  r.eventId = v.get("eventId", "").asString();
  r.title = v.get("title", "").asString();
  r.plot = v.get("plot", "").asString();
  r.channelName = v.get("channelName", "").asString();
  r.channelUid = v.get("channelUid", 0).asInt();
  r.start = FromJsonTime(v.get("start", 0));
  r.duration = v.get("duration", 0).asInt();
  r.path = v.get("path", "").asString();
  return r;
}

std::string XmlEscape(const std::string& s)
{
  std::string out;
  for (char c : s)
  {
    switch (c)
    {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&apos;"; break;
      default: out += c;
    }
  }
  return out;
}

std::string FormatLocal(time_t t, const char* format)
{
  struct tm tm;
  NAS_LOCALTIME_R(&t, &tm);
  char buf[64];
  const size_t n = std::strftime(buf, sizeof(buf), format, &tm);
  return std::string(buf, n);
}

} // namespace

// ---- NasStore -----------------------------------------------------------------------------------------------

NasStore::NasStore(PersistFn persist)
  : m_persist{std::move(persist)}
{
}

std::string NasStore::ToJsonLocked() const
{
  Json::Value root;
  root["version"] = 1;
  root["nextId"] = m_nextId;
  root["timers"] = Json::Value(Json::arrayValue);
  for (const auto& t : m_timers)
    root["timers"].append(sledovanitvcz::ToJson(t));
  root["recordings"] = Json::Value(Json::arrayValue);
  for (const auto& r : m_recordings)
    root["recordings"].append(sledovanitvcz::ToJson(r));

  Json::StreamWriterBuilder builder;
  builder["indentation"] = "  ";
  builder["emitUTF8"] = true;
  return Json::writeString(builder, root);
}

std::string NasStore::ToJson() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return ToJsonLocked();
}

void NasStore::PersistLocked()
{
  if (m_persist)
    m_persist(ToJsonLocked());
}

bool NasStore::Load(const std::string& json)
{
  Json::Value root;
  Json::CharReaderBuilder builder;
  std::string errors;
  std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
  if (!reader->parse(json.data(), json.data() + json.size(), &root, &errors) || !root.isObject())
    return false;

  std::vector<NasTimer> timers;
  std::vector<NasRecording> recordings;
  int maxId = 0;
  for (const auto& v : root["timers"])
  {
    timers.push_back(TimerFromJson(v));
    maxId = std::max(maxId, timers.back().id);
  }
  for (const auto& v : root["recordings"])
  {
    recordings.push_back(RecordingFromJson(v));
    maxId = std::max(maxId, recordings.back().id);
  }

  std::lock_guard<std::mutex> lock(m_mutex);
  m_timers = std::move(timers);
  m_recordings = std::move(recordings);
  m_nextId = std::max(root.get("nextId", 1).asInt(), maxId + 1);
  return true;
}

int NasStore::AddTimer(NasTimer timer)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  timer.id = m_nextId++;
  const int id = timer.id;
  m_timers.push_back(std::move(timer));
  PersistLocked();
  return id;
}

bool NasStore::UpdateTimer(const NasTimer& timer)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  auto it = std::find_if(m_timers.begin(), m_timers.end(), [&](const NasTimer& t) { return t.id == timer.id; });
  if (it == m_timers.end())
    return false;
  *it = timer;
  PersistLocked();
  return true;
}

bool NasStore::RemoveTimer(int id)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  auto it = std::find_if(m_timers.begin(), m_timers.end(), [&](const NasTimer& t) { return t.id == id; });
  if (it == m_timers.end())
    return false;
  m_timers.erase(it);
  PersistLocked();
  return true;
}

bool NasStore::GetTimer(int id, NasTimer& timer) const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  auto it = std::find_if(m_timers.begin(), m_timers.end(), [&](const NasTimer& t) { return t.id == id; });
  if (it == m_timers.end())
    return false;
  timer = *it;
  return true;
}

std::vector<NasTimer> NasStore::Timers() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_timers;
}

int NasStore::AddRecording(NasRecording recording)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  recording.id = m_nextId++;
  const int id = recording.id;
  m_recordings.push_back(std::move(recording));
  PersistLocked();
  return id;
}

bool NasStore::RemoveRecording(int id, NasRecording* removed)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  auto it = std::find_if(m_recordings.begin(), m_recordings.end(), [&](const NasRecording& r) { return r.id == id; });
  if (it == m_recordings.end())
    return false;
  if (removed)
    *removed = *it;
  m_recordings.erase(it);
  PersistLocked();
  return true;
}

bool NasStore::GetRecording(int id, NasRecording& recording) const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  auto it = std::find_if(m_recordings.begin(), m_recordings.end(), [&](const NasRecording& r) { return r.id == id; });
  if (it == m_recordings.end())
    return false;
  recording = *it;
  return true;
}

std::vector<NasRecording> NasStore::Recordings() const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_recordings;
}

bool NasStore::HasEvent(const std::string& eventId) const
{
  if (eventId.empty())
    return false;
  std::lock_guard<std::mutex> lock(m_mutex);
  return std::any_of(m_timers.begin(), m_timers.end(), [&](const NasTimer& t) { return t.eventId == eventId; }) ||
         std::any_of(m_recordings.begin(), m_recordings.end(), [&](const NasRecording& r) { return r.eventId == eventId; });
}

// ---- scheduling ---------------------------------------------------------------------------------------------

time_t NasReadyAt(const NasTimer& timer)
{
  return timer.end + timer.padAfter + NAS_SETTLE_SECONDS;
}

bool NasIsDue(const NasTimer& timer, time_t now)
{
  return timer.state == NasTimer::SCHEDULED && now >= std::max(NasReadyAt(timer), timer.nextTry);
}

bool NasIsExpired(const NasTimer& timer, time_t now)
{
  const time_t until = timer.availableTo > 0 ? timer.availableTo : timer.end + 6 * 86400;
  return now > until;
}

time_t NasNextTry(const NasTimer& timer, time_t now)
{
  return now + (now < NasReadyAt(timer) + 3600 ? NAS_RETRY_SOON_SECONDS : NAS_RETRY_LATER_SECONDS);
}

// ---- naming -------------------------------------------------------------------------------------------------

std::string NasSafeName(const std::string& title, size_t maxBytes)
{
  static const std::string forbidden = "/\\:*?\"<>|";
  std::string out;
  bool lastSpace = true; // swallows leading spaces
  for (unsigned char c : title)
  {
    if (c < 0x20 || c == 0x7f || forbidden.find(static_cast<char>(c)) != std::string::npos)
      c = ' ';
    if (c == ' ')
    {
      if (lastSpace)
        continue;
      lastSpace = true;
    }
    else
      lastSpace = false;
    out += static_cast<char>(c);
  }

  if (out.size() > maxBytes)
  {
    size_t cut = maxBytes;
    while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) // do not split a UTF-8 sequence
      --cut;
    out.resize(cut);
  }
  // no trailing space or dot (Windows/SMB), no leading dot (hidden)
  while (!out.empty() && (out.back() == ' ' || out.back() == '.'))
    out.pop_back();
  size_t lead = 0;
  while (lead < out.size() && (out[lead] == '.' || out[lead] == ' '))
    ++lead;
  out.erase(0, lead);
  return out.empty() ? "Recording" : out;
}

std::string NasFileBaseName(const std::string& title, time_t start, const std::string& channelName)
{
  std::string name = NasSafeName(title) + " - " + FormatLocal(start, "%Y-%m-%d %H.%M");
  const std::string channel = channelName.empty() ? std::string() : NasSafeName(channelName, 40);
  if (!channel.empty())
    name += " - " + channel;
  return name;
}

std::string NasBuildNfo(const NasRecording& r)
{
  std::ostringstream os;
  os << "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
     << "<episodedetails>\n"
     << "  <title>" << XmlEscape(r.title) << "</title>\n"
     << "  <plot>" << XmlEscape(r.plot) << "</plot>\n"
     << "  <aired>" << FormatLocal(r.start, "%Y-%m-%d") << "</aired>\n"
     << "  <studio>" << XmlEscape(r.channelName) << "</studio>\n"
     << "  <runtime>" << (r.duration + 30) / 60 << "</runtime>\n"
     << "</episodedetails>\n";
  return os.str();
}

} // namespace sledovanitvcz
