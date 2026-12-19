# Plan próxima sesión (2026-12-20)

Origen: auditoría de Gemini 4 Carbon sobre `REVIEW_HANDOFF.md`, contrastada contra código y logs el 2026-12-19.
Método: **bloque a bloque**. Cada bloque: cambio → build → probar en el juego → el usuario confirma → commit → push a `fork`.

## Veredicto de la auditoría

| Afirmación de Gemini | Veredicto | Evidencia |
|---|---|---|
| Build Release -O3, alderlake, ThinLTO | ✅ Cierto | CMakeCache |
| 120 fps estables en 3D, 0 frames >50 ms | ✅ Cierto, pero incompleto: 1% low 87 fps y peor frame 37–43 ms (hay tirones por debajo del umbral de log) | `023.log:770-946` |
| Minimizado no llama a `ReleaseStaleResources()` | ✅ Cierto | `renderer.cpp:2285`; solo lo llama `SwapChainVkImpl.cpp:752` |
| `UpdateRenderScale` no libera RTs viejos | ⚠️ Medio: se recrean al tocarlos (`renderer.cpp:582`), los no tocados se quedan | |
| Tramos de 20,0 fps = timeout de 50 ms | ✅ Patrón cierto (frames de 50,0–51 ms alternos, menú de 66 draws). La causa (vblank perdido, foco o batería) **no está probada** | `025.log:746-781`, patch SDK `:1486` |
| Vblank worker con `Sleep(1ms)` | ✅ Cierto | patch SDK `:2983` |
| `BufferCount=3` + FIFO; swapchain creado 2× al arrancar | ✅ Cierto (lo segundo es inocuo: 150 ms una vez) | `vulkan_device.cpp:223`, `029.log:158/175` |
| GPU soporta `VK_NV_low_latency2` y `fifo_latest_ready` | ✅ Cierto (Diligent no los expone: trabajo grande) | `029.log:77,119,144` |
| `UiStream::Due()` puede correr 2 frames seguidos a 120 fps | ✅ Mecanismo cierto; impacto visual probablemente mínimo | `frame_rate_hooks.cpp:78` |
| Precompilado con 19 hilos HIGH | ✅ Cierto pero **irrelevante**: tarda 0,14 s | `029.log:181` |
| Afinidad por hilo en C++ | ❌ Descartar: Win11 Thread Director ya reparte; riesgo alto y ganancia dudosa | |
| **Fórmula de sombras `max(factor, escala)`** | ❌ **Falso.** Es `max(sx,sy) * factor` con tope 16384 (`renderer.cpp:397,579`). 1x/2x/4x sí se distinguen | |
| Shadow map 8533² | ✅ Cierto pero es lo esperado: 960 × 2,222 × 4. Problema real: el factor se **multiplica** por la escala interna → a 190 % y 4x ≈ 16213² (~1 GB VRAM) | |
| Primer clear crea el shadow map rectangular | ✅ Probable, inocuo (se recrea una vez) | `renderer.cpp:1075` |
| `dante_fsr`/`dante_present_fifo` nacen en `false`; "Recomendado" pone aniso -1 | ✅ Cierto | `renderer.cpp:105-113`, `MainWindow.xaml.cs:1507` |
| 1 frame aplastado al cambiar aspecto | ✅ Cierto | `029.log:976-978` (frame 4864×3040 presentado en 2560×1440) |
| Downsample SSAA = 1 tap bilineal | ✅ Cierto; ganancia de un filtro multi-tap modesta (escala ≤ 200 %) | `vulkan_device.cpp:793` |
| Carrera en `SettledApply` (worker aplica valor viejo tras `Flush`) | ✅ Cierto, ventana de ms | `video_menu.cpp:189-196` |
| Refrescar `g_normal_lists` al entrar en Vídeo | ⚠️ Defensivo, no es bug observado | |
| Launcher: Alemán/Italiano sin traducir, FPS overlay sin localizador, `DisplayResolutionFor(..., null)`, bloque RX 6700 XT muerto | ✅ Cierto. Extra: el MessageBox "Recommended settings applied." está en inglés | `MainWindow.xaml.cs:363,438,1513`, `DisplayOptions.cs:393` |
| Capa `VK_LAYER_OBS_HOOK` cargada | ✅ Cierto (es del entorno, no del juego) | `029.log:33` |

## Bloques para mañana (en orden)

### Bloque 1 · Bugs pequeños y seguros
1. `SettledApply`: contador de generación; el worker descarta su valor si `Schedule`/`Flush` avanzó.
2. Mover `UpdateRenderScale` después de `PresentTexture` en `AfterSwap` (frame aplastado al cambiar aspecto).
3. Rama de minimizado: llamar `ReleaseStaleResources()` tras `FinishFrame()`.
4. Launcher: nombres ES de Alemán/Italiano, `FpsOverlayCheck` y MessageBox de "Recomendado" con `LauncherLocalizer`, validar `display_resolution` contra los modos en `BuildGameSettings`.
Prueba: cambiar aspecto ida/vuelta, minimizar 1 min, Launcher en ES.

### Bloque 2 · Medir antes de tocar latencia
1. Añadir al log `PERF` foco de ventana (`WM_ACTIVATEAPP`) y fuente de energía (AC/batería).
2. Sesión corta enchufado con `--dante_gpu_timing=true` a 100 / 150 / 200 %.
3. El usuario revisa en el Panel NVIDIA: "Velocidad máx. de fotogramas en segundo plano" y Battery Boost; y si no usa OBS, quitar su capa Vulkan.
Decide si los 20 fps vienen de foco/batería o del vblank.

### Bloque 3 · Latencia y pacing (solo con datos del bloque 2)
1. Vblank worker: waitable timer de alta resolución en vez de `Sleep(1ms)` (parche del SDK → regenerar patch).
2. Probar `BufferCount` 3 → 2 con FIFO; comparar judder a 120 fps/165 Hz.
3. `UiStream`: solo si se ve jitter en HUD.
Fuera: `VK_NV_low_latency2` (requiere tocar Diligent a fondo).

### Bloque 4 · Fidelidad
1. Sombras: decidir con el usuario un tope de tamaño (p. ej. 8192²) o que el factor sea relativo a 720p y no a la escala interna.
2. Defaults del fork: `dante_fsr=true` y aniso 16x en "Recomendado".
3. Opcional: downsample multi-tap antes de RCAS.

## Tres builds (foco actual: portátil; las tres solo Windows de momento)
1. **Portátil** (ahora): i7-12700H + RTX 3070 Laptop, `-march=alderlake`.
2. **Sobremesa** (después): i5-10600KF + RX 6700 XT + 16 GB, probablemente `-march=skylake` y FidelityFX ON.
3. **Universal** (después): `-march` portátil y ajustes elegidos al arrancar según la GPU, la VRAM y la pantalla.

Regla mientras se afina el portátil: lo que dependa de la máquina (tope de sombras, número de búferes, valores por defecto de FSR y anisotrópico) va en cvars o perfiles del Launcher, nunca fijo en el código. Así las builds 2 y 3 se reducen a un preset más un perfil.
Consecuencia para el bloque 1: el perfil «Ultimate · RX 6700 XT» **no se borra**; se reutilizará para la sobremesa.

## Recordatorios
- Build: `scratchpad\build.cmd` ya no existe tras reinicio → recrear (CRLF, vcvars64, sin `cmake .` por build). Ver memoria `build-and-deploy-pitfalls`.
- Push solo a `fork`. No tocar `B13EBABEBABEBABE`.
