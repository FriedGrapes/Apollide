/**
 * @file src/apollide/display_heal.h
 * @brief Apollide: re-light the Windows desktop when it is left with no active display path.
 *
 * 2026-12-01/02 on H1: activating the stream's virtual display was accepted by Windows but the
 * target never came up (error 1237), the following APPLY failed, and the desktop ended with
 * zero active paths — QDC_ONLY_ACTIVE_PATHS returned ERROR_NOT_SUPPORTED and DXGI
 * DuplicateOutput returned 0x887A0025 for every stream until a reboot. A single
 * SetDisplayConfig(SDC_APPLY | SDC_USE_DATABASE_CURRENT) brought the dummy HDMI back.
 */
#pragma once

namespace apollide::display_heal {
  /**
   * If Windows has no active display path while some target is still available, re-apply the
   * saved configuration (then "extend" as a second step) so capture has a desktop again.
   * Cheap when healthy (one GetDisplayConfigBufferSizes call) and throttled when it acts.
   * @param reason short tag for the log ("vd_activation_failed", "apply_failed", "capture", ...)
   * @return true when it found the desktop dark and lit at least one path again.
   */
  bool heal_if_desktop_dark(const char *reason);
}  // namespace apollide::display_heal
