#include "video_menu.h"

#include "game_language.h"
#include "guest_memory.h"

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging/macros.h>
#include <rex/ppc/context.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <toml++/toml.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

constexpr uint32_t kOptionsVtable = 0x82162048u;
constexpr uint32_t kMenuInputEnabledOffset = 88;
constexpr uint32_t kMenuBackEnabledOffset = 92;
constexpr uint32_t kSelectedRowOffset = 648;
constexpr uint32_t kMenuListOffset = 688;
constexpr uint32_t kMenuItemSize = 128;
constexpr uint32_t kMenuItemLabelSize = 64;
constexpr uint32_t kMenuItemStateFunction = 68;
constexpr uint32_t kMenuItemType = 92;
constexpr uint32_t kMenuItemTarget = 120;
constexpr uint32_t kMenuItemValue = 124;
constexpr uint32_t kMenuItemTypeList = 1;
constexpr uint32_t kAlwaysVisibleState = 0x82374AA8u;
constexpr uint32_t kSubtitlesValue = 0x82B5DCD8u;
constexpr uint32_t kOnLabel = 0x8215DE3Cu;
constexpr uint32_t kOffLabel = 0x8215DE28u;
constexpr uint32_t kBackSoundGlobal = 0x82CA6420u;
constexpr uint32_t kCountFunction = 0x823D1948u;
constexpr uint32_t kLabelFunction = 0x823D1A50u;
constexpr uint32_t kSetFunction = 0x823D1A68u;
constexpr uint32_t kGetFunction = 0x823D1A90u;
constexpr uint32_t kInputLeft = 6;
constexpr uint32_t kInputRight = 7;
constexpr char kVideoCalibrationLabel[] = "$options_menu_video_calibration";
constexpr uint32_t kObjectStride = 16;
constexpr uint32_t kMaxSettings = 16;

using Item = std::array<uint8_t, kMenuItemSize>;

struct Option {
  std::string text;
  uint32_t guest_text = 0;
};

struct Setting {
  std::string label;
  std::vector<Option> options;
  std::function<int()> current;
  std::function<void(int)> apply;
  int selected = 0;
};

std::recursive_mutex g_mutex;
std::filesystem::path g_config_path;
video_menu::MonitorInfo g_monitor;
video_menu::Handlers g_handlers;
std::vector<Setting> g_settings;
uint32_t g_block = 0;
uint32_t g_objects = 0;
uint32_t g_marker = 0;
uint32_t g_wrap_object = 0;
uint32_t g_wrap_value = 0;
std::unordered_map<uint32_t, std::vector<Item>> g_normal_lists;
std::unordered_map<uint32_t, uint32_t> g_video_row_index;
std::set<uint32_t> g_video_screens;
std::string g_resolution_cached;

std::string Resolution(int w, int h) { return std::to_string(w) + "x" + std::to_string(h); }

bool ParseResolution(const std::string& text, int& w, int& h) {
  return std::sscanf(text.c_str(), "%dx%d", &w, &h) == 2 && w >= 320 && h >= 320;
}

void RunOnUiThread(std::function<void()> fn) {
  if (g_handlers.run_on_ui_thread) {
    g_handlers.run_on_ui_thread(std::move(fn));
  } else {
    fn();
  }
}

void SetCvar(const char* name, std::string value) {
  RunOnUiThread([name, value = std::move(value)] { rex::cvar::SetFlagByName(name, value); });
}

