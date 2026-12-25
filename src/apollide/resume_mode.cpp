/**
 * @file src/apollide/resume_mode.cpp
 * @brief Apollide: switch a paused session's virtual display to the resuming client's mode.
 */
#include "resume_mode.h"

#include "resume_mode_math.h"

#include <chrono>
#include <cstring>
#include <optional>
#include <sstream>
#include <thread>
#include <vector>

#include "src/config.h"
#include "src/display_device.h"
#include "src/logging.h"
#include "src/process.h"
#include "src/rtsp.h"
#include "src/stream.h"

#ifdef _WIN32
  #include <windows.h>

  #include "src/apollide/kiln_monitor_math.h"
  #include "src/platform/windows/display_helper_integration.h"
  #include "src/platform/windows/utf_utils.h"
  #include "src/platform/windows/virtual_display.h"
#endif

namespace apollide::resume_mode {
  bool take_over_from_other_viewers(const std::string &caller_uuid, bool input_only) {
    const auto sessions = rtsp_stream::get_sessions_snapshot();
    std::vector<std::string> owners;
    owners.reserve(sessions.size());
    for (const auto &session : sessions) {
      owners.push_back(stream::session::uuid(*session));
    }
    std::vector<viewer_t> viewers;
    viewers.reserve(sessions.size());
    for (std::size_t i = 0; i < sessions.size(); ++i) {
      viewers.push_back({owners[i], stream::session::remote_role_match(*sessions[i], remote_session::role_e::game)});
    }
    if (!should_take_over(input_only, caller_uuid, viewers)) {
      return false;
    }

    BOOST_LOG(info) << "Apollide resume take-over: disconnecting the other device watching the app so this one gets the picture";
    return rtsp_stream::disconnect_game_sessions(true);
  }

  namespace {
    bool match_virtual_output_for_owners(
      const std::string &output_identifier,
      int width,
      int height,
      int refresh_millihz,
      bool nobody_watching,
      bool input_only,
      const std::vector<std::string> &owner_uuids,
      const std::string &client_name
    );
  }  // namespace

  bool match_virtual_output(
    const std::string &output_identifier,
    int width,
    int height,
    int refresh_millihz,
    bool nobody_watching,
    bool input_only,
    const std::string &owner_uuid,
    const std::string &client_name
  ) {
    return match_virtual_output_for_owners(
      output_identifier, width, height, refresh_millihz, nobody_watching, input_only, remake_owners({owner_uuid}), client_name
    );
  }

  std::optional<std::string> match_webrtc_resume(
    const std::string &device_id,
    int width,
    int height,
    int fps,
    const std::string &session_stable_id,
    const std::string &client_name
  ) {
#ifdef _WIN32
    const int refresh_millihz = webrtc_refresh_millihz(fps);
    // The browser made the display itself (its stable id), or a Moonlight client started the app
    const auto app_owner = proc::proc.active_session_guard().client_uuid;
    if (!match_virtual_output_for_owners(
          device_id, width, height, refresh_millihz, true, false, remake_owners({session_stable_id, app_owner}), client_name
        )) {
      return std::nullopt;
    }
    BOOST_LOG(info) << "Apollide resume mode: browser stream resumes (asked " << width << 'x' << height << '@'
                    << whole_hz(refresh_millihz) << "; the line above has the real mode)";
    const auto now_output = config::runtime_output_name_override();
    return now_output && !now_output->empty() ? *now_output : device_id;
#else
    (void) device_id;
    (void) width;
    (void) height;
    (void) fps;
    (void) session_stable_id;
    (void) client_name;
    return std::nullopt;
#endif
  }

  namespace {
#ifdef _WIN32
    /// GDI name (DISPLAYn) behind a device id, or the name itself; empty when the display is not active
    std::optional<std::string> gdi_name_of(const std::string &output) {
      if (output.rfind("\\\\.\\", 0) == 0) {
        return output;
      }
      return display_device::active_display_name_for_device_id(output);
    }

    std::string mode_text(const mode_t &mode) {
      std::ostringstream text;
      text << mode.width << 'x' << mode.height << '@' << whole_hz(mode.refresh_millihz);
      return text.str();
    }

    LONG apply_mode(const std::string &display_name, const mode_t &wanted, int hz) {
      DEVMODEW mode {};
      mode.dmSize = sizeof(mode);
      mode.dmPelsWidth = static_cast<DWORD>(wanted.width);
      mode.dmPelsHeight = static_cast<DWORD>(wanted.height);
      mode.dmDisplayFrequency = static_cast<DWORD>(hz);
      mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
      return ChangeDisplaySettingsExW(utf_utils::from_utf8(display_name).c_str(), &mode, nullptr, CDS_UPDATEREGISTRY, nullptr);
    }

