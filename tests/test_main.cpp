// Minimal test harness (no external framework): CHECK / CHECK_EQ, exit code != 0 on any failure.
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>

#include <json/json.h>

#include "Hls.h"
#include "NasStore.h"

using namespace sledovanitvcz;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                                      \
  do                                                                                     \
  {                                                                                      \
    ++g_checks;                                                                          \
    if (!(cond))                                                                         \
    {                                                                                    \
      ++g_failures;                                                                      \
      std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond << std::endl; \
    }                                                                                    \
  } while (0)

#define CHECK_EQ(a, b)                                                                                 \
  do                                                                                                   \
  {                                                                                                    \
    ++g_checks;                                                                                        \
    const auto va = (a);                                                                               \
    const auto vb = (b);                                                                               \
    if (!(va == vb))                                                                                   \
    {                                                                                                  \
      ++g_failures;                                                                                    \
      std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK_EQ failed: " #a " == " #b << "\n   left:  " \
                << va << "\n   right: " << vb << std::endl;                                            \
    }                                                                                                  \
  } while (0)

static std::string ReadFixture(const std::string& name)
{
  std::ifstream f(std::string(FIXTURE_DIR) + "/" + name, std::ios::binary);
  if (!f)
  {
    std::cerr << "cannot read fixture " << name << std::endl;
    std::exit(2);
  }
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

static bool ValidUtf8(const std::string& s)
{
  size_t i = 0;
  while (i < s.size())
  {
    const unsigned char c = s[i];
    const size_t n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
    if (n == 0 || i + n > s.size())
      return false;
    for (size_t k = 1; k < n; ++k)
      if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80)
        return false;
    i += n;
  }
  return true;
}

// ---- Hls ----------------------------------------------------------------------------------------------------

static void TestIsoTime()
{
  const time_t expected = 1797665654; // 2026-12-19T07:34:14Z
  CHECK_EQ(hls::ParseIsoTime("2026-12-19T08:34:14.013+0100"), expected); // the form sledovanitv.cz sends
  CHECK_EQ(hls::ParseIsoTime("2026-12-19T08:34:14+01:00"), expected);
  CHECK_EQ(hls::ParseIsoTime("2026-12-19T07:34:14Z"), expected);
  CHECK_EQ(hls::ParseIsoTime("2026-12-19T02:34:14-0500"), expected);
  CHECK_EQ(hls::ParseIsoTime("2026-12-19T07:34:14"), expected); // no zone: taken as UTC
  CHECK_EQ(hls::ParseIsoTime("nonsense"), static_cast<time_t>(0));
  CHECK_EQ(hls::ParseIsoTime(""), static_cast<time_t>(0));
}

static void TestResolveUri()
{
  const std::string base = "https://cdn.example/moderntv/stream/prima/41-hls/storage-media.m3u8?t=abc/def";
  CHECK_EQ(hls::ResolveUri(base, "1797-seg.ts?t=x"), std::string("https://cdn.example/moderntv/stream/prima/41-hls/1797-seg.ts?t=x"));
  CHECK_EQ(hls::ResolveUri(base, "/abs/seg.ts"), std::string("https://cdn.example/abs/seg.ts"));
  CHECK_EQ(hls::ResolveUri(base, "//other.example/seg.ts"), std::string("https://other.example/seg.ts"));
  CHECK_EQ(hls::ResolveUri(base, "https://third.example/a.ts"), std::string("https://third.example/a.ts"));
  CHECK_EQ(hls::ResolveUri("https://host.example", "seg.ts"), std::string("https://host.example/seg.ts"));
  CHECK_EQ(hls::ResolveUri("https://host.example/a/b.m3u8", "seg.ts"), std::string("https://host.example/a/seg.ts"));
}

static void TestMasterPlaylist()
{
  const std::string text = ReadFixture("master-h265-adaptive.m3u8");
  CHECK(hls::IsMasterPlaylist(text));
  CHECK(!hls::IsMasterPlaylist(ReadFixture("media-vod-ts.m3u8")));

  const auto variants = hls::ParseMasterPlaylist(text);
  CHECK_EQ(variants.size(), static_cast<size_t>(4));
  CHECK_EQ(variants[0].bandwidth, 6557000L);
  CHECK_EQ(variants[0].averageBandwidth, 3347000L);
  CHECK_EQ(variants[0].Rate(), 3347000L); // the average wins over the peak
  CHECK_EQ(variants[0].resolution, std::string("1920x1080"));
  CHECK(variants[0].uri.find("/41-hls/storage-media.m3u8") != std::string::npos);
  CHECK(variants[3].uri.find("/1-hls/storage-media.m3u8") != std::string::npos);

  CHECK_EQ(hls::ChooseVariant(variants, 0)->Rate(), 3347000L);       // best
  CHECK_EQ(hls::ChooseVariant(variants, 2000000)->Rate(), 1742000L); // highest not above 2 Mbit/s
  CHECK_EQ(hls::ChooseVariant(variants, 1000000)->Rate(), 939000L);
  CHECK_EQ(hls::ChooseVariant(variants, 100000)->Rate(), 404000L);   // nothing fits: the lowest
  CHECK(hls::ChooseVariant({}, 0) == nullptr);

  // a master without AVERAGE-BANDWIDTH falls back to BANDWIDTH
  const auto plain = hls::ParseMasterPlaylist("#EXTM3U\n#EXT-X-STREAM-INF:PROGRAM-ID=1,BANDWIDTH=6557000,RESOLUTION=1920x1080\nhttps://x/y.m3u8\n");
  CHECK_EQ(plain.size(), static_cast<size_t>(1));
  CHECK_EQ(plain[0].Rate(), 6557000L);
}

static void TestMediaPlaylist()
{
  hls::MediaPlaylist pl;
  CHECK(hls::ParseMediaPlaylist(ReadFixture("media-vod-ts.m3u8"), pl));
  CHECK_EQ(pl.segments.size(), static_cast<size_t>(435));
  CHECK(pl.endList);
  CHECK(pl.vod);
  CHECK(!pl.encrypted);
  CHECK(!pl.fragmented);
  CHECK_EQ(pl.segments[0].start, static_cast<time_t>(1797665654));
  CHECK_EQ(pl.segments[1].start, static_cast<time_t>(1797665664));
  CHECK_EQ(pl.segments[0].duration, 10.0);
  CHECK_EQ(pl.segments[0].uri, std::string("1797665656-002a-06776225-05457265.ts?t=REDACTED"));
  CHECK_EQ(hls::Duration(pl, 435), 4350.0);

  hls::MediaPlaylist drm;
  CHECK(hls::ParseMediaPlaylist(ReadFixture("media-drm-fmp4.m3u8"), drm));
  CHECK(drm.encrypted);
  CHECK(drm.fragmented);
  CHECK_EQ(drm.segments.size(), static_cast<size_t>(2));

  hls::MediaPlaylist bad;
  CHECK(!hls::ParseMediaPlaylist("<html>error</html>", bad));
  CHECK(!hls::ParseMediaPlaylist("", bad));

  // METHOD=NONE is not encryption; a live playlist has no ENDLIST
  hls::MediaPlaylist live;
  CHECK(hls::ParseMediaPlaylist("#EXTM3U\n#EXT-X-KEY:METHOD=NONE\n#EXTINF:6.0,\na.ts\n#EXTINF:6.0,\nb.ts\n", live));
  CHECK(!live.encrypted);
  CHECK(!live.endList);
  CHECK_EQ(live.segments.size(), static_cast<size_t>(2));
  // CRLF line endings
  hls::MediaPlaylist crlf;
  CHECK(hls::ParseMediaPlaylist("#EXTM3U\r\n#EXTINF:6.0,\r\na.ts\r\n#EXT-X-ENDLIST\r\n", crlf));
  CHECK_EQ(crlf.segments.size(), static_cast<size_t>(1));
  CHECK_EQ(crlf.segments[0].uri, std::string("a.ts"));
  CHECK(crlf.endList);
}

static void TestSegmentsUntil()
{
  hls::MediaPlaylist pl;
  hls::ParseMediaPlaylist(ReadFixture("media-vod-ts.m3u8"), pl);

  // actualEndTime 09:40:45+0100 plus the 2 min margin = 09:42:45+0100: segments starting at :14 + 10 s * i
  const time_t until = hls::ParseIsoTime("2026-12-19T09:42:45+0100");
  CHECK_EQ(until, static_cast<time_t>(1797669765));
  CHECK_EQ(hls::SegmentsUntil(pl, until), static_cast<size_t>(412)); // 0..411 start before it, 412 starts at 09:42:54
  CHECK_EQ(hls::Duration(pl, hls::SegmentsUntil(pl, until)), 4120.0);
  CHECK_EQ(hls::SegmentsUntil(pl, 1), static_cast<size_t>(1));            // before the first: at least one
  CHECK_EQ(hls::SegmentsUntil(pl, until + 100000), static_cast<size_t>(435)); // after the last: everything

  hls::MediaPlaylist empty;
  CHECK_EQ(hls::SegmentsUntil(empty, until), static_cast<size_t>(0));

  // no timestamps at all: keep everything
  hls::MediaPlaylist untimed;
  hls::ParseMediaPlaylist("#EXTM3U\n#EXTINF:10,\na.ts\n#EXTINF:10,\nb.ts\n#EXT-X-ENDLIST\n", untimed);
  CHECK_EQ(hls::SegmentsUntil(untimed, until), static_cast<size_t>(2));

  // timestamp only on the first segment: the rest is extrapolated from the durations
  hls::MediaPlaylist partial;
  hls::ParseMediaPlaylist("#EXTM3U\n#EXT-X-PROGRAM-DATE-TIME:2026-12-19T07:00:00Z\n#EXTINF:10,\na.ts\n#EXTINF:10,\nb.ts\n#EXTINF:10,\nc.ts\n", partial);
  const time_t t0 = hls::ParseIsoTime("2026-12-19T07:00:00Z");
  CHECK_EQ(hls::SegmentsUntil(partial, t0 + 15), static_cast<size_t>(2)); // a (0 s) and b (10 s) start before 15 s
  CHECK_EQ(hls::SegmentsUntil(partial, t0 + 30), static_cast<size_t>(3));
}

// ---- NasStore -----------------------------------------------------------------------------------------------

static NasTimer MakeTimer(const std::string& eventId)
{
  NasTimer t;
  t.eventId = eventId;
  t.channelId = "primafamily";
  t.channelName = "Prima";
  t.channelUid = 42;
  t.broadcastId = 1797665640;
  t.title = "Máme rádi \"Česko\" & <spol.>";
  t.plot = "Řádek 1\nŘádek 2";
  t.start = 1797665640;
  t.end = 1797669600;
  t.availableTo = 1798270440;
  t.padAfter = 360;
  return t;
}

static void TestStore()
{
  int saves = 0;
  std::string last;
  NasStore store([&](const std::string& json) {
    ++saves;
    last = json;
    return true;
  });

  const int id1 = store.AddTimer(MakeTimer("channelEvent:primafamily:AAA"));
  const int id2 = store.AddTimer(MakeTimer("channelEvent:primafamily:BBB"));
  CHECK(id1 > 0 && id2 > id1);
  CHECK_EQ(saves, 2);
  CHECK(store.HasEvent("channelEvent:primafamily:AAA"));
  CHECK(!store.HasEvent("channelEvent:primafamily:ZZZ"));
  CHECK(!store.HasEvent(""));

  NasTimer t;
  CHECK(store.GetTimer(id1, t));
  t.state = NasTimer::FAILED;
  t.attempts = 3;
  t.lastError = "no timeshift";
  CHECK(store.UpdateTimer(t));
  CHECK_EQ(saves, 3);

  NasRecording r;
  r.eventId = "channelEvent:primafamily:AAA";
  r.title = t.title;
  r.channelName = "Prima";
  r.start = t.start;
  r.duration = 3960;
  r.path = "smb://nas/Public/video/recordings/X/X - 2026-12-19 08.34 - Prima.ts";
  const int rid = store.AddRecording(r);
  CHECK(rid > id2);
  CHECK(store.RemoveTimer(id1));
  CHECK(!store.RemoveTimer(id1));
  CHECK(store.HasEvent("channelEvent:primafamily:AAA")); // still known through its recording

  // the document survives a round trip, including quotes, markup and non-ASCII text
  NasStore copy;
  CHECK(copy.Load(last));
  CHECK_EQ(copy.Timers().size(), static_cast<size_t>(1));
  CHECK_EQ(copy.Recordings().size(), static_cast<size_t>(1));
  NasTimer t2;
  CHECK(copy.GetTimer(id2, t2));
  CHECK_EQ(t2.title, MakeTimer("").title);
  CHECK_EQ(t2.plot, MakeTimer("").plot);
  CHECK_EQ(t2.availableTo, static_cast<time_t>(1798270440));
  CHECK_EQ(t2.padAfter, 360);
  NasRecording r2;
  CHECK(copy.GetRecording(rid, r2));
  CHECK_EQ(r2.path, r.path);
  CHECK_EQ(r2.duration, 3960);
  CHECK(last.find("Máme rádi") != std::string::npos); // written as UTF-8, not \u escapes

  // ids are never reused, also across a reload
  const int id3 = copy.AddTimer(MakeTimer("channelEvent:primafamily:CCC"));
  CHECK(id3 > rid);

  // garbage leaves the store untouched
  CHECK(!copy.Load("not json"));
  CHECK(!copy.Load("[1,2]"));
  CHECK_EQ(copy.Timers().size(), static_cast<size_t>(2));

  NasRecording removed;
  CHECK(copy.RemoveRecording(rid, &removed));
  CHECK_EQ(removed.path, r.path);
  CHECK(!copy.GetRecording(rid, removed));
}

static void TestSchedule()
{
  NasTimer t = MakeTimer("e");
  t.end = 1000;
  t.padAfter = 360;
  t.availableTo = 0;
  CHECK_EQ(NasReadyAt(t), static_cast<time_t>(1000 + 360 + NAS_SETTLE_SECONDS));
  CHECK(!NasIsDue(t, 1479));
  CHECK(NasIsDue(t, 1480));

  t.nextTry = 2000; // a retry back-off later than "ready"
  CHECK(!NasIsDue(t, 1999));
  CHECK(NasIsDue(t, 2000));

  t.state = NasTimer::RECORDING;
  CHECK(!NasIsDue(t, 5000));
  t.state = NasTimer::FAILED;
  CHECK(!NasIsDue(t, 5000));

  // retry delay: short while the archive copy may still be completing, long afterwards
  t.state = NasTimer::SCHEDULED;
  CHECK_EQ(NasNextTry(t, 1500), static_cast<time_t>(1500 + NAS_RETRY_SOON_SECONDS));
  CHECK_EQ(NasNextTry(t, 1480 + 3600), static_cast<time_t>(1480 + 3600 + NAS_RETRY_LATER_SECONDS));
  // ... and ever longer the more often it failed (a recording the provider refuses is not asked for all night)
  const time_t late = 1480 + 7200;
  t.attempts = 3;
  CHECK_EQ(NasNextTry(t, late), static_cast<time_t>(late + NAS_RETRY_LATER_SECONDS));
  t.attempts = 4;
  CHECK_EQ(NasNextTry(t, late), static_cast<time_t>(late + 2 * NAS_RETRY_LATER_SECONDS));
  t.attempts = 6;
  CHECK_EQ(NasNextTry(t, late), static_cast<time_t>(late + 8 * NAS_RETRY_LATER_SECONDS));
  t.attempts = 12;
  CHECK_EQ(NasNextTry(t, late), static_cast<time_t>(late + NAS_RETRY_MAX_SECONDS));
  t.attempts = 500;
  CHECK_EQ(NasNextTry(t, late), static_cast<time_t>(late + NAS_RETRY_MAX_SECONDS));
  CHECK_EQ(NasNextTry(t, 1500), static_cast<time_t>(1500 + NAS_RETRY_SOON_SECONDS)); // still soon right after the show
  t.attempts = 0;

  // downloads wait while full-screen video is on: Kodi's window ids
  CHECK(NasIsWatchingWindow(12005));  // WINDOW_FULLSCREEN_VIDEO
  CHECK(NasIsWatchingWindow(10800));  // WINDOW_FULLSCREEN_LIVETV
  CHECK(!NasIsWatchingWindow(10000)); // home
  CHECK(!NasIsWatchingWindow(10702)); // TV guide
  CHECK(!NasIsWatchingWindow(12006)); // music visualisation
  CHECK(!NasIsWatchingWindow(0));

  // expiry: the archive's own deadline, else 6 days after the end
  t.availableTo = 5000;
  CHECK(!NasIsExpired(t, 5000));
  CHECK(NasIsExpired(t, 5001));
  t.availableTo = 0;
  CHECK(!NasIsExpired(t, 1000 + 6 * 86400));
  CHECK(NasIsExpired(t, 1000 + 6 * 86400 + 1));
}

static void TestNaming()
{
  CHECK_EQ(NasSafeName("Máme rádi Česko: Díl 1/2?"), std::string("Máme rádi Česko Díl 1 2"));
  CHECK_EQ(NasSafeName("A  \t B"), std::string("A B"));
  CHECK_EQ(NasSafeName("  .skryté. "), std::string("skryté"));
  CHECK_EQ(NasSafeName("???"), std::string("Recording"));
  CHECK_EQ(NasSafeName(""), std::string("Recording"));
  CHECK_EQ(NasSafeName("a\\b|c\"d<e>f*g"), std::string("a b c d e f g"));

  std::string longTitle;
  for (int i = 0; i < 60; ++i)
    longTitle += "č"; // 2 bytes each
  const std::string cut = NasSafeName(longTitle, 99);  // an odd limit would split the last character
  CHECK(cut.size() <= 99);
  CHECK(ValidUtf8(cut));
  CHECK(!cut.empty());

  // local time in Prague (POSIX TZ rule, no tzdata needed): 2026-12-19 07:34Z is 08:34 CET
  setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
  tzset();
  CHECK_EQ(NasFileBaseName("Autosalon.tv", 1797665640, "Prima"), std::string("Autosalon.tv - 2026-12-19 08.34 - Prima"));
  CHECK_EQ(NasFileBaseName("Film: Akce", 1797665640, ""), std::string("Film Akce - 2026-12-19 08.34"));
  // summer time
  CHECK_EQ(NasFileBaseName("X", 1782282840, "ČT1"), std::string("X - 2026-06-24 08.34 - ČT1")); // 06:34Z is 08:34 CEST

  NasRecording r;
  r.title = "Tom & Jerry <show>";
  r.plot = "He said \"hi\"";
  r.channelName = "Prima";
  r.start = 1797665640;
  r.duration = 3960;
  const std::string nfo = NasBuildNfo(r);
  CHECK(nfo.find("<title>Tom &amp; Jerry &lt;show&gt;</title>") != std::string::npos);
  CHECK(nfo.find("<plot>He said &quot;hi&quot;</plot>") != std::string::npos);
  CHECK(nfo.find("<aired>2026-12-19</aired>") != std::string::npos);
  CHECK(nfo.find("<runtime>66</runtime>") != std::string::npos);
  CHECK(nfo.find("<studio>Prima</studio>") != std::string::npos);
}


static void TestShowName()
{
  // real cloud titles
  CHECK_EQ(NasShowName("Tlapková patrola / 30.09.2026, 10:30"), std::string("Tlapková patrola"));
  CHECK_EQ(NasShowName("Gerta Schnirch (S1E2): Episode 2"), std::string("Gerta Schnirch"));
  CHECK_EQ(NasShowName("Gerta Schnirch (1)"), std::string("Gerta Schnirch"));
  CHECK_EQ(NasShowName("Šťastné a zběsilé (2001)"), std::string("Šťastné a zběsilé"));
  // left alone
  CHECK_EQ(NasShowName("Hlavní zprávy"), std::string("Hlavní zprávy"));
  CHECK_EQ(NasShowName("Show (Special)"), std::string("Show (Special)"));
  CHECK_EQ(NasShowName("A / B / C"), std::string("A"));
  CHECK_EQ(NasShowName(" / odd"), std::string(" / odd")); // never an empty name
  CHECK_EQ(NasShowName(""), std::string(""));
}

static CloudRecordInfo Cloud(const std::string& id, time_t start, time_t expires)
{
  CloudRecordInfo r;
  r.id = id;
  r.start = start;
  r.expires = expires;
  r.finished = true;
  return r;
}

static void TestAutoSave()
{
  const time_t now = 1000000;
  const time_t day = 86400;
  auto none = [](const std::string&) { return false; };

  std::vector<CloudRecordInfo> recs = {
    Cloud("late", 300, now + 2 * day),   // expires in 2 days
    Cloud("soon", 100, now + day / 2),   // expires in 12 hours
    Cloud("far", 200, now + 30 * day),   // nowhere near
    Cloud("gone", 50, now - 10),         // already expired
  };

  auto ids = NasPickAutoSave(recs, now, 3, none);
  CHECK_EQ(ids.size(), static_cast<size_t>(2));
  CHECK_EQ(ids[0], std::string("soon")); // oldest (= earliest expiry) first
  CHECK_EQ(ids[1], std::string("late"));

  CHECK_EQ(NasPickAutoSave(recs, now, 1, none).size(), static_cast<size_t>(1)); // only "soon"
  CHECK_EQ(NasPickAutoSave(recs, now, 0, none).size(), static_cast<size_t>(0)); // 0 = off
  CHECK_EQ(NasPickAutoSave(recs, now, -5, none).size(), static_cast<size_t>(0));

  // the window edge: exactly N days left is not "within N days"
  std::vector<CloudRecordInfo> edge = {Cloud("e", 1, now + 3 * day)};
  CHECK_EQ(NasPickAutoSave(edge, now, 3, none).size(), static_cast<size_t>(0));
  CHECK_EQ(NasPickAutoSave(edge, now, 4, none).size(), static_cast<size_t>(1));

  // skipped: unfinished, DRM, locked, no known expiry, already handled
  std::vector<CloudRecordInfo> skip = {Cloud("a", 1, now + day), Cloud("b", 2, now + day), Cloud("c", 3, now + day),
                                       Cloud("d", 4, now + day), Cloud("e", 5, now + day), Cloud("ok", 6, now + day)};
  skip[0].finished = false;
  skip[1].drm = true;
  skip[2].locked = true;
  skip[3].expires = 0;
  auto handled = [](const std::string& id) { return id == "e"; };
  ids = NasPickAutoSave(skip, now, 3, handled);
  CHECK_EQ(ids.size(), static_cast<size_t>(1));
  CHECK_EQ(ids[0], std::string("ok"));
  CHECK(NasPickAutoSave({}, now, 3, none).empty());
}

static void TestStoreCloudSources()
{
  int saves = 0;
  std::string last;
  NasStore store([&](const std::string& json) {
    ++saves;
    last = json;
    return true;
  });

  NasTimer t = MakeTimer("");
  t.recordId = "1022641790";
  t.showName = "Tlapková patrola";
  const int tid = store.AddTimer(t);
  CHECK(store.HasSource("1022641790"));
  CHECK(!store.HasSavedCopy("1022641790")); // queued, not saved yet
  CHECK(!store.HasSource("999"));
  CHECK(!store.HasSource(""));
  CHECK(!store.IsHandled("1022641790"));

  store.MarkHandled("1022641790");
  store.MarkHandled("1022641790"); // idempotent
  store.MarkHandled("555");
  store.MarkHandled("");           // ignored
  CHECK(store.IsHandled("1022641790"));
  CHECK(!store.IsHandled(""));

  NasRecording r;
  r.sourceId = "1022641790";
  r.title = "Tlapková patrola / 30.09.2026, 10:30";
  r.path = "smb://nas/x.ts";
  store.AddRecording(r);
  CHECK(store.RemoveTimer(tid));
  CHECK(store.HasSource("1022641790"));    // through its recording
  CHECK(store.HasSavedCopy("1022641790"));

  // the original in the cloud may go only when the copy is in the library or remuxed, not while it is a .ts
  {
    NasStore s;
    NasRecording c;
    c.sourceId = "7";
    c.path = "smb://nas/x.ts";
    c.id = s.AddRecording(c);
    CHECK(!s.IsCopyFinished("7"));
    CHECK(!s.IsCopyFinished(""));
    CHECK(!s.IsCopyFinished("8"));
    c.filed = true;
    CHECK(s.UpdateRecording(c));
    CHECK(s.IsCopyFinished("7"));
    c.filed = false;
    c.path = "smb://nas/x.mkv";
    CHECK(s.UpdateRecording(c));
    CHECK(s.IsCopyFinished("7"));
    NasTimer again = MakeTimer("");
    again.recordId = "7";
    const int againId = s.AddTimer(again);
    CHECK(!s.IsCopyFinished("7")); // queued once more
    CHECK(s.RemoveTimer(againId));
    CHECK(s.IsCopyFinished("7"));
  }

  // round trip keeps recordId/showName/sourceId/handled
  NasStore copy;
  CHECK(copy.Load(last));
  CHECK(copy.IsHandled("555"));
  CHECK(copy.HasSavedCopy("1022641790"));
  NasTimer back;
  NasStore withTimer;
  const int id2 = withTimer.AddTimer(t);
  CHECK(NasStore().Load(withTimer.ToJson()));
  NasStore reloaded;
  reloaded.Load(withTimer.ToJson());
  CHECK(reloaded.GetTimer(id2, back));
  CHECK_EQ(back.recordId, std::string("1022641790"));
  CHECK_EQ(back.showName, std::string("Tlapková patrola"));

  // handled ids that left the cloud are forgotten, the others stay
  copy.PruneHandled({"1022641790"});
  CHECK(copy.IsHandled("1022641790"));
  CHECK(!copy.IsHandled("555"));

  // deleting the NAS copy keeps the id handled (auto-save must not fetch it again) but frees it for an explicit save
  NasRecording gone;
  CHECK(copy.RemoveRecording(copy.Recordings()[0].id, &gone));
  CHECK(copy.IsHandled("1022641790"));
  CHECK(!copy.HasSource("1022641790"));
}

static void TestOldDocument()
{
  // a nas.json written by 21.99.0, before recordId/showName/sourceId/handled existed
  const std::string old = R"({"version":1,"nextId":5,"timers":[{"id":3,"eventId":"e1","title":"T","start":10,"end":20,"state":0}],
    "recordings":[{"id":4,"eventId":"e0","title":"R","path":"smb://nas/r.ts","duration":300}]})";
  NasStore store;
  CHECK(store.Load(old));
  NasTimer t;
  CHECK(store.GetTimer(3, t));
  CHECK_EQ(t.eventId, std::string("e1"));
  CHECK(t.recordId.empty());
  CHECK(t.showName.empty());
  CHECK(t.target.empty());
  CHECK(!t.meta.valid);
  CHECK_EQ(store.Recordings().size(), static_cast<size_t>(1));
  CHECK(store.Recordings()[0].sourceId.empty());
  CHECK(!store.Recordings()[0].filed);
  CHECK(!store.Recordings()[0].meta.valid);
  CHECK(!store.IsHandled("anything"));
  CHECK(store.HasEvent("e0"));
  CHECK(store.AddTimer(MakeTimer("e2")) >= 5); // ids continue after the old ones
}


