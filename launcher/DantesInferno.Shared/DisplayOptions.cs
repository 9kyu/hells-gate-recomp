using System;
using System.Collections.Generic;
using System.Globalization;
using System.Runtime.InteropServices;

namespace DantesInferno
{
    public class DisplayAspect
    {
        public string Name { get; set; }
        public double Value { get; set; }
        public int DetectedWidth { get; set; }
        public int DetectedHeight { get; set; }
        public int RefreshRate { get; set; }
    }

    public class AspectOption
    {
        public string Label { get; set; }
        public string Key { get; set; }
        public double Value { get; set; }
    }

    public class FrameRateOption
    {
        public string Label { get; set; }
        public int Value { get; set; }
    }

    public static class DisplayOptions
    {
        public const string AspectAuto = "auto";
        public const int DefaultFrameRate = 120;
        public const int MinResolution = 320;
        public const int MaxResolution = 16384;

        // Multiples of 60: the game's UI updates at 60 Hz.
        public static readonly int[] FrameRates = { 60, 120, 180, 240 };

        public static readonly List<AspectOption> AspectOptions = new List<AspectOption>
        {
            new AspectOption { Label = "Auto (monitor)", Key = AspectAuto, Value = 0 },
            new AspectOption { Label = "Original (16:9)", Key = "16:9", Value = 16.0 / 9.0 },
        };

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        private struct DEVMODE
        {
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmDeviceName;
            public short dmSpecVersion;
            public short dmDriverVersion;
            public short dmSize;
            public short dmDriverExtra;
            public int dmFields;
            public int dmPositionX;
            public int dmPositionY;
            public int dmDisplayOrientation;
            public int dmDisplayFixedOutput;
            public short dmColor;
            public short dmDuplex;
            public short dmYResolution;
            public short dmTTOption;
            public short dmCollate;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmFormName;
            public short dmLogPixels;
            public int dmBitsPerPel;
            public int dmPelsWidth;
            public int dmPelsHeight;
            public int dmDisplayFlags;
            public int dmDisplayFrequency;
            public int dmICMMethod;
            public int dmICMIntent;
            public int dmMediaType;
            public int dmDitherType;
            public int dmReserved1;
            public int dmReserved2;
            public int dmPanningWidth;
            public int dmPanningHeight;
        }

        private const int ENUM_CURRENT_SETTINGS = -1;

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern bool EnumDisplaySettings(string deviceName, int modeNum, ref DEVMODE devMode);

        [DllImport("user32.dll")]
        private static extern int GetSystemMetrics(int nIndex);

        // Primary display mode in physical pixels, and its refresh rate.
        public static DisplayAspect DetectPrimaryAspect()
        {
            int width = 0;
            int height = 0;
            int refresh = 0;
            try
            {
                var mode = new DEVMODE();
                mode.dmSize = (short)Marshal.SizeOf(typeof(DEVMODE));
                if (EnumDisplaySettings(null, ENUM_CURRENT_SETTINGS, ref mode))
                {
                    width = mode.dmPelsWidth;
                    height = mode.dmPelsHeight;
                    refresh = mode.dmDisplayFrequency;
                }
                if (width <= 0 || height <= 0)
                {
                    width = GetSystemMetrics(0);
                    height = GetSystemMetrics(1);
                }
            }
            catch
            {
                width = 0;
                height = 0;
            }

            if (width <= 0 || height <= 0)
            {
                width = 1920;
                height = 1080;
            }
            // 0 and 1 mean the hardware default.
            if (refresh <= 1)
                refresh = 60;

            return new DisplayAspect
            {
                Name = AspectName((double)width / height),
                Value = (double)width / height,
                DetectedWidth = width,
                DetectedHeight = height,
                RefreshRate = refresh,
            };
        }

        public static string AspectName(double aspect)
        {
            var named = new[]
            {
                new KeyValuePair<string, double>("5:4", 1.25),
                new KeyValuePair<string, double>("4:3", 4.0 / 3.0),
                new KeyValuePair<string, double>("16:10", 1.6),
                new KeyValuePair<string, double>("16:9", 16.0 / 9.0),
                new KeyValuePair<string, double>("21:9", 2.3889),
                new KeyValuePair<string, double>("32:9", 32.0 / 9.0),
            };
            foreach (var n in named)
            {
                if (Math.Abs(aspect - n.Value) <= 0.03)
                    return n.Key;
            }
            return aspect.ToString("0.##", CultureInfo.InvariantCulture) + ":1";
        }

