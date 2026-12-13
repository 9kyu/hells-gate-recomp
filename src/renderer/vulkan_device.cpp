#include "vulkan_device.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <SDL3/SDL.h>
#endif

#include "Graphics/GraphicsEngineVulkan/interface/EngineFactoryVk.h"
#include "Graphics/GraphicsEngine/interface/RenderDevice.h"
#include "Graphics/GraphicsEngine/interface/DeviceContext.h"
#include "Graphics/GraphicsEngine/interface/SwapChain.h"
#include "Graphics/GraphicsEngine/interface/PipelineState.h"
#include "Graphics/GraphicsEngine/interface/Shader.h"
#include "Graphics/GraphicsEngine/interface/ShaderResourceBinding.h"
#include "Graphics/GraphicsEngine/interface/ShaderResourceVariable.h"
#include "Graphics/GraphicsEngine/interface/Texture.h"
#include "Graphics/GraphicsEngine/interface/TextureView.h"
#include "Graphics/GraphicsEngine/interface/Sampler.h"
#include "Graphics/GraphicsEngine/interface/Buffer.h"
#include "Graphics/GraphicsAccessories/interface/GraphicsAccessories.hpp"
#include "Graphics/GraphicsTools/interface/MapHelper.hpp"
#include "Primitives/interface/DebugOutput.h"
#include "Common/interface/RefCntAutoPtr.hpp"

#include <rex/logging/macros.h>

#include <glslang/Public/ShaderLang.h>
#include <glslang/Include/ResourceLimits.h>
#include <SPIRV/GlslangToSpv.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

// DiligentCore is built without glslang (DILIGENT_NO_GLSLANG): its vendored
// glslang/SPIRV-Tools collide with the SDK's equivalents by target name.
// Shaders are compiled to SPIR-V here with the SDK's glslang instead.
// DefaultTBuiltInResource lives in StandAlone/ResourceLimits.cpp (compiled
// into this target); glslang's public headers only declare TBuiltInResource.
namespace glslang {
extern const TBuiltInResource DefaultTBuiltInResource;
}

namespace renderer {

struct VulkanDevice::Impl {
  Diligent::IEngineFactoryVk* factory = nullptr;
  Diligent::IRenderDevice* device = nullptr;
  Diligent::IDeviceContext* context = nullptr;
  Diligent::ISwapChain* swapchain = nullptr;
  bool initialized = false;

  Diligent::IPipelineState* blit_pipeline = nullptr;
  Diligent::ISampler* blit_sampler = nullptr;
  Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> blit_srb;

  std::function<void(Diligent::ITextureView*)> before_present;

  void* hwnd = nullptr;
  double display_aspect = 0.0;
  bool letterbox = true;
  uint32_t logged_width = 0;
  uint32_t logged_height = 0;
  double logged_aspect = -1.0;
  bool logged_letterbox = false;

  // FSR 1 upscaling / RCAS / SSAA in PresentTexture (SetFsr).
  bool fsr_enabled = false;
  float fsr_sharpness = 0.25f;
  bool fsr_failed = false;
  bool fsr_fp16 = false;
  uint32_t fsr_logged_in_w = 0, fsr_logged_in_h = 0;
  uint32_t fsr_logged_out_w = 0, fsr_logged_out_h = 0;
  Diligent::RefCntAutoPtr<Diligent::IPipelineState> fsr_easu, fsr_rcas;
  Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> fsr_easu_srb, fsr_rcas_srb;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> fsr_constants;
  Diligent::RefCntAutoPtr<Diligent::ITexture> fsr_intermediate;  // EASU / downsample output

  void Present(uint32_t sync_interval) {
    if (before_present) before_present(swapchain->GetCurrentBackBufferRTV());
    swapchain->Present(sync_interval);
  }

  // The picture's rectangle in the back buffer (letterboxed to display_aspect).
  void BlitRect(uint32_t& x, uint32_t& y, uint32_t& width, uint32_t& height) const {
    const auto& desc = swapchain->GetDesc();
    width = desc.Width;
    height = desc.Height;
    if (letterbox && std::isfinite(display_aspect) && display_aspect > 0.0) {
      if (display_aspect > double(width) / height) {
        height = uint32_t(std::clamp(std::round(width / display_aspect), 1.0, double(height)));
      } else {
        width = uint32_t(std::clamp(std::round(height * display_aspect), 1.0, double(width)));
      }
    }
    x = (desc.Width - width) / 2;
    y = (desc.Height - height) / 2;
  }