// ---- filing into the library ---------------------------------------------------------------------------------

static NasMeta ParseFixture(const std::string& name, const std::string& fallbackTitle = std::string())
{
  NasMeta meta;
  CHECK(NasParseEpgEvent(ReadFixture("epg-event-" + name + ".json"), fallbackTitle, meta));
  return meta;
}

static void TestEpisodeParsing()
{
  CHECK_EQ(NasParseSeason("The Simpsons, Season 5"), 5);
  CHECK_EQ(NasParseSeason("Gerta Schnirch, Season 12"), 12);
  CHECK_EQ(NasParseSeason("The Simpsons"), 0);
  CHECK_EQ(NasParseSeason("Show, Season 5 extras"), 0);

  int season = -1, episode = -1;
  CHECK(NasParseEpisodeMarker("Gerta Schnirch (2)", season, episode));
  CHECK_EQ(season, 0);
  CHECK_EQ(episode, 2);
  CHECK(NasParseEpisodeMarker("Simpsonovi V (18)", season, episode));
  CHECK_EQ(episode, 18);
  CHECK(NasParseEpisodeMarker("Gerta Schnirch (S1E2): Episode 2", season, episode));
  CHECK_EQ(season, 1);
  CHECK_EQ(episode, 2);
  CHECK(!NasParseEpisodeMarker("Tlapkova patrola X", season, episode));
  CHECK(!NasParseEpisodeMarker("Noc na Karlstejne (1973)", season, episode)); // a year is not an episode
  CHECK(!NasParseEpisodeMarker("Show (0)", season, episode));
  CHECK(!NasParseEpisodeMarker("Show (S1)", season, episode));
  CHECK(!NasParseEpisodeMarker("", season, episode));
}

