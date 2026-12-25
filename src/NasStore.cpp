/*
 *  This Program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 */

#include "NasStore.h"

#include <algorithm>
#include <cctype>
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

Json::Value ToJson(const NasMeta& m)
{
  Json::Value v;
  v["valid"] = m.valid;
  v["rule"] = m.rule;
  v["year"] = m.year;
  v["genres"] = Json::Value(Json::arrayValue);
  for (const auto& g : m.genres)
    v["genres"].append(g);
  v["seriesTitle"] = m.seriesTitle;
  v["series"] = m.series;
  v["seriesYear"] = m.seriesYear;
  v["season"] = m.season;
  v["episode"] = m.episode;
  v["description"] = m.description;
  v["posterUrl"] = m.posterUrl;
  return v;
}

NasMeta MetaFromJson(const Json::Value& v)
{
  NasMeta m;
  m.valid = v.get("valid", false).asBool();
  m.rule = v.get("rule", "").asString();
  m.year = v.get("year", 0).asInt();
  for (const auto& g : v["genres"])
    m.genres.push_back(g.asString());
  m.seriesTitle = v.get("seriesTitle", "").asString();
  m.series = v.get("series", "").asString();
  m.seriesYear = v.get("seriesYear", 0).asInt();
  m.season = v.get("season", 0).asInt();
  m.episode = v.get("episode", 0).asInt();
  m.description = v.get("description", "").asString();
  m.posterUrl = v.get("posterUrl", "").asString();
  return m;
}

Json::Value ToJson(const NasTimer& t)
{
  Json::Value v;
  v["id"] = t.id;
  v["eventId"] = t.eventId;
  v["recordId"] = t.recordId;
  v["showName"] = t.showName;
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
  v["target"] = t.target;
  v["meta"] = ToJson(t.meta);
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
  t.recordId = v.get("recordId", "").asString();
  t.showName = v.get("showName", "").asString();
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
  t.target = v.get("target", "").asString();
  t.meta = MetaFromJson(v["meta"]);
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
  v["sourceId"] = r.sourceId;
  v["showName"] = r.showName;
  v["channelId"] = r.channelId;
  v["meta"] = ToJson(r.meta);
  v["filed"] = r.filed;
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
  r.sourceId = v.get("sourceId", "").asString();
  r.showName = v.get("showName", "").asString();
  r.channelId = v.get("channelId", "").asString();
  r.meta = MetaFromJson(v["meta"]);
  r.filed = v.get("filed", false).asBool();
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
  root["handled"] = Json::Value(Json::arrayValue);
  for (const auto& id : m_handled)
    root["handled"].append(id);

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
  std::set<std::string> handled;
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

  for (const auto& v : root["handled"])
    handled.insert(v.asString());

  std::lock_guard<std::mutex> lock(m_mutex);
  m_timers = std::move(timers);
  m_recordings = std::move(recordings);
  m_handled = std::move(handled);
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

bool NasStore::UpdateRecording(const NasRecording& recording)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  auto it = std::find_if(m_recordings.begin(), m_recordings.end(), [&](const NasRecording& r) { return r.id == recording.id; });
  if (it == m_recordings.end())
    return false;
  *it = recording;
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

bool NasStore::HasSource(const std::string& recordId) const
{
  if (recordId.empty())
    return false;
  std::lock_guard<std::mutex> lock(m_mutex);
  return std::any_of(m_timers.begin(), m_timers.end(), [&](const NasTimer& t) { return t.recordId == recordId; }) ||
         std::any_of(m_recordings.begin(), m_recordings.end(), [&](const NasRecording& r) { return r.sourceId == recordId; });
}

bool NasStore::HasSavedCopy(const std::string& recordId) const
{
  if (recordId.empty())
    return false;
  std::lock_guard<std::mutex> lock(m_mutex);
  return std::any_of(m_recordings.begin(), m_recordings.end(), [&](const NasRecording& r) { return r.sourceId == recordId; });
}

bool NasStore::IsCopyFinished(const std::string& recordId) const
{
  if (recordId.empty())
    return false;
  std::lock_guard<std::mutex> lock(m_mutex);
  // queued once more: the original is still needed
  if (std::any_of(m_timers.begin(), m_timers.end(), [&](const NasTimer& t) { return t.recordId == recordId; }))
    return false;
  return std::any_of(m_recordings.begin(), m_recordings.end(), [&](const NasRecording& r) {
    const bool remuxed = r.path.size() > 4 && r.path.compare(r.path.size() - 4, 4, ".mkv") == 0;
    return r.sourceId == recordId && (r.filed || remuxed);
  });
}

bool NasStore::IsHandled(const std::string& recordId) const
{
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_handled.count(recordId) > 0;
}

void NasStore::MarkHandled(const std::string& recordId)
{
  if (recordId.empty())
    return;
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_handled.insert(recordId).second)
    PersistLocked();
}