        public static string FormatResolution(int width, int height)
        {
            return string.Format(CultureInfo.InvariantCulture, "{0}x{1}", width, height);
        }

        public static string NativeResolution(DisplayAspect display)
        {
            return FormatResolution(display.DetectedWidth, display.DetectedHeight);
        }

        // "WIDTHxHEIGHT" (x, X, * or ×; spaces allowed).
        public static bool TryParseResolution(string text, out int width, out int height)
        {
            width = 0;
            height = 0;
            if (string.IsNullOrWhiteSpace(text))
                return false;
            var parts = text.Replace(" ", "").Split('x', 'X', '*', '×');
            if (parts.Length != 2)
                return false;
            if (!int.TryParse(parts[0], NumberStyles.None, CultureInfo.InvariantCulture, out width) ||
                !int.TryParse(parts[1], NumberStyles.None, CultureInfo.InvariantCulture, out height))
                return false;
            return width >= MinResolution && height >= MinResolution &&
                   width <= MaxResolution && height <= MaxResolution;
        }

        // Real hardware modes matching the display's native aspect ratio, native first.
        public static List<string> BuildResolutionOptions(DisplayAspect display)
        {
            if (display == null)
                display = DetectPrimaryAspect();

            double nativeAspect = (double)display.DetectedWidth / display.DetectedHeight;
            var unique = new HashSet<KeyValuePair<int, int>>();
            unique.Add(new KeyValuePair<int, int>(display.DetectedWidth, display.DetectedHeight));

            try
            {
                var mode = new DEVMODE();
                mode.dmSize = (short)Marshal.SizeOf(typeof(DEVMODE));
                int index = 0;
                while (EnumDisplaySettings(null, index, ref mode))
                {
                    int w = mode.dmPelsWidth;
                    int h = mode.dmPelsHeight;
                    if (w >= 1280 && h >= 720 && Math.Abs((double)w / h - nativeAspect) < 0.025)
                        unique.Add(new KeyValuePair<int, int>(w, h));
                    index++;
                }
            }
            catch
            {
                // Fall back to the detected native resolution only.
            }

            var sorted = new List<KeyValuePair<int, int>>(unique);
            sorted.Sort((a, b) =>
            {
                long pa = (long)a.Key * a.Value;
                long pb = (long)b.Key * b.Value;
                int cmp = pb.CompareTo(pa);
                return cmp != 0 ? cmp : b.Key.CompareTo(a.Key);
            });

            var options = new List<string> { NativeResolution(display) };
            foreach (var size in sorted)
            {
                string r = FormatResolution(size.Key, size.Value);
                if (!options.Contains(r))
                    options.Add(r);
            }
            return options;
        }

        // Display resolution: the monitor mode the game runs in. Empty, invalid or a
        // mode the monitor lacks means its own (borderless fullscreen).
        public static string DisplayResolutionFor(GameConfig config, DisplayAspect display, List<string> modes)
        {
            int width, height;
            if (TryParseResolution(config.DisplayResolution, out width, out height))
            {
                string mode = FormatResolution(width, height);
                if (modes == null || modes.Contains(mode))
                    return mode;
            }
            return NativeResolution(display);
        }

        // Internal resolution as a percentage of the display resolution. The
        // game's Options > Video slider uses the same steps and rounding
        // (src/video_menu.cpp), so both show the same value.
        public const int ScaleStep = 5;
        public const int ScaleMax = 200;
        // The renderer never draws the game below its own 720 lines.
        private const int MinRenderHeight = 720;

        public static int MinScale(int displayHeight)
        {
            int pct = (MinRenderHeight * 100 + displayHeight - 1) / displayHeight;
            pct = (pct + ScaleStep - 1) / ScaleStep * ScaleStep;
            return Math.Max(ScaleStep, Math.Min(100, pct));
        }

        // Even sizes, rounded half up (integer maths, identical to the game's).
        public static int ScaleSide(int side, int pct)
        {
            return pct == 100 ? side : (side * pct + 100) / 200 * 2;
        }

