[![License: GPL-2.0-or-later](https://img.shields.io/badge/License-GPL%20v2+-blue.svg)](LICENSE.txt)
[![Build and run tests](https://github.com/palinek/pvr.sledovanitv.cz/actions/workflows/build.yml/badge.svg?branch=Omega)](https://github.com/palinek/pvr.sledovanitv.cz/actions/workflows/build.yml)
[![Build Status](https://jenkins.kodi.tv/view/Addons/job/palinek/job/pvr.sledovanitv.cz/job/Omega/badge/icon)](https://jenkins.kodi.tv/blue/organizations/jenkins/palinek%2Fpvr.sledovanitv.cz/branches/)

# sledovanitv.cz PVR
unofficial [sledovanitv.cz](https://sledovanitv.cz) PVR client addon for [Kodi](https://kodi.tv)
(this client is not developed nor officially supported by sledovanitv.cz)

## NAS recordings (this fork)

Fork of [palinek/pvr.sledovanitv.cz](https://github.com/palinek/pvr.sledovanitv.cz) (branch `Omega`, Kodi 21) that can
keep recordings on a NAS. The SledovaniTV cloud stays the normal mode; the cloud deletes recordings after 3 months, so a
recording can be **saved to the NAS** before that, or a show can be recorded to the NAS directly.

- Set **NAS recordings → Folder** in the add-on's settings (any path Kodi can write to, e.g. `smb://nas/share/recordings/`).
  Empty = everything below is off and the add-on behaves like upstream.
- **Save a cloud recording to the NAS.** In *Recordings*, the context menu of a cloud recording has *Save to NAS* and
  *Save all recordings of this show to NAS* (same recording rule, e.g. a series). The copy is downloaded from the cloud
  (plain MPEG-TS HLS, whole recording) into `<folder>/<Show>/<Show> - <date> <time> - <channel>.ts` (+ `.nfo`) and listed
  under *Recordings → NAS*; the cloud entry's plot starts with "[Saved to the NAS]". Optional setting **Save cloud recordings
  to the NAS this many days before they expire** (0 = off, the default) does it automatically; a recording you delete from the
  NAS is not fetched again by it.
- **Record to the NAS directly.** *Add timer* in a programme's info dialog offers *Record to the NAS* next to the cloud
  timer types. Nothing is captured live: once the show is over (scheduled end + the channel's post-roll + 2 min) the add-on
  downloads it from the replay archive, trimmed to the real end of the show, and retries until the archive drops it
  (`availableTo`, 7 or 30 days depending on the channel). The setting *"Record" saves to the NAS instead of the cloud*
  (off by default) makes the Guide's plain *Record* do this.
- **Filing into the library.** Saving asks where the copy belongs (suggestion from what SledovaniTV knows about the show:
  film or series, genres, channel): *Movie* or *TV show*, *kids* or *grownups*, or *Recordings only*. The add-on only
  downloads the `.ts`; next to it it writes a `<name>.job.json` (see below) for a separate **recordings filer** that remuxes
  the TS into Matroska (seekable, no re-encoding) and moves it into the movies/series folders. The filer is not part of
  this add-on (the Pi's own FFmpeg has no Matroska muxer); without it the files simply stay `.ts` in the recordings
  folder. *Recordings → NAS → Move into the library...* files a copy that was saved earlier. Once the filer has moved a
  copy it is no longer listed under *Recordings → NAS* (the library lists it), and the **cloud recording is deleted** to
  free its space (setting *Delete the cloud recording once its copy is in the library*, `nasDeleteCloud`, on by default).
  A copy that is still a `.ts`, because it has just been saved or could not be filed, keeps its original.
- **One quality per playback** (`stream_selection_type` = `fixed-res`, the best one for the screen). SledovaniTV's playlists
  have no `CODECS`; when inputstream.adaptive 21.5 changes the quality it announces H.264 to Kodi while the stream stays
  H.265, and the picture freezes for good. A slow first answer of the server made it start at 640x360 and change a
  minute later.
- **No subtitles by default** (setting `useSubtitles`): inputstream.adaptive 21.5 reads the segments of the subtitle track
  one by one until it finds a text, and plays nothing meanwhile. A ČT1 film from the guide has about 600, nearly all empty:
  it started after 37 to 137 seconds with subtitles and after 3 seconds without.
- Quality is the highest variant not above the *Quality* setting (variants are only offered when the instance logs in with
  `h265`/`adaptive`).
- DRM channels (fMP4/Widevine) and PIN-locked channels cannot be saved. One-time recordings only (no series rules of its
  own; cloud series rules keep working in the cloud).
- State lives in `special://masterprofile/addon_data/pvr.sledovanitv.cz/nas.json`, shared by all Kodi profiles.
- **Downloads wait while somebody is watching** (setting *Pause saving to the NAS while a video is playing full
  screen*, `nasPauseWhileWatching`, on by default). Kodi 21 does not tell a PVR add-on when playback ends, so the
  worker asks which window is on screen: no download starts while it is the full-screen video window (films, live TV,
  recordings alike), and one that is running stops between two segments and goes on afterwards. After 15 minutes of
  waiting it gives up for now and is tried again later, because the stream's addresses do not stay valid. A video
  that plays in the background behind the menus does not count.
- A failed download is retried after 5 minutes during the first hour after the show, then after 30 minutes, and from
  the fourth failure on the wait doubles each time, up to 12 hours. (30 cloud recordings the provider refused with
  "not allowed" were otherwise asked for every half hour, all night.)

### Filing contract (`<name>.job.json`)

Written next to `<name>.ts` after the download is complete (`<name>.job.json.part` is renamed into place, so a reader
never sees half a file). `<name>.nfo` (a minimal Kodi episode NFO) is written too. All text is UTF-8.

| key | meaning |
|---|---|
| `version` | 1 |
| `file` | the media file next to the job: `<name>.ts` (remux it) or `<name>.mkv` (just move it) |
| `target` | `movie-kids`, `movie-grownups`, `show-kids`, `show-grownups` or `recordings` (stay in place, as `.mkv`) |
| `category`, `kids` | `movie` / `episode` / `recordings`, and the kids flag, both derived from `target` |
| `title`, `showName`, `plot` | the recording's title as listed, the show's name without the date/episode marker, the description |
| `channelId`, `channelName` | SledovaniTV channel id and its name |
| `start`, `startLocal`, `duration` | epoch seconds, local time `YYYY-MM-DD HH:MM`, seconds |
| `eventId`, `recordId` | SledovaniTV event id; cloud recording id (empty if recorded from the archive) |
| `rule`, `year`, `genres` | `""` (film), `series` or `tvshow`; year of the film/episode, 0 if unknown; English genre names |
| `series`, `seriesYear`, `seriesTitle` | the show's own name ("The Simpsons"), its first year, "The Simpsons, Season 5" |
| `season`, `episode` | only set where the title spells the number out (`(18)`, `(S1E2)`); 0 = unknown |
| `posterUrl` | poster image (no credentials in it) |

The filer is expected to delete the `.ts`, the `.nfo` and the job file when it is done, and to leave the `.ts` and rename
the job to `.job.failed.json` if it cannot. The add-on notices that the `.ts` is gone (it also looks for a `.mkv` of the
same name, the "recordings only" case) and stops listing the copy under *Recordings → NAS*.

Code: `src/NasRecorder.*` (worker thread, download), `src/NasStore.*` (state, scheduling, naming, show names, auto-save
selection, the job file; no Kodi API), `src/Hls.*` (playlist parsing; no Kodi API); the hooks into the PVR API are in `src/Data.cpp`.
Version `21.99.x` so the official repository never replaces it.

Build and test need only Docker:

    tools/run-tests.sh      # unit tests (Hls, NasStore) on the playlists in tests/fixtures
    tools/build-arm64.sh    # cross-compile for a Raspberry Pi (aarch64): build/arm64/pvr.sledovanitv.cz/

## Currently supported service providers
- [sledovanitv.cz](https://sledovanitv.cz)
- [modernitv.cz](https://modernitv.cz)
- [tfm.sk](https://www.tfm.sk)

## Build instructions

### Linux

1. `git clone --branch master --depth=1 https://github.com/xbmc/xbmc.git`
2. `git clone --depth=1 https://github.com/palinek/pvr.sledovanitv.cz.git`
3. `cd pvr.sledovanitv.cz && mkdir build && cd build`
4. `cmake -DADDONS_TO_BUILD=pvr.sledovanitv.cz -DADDON_SRC_PREFIX=../.. -DCMAKE_BUILD_TYPE=Debug -DCMAKE_INSTALL_PREFIX=xbmc/addons -DPACKAGE_ZIP=1 -DADDONS_DEFINITION_DIR="$(pwd)/../xbmc/cmake/addons/addons" ../../xbmc/cmake/addons`
5. `make`
6. `make package-addons`

##### Useful links

* [Kodi's PVR user support](https://forum.kodi.tv/forumdisplay.php?fid=167)
* [Kodi's PVR development support](https://forum.kodi.tv/forumdisplay.php?fid=136)
