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
- Quality is the highest variant not above the *Quality* setting (variants are only offered when the instance logs in with
  `h265`/`adaptive`).
- DRM channels (fMP4/Widevine) and PIN-locked channels cannot be saved. One-time recordings only (no series rules of its
  own; cloud series rules keep working in the cloud).
- State lives in `special://masterprofile/addon_data/pvr.sledovanitv.cz/nas.json`, shared by all Kodi profiles.

Code: `src/NasRecorder.*` (worker thread, download), `src/NasStore.*` (state, scheduling, naming, show names, auto-save
selection; no Kodi API), `src/Hls.*` (playlist parsing; no Kodi API); the hooks into the PVR API are in `src/Data.cpp`.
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