        public static string ScaledResolution(int displayWidth, int displayHeight, int pct)
        {
            return FormatResolution(ScaleSide(displayWidth, pct), ScaleSide(displayHeight, pct));
        }

        // The slider step whose height is nearest the internal resolution's;
        // 100 when it is not set.
        public static int ScaleFor(string internalResolution, int displayWidth, int displayHeight)
        {
            int width, height;
            int min = MinScale(displayHeight);
            if (!TryParseResolution(internalResolution, out width, out height))
                return 100;
            int best = min;
            for (int pct = min; pct <= ScaleMax; pct += ScaleStep)
            {
                if (Math.Abs(ScaleSide(displayHeight, pct) - height) < Math.Abs(ScaleSide(displayHeight, best) - height))
                    best = pct;
            }
            return best;
        }

        // Highest frame rate the display shows: above its refresh rate the
        // driver can hold presents to the refresh and slow the game down.
        // 59.94 Hz modes report 59.
        public static int MaxFrameRate(DisplayAspect display)
        {
            int refresh = display != null ? display.RefreshRate : 60;
            int max = FrameRates[0];
            foreach (int r in FrameRates)
            {
                if (r <= refresh + 1)
                    max = r;
            }
            return max;
        }

        // Above 60 the game logic runs faster than on the console; some
        // encounters may misbehave, so those rates carry `experimental`.
        public static List<FrameRateOption> BuildFrameRateOptions(DisplayAspect display, string experimental)
        {
            int max = MaxFrameRate(display);
            var options = new List<FrameRateOption>();
            foreach (int rate in FrameRates)
            {
                if (rate <= max)
                {
                    string label = rate + " FPS";
                    if (rate > 60 && !string.IsNullOrEmpty(experimental))
                        label += " " + experimental;
                    options.Add(new FrameRateOption { Label = label, Value = rate });
                }
            }
            return options;
        }

        // The nearest supported frame rate.
        public static int NormalizeFrameRate(int rate)
        {
            int best = DefaultFrameRate;
            int bestDistance = int.MaxValue;
            foreach (int r in FrameRates)
            {
                int distance = Math.Abs(r - rate);
                if (distance < bestDistance)
                {
                    best = r;
                    bestDistance = distance;
                }
            }
            return best;
        }

        // The configured frame rate, limited to what the display shows.
        public static int FrameRateFor(GameConfig config, DisplayAspect display)
        {
            return Math.Min(NormalizeFrameRate(config.FrameRate), MaxFrameRate(display));
        }

        public static string NormalizeAspect(string key)
        {
            foreach (var option in AspectOptions)
            {
                if (option.Key.Equals(key ?? "", StringComparison.OrdinalIgnoreCase))
                    return option.Key;
            }
            return AspectAuto;
        }

        public const int DefaultShadowScale = 2;

        public static int NormalizeShadowScale(int scale)
        {
            if (scale >= 4) return 4;
            if (scale >= 2) return 2;
            return 1;
        }

        public static bool IsRendererFallback(GameConfig config)
        {
            return config.RendererOverride.Equals("xenos", StringComparison.OrdinalIgnoreCase);
        }

