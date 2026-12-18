#include "display_modes.h"

#include <utility>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_video.h>
#endif

namespace display_modes {

namespace {

#if defined(_WIN32)

// The largest visible top-level window of this process: the game window.
BOOL CALLBACK FindGameWindow(HWND hwnd, LPARAM param) {
  DWORD pid = 0;
  GetWindowThreadProcessId(hwnd, &pid);
  if (pid != GetCurrentProcessId() || !IsWindowVisible(hwnd)) return TRUE;
  RECT rect;
  if (!GetWindowRect(hwnd, &rect)) return TRUE;
  auto* best = reinterpret_cast<std::pair<HWND, LONGLONG>*>(param);
  const LONGLONG area = LONGLONG(rect.right - rect.left) * (rect.bottom - rect.top);
  if (area > best->second) *best = {hwnd, area};
  return TRUE;
}

Monitor Query(bool with_modes) {
  Monitor monitor;
  std::pair<HWND, LONGLONG> best{nullptr, 0};
  EnumWindows(FindGameWindow, reinterpret_cast<LPARAM>(&best));
  HMONITOR handle = best.first ? MonitorFromWindow(best.first, MONITOR_DEFAULTTOPRIMARY)
                               : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
  MONITORINFOEXW info{};
  info.cbSize = sizeof(info);
  const wchar_t* device = GetMonitorInfoW(handle, &info) ? info.szDevice : nullptr;

  // Registry settings stay at the desktop mode while an exclusive fullscreen
  // mode is active, so "native" does not follow the game's own mode changes.
  DEVMODEW mode{};
  mode.dmSize = sizeof(mode);
  if ((EnumDisplaySettingsW(device, ENUM_REGISTRY_SETTINGS, &mode) && mode.dmPelsWidth) ||
      EnumDisplaySettingsW(device, ENUM_CURRENT_SETTINGS, &mode)) {
    monitor.native_width = int(mode.dmPelsWidth);
    monitor.native_height = int(mode.dmPelsHeight);
    monitor.native_refresh = mode.dmDisplayFrequency > 1 ? int(mode.dmDisplayFrequency) : 0;
  }
  if (with_modes) {
    for (DWORD i = 0;; ++i) {
      DEVMODEW m{};
      m.dmSize = sizeof(m);
      if (!EnumDisplaySettingsW(device, i, &m)) break;
      monitor.modes.push_back({int(m.dmPelsWidth), int(m.dmPelsHeight),
                               m.dmDisplayFrequency > 1 ? int(m.dmDisplayFrequency) : 0});
    }
  }
  return monitor;
}

#else

Monitor Query(bool with_modes) {
  Monitor monitor;
  const SDL_DisplayID display = SDL_GetPrimaryDisplay();
  if (!display) return monitor;
  if (const SDL_DisplayMode* dm = SDL_GetDesktopDisplayMode(display)) {
    monitor.native_width = dm->w;
    monitor.native_height = dm->h;
    monitor.native_refresh = dm->refresh_rate > 1.0f ? int(dm->refresh_rate + 0.5f) : 0;
  }
  if (with_modes) {
    int count = 0;
    if (SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(display, &count)) {
      for (int i = 0; i < count; ++i) {
        if (!modes[i]) continue;
        monitor.modes.push_back({modes[i]->w, modes[i]->h,
                                 modes[i]->refresh_rate > 1.0f
                                     ? int(modes[i]->refresh_rate + 0.5f)
                                     : 0});
      }
      SDL_free(modes);
    }
  }
  return monitor;
}

#endif

}  // namespace

Monitor QueryNative() { return Query(false); }
Monitor QueryWithModes() { return Query(true); }

}  // namespace display_modes