void Save(const std::function<void(toml::table&)>& edit) {
  if (g_config_path.empty()) return;
  toml::table table;
  {
    std::ifstream in(g_config_path, std::ios::binary);
    if (in) {
      try {
        table = toml::parse(in);
      } catch (const toml::parse_error& e) {
        REXLOG_WARN("VIDEO: could not read the config to save settings: {}", e.what());
        return;
      }
    }
  }
  edit(table);
  std::filesystem::path tmp = g_config_path;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) {
      REXLOG_WARN("VIDEO: could not write temp config");
      return;
    }
    out << table << '\n';
    out.flush();
    if (!out.good()) {
      REXLOG_WARN("VIDEO: failed flushing temp config");
      return;
    }
  }
  std::error_code ec;
  std::filesystem::rename(tmp, g_config_path, ec);
  if (ec) {
    ec.clear();
    std::filesystem::copy_file(tmp, g_config_path,
                               std::filesystem::copy_options::overwrite_existing, ec);
    std::error_code rm_ec;
    std::filesystem::remove(tmp, rm_ec);
    if (ec) {
      REXLOG_WARN("VIDEO: could not replace config file: {}", ec.message());
    }
  }
}

Setting OnOff(std::string label, std::function<bool()> get, std::function<void(bool)> set) {
  Setting s;
  s.label = std::move(label);
  s.options = {{"", kOffLabel}, {"", kOnLabel}};
  s.current = [get] { return get() ? 1 : 0; };
  s.apply = [set](int i) { set(i == 1); };
  return s;
}

int Nearest(const std::vector<double>& values, double value) {
  int best = 0;
  for (int i = 1; i < int(values.size()); ++i) {
    if (std::abs(values[i] - value) < std::abs(values[best] - value)) best = i;
  }
  return best;
}

void BuildSettings() {
  using game_language::Tr;
  g_settings.clear();

  // 1. Resolution (filtered real monitor hardware modes only, native first).
  {
    Setting s;
    s.label = Tr(game_language::kResolution);
    std::vector<std::pair<int, int>> sizes = g_monitor.resolutions;
    if (sizes.empty()) {
      sizes.emplace_back(g_monitor.native_width, g_monitor.native_height);
    }
    int cw = 0, ch = 0;
    if (ParseResolution(g_resolution_cached, cw, ch) &&
        std::find(sizes.begin(), sizes.end(), std::make_pair(cw, ch)) == sizes.end()) {
      sizes.emplace_back(cw, ch);
    }
    for (const auto& [w, h] : sizes) s.options.push_back({Resolution(w, h)});
    s.current = [sizes] {
      int w = 0, h = 0;
      if (!ParseResolution(g_resolution_cached, w, h)) return 0;
      for (int i = 0; i < int(sizes.size()); ++i) {
        if (sizes[i].first == w && sizes[i].second == h) return i;
      }
      return 0;
    };
    s.apply = [sizes](int i) {
      std::string value = Resolution(sizes[i].first, sizes[i].second);
      g_resolution_cached = value;
      SetCvar("dante_resolution", value);
      Save([&](toml::table& t) {
        t.insert_or_assign("dante_resolution", value);
        t.insert_or_assign("render_resolution", value);
      });
    };
    g_settings.push_back(std::move(s));
  }

  // 2. Aspect Ratio (strictly Auto = monitor aspect, Original = 16:9 with black bars).
  {
    Setting s;
    s.label = Tr(game_language::kAspectRatio);
    s.options = {{Tr(game_language::kAspectAuto)}, {Tr(game_language::kAspectOriginal)}};
    s.current = [] {
      const double a = rex::cvar::Query<double>("ultrawide_target_aspect");
      return std::abs(a - 16.0 / 9.0) < 0.02 ? 1 : 0;
    };
    s.apply = [](int i) {
      if (i == 1) {
        SetCvar("ultrawide_target_aspect", "1.7778");
        Save([](toml::table& t) {
          t.insert_or_assign("aspect", std::string("16:9"));
          t.insert_or_assign("ultrawide_target_aspect", 1.7778);
        });
      } else {
        SetCvar("ultrawide_target_aspect", "0.0000");
        Save([](toml::table& t) {
          t.insert_or_assign("aspect", std::string("auto"));
          t.insert_or_assign("ultrawide_target_aspect", 0.0);
        });
      }
    };
    g_settings.push_back(std::move(s));
  }

  // 3. Frame Rate (multiples of 60 up to monitor max refresh rate).
  {
    Setting s;
    s.label = Tr(game_language::kFrameRate);
    std::vector<double> rates;
    for (int rate : {60, 120, 180, 240}) {
      if (rate > 60 && rate > g_monitor.max_refresh + 1) break;
      rates.push_back(rate);
      s.options.push_back({std::to_string(rate) + " FPS"});
    }
    s.current = [rates] {
      return Nearest(rates, rex::cvar::Query<double>("video_mode_refresh_rate"));
    };
    s.apply = [rates](int i) {
      const int rate = int(rates[i]);
      SetCvar("video_mode_refresh_rate", std::to_string(rate));
      Save([&](toml::table& t) {
        t.insert_or_assign("video_mode_refresh_rate", int64_t(rate));
        t.insert_or_assign("frame_rate", int64_t(rate));
      });
    };
    g_settings.push_back(std::move(s));
  }

  // 4. Shadow Quality (Low 1x, Medium 2x, High 4x).
  {
    Setting s;
    s.label = Tr(game_language::kShadowQuality);
    const std::vector<double> scales = {1, 2, 4};
    s.options = {{Tr(game_language::kLow)}, {Tr(game_language::kMedium)}, {Tr(game_language::kHigh)}};
    s.current = [scales] { return Nearest(scales, rex::cvar::Query<int32_t>("dante_shadow_scale")); };
    s.apply = [scales](int i) {
      const int scale = int(scales[i]);
      SetCvar("dante_shadow_scale", std::to_string(scale));
      Save([&](toml::table& t) {
        t.insert_or_assign("dante_shadow_scale", int64_t(scale));
        t.insert_or_assign("shadow_scale", int64_t(scale));
      });
    };
    g_settings.push_back(std::move(s));
  }

  // 5. Fullscreen (native localized Off / On).
  g_settings.push_back(OnOff(
      Tr(game_language::kFullscreen), [] { return rex::cvar::Query<bool>("fullscreen"); },
      [](bool on) {
        SetCvar("fullscreen", on ? "true" : "false");
        Save([&](toml::table& t) { t.insert_or_assign("fullscreen", on); });
      }));

  // 6. FPS Counter (native localized Off / On, synced both ways with F1).
  g_settings.push_back(OnOff(
      Tr(game_language::kFpsCounter),
      [] { return rex::cvar::Query<bool>("show_fps_overlay"); },
      [](bool on) {
        RunOnUiThread([on] {
          if (g_handlers.set_fps_overlay) {
            g_handlers.set_fps_overlay(on);
          } else {
            rex::cvar::SetFlagByName("show_fps_overlay", on ? "true" : "false");
          }
        });
        Save([&](toml::table& t) { t.insert_or_assign("show_fps_overlay", on); });
      }));
}

