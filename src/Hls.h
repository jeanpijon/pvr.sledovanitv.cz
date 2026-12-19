/*
 *  HLS (RFC 8216) playlist parsing needed for downloading a finished event from the sledovanitv.cz archive.
 *  Pure C++ (no Kodi API), so it is unit-tested on the host (tests/).
 *
 *  This Program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 */

#ifndef sledovanitvcz_Hls_h
#define sledovanitvcz_Hls_h

#include <ctime>
#include <string>
#include <vector>

namespace sledovanitvcz
{
namespace hls
{

struct Variant
{
  long bandwidth = 0;        //!< BANDWIDTH (peak, bit/s)
  long averageBandwidth = 0; //!< AVERAGE-BANDWIDTH (bit/s), 0 when absent
  std::string resolution;
  std::string uri; //!< as written in the playlist (may be relative)

  //! The realistic stream rate: the average when the server tells it, the peak otherwise.
  long Rate() const { return averageBandwidth > 0 ? averageBandwidth : bandwidth; }
};

struct Segment
{
  std::string uri;       //!< as written in the playlist (may be relative)
  double duration = 0;   //!< seconds
  time_t start = 0;      //!< EXT-X-PROGRAM-DATE-TIME as UTC epoch, 0 when the playlist has none
};

struct MediaPlaylist
{
  std::vector<Segment> segments;
  bool endList = false;   //!< EXT-X-ENDLIST present, i.e. the playlist is complete
  bool vod = false;       //!< EXT-X-PLAYLIST-TYPE:VOD
  bool encrypted = false; //!< EXT-X-KEY with a METHOD other than NONE (DRM or AES)
  bool fragmented = false;//!< EXT-X-MAP present, i.e. fMP4 segments rather than plain MPEG-TS
};

//! \return true if the text is a master playlist (lists variant streams)
bool IsMasterPlaylist(const std::string& text);

std::vector<Variant> ParseMasterPlaylist(const std::string& text);

/*!
 * \brief Choose the variant to download.
 * \param maxRate highest acceptable Variant::Rate() in bit/s; 0 (or negative) means "the best one"
 * \return the best variant not above maxRate, or the lowest one if all of them are above; nullptr if none
 */
const Variant* ChooseVariant(const std::vector<Variant>& variants, long maxRate);

//! \return false if the text is not a media playlist
bool ParseMediaPlaylist(const std::string& text, MediaPlaylist& playlist);

//! Resolve a (possibly relative) URI against the URL of the playlist it came from.
std::string ResolveUri(const std::string& base, const std::string& ref);

//! Parse ISO 8601 date-time as used by EXT-X-PROGRAM-DATE-TIME ("2026-12-19T08:34:14.013+0100").
//! \return UTC epoch seconds, 0 on a parse error
time_t ParseIsoTime(const std::string& text);

/*!
 * \brief How many leading segments are needed to cover the playback up to \p until.
 *
 * A segment is needed if it starts before \p until. Segment start times come from EXT-X-PROGRAM-DATE-TIME; where
 * the playlist has none they are extrapolated from the durations. Without any timestamp all segments are kept.
 * \return at least 1 if the playlist has any segment
 */
size_t SegmentsUntil(const MediaPlaylist& playlist, time_t until);

//! Total duration (seconds) of the first \p count segments.
double Duration(const MediaPlaylist& playlist, size_t count);

} // namespace hls
} // namespace sledovanitvcz

#endif // sledovanitvcz_Hls_h
