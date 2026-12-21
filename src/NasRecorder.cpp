/*
 *  This Program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 */

#include "NasRecorder.h"

#include <algorithm>
#include <chrono>
#include <ctime>

#include "Hls.h"
#include "kodi/General.h"
#include "kodi/Filesystem.h"
#include "kodi/AddonBase.h"

namespace sledovanitvcz
{

namespace
{

// localized strings (resources/language/*/strings.po)
const int STR_NAS_FINISHED = 30320; // "NAS recording finished"
const int STR_NAS_FAILED = 30321;   // "NAS recording failed"

//! Never log tokens: only scheme, host and path of a URL.
std::string WithoutQuery(const std::string& url)
{
  return url.substr(0, url.find('?'));
}

std::string WithSeparator(std::string dir)
{
  if (!dir.empty() && dir.back() != '/')
    dir += '/';
  return dir;
}

bool ReadAll(const std::string& url, std::string& out, size_t sizeHint = 0)
{
  kodi::vfs::CFile file;
  if (!file.OpenFile(url, ADDON_READ_NO_CACHE))
    return false;
  out.clear();
  if (sizeHint)
    out.reserve(sizeHint);
  char buffer[65536];
  for (;;)
  {
    const ssize_t n = file.Read(buffer, sizeof(buffer));
    if (n <= 0)
      break;
    out.append(buffer, static_cast<size_t>(n));
  }
  return true;
}

//! "dir/name.ts" -> "dir/name"
std::string WithoutExtension(const std::string& path)
{
  const size_t dot = path.rfind('.');
  const size_t slash = path.rfind('/');
  return dot != std::string::npos && (slash == std::string::npos || dot > slash) ? path.substr(0, dot) : path;
}

std::string FileName(const std::string& path)
{
  const size_t slash = path.rfind('/');
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

bool WriteAll(const std::string& path, const std::string& data)
{
  kodi::vfs::CFile file;
  if (!file.OpenFileForWrite(path, true))
    return false;
  const ssize_t n = file.Write(data.data(), data.size());
  file.Close();
  return n == static_cast<ssize_t>(data.size());
}

} // namespace

NasRecorder::NasRecorder(Config config, Hooks hooks)
  : m_config{std::move(config)}
  , m_hooks{std::move(hooks)}
  , m_store{[this](const std::string& json) { return Persist(json); }}
{
  if (!Enabled())
    return;

  const size_t slash = m_config.storePath.rfind('/');
  if (slash != std::string::npos)
    EnsureDirectory(m_config.storePath.substr(0, slash + 1));

  std::string text;
  if (kodi::vfs::FileExists(m_config.storePath) && ReadAll(m_config.storePath, text) && !text.empty())
  {
    if (!m_store.Load(text))
    {
      // keep the unreadable file for inspection instead of silently overwriting it with the next change
      kodi::Log(ADDON_LOG_ERROR, "NAS: cannot parse %s, keeping it as .corrupt and starting empty", m_config.storePath.c_str());
      kodi::vfs::DeleteFile(m_config.storePath + ".corrupt");
      kodi::vfs::RenameFile(m_config.storePath, m_config.storePath + ".corrupt");
    }
  }
  kodi::Log(ADDON_LOG_INFO, "NAS recording enabled: folder %s, %u timers, %u recordings", m_config.nasPath.c_str()
      , static_cast<unsigned>(m_store.Timers().size()), static_cast<unsigned>(m_store.Recordings().size()));

  m_thread = std::thread{[this] { Run(); }};
}

NasRecorder::~NasRecorder()
{
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_stop = true;
  }
  m_cv.notify_all();
  if (m_thread.joinable())
    m_thread.join();
}

bool NasRecorder::Persist(const std::string& json) const
{
  const std::string tmp = m_config.storePath + ".tmp";
  if (!WriteAll(tmp, json))
  {
    kodi::Log(ADDON_LOG_ERROR, "NAS: cannot write %s", tmp.c_str());
    return false;
  }
  if (!kodi::vfs::RenameFile(tmp, m_config.storePath))
  {
    // not every VFS replaces an existing target
    kodi::vfs::DeleteFile(m_config.storePath);
    if (!kodi::vfs::RenameFile(tmp, m_config.storePath))
    {
      kodi::Log(ADDON_LOG_ERROR, "NAS: cannot replace %s", m_config.storePath.c_str());
      return false;
    }
  }
  return true;
}

void NasRecorder::Wake()
{
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_wake = true;
  }
  m_cv.notify_all();
}