    std::optional<mode_t> read_mode(const std::string &output) {
      const auto name = gdi_name_of(output);
      DEVMODEW current {};
      current.dmSize = sizeof(current);
      if (!name || !EnumDisplaySettingsW(utf_utils::from_utf8(*name).c_str(), ENUM_CURRENT_SETTINGS, &current)) {
        return std::nullopt;
      }
      return mode_t {
        static_cast<int>(current.dmPelsWidth),
        static_cast<int>(current.dmPelsHeight),
        static_cast<int>(current.dmDisplayFrequency) * 1000,
      };
    }

    /// Bring the display to `wanted` and read it back (about a second at most when Windows refuses).
    /// The name is looked up on every look: a display made again can come back under another one.
    settle_t settle_output(const std::string &output, const mode_t &wanted, int dark_looks = 0) {
      return settle_mode(
        wanted, 8,
        [&]() {
          return read_mode(output);
        },
        [&]() {
          const auto name = gdi_name_of(output);
          if (!name) {
            return;
          }
          for (const int hz : hz_candidates(wanted.refresh_millihz)) {
            const LONG result = apply_mode(*name, wanted, hz);
            BOOST_LOG(info) << "Apollide resume mode: " << *name << " is not in " << mode_text(wanted) << " yet; asked Windows for it ("
                            << result << ')';
            if (result == DISP_CHANGE_SUCCESSFUL) {
              return;
            }
          }
        },
        []() {
          std::this_thread::sleep_for(std::chrono::milliseconds(120));
        },
        dark_looks
      );
    }

    /// The mode a display made again was not seen in yet. With another monitor on it can stay dark
    /// until restore_exclusive_layout, the next step of the same resume, lights it (12-26); that
    /// step finishes the job. Guarded by the stream lifecycle lock both steps run under.
    struct unsettled_t {
      std::string device_id;
      mode_t wanted;
    };

    std::optional<unsettled_t> unsettled;
#endif