  void SetBlitViewport() {
    const auto& desc = swapchain->GetDesc();
    uint32_t x, y, width, height;
    BlitRect(x, y, width, height);
    Diligent::Viewport viewport;
    viewport.TopLeftX = float(x);
    viewport.TopLeftY = float(y);
    viewport.Width = float(width);
    viewport.Height = float(height);
    Diligent::Rect scissor{int32_t(x), int32_t(y), int32_t(x + width), int32_t(y + height)};
    context->SetViewports(1, &viewport, desc.Width, desc.Height);
    context->SetScissorRects(1, &scissor, desc.Width, desc.Height);
    if (logged_width != desc.Width || logged_height != desc.Height ||
        logged_aspect != display_aspect || logged_letterbox != letterbox) {
      REXLOG_INFO(
          "VulkanDevice: presentation window={}x{} target_aspect={:.6f} "
          "letterbox={} viewport=({},{}) {}x{}",
          desc.Width, desc.Height, display_aspect, letterbox, x, y, width, height);
      logged_width = desc.Width;
      logged_height = desc.Height;
      logged_aspect = display_aspect;
      logged_letterbox = letterbox;
    }
  }
};

VulkanDevice::VulkanDevice() : impl_(std::make_unique<Impl>()) {}

VulkanDevice::~VulkanDevice() { Shutdown(); }

bool VulkanDevice::Initialize(void* hwnd, uint32_t width, uint32_t height) {
  Shutdown();

  Diligent::SetDebugMessageCallback([](Diligent::DEBUG_MESSAGE_SEVERITY severity,
                                       const char* message, const char*, const char*, int) {
    if (severity >= Diligent::DEBUG_MESSAGE_SEVERITY_ERROR) {
      REXLOG_ERROR("Diligent: {}", message ? message : "");
    } else if (severity == Diligent::DEBUG_MESSAGE_SEVERITY_WARNING) {
      REXLOG_WARN("Diligent: {}", message ? message : "");
    } else {
      REXLOG_INFO("Diligent: {}", message ? message : "");
    }
  });

  impl_->factory = Diligent::GetEngineFactoryVk();
  if (!impl_->factory) {
    REXLOG_ERROR("VulkanDevice: Failed to get Vulkan engine factory");
    return false;
  }

  Diligent::EngineVkCreateInfo engine_ci;
  engine_ci.GraphicsAPIVersion = Diligent::Version{1, 3};
  // Per-draw constant uploads of a full frame (renderer=dante) exceed the 8 MB default.
  engine_ci.DynamicHeapSize = 256u << 20;
  // GPU pass timing (dante_gpu_timing); optional, unsupported devices skip it.
  engine_ci.Features.TimestampQueries = Diligent::DEVICE_FEATURE_STATE_OPTIONAL;
  // FP16/Int16 for FSR 1 (EASU/RCAS); optional, falls back to FP32 if absent.
  engine_ci.Features.ShaderFloat16 = Diligent::DEVICE_FEATURE_STATE_OPTIONAL;
  engine_ci.Features.ResourceBuffer16BitAccess = Diligent::DEVICE_FEATURE_STATE_OPTIONAL;
#ifdef NDEBUG
  engine_ci.EnableValidation = false;
#else
  engine_ci.EnableValidation = true;
#endif

  impl_->hwnd = hwnd;
#if defined(_WIN32)
  Diligent::NativeWindow native_window(hwnd);
  RECT client;
  if (GetClientRect(static_cast<HWND>(hwnd), &client) && client.right > 0 && client.bottom > 0) {
    width = uint32_t(client.right);
    height = uint32_t(client.bottom);
  }
  REXLOG_INFO("VulkanDevice: hwnd={} client={}x{} swapchain {}x{} visible={}", fmt::ptr(hwnd),
              client.right, client.bottom, width, height,
              hwnd ? IsWindowVisible(static_cast<HWND>(hwnd)) : false);
#else
  // Elsewhere hwnd is the SDL_Window*; the Vulkan surface comes from its
  // X11 or Wayland handles.
  auto* sdl_window = static_cast<SDL_Window*>(hwnd);
  SDL_PropertiesID props = SDL_GetWindowProperties(sdl_window);
  Diligent::NativeWindow native_window;
  if (void* wl_surface =
          SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr)) {
    native_window.pDisplay =
        SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
    native_window.pWaylandSurface = wl_surface;
  } else {
    native_window.pDisplay =
        SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
    native_window.WindowId =
        Diligent::Uint32(SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
  }
  if (!native_window.pWaylandSurface && native_window.WindowId == 0) {
    REXLOG_ERROR("VulkanDevice: SDL video driver '{}' has no Wayland or X11 window",
                 SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "none");
    return false;
  }
  int pixel_w = 0, pixel_h = 0;
  if (SDL_GetWindowSizeInPixels(sdl_window, &pixel_w, &pixel_h) && pixel_w > 0 && pixel_h > 0) {
    width = uint32_t(pixel_w);
    height = uint32_t(pixel_h);
  }
  REXLOG_INFO("VulkanDevice: {} window={} swapchain {}x{}",
              native_window.pWaylandSurface ? "wayland" : "x11", fmt::ptr(hwnd), width, height);
#endif

  impl_->factory->CreateDeviceAndContextsVk(engine_ci, &impl_->device, &impl_->context);
  if (!impl_->device || !impl_->context) {
    REXLOG_ERROR("VulkanDevice: Failed to create Vulkan device/context");
    Shutdown();
    return false;
  }

  Diligent::SwapChainDesc sc_desc;
  sc_desc.Width = width;
  sc_desc.Height = height;
  sc_desc.ColorBufferFormat = Diligent::TEX_FORMAT_RGBA8_UNORM;
  sc_desc.DepthBufferFormat = Diligent::TEX_FORMAT_D32_FLOAT;
  sc_desc.BufferCount = 3;
  sc_desc.DefaultDepthValue = 1.0f;
  sc_desc.IsPrimary = true;

  impl_->factory->CreateSwapChainVk(impl_->device, impl_->context, sc_desc, native_window,
                                    &impl_->swapchain);
  if (!impl_->swapchain) {
    REXLOG_ERROR("VulkanDevice: Failed to create Vulkan swapchain");
    Shutdown();
    return false;
  }

  if (!CreateBlitPipeline()) {
    Shutdown();
    return false;
  }

  impl_->initialized = true;
  REXLOG_INFO(
      "VulkanDevice: initialized, swap chain {}x{} {}", width, height,
      Diligent::GetTextureFormatAttribs(impl_->swapchain->GetDesc().ColorBufferFormat).Name);
  return true;
}

void VulkanDevice::BeginFrame() {
  if (!impl_->initialized) return;

  auto* rtv = impl_->swapchain->GetCurrentBackBufferRTV();
  auto* dsv = impl_->swapchain->GetDepthBufferDSV();
  impl_->context->SetRenderTargets(1, &rtv, dsv,
                                   Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
}

void VulkanDevice::Clear(float r, float g, float b, float a) {
  if (!impl_->initialized) return;

  const float clear_color[] = {r, g, b, a};
  auto* rtv = impl_->swapchain->GetCurrentBackBufferRTV();
  impl_->context->ClearRenderTarget(rtv, clear_color,
                                    Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);

  auto* dsv = impl_->swapchain->GetDepthBufferDSV();
  if (dsv) {
    impl_->context->ClearDepthStencil(dsv, Diligent::CLEAR_DEPTH_FLAG, 1.0f, 0,
                                      Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  }
}

void VulkanDevice::Present(uint32_t sync_interval) {
  if (!impl_->initialized) return;
  impl_->Present(sync_interval);
}

static const char* kBlitVS = R"(
#version 450
layout(location = 0) out vec2 out_uv;
void main() {
    uint vid = uint(gl_VertexIndex);
    gl_Position = vec4(vid == 1 ? 3.0 : -1.0,
                       vid == 2 ? 3.0 : -1.0, 0.0, 1.0);
    out_uv = vec2(vid == 1 ? 2.0 : 0.0,
                  vid == 2 ? 2.0 : 0.0);
}
)";

static const char* kBlitPS = R"(
#version 450
layout(binding = 0) uniform texture2D g_Texture;
layout(binding = 1) uniform sampler g_Sampler;
layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;
void main() {
    vec2 uv = vec2(in_uv.x, 1.0 - in_uv.y);
    // Opaque: with Vulkan layered on DXGI the compositor may honour alpha, and
    // front buffer areas the game leaves at alpha 0 (video letterbox) would show
    // the desktop through the window.
    out_color = vec4(texture(sampler2D(g_Texture, g_Sampler), uv).rgb, 1.0);
}
)";

// The FidelityFX headers embedded by CMakeLists.txt (generated_ffx/ffx_headers.cpp).
struct FfxHeaderFile {
  const char* name;
  const char* data;
  size_t size;
};
extern const FfxHeaderFile kFfxHeaderFiles[];
extern const size_t kFfxHeaderFileCount;

// Serves #include "ffx_*.h" from the embedded headers (by file name).
class FfxIncluder : public glslang::TShader::Includer {
 public:
  IncludeResult* includeLocal(const char* name, const char*, size_t) override {
    return Find(name);
  }
  IncludeResult* includeSystem(const char* name, const char*, size_t) override {
    return Find(name);
  }
  void releaseInclude(IncludeResult* result) override { delete result; }