bool NasRecorder::Interrupted(int timerId) const
{
  return m_stop || (timerId != 0 && m_abortId == timerId);
}

void NasRecorder::Sleep(int seconds, int timerId) const
{
  std::unique_lock<std::mutex> lock(m_mutex);
  m_cv.wait_for(lock, std::chrono::seconds{seconds}, [this, timerId] { return Interrupted(timerId); });
}

bool NasRecorder::WaitWhileWatching(const NasTimer& timer) const
{
  if (!Watching())
    return true;
  kodi::Log(ADDON_LOG_INFO, "NAS: '%s' waits, something is being watched", timer.title.c_str());
  for (int waited = 0; Watching(); waited += 5)
  {
    if (Interrupted(timer.id) || waited >= NAS_PAUSE_MAX_SECONDS)
      return false;
    Sleep(5, timer.id);
  }
  kodi::Log(ADDON_LOG_INFO, "NAS: '%s' goes on", timer.title.c_str());
  return !Interrupted(timer.id);
}

bool NasRecorder::DeleteTimer(int id)
{
  if (m_activeId == id)
  {
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      m_abortId = id;
    }
    m_cv.notify_all();
  }
  return m_store.RemoveTimer(id);
}

bool NasRecorder::DeleteRecording(int id)
{
  NasRecording rec;
  if (!m_store.RemoveRecording(id, &rec))
    return false;
  if (!rec.path.empty())
  {
    const std::string base = WithoutExtension(rec.path);
    kodi::vfs::DeleteFile(rec.path);
    kodi::vfs::DeleteFile(base + ".nfo");
    kodi::vfs::DeleteFile(base + ".job.json"); // the filer has not picked it up yet
  }
  return true;
}

void NasRecorder::Run()
{
  // a download interrupted by a restart starts over
  for (NasTimer t : m_store.Timers())
  {
    if (t.state == NasTimer::RECORDING)
    {
      t.state = NasTimer::SCHEDULED;
      m_store.UpdateTimer(t);
    }
  }

  bool waiting = false;
  while (!m_stop)
  {
    NasTimer timer;
    // no download starts while somebody is watching
    if (Watching())
    {
      if (!waiting && PickDue(timer, time(nullptr)))
        kodi::Log(ADDON_LOG_INFO, "NAS: downloads wait, something is being watched");
      waiting = true;
    }
    else
    {
      if (waiting)
        kodi::Log(ADDON_LOG_INFO, "NAS: nothing is being watched any more");
      waiting = false;
      if (PickDue(timer, time(nullptr)))
      {
        Process(timer);
        continue;
      }
    }
    if (time(nullptr) >= m_nextFiledCheck)
    {
      CheckFiled();
      m_nextFiledCheck = time(nullptr) + 300;
    }
    std::unique_lock<std::mutex> lock(m_mutex);
    m_cv.wait_for(lock, std::chrono::seconds{waiting ? 10 : 30}, [this] { return m_stop.load() || m_wake.load(); });
    m_wake = false;
  }
}

//! The recordings filer moves finished copies out of the recordings folder. Find out which ones are gone, so that
//! they are no longer listed under Recordings (the library shows them), and where a copy was remuxed in place.
void NasRecorder::CheckFiled()
{
  if (!kodi::vfs::DirectoryExists(WithSeparator(m_config.nasPath)))
    return; // the NAS is not reachable: that says nothing about the files
  bool changed = false;
  for (NasRecording r : m_store.Recordings())
  {
    if (r.filed || r.path.empty() || kodi::vfs::FileExists(r.path))
      continue;
    const std::string base = WithoutExtension(r.path);
    if (kodi::vfs::FileExists(base + ".job.json"))
      continue; // the filer is working on it
    const std::string mkv = base + ".mkv";
    if (kodi::vfs::FileExists(mkv))
    {
      r.path = mkv; // remuxed in place
      kodi::Log(ADDON_LOG_INFO, "NAS: '%s' is now %s", r.title.c_str(), FileName(mkv).c_str());
    }
    else
    {
      r.filed = true;
      kodi::Log(ADDON_LOG_INFO, "NAS: '%s' was filed into the library", r.title.c_str());
    }
    m_store.UpdateRecording(r);
    changed = true;
  }
  if (changed && m_hooks.changed)
    m_hooks.changed();
}

