/**
 * @file src/apollide/resume_mode_math.h
 * @brief Apollide: when a paused virtual-display session is resumed, decide whether the display
 * should switch to the resuming client's mode (header only, so it is testable on its own).
 *
 * The Surface and the Mac ask for different modes. Closing one client's window leaves the app
 * paused on a display in that client's mode; the next client resumes into it. Only the mode of
 * the existing display changes, so the paused app and its windows stay where they are.
 */
#pragma once

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace apollide::resume_mode {
  struct mode_t {
    int width = 0;
    int height = 0;
    int refresh_millihz = 0;  ///< 59940 for 59.94 Hz, 120000 for 120 Hz
  };

  /// What the resume knows about the situation
  struct situation_t {
    bool nobody_watching = false;  ///< no other stream is showing this display right now
    bool input_only = false;       ///< Remote Input: no picture, never touch displays
    bool virtual_output = false;   ///< capture target is one of our virtual displays (never a physical monitor)
  };

  /// Whole hertz the display reports for a requested rate (59940 → 60, 120000 → 120)
  inline int whole_hz(int refresh_millihz) {
    return (refresh_millihz + 500) / 1000;
  }

  /// true when the display should switch to the requested mode
  inline bool should_switch(const situation_t &s, const mode_t &current, const mode_t &requested) {
    if (!s.nobody_watching || s.input_only || !s.virtual_output) {
      return false;
    }
    if (requested.width <= 0 || requested.height <= 0 || requested.refresh_millihz <= 0) {
      return false;
    }
    if (current.width != requested.width || current.height != requested.height) {
      return true;
    }
    // Windows reports whole hertz; 59.94 and 60 are the same display mode
    return std::abs(whole_hz(current.refresh_millihz) - whole_hz(requested.refresh_millihz)) > 0;
  }

  /// A stream that is showing something right now
  struct viewer_t {
    std::string_view client_uuid;
    bool game = false;  ///< showing the app's picture (not Remote Monitor / Remote Input)
  };

  /**
   * true when a client resuming the app should take its picture over: whoever else is watching
   * it is disconnected (as if they had closed the window) so the display can switch to the new
   * client's mode. One person uses H1 at a time, from whichever device is in hand.
   */
  inline bool should_take_over(bool input_only, std::string_view caller_uuid, const std::vector<viewer_t> &viewers) {
    if (input_only || caller_uuid.empty()) {
      return false;
    }
    for (const auto &v : viewers) {
      if (v.game && v.client_uuid != caller_uuid) {
        return true;
      }
    }
    return false;
  }

  /**
   * true when ChangeDisplaySettingsEx refused the mode because the display does not list it
   * (DISP_CHANGE_BADMODE). A virtual display only lists standard modes and scaled copies of the
   * mode it was made in, so a client with another aspect ratio (1440x1440 -> 1920x1280) needs the
   * display made again. Any other failure leaves the display alone.
   */
  inline bool needs_recreate(long change_result) {
    return change_result == -2;
  }

  /// One try at making the display again
  struct remake_try_t {
    mode_t mode;
    bool fallback = false;  ///< the display's old mode: the resuming client keeps the old picture size
  };

  /**
   * Modes to make the display again in, in order. The first make releases the old display before
   * it creates the new one and can stop right after the release (the driver hands the create back
   * to a retry that a peer-preserving create never gets), so the new mode is tried twice. If both
   * fail, the display comes back in its old mode: a stream must never fall through to a physical
   * monitor (10-31: Surface resume got H1's 3840x2160 desktop with tiny UI).
   */
  inline std::vector<remake_try_t> remake_attempts(const mode_t &wanted, const mode_t &old) {
    std::vector<remake_try_t> out {{wanted, false}, {wanted, false}};
    if (old.width > 0 && old.height > 0 && old.refresh_millihz > 0) {
      out.push_back({old, true});
    }
    return out;
  }

  /// Display device ids match regardless of case ({b55a…} and {B55A…} are the same display)
  inline bool same_device(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
      return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
      if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
        return false;
      }
    }
    return true;
  }

  /**
   * true when a resume that joins the paused app's display should lay the displays out again.
   * The paused app's display was made with the exclusive layout (only the stream's display, plus a
   * live Kiln work monitor). Something in between can change that: a browser stream ending at
   * 01:08 restored the layout from before it began, which turned the dummy HDMI back on and left
   * its own display behind, so the next lock screen showed only on the dummy (11-02, black screen).
   * Group order and case are ignored; an empty or unknown wanted layout is never applied.
   */
  inline bool layout_needs_reassert(
    const std::vector<std::vector<std::string>> &active,
    const std::vector<std::vector<std::string>> &wanted
  ) {
    std::vector<std::string_view> want;
    for (const auto &group : wanted) {
      for (const auto &id : group) {
        if (id.empty()) {
          return false;
        }
        want.push_back(id);
      }
    }
    if (want.empty()) {
      return false;
    }
    std::vector<std::string_view> have;
    for (const auto &group : active) {
      for (const auto &id : group) {
        have.push_back(id);
      }
    }
    auto contains = [](const std::vector<std::string_view> &list, std::string_view id) {
      for (const auto &item : list) {
        if (same_device(item, id)) {
          return true;
        }
      }
      return false;
    };
    for (const auto &id : have) {
      if (!contains(want, id)) {
        return true;
      }
    }
    for (const auto &id : want) {
      if (!contains(have, id)) {
        return true;
      }
    }
    return false;
  }

  /// Rates to try, best first (59.94 is listed as 59 or 60 depending on the driver)
  inline std::vector<int> hz_candidates(int refresh_millihz) {
    const int hz = whole_hz(refresh_millihz);
    std::vector<int> out {hz};
    const int floor_hz = refresh_millihz / 1000;
    if (floor_hz != hz && floor_hz > 0) {
      out.push_back(floor_hz);
    }
    return out;
  }

  /// true when the display really is in the requested mode (59.94 Hz may be listed as 59 or 60)
  inline bool mode_matches(const mode_t &actual, const mode_t &wanted) {
    if (actual.width != wanted.width || actual.height != wanted.height) {
      return false;
    }
    for (const int hz : hz_candidates(wanted.refresh_millihz)) {
      if (whole_hz(actual.refresh_millihz) == hz) {
        return true;
      }
    }
    return false;
  }

  /// What `settle_mode` ended with
  struct settle_t {
    bool matched = false;  ///< the display was read back in the requested mode
    std::optional<mode_t> actual;  ///< the last mode read (empty when it could not be read)
  };

  /**
   * Bring a display to `wanted` and prove it by reading the mode back. A virtual display made again
   * keeps its monitor identity, so Windows lights it in the mode it remembers for that monitor and
   * the create call counts that as ready (12-25: made for 1920x1280@120, came up in 1280x720@60 and
   * was logged as a success). `read` returns the current mode, `apply` asks for the wanted one,
   * `wait` pauses between looks. Two matching looks in a row are needed, because the remembered mode
   * can come back a moment later. `apply` runs at most `tries` times. A display that is still dark
   * has no mode to read; up to `dark_looks` such looks do not count against `tries`.
   */
  template<class Read, class Apply, class Wait>
  settle_t settle_mode(const mode_t &wanted, int tries, Read read, Apply apply, Wait wait, int dark_looks = 0) {
    settle_t out;
    int steady = 0;
    for (int look = 0; look <= tries; ++look) {
      out.actual = read();
      for (; !out.actual && dark_looks > 0; --dark_looks) {
        wait();
        out.actual = read();
      }
      out.matched = out.actual && mode_matches(*out.actual, wanted);
      steady = out.matched ? steady + 1 : 0;
      if (steady >= 2 || look == tries) {
        break;
      }
      if (out.actual && !out.matched) {
        apply();
      }
      wait();
    }
    return out;
  }

  /// What `keep_mode_through` did
  struct kept_t {
    bool done = false;  ///< what `change` returned
    std::optional<mode_t> before;  ///< the mode before it (empty when it could not be read)
    settle_t settled;  ///< the mode after it, brought back to `before`
  };

  /**
   * Run `change` (laying the displays out again) without letting it change the display's mode. Its
   * recovery loads the layout Windows saved, old mode included, so a size set and read back just
   * before is lost (12-26: 1280x720@60 set, 1920x1280@120 streamed). A failed `change` may have
   * gone through that recovery too, so the mode is put back either way. `asked` is a mode the
   * display was to be in but was not seen in yet (still dark); it wins over the mode read before.
   */
  template<class Read, class Change, class Settle>
  kept_t keep_mode_through(Read read, Change change, Settle settle, const std::optional<mode_t> &asked = std::nullopt) {
    kept_t out;
    out.before = read();
    out.done = change();
    if (const auto &target = asked ? asked : out.before) {
      out.settled = settle(*target);
    }
    return out;
  }

  /**
   * true when a browser (WebRTC) stream that resumes the paused app should give the display its
   * own mode. The resume path keeps the paused display as it is, so Kiln's H1 screen always got
   * the old 1920x1080 picture whatever shape its pane asked for (11-03). A normal start already
   * makes the display in the requested mode, a running Moonlight stream is only shared, a physical
   * monitor is never changed, and a request without a size means "H1's own size".
   */
  inline bool should_match_webrtc_resume(bool resume, bool rtsp_active, bool virtual_display, int width, int height) {
    return resume && !rtsp_active && virtual_display && width > 0 && height > 0;
  }

  /// Browser streams ask for whole hertz (60); the display code works in millihertz (60000)
  inline int webrtc_refresh_millihz(int fps) {
    if (fps <= 0) {
      return 60000;
    }
    return fps < 1000 ? fps * 1000 : fps;
  }

  /**
   * Who may own the paused virtual display, in the order to check: blanks and repeats dropped.
   * A browser resume tries its own stable id first (it made the display), then the paused app's
   * owner (a Moonlight client that started the app).
   */
  inline std::vector<std::string> remake_owners(const std::vector<std::string> &candidates) {
    std::vector<std::string> out;
    for (const auto &id : candidates) {
      if (id.empty()) {
        continue;
      }
      bool seen = false;
      for (const auto &have : out) {
        if (have == id) {
          seen = true;
          break;
        }
      }
      if (!seen) {
        out.push_back(id);
      }
    }
    return out;
  }
}  // namespace apollide::resume_mode
