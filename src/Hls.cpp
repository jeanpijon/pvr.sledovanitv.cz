/*
 *  This Program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 */

#include "Hls.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace sledovanitvcz
{
namespace hls
{

namespace
{

std::vector<std::string> SplitLines(const std::string& text)
{
  std::vector<std::string> lines;
  std::istringstream is{text};
  std::string line;
  while (std::getline(is, line))
  {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
      line.pop_back();
    lines.push_back(std::move(line));
  }
  return lines;
}

bool StartsWith(const std::string& s, const char* prefix)
{
  return s.compare(0, std::strlen(prefix), prefix) == 0;
}

//! Value of attribute \p name in an attribute list ("A=1,B=\"x,y\",C=z"), empty when absent.
std::string Attribute(const std::string& list, const std::string& name)
{
  size_t pos = 0;
  while (pos < list.size())
  {
    const size_t eq = list.find('=', pos);
    if (eq == std::string::npos)
      break;
    const std::string key = list.substr(pos, eq - pos);
    size_t valueEnd;
    std::string value;
    if (eq + 1 < list.size() && list[eq + 1] == '"')
    {
      const size_t close = list.find('"', eq + 2);
      valueEnd = close == std::string::npos ? list.size() : close + 1;
      value = list.substr(eq + 2, (close == std::string::npos ? list.size() : close) - (eq + 2));
    }
    else
    {
      valueEnd = list.find(',', eq + 1);
      if (valueEnd == std::string::npos)
        valueEnd = list.size();
      value = list.substr(eq + 1, valueEnd - (eq + 1));
    }
    if (key == name)
      return value;
    pos = valueEnd + 1; // skip the comma
  }
  return std::string();
}

std::string WithoutQueryAndFragment(const std::string& url)
{
  return url.substr(0, url.find_first_of("?#"));
}

} // namespace

bool IsMasterPlaylist(const std::string& text)
{
  return text.find("#EXT-X-STREAM-INF") != std::string::npos;
}

std::vector<Variant> ParseMasterPlaylist(const std::string& text)
{
  std::vector<Variant> variants;
  const auto lines = SplitLines(text);
  for (size_t i = 0; i < lines.size(); ++i)
  {
    if (!StartsWith(lines[i], "#EXT-X-STREAM-INF:"))
      continue;
    const std::string attrs = lines[i].substr(std::strlen("#EXT-X-STREAM-INF:"));
    // the URI is the next non-empty, non-comment line
    size_t j = i + 1;
    while (j < lines.size() && (lines[j].empty() || lines[j][0] == '#'))
      ++j;
    if (j >= lines.size())
      break;
    Variant v;
    v.bandwidth = std::atol(Attribute(attrs, "BANDWIDTH").c_str());
    v.averageBandwidth = std::atol(Attribute(attrs, "AVERAGE-BANDWIDTH").c_str());
    v.resolution = Attribute(attrs, "RESOLUTION");
    v.uri = lines[j];
    variants.push_back(std::move(v));
    i = j;
  }
  return variants;
}

const Variant* ChooseVariant(const std::vector<Variant>& variants, long maxRate)
{
  if (variants.empty())
    return nullptr;
  const Variant* best = nullptr;   // highest rate not above maxRate
  const Variant* lowest = nullptr; // fallback
  for (const auto& v : variants)
  {
    if (!lowest || v.Rate() < lowest->Rate())
      lowest = &v;
    if (maxRate > 0 && v.Rate() > maxRate)
      continue;
    if (!best || v.Rate() > best->Rate())
      best = &v;
  }
  return best ? best : lowest;
}

time_t ParseIsoTime(const std::string& text)
{
  int Y, M, D, h, m;
  double s = 0;
  char tail[64] = {0};
  const int n = std::sscanf(text.c_str(), "%4d-%2d-%2dT%2d:%2d:%lf%63s", &Y, &M, &D, &h, &m, &s, tail);
  if (n < 6)
    return 0;

  int offset = 0; // seconds east of UTC
  if (n == 7 && (tail[0] == '+' || tail[0] == '-'))
  {
    int oh = 0, om = 0;
    const char* p = tail + 1;
    if (std::strchr(p, ':'))
      std::sscanf(p, "%2d:%2d", &oh, &om);
    else
      std::sscanf(p, "%2d%2d", &oh, &om);
    offset = (oh * 3600 + om * 60) * (tail[0] == '-' ? -1 : 1);
  }

  // days from civil (Howard Hinnant), avoids the non-portable timegm
  Y -= M <= 2;
  const long era = (Y >= 0 ? Y : Y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(Y - era * 400);
  const unsigned doy = (153 * (M + (M > 2 ? -3 : 9)) + 2) / 5 + D - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  const long days = era * 146097 + static_cast<long>(doe) - 719468;
  return static_cast<time_t>(days * 86400L + h * 3600L + m * 60L + static_cast<long>(s)) - offset;
}

bool ParseMediaPlaylist(const std::string& text, MediaPlaylist& playlist)
{
  playlist = MediaPlaylist{};
  const auto lines = SplitLines(text);
  if (lines.empty() || !StartsWith(lines[0], "#EXTM3U"))
    return false;

  time_t pendingStart = 0;
  double pendingDuration = 0;
  bool haveDuration = false;
  for (const auto& line : lines)
  {
    if (line.empty())
      continue;
    if (line[0] == '#')
    {
      if (StartsWith(line, "#EXTINF:"))
      {
        pendingDuration = std::atof(line.c_str() + std::strlen("#EXTINF:"));
        haveDuration = true;
      }
      else if (StartsWith(line, "#EXT-X-PROGRAM-DATE-TIME:"))
        pendingStart = ParseIsoTime(line.substr(std::strlen("#EXT-X-PROGRAM-DATE-TIME:")));
      else if (StartsWith(line, "#EXT-X-ENDLIST"))
        playlist.endList = true;
      else if (StartsWith(line, "#EXT-X-PLAYLIST-TYPE:VOD"))
        playlist.vod = true;
      else if (StartsWith(line, "#EXT-X-MAP:"))
        playlist.fragmented = true;
      else if (StartsWith(line, "#EXT-X-KEY:"))
      {
        if (Attribute(line.substr(std::strlen("#EXT-X-KEY:")), "METHOD") != "NONE")
          playlist.encrypted = true;
      }
      continue;
    }
    if (!haveDuration)
      continue; // a URI line that does not belong to an #EXTINF
    Segment seg;
    seg.uri = line;
    seg.duration = pendingDuration;
    seg.start = pendingStart;
    playlist.segments.push_back(std::move(seg));
    pendingStart = 0;
    haveDuration = false;
  }
  return true;
}

std::string ResolveUri(const std::string& base, const std::string& ref)
{
  if (ref.find("://") != std::string::npos)
    return ref;

  const size_t schemeEnd = base.find("://");
  if (schemeEnd == std::string::npos)
    return ref;
  const size_t hostEnd = base.find('/', schemeEnd + 3);
  const std::string origin = hostEnd == std::string::npos ? base : base.substr(0, hostEnd);

  if (ref.compare(0, 2, "//") == 0)
    return base.substr(0, schemeEnd + 1) + ref;
  if (!ref.empty() && ref[0] == '/')
    return origin + ref;

  const std::string path = WithoutQueryAndFragment(base);
  const size_t slash = path.rfind('/');
  const std::string dir = slash == std::string::npos || slash < schemeEnd + 3 ? origin + "/" : path.substr(0, slash + 1);
  return dir + ref;
}

size_t SegmentsUntil(const MediaPlaylist& playlist, time_t until)
{
  const size_t total = playlist.segments.size();
  if (total == 0)
    return 0;

  // segment start times: the playlist's own, extrapolated by durations where missing
  std::vector<time_t> starts(total, 0);
  time_t next = 0;
  bool known = false;
  for (size_t i = 0; i < total; ++i)
  {
    const auto& s = playlist.segments[i];
    if (s.start != 0)
    {
      starts[i] = s.start;
      known = true;
    }
    else if (known)
      starts[i] = next;
    next = starts[i] + static_cast<time_t>(s.duration + 0.5);
  }
  if (!known)
    return total;

  size_t count = 0;
  for (size_t i = 0; i < total; ++i)
  {
    if (starts[i] != 0 && starts[i] >= until)
      break;
    ++count;
  }
  return std::max<size_t>(count, 1);
}

double Duration(const MediaPlaylist& playlist, size_t count)
{
  double sum = 0;
  for (size_t i = 0; i < count && i < playlist.segments.size(); ++i)
    sum += playlist.segments[i].duration;
  return sum;
}

} // namespace hls
} // namespace sledovanitvcz