void NasStore::PruneHandled(const std::set<std::string>& existingCloudIds)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  bool changed = false;
  for (auto it = m_handled.begin(); it != m_handled.end();)
  {
    if (existingCloudIds.count(*it) == 0)
    {
      it = m_handled.erase(it);
      changed = true;
    }
    else
      ++it;
  }
  if (changed)
    PersistLocked();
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
  if (now < NasReadyAt(timer) + 3600)
    return now + NAS_RETRY_SOON_SECONDS;
  long wait = NAS_RETRY_LATER_SECONDS;
  for (int failed = 3; failed < timer.attempts && wait < NAS_RETRY_MAX_SECONDS; ++failed)
    wait *= 2;
  return now + std::min<long>(wait, NAS_RETRY_MAX_SECONDS);
}

bool NasIsWatchingWindow(int windowId)
{
  // WINDOW_FULLSCREEN_VIDEO, and the PVR's names for it (live TV, its channel preview)
  return windowId == 12005 || windowId == 10800 || windowId == 10802;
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

std::string NasShowName(const std::string& title)
{
  std::string name = title;
  const size_t slash = name.find(" / ");
  if (slash != std::string::npos)
    name.erase(slash);

  // " (1)", " (2001)" or " (S1E2): Episode 2" after the show name is an episode/part marker, not part of the name
  const size_t open = name.rfind(" (");
  if (open != std::string::npos)
  {
    auto digits = [&name](size_t& i) {
      size_t n = 0;
      while (i < name.size() && std::isdigit(static_cast<unsigned char>(name[i])))
        ++i, ++n;
      return n;
    };
    size_t i = open + 2;
    if (i < name.size() && name[i] == 'S')
      ++i;
    bool marker = digits(i) > 0;
    if (marker && i < name.size() && name[i] == 'E')
    {
      ++i;
      marker = digits(i) > 0;
    }
    if (marker && i < name.size() && name[i] == ')')
      name.erase(open);
  }
  while (!name.empty() && name.back() == ' ')
    name.pop_back();
  return name.empty() ? title : name;
}

std::vector<std::string> NasPickAutoSave(const std::vector<CloudRecordInfo>& records, time_t now, int days,
                                         const std::function<bool(const std::string&)>& handled)
{
  std::vector<const CloudRecordInfo*> picked;
  if (days > 0)
  {
    for (const auto& r : records)
    {
      if (!r.finished || r.drm || r.locked || r.expires == 0)
        continue;
      if (r.expires <= now || r.expires - now >= static_cast<time_t>(days) * 86400)
        continue; // already gone, or not yet near its end
      if (handled && handled(r.id))
        continue;
      picked.push_back(&r);
    }
  }
  std::sort(picked.begin(), picked.end(), [](const CloudRecordInfo* a, const CloudRecordInfo* b) { return a->start < b->start; });
  std::vector<std::string> ids;
  for (const auto* r : picked)
    ids.push_back(r->id);
  return ids;
}

// ---- filing a copy into the library -----------------------------------------------------------------------

bool NasIsTarget(const std::string& target)
{
  return target == NAS_TARGET_MOVIE_KIDS || target == NAS_TARGET_MOVIE_GROWNUPS || target == NAS_TARGET_SHOW_KIDS ||
         target == NAS_TARGET_SHOW_GROWNUPS || target == NAS_TARGET_RECORDINGS;
}

std::string NasTargetCategory(const std::string& target)
{
  if (target == NAS_TARGET_MOVIE_KIDS || target == NAS_TARGET_MOVIE_GROWNUPS)
    return "movie";
  if (target == NAS_TARGET_SHOW_KIDS || target == NAS_TARGET_SHOW_GROWNUPS)
    return "episode";
  return "recordings";
}

bool NasTargetKids(const std::string& target)
{
  return target == NAS_TARGET_MOVIE_KIDS || target == NAS_TARGET_SHOW_KIDS;
}

int NasParseSeason(const std::string& seriesTitle)
{
  static const std::string marker = ", Season ";
  const size_t at = seriesTitle.rfind(marker);
  if (at == std::string::npos)
    return 0;
  size_t i = at + marker.size();
  int season = 0;
  size_t digits = 0;
  while (i < seriesTitle.size() && std::isdigit(static_cast<unsigned char>(seriesTitle[i])) && digits < 3)
  {
    season = season * 10 + (seriesTitle[i] - '0');
    ++i;
    ++digits;
  }
  return i == seriesTitle.size() && digits > 0 ? season : 0;
}

bool NasParseEpisodeMarker(const std::string& title, int& season, int& episode)
{
  const size_t open = title.rfind(" (");
  if (open == std::string::npos)
    return false;
  size_t i = open + 2;
  auto number = [&](int& out) {
    size_t n = 0;
    out = 0;
    while (i < title.size() && std::isdigit(static_cast<unsigned char>(title[i])))
    {
      if (n < 5)
        out = out * 10 + (title[i] - '0');
      ++i;
      ++n;
    }
    return n;
  };

  int s = 0, e = 0;
  if (i < title.size() && title[i] == 'S')
  {
    ++i;
    const size_t n = number(s);
    if (n == 0 || n > 3 || i >= title.size() || title[i] != 'E')
      return false;
    ++i;
    const size_t m = number(e);
    if (m == 0 || m > 3 || i >= title.size() || title[i] != ')')
      return false;
    if (s == 0 || e == 0)
      return false;
    season = s;
    episode = e;
    return true;
  }
  const size_t n = number(e);
  if (n == 0 || n > 3 || i >= title.size() || title[i] != ')' || e == 0) // four digits are a year
    return false;
  season = 0;
  episode = e;
  return true;
}

bool NasParseEpgEvent(const std::string& json, const std::string& fallbackTitle, NasMeta& meta)
{
  Json::Value root;
  Json::CharReaderBuilder builder;
  std::string errors;
  std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
  if (!reader->parse(json.data(), json.data() + json.size(), &root, &errors) || !root.isObject() || !root["event"].isObject())
    return false;

  auto text = [](const Json::Value& v) { return v.isString() ? v.asString() : std::string(); };
  auto number = [](const Json::Value& v) { return v.isNumeric() ? v.asInt() : 0; };

  const Json::Value& event = root["event"];
  NasMeta m;
  m.valid = true;
  m.rule = text(event["rule"]);
  m.year = number(event["year"]);
  for (const auto& g : event["genres"])
    if (g.isObject() && g["name"].isString())
      m.genres.push_back(g["name"].asString());
  m.seriesTitle = text(event["seriesTitle"]);
  m.description = text(event["description"]);
  m.posterUrl = text(event["poster"]);
  const Json::Value& series = root["series"];
  if (series.isObject())
  {
    m.series = text(series["title"]);
    m.seriesYear = number(series["year"]);
  }

  // The episode number is only trusted where the title spells it out. The "episode" fields of the API restart at 1
  // for every season in the lists it returns, so they would file episodes under wrong numbers.
  int season = 0, episode = 0;
  if (!NasParseEpisodeMarker(text(event["title"]), season, episode))
    NasParseEpisodeMarker(fallbackTitle, season, episode);
  if (season == 0)
    season = NasParseSeason(m.seriesTitle);
  m.season = season;
  m.episode = episode;
  meta = std::move(m);
  return true;
}

std::string NasGuessTarget(const NasMeta& meta, const std::string& channelId)
{
  if (!meta.valid)
    return NAS_TARGET_RECORDINGS;

  const bool isShow = meta.rule == "series" || meta.rule == "tvshow";
  if (!isShow && meta.year == 0 && meta.genres.empty())
    return NAS_TARGET_RECORDINGS; // a talk show, the news, a break in the programme: no catalogue entry

  std::string channel;
  for (char c : channelId)
    channel += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  static const char* const kidsChannels[] = {"decko", "disney", "minimax", "nick", "jimjam", "cartoon", "duck", "boomerang", "junior", "kids"};
  bool kids = false;
  for (const char* k : kidsChannels)
    kids = kids || channel.find(k) != std::string::npos;
  // "Cartoon" alone is no sign: The Simpsons are cartoons
  for (const auto& g : meta.genres)
    kids = kids || g == "Family" || g == "Fairytale" || g == "Kids" || g == "Children";

  if (isShow)
    return kids ? NAS_TARGET_SHOW_KIDS : NAS_TARGET_SHOW_GROWNUPS;
  return kids ? NAS_TARGET_MOVIE_KIDS : NAS_TARGET_MOVIE_GROWNUPS;
}

std::string NasBuildJob(const NasRecording& r, const std::string& target, const std::string& mediaFile)
{
  Json::Value v;
  v["version"] = 1;
  v["file"] = mediaFile;
  v["target"] = target;
  v["category"] = NasTargetCategory(target);
  v["kids"] = NasTargetKids(target);
  v["title"] = r.title;
  v["showName"] = r.showName.empty() ? r.title : r.showName;
  v["plot"] = !r.meta.description.empty() ? r.meta.description : r.plot;
  v["channelId"] = r.channelId;
  v["channelName"] = r.channelName;
  v["start"] = ToJsonTime(r.start);
  v["startLocal"] = FormatLocal(r.start, "%Y-%m-%d %H:%M");
  v["duration"] = r.duration;
  v["eventId"] = r.eventId;
  v["recordId"] = r.sourceId;
  v["rule"] = r.meta.rule;
  v["year"] = r.meta.year;
  v["genres"] = Json::Value(Json::arrayValue);
  for (const auto& g : r.meta.genres)
    v["genres"].append(g);
  v["series"] = r.meta.series;
  v["seriesTitle"] = r.meta.seriesTitle;
  v["seriesYear"] = r.meta.seriesYear;
  v["season"] = r.meta.season;
  v["episode"] = r.meta.episode;
  v["posterUrl"] = r.meta.posterUrl;

  Json::StreamWriterBuilder builder;
  builder["indentation"] = "  ";
  builder["emitUTF8"] = true;
  return Json::writeString(builder, v);
}

} // namespace sledovanitvcz
