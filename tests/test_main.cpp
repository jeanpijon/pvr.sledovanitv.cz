// Minimal test harness (no external framework): CHECK / CHECK_EQ, exit code != 0 on any failure.
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>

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
  std::cout << g_checks << " checks, " << g_failures << " failed" << std::endl;
  return g_failures ? 1 : 0;
}