static void TestEpgEvent()
{
  NasMeta none;
  CHECK(!NasParseEpgEvent("not json", "", none));
  CHECK(!NasParseEpgEvent("{\"status\":0,\"error\":\"bad detail\"}", "", none));

  const NasMeta gerta = ParseFixture("gerta");
  CHECK(gerta.valid);
  CHECK_EQ(gerta.rule, std::string("series"));
  CHECK_EQ(gerta.series, std::string("Gerta Schnirch"));
  CHECK_EQ(gerta.seriesTitle, std::string("Gerta Schnirch, Season 1"));
  CHECK_EQ(gerta.season, 1);
  CHECK_EQ(gerta.episode, 2);
  CHECK_EQ(gerta.genres.size(), static_cast<size_t>(1));
  CHECK_EQ(gerta.genres[0], std::string("Drama"));
  CHECK_EQ(gerta.year, 0);
  CHECK(!gerta.description.empty());
  CHECK(!gerta.posterUrl.empty());

  const NasMeta simpsons = ParseFixture("simpsons");
  CHECK_EQ(simpsons.series, std::string("The Simpsons"));
  CHECK_EQ(simpsons.seriesYear, 1989);
  CHECK_EQ(simpsons.year, 1994);
  CHECK_EQ(simpsons.season, 5);
  CHECK_EQ(simpsons.episode, 18); // from the title, not from the API's "episode" field

  const NasMeta paw = ParseFixture("paw");
  CHECK_EQ(paw.rule, std::string("tvshow"));
  CHECK_EQ(paw.series, std::string("Tlapková patrola"));
  CHECK_EQ(paw.season, 0);
  CHECK_EQ(paw.episode, 0);
  CHECK_EQ(paw.year, 0);

  const NasMeta grinch = ParseFixture("grinch");
  CHECK(grinch.rule.empty());
  CHECK_EQ(grinch.year, 2000);
  CHECK(grinch.series.empty());
  CHECK_EQ(grinch.genres.size(), static_cast<size_t>(4));

  // a cloud recording title can name the episode when the event title does not
  const NasMeta fromRecording = ParseFixture("paw", "Tlapkova patrola (S3E7): Pups");
  CHECK_EQ(fromRecording.season, 3);
  CHECK_EQ(fromRecording.episode, 7);
}

