# Handoff de revisión: sesión del 18–19 dic 2026 (Claude, Opus 5.5)

Para un agente LLM que vaya a **auditar** este trabajo. El objetivo es buscar fallos,
bugs, vulnerabilidades, efectos secundarios y mejoras. No hay que reescribir nada que
funcione. Lee antes `docs/FORK_CHANGES.md`, que resume qué añade el fork sobre
upstream.

## Alcance y objetivo de esta ronda

- **Alcance: solo Windows y solo este equipo.** Linux, Android, macOS, ARM y el
  launcher Qt quedan fuera; no se revisan ni se proponen cambios para ellos.
- **Equipo:**
  - Portátil Lenovo Legion: i7-12700H (6P + 8E, 20 hilos), RTX 3070 Laptop GPU,
    32 GB de RAM, Windows 11 build 26300.
  - Panel de 2560x1600 a 165 Hz (16:10).
  - Vulkan 1.4 con el driver de NVIDIA.
  - Se arranca con `Jugar_P-Cores.bat` (afinidad `FFF`, solo P-cores, y prioridad
    alta).
  - Puede ir con batería: medir siempre enchufado, en modo Rendimiento.
- **Objetivo:**
  - **La máxima fidelidad gráfica** que aguante el equipo.
  - **La mínima latencia entrada→imagen.**
  - **Un frame pacing perfectamente estable:** que el juego responda al instante y
    sin tirones.
  - Sin romper el aspecto ni el comportamiento del juego original.
- **Configuración actual** (`dantes_inferno.toml` + argumentos del Launcher):

  | Ajuste | Valor |
  |---|---|
  | `renderer` | `dante` (Vulkan nativo) |
  | `dante_resolution` | `2560x1600` (100 %) |
  | `video_mode_refresh_rate` | `120` |
  | `vsync` | `true` |
  | `dante_present_fifo` | `true` |
  | `dante_fsr` | `true` (nitidez 0.25) |
  | `dante_smaa` | `true` |
  | `dante_shadow_scale` | `4` |
  | `anisotropic_override` | `5` (16x) |
  | Modo de pantalla | sin bordes a resolución nativa, sin `fullscreen_exclusive` |

- **Datos de rendimiento** (`logs/dantes_inferno_029.log`):
  - Media de 102–105 fps con objetivo 120.
  - 1 % low de unos 10 fps y peor frame de 134–586 ms.
  - Entre 24 y 43 frames de más de 50 ms cada 30 s.
  - **Ojo:** esa ventana incluye pruebas de cambio de resolución interna, que
    recrean los render targets. Hace falta una medición limpia antes de concluir
    nada.
- **Hecho clave sin verificar:** 120 fps en un panel de 165 Hz solo va fluido con
  VRR (G-SYNC) activo. Con FIFO y sin VRR hay judder, porque 165/120 no es
  entero. El juego ritma su lógica a múltiplos de 60 (ver `docs/frame_rate.md`).

## Contexto y reglas del usuario

- **Repositorio:** `C:\dev\hells-gate-recomp`, rama `local/alderlake-laptop`. Remoto
  `fork` = `9kyu/hells-gate-recomp`. Nunca se hace push a `origin`, que es
  `florinp93`, upstream.
- **Instalación:** `C:\Games\DantesInferno`, portable. El Launcher y el juego
  comparten `dantes_inferno.toml`. Partida guardada: `B13EBABEBABEBABE`; no tocarla.
- **Regla de diseño, innegociable:** todo lo añadido debe parecer de serie en el juego
  de 2010. Minimalista, sin overlays ni ImGui, y con los textos del juego localizados
  en en/fr/es/de/it (`src/game_language.h`).
- **Equipo de pruebas:** portátil Alder Lake con panel de 2560x1600 a 165 Hz (16:10) y
  GPU NVIDIA.

## Qué se cambió en esta sesión y por qué

1. **Vídeo no se volvía a abrir** tras salir y entrar en Opciones.
   - *Causa:* el hook de cierre `sub_823D1E90` borraba la lista normal guardada, y
     el juego reutiliza la misma instancia de pantalla sin volver a llamar al init.
   - *Arreglo:* ya no se borra. Además, `EnterVideo` reconstruye la lista desde la
     que hay en pantalla si no tiene una guardada.
2. **Solo aparecía 60 FPS y la lista de resoluciones salía mal.**
   - *Causa:* el exe enlaza su propio SDL estático, que nunca inicializa vídeo, así
     que `SDL_GetDisplay*` devolvía vacío y se usaban los valores por defecto,
     1080p a 60 Hz.
   - *Arreglo:* `src/display_modes.{h,cpp}` consulta Win32. Usa `EnumWindows` sobre
     la ventana más grande del proceso y luego `MonitorFromWindow` y
     `EnumDisplaySettingsW`. Toma `ENUM_REGISTRY_SETTINGS` como modo nativo, porque
     no cambia con la pantalla completa exclusiva.