bool NasRecorder::WriteJob(const NasRecording& recording, const std::string& target) const
{
  const std::string job = WithoutExtension(recording.path) + ".job.json";
  const std::string tmp = job + ".part"; // the filer ignores it until the rename
  if (!WriteAll(tmp, NasBuildJob(recording, target, FileName(recording.path))))
    return false;
  kodi::vfs::DeleteFile(job);
  if (!kodi::vfs::RenameFile(tmp, job))
  {
    kodi::vfs::DeleteFile(tmp);
    return false;
  }
  kodi::Log(ADDON_LOG_INFO, "NAS: '%s' queued for the library filer as %s", recording.title.c_str(), target.c_str());
  return true;
}

bool NasRecorder::FileRecording(NasRecording recording, const std::string& target, std::string& error)
{
  if (!NasIsTarget(target))
  {
    error = "unknown target";
    return false;
  }
  if (recording.path.empty() || !kodi::vfs::FileExists(recording.path))
  {
    error = "the file is not on the NAS any more";
    return false;
  }
  if (!m_store.UpdateRecording(recording))
  {
    error = "unknown recording";
    return false;
  }
  if (!WriteJob(recording, target))
  {
    error = "cannot write the job file";
    return false;
  }
  return true;
}

bool NasRecorder::PickDue(NasTimer& timer, time_t now)
{
  bool found = false;
  for (NasTimer t : m_store.Timers())
  {
    if (t.state != NasTimer::SCHEDULED)
      continue;
    if (NasIsExpired(t, now))
    {
      kodi::Log(ADDON_LOG_WARNING, "NAS: '%s' is no longer in the archive, giving up", t.title.c_str());
      t.state = NasTimer::FAILED;
      t.lastError = t.lastError.empty() ? "The archive no longer keeps this show" : t.lastError;
      m_store.UpdateTimer(t);
      kodi::QueueNotification(QUEUE_ERROR, kodi::addon::GetLocalizedString(STR_NAS_FAILED), t.title);
      if (m_hooks.changed)
        m_hooks.changed();
      continue;
    }
    if (NasIsDue(t, now) && (!found || NasReadyAt(t) < NasReadyAt(timer)))
    {
      timer = t;
      found = true;
    }
  }
  return found;
}

void NasRecorder::Process(NasTimer timer)
{
  m_activeId = timer.id;
  timer.state = NasTimer::RECORDING;
  timer.attempts++;
  timer.lastError.clear();
  m_store.UpdateTimer(timer);
  if (m_hooks.changed)
    m_hooks.changed();
  kodi::Log(ADDON_LOG_INFO, "NAS: recording '%s' (%s), attempt %d", timer.title.c_str(), timer.eventId.c_str(), timer.attempts);

  NasRecording recording;
  std::string error;
  bool permanent = false;
  const bool ok = Download(timer, recording, error, permanent);

  const bool deletedByUser = m_abortId == timer.id;
  m_activeId = 0;
  if (deletedByUser)
  {
    m_abortId = 0;
    kodi::Log(ADDON_LOG_INFO, "NAS: recording of '%s' cancelled", timer.title.c_str());
    return; // the timer is already gone from the store, Download() removed the partial file
  }
  if (m_stop)
  {
    timer.state = NasTimer::SCHEDULED; // shutting down: the next start retries
    m_store.UpdateTimer(timer);
    return;
  }

  const time_t now = time(nullptr);
  if (ok)
  {
    m_store.AddRecording(recording); // first the recording, so that the event is never unknown in between
    m_store.RemoveTimer(timer.id);
    kodi::Log(ADDON_LOG_INFO, "NAS: '%s' saved (%d s)", timer.title.c_str(), recording.duration);
    kodi::QueueNotification(QUEUE_INFO, kodi::addon::GetLocalizedString(STR_NAS_FINISHED), timer.title);
  }
  else
  {
    timer.lastError = error;
    if (permanent || NasIsExpired(timer, now))
    {
      timer.state = NasTimer::FAILED;
      kodi::QueueNotification(QUEUE_ERROR, kodi::addon::GetLocalizedString(STR_NAS_FAILED), timer.title + ": " + error);
    }
    else
    {
      timer.state = NasTimer::SCHEDULED;
      timer.nextTry = NasNextTry(timer, now);
    }
    kodi::Log(ADDON_LOG_WARNING, "NAS: '%s' failed: %s (%s)", timer.title.c_str(), error.c_str()
        , timer.state == NasTimer::FAILED ? "giving up" : "will retry");
    m_store.UpdateTimer(timer);
  }
  if (m_hooks.changed)
    m_hooks.changed();
}

