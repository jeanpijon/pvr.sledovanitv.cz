/*
 *  "Record to the NAS": downloads a finished event from the sledovanitv.cz replay archive (HLS) into a folder
 *  on the NAS (or any path Kodi's VFS can write to) and keeps the list of scheduled/finished recordings.
 *
 *  A worker thread checks the timers once in a while; a timer becomes due when the archive copy of the event is
 *  complete (scheduled end + the channel's post-roll), then the event is downloaded segment by segment into
 *  "<file>.ts.part" and renamed to "<file>.ts" when done.
 *
 *  This Program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 */

#ifndef sledovanitvcz_NasRecorder_h
#define sledovanitvcz_NasRecorder_h

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "NasStore.h"

namespace sledovanitvcz
{

class NasRecorder
{
public:
  struct Config
  {
    std::string nasPath;   //!< destination folder, e.g. "smb://nas/share/recordings/"
    std::string storePath; //!< the JSON state file (shared by all profiles)
    std::string userAgent; //!< HTTP User-Agent for the archive requests
    long maxRate = 0;      //!< highest variant rate in bit/s, 0 = the best one
    int endMargin = 120;   //!< seconds kept after the real end of the show
  };

  struct SourceInfo
  {
    std::string url;       //!< playlist (master or media) of the archive copy or of the cloud recording
    time_t actualEnd = 0;  //!< real end of the show as reported by the backend, 0 = unknown (archive events only)
    bool drm = false;      //!< the stream is protected and cannot be saved
  };

  struct Hooks
  {
    //! Ask the backend where to download \p timer from: its archive event, or its cloud recording if the timer has a
    //! recordId. On failure fill \p error.
    std::function<bool(const NasTimer& timer, SourceInfo& info, std::string& error)> source;
    //! What the backend knows about the event (for filing the copy); false if it cannot be asked right now.
    std::function<bool(const std::string& eventId, const std::string& title, NasMeta& meta)> detail;
    //! Timers or recordings changed, Kodi should read them again.
    std::function<void()> changed;
    //! Is somebody watching right now? Downloads wait meanwhile. Not set = never.
    std::function<bool()> watching;
  };

  NasRecorder(Config config, Hooks hooks);
  ~NasRecorder();

  NasRecorder(const NasRecorder&) = delete;
  NasRecorder& operator=(const NasRecorder&) = delete;

  //! The feature is switched on by setting the destination folder.
  bool Enabled() const { return !m_config.nasPath.empty(); }

  NasStore& Store() { return m_store; }
  const NasStore& Store() const { return m_store; }

  //! Remove a timer; stops its download if it is running.
  bool DeleteTimer(int id);
  //! Remove a finished recording and its files.
  bool DeleteRecording(int id);
  //! Ask the recordings filer on the server to move the finished copy \p recording into the library (target:
  //! NAS_TARGET_*). Stores the metadata given with it and writes the job file next to the media file.
  bool FileRecording(NasRecording recording, const std::string& target, std::string& error);
  //! Look at the timers soon (after one was added).
  void Wake();

private:
  void Run();
  bool Persist(const std::string& json) const;
  bool PickDue(NasTimer& timer, time_t now);
  void CheckFiled();
  bool WriteJob(const NasRecording& recording, const std::string& target) const;
  void Process(NasTimer timer);
  bool Download(const NasTimer& timer, NasRecording& recording, std::string& error, bool& permanent);
  bool FetchText(const std::string& url, std::string& text, std::string& error) const;
  bool FetchSegment(const std::string& url, std::string& data, std::string& error, const NasTimer& timer) const;
  bool EnsureDirectory(const std::string& path) const;
  std::string UniquePath(const std::string& dir, const std::string& base, const std::string& ext) const;
  bool Interrupted(int timerId) const;
  void Sleep(int seconds, int timerId) const;
  bool Watching() const { return m_hooks.watching && m_hooks.watching(); }
  //! Wait until nobody is watching any more. False if interrupted or if that took longer than NAS_PAUSE_MAX_SECONDS.
  bool WaitWhileWatching(const NasTimer& timer) const;

  const Config m_config;
  const Hooks m_hooks;
  NasStore m_store;

  std::thread m_thread;
  mutable std::mutex m_mutex;
  mutable std::condition_variable m_cv;
  std::atomic<bool> m_stop{false};
  std::atomic<bool> m_wake{false};
  std::atomic<int> m_activeId{0}; //!< timer being downloaded, 0 = none
  std::atomic<int> m_abortId{0};  //!< timer whose download should be abandoned (deleted by the user)
  time_t m_nextFiledCheck = 0;
};

} // namespace sledovanitvcz

#endif // sledovanitvcz_NasRecorder_h
