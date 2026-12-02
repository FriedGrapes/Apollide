/**
 * @file src/apollide/display_heal.cpp
 * @brief Apollide: re-light a dark Windows desktop (see display_heal.h).
 */
#include "display_heal.h"
#include "display_heal_math.h"

#include <atomic>
#include <chrono>
#include <mutex>
#include <set>
#include <thread>
#include <utility>
#include <vector>

#include "src/logging.h"

#ifdef _WIN32
  // misc.h pulls in boost::asio, which must see winsock2 before windows.h does.
  #include "src/platform/windows/misc.h"

  #include <windows.h>
#endif

namespace apollide::display_heal {
#ifdef _WIN32
  namespace {
    struct desktop_t {
      long active_status = 0;
      std::size_t active_paths = 0;
      std::size_t available_targets = 0;
    };

    std::int64_t now_ms() {
      return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    std::size_t count_available_targets() {
      UINT32 path_count = 0;
      UINT32 mode_count = 0;
      if (GetDisplayConfigBufferSizes(QDC_ALL_PATHS, &path_count, &mode_count) != ERROR_SUCCESS || path_count == 0) {
        return 0;
      }
      std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
      std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count ? mode_count : 1);
      if (QueryDisplayConfig(QDC_ALL_PATHS, &path_count, paths.data(), &mode_count, modes.data(), nullptr) != ERROR_SUCCESS) {
        return 0;
      }
      std::set<std::pair<std::pair<DWORD, LONG>, UINT32>> targets;
      for (UINT32 i = 0; i < path_count; ++i) {
        const auto &t = paths[i].targetInfo;
        if (t.targetAvailable) {
          targets.insert({{t.adapterId.LowPart, t.adapterId.HighPart}, t.id});
        }
      }
      return targets.size();
    }

    desktop_t read_desktop(const bool with_targets) {
      desktop_t d;
      UINT32 path_count = 0;
      UINT32 mode_count = 0;
      d.active_status = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count);
      d.active_paths = d.active_status == ERROR_SUCCESS ? path_count : 0;
      if (with_targets && !(d.active_status == ERROR_SUCCESS && d.active_paths > 0)) {
        d.available_targets = count_available_targets();
      }
      return d;
    }

    bool desktop_lit() {
      const auto d = read_desktop(false);
      return d.active_status == ERROR_SUCCESS && d.active_paths > 0;
    }

    /** sunshine.exe may run as SYSTEM; SetDisplayConfig sometimes needs the console user's token. */
    LONG set_display_config_as_needed(const UINT32 flags) {
      auto result = SetDisplayConfig(0, nullptr, 0, nullptr, flags);
      if (result == ERROR_SUCCESS) {
        return result;
      }
      HANDLE user_token = platf::retrieve_users_token(false);
      if (!user_token) {
        return result;
      }
      (void) platf::impersonate_current_user(user_token, [&]() {
        result = SetDisplayConfig(0, nullptr, 0, nullptr, flags);
      });
      CloseHandle(user_token);
      return result;
    }

    bool wait_lit(const std::chrono::milliseconds limit) {
      const auto deadline = std::chrono::steady_clock::now() + limit;
      do {
        if (desktop_lit()) {
          return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
      } while (std::chrono::steady_clock::now() < deadline);
      return desktop_lit();
    }

    std::mutex heal_mutex;
    std::atomic<std::int64_t> last_attempt_ms {-1};
  }  // namespace

  bool heal_if_desktop_dark(const char *reason) {
    const auto first = read_desktop(true);
    const auto state = classify(first.active_status, first.active_paths, first.available_targets);
    if (state != state_e::heal) {
      return false;
    }

    std::lock_guard lock {heal_mutex};
    const auto last = last_attempt_ms.load();
    const auto now = now_ms();
    if (!may_attempt(last < 0 ? -1 : now - last)) {
      return false;
    }
    last_attempt_ms = now;
    if (desktop_lit()) {
      return false;  // another caller healed it while we waited for the lock
    }

    BOOST_LOG(warning) << "Apollide display heal (" << (reason ? reason : "?")
                       << "): Windows has no active display path (QDC_ONLY_ACTIVE_PATHS=" << first.active_status
                       << ", available targets=" << first.available_targets << "); re-lighting the desktop.";

    for (auto step = step_e::database_current; step != step_e::done; step = next_step(step)) {
      const UINT32 flags = SDC_APPLY | (step == step_e::database_current ? SDC_USE_DATABASE_CURRENT : SDC_TOPOLOGY_EXTEND);
      const auto result = set_display_config_as_needed(flags);
      const bool lit = result == ERROR_SUCCESS && wait_lit(std::chrono::milliseconds(2000));
      const auto *name = step == step_e::database_current ? "saved configuration (SDC_USE_DATABASE_CURRENT)" : "extend (SDC_TOPOLOGY_EXTEND)";
      if (lit) {
        const auto after = read_desktop(false);
        BOOST_LOG(info) << "Apollide display heal: " << name << " lit " << after.active_paths << " display path(s) again.";
        return true;
      }
      BOOST_LOG(warning) << "Apollide display heal: " << name << " did not light a display (SetDisplayConfig=" << result << ").";
    }
    BOOST_LOG(error) << "Apollide display heal: the desktop is still dark; capture will keep failing until a display returns.";
    return false;
  }
#else
  bool heal_if_desktop_dark(const char *) {
    return false;
  }
#endif
}  // namespace apollide::display_heal