static void TestGuessTarget()
{
  CHECK_EQ(NasGuessTarget(NasMeta(), "ct1"), std::string(NAS_TARGET_RECORDINGS)); // nothing known
  CHECK_EQ(NasGuessTarget(ParseFixture("gerta"), "ct1"), std::string(NAS_TARGET_SHOW_GROWNUPS));
  CHECK_EQ(NasGuessTarget(ParseFixture("simpsons"), "primacool"), std::string(NAS_TARGET_SHOW_GROWNUPS)); // a cartoon, but not for kids
  CHECK_EQ(NasGuessTarget(ParseFixture("paw"), "ctdecko"), std::string(NAS_TARGET_SHOW_KIDS));
  CHECK_EQ(NasGuessTarget(ParseFixture("grinch"), "novacinema"), std::string(NAS_TARGET_MOVIE_KIDS)); // Family
  CHECK_EQ(NasGuessTarget(ParseFixture("karlstejn"), "ct1"), std::string(NAS_TARGET_MOVIE_GROWNUPS));
  CHECK_EQ(NasGuessTarget(ParseFixture("nocategory"), "ctdecko"), std::string(NAS_TARGET_RECORDINGS)); // a break in the programme

  CHECK(NasIsTarget(NAS_TARGET_SHOW_KIDS));
  CHECK(!NasIsTarget(""));
  CHECK(!NasIsTarget("series"));
  CHECK_EQ(NasTargetCategory(NAS_TARGET_MOVIE_KIDS), std::string("movie"));
  CHECK_EQ(NasTargetCategory(NAS_TARGET_SHOW_GROWNUPS), std::string("episode"));
  CHECK_EQ(NasTargetCategory(NAS_TARGET_RECORDINGS), std::string("recordings"));
  CHECK(NasTargetKids(NAS_TARGET_SHOW_KIDS));
  CHECK(NasTargetKids(NAS_TARGET_MOVIE_KIDS));
  CHECK(!NasTargetKids(NAS_TARGET_SHOW_GROWNUPS));
  CHECK(!NasTargetKids(NAS_TARGET_RECORDINGS));
}