uint32_t GuestString(const std::string& text) {
  auto* memory = rex::system::kernel_memory();
  const uint32_t size = uint32_t(text.size() + 1 + 15) & ~15u;
  const uint32_t address = memory->SystemHeapAlloc(size);
  if (!address) return 0;
  auto* host = memory->TranslateVirtual<uint8_t*>(address);
  std::memset(host, 0, size);
  std::memcpy(host, text.data(), text.size());
  return address;
}

bool EnsureSetup() {
  if (g_block) return true;
  BuildSettings();
  if (g_settings.size() > kMaxSettings) g_settings.resize(kMaxSettings);
  auto* memory = rex::system::kernel_memory();
  g_block = memory->SystemHeapAlloc(16 + kMaxSettings * kObjectStride + 16);
  if (!g_block) {
    REXLOG_ERROR("VIDEO: could not allocate guest memory for the video menu");
    g_settings.clear();
    return false;
  }
  auto* base = memory->TranslateVirtual<uint8_t*>(0);
  guest::Store32(base, g_block + 0, kCountFunction);
  guest::Store32(base, g_block + 4, kLabelFunction);
  guest::Store32(base, g_block + 8, kSetFunction);
  guest::Store32(base, g_block + 12, kGetFunction);
  g_objects = g_block + 16;
  for (uint32_t i = 0; i < kMaxSettings; ++i) {
    guest::Store32(base, g_objects + i * kObjectStride, g_block);
  }
  g_marker = g_objects + kMaxSettings * kObjectStride;
  for (auto& setting : g_settings) {
    for (auto& option : setting.options) {
      if (!option.guest_text) option.guest_text = GuestString(option.text);
    }
  }
  return true;
}