 private:
  static IncludeResult* Find(const char* name) {
    std::string_view file(name);
    if (size_t slash = file.find_last_of("/\\"); slash != std::string_view::npos) {
      file = file.substr(slash + 1);
    }
    for (size_t i = 0; i < kFfxHeaderFileCount; ++i) {
      if (file == kFfxHeaderFiles[i].name) {
        return new IncludeResult(std::string(file), kFfxHeaderFiles[i].data,
                                 kFfxHeaderFiles[i].size, nullptr);
      }
    }
    return nullptr;
  }
};

static bool CompileGlslToSpirv(const char* source, EShLanguage stage,
                               std::vector<uint32_t>& out_spirv,
                               glslang::TShader::Includer* includer = nullptr) {
  static const bool glslang_ready = [] { return glslang::InitializeProcess(); }();
  if (!glslang_ready) {
    REXLOG_ERROR("VulkanDevice: glslang InitializeProcess failed");
    return false;
  }

  glslang::TShader shader(stage);
  const char* strings[] = {source};
  shader.setStrings(strings, 1);
  shader.setEntryPoint("main");
  shader.setSourceEntryPoint("main");
  shader.setEnvInput(glslang::EShSourceGlsl, stage, glslang::EShClientVulkan, 450);
  shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_0);
  shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);

  const auto messages = EShMessages(EShMsgSpvRules | EShMsgVulkanRules);
  const bool parsed =
      includer ? shader.parse(&glslang::DefaultTBuiltInResource, 450, false, messages, *includer)
               : shader.parse(&glslang::DefaultTBuiltInResource, 450, false, messages);
  if (!parsed) {
    REXLOG_ERROR("VulkanDevice: glslang parse failed: {}",
                 shader.getInfoLog() ? shader.getInfoLog() : "");
    return false;
  }
  glslang::TProgram program;
  program.addShader(&shader);
  if (!program.link(messages)) {
    REXLOG_ERROR("VulkanDevice: glslang link failed: {}",
                 program.getInfoLog() ? program.getInfoLog() : "");
    return false;
  }
  glslang::GlslangToSpv(*program.getIntermediate(stage), out_spirv);
  return !out_spirv.empty();
}

static Diligent::IShader* CreateShader(Diligent::IRenderDevice* device, const char* source,
                                       Diligent::SHADER_TYPE type, const char* name,
                                       glslang::TShader::Includer* includer = nullptr) {
  std::vector<uint32_t> spirv;
  if (!CompileGlslToSpirv(source,
                          type == Diligent::SHADER_TYPE_VERTEX ? EShLangVertex : EShLangFragment,
                          spirv, includer)) {
    return nullptr;
  }
  Diligent::ShaderCreateInfo ci;
  ci.ByteCode = spirv.data();
  ci.ByteCodeSize = spirv.size() * sizeof(uint32_t);
  ci.EntryPoint = "main";
  ci.Desc.ShaderType = type;
  ci.Desc.Name = name;
  Diligent::IShader* shader = nullptr;
  device->CreateShader(ci, &shader);
  return shader;
}

