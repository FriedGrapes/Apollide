/**
 * @file src/apollide/display_heal_math.h
 * @brief Apollide: rules for healing a Windows desktop left with no active display path
 *        (2026-12-01/02 H1 incident: virtual display activation error 1237, failed APPLY,
 *        then DXGI DuplicateOutput 0x887A0025 until reboot).
 * Header-only so it can be unit-tested standalone before building sunshine.exe.
 */
#pragma once

#include <cstddef>
#include <cstdint>

namespace apollide::display_heal {
  /** Win32 / DXGI codes seen in the incident (kept here so the policy is testable without windows.h). */
  inline constexpr long kErrorNotSupported = 50;  ///< QDC_ONLY_ACTIVE_PATHS with zero active paths
  inline constexpr long kErrorRetry = 1237;  ///< Apollide's own "activation accepted but target not active"
  inline constexpr std::uint32_t kDxgiModeChangeInProgress = 0x887A0025u;
  inline constexpr std::uint32_t kDxgiSessionDisconnected = 0x887A0028u;

  /** Minimum interval between two heal attempts so a failing loop never hammers SetDisplayConfig. */
  inline constexpr std::int64_t kHealCooldownMs = 5000;
  /** How long a stream waits for its own virtual display before it shows the live desktop instead. */
  inline constexpr std::int64_t kVirtualDisplayFallbackMs = 6000;

  enum class state_e {
    healthy,  ///< at least one active path — nothing to do
    heal,  ///< no active path but Windows still offers an available target — re-light it
    nothing_to_light,  ///< no active path and no available target either — healing cannot help
  };

  /**
   * Classify the desktop from QueryDisplayConfig results.
   * @param active_query_status result of GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS)
   * @param active_paths number of active paths it reported (0 when it failed)
   * @param available_targets number of distinct available targets from QDC_ALL_PATHS
   */
  inline state_e classify(const long active_query_status, const std::size_t active_paths, const std::size_t available_targets) {
    if (active_query_status == 0 && active_paths > 0) {
      return state_e::healthy;
    }
    return available_targets > 0 ? state_e::heal : state_e::nothing_to_light;
  }

  /** Throttle: -1 means "never tried". */
  inline bool may_attempt(const std::int64_t elapsed_since_last_ms, const std::int64_t cooldown_ms = kHealCooldownMs) {
    return elapsed_since_last_ms < 0 || elapsed_since_last_ms >= cooldown_ms;
  }

  /** Recovery steps, gentlest first. Each step is followed by a re-check; stop at the first that lights a path. */
  enum class step_e {
    database_current,  ///< SetDisplayConfig(SDC_APPLY | SDC_USE_DATABASE_CURRENT) — fixed H1 on 2026-12-02
    topology_extend,  ///< SetDisplayConfig(SDC_APPLY | SDC_TOPOLOGY_EXTEND) — like Win+P "Extend"
    done,
  };

  inline step_e next_step(const step_e tried) {
    switch (tried) {
      case step_e::database_current:
        return step_e::topology_extend;
      default:
        return step_e::done;
    }
  }

  /**
   * DXGI duplication errors that mean "the desktop has no usable output right now" and
   * justify a heal attempt. 0.3.14 only reacted to SESSION_DISCONNECTED (0x887A0028), but H1
   * actually returned MODE_CHANGE_IN_PROGRESS (0x887A0025).
   */
  inline bool is_desktop_gone_status(const std::uint32_t hresult) {
    return hresult == kDxgiModeChangeInProgress || hresult == kDxgiSessionDisconnected;
  }

  /**
   * A stream that prefers its virtual display may show the live desktop instead once the
   * virtual display has been missing from the capture list for long enough. Only when some
   * other display exists — never invent a target.
   */
  inline bool should_fall_back_to_desktop(
    const bool virtual_display_listed,
    const std::size_t listed_displays,
    const std::int64_t waited_ms,
    const std::int64_t limit_ms = kVirtualDisplayFallbackMs
  ) {
    return !virtual_display_listed && listed_displays > 0 && waited_ms >= limit_ms;
  }
}  // namespace apollide::display_heal
