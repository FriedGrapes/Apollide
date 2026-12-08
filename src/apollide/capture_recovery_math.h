/**
 * @file src/apollide/capture_recovery_math.h
 * @brief Apollide: lock-screen / monitor-off capture recovery policies (2026-12-01 H1 black-screen incident).
 * Header-only so it can be unit-tested standalone before building sunshine.exe.
 */
#pragma once

#include <cstddef>
#include <cstdint>

namespace apollide::capture_recovery {
  /** Maximum time capture init/reinit may stall with zero usable displays before giving up cleanly. */
  inline constexpr std::int64_t kCaptureInitGiveUpMs = 20000;
  /** Minimum consecutive failures required alongside the timeout so a single slow call never aborts. */
  inline constexpr std::size_t kMinFailuresBeforeGiveUp = 4;
  /** Minimum interval between display-wake attempts on DXGI_ERROR_SESSION_DISCONNECTED. */
  inline constexpr std::int64_t kDisplayWakeCooldownMs = 5000;

  /**
   * Deferred APPLY queued because APPLY failed on the lock screen must stay queued
   * until the Winlogon desktop is gone; otherwise retries burn out while still locked.
   */
  inline bool should_hold_deferred_apply(const bool is_lock_screen_active) {
    return is_lock_screen_active;
  }

  /**
   * Only a Kiln work monitor that is actually active on the Windows desktop may be kept
   * beside the stream display; an inactive stub (ready=false) must not poison exclusive APPLY.
   */
  inline bool kiln_monitor_is_live(const bool owned, const bool has_desktop_info, const bool has_display_name) {
    return owned && has_desktop_info && has_display_name;
  }

  /**
   * Attempt to wake a powered-off display and re-sync the thread desktop when DXGI
   * enumeration sees attached output(s) failing with DXGI_ERROR_SESSION_DISCONNECTED.
   */
  inline bool should_attempt_display_wake(
    const bool had_attached_output,
    const bool saw_session_disconnected,
    const std::int64_t elapsed_since_last_wake_ms,
    const std::int64_t cooldown_ms = kDisplayWakeCooldownMs
  ) {
    return had_attached_output && saw_session_disconnected &&
           (elapsed_since_last_wake_ms < 0 || elapsed_since_last_wake_ms >= cooldown_ms);
  }

  /**
   * Stop retrying capture init/reinit once both the stall budget and failure floor are exceeded,
   * so the client gets a clean disconnect/error instead of an infinite black screen with 0 frames.
   */
  inline bool is_unrecoverable_capture_stall(
    const std::int64_t elapsed_ms,
    const std::size_t consecutive_failures,
    const std::int64_t limit_ms = kCaptureInitGiveUpMs,
    const std::size_t min_failures = kMinFailuresBeforeGiveUp
  ) {
    return elapsed_ms >= limit_ms && consecutive_failures >= min_failures;
  }

  /** How long capture may go without a first frame before the display is nudged awake. */
  inline constexpr std::int64_t kDarkDisplayNudgeAfterMs = 1000;
  /** Minimum interval between nudges. */
  inline constexpr std::int64_t kDarkDisplayNudgeCooldownMs = 5000;

  /**
   * 2026-12-08: a locked H1 whose monitors went to sleep composes nothing, so neither WGC nor DXGI
   * duplication ever produces a first frame and the client sees black. ES_DISPLAY_REQUIRED does not
   * relight a display that is already off; a net-zero mouse move does. Nudge when no frame has
   * arrived for a while and either this capture never got a frame or the session is locked
   * (an unlocked idle desktop that already sent a frame is left alone: no cursor jiggle).
   */
  inline bool should_nudge_dark_display(
    const bool got_frame_since_start,
    const bool session_locked,
    const std::int64_t ms_without_frame,
    const std::int64_t ms_since_last_nudge
  ) {
    if (got_frame_since_start && !session_locked) {
      return false;
    }
    if (ms_without_frame < kDarkDisplayNudgeAfterMs) {
      return false;
    }
    return ms_since_last_nudge < 0 || ms_since_last_nudge >= kDarkDisplayNudgeCooldownMs;
  }
}  // namespace apollide::capture_recovery
