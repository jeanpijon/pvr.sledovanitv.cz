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
#include <set>
#include <string>
#include <vector>

namespace sledovanitvcz
{

//! What sledovanitv.cz knows about a show (api/epg-event, detail "series"); decides where a copy is filed.
struct NasMeta
{
  bool valid = false;               //!< false = nothing is known, the file is named after its title only
  std::string rule;                 //!< "" = a film or a one-off, "series", "tvshow"
  int year = 0;                     //!< of the film / episode, 0 = unknown
  std::vector<std::string> genres;  //!< English names as sledovanitv.cz gives them
  std::string seriesTitle;          //!< "The Simpsons, Season 5"
  std::string series;               //!< the show's own name, "The Simpsons"
  int seriesYear = 0;               //!< first year of the show
  int season = 0;                   //!< 0 = unknown
  int episode = 0;                  //!< 0 = unknown
  std::string description;
  std::string posterUrl;
};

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
  std::string recordId; //!< set: copy this finished cloud recording ("persist") instead of recording an archive event
  std::string showName; //!< folder and file name of the show, empty = title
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
  std::string target; //!< where to file the copy (NAS_TARGET_*), empty = guess from the metadata
  NasMeta meta;       //!< filled in when the download starts, if the event is known
  State state = SCHEDULED;
  int attempts = 0;
  time_t nextTry = 0;
  std::string lastError;
};

struct NasRecording
{
  int id = 0;
  std::string eventId;
  std::string sourceId; //!< cloud recording this is a copy of (empty = recorded from the archive)
  std::string showName;
  std::string channelId;
  NasMeta meta;
  bool filed = false; //!< the filer moved it into the movies/series folders: kept for the "saved" mark, not listed
  std::string title;
  std::string plot;
  std::string channelName;
  int channelUid = 0;
  time_t start = 0;
  int duration = 0;  //!< seconds
  std::string path;  //!< full path/URL of the .ts file (the .mkv once the filer remuxed it in place)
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
  bool UpdateRecording(const NasRecording& recording);
  bool GetRecording(int id, NasRecording& recording) const;
  std::vector<NasRecording> Recordings() const;

  //! true if there is a timer or a finished recording for the event
  bool HasEvent(const std::string& eventId) const;

  // cloud recordings that are (being) copied to the NAS
  //! true if a copy of the cloud recording is queued, running or done
  bool HasSource(const std::string& recordId) const;
  //! true if a finished copy of the cloud recording exists
  bool HasSavedCopy(const std::string& recordId) const;
  //! true if the copy of the cloud recording needs its original no more: the filer has put it into the library, or has
  //! remuxed it in place. A copy that is still a .ts (just saved, or parked because filing failed) does not count.
  bool IsCopyFinished(const std::string& recordId) const;
  //! "Handled" cloud ids were queued once; automatic saving skips them even if the copy was deleted since
  bool IsHandled(const std::string& recordId) const;
  void MarkHandled(const std::string& recordId);
  //! Forget handled ids that no longer exist in the cloud.
  void PruneHandled(const std::set<std::string>& existingCloudIds);

private:
  std::string ToJsonLocked() const;
  void PersistLocked();

