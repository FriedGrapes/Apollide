// Apollide: standalone test for display_heal_math.h (g++ -std=c++20 -I. tests/apollide/test_display_heal_math.cpp)
#include "src/apollide/display_heal_math.h"

#include <cstdio>

static int failures = 0;

static void expect(bool got, const char *what) {
  if (!got) {
    std::printf("FAIL %s\n", what);
    ++failures;
  }
}

int main() {
  using namespace apollide::display_heal;

  // 1) 2026-12-02 H1: ONLY_ACTIVE -> 50, HDMI + WebRTC available -> heal
  expect(classify(kErrorNotSupported, 0, 2) == state_e::heal, "no active path with available targets heals");
  expect(classify(0, 0, 1) == state_e::heal, "query ok but zero active paths heals");
  expect(classify(0, 1, 2) == state_e::healthy, "one active path is healthy");
  expect(classify(kErrorNotSupported, 0, 0) == state_e::nothing_to_light, "nothing available cannot be healed");

  // 2) cooldown
  expect(may_attempt(-1), "first heal is allowed");
  expect(!may_attempt(100), "heal right after another is throttled");
  expect(may_attempt(kHealCooldownMs), "heal after cooldown is allowed");

  // 3) step order: database first (proven on H1), then extend, then stop
  expect(next_step(step_e::database_current) == step_e::topology_extend, "database current then extend");
  expect(next_step(step_e::topology_extend) == step_e::done, "extend is the last step");
  expect(next_step(step_e::done) == step_e::done, "done stays done");

  // 4) DXGI statuses: 0x887A0025 is what H1 really returned
  expect(is_desktop_gone_status(0x887A0025u), "MODE_CHANGE_IN_PROGRESS counts");
  expect(is_desktop_gone_status(0x887A0028u), "SESSION_DISCONNECTED counts");
  expect(!is_desktop_gone_status(0x80070005u), "E_ACCESSDENIED (secure desktop) is not a heal case");
  expect(!is_desktop_gone_status(0u), "S_OK is not a heal case");

  // 5) virtual display fallback (2026-12-02 20:58 phone resume: VD never listed, HDMI live)
  expect(should_fall_back_to_desktop(false, 1, kVirtualDisplayFallbackMs), "missing VD with a live display falls back after the limit");
  expect(!should_fall_back_to_desktop(false, 1, kVirtualDisplayFallbackMs - 1), "keeps waiting before the limit");
  expect(!should_fall_back_to_desktop(true, 2, 60000), "listed VD never falls back");
  expect(!should_fall_back_to_desktop(false, 0, 60000), "no display at all never falls back");

  if (failures == 0) {
    std::printf("display_heal_math: all passed\n");
  }
  return failures == 0 ? 0 : 1;
}