bool VulkanDevice::CreateBlitPipeline() {
  if (!impl_->blit_pipeline) {
    Diligent::IShader* vs =
        CreateShader(impl_->device, kBlitVS, Diligent::SHADER_TYPE_VERTEX, "BlitVS");
    if (!vs) {
      REXLOG_ERROR("VulkanDevice: Failed to compile blit VS");
      return false;
    }

    Diligent::IShader* ps =
        CreateShader(impl_->device, kBlitPS, Diligent::SHADER_TYPE_PIXEL, "BlitPS");
    if (!ps) {
      REXLOG_ERROR("VulkanDevice: Failed to compile blit PS");
      vs->Release();
      return false;
    }

    Diligent::SamplerDesc sdesc;
    sdesc.MinFilter = Diligent::FILTER_TYPE_LINEAR;
    sdesc.MagFilter = Diligent::FILTER_TYPE_LINEAR;
    sdesc.MipFilter = Diligent::FILTER_TYPE_LINEAR;
    sdesc.AddressU = Diligent::TEXTURE_ADDRESS_CLAMP;
    sdesc.AddressV = Diligent::TEXTURE_ADDRESS_CLAMP;
    sdesc.Name = "BlitSampler";
    impl_->device->CreateSampler(sdesc, &impl_->blit_sampler);

    const auto& sc_desc = impl_->swapchain->GetDesc();

    Diligent::GraphicsPipelineStateCreateInfo pso_ci;
    pso_ci.PSODesc.Name = "BlitPipeline";
    pso_ci.PSODesc.PipelineType = Diligent::PIPELINE_TYPE_GRAPHICS;
    pso_ci.pVS = vs;
    pso_ci.pPS = ps;
    pso_ci.GraphicsPipeline.NumRenderTargets = 1;
    pso_ci.GraphicsPipeline.RTVFormats[0] = sc_desc.ColorBufferFormat;
    pso_ci.GraphicsPipeline.PrimitiveTopology = Diligent::PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    pso_ci.GraphicsPipeline.InputLayout.NumElements = 0;
    pso_ci.GraphicsPipeline.RasterizerDesc.CullMode = Diligent::CULL_MODE_NONE;
    pso_ci.GraphicsPipeline.RasterizerDesc.ScissorEnable = Diligent::True;
    pso_ci.GraphicsPipeline.DepthStencilDesc.DepthEnable = Diligent::False;
    auto& rt0 = pso_ci.GraphicsPipeline.BlendDesc.RenderTargets[0];
    rt0.BlendEnable = Diligent::False;
    rt0.RenderTargetWriteMask = Diligent::COLOR_MASK_ALL;
    pso_ci.PSODesc.ResourceLayout.DefaultVariableType =
        Diligent::SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
    Diligent::ShaderResourceVariableDesc vars[] = {
        {Diligent::SHADER_TYPE_PIXEL, "g_Texture", Diligent::SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
    };
    pso_ci.PSODesc.ResourceLayout.NumVariables = 1;
    pso_ci.PSODesc.ResourceLayout.Variables = vars;

    impl_->device->CreateGraphicsPipelineState(pso_ci, &impl_->blit_pipeline);
    vs->Release();
    ps->Release();

    if (!impl_->blit_pipeline) {
      REXLOG_ERROR("VulkanDevice: Failed to create blit pipeline");
      return false;
    }

    auto* samp_var =
        impl_->blit_pipeline->GetStaticVariableByName(Diligent::SHADER_TYPE_PIXEL, "g_Sampler");
    if (samp_var && impl_->blit_sampler)
      samp_var->Set(impl_->blit_sampler);
    else {
      REXLOG_ERROR("VulkanDevice: blit sampler static var not found or null sampler");
      return false;
    }

    impl_->blit_pipeline->CreateShaderResourceBinding(&impl_->blit_srb, true);
    if (!impl_->blit_srb) {
      REXLOG_ERROR("VulkanDevice: Failed to create blit SRB");
      return false;
    }

    REXLOG_INFO("VulkanDevice: blit pipeline created (GLSL->SPIRV, cull=none)");
  }
  return true;
}

// AMD FSR 1 (ffx_fsr1.h): EASU scales the frame to the picture size into an
// intermediate texture, RCAS sharpens it into the back buffer. Both shade by
// output pixel (gl_FragCoord minus the pass's origin in g_Offset).
static constexpr char kFsrCommonHeader[] = R"(
layout(std140, binding = 0) uniform FsrConstants {
  uvec4 g_Con0;
  uvec4 g_Con1;
  uvec4 g_Con2;
  uvec4 g_Con3;
  uvec4 g_Rcas;
  ivec4 g_Offset;  // xy: EASU output origin, zw: RCAS output origin
};
layout(binding = 1) uniform texture2D g_Input;
layout(binding = 2) uniform sampler g_Sampler;
layout(location = 0) out vec4 out_color;
#include "ffx_core.h"
)";

static constexpr char kFsrCommonFp32[] = R"(#version 450
#extension GL_GOOGLE_include_directive : require
#define FFX_GPU 1
#define FFX_GLSL 1
#define FFX_HALF 0
)";

static constexpr char kFsrCommonFp16[] = R"(#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#extension GL_EXT_shader_explicit_arithmetic_types_int16 : require
#define FFX_GPU 1
#define FFX_GLSL 1
#define FFX_HALF 1
)";

static constexpr char kFsrEasuFp32[] = R"(
#define FFX_FSR_EASU_FLOAT 1
FfxFloat32x4 FsrEasuRF(FfxFloat32x2 p) { return textureGather(sampler2D(g_Input, g_Sampler), p, 0); }
FfxFloat32x4 FsrEasuGF(FfxFloat32x2 p) { return textureGather(sampler2D(g_Input, g_Sampler), p, 1); }
FfxFloat32x4 FsrEasuBF(FfxFloat32x2 p) { return textureGather(sampler2D(g_Input, g_Sampler), p, 2); }
#include "ffx_fsr1.h"
void main() {
  FfxUInt32x2 ip = FfxUInt32x2(ivec2(gl_FragCoord.xy) - g_Offset.xy);
  FfxFloat32x3 color;
  ffxFsrEasuFloat(color, ip, g_Con0, g_Con1, g_Con2, g_Con3);
  out_color = vec4(color, 1.0);
}
)";

