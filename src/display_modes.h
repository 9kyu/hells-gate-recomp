#pragma once

// The monitor that shows the game window, read from the OS.
//
// The executable links its own static copy of SDL, separate from the one in
// rexruntime.dll that owns the window, and its video subsystem is never
// initialized: SDL display queries made from here return nothing. On Windows
// the modes come from the display driver instead; elsewhere this falls back
// to SDL.

#include <vector>

namespace display_modes {

struct Mode {
  int width = 0;
  int height = 0;
  int refresh = 0;  // Hz, 0 when unknown
};

struct Monitor {
  // The desktop mode (what the monitor runs at outside exclusive fullscreen).
  int native_width = 0;
  int native_height = 0;
  int native_refresh = 0;
  std::vector<Mode> modes;  // Every mode the driver offers, unsorted
};

// Desktop mode only (cheap).
Monitor QueryNative();
// Desktop mode and every mode the driver offers.
Monitor QueryWithModes();

}  // namespace display_modes
