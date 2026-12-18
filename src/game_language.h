#pragma once

// Text for entries the port adds to the game's own menus, in the language the
// game itself runs in. The game picks its language from user_language (XDK
// language id, set by the launcher from the languages on the disc), so these
// strings follow that cvar only, never the launcher's own UI language.
// UTF-8, like the game's string tables.

#include <rex/cvar.h>

#include <cstdint>

namespace game_language {

enum class Language { kEnglish, kFrench, kSpanish, kGerman, kItalian };

inline Language Current() {
  switch (rex::cvar::Query<int32_t>("user_language")) {
    case 3: return Language::kGerman;
    case 4: return Language::kFrench;
    case 5: return Language::kSpanish;
    case 6: return Language::kItalian;
    default: return Language::kEnglish;
  }
}

struct Text {
  const char* en;
  const char* fr;
  const char* es;
  const char* de;
  const char* it;
};

inline const char* Tr(const Text& text) {
  switch (Current()) {
    case Language::kFrench: return text.fr;
    case Language::kSpanish: return text.es;
    case Language::kGerman: return text.de;
    case Language::kItalian: return text.it;
    default: return text.en;
  }
}

// Spelling follows the game's own strings ("Calibrage vid\xC3\xA9o",
// "Dise\xC3\xB1" "adores de v\xC3\xAD" "deo").
inline constexpr Text kVideo = {"Video", "Vid\xC3\xA9o", "V\xC3\xAD" "deo", "Video", "Video"};
inline constexpr Text kInternalResolution = {"Internal Resolution", "R\xC3\xA9solution interne",
                                             "Resoluci\xC3\xB3n interna", "Interne Aufl\xC3\xB6sung",
                                             "Risoluzione interna"};
inline constexpr Text kAspectRatio = {"Aspect Ratio", "Format d'image", "Relaci\xC3\xB3n de aspecto",
                                      "Seitenverh\xC3\xA4ltnis", "Proporzioni"};
inline constexpr Text kAspectAuto = {"Auto", "Auto", "Auto", "Auto", "Auto"};
inline constexpr Text kAspectOriginal = {"Original", "Original", "Original", "Original", "Originale"};
inline constexpr Text kFrameRate = {"Frame Rate", "Fr\xC3\xA9quence d'images", "L\xC3\xADmite de FPS",
                                    "Bildrate", "Frequenza fotogrammi"};
inline constexpr Text kShadowQuality = {"Shadow Quality", "Qualit\xC3\xA9 des ombres",
                                        "Calidad de sombras", "Schattenqualit\xC3\xA4t",
                                        "Qualit\xC3\xA0 ombre"};
inline constexpr Text kLow = {"Low", "Basse", "Baja", "Niedrig", "Bassa"};
inline constexpr Text kMedium = {"Medium", "Moyenne", "Media", "Mittel", "Media"};
inline constexpr Text kHigh = {"High", "Haute", "Alta", "Hoch", "Alta"};
inline constexpr Text kFullscreen = {"Fullscreen", "Plein \xC3\xA9" "cran", "Pantalla completa",
                                     "Vollbild", "Schermo intero"};
inline constexpr Text kFpsCounter = {"FPS Counter", "Compteur FPS", "Contador de FPS",
                                     "FPS-Anzeige", "Contatore FPS"};
inline constexpr Text kQuitToDesktop = {"Quit to Desktop", "Quitter vers le bureau",
                                        "Salir al escritorio", "Zum Desktop beenden",
                                        "Esci al desktop"};

}  // namespace game_language