Setting* SettingFor(uint32_t object) {
  if (!g_block || object < g_objects) return nullptr;
  const uint32_t offset = object - g_objects;
  if (offset % kObjectStride) return nullptr;
  const uint32_t index = offset / kObjectStride;
  return index < g_settings.size() ? &g_settings[index] : nullptr;
}

bool IsOptionsScreen(const uint8_t* base, uint32_t screen) {
  return guest::IsPlausibleAddress(screen) && guest::Load32(base, screen) == kOptionsVtable;
}

std::vector<Item> ReadList(const uint8_t* base, uint32_t screen) {
  const uint32_t list = screen + kMenuListOffset;
  const uint32_t items = guest::Load32(base, list);
  const uint32_t count = guest::Load32(base, list + 4);
  std::vector<Item> out(items ? count : 0);
  for (uint32_t i = 0; i < out.size(); ++i) {
    std::memcpy(out[i].data(), guest::Ptr(base, items + i * kMenuItemSize), kMenuItemSize);
  }
  return out;
}

void SetLabel(Item& item, const std::string& label) {
  std::memset(item.data(), 0, kMenuItemLabelSize);
  std::memcpy(item.data(), label.data(), std::min<size_t>(label.size(), kMenuItemLabelSize - 1));
}

void Put32(Item& item, uint32_t offset, uint32_t value) {
  value = __builtin_bswap32(value);
  std::memcpy(item.data() + offset, &value, 4);
}

uint32_t Get32(const Item& item, uint32_t offset) {
  uint32_t value;
  std::memcpy(&value, item.data() + offset, 4);
  return __builtin_bswap32(value);
}

}  // namespace

REX_EXTERN(sub_823E2140);
REX_EXTERN(sub_823CED48);
REX_EXTERN(sub_823D8BF8);
REX_EXTERN(sub_823CEF10);
REX_EXTERN(sub_82597DB8);
REX_EXTERN(sub_82597E08);
REX_EXTERN(sub_825AB678);
REX_EXTERN(sub_82634F90);