static constexpr char kFsrEasuFp16[] = R"(
#define FFX_FSR_EASU_HALF 1
FfxFloat16x4 FsrEasuRH(FfxFloat32x2 p) { return FfxFloat16x4(textureGather(sampler2D(g_Input, g_Sampler), p, 0)); }
FfxFloat16x4 FsrEasuGH(FfxFloat32x2 p) { return FfxFloat16x4(textureGather(sampler2D(g_Input, g_Sampler), p, 1)); }
FfxFloat16x4 FsrEasuBH(FfxFloat32x2 p) { return FfxFloat16x4(textureGather(sampler2D(g_Input, g_Sampler), p, 2)); }
#include "ffx_fsr1.h"
void main() {
  FfxUInt32x2 ip = FfxUInt32x2(ivec2(gl_FragCoord.xy) - g_Offset.xy);
  FfxFloat16x3 color;
  FsrEasuH(color, ip, g_Con0, g_Con1, g_Con2, g_Con3);
  out_color = vec4(vec3(color), 1.0);
}
)";

static constexpr char kFsrRcasFp32[] = R"(
#define FSR_RCAS_F 1
FfxFloat32x4 FsrRcasLoadF(FfxInt32x2 p) {
  ivec2 last = textureSize(sampler2D(g_Input, g_Sampler), 0) - 1;
  return texelFetch(sampler2D(g_Input, g_Sampler), clamp(p, ivec2(0), last), 0);
}
void FsrRcasInputF(inout FfxFloat32 r, inout FfxFloat32 g, inout FfxFloat32 b) {}
#include "ffx_fsr1.h"
void main() {
  FfxUInt32x2 ip = FfxUInt32x2(ivec2(gl_FragCoord.xy) - g_Offset.zw);
  FfxFloat32 r, g, b;
  FsrRcasF(r, g, b, ip, g_Rcas);
  out_color = vec4(r, g, b, 1.0);
}
)";

static constexpr char kFsrRcasFp16[] = R"(
#define FSR_RCAS_H 1
FfxFloat16x4 FsrRcasLoadH(FfxInt16x2 p) {
  ivec2 last = textureSize(sampler2D(g_Input, g_Sampler), 0) - 1;
  return FfxFloat16x4(texelFetch(sampler2D(g_Input, g_Sampler), clamp(ivec2(p), ivec2(0), last), 0));
}
void FsrRcasInputH(inout FfxFloat16 r, inout FfxFloat16 g, inout FfxFloat16 b) {}
#include "ffx_fsr1.h"
void main() {
  FfxUInt32x2 ip = FfxUInt32x2(ivec2(gl_FragCoord.xy) - g_Offset.zw);
  FfxFloat16 r, g, b;
  FsrRcasH(r, g, b, ip, g_Rcas);
  out_color = vec4(float(r), float(g), float(b), 1.0);
}
)";

struct FsrConstantsData {
  uint32_t con[5][4];  // EASU con0..con3, RCAS
  int32_t offset[4];
};

static uint16_t FloatToHalf(float f) {
  const uint32_t b = std::bit_cast<uint32_t>(f);
  const uint16_t sign = uint16_t((b >> 16) & 0x8000u);
  const int32_t exp = int32_t((b >> 23) & 0xFFu) - 127 + 15;
  const uint32_t mant = b & 0x007FFFFFu;
  if (exp <= 0) return sign;
  if (exp >= 31) return uint16_t(sign | 0x7C00u);
  return uint16_t(sign | (uint32_t(exp) << 10) | (mant >> 13));
}

void VulkanDevice::SetFsr(bool enabled, float sharpness) {
  impl_->fsr_enabled = enabled;
  impl_->fsr_sharpness = std::clamp(sharpness, 0.0f, 2.0f);
}

