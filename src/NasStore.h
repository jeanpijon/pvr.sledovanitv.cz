/*
 *  Persistent state of the "record to the NAS" feature: scheduled timers and the index of finished recordings,
 *  plus the pure helper logic around them (when is a timer due, retry back-off, file naming).
 *  No Kodi API here, so it is unit-tested on the host (tests/).
 *
 *  The store is a single JSON file shared by all Kodi profiles (special://masterprofile/...).
 *
 *  This Program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 */

#ifndef sledovanitvcz_NasStore_h
#define sledovanitvcz_NasStore_h

#include <ctime>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace sledovanitvcz
{

struct NasTimer
{
  enum State
  {
    SCHEDULED = 0, //!< waiting for the show to end (or for a retry)
    RECORDING = 1, //!< being downloaded right now
    FAILED = 2     //!< gave up (see lastError); stays listed until the user deletes it
  };

  int id = 0;
  std::string eventId; //!< sledovanitv.cz event id, the key for the archive
  std::string channelId;
  std::string channelName;
  int channelUid = 0;   //!< Kodi's channel unique id (valid for the current channel list only)
  unsigned broadcastId = 0; //!< Kodi EPG uid (the event start time)
  std::string title;
  std::string plot;
  time_t start = 0;
  time_t end = 0;
  time_t availableTo = 0; //!< the archive keeps the event until then (0 = unknown)
  int padAfter = 0;       //!< seconds the archive keeps recording after the scheduled end (channel's timeshiftAfterEvent)
  State state = SCHEDULED;
  int attempts = 0;
  time_t nextTry = 0;
  std::string lastError;
};

struct NasRecording
{
  int id = 0;
  std::string eventId;
  std::string title;
  std::string plot;
  std::string channelName;
  int channelUid = 0;
  time_t start = 0;
  int duration = 0;  //!< seconds
  std::string path;  //!< full path/URL of the .ts file
};

//! Mutex-protected store; every mutation is written out through the persist callback (if any).
class NasStore
{
public:
  //! Called with the whole JSON document after each change; returns false if writing failed.
  typedef std::function<bool(const std::string&)> PersistFn;

  explicit NasStore(PersistFn persist = nullptr);

  //! Replace the content by a document written by ToJson(). On a parse error the content is left untouched.
  bool Load(const std::string& json);
  std::string ToJson() const;

  // timers
  int AddTimer(NasTimer timer); //!< assigns and returns a new id
  bool UpdateTimer(const NasTimer& timer);
  bool RemoveTimer(int id);
  bool GetTimer(int id, NasTimer& timer) const;
  std::vector<NasTimer> Timers() const;

  // recordings
  int AddRecording(NasRecording recording); //!< assigns and returns a new id
  bool RemoveRecording(int id, NasRecording* removed = nullptr);
  bool GetRecording(int id, NasRecording& recording) const;
  std::vector<NasRecording> Recordings() const;

  //! true if there is a timer or a finished recording for the event
  bool HasEvent(const std::string& eventId) const;

private:
  std::string ToJsonLocked() const;
  void PersistLocked();

  mutable std::mutex m_mutex;
  PersistFn m_persist;
  int m_nextId = 1;
  std::vector<NasTimer> m_timers;
  std::vector<NasRecording> m_recordings;
};

// ---- scheduling rules -------------------------------------------------------------------------------------

//! The archive copy is complete this long after (scheduled end + the channel's post-roll).
static const int NAS_SETTLE_SECONDS = 120;
//! First retry delay after a failure while the show is still fresh (the archive may just not be finished yet).
static const int NAS_RETRY_SOON_SECONDS = 300;
//! Retry delay once the show is older than an hour.
static const int NAS_RETRY_LATER_SECONDS = 1800;

//! Earliest moment the archive copy of the event can be complete.
time_t NasReadyAt(const NasTimer& timer);
//! true if the timer should be started now
bool NasIsDue(const NasTimer& timer, time_t now);
//! true if it is pointless to try any more (the archive no longer keeps the event)
bool NasIsExpired(const NasTimer& timer, time_t now);
//! When to try again after a failure at \p now.
time_t NasNextTry(const NasTimer& timer, time_t now);

// ---- naming -------------------------------------------------------------------------------------------------

//! Make \p title usable as a file/directory name on SMB/NTFS/ext4: strips / \ : * ? " < > | and control
//! characters, collapses spaces, trims, cuts to \p maxBytes without breaking UTF-8. Never empty.
std::string NasSafeName(const std::string& title, size_t maxBytes = 100);
//! "<Title> - YYYY-MM-DD HH.MM - <Channel>" in local time, without extension.
std::string NasFileBaseName(const std::string& title, time_t start, const std::string& channelName);
//! Kodi-style <episodedetails> sidecar for the recording.
std::string NasBuildNfo(const NasRecording& recording);

} // namespace sledovanitvcz

#endif // sledovanitvcz_NasStore_h
