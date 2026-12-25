/**
 * @file src/apollide/resume_mode.h
 * @brief Apollide: a client resuming a paused session gets its own display mode on the
 * virtual display that is already there (the app and its windows stay put).
 */
#pragma once

#include <optional>
#include <string>

namespace apollide::resume_mode {
  /**
   * A client resuming the running app takes its picture over: other devices watching it are
   * disconnected first (the app keeps running, exactly as when they close their window), so the
   * resume continues as an unshared one and `match_virtual_output` can give it its own mode.
   * Remote Monitor / Remote Input streams are left alone. Call with the stream lifecycle lock
   * held (both resume entry points hold it). Returns true when someone was disconnected.
   */
  bool take_over_from_other_viewers(const std::string &caller_uuid, bool input_only);

  /**
   * Switch the virtual display behind `output_identifier` (device id or \\.\DISPLAYn) to the
   * requested mode when nobody is watching it. Physical monitors, Remote Input and a display
   * someone else is streaming are never touched. When the display does not list the mode (another
   * aspect ratio), the running app's own virtual display (`owner_uuid`'s, found by its EDID identity
   * only) is made again in that mode and capture is pointed at it. A display someone else made (a
   * browser stream's) is never made again: the client joins it in its current mode, so it stays on
   * the running app. The mode is read back afterwards and set again when Windows lit the display in
   * a mode it remembered; the log only claims what was read. Returns true when the mode was changed
   * or the display was made again.
   */
  bool match_virtual_output(
    const std::string &output_identifier,
    int width,
    int height,
    int refresh_millihz,
    bool nobody_watching,
    bool input_only,
    const std::string &owner_uuid,
    const std::string &client_name
  );

  /**
   * A browser (WebRTC) stream resuming the paused app gets its own mode on the paused virtual
   * display (`device_id`), the same way as `match_virtual_output`: switch the mode, and when the
   * display does not list it, make the display again in that mode (old mode back if that fails).
   * The owner is the browser's own stable id or the paused app's owner. `fps` is whole hertz.
   * Call only when no other stream is on (the browser resume path checks). Returns the display to
   * capture when the mode changed (the device id can change when the display is made again).
   */
  std::optional<std::string> match_webrtc_resume(
    const std::string &device_id,
    int width,
    int height,
    int fps,
    const std::string &session_stable_id,
    const std::string &client_name
  );

  /**
   * A resume that joins the paused app's display lays the displays out again when they drifted
   * from the exclusive layout: only the stream's display (`output_identifier`, a device id) and a
   * live Kiln work monitor (`kiln_device`, empty when off) stay on, and the stream's display is the
   * main one. Without this a browser stream that ended in between could leave the dummy HDMI on and
   * its own display behind, and the lock screen showed only on the dummy (11-02, black screen).
   * Never runs while someone else is watching, for Remote Input, or when the layout setting is not
   * exclusive. The stream's display keeps the mode it had: the mode is read before, and set again
   * when the layout Windows loaded had another one. Returns true when the layout was applied.
   */
  bool restore_exclusive_layout(
    const std::string &output_identifier,
    const std::string &kiln_device,
    bool nobody_watching,
    bool input_only
  );
}  // namespace apollide::resume_mode