  bool match_virtual_output_for_owners(
    const std::string &output_identifier,
    int width,
    int height,
    int refresh_millihz,
    bool nobody_watching,
    bool input_only,
    const std::vector<std::string> &owner_uuids,
    const std::string &client_name
  ) {
#ifdef _WIN32
    unsettled.reset();
    if (output_identifier.empty()) {
      return false;
    }

    situation_t situation {
      .nobody_watching = nobody_watching,
      .input_only = input_only,
      .virtual_output = VDISPLAY::is_virtual_display_output(output_identifier),
    };

    // Device ids (normal virtual outputs) resolve to the GDI name Windows changes modes by
    std::string display_name = output_identifier;
    if (output_identifier.rfind("\\\\.\\", 0) != 0) {
      const auto resolved = display_device::active_display_name_for_device_id(output_identifier);
      if (!resolved) {
        BOOST_LOG(info) << "Apollide resume mode: capture display is not active, mode left as is";
        return false;
      }
      display_name = *resolved;
    }
    const auto wide_name = utf_utils::from_utf8(display_name);

    DEVMODEW current {};
    current.dmSize = sizeof(current);
    if (!EnumDisplaySettingsW(wide_name.c_str(), ENUM_CURRENT_SETTINGS, &current)) {
      BOOST_LOG(warning) << "Apollide resume mode: could not read the mode of " << display_name;
      return false;
    }

    const mode_t now {
      static_cast<int>(current.dmPelsWidth),
      static_cast<int>(current.dmPelsHeight),
      static_cast<int>(current.dmDisplayFrequency) * 1000,
    };
    const mode_t wanted {width, height, refresh_millihz};
    if (!should_switch(situation, now, wanted)) {
      BOOST_LOG(info) << "Apollide resume mode: " << display_name << " stays " << now.width << 'x' << now.height << '@'
                      << current.dmDisplayFrequency << " (requested " << width << 'x' << height << '@'
                      << whole_hz(refresh_millihz) << ", virtual=" << situation.virtual_output
                      << ", nobody watching=" << nobody_watching << ", input only=" << input_only << ')';
      return false;
    }

    LONG last_result = DISP_CHANGE_SUCCESSFUL;
    for (const int hz : hz_candidates(refresh_millihz)) {
      const LONG result = apply_mode(display_name, wanted, hz);
      if (result == DISP_CHANGE_SUCCESSFUL) {
        const auto settled = settle_output(output_identifier, wanted);
        if (!settled.matched) {
          BOOST_LOG(warning) << "Apollide resume mode: Windows took " << mode_text(wanted) << " but " << display_name << " is in "
                             << (settled.actual ? mode_text(*settled.actual) : std::string {"an unreadable mode"});
          return false;
        }
        BOOST_LOG(info) << "Apollide resume mode: " << display_name << ' ' << mode_text(now) << " -> "
                        << mode_text(*settled.actual) << " for the resuming client (read back)";
        return true;
      }
      last_result = result;
      BOOST_LOG(info) << "Apollide resume mode: " << width << 'x' << height << '@' << hz << " refused by "
                      << display_name << " (" << result << ')';
    }
    if (!needs_recreate(last_result)) {
      BOOST_LOG(warning) << "Apollide resume mode: " << display_name << " keeps " << now.width << 'x' << now.height;
      return false;
    }

    // The display only lists standard modes and scaled copies of the mode it was made in, so a
    // client with another aspect ratio needs it made again. Same identity (GUID), new descriptor:
    // Windows sees the same monitor come back in the new mode, and the paused app keeps running.
    if (owner_uuids.empty()) {
      BOOST_LOG(warning) << "Apollide resume mode: no " << width << 'x' << height << " mode and no owner to remake "
                         << display_name << "; it keeps " << now.width << 'x' << now.height;
      return false;
    }
    // Only the owner's own EDID identity counts. With the capture display or the client name as a
    // hint, the lookup falls back to that display when the owner has none, so a display someone
    // else made passed as the owner's: 12-14 the Legion Go resumed a game on the browser's display
    // (\\.\DISPLAY15), the owner's display was made next to it (\\.\DISPLAY16) and the stream
    // showed an empty desktop while the game stayed behind.
    std::string owner_uuid;
    for (const auto &candidate : owner_uuids) {
      const auto owner_device = VDISPLAY::resolveActiveVirtualDisplayDeviceIdForStableId(candidate, std::string {}, std::string {}, false);
      const auto owner_name = owner_device ? display_device::active_display_name_for_device_id(*owner_device) : std::nullopt;
      if (owner_name && *owner_name == display_name) {
        owner_uuid = candidate;
        break;
      }
    }
    if (owner_uuid.empty()) {
      BOOST_LOG(warning) << "Apollide resume mode: " << display_name << " is not the running app's own virtual display, so it is not made "
                         << "again; the resuming client joins it in " << now.width << 'x' << now.height << " (asked "
                         << width << 'x' << height << ')';
      return false;
    }
    const auto stable_uuid = VDISPLAY::virtualDisplayUuidFromStableId(owner_uuid);
    GUID guid {};
    std::memcpy(&guid, stable_uuid.b8, sizeof(guid));
    // The first make releases the old display before creating; the new mode gets a second try
    // and, failing that, the display comes back as it was so capture never lands on a physical monitor
    for (const auto &attempt : remake_attempts(wanted, now)) {
      const auto made = VDISPLAY::createVirtualDisplay(
        owner_uuid.c_str(), client_name.c_str(), nullptr,
        static_cast<std::uint32_t>(attempt.mode.width), static_cast<std::uint32_t>(attempt.mode.height),
        static_cast<std::uint32_t>(attempt.mode.refresh_millihz), guid,
        static_cast<std::uint32_t>(attempt.mode.refresh_millihz), false, 1, std::nullopt, false,
        /*replace_existing=*/true, /*preserve_peer_displays=*/true
      );
      if (!made || !made->device_id) {
        BOOST_LOG(warning) << "Apollide resume mode: could not make " << display_name << " in "
                           << attempt.mode.width << 'x' << attempt.mode.height << (attempt.fallback ? " (old mode)" : "");
        continue;
      }
      // Capture follows the retained output name; point it at the display as it is now
      config::set_runtime_output_name_override(*made->device_id);
      // Being made is not being in the mode: Windows lights a monitor it knows in the mode it
      // remembers for it, and nothing after this sets the mode on the join path
      const auto settled = settle_output(*made->device_id, attempt.mode);
      const auto actual = settled.actual ? mode_text(*settled.actual) : std::string {"an unreadable mode"};
      if (attempt.fallback) {
        BOOST_LOG(warning) << "Apollide resume mode: brought the virtual display back, now in " << actual << " (old mode "
                           << mode_text(now) << "; could not make " << mode_text(wanted) << ')';
        return false;
      }
      if (settled.matched) {
        BOOST_LOG(info) << "Apollide resume mode: made the virtual display again " << mode_text(now) << " -> " << actual
                        << " for the resuming client (it had no such mode; read back)";
      } else {
        unsettled = unsettled_t {*made->device_id, wanted};
        BOOST_LOG(warning) << "Apollide resume mode: made the virtual display again for " << mode_text(wanted)
                           << " but it is in " << actual << " so far";
      }
      // The display was replaced either way, so the caller has to follow the new device id
      return true;
    }
    BOOST_LOG(error) << "Apollide resume mode: the virtual display could not be made again in any mode; "
                     << "the stream may show another monitor";
    return false;
#else
    (void) owner_uuids;
    (void) client_name;
    (void) output_identifier;
    (void) width;
    (void) height;
    (void) refresh_millihz;
    (void) nobody_watching;
    (void) input_only;
    return false;
#endif
  }
  }  // namespace