static void TestJobFile()
{
  NasRecording rec;
  rec.eventId = "ct1:2026-10-18-288b";
  rec.sourceId = "1036579579";
  rec.title = "Gerta Schnirch (S1E2): Episode 2";
  rec.showName = "Gerta Schnirch";
  rec.plot = "short plot";
  rec.channelId = "ct1";
  rec.channelName = "\xC4\x8C" "T1";
  rec.start = 1792347540;
  rec.duration = 6060;
  rec.meta = ParseFixture("gerta");

  const std::string text = NasBuildJob(rec, NAS_TARGET_SHOW_GROWNUPS, "Gerta Schnirch - 2026-10-18 20.19 - \xC4\x8C" "T1.ts");
  Json::Value job;
  Json::CharReaderBuilder builder;
  std::string errors;
  std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
  CHECK(reader->parse(text.data(), text.data() + text.size(), &job, &errors));
  CHECK_EQ(job["version"].asInt(), 1);
  CHECK_EQ(job["file"].asString(), std::string("Gerta Schnirch - 2026-10-18 20.19 - \xC4\x8C" "T1.ts"));
  CHECK_EQ(job["target"].asString(), std::string("show-grownups"));
  CHECK_EQ(job["category"].asString(), std::string("episode"));
  CHECK(!job["kids"].asBool());
  CHECK_EQ(job["showName"].asString(), std::string("Gerta Schnirch"));
  CHECK_EQ(job["series"].asString(), std::string("Gerta Schnirch"));
  CHECK_EQ(job["season"].asInt(), 1);
  CHECK_EQ(job["episode"].asInt(), 2);
  CHECK_EQ(job["recordId"].asString(), std::string("1036579579"));
  CHECK_EQ(job["duration"].asInt(), 6060);
  CHECK_EQ(job["start"].asInt64(), static_cast<Json::Int64>(1792347540));
  CHECK_EQ(job["startLocal"].asString().size(), static_cast<size_t>(16)); // "YYYY-MM-DD HH:MM"
  CHECK_EQ(job["genres"][0].asString(), std::string("Drama"));
  CHECK_EQ(job["plot"].asString(), rec.meta.description); // the full text from the backend wins over the short one

  // without metadata the job still names the show
  NasRecording bare;
  bare.title = "Wetter";
  const std::string bareText = NasBuildJob(bare, NAS_TARGET_RECORDINGS, "Wetter.ts");
  CHECK(reader->parse(bareText.data(), bareText.data() + bareText.size(), &job, &errors));
  CHECK_EQ(job["showName"].asString(), std::string("Wetter"));
  CHECK_EQ(job["category"].asString(), std::string("recordings"));
  CHECK_EQ(job["season"].asInt(), 0);
}