namespace {

bool IsUiBusy(PPCContext& ctx, uint8_t* base) {
  const uint64_t r3 = ctx.r3.u64, r4 = ctx.r4.u64, r5 = ctx.r5.u64;
  sub_82634F90(ctx, base);
  const bool busy = (ctx.r3.u32 & 0xFF) != 0;
  ctx.r3.u64 = r3;
  ctx.r4.u64 = r4;
  ctx.r5.u64 = r5;
  return busy;
}

uint32_t QueryButton(PPCContext& ctx, uint8_t* base, void (*fn)(PPCContext&, uint8_t*)) {
  const uint64_t r3 = ctx.r3.u64, r4 = ctx.r4.u64, r5 = ctx.r5.u64;
  fn(ctx, base);
  const uint32_t result = ctx.r3.u32;
  ctx.r3.u64 = r3;
  ctx.r4.u64 = r4;
  ctx.r5.u64 = r5;
  return result;
}

void PlayBackSound(PPCContext& ctx, uint8_t* base) {
  const uint32_t stack = ctx.r1.u32;
  const uint32_t sound_struct = (stack - 64) & ~15u;
  const uint32_t frame = sound_struct - 128;
  guest::Store32(base, frame, stack);
  guest::Store32(base, sound_struct + 0, guest::Load32(base, kBackSoundGlobal));
  *guest::Ptr(base, sound_struct + 4) = 0;
  guest::Store32(base, sound_struct + 8, 0);
  ctx.r1.u32 = frame;
  ctx.r3.u32 = sound_struct;
  ctx.r4.u64 = 0;
  sub_825AB678(ctx, base);
  ctx.r1.u32 = stack;
}

void StepOption(PPCContext& ctx, uint8_t* base, uint32_t screen, int32_t dir) {
  const uint32_t stack = ctx.r1.u32;
  const uint32_t frame = (stack - 128) & ~15u;
  guest::Store32(base, frame, stack);
  ctx.r1.u32 = frame;
  ctx.r3.u32 = screen;
  ctx.r4.s64 = dir;
  sub_823CEF10(ctx, base);
  ctx.r1.u32 = stack;
}

void Rebuild(PPCContext& ctx, uint8_t* base, uint32_t screen, const std::vector<Item>& items,
             bool refresh, int32_t select_row = -1) {
  const uint32_t stack = ctx.r1.u32;
  const uint32_t temp = (stack - 512) & ~15u;
  const uint32_t frame = temp - 128;
  const uint32_t list = screen + kMenuListOffset;
  guest::Store32(base, list + 4, 0);
  for (const auto& item : items) {
    std::memcpy(guest::Ptr(base, temp), item.data(), kMenuItemSize);
    ctx.r1.u32 = frame;
    guest::Store32(base, frame, stack);
    ctx.r3.u32 = list;
    ctx.r4.u32 = temp;
    sub_823E2140(ctx, base);
  }
  if (refresh) {
    ctx.r1.u32 = frame;
    guest::Store32(base, frame, stack);
    ctx.r3.u32 = screen;
    sub_823CED48(ctx, base);
    if (select_row >= 0 && select_row < int32_t(items.size())) {
      guest::Store32(base, screen + kSelectedRowOffset, uint32_t(select_row));
    }
    ctx.r1.u32 = frame;
    ctx.r3.u32 = screen;
    sub_823D8BF8(ctx, base);
  }
  ctx.r1.u32 = stack;
}

void EnterVideo(PPCContext& ctx, uint8_t* base, uint32_t screen) {
  auto normal = g_normal_lists.find(screen);
  if (normal == g_normal_lists.end() || !EnsureSetup()) return;
  const Item* templ = nullptr;
  for (const auto& item : normal->second) {
    if (Get32(item, kMenuItemValue) == kSubtitlesValue) templ = &item;
  }
  if (!templ) {
    REXLOG_WARN("VIDEO: no Subtitles entry to copy for the video menu");
    return;
  }
  std::vector<Item> items;
  for (uint32_t i = 0; i < g_settings.size(); ++i) {
    auto& setting = g_settings[i];
    setting.selected = std::clamp(setting.current(), 0, int(setting.options.size()) - 1);
    Item item = *templ;
    SetLabel(item, setting.label);
    Put32(item, kMenuItemStateFunction, kAlwaysVisibleState);
    Put32(item, kMenuItemType, kMenuItemTypeList);
    Put32(item, kMenuItemTarget, 0);
    Put32(item, kMenuItemValue, g_objects + i * kObjectStride);
    items.push_back(item);
  }
  g_wrap_object = 0;
  Rebuild(ctx, base, screen, items, true, 0);
  g_video_screens.insert(screen);
  REXLOG_INFO("VIDEO: video settings opened ({} entries)", items.size());
}

void LeaveVideo(PPCContext& ctx, uint8_t* base, uint32_t screen, bool refresh) {
  g_wrap_object = 0;
  g_video_screens.erase(screen);
  auto normal = g_normal_lists.find(screen);
  if (normal == g_normal_lists.end()) return;
  auto row_it = g_video_row_index.find(screen);
  const int32_t select_row = row_it != g_video_row_index.end() ? int32_t(row_it->second) : -1;
  Rebuild(ctx, base, screen, normal->second, refresh, select_row);
}

}  // namespace

