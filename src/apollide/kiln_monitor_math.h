/**
 * @file src/apollide/kiln_monitor_math.h
 * @brief Apollide: decisions behind the Kiln work monitor — a virtual monitor Kiln (on this PC)
 * keeps beside the user's screen without a stream. Header only so it can be tested alone.
 */
#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace apollide::kiln_monitor {
  /** Stable owner identity in the Remote Monitor coordinator (never a paired client). */
  inline constexpr const char *owner_id = "kiln-workmon";
  inline constexpr const char *owner_label = "Kiln";

  struct mode_t {
    int width = 1920;
    int height = 1080;
    int fps = 30;
  };

  /** A sane desktop mode: 640x480 .. 7680x4320, even sizes, 1..240 Hz. */
  inline bool mode_valid(const mode_t &m) {
    return m.width >= 640 && m.width <= 7680 && m.height >= 480 && m.height <= 4320 &&
           m.width % 2 == 0 && m.height % 2 == 0 && m.fps >= 1 && m.fps <= 240;
  }

  /** Only a program on this PC that also holds an API token may change it. */
  inline bool request_allowed(bool loopback, bool authenticated) {
    return loopback && authenticated;
  }

  /**
   * The exclusive layout keeps only the stream's display. When the Kiln monitor is live it stays
   * as a separate (extended) group so a user connecting does not knock it off the desktop.
   * Empty ids mean "nothing to say" — the caller keeps its default.
   */
  /** Device ids (GUID strings) compare without letter case, like the display helper does. */
  inline bool same_device(const std::string &a, const std::string &b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char l, unsigned char r) {
      return std::tolower(l) == std::tolower(r);
    });
  }

  /** A live Kiln monitor that is not the stream's own display has to stay on beside it. */
  inline bool keeps_beside(const std::string &stream_device, const std::string &kiln_device) {
    return !stream_device.empty() && !kiln_device.empty() && !same_device(stream_device, kiln_device);
  }

  inline std::vector<std::vector<std::string>> exclusive_topology(const std::string &stream_device, const std::string &kiln_device) {
    if (stream_device.empty()) return {};
    if (!keeps_beside(stream_device, kiln_device)) return {{stream_device}};
    return {{stream_device}, {kiln_device}};
  }

  /*
   * Why the layout above is not enough (2026-11-29, H1 log 11:41 / 13:23 / 14:23): the helper stages
   * {{stream},{kiln}} but then applies EnsureOnlyDisplay, and libdisplaydevice computes that as
   * {{stream}} alone — the Kiln monitor goes off for a moment and Windows minimises its windows.
   * When keeps_beside() holds, the request is sent as EnsurePrimary over that staged layout with a
   * fresh settings baseline instead (display_helper_request_helpers.cpp), so nothing is turned off.
   */
}  // namespace apollide::kiln_monitor
