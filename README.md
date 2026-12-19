[![License: GPL-2.0-or-later](https://img.shields.io/badge/License-GPL%20v2+-blue.svg)](LICENSE.txt)
[![Build and run tests](https://github.com/palinek/pvr.sledovanitv.cz/actions/workflows/build.yml/badge.svg?branch=Omega)](https://github.com/palinek/pvr.sledovanitv.cz/actions/workflows/build.yml)
[![Build Status](https://jenkins.kodi.tv/view/Addons/job/palinek/job/pvr.sledovanitv.cz/job/Omega/badge/icon)](https://jenkins.kodi.tv/blue/organizations/jenkins/palinek%2Fpvr.sledovanitv.cz/branches/)

# sledovanitv.cz PVR
unofficial [sledovanitv.cz](https://sledovanitv.cz) PVR client addon for [Kodi](https://kodi.tv)
(this client is not developed nor officially supported by sledovanitv.cz)

## NAS recordings (this fork)

Fork of [palinek/pvr.sledovanitv.cz](https://github.com/palinek/pvr.sledovanitv.cz) (branch `Omega`, Kodi 21) that can
save a show to a folder on a NAS instead of the sledovanitv.cz cloud. The cloud recording stays available.

- Set **NAS recordings → Folder** in the add-on's settings (any path Kodi can write to, e.g. `smb://nas/share/recordings/`).
  Empty = feature off, the add-on behaves like upstream.
- With the folder set, the Guide's **Record** creates a *Record to the NAS* timer (a second timer type next to the three
  cloud ones; *Add timer* in the info dialog lets you pick the cloud type). **"Record" saves to the NAS by default** can be
  switched off to make the cloud the default instead.
- Nothing is captured live. Once the show is over (scheduled end + the channel's post-roll + 2 min) the add-on downloads it
  from the sledovanitv.cz replay archive (HLS, plain MPEG-TS segments) into
  `<folder>/<Title>/<Title> - <date> <time> - <channel>.ts` (+ `.nfo`), trimmed to the real end of the show. Failed
  downloads are retried until the archive drops the show (`availableTo`, 7 or 30 days depending on the channel).
- Finished recordings are listed in Kodi's *Recordings* under *NAS*; deleting one deletes the files.
- DRM channels (fMP4/Widevine) and PIN-locked channels cannot be saved.
- State lives in `special://masterprofile/addon_data/pvr.sledovanitv.cz/nas.json`, shared by all Kodi profiles.
- One-time recordings only (no series rules). Quality is the highest variant not above the *Quality* setting
  (variants are only offered when the instance logs in with `h265`/`adaptive`).

Code: `src/NasRecorder.*` (worker thread, download), `src/NasStore.*` (state, scheduling, naming, no Kodi API),
`src/Hls.*` (playlist parsing, no Kodi API); the hooks into the PVR API are in `src/Data.cpp`.
Version `21.99.0` so the official repository never replaces it.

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