static void TestStoreMeta()
{
  NasStore store;
  NasTimer t = MakeTimer("e1");
  t.target = NAS_TARGET_SHOW_KIDS;
  t.meta = ParseFixture("paw");
  const int id = store.AddTimer(t);
  NasRecording r;
  r.title = "Tlapkova patrola";
  r.meta = ParseFixture("simpsons");
  r.filed = true;
  const int rid = store.AddRecording(r);

  NasStore copy;
  CHECK(copy.Load(store.ToJson()));
  NasTimer back;
  CHECK(copy.GetTimer(id, back));
  CHECK_EQ(back.target, std::string(NAS_TARGET_SHOW_KIDS));
  CHECK(back.meta.valid);
  CHECK_EQ(back.meta.series, std::string("Tlapková patrola"));
  NasRecording rback;
  CHECK(copy.GetRecording(rid, rback));
  CHECK(rback.filed);
  CHECK_EQ(rback.meta.season, 5);
  CHECK_EQ(rback.meta.episode, 18);
  CHECK_EQ(rback.meta.genres.size(), static_cast<size_t>(2));

  rback.filed = false;
  CHECK(copy.UpdateRecording(rback));
  CHECK(!copy.Recordings()[0].filed);
  NasRecording missing;
  missing.id = 999;
  CHECK(!copy.UpdateRecording(missing));
}

int main()
{
  TestIsoTime();
  TestResolveUri();
  TestMasterPlaylist();
  TestMediaPlaylist();
  TestSegmentsUntil();
  TestStore();
  TestSchedule();
  TestNaming();
  TestShowName();
  TestAutoSave();
  TestStoreCloudSources();
  TestOldDocument();
  TestEpisodeParsing();
  TestEpgEvent();
  TestGuessTarget();
  TestJobFile();
  TestStoreMeta();
  std::cout << g_checks << " checks, " << g_failures << " failed" << std::endl;
  return g_failures ? 1 : 0;
}