namespace video_menu {

void Configure(const std::filesystem::path& config_path, MonitorInfo monitor, Handlers handlers) {
  std::lock_guard lock(g_mutex);
  g_config_path = config_path;
  g_monitor = std::move(monitor);
  g_handlers = std::move(handlers);
  g_resolution_cached = rex::cvar::Query<std::string>("dante_resolution");
}

void SyncLiveState() {
  std::lock_guard lock(g_mutex);
  for (auto& setting : g_settings) {
    if (!setting.options.empty()) {
      setting.selected = std::clamp(setting.current(), 0, int(setting.options.size()) - 1);
    }
  }
}

}  // namespace video_menu

REX_EXTERN(__imp__sub_823D1ED0);
REX_HOOK_RAW(sub_823D1ED0) {
  const uint32_t screen = ctx.r3.u32;
  __imp__sub_823D1ED0(ctx, base);
  if (!IsOptionsScreen(base, screen)) return;
  std::lock_guard lock(g_mutex);
  if (!EnsureSetup()) return;

  std::vector<Item> items = ReadList(base, screen);
  int calibration = -1;
  for (int i = 0; i < int(items.size()); ++i) {
    if (Get32(items[i], kMenuItemTarget) == g_marker) {
      return;  // Already injected on this screen instance.
    }
    if (std::strncmp(reinterpret_cast<const char*>(items[i].data()), kVideoCalibrationLabel,
                     kMenuItemLabelSize) == 0) {
      calibration = i;
    }
  }
  if (calibration < 0) {
    REXLOG_WARN("VIDEO: no Video Calibration entry in the options menu");
    return;
  }
  Item video = items[calibration];
  SetLabel(video, game_language::Tr(game_language::kVideo));
  Put32(video, kMenuItemTarget, g_marker);
  const uint32_t insert_at = uint32_t(calibration + 1);
  items.insert(items.begin() + insert_at, video);
  Rebuild(ctx, base, screen, items, false);
  g_normal_lists[screen] = std::move(items);
  g_video_row_index[screen] = insert_at;
  g_video_screens.erase(screen);
  REXLOG_INFO("VIDEO: options menu {:08X} has a Video entry at row {}", screen, insert_at);
}

REX_EXTERN(__imp__sub_823D8D70);
REX_HOOK_RAW(sub_823D8D70) {
  const uint32_t item = ctx.r4.u32;
  if (!g_marker || !guest::IsPlausibleAddress(item) ||
      guest::Load32(base, item + kMenuItemTarget) != g_marker) {
    __imp__sub_823D8D70(ctx, base);
    return;
  }
  std::lock_guard lock(g_mutex);
  EnterVideo(ctx, base, ctx.r3.u32);
  ctx.r3.u64 = 0;
}

REX_EXTERN(__imp__sub_823CEA28);
REX_HOOK_RAW(sub_823CEA28) {
  const uint32_t screen = ctx.r3.u32;
  const uint32_t input = ctx.r4.u32;
  const uint64_t r5 = ctx.r5.u64;
  {
    std::lock_guard lock(g_mutex);
    if (g_video_screens.count(screen)) {
      if (!IsOptionsScreen(base, screen)) {
        g_video_screens.erase(screen);
        g_normal_lists.erase(screen);
        g_video_row_index.erase(screen);
      } else if (*guest::Ptr(base, screen + kMenuInputEnabledOffset) != 0 &&
                 !IsUiBusy(ctx, base)) {
        const uint32_t back_btn = QueryButton(ctx, base, sub_82597E08);
        const uint32_t confirm_btn = QueryButton(ctx, base, sub_82597DB8);

        if (input == back_btn && *guest::Ptr(base, screen + kMenuBackEnabledOffset) != 0) {
          PlayBackSound(ctx, base);
          LeaveVideo(ctx, base, screen, true);
          ctx.r3.u64 = 0;
          return;
        }

        const uint32_t row = guest::Load32(base, screen + kSelectedRowOffset);
        if (row < g_settings.size()) {
          Setting& s = g_settings[row];
          const int count = int(s.options.size());
          const uint32_t obj = g_objects + row * kObjectStride;
          if (count >= 2) {
            if (input == confirm_btn) {
              if (count == 2) {
                StepOption(ctx, base, screen, s.selected == 0 ? 1 : -1);
              } else if (s.selected + 1 < count) {
                StepOption(ctx, base, screen, 1);
              } else {
                g_wrap_object = obj;
                g_wrap_value = uint32_t(-1);
                StepOption(ctx, base, screen, 1);
                g_wrap_object = 0;
              }
              ctx.r3.u64 = 0;
              return;
            }
            if (input == kInputRight && s.selected + 1 >= count) {
              g_wrap_object = obj;
              g_wrap_value = uint32_t(-1);
              StepOption(ctx, base, screen, 1);
              g_wrap_object = 0;
              ctx.r3.u64 = 0;
              return;
            }
            if (input == kInputLeft && s.selected <= 0) {
              g_wrap_object = obj;
              g_wrap_value = uint32_t(count);
              StepOption(ctx, base, screen, -1);
              g_wrap_object = 0;
              ctx.r3.u64 = 0;
              return;
            }
          }
        }
      }
    }
  }
  ctx.r3.u32 = screen;
  ctx.r4.u32 = input;
  ctx.r5.u64 = r5;
  __imp__sub_823CEA28(ctx, base);
}