  bool restore_exclusive_layout(
    const std::string &output_identifier,
    const std::string &kiln_device,
    bool nobody_watching,
    bool input_only
  ) {
#ifdef _WIN32
    if (!nobody_watching || input_only || output_identifier.empty()) {
      return false;
    }
    if (config::video.virtual_display_layout != config::video_t::virtual_display_layout_e::exclusive) {
      return false;
    }
    // Only a virtual display's device id; a GDI name or a physical monitor is left alone
    if (output_identifier.rfind("\\\\.\\", 0) == 0 || !VDISPLAY::is_virtual_display_output(output_identifier)) {
      return false;
    }
    std::optional<mode_t> asked;
    if (unsettled && unsettled->device_id == output_identifier) {
      asked = unsettled->wanted;
    }
    unsettled.reset();
    constexpr int dark_looks = 20;  // about 2.4 s more for a display that is still dark
    const auto report = [](const mode_t &wanted, const settle_t &settled) {
      if (settled.matched) {
        BOOST_LOG(info) << "Apollide resume layout: the stream's display is in " << mode_text(*settled.actual) << " after it (read back)";
      } else {
        BOOST_LOG(warning) << "Apollide resume layout: the stream's display should be in " << mode_text(wanted) << " but is in "
                           << (settled.actual ? mode_text(*settled.actual) : std::string {"an unreadable mode"});
      }
    };
    const auto active = display_helper_integration::capture_current_topology();
    if (!active) {
      BOOST_LOG(info) << "Apollide resume layout: could not read the display layout, left as is";
      if (asked) {
        report(*asked, settle_output(output_identifier, *asked, dark_looks));
      }
      return false;
    }
    const auto wanted = apollide::kiln_monitor::exclusive_topology(output_identifier, kiln_device);
    if (!layout_needs_reassert(*active, wanted)) {
      if (asked) {
        report(*asked, settle_output(output_identifier, *asked, dark_looks));
      }
      return false;
    }
    std::size_t active_count = 0;
    for (const auto &group : *active) {
      active_count += group.size();
    }
    display_helper_integration::DisplayTopologyDefinition topology;
    topology.topology = wanted;
    topology.primary_device = output_identifier;
    // Laying out can load the layout Windows saved, with the mode from before this resume
    const auto kept = keep_mode_through(
      [&]() {
        return read_mode(output_identifier);
      },
      [&]() {
        return display_helper_integration::apply_remote_composed_topology(topology);
      },
      [&](const mode_t &target) {
        return settle_output(output_identifier, target, dark_looks);
      },
      asked
    );
    const bool applied = kept.done;
    if (const auto &target = asked ? asked : kept.before) {
      report(*target, kept.settled);
    } else {
      BOOST_LOG(warning) << "Apollide resume layout: the stream's display had no mode to read, so its size was not checked";
    }
    if (applied) {
      BOOST_LOG(info) << "Apollide resume layout: " << active_count << " display(s) were on; laid out again with only the stream's display"
                      << (kiln_device.empty() ? "" : " and the Kiln work monitor") << " (the lock screen shows on it)";
    } else {
      BOOST_LOG(warning) << "Apollide resume layout: could not lay the displays out again; other monitors stay on";
    }
    return applied;
#else
    (void) output_identifier;
    (void) kiln_device;
    (void) nobody_watching;
    (void) input_only;
    return false;
#endif
  }
}  // namespace apollide::resume_mode