        public static List<KeyValuePair<string, string>> BuildGameSettings(GameConfig config, string gameDataRoot, DisplayAspect display)
        {
            if (config == null)
                throw new ArgumentNullException("config");
            if (display == null)
                display = DetectPrimaryAspect();

            var settings = new List<KeyValuePair<string, string>>();
            Action<string, string> add = (key, value) => settings.Add(new KeyValuePair<string, string>(key, value));

            add("game_data_root", gameDataRoot);

            if (IsRendererFallback(config))
            {
                add("renderer", "xenos");
                add("render_target_path_d3d12", "rov");
                add("native_render_scale", "auto");
                add("fullscreen_exclusive", null);
            }
            else
            {
                add("renderer", "dante");
                add("render_target_path_d3d12", null);
                add("native_render_scale", null);
                int width, height;
                // Only a mode this monitor has: a config written on another
                // machine falls back to the native mode.
                string displayMode = DisplayResolutionFor(config, display, BuildResolutionOptions(display));
                string resolution = TryParseResolution(config.RenderResolution, out width, out height)
                    ? FormatResolution(width, height)
                    : displayMode;
                // renderer=dante renders offscreen at dante_resolution (the internal
                // resolution) and scales it into the swapchain.
                add("dante_resolution", resolution);
                // The display resolution: the monitor's own stays borderless (desktop
                // refresh rate & VRR); any other switches the monitor to that mode.
                add("fullscreen_exclusive", displayMode == NativeResolution(display) ? null : displayMode);
                add("dante_smaa", config.Smaa ? "true" : "false");
                add("dante_shadow_scale", NormalizeShadowScale(config.ShadowScale).ToString(CultureInfo.InvariantCulture));
            }

            string aspect = NormalizeAspect(config.Aspect);
            string target = "0";
            foreach (var option in AspectOptions)
            {
                if (option.Key == aspect && option.Value > 0)
                    target = option.Value.ToString("0.####", CultureInfo.InvariantCulture);
            }
            add("ultrawide_target_aspect", target);

            // The game paces to its vblank, which follows the video mode's
            // refresh rate; vsync keeps that vblank running at that rate.
            add("video_mode_refresh_rate", FrameRateFor(config, display).ToString(CultureInfo.InvariantCulture));
            add("vsync", "true");
            add("show_fps_overlay", config.ShowFpsOverlay ? "true" : "false");
            add("anisotropic_override", config.AnisotropicOverride >= 0
                ? config.AnisotropicOverride.ToString(CultureInfo.InvariantCulture)
                : null);
            add("fullscreen", config.Fullscreen ? "true" : "false");
            add("input_backend", config.InputBackend);

            // Logs are always written, flushed every 2 s so a freeze or a
            // killed process still leaves them complete.
            add("log_level", config.DetailedLogging ? "debug" : "info");
            add("log_flush_interval", "2");

            add("glyph_family", config.GlyphFamily);
            add("user_language", config.UserLanguage.ToString(CultureInfo.InvariantCulture));

            var keybinds = new Dictionary<string, string>
            {
                { "keybind_a", config.KeybindA },
                { "keybind_b", config.KeybindB },
                { "keybind_x", config.KeybindX },
                { "keybind_y", config.KeybindY },
                { "keybind_left_shoulder", config.KeybindLeftShoulder },
                { "keybind_right_shoulder", config.KeybindRightShoulder },
                { "keybind_left_trigger", config.KeybindLeftTrigger },
                { "keybind_right_trigger", config.KeybindRightTrigger },
                { "keybind_lstick_up", config.KeybindLStickUp },
                { "keybind_lstick_down", config.KeybindLStickDown },
                { "keybind_lstick_left", config.KeybindLStickLeft },
                { "keybind_lstick_right", config.KeybindLStickRight },
                { "keybind_lstick_press", config.KeybindLStickPress },
                { "keybind_rstick_up", config.KeybindRStickUp },
                { "keybind_rstick_down", config.KeybindRStickDown },
                { "keybind_rstick_left", config.KeybindRStickLeft },
                { "keybind_rstick_right", config.KeybindRStickRight },
                { "keybind_rstick_press", config.KeybindRStickPress },
                { "keybind_dpad_up", config.KeybindDpadUp },
                { "keybind_dpad_down", config.KeybindDpadDown },
                { "keybind_dpad_left", config.KeybindDpadLeft },
                { "keybind_dpad_right", config.KeybindDpadRight },
                { "keybind_back", config.KeybindBack },
                { "keybind_start", config.KeybindStart },
            };
            foreach (var kv in keybinds)
            {
                if (!string.IsNullOrEmpty(kv.Value))
                    add(kv.Key, kv.Value);
            }

            return settings;
        }

        public static string BuildLaunchArguments(GameConfig config, string gameDataRoot, DisplayAspect display)
        {
            var args = new List<string>();
            foreach (var kv in BuildGameSettings(config, gameDataRoot, display))
            {
                if (kv.Value == null)
                    continue;
                args.Add(kv.Value.IndexOf(' ') >= 0 || kv.Key == "game_data_root"
                    ? string.Format("--{0}=\"{1}\"", kv.Key, kv.Value)
                    : string.Format("--{0}={1}", kv.Key, kv.Value));
            }
            return string.Join(" ", args);
        }
    }
}