REX_EXTERN(__imp__sub_823D1E90);
REX_HOOK_RAW(sub_823D1E90) {
  const uint32_t screen = ctx.r3.u32;
  {
    std::lock_guard lock(g_mutex);
    if (g_video_screens.count(screen)) {
      if (IsOptionsScreen(base, screen)) {
        const uint64_t r4 = ctx.r4.u64, r5 = ctx.r5.u64;
        LeaveVideo(ctx, base, screen, false);
        ctx.r3.u32 = screen;
        ctx.r4.u64 = r4;
        ctx.r5.u64 = r5;
      } else {
        g_video_screens.erase(screen);
      }
    }
    g_normal_lists.erase(screen);
    g_video_row_index.erase(screen);
  }
  __imp__sub_823D1E90(ctx, base);
}

REX_EXTERN(__imp__sub_823D1948);
REX_HOOK_RAW(sub_823D1948) {
  std::lock_guard lock(g_mutex);
  if (Setting* s = SettingFor(ctx.r3.u32)) {
    ctx.r3.u64 = s->options.size();
    return;
  }
  __imp__sub_823D1948(ctx, base);
}

REX_EXTERN(__imp__sub_823D1A50);
REX_HOOK_RAW(sub_823D1A50) {
  std::lock_guard lock(g_mutex);
  if (Setting* s = SettingFor(ctx.r3.u32)) {
    const uint32_t index = ctx.r4.u32;
    ctx.r3.u64 = index < s->options.size() ? s->options[index].guest_text : 0;
    return;
  }
  __imp__sub_823D1A50(ctx, base);
}

REX_EXTERN(__imp__sub_823D1A68);
REX_HOOK_RAW(sub_823D1A68) {
  std::lock_guard lock(g_mutex);
  if (Setting* s = SettingFor(ctx.r3.u32)) {
    const uint32_t index = ctx.r4.u32;
    if (index < s->options.size() && int(index) != s->selected) {
      s->selected = int(index);
      REXLOG_INFO("VIDEO: {} -> {}", s->label,
                  s->options[index].text.empty() ? (index ? "On" : "Off")
                                                 : s->options[index].text);
      s->apply(int(index));
    }
    return;
  }
  __imp__sub_823D1A68(ctx, base);
}

REX_EXTERN(__imp__sub_823D1A90);
REX_HOOK_RAW(sub_823D1A90) {
  std::lock_guard lock(g_mutex);
  if (Setting* s = SettingFor(ctx.r3.u32)) {
    if (g_wrap_object == ctx.r3.u32) {
      g_wrap_object = 0;
      ctx.r3.u64 = g_wrap_value;
      return;
    }
    ctx.r3.u64 = uint32_t(s->selected);
    return;
  }
  __imp__sub_823D1A90(ctx, base);
}
