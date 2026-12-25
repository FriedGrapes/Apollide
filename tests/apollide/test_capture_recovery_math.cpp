// Apollide: standalone test for capture_recovery_math.h (g++ -std=c++20 -I. tests/apollide/test_capture_recovery_math.cpp)
#include "src/apollide/capture_recovery_math.h"

#include <cstdio>

static int failures = 0;

static void expect(bool got, const char *what) {
  if (!got) {
    std::printf("FAIL %s\n", what);
    ++failures;
  }
}

int main() {
  using namespace apollide::capture_recovery;

  // 1) Deferred APPLY must hold while on the Winlogon lock screen
  expect(should_hold_deferred_apply(true), "hold deferred APPLY while lock screen is active");
  expect(!should_hold_deferred_apply(false), "release deferred APPLY once unlocked");

  // 2) Inactive Kiln work monitor (ready=false / no desktop info) must not poison stream APPLY
  expect(kiln_monitor_is_live(true, true, true), "owned + active desktop info + display name is live");
  expect(!kiln_monitor_is_live(false, true, true), "unowned monitor is not live");
  expect(!kiln_monitor_is_live(true, false, true), "missing desktop info is not live");
  expect(!kiln_monitor_is_live(true, true, false), "empty display name is not live");
  expect(!kiln_monitor_is_live(true, false, false), "ready=false stub is not live");

  // 3) Display wake on DXGI_ERROR_SESSION_DISCONNECTED is throttled
  expect(should_attempt_display_wake(true, true, -1), "first disconnect triggers display wake");
  expect(!should_attempt_display_wake(true, true, 0), "immediate repeat is throttled");
  expect(!should_attempt_display_wake(true, true, kDisplayWakeCooldownMs - 1), "before cooldown is throttled");
  expect(should_attempt_display_wake(true, true, kDisplayWakeCooldownMs), "at cooldown wake is allowed again");
  expect(!should_attempt_display_wake(false, true, -1), "no attached output: do not wake");
  expect(!should_attempt_display_wake(true, false, -1), "other DXGI error: do not wake");

  // 4) Unrecoverable capture init stall exits cleanly instead of infinite black screen
  expect(!is_unrecoverable_capture_stall(0, 0), "fresh start is not stalled");
  expect(!is_unrecoverable_capture_stall(kCaptureInitGiveUpMs - 1, 100), "below time limit keeps retrying");
  expect(!is_unrecoverable_capture_stall(kCaptureInitGiveUpMs, kMinFailuresBeforeGiveUp - 1), "single slow call keeps retrying");
  expect(is_unrecoverable_capture_stall(kCaptureInitGiveUpMs, kMinFailuresBeforeGiveUp), "at time limit and failure floor gives up");
  expect(is_unrecoverable_capture_stall(kCaptureInitGiveUpMs + 5000, 20), "past budget gives up");

  // 5) 2026-12-08: a locked H1 whose monitors went to sleep composes nothing, so capture never gets a
  //    first frame (WGC black, DXGI timeouts). Nudge the mouse (net zero) to light the display.
  expect(!should_nudge_dark_display(false, false, kDarkDisplayNudgeAfterMs - 1, -1), "too early: wait for the first frame");
  expect(should_nudge_dark_display(false, false, kDarkDisplayNudgeAfterMs, -1), "no first frame after the wait: nudge");
  expect(should_nudge_dark_display(true, true, kDarkDisplayNudgeAfterMs, -1), "locked and frames stopped: nudge");
  expect(!should_nudge_dark_display(true, false, 60000, -1), "unlocked idle desktop that already sent a frame: never nudge");
  expect(!should_nudge_dark_display(false, false, 60000, kDarkDisplayNudgeCooldownMs - 1), "cooldown throttles repeats");
  expect(should_nudge_dark_display(false, true, 60000, kDarkDisplayNudgeCooldownMs), "after cooldown nudge again");

  if (failures) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("ok\n");
  return 0;
}