3. **Resolución de pantalla separada de la resolución interna**, a petición del
   usuario.
   - *Launcher:* dos sliders.
     - Pantalla: modos reales del monitor, guardados en `display_resolution` y
       enviados como `--fullscreen_exclusive`. A tamaño nativo no se envía nada y
       queda sin bordes.
     - Interna: % de la pantalla en pasos de 5, de 720 líneas al 200 %. Se guarda
       en `render_resolution` y se envía como `--dante_resolution`.
   - *Juego:* solo la resolución interna, en Opciones > Vídeo. Se aplica al
     momento: `UpdateRenderScale` lee `dante_resolution` en cada frame.
   - *Sincronización:* misma fórmula entera en C# y C++. Es
     `ScaleSide = pct==100 ? side : (side*pct+100)/200*2` y está duplicada en
     `DisplayOptions.cs` y `video_menu.cpp`. El % no se guarda: se deriva del WxH
     comparando alturas.
   - *Se eliminó* el cambio de modo de monitor desde el juego, `SetDisplayMode` con
     un puntero a miembro de `ApplyNewFullscreen`, que es `protected`. Era el punto
     de mayor riesgo y el usuario lo quería solo en el Launcher.
4. **Build:**
   - Se volvió a `FIDELITYFX=OFF` + `REXGLUE_ENABLE_FIDELITYFX=OFF`, como el build
     original. Con ON, `rexruntime.dll` importa `amd_fidelityfx_dx12.dll` y
     `rexglue codegen` muere con 0xC0000135.
   - Se regeneró la caché de CMake. Una reconfiguración fallida había dejado
     **vacíos todos los `CMAKE_CXX_FLAGS_*`**, así que se compilaba a -O0: el
     `.text` pasaba de 53 a 97 MB. Ahora es -O3 y vuelve a medir 60 MB.

## Pasada de optimización (medida antes de tocar)

| Punto | Medida | Decisión |
|---|---|---|
| El build compilaba a `-O0` (caché de CMake corrupta) | `.text` 97 MB frente a 53 MB | **Arreglado**; es la mejora de rendimiento real de la sesión. |
| Enumerar los modos del monitor al arrancar | 343 modos, unos 20 ms en el hilo de arranque | **Diferido**: `video_menu::Configure` recibe una función que se llama al construir el menú de Opciones por primera vez. Además arregla el riesgo de leer el monitor equivocado si la ventana aún no existía. |
| `rex_app.cpp` se recompilaba en cada build | Ninja: el `cmake .` previo regeneraba una cabecera | **Arreglado** en el script de build (+1 min por iteración). |
| `UpdateRenderScale`, cada frame | Una consulta de cvar por nombre y dos copias de string, menos de 1 µs | **No se toca**: es código de upstream y cambiarlo solo añade conflictos de merge. |
| Detección de quads a pantalla completa en `draw_renderer.cpp`, en cada draw | Antes pasa filtros baratos; solo lee ≤ 24 vértices de unos pocos draws de UI | **No se toca.** |
| `current()` del slider interno | Llamaba a `DisplaySize()` (consulta de cvar + parseo) dentro del bucle | **Simplificado**: altura capturada, sin cvar. |
| Log de tipos de fila de Opciones | Diagnóstico usado para descartar el tipo 2 | **Bajado a DEBUG.** |

## Dónde mirar con lupa (riesgos conocidos)