bool VulkanDevice::CreateFsrPipelines() {
  if (impl_->fsr_easu && impl_->fsr_rcas) return true;
  if (impl_->fsr_failed) return false;
  impl_->fsr_failed = true;  // cleared once everything below exists

  static constexpr char kFsrVS[] = R"(#version 450
void main() {
  uint id = uint(gl_VertexIndex);
  gl_Position = vec4(id == 1u ? 3.0 : -1.0, id == 2u ? 3.0 : -1.0, 0.0, 1.0);
}
)";
  FfxIncluder includer;
  Diligent::RefCntAutoPtr<Diligent::IShader> vs, easu_ps, rcas_ps;
  vs.Attach(CreateShader(impl_->device, kFsrVS, Diligent::SHADER_TYPE_VERTEX, "FsrVS"));
  if (!vs) {
    REXLOG_ERROR("VulkanDevice: FSR vertex shader failed to compile; using bilinear scaling");
    return false;
  }

  const auto& features = impl_->device->GetDeviceInfo().Features;
  bool use_fp16 = features.ShaderFloat16 == Diligent::DEVICE_FEATURE_STATE_ENABLED &&
                  features.ResourceBuffer16BitAccess == Diligent::DEVICE_FEATURE_STATE_ENABLED;
  if (use_fp16) {
    const std::string easu_src = std::string(kFsrCommonFp16) + kFsrCommonHeader + kFsrEasuFp16;
    const std::string rcas_src = std::string(kFsrCommonFp16) + kFsrCommonHeader + kFsrRcasFp16;
    easu_ps.Attach(CreateShader(impl_->device, easu_src.c_str(), Diligent::SHADER_TYPE_PIXEL,
                                "FsrEasuPS_FP16", &includer));
    rcas_ps.Attach(CreateShader(impl_->device, rcas_src.c_str(), Diligent::SHADER_TYPE_PIXEL,
                                "FsrRcasPS_FP16", &includer));
    if (!easu_ps || !rcas_ps) {
      REXLOG_WARN("VulkanDevice: FP16 FSR shaders failed to compile; falling back to FP32");
      easu_ps.Release();
      rcas_ps.Release();
      use_fp16 = false;
    }
  }
  if (!use_fp16) {
    const std::string easu_src = std::string(kFsrCommonFp32) + kFsrCommonHeader + kFsrEasuFp32;
    const std::string rcas_src = std::string(kFsrCommonFp32) + kFsrCommonHeader + kFsrRcasFp32;
    easu_ps.Attach(CreateShader(impl_->device, easu_src.c_str(), Diligent::SHADER_TYPE_PIXEL,
                                "FsrEasuPS", &includer));
    rcas_ps.Attach(CreateShader(impl_->device, rcas_src.c_str(), Diligent::SHADER_TYPE_PIXEL,
                                "FsrRcasPS", &includer));
  }
  if (!easu_ps || !rcas_ps) {
    REXLOG_ERROR("VulkanDevice: FSR shaders failed to compile; using bilinear scaling");
    return false;
  }
  impl_->fsr_fp16 = use_fp16;

  Diligent::BufferDesc cb;
  cb.Name = "FsrConstants";
  cb.Size = sizeof(FsrConstantsData);
  cb.Usage = Diligent::USAGE_DYNAMIC;
  cb.BindFlags = Diligent::BIND_UNIFORM_BUFFER;
  cb.CPUAccessFlags = Diligent::CPU_ACCESS_WRITE;
  impl_->device->CreateBuffer(cb, nullptr, &impl_->fsr_constants);
  if (!impl_->fsr_constants) return false;

  const auto format = impl_->swapchain->GetDesc().ColorBufferFormat;
  auto make = [&](Diligent::IShader* ps, const char* name,
                  Diligent::RefCntAutoPtr<Diligent::IPipelineState>& pso,
                  Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding>& srb) {
    Diligent::SamplerDesc sampler;
    sampler.MinFilter = sampler.MagFilter = sampler.MipFilter = Diligent::FILTER_TYPE_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = Diligent::TEXTURE_ADDRESS_CLAMP;
    Diligent::ImmutableSamplerDesc samplers[] = {{Diligent::SHADER_TYPE_PIXEL, "g_Sampler", sampler}};
    Diligent::GraphicsPipelineStateCreateInfo ci;
    ci.PSODesc.Name = name;
    ci.PSODesc.ResourceLayout.DefaultVariableType = Diligent::SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    ci.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    ci.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
    ci.pVS = vs;
    ci.pPS = ps;
    ci.GraphicsPipeline.NumRenderTargets = 1;
    ci.GraphicsPipeline.RTVFormats[0] = format;
    ci.GraphicsPipeline.PrimitiveTopology = Diligent::PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    ci.GraphicsPipeline.RasterizerDesc.CullMode = Diligent::CULL_MODE_NONE;
    ci.GraphicsPipeline.RasterizerDesc.ScissorEnable = Diligent::True;
    ci.GraphicsPipeline.DepthStencilDesc.DepthEnable = Diligent::False;
    impl_->device->CreateGraphicsPipelineState(ci, &pso);
    if (!pso) return false;
    pso->CreateShaderResourceBinding(&srb, true);
    auto* constants = srb ? srb->GetVariableByName(Diligent::SHADER_TYPE_PIXEL, "FsrConstants")
                          : nullptr;
    if (!constants) return false;
    constants->Set(impl_->fsr_constants);
    return true;
  };
  if (!make(easu_ps, "FsrEasu", impl_->fsr_easu, impl_->fsr_easu_srb) ||
      !make(rcas_ps, "FsrRcas", impl_->fsr_rcas, impl_->fsr_rcas_srb)) {
    REXLOG_ERROR("VulkanDevice: FSR pipelines failed; using bilinear scaling");
    impl_->fsr_easu.Release();
    impl_->fsr_rcas.Release();
    return false;
  }
  impl_->fsr_failed = false;
  REXLOG_INFO("VulkanDevice: FSR 1 pipelines created ({})", impl_->fsr_fp16 ? "FP16" : "FP32");
  return true;
}

