#pragma once

#include <filesystem>
#include <functional>
#include <utility>
#include <vector>

namespace video_menu {

struct MonitorInfo {
  int native_width = 1920;
  int native_height = 1080;
  int max_refresh = 60;
  std::vector<std::pair<int, int>> resolutions;  // Unique filtered monitor modes, native first
};

struct Handlers {
  std::function<void(std::function<void()>)> run_on_ui_thread;
  std::function<void(bool)> set_fps_overlay;
};

void Configure(const std::filesystem::path& config_path, MonitorInfo monitor, Handlers handlers);
void SyncLiveState();

}  // namespace video_menu