bool NasRecorder::FetchText(const std::string& url, std::string& text, std::string& error) const
{
  const std::string full = url + "|User-Agent=" + m_config.userAgent;
  if (!ReadAll(full, text))
  {
    error = "cannot open " + WithoutQuery(url);
    return false;
  }
  return true;
}

bool NasRecorder::FetchSegment(const std::string& url, std::string& data, std::string& error, const NasTimer& timer) const
{
  const std::string full = url + "|User-Agent=" + m_config.userAgent;
  for (int attempt = 1; attempt <= 3; ++attempt)
  {
    if (Interrupted(timer.id))
      return false;
    if (ReadAll(full, data, 6 * 1024 * 1024) && !data.empty() && static_cast<unsigned char>(data[0]) == 0x47)
    {
      error.clear();
      return true; // MPEG-TS sync byte; an error page would start with '<'
    }
    error = "segment download failed: " + WithoutQuery(url);
    Sleep(3, timer.id);
  }
  return false;
}

bool NasRecorder::EnsureDirectory(const std::string& path) const
{
  return kodi::vfs::DirectoryExists(path) || kodi::vfs::CreateDirectory(path);
}

std::string NasRecorder::UniquePath(const std::string& dir, const std::string& base, const std::string& ext) const
{
  std::string path = dir + base + ext;
  for (int n = 2; kodi::vfs::FileExists(path) && n < 100; ++n)
    path = dir + base + " (" + std::to_string(n) + ")" + ext;
  return path;
}