  mutable std::mutex m_mutex;
  PersistFn m_persist;
  int m_nextId = 1;
  std::set<std::string> m_handled;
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
//! ... and ever more rarely the more often it failed: after 3 failures the wait doubles each time, up to this.
//! (30 cloud recordings the provider refused were asked for every half hour all night.)
static const int NAS_RETRY_MAX_SECONDS = 12 * 3600;
//! A download that waits for somebody to finish watching gives up after this long and is tried again later: the
//! addresses of the stream it was reading do not stay valid for ever.
static const int NAS_PAUSE_MAX_SECONDS = 900;

//! Earliest moment the archive copy of the event can be complete.
time_t NasReadyAt(const NasTimer& timer);
//! true if the timer should be started now
bool NasIsDue(const NasTimer& timer, time_t now);
//! true if it is pointless to try any more (the archive no longer keeps the event)
bool NasIsExpired(const NasTimer& timer, time_t now);
//! When to try again after a failure at \p now.
time_t NasNextTry(const NasTimer& timer, time_t now);

//! Is somebody watching? \p windowId is Kodi's current window: full-screen video (also live TV and recordings).
//! Downloads wait meanwhile: they take the line and, with the provider, a stream.
bool NasIsWatchingWindow(int windowId);

// ---- naming -------------------------------------------------------------------------------------------------

//! Make \p title usable as a file/directory name on SMB/NTFS/ext4: strips / \ : * ? " < > | and control
//! characters, collapses spaces, trims, cuts to \p maxBytes without breaking UTF-8. Never empty.
std::string NasSafeName(const std::string& title, size_t maxBytes = 100);
//! "<Title> - YYYY-MM-DD HH.MM - <Channel>" in local time, without extension.
std::string NasFileBaseName(const std::string& title, time_t start, const std::string& channelName);
//! Kodi-style <episodedetails> sidecar for the recording.
std::string NasBuildNfo(const NasRecording& recording);
//! Show name of a cloud recording title: "Tlapkova patrola / 30.09.2026, 10:30" -> "Tlapkova patrola",
//! "Gerta Schnirch (S1E2): Episode 2" -> "Gerta Schnirch". Titles without such a suffix are returned as they are.
std::string NasShowName(const std::string& title);

// ---- saving cloud recordings -------------------------------------------------------------------------------

struct CloudRecordInfo
{
  std::string id;
  time_t start = 0;
  time_t expires = 0; //!< the cloud deletes its copy after this moment, 0 = unknown
  bool finished = false;
  bool drm = false;
  bool locked = false; //!< channel is PIN-locked or not in the subscription
};

/*!
 * \brief Cloud recordings that automatic saving should queue now.
 *
 * Finished, not DRM, not locked, not \p handled, not expired yet, and expiring within \p days days. Oldest first,
 * which is also the order in which they expire. \p days <= 0 selects nothing.
 */
std::vector<std::string> NasPickAutoSave(const std::vector<CloudRecordInfo>& records, time_t now, int days,
                                         const std::function<bool(const std::string&)>& handled);

// ---- filing a copy into the library -----------------------------------------------------------------------
//
// After a download the add-on writes "<name>.job.json" next to "<name>.ts" (NasBuildJob). The recordings filer on the
// server picks it up, remuxes the TS into Matroska and files it (see the README, "Filing contract").

static const char NAS_TARGET_MOVIE_KIDS[] = "movie-kids";
static const char NAS_TARGET_MOVIE_GROWNUPS[] = "movie-grownups";
static const char NAS_TARGET_SHOW_KIDS[] = "show-kids";
static const char NAS_TARGET_SHOW_GROWNUPS[] = "show-grownups";
static const char NAS_TARGET_RECORDINGS[] = "recordings"; //!< stays in the recordings folder (as an .mkv)

//! true for one of the NAS_TARGET_* values
bool NasIsTarget(const std::string& target);
//! "movie", "episode" or "recordings"
std::string NasTargetCategory(const std::string& target);
bool NasTargetKids(const std::string& target);

//! "The Simpsons, Season 5" -> 5, 0 if there is no season
int NasParseSeason(const std::string& seriesTitle);
//! Episode marker at the end of a title: "Gerta Schnirch (2)" -> episode 2, "Gerta (S1E2): Episode 2" -> season 1,
//! episode 2. A number of four digits is a year, not an episode. Returns false if there is no marker.
bool NasParseEpisodeMarker(const std::string& title, int& season, int& episode);

/*!
 * \brief Read the answer of api/epg-event (detail "series").
 * \param json the whole response
 * \param fallbackTitle title to look for an episode marker in if the event title has none (a cloud recording
 *        title carries "(S1E2)")
 */
bool NasParseEpgEvent(const std::string& json, const std::string& fallbackTitle, NasMeta& meta);

//! Best guess where a copy of the show belongs; the user may overrule it. NAS_TARGET_RECORDINGS if nothing is known.
std::string NasGuessTarget(const NasMeta& meta, const std::string& channelId);

//! The contents of the "<name>.job.json" file for \p recording; \p mediaFile is the .ts (or .mkv) next to it.
std::string NasBuildJob(const NasRecording& recording, const std::string& target, const std::string& mediaFile);

} // namespace sledovanitvcz

#endif // sledovanitvcz_NasStore_h