bool VulkanDevice::PresentFsr(Diligent::ITextureView* srv, uint32_t x, uint32_t y,
                              uint32_t width, uint32_t height) {
  auto& d = *impl_;
  const auto& input = srv->GetTexture()->GetDesc();
  const bool same_size = (input.Width == width && input.Height == height);
  const bool upscale = !same_size && input.Width <= width && input.Height <= height;
  if (!same_size) {
    if (!d.fsr_intermediate || d.fsr_intermediate->GetDesc().Width != width ||
        d.fsr_intermediate->GetDesc().Height != height) {
      d.fsr_intermediate.Release();
      Diligent::TextureDesc desc;
      desc.Name = "FsrEasuOutput";
      desc.Type = Diligent::RESOURCE_DIM_TEX_2D;
      desc.Width = width;
      desc.Height = height;
      desc.Format = d.swapchain->GetDesc().ColorBufferFormat;
      desc.BindFlags = Diligent::BIND_RENDER_TARGET | Diligent::BIND_SHADER_RESOURCE;
      d.device->CreateTexture(desc, nullptr, &d.fsr_intermediate);
      if (!d.fsr_intermediate) return false;
    }
  }
  if (d.fsr_logged_in_w != input.Width || d.fsr_logged_in_h != input.Height ||
      d.fsr_logged_out_w != width || d.fsr_logged_out_h != height) {
    d.fsr_logged_in_w = input.Width;
    d.fsr_logged_in_h = input.Height;
    d.fsr_logged_out_w = width;
    d.fsr_logged_out_h = height;
    const char* prec = d.fsr_fp16 ? "FP16" : "FP32";
    if (same_size) {
      REXLOG_INFO("VulkanDevice: FSR 1 RCAS ({}) {}x{} (sharpness {:.2f} stops)", prec, width,
                  height, d.fsr_sharpness);
    } else if (upscale) {
      REXLOG_INFO("VulkanDevice: FSR 1 EASU+RCAS ({}) {}x{} -> {}x{} (sharpness {:.2f} stops)",
                  prec, input.Width, input.Height, width, height, d.fsr_sharpness);
    } else {
      REXLOG_INFO("VulkanDevice: SSAA+RCAS ({}) {}x{} -> {}x{} (sharpness {:.2f} stops)", prec,
                  input.Width, input.Height, width, height, d.fsr_sharpness);
    }
  }

  {
    const float in_w = float(input.Width), in_h = float(input.Height);
    const float out_w = float(width), out_h = float(height);
    auto bits = [](float f) { return std::bit_cast<uint32_t>(f); };
    Diligent::MapHelper<FsrConstantsData> map(d.context, d.fsr_constants, Diligent::MAP_WRITE,
                                              Diligent::MAP_FLAG_DISCARD);
    FsrConstantsData& c = *map;
    if (upscale) {
      // ffxFsrPopulateEasuConstants with the whole input texture as the viewport.
      c.con[0][0] = bits(in_w / out_w);
      c.con[0][1] = bits(in_h / out_h);
      c.con[0][2] = bits(0.5f * in_w / out_w - 0.5f);
      c.con[0][3] = bits(0.5f * in_h / out_h - 0.5f);
      c.con[1][0] = bits(1.0f / in_w);
      c.con[1][1] = bits(1.0f / in_h);
      c.con[1][2] = bits(1.0f / in_w);
      c.con[1][3] = bits(-1.0f / in_h);
      c.con[2][0] = bits(-1.0f / in_w);
      c.con[2][1] = bits(2.0f / in_h);
      c.con[2][2] = bits(1.0f / in_w);
      c.con[2][3] = bits(2.0f / in_h);
      c.con[3][0] = bits(0.0f);
      c.con[3][1] = bits(4.0f / in_h);
      c.con[3][2] = c.con[3][3] = 0;
    } else {
      for (int i = 0; i < 4; ++i)
        c.con[i][0] = c.con[i][1] = c.con[i][2] = c.con[i][3] = 0;
    }
    // FsrRcasCon: .x for 32-bit, packed half2x16 in .y for 16-bit.
    const float sharpness_lin = std::exp2(-d.fsr_sharpness);
    const uint16_t h = FloatToHalf(sharpness_lin);
    c.con[4][0] = bits(sharpness_lin);
    c.con[4][1] = uint32_t(h) | (uint32_t(h) << 16);
    c.con[4][2] = c.con[4][3] = 0;
    c.offset[0] = c.offset[1] = 0;
    c.offset[2] = int32_t(x);
    c.offset[3] = int32_t(y);
  }

  Diligent::DrawAttribs draw;
  draw.NumVertices = 3;
  Diligent::ITextureView* rcas_input = srv;
  if (!same_size) {
    // EASU (upscale) or linear downsample (SSAA): input -> intermediate (picture size).
    auto* easu_rtv = d.fsr_intermediate->GetDefaultView(Diligent::TEXTURE_VIEW_RENDER_TARGET);
    d.context->SetRenderTargets(1, &easu_rtv, nullptr,
                                Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Diligent::Viewport viewport;
    viewport.Width = float(width);
    viewport.Height = float(height);
    Diligent::Rect scissor{0, 0, int32_t(width), int32_t(height)};
    d.context->SetViewports(1, &viewport, width, height);
    d.context->SetScissorRects(1, &scissor, width, height);
    if (upscale) {
      d.context->SetPipelineState(d.fsr_easu);
      if (auto* var = d.fsr_easu_srb->GetVariableByName(Diligent::SHADER_TYPE_PIXEL, "g_Input")) {
        var->Set(srv);
      }
      d.context->CommitShaderResources(d.fsr_easu_srb,
                                       Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    } else {
      d.context->SetPipelineState(d.blit_pipeline);
      if (auto* var = d.blit_srb->GetVariableByName(Diligent::SHADER_TYPE_PIXEL, "g_Texture")) {
        var->Set(srv);
      }
      d.context->CommitShaderResources(d.blit_srb,
                                       Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    }
    d.context->Draw(draw);
    rcas_input = d.fsr_intermediate->GetDefaultView(Diligent::TEXTURE_VIEW_SHADER_RESOURCE);
  }

  // RCAS: input (or intermediate) -> back buffer picture rectangle.
  auto* back = d.swapchain->GetCurrentBackBufferRTV();
  d.context->SetRenderTargets(1, &back, nullptr,
                              Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  const auto& sc_desc = d.swapchain->GetDesc();
  if (x > 0 || y > 0 || width < sc_desc.Width || height < sc_desc.Height) {
    const float black[] = {0.0f, 0.0f, 0.0f, 1.0f};
    d.context->ClearRenderTarget(back, black, Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  }
  d.SetBlitViewport();
  d.context->SetPipelineState(d.fsr_rcas);
  if (auto* var = d.fsr_rcas_srb->GetVariableByName(Diligent::SHADER_TYPE_PIXEL, "g_Input")) {
    var->Set(rcas_input);
  }
  d.context->CommitShaderResources(d.fsr_rcas_srb,
                                   Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  d.context->Draw(draw);
  return true;
}

bool VulkanDevice::PresentTexture(Diligent::ITextureView* srv, uint32_t sync_interval) {
  if (!impl_->initialized || !srv) return false;
  uint32_t bx, by, bw, bh;
  impl_->BlitRect(bx, by, bw, bh);
  if (impl_->fsr_enabled && !impl_->fsr_failed && CreateFsrPipelines() &&
      PresentFsr(srv, bx, by, bw, bh)) {
    impl_->Present(sync_interval);
    return true;
  }
  if (!impl_->blit_srb) return false;
  if (auto* var = impl_->blit_srb->GetVariableByName(Diligent::SHADER_TYPE_PIXEL, "g_Texture")) {
    var->Set(srv);
  }
  auto* rtv = impl_->swapchain->GetCurrentBackBufferRTV();
  impl_->context->SetRenderTargets(1, &rtv, nullptr,
                                   Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  const auto& sc_desc = impl_->swapchain->GetDesc();
  if (bx > 0 || by > 0 || bw < sc_desc.Width || bh < sc_desc.Height) {
    const float clear_color[] = {0.0f, 0.0f, 0.0f, 1.0f};
    impl_->context->ClearRenderTarget(rtv, clear_color,
                                      Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  }
  impl_->SetBlitViewport();
  impl_->context->SetPipelineState(impl_->blit_pipeline);
  impl_->context->CommitShaderResources(impl_->blit_srb,
                                   Diligent::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Diligent::DrawAttribs da;
  da.NumVertices = 3;
  impl_->context->Draw(da);
  impl_->Present(sync_interval);
  return true;
}

Diligent::IPipelineState* VulkanDevice::CreateFullscreenPipeline(const char* name,
                                                                 const char* pixel_source,
                                                                 Diligent::TEXTURE_FORMAT format,
                                                                 bool scissor) {
  static constexpr char kFullscreenVS[] = R"(#version 450
void main() {
  uint id = uint(gl_VertexIndex);
  gl_Position = vec4(id == 1u ? 3.0 : -1.0, id == 2u ? 3.0 : -1.0, 0.0, 1.0);
}
)";
  Diligent::RefCntAutoPtr<Diligent::IShader> vs, ps;
  vs.Attach(CreateShader(impl_->device, kFullscreenVS, Diligent::SHADER_TYPE_VERTEX, name));
  ps.Attach(CreateShader(impl_->device, pixel_source, Diligent::SHADER_TYPE_PIXEL, name));
  if (!vs || !ps) return nullptr;
  Diligent::GraphicsPipelineStateCreateInfo ci;
  ci.PSODesc.Name = name;
  ci.PSODesc.ResourceLayout.DefaultVariableType = Diligent::SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
  ci.pVS = vs;
  ci.pPS = ps;
  ci.GraphicsPipeline.NumRenderTargets = 1;
  ci.GraphicsPipeline.RTVFormats[0] = format;
  ci.GraphicsPipeline.PrimitiveTopology = Diligent::PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  ci.GraphicsPipeline.RasterizerDesc.CullMode = Diligent::CULL_MODE_NONE;
  ci.GraphicsPipeline.RasterizerDesc.ScissorEnable = scissor ? Diligent::True : Diligent::False;
  ci.GraphicsPipeline.DepthStencilDesc.DepthEnable = Diligent::False;
  Diligent::IPipelineState* pso = nullptr;
  impl_->device->CreateGraphicsPipelineState(ci, &pso);
  return pso;
}

Diligent::IShader* VulkanDevice::CompileShader(const char* source, Diligent::SHADER_TYPE type,
                                               const char* name) {
  return CreateShader(impl_->device, source, type, name);
}

void VulkanDevice::SetBeforePresent(
    std::function<void(Diligent::ITextureView* back_buffer)> callback) {
  impl_->before_present = std::move(callback);
}

Diligent::IRenderDevice* VulkanDevice::RenderDevice() const { return impl_->device; }
Diligent::IDeviceContext* VulkanDevice::Context() const { return impl_->context; }

void VulkanDevice::SetDisplayAspect(double aspect, bool letterbox) {
  if (!impl_->initialized) return;
  impl_->display_aspect = aspect;
  impl_->letterbox = letterbox;
}

bool VulkanDevice::UpdateWindowSize() {
  if (!impl_->initialized) return false;
#if defined(_WIN32)
  const auto hwnd = static_cast<HWND>(impl_->hwnd);
  RECT client;
  if (IsIconic(hwnd) || !GetClientRect(hwnd, &client) || client.right <= 0 || client.bottom <= 0)
    return false;
  const auto& desc = impl_->swapchain->GetDesc();
  if (desc.Width != uint32_t(client.right) || desc.Height != uint32_t(client.bottom)) {
    Resize(uint32_t(client.right), uint32_t(client.bottom));
    REXLOG_INFO("VulkanDevice: client resized to {}x{}", client.right, client.bottom);
  }
#else
  auto* sdl_window = static_cast<SDL_Window*>(impl_->hwnd);
  int w = 0, h = 0;
  if ((SDL_GetWindowFlags(sdl_window) & SDL_WINDOW_MINIMIZED) ||
      !SDL_GetWindowSizeInPixels(sdl_window, &w, &h) || w <= 0 || h <= 0)
    return false;
  const auto& desc = impl_->swapchain->GetDesc();
  if (desc.Width != uint32_t(w) || desc.Height != uint32_t(h)) {
    Resize(uint32_t(w), uint32_t(h));
    REXLOG_INFO("VulkanDevice: client resized to {}x{}", w, h);
  }
#endif
  return true;
}

void VulkanDevice::Resize(uint32_t width, uint32_t height) {
  if (!impl_->initialized) return;
  if (width == 0 || height == 0) return;
  impl_->swapchain->Resize(width, height, Diligent::SURFACE_TRANSFORM_OPTIMAL);
}

void VulkanDevice::Shutdown() {
  if (impl_->context) {
    impl_->context->Flush();
    impl_->context->WaitForIdle();
    impl_->context->FinishFrame();
  }
  impl_->blit_srb.Release();
  impl_->fsr_easu_srb.Release();
  impl_->fsr_rcas_srb.Release();
  impl_->fsr_easu.Release();
  impl_->fsr_rcas.Release();
  impl_->fsr_constants.Release();
  impl_->fsr_intermediate.Release();
  impl_->fsr_failed = false;
  impl_->fsr_fp16 = false;
  impl_->fsr_logged_in_w = impl_->fsr_logged_in_h = 0;
  impl_->fsr_logged_out_w = impl_->fsr_logged_out_h = 0;

  if (impl_->blit_sampler) {
    impl_->blit_sampler->Release();
    impl_->blit_sampler = nullptr;
  }
  if (impl_->blit_pipeline) {
    impl_->blit_pipeline->Release();
    impl_->blit_pipeline = nullptr;
  }

  if (impl_->swapchain) {
    impl_->swapchain->Release();
    impl_->swapchain = nullptr;
  }
  if (impl_->context) {
    impl_->context->Release();
    impl_->context = nullptr;
  }
  if (impl_->device) {
    impl_->device->Release();
    impl_->device = nullptr;
  }

  impl_->initialized = false;
}

}  // namespace renderer