- **`src/video_menu.cpp`**
  - **Fila «stepper» de la resolución interna.** Es tipo 1 (lista) con
    `Setting::stepper = true`:
    - El hook de count devuelve 1 y el de label devuelve el texto del paso actual,
      así que se ve un solo valor con la fuente y el color de las demás filas.
    - ←/→/A se interceptan en `sub_823CEA28`. Cambian el paso con clamp, aplican,
      suenan con los sonidos de paso del juego (`0x82CA6BEC` derecha, `0x82CA6910`
      izquierda, sacados de `sub_823CEF10`) y redibujan con `Redraw`
      (`sub_823CED48` + `sub_823D8BF8`) sin reconstruir la lista.
    - Se descartó el tipo 2 (el slider genérico del widget): funcionaba, pero el
      usuario lo vio feo y no mostraba el valor. Ninguna fila original de Opciones
      usa tipo 2 (tipo 1: dificultad, vibración, subtítulos, tutoriales, música;
      tipo 0: calibración y mapa de mando).
    - **Revisar:** que `Redraw` no reinicie animaciones ni el foco, y que no haya
      entrada con ratón que se salte el hook.
  - **Cuelgue con cambios rápidos.**
    - *Síntoma:* tras 4 cambios de resolución interna en menos de 0,7 s, la imagen
      se congela mientras el audio y la lógica siguen. Pasó con
      `logs/dantes_inferno_028.log`.
    - *Lo que muestra el log:*
      - Cada cambio recrea todos los render targets, resolves y FSR. La VRAM
        sube a unos 960 MB porque los viejos se liberan en diferido.
      - Después, Diligent crea **una página host-visible de 16 MB por frame**
        que no libera ("created new host-visible page", tipo 3), hasta "Space
        in dynamic heap is almost exhausted. Allocation forced idling the GPU".
        Los frames suben a 50 ms.
    - **La causa raíz, dentro del renderer nativo (staging/readback o upload por
      frame tras un cambio de escala), NO está arreglada.**
    - *Mitigación:* `SettledApply` en `video_menu.cpp` aplica el último valor
      cuando lleva 350 ms sin cambios, o al salir del menú. Una ráfaga de
      pulsaciones cuesta una sola reconstrucción. Es un hilo con
      `condition_variable`; el objeto se crea con `new` y nunca se destruye, para
      evitar `std::terminate` si el proceso hace hard-exit.
    - *Revisar:*
      - El orden de locks: siempre `g_mutex` → `mutex_`, y el worker suelta
        `mutex_` antes de tomar `g_mutex`.
      - `Stop()` dentro de `Configure`: tiene que llamarse sin `g_mutex`.
      - Si conviene arreglar la fuga en `renderer.cpp` / `vulkan_device.cpp`.
  - **El tipo 1 dibuja todas las opciones en fila.** Con 32 etiquetas se solapaban
    (hay captura del usuario). Cualquier lista nueva tiene que tener pocas
    opciones y cortas.
  - **Estado por dirección de pantalla.** `g_normal_lists` y `g_video_row_index` se
    guardan por dirección y ya no se borran al cerrar. Revisar qué pasa si el juego
    libera la pantalla y reutiliza la dirección para otra pantalla de Opciones sin
    pasar por `sub_823D1ED0`. `IsOptionsScreen` solo comprueba la vtable.
  - **Ajustes construidos una sola vez.** `BuildSettings` corre una vez por sesión,
    en `EnsureSetup`. Si `fullscreen_exclusive` cambiara en mitad de la partida,
    los tamaños del slider quedarían desfasados. Hoy solo lo cambia el Launcher
    antes de arrancar.
  - **Threads.** `Save()` escribe el TOML desde el hilo del juego mientras el
    Launcher puede estar abierto. El Launcher recarga la config al salir el juego
    y no antes. Buscar condiciones de carrera.
  - **Etiquetas con `%`.** Comprobar que la fuente y el texto del juego no lo
    interpretan como formato.
- **`launcher/DantesInfernoLauncher/MainWindow.xaml.cs`**
  - **Sincronía de los sliders.** El *snap* a pasos de 5 se fuerza en código,
    porque `IsSnapToTickEnabled` solo actúa al arrastrar.
  - **Guarda contra eventos tempranos.** `ValueChanged` salta durante
    `InitializeComponent`, y `_displayModes == null` lo evita. Revisar la
    reentrada al asignar `Value` dentro de `ValueChanged`.
  - **Modo de pantalla guardado que ya no existe.** Si `display_resolution` contiene
    un modo que el monitor actual no tiene, por ejemplo con otro monitor,
    `DisplayResolutionFor(…, modes)` vuelve al nativo en la UI. En cambio
    `BuildGameSettings` lo pasa tal cual, con `modes == null`, y el SDK elige el
    modo más cercano. Decidir si debe validarse también ahí.
  - **Strings muertos.** `LauncherLocalizer` aún tiene `LabelResolution` y
    `ResolutionTooltip`, que ya no se usan.
- **`src/display_modes.cpp`**
  - **Consulta del monitor.** El menú ya consulta el monitor tarde, cuando la ventana
    existe. `QueryMonitorAspect` del renderer se llama al crear el dispositivo y al
    cambiar el tamaño o los DPI. Revisar varios monitores igualmente.
- **Fuera de alcance:** los launchers de Linux (Qt) y Android y la rama no-Win32 de
  `display_modes.cpp` no se han tocado ni compilado.

## Cómo verificar

- **Build:** ver la nota de memoria del agente o `docs/FORK_CHANGES.md`. Usar un
  `.cmd` con CRLF que llame a `vcvars64` y añada al PATH LLVM, CMake y Ninja de VS.
  Comprobar el resultado:
  - `CMAKE_CXX_FLAGS_RELEASE=-O3 -DNDEBUG` en la caché.
  - Un `.text` de unos 53 MB en `dantes_inferno.exe`.
  - Ningún `amd_fidelityfx` en `llvm-objdump -p rexruntime.dll`.
- **Log de arranque**, en `logs/dantes_inferno_NNN.log`:
  - `VIDEO: monitor 2560x1600 @ 165 Hz`: aparece al construir el menú de Opciones
    por primera vez, no al arrancar.
  - `VIDEO: options menu … has a Video entry`
  - `DanteDevice: resolution scale …` cada vez que se mueve el slider
- **En el juego:** Opciones > Vídeo.
  - Resolución interna: se mueve paso a paso, para en los extremos y la imagen
    cambia al momento.
  - FPS ofrece 60 y 120.
  - Salir y entrar en Vídeo tres veces funciona siempre.
- **Launcher:** UI Automation de solo lectura (`RangeValuePattern`) sobre
  `DisplayResolutionSlider` e `InternalResolutionSlider`. A 2560x1600 y 75 % debe
  mostrar `1920 × 1200 · 75%`. Con una pantalla de 1280x800, el mínimo sube a 90 %.
