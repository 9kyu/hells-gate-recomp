#pragma once

#include <filesystem>
#include <functional>

namespace video_menu {

struct MonitorInfo {
  int native_width = 1920;
  int native_height = 1080;
  int max_refresh = 60;
};

struct Handlers {
  std::function<void(std::function<void()>)> run_on_ui_thread;
  std::function<void(bool)> set_fps_overlay;
};

// query_monitor runs once, when the Options menu is first built: the game
// window exists by then, so it reads the monitor the game is on, and startup
// does not pay for enumerating the monitor's modes.
void Configure(const std::filesystem::path& config_path,
               std::function<MonitorInfo()> query_monitor, Handlers handlers);
void SyncLiveState();

}  // namespace video_menu