bool NasRecorder::Download(const NasTimer& timer, NasRecording& recording, std::string& error, bool& permanent)
{
  // what the backend knows about the show decides where the copy is filed; a hiccup is retried a few times only
  NasMeta meta = timer.meta;
  if (!meta.valid && !timer.eventId.empty() && m_hooks.detail && !m_hooks.detail(timer.eventId, timer.title, meta) && timer.attempts < 3)
  {
    error = "cannot read the details of the show";
    return false;
  }

  SourceInfo info;
  if (!m_hooks.source || !m_hooks.source(timer, info, error))
    return false;
  if (info.drm)
  {
    error = "the stream is DRM-protected, it cannot be saved";
    permanent = true;
    return false;
  }

  std::string text;
  if (!FetchText(info.url, text, error))
    return false;

  std::string mediaUrl = info.url;
  if (hls::IsMasterPlaylist(text))
  {
    const auto variants = hls::ParseMasterPlaylist(text);
    const hls::Variant* chosen = hls::ChooseVariant(variants, m_config.maxRate);
    if (!chosen)
    {
      error = "the archive playlist lists no streams";
      return false;
    }
    mediaUrl = hls::ResolveUri(info.url, chosen->uri);
    kodi::Log(ADDON_LOG_INFO, "NAS: using the %s variant (%ld bit/s)", chosen->resolution.c_str(), chosen->Rate());
    if (!FetchText(mediaUrl, text, error))
      return false;
  }

  hls::MediaPlaylist playlist;
  if (!hls::ParseMediaPlaylist(text, playlist) || playlist.segments.empty())
  {
    error = "the archive playlist is not valid";
    return false;
  }
  if (playlist.encrypted || playlist.fragmented)
  {
    error = "the stream is DRM-protected, it cannot be saved";
    permanent = true;
    return false;
  }
  if (!playlist.endList)
  {
    error = "the archive copy is not complete yet";
    return false;
  }

  // An archive event runs on after the show (channel post-roll): cut it a little after the real end. A cloud
  // recording is kept whole, it already has the margins the user's recording rule asked for.
  const bool cloudCopy = !timer.recordId.empty();
  const time_t until = std::max(timer.end, info.actualEnd) + m_config.endMargin;
  const size_t count = cloudCopy ? playlist.segments.size() : hls::SegmentsUntil(playlist, until);

  // folder and file name come from the show ("Tlapkova patrola"), not from a cloud title that carries the air date
  const std::string& name = timer.showName.empty() ? timer.title : timer.showName;
  const std::string root = WithSeparator(m_config.nasPath);
  const std::string dir = root + NasSafeName(name) + "/";
  if (!EnsureDirectory(root) || !EnsureDirectory(dir))
  {
    error = "cannot create the folder " + dir;
    return false;
  }
  {
    const std::string marker = root + ".nomedia"; // keeps the recordings out of Kodi's library scans
    if (!kodi::vfs::FileExists(marker))
      WriteAll(marker, "");
  }

  const std::string path = UniquePath(dir, NasFileBaseName(name, timer.start, timer.channelName), ".ts");
  const std::string part = path + ".part";

  kodi::vfs::CFile out;
  if (!out.OpenFileForWrite(part, true))
  {
    error = "cannot create " + part;
    return false;
  }

  bool complete = true;
  std::string data;
  size_t nextReport = count / 10;
  for (size_t i = 0; i < count; ++i)
  {
    if (Interrupted(timer.id))
    {
      complete = false;
      break;
    }
    // somebody started watching: stop taking the line, go on when they are done
    if (!WaitWhileWatching(timer))
    {
      error = "paused too long while something was being watched";
      complete = false;
      break;
    }
    if (!FetchSegment(hls::ResolveUri(mediaUrl, playlist.segments[i].uri), data, error, timer))
    {
      complete = false;
      break;
    }
    const ssize_t written = out.Write(data.data(), data.size());
    if (written != static_cast<ssize_t>(data.size()))
    {
      error = "writing to the NAS failed (disk full?)";
      complete = false;
      break;
    }
    if (nextReport && i + 1 >= nextReport)
    {
      kodi::Log(ADDON_LOG_DEBUG, "NAS: '%s' %u/%u segments", timer.title.c_str(), static_cast<unsigned>(i + 1), static_cast<unsigned>(count));
      nextReport += count / 10;
    }
  }
  out.Close();

  if (!complete)
  {
    kodi::vfs::DeleteFile(part);
    if (error.empty())
      error = "interrupted";
    return false;
  }
  if (!kodi::vfs::RenameFile(part, path))
  {
    kodi::vfs::DeleteFile(part);
    error = "cannot rename " + part;
    return false;
  }

  recording.eventId = timer.eventId;
  recording.sourceId = timer.recordId;
  recording.showName = name;
  recording.channelId = timer.channelId;
  recording.meta = meta;
  recording.title = timer.title;
  recording.plot = timer.plot;
  recording.channelName = timer.channelName;
  recording.channelUid = timer.channelUid;
  recording.start = timer.start;
  recording.duration = static_cast<int>(hls::Duration(playlist, count) + 0.5);
  recording.path = path;
  WriteAll(path.substr(0, path.size() - 3) + ".nfo", NasBuildNfo(recording)); // not essential, the file plays without
  const std::string target = NasIsTarget(timer.target) ? timer.target : NasGuessTarget(meta, timer.channelId);
  if (!WriteJob(recording, target))
    kodi::Log(ADDON_LOG_WARNING, "NAS: cannot write the job file for '%s', it stays a .ts in the recordings folder", timer.title.c_str());
  return true;
}

} // namespace sledovanitvcz
