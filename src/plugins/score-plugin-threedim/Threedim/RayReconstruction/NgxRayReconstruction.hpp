#pragma once
// NVIDIA NGX (DLSS Ray Reconstruction) for the Ray Reconstruction node:
// everything that names the NGX SDK is in this file, and nothing in it knows
// about the node, its ports or the render list. It gives the node two things:
//   - ngx::Context, NGX started on a Vulkan device, for as long as a QRhi uses
//     that device;
//   - ngx::Feature, one denoiser for one pair of sizes, with the parameters
//     it is evaluated with.
// Included by RayReconstructionNode.cpp only: it defines its globals.

// (Defines QT_HAS_VULKAN.)
#include <Gfx/Graph/rt/RtQRhi.hpp>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING) && defined(SCORE_HAS_NGX)
#define SCORE_NGX_NODE 1
#include <Gfx/Graph/VulkanVideoDevice.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/small_vector.hpp>

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QStandardPaths>
#include <QVulkanFunctions>
#include <QVulkanInstance>

#include <Threedim/RayReconstruction/RayReconstructionSetup.hpp>

// (In this order: the later ones use what the earlier ones declare.)
// clang-format off
#include <nvsdk_ngx_helpers_vk.h>
#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_dlssd_vk.h>
#include <nvsdk_ngx_defs_dlssd.h>
#include <nvsdk_ngx_helpers_dlssd.h>
// clang-format on

#include <array>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace score::gfx::ngx
{
// Placeholder identity: NGX wants one, and has no entry for this application.
inline constexpr unsigned long long applicationId = 0x05C04E05D155ULL;

/// NGX on one Vulkan device. Started for the first QRhi of the device that
/// asks, and shut down when the last of them is destroyed: NGX may be started
/// once per device, and left running it reaches for the device when the
/// process exits, after the device is gone.
struct Context
{
  VkDevice dev{VK_NULL_HANDLE};
  /// NVSDK_NGX_VULKAN_Init succeeded: NVSDK_NGX_VULKAN_Shutdown1 is owed.
  bool started{false};
  /// DLSS Ray Reconstruction can be created on this device. Like `refusal`,
  /// written once, before the context is handed out.
  bool available{false};
  QString refusal;
  /// The NGX API is not thread safe (DLSS programming guide, 5.2.4): every
  /// call for this device is made with this held.
  std::mutex calls;
  /// The QRhi that draw with the device.
  ossia::small_vector<QRhi*, 2> rhis;

  /// A denoiser of this device was given up, or is wanted for other sizes.
  void noteResize()
  {
    std::lock_guard lock{calls};
    m_resized.start();
  }
  /// Whether that was @p ms ago or more. An output that is being resized
  /// changes size at every step, and a denoiser made for each of them would
  /// be replaced before it had drawn: one is made once the sizes hold still.
  bool settled(qint64 ms)
  {
    std::lock_guard lock{calls};
    return !m_resized.isValid() || m_resized.elapsed() >= ms;
  }

  // (Under `calls`.)
  QElapsedTimer m_resized;
};

inline std::mutex g_mutex;
inline std::vector<std::unique_ptr<Context>> g_contexts;

inline QString resultText(NVSDK_NGX_Result r)
{
  return QString::fromWCharArray(GetNGXResultAsString(r));
}

/// What NGX is told about the application, here and at NVSDK_NGX_VULKAN_Init.
inline NVSDK_NGX_FeatureDiscoveryInfo discoveryInfo(
    const wchar_t* dataPath, const NVSDK_NGX_FeatureCommonInfo& common) noexcept
{
  NVSDK_NGX_FeatureDiscoveryInfo info{};
  info.SDKVersion = NVSDK_NGX_Version_API;
  info.FeatureID = NVSDK_NGX_Feature_RayReconstruction;
  info.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Application_Id;
  info.Identifier.v.ApplicationId = applicationId;
  info.ApplicationDataPath = dataPath;
  info.FeatureInfo = &common;
  return info;
}

/// The Vulkan extensions DLSS Ray Reconstruction requires of the instance and
/// of a device of @p physDev, as NGX itself lists them. Needs no started NGX,
/// so it can also be asked before a device exists. `known` is false when NGX
/// would not answer.
struct RequiredExtensions
{
  bool known{false};
  std::vector<std::string> instance;
  std::vector<std::string> device;
};

inline RequiredExtensions requiredExtensions(
    VkInstance inst, VkPhysicalDevice physDev, const wchar_t* dataPath,
    const NVSDK_NGX_FeatureCommonInfo& common)
{
  RequiredExtensions req;
  const NVSDK_NGX_FeatureDiscoveryInfo info = discoveryInfo(dataPath, common);

  uint32_t count = 0;
  VkExtensionProperties* props = nullptr;
  if(NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(
         &info, &count, &props)))
    return req;
  for(uint32_t i = 0; props && i < count; i++)
    req.instance.emplace_back(props[i].extensionName);

  count = 0;
  props = nullptr;
  if(NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(
         inst, physDev, &info, &count, &props)))
    return req;
  for(uint32_t i = 0; props && i < count; i++)
    req.device.emplace_back(props[i].extensionName);

  req.known = true;
  return req;
}

/// The instance extensions of @p req the instance behind @p nh was made
/// without. Not a refusal: an extension that became part of the Vulkan
/// version the instance asks for is there without being named, and NGX's
/// list names such ones.
inline QByteArrayList missingInstanceExtensions(
    const RequiredExtensions& req, const QRhiVulkanNativeHandles& nh)
{
  QByteArrayList missing;
  const QByteArrayList enabled = nh.inst->extensions();
  for(const std::string& name : req.instance)
    if(const QByteArray n = QByteArray::fromStdString(name); !enabled.contains(n))
      missing.push_back(n);
  return missing;
}

/// Why the device extensions of @p req cannot be on the device behind @p nh;
/// empty when nothing says so.
///
/// Vulkan does not tell which extensions a device was created with. What can
/// be checked is that the GPU has each of them, and that it is in the list
/// score asks of the devices it creates (sharedVulkanDeviceExtensions): one
/// that is not there is on none of them.
inline QString missingDeviceExtension(
    const RequiredExtensions& req, const QRhiVulkanNativeHandles& nh)
{
  QVulkanFunctions* f = nh.inst->functions();
  uint32_t count = 0;
  f->vkEnumerateDeviceExtensionProperties(nh.physDev, nullptr, &count, nullptr);
  std::vector<VkExtensionProperties> has(count);
  f->vkEnumerateDeviceExtensionProperties(nh.physDev, nullptr, &count, has.data());
  has.resize(count);

#if defined(VK_KHR_video_decode_queue) && QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
  const std::vector<const char*> asked = sharedVulkanDeviceExtensions();
#endif
  for(const std::string& name : req.device)
  {
    if(!ossia::any_of(has, [&](const VkExtensionProperties& p) {
         return name == p.extensionName;
       }))
      return QStringLiteral(
                 "NGX requires the Vulkan device extension %1, which this GPU "
                 "or driver does not have.")
          .arg(QString::fromStdString(name));
#if defined(VK_KHR_video_decode_queue) && QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    if(!ossia::any_of(asked, [&](const char* a) { return name == a; }))
      return QStringLiteral(
                 "NGX requires the Vulkan device extension %1, which score does "
                 "not ask of its devices (sharedVulkanDeviceExtensions).")
          .arg(QString::fromStdString(name));
#endif
  }
  return {};
}

inline void stop(Context& ctx)
{
  if(ctx.started)
    NVSDK_NGX_VULKAN_Shutdown1(ctx.dev);
  ctx.started = false;
  ctx.available = false;
}

inline void start(Context& ctx, const QRhiVulkanNativeHandles& nh)
{
  const auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
      nh.inst->getInstanceProcAddr("vkGetInstanceProcAddr"));
  const auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
      nh.inst->getInstanceProcAddr("vkGetDeviceProcAddr"));
  if(!gipa || !gdpa)
  {
    ctx.refusal = QStringLiteral("no Vulkan loader entry points.");
    return;
  }

  // The feature's library (libnvidia-ngx-dlssd.so.*) is looked for next to
  // the executable, and in SCORE_NGX_PATH.
  static const std::wstring appDir
      = QCoreApplication::applicationDirPath().toStdWString();
  static const std::wstring envDir
      = qEnvironmentVariable("SCORE_NGX_PATH").toStdWString();
  // Where NGX writes its logs and temporary files: it must be writable, which
  // the current directory need not be.
  static const std::wstring dataDir = [] {
    QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if(dir.isEmpty())
      dir = QDir::tempPath();
    dir += QStringLiteral("/ngx");
    QDir{}.mkpath(dir);
    return dir.toStdWString();
  }();
  static const wchar_t* paths[2];
  unsigned int pathCount = 0;
  if(!envDir.empty())
    paths[pathCount++] = envDir.c_str();
  paths[pathCount++] = appDir.c_str();

  NVSDK_NGX_FeatureCommonInfo info{};
  info.PathListInfo.Path = paths;
  info.PathListInfo.Length = pathCount;
  info.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_OFF;

  QElapsedTimer timer;
  timer.start();

  // NGX is asked what it requires rather than trusted to fail cleanly on a
  // device that lacks it.
  const RequiredExtensions req
      = requiredExtensions(nh.inst->vkInstance(), nh.physDev, dataDir.c_str(), info);
  if(req.known)
  {
    if(QString missing = missingDeviceExtension(req, nh); !missing.isEmpty())
    {
      ctx.refusal = std::move(missing);
      return;
    }
    if(const auto missing = missingInstanceExtensions(req, nh); !missing.isEmpty())
      qWarning().noquote() << "[ray-reconstruction] NGX lists Vulkan instance "
                              "extensions the instance does not name:"
                           << missing.join(", ");
  }
  else
  {
    qDebug().noquote() << "[ray-reconstruction] NGX did not list the Vulkan "
                          "extensions it requires: they are not checked.";
  }

  NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_Init(
      applicationId, dataDir.c_str(), nh.inst->vkInstance(), nh.physDev, nh.dev, gipa,
      gdpa, &info, NVSDK_NGX_Version_API);
  if(NVSDK_NGX_FAILED(r))
  {
    ctx.refusal = QStringLiteral("NVSDK_NGX_VULKAN_Init failed: %1.").arg(resultText(r));
    return;
  }
  ctx.started = true;

  // The capabilities are read once and their map given back: the features
  // are evaluated with maps of their own.
  NVSDK_NGX_Parameter* caps = nullptr;
  r = NVSDK_NGX_VULKAN_GetCapabilityParameters(&caps);
  if(NVSDK_NGX_FAILED(r) || !caps)
  {
    ctx.refusal = QStringLiteral("no NGX capability parameters.");
    stop(ctx);
    return;
  }
  int needsDriver = 0, supported = 0, why = 0;
  unsigned int driverMajor = 0, driverMinor = 0;
  caps->Get(NVSDK_NGX_Parameter_SuperSamplingDenoising_NeedsUpdatedDriver, &needsDriver);
  caps->Get(
      NVSDK_NGX_Parameter_SuperSamplingDenoising_MinDriverVersionMajor, &driverMajor);
  caps->Get(
      NVSDK_NGX_Parameter_SuperSamplingDenoising_MinDriverVersionMinor, &driverMinor);
  caps->Get(NVSDK_NGX_Parameter_SuperSamplingDenoising_Available, &supported);
  caps->Get(NVSDK_NGX_Parameter_SuperSamplingDenoising_FeatureInitResult, &why);
  NVSDK_NGX_VULKAN_DestroyParameters(caps);

  if(needsDriver)
  {
    ctx.refusal = QStringLiteral(
                      "DLSS Ray Reconstruction needs the NVIDIA driver %1.%2 or later.")
                      .arg(driverMajor)
                      .arg(driverMinor);
    stop(ctx);
    return;
  }
  if(!supported)
  {
    ctx.refusal = QStringLiteral("DLSS Ray Reconstruction is not available here: %1.")
                      .arg(resultText((NVSDK_NGX_Result)why));
    stop(ctx);
    return;
  }
  ctx.available = true;
  qDebug().noquote() << "[ray-reconstruction] NGX started in" << timer.elapsed() << "ms";
}

/// @p rhi is being destroyed, its device still alive and nothing of NGX in
/// use on it any more. The last QRhi of a device takes NGX with it.
inline void rhiGone(QRhi* rhi, VkDevice dev)
{
  std::lock_guard lock{g_mutex};
  for(auto it = g_contexts.begin(); it != g_contexts.end(); ++it)
  {
    Context& ctx = **it;
    if(ctx.dev != dev)
      continue;
    ossia::remove_erase(ctx.rhis, rhi);
    if(ctx.rhis.empty())
    {
      {
        std::lock_guard calls{ctx.calls};
        stop(ctx);
      }
      g_contexts.erase(it);
    }
    return;
  }
}

/// NGX on the device of @p rhi, started if it was not: null when @p rhi is
/// not a Vulkan one. The answer for a device is worked out once (`available`,
/// `refusal`) and lasts as long as a QRhi uses the device, so that a device
/// NGX refuses is not asked again every frame, nor NGX started again when a
/// render list is rebuilt. The pointer is valid until @p rhi is destroyed.
inline Context* contextFor(QRhi& rhi)
{
  if(rhi.backend() != QRhi::Vulkan)
    return nullptr;
  auto* nh = static_cast<const QRhiVulkanNativeHandles*>(rhi.nativeHandles());
  if(!nh || !nh->inst || !nh->dev)
    return nullptr;

  std::lock_guard lock{g_mutex};
  Context* ctx = nullptr;
  for(auto& c : g_contexts)
    if(c->dev == nh->dev)
      ctx = c.get();
  if(!ctx)
  {
    g_contexts.push_back(std::make_unique<Context>());
    ctx = g_contexts.back().get();
    ctx->dev = nh->dev;
    start(*ctx, *nh);
  }
  if(!ossia::contains(ctx->rhis, &rhi))
  {
    ctx->rhis.push_back(&rhi);
    const VkDevice dev = nh->dev;
    rhi.addCleanupCallback([dev](QRhi* gone) { rhiGone(gone, dev); });
  }
  return ctx;
}

inline VkFormat vkFormat(QRhiTexture::Format f) noexcept
{
  switch(f)
  {
    case QRhiTexture::RGBA8:
      return VK_FORMAT_R8G8B8A8_UNORM;
    case QRhiTexture::RGBA16F:
      return VK_FORMAT_R16G16B16A16_SFLOAT;
    case QRhiTexture::RGBA32F:
      return VK_FORMAT_R32G32B32A32_SFLOAT;
    case QRhiTexture::R16F:
      return VK_FORMAT_R16_SFLOAT;
    case QRhiTexture::R32F:
      return VK_FORMAT_R32_SFLOAT;
    default:
      return VK_FORMAT_UNDEFINED;
  }
}

/// The pictures of one evaluation. All but `hitDistance` are required.
struct FrameInputs
{
  enum
  {
    Color,
    DiffuseAlbedo,
    SpecularAlbedo,
    NormalRoughness,
    Motion,
    Depth,
    HitDistance,
    Output,
    Count
  };
  std::array<QRhiTexture*, Count> textures{};
  /// The sub-pixel offset the frame was drawn with, in input pixels.
  float jitterX{};
  float jitterY{};
  /// What was accumulated is of another sequence of pictures.
  bool reset{};
};

/// One DLSS Ray Reconstruction denoiser, for one pair of sizes.
class Feature
{
public:
  /// The camera of the frame, row by row (rr::denoiserMatrices): written
  /// before evaluate(). NGX is given their address, once.
  float worldToView[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  float viewToClip[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

  bool created() const noexcept { return m_handle != nullptr; }
  const rr::Sizes& sizes() const noexcept { return m_sizes; }

  /// Creates the denoiser for @p sizes; the one there was is to be retired
  /// first. Between rtBeginNative and rtEndNative.
  NVSDK_NGX_Result create(
      Context& ctx, const RtDevice& dev, const RtFrameCommands& cmd,
      const rr::Sizes& sizes)
  {
    std::lock_guard lock{ctx.calls};
    if(!m_params)
    {
      const NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_AllocateParameters(&m_params);
      if(NVSDK_NGX_FAILED(r) || !m_params)
      {
        m_params = nullptr;
        return NVSDK_NGX_FAILED(r) ? r : NVSDK_NGX_Result_Fail;
      }
    }

    NVSDK_NGX_DLSSD_Create_Params p{};
    p.InDenoiseMode = NVSDK_NGX_DLSS_Denoise_Mode_DLUnified;
    p.InRoughnessMode = NVSDK_NGX_DLSS_Roughness_Mode_Packed;
    p.InUseHWDepth = NVSDK_NGX_DLSS_Depth_Type_HW;
    p.InWidth = sizes.input.width;
    p.InHeight = sizes.input.height;
    p.InTargetWidth = sizes.output.width;
    p.InTargetHeight = sizes.output.height;
    switch(sizes.quality)
    {
      case rr::Quality::Native:
        p.InPerfQualityValue = NVSDK_NGX_PerfQuality_Value_DLAA;
        break;
      case rr::Quality::Quality:
        p.InPerfQualityValue = NVSDK_NGX_PerfQuality_Value_MaxQuality;
        break;
      case rr::Quality::Balanced:
        p.InPerfQualityValue = NVSDK_NGX_PerfQuality_Value_Balanced;
        break;
      case rr::Quality::Performance:
        p.InPerfQualityValue = NVSDK_NGX_PerfQuality_Value_MaxPerf;
        break;
      case rr::Quality::UltraPerformance:
        p.InPerfQualityValue = NVSDK_NGX_PerfQuality_Value_UltraPerformance;
        break;
    }
    p.InFeatureCreateFlags
        = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes
          | NVSDK_NGX_DLSS_Feature_Flags_DepthInverted;
    const NVSDK_NGX_Result r
        = NGX_VULKAN_CREATE_DLSSD_EXT1(dev.dev, cmd.cb, 1, 1, &m_handle, m_params, &p);
    if(NVSDK_NGX_FAILED(r))
    {
      m_handle = nullptr;
      return r;
    }
    m_sizes = sizes;
    m_boundValid = false;
    return r;
  }

  /// Denoises @p in. Between rtBeginNative and rtEndNative, on a created
  /// feature.
  ///
  /// NGX reads its inputs from a map of named parameters, about 170 of them
  /// for this feature. They are all written when the feature is new or a
  /// picture is another one; in the other frames only what changes with the
  /// frame is: the jitter and the reset flag. (The matrices are read through
  /// the pointers the map already holds.)
  NVSDK_NGX_Result evaluate(
      Context& ctx, const RtDevice& dev, const RtFrameCommands& cmd,
      const FrameInputs& in)
  {
    constexpr RtTextureUse readUse{
        VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_READ_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT};
    constexpr RtTextureUse writeUse{
        VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT};

    // A texture created again under the same object has another image and
    // another view: both are what is compared.
    Bound now{};
    for(int i = 0; i < FrameInputs::Count; i++)
    {
      QRhiTexture* t = in.textures[i];
      if(!t)
        continue;
      rtUseTexture(dev, cmd, *t, i == FrameInputs::Output ? writeUse : readUse);
      now[i] = {t->nativeTexture().object, rtNativeImageView(*t)};
    }

    const bool all = !m_boundValid || now != m_bound;
    if(all)
    {
      for(int i = 0; i < FrameInputs::Count; i++)
      {
        QRhiTexture* t = in.textures[i];
        m_resources[i] = t ? NVSDK_NGX_Create_ImageView_Resource_VK(
                                 now[i].second, (VkImage)now[i].first,
                                 VkImageSubresourceRange{
                                     VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
                                 vkFormat(t->format()), t->pixelSize().width(),
                                 t->pixelSize().height(), i == FrameInputs::Output)
                           : NVSDK_NGX_Resource_VK{};
      }
      m_bound = now;
    }

    std::lock_guard lock{ctx.calls};
    if(!all)
    {
      NVSDK_NGX_Parameter_SetF(m_params, NVSDK_NGX_Parameter_Jitter_Offset_X, in.jitterX);
      NVSDK_NGX_Parameter_SetF(m_params, NVSDK_NGX_Parameter_Jitter_Offset_Y, in.jitterY);
      NVSDK_NGX_Parameter_SetI(m_params, NVSDK_NGX_Parameter_Reset, in.reset ? 1 : 0);
      return NVSDK_NGX_VULKAN_EvaluateFeature_C(cmd.cb, m_handle, m_params, nullptr);
    }

    const bool hit = in.textures[FrameInputs::HitDistance] != nullptr;
    NVSDK_NGX_VK_DLSSD_Eval_Params e{};
    e.pInColor = &m_resources[FrameInputs::Color];
    e.pInOutput = &m_resources[FrameInputs::Output];
    e.pInDiffuseAlbedo = &m_resources[FrameInputs::DiffuseAlbedo];
    e.pInSpecularAlbedo = &m_resources[FrameInputs::SpecularAlbedo];
    e.pInNormals = &m_resources[FrameInputs::NormalRoughness];
    // (Packed roughness: NGX still wants this one, pointed at the normals.)
    e.pInRoughness = &m_resources[FrameInputs::NormalRoughness];
    e.pInMotionVectors = &m_resources[FrameInputs::Motion];
    e.pInDepth = &m_resources[FrameInputs::Depth];
    e.pInSpecularHitDistance = hit ? &m_resources[FrameInputs::HitDistance] : nullptr;
    e.InJitterOffsetX = in.jitterX;
    e.InJitterOffsetY = in.jitterY;
    e.InMVScaleX = 1.f;
    e.InMVScaleY = 1.f;
    e.InRenderSubrectDimensions.Width = m_sizes.input.width;
    e.InRenderSubrectDimensions.Height = m_sizes.input.height;
    e.pInWorldToViewMatrix = worldToView;
    e.pInViewToClipMatrix = viewToClip;
    // A new denoiser has no history, and a picture that was replaced is not
    // the one it has the history of.
    e.InReset = 1;
    const NVSDK_NGX_Result r
        = NGX_VULKAN_EVALUATE_DLSSD_EXT(cmd.cb, m_handle, m_params, &e);
    m_boundValid = !NVSDK_NGX_FAILED(r);
    return r;
  }

  /// The denoiser is replaced or given up inside a frame: it is released
  /// once the frames that used it are over (releaseRetired).
  void retire(int64_t frame)
  {
    if(m_handle)
      m_retired.emplace_back(m_handle, frame);
    m_handle = nullptr;
    m_sizes = {};
    m_boundValid = false;
  }

  void releaseRetired(Context& ctx, int64_t frame)
  {
    if(m_retired.empty())
      return;
    std::lock_guard lock{ctx.calls};
    for(auto it = m_retired.begin(); it != m_retired.end();)
    {
      if(frame > it->second + 4)
      {
        NVSDK_NGX_VULKAN_ReleaseFeature(it->first);
        it = m_retired.erase(it);
      }
      else
        ++it;
    }
  }

  /// Everything goes, now: the GPU is waited for first.
  void releaseAll(Context& ctx, QRhi& rhi, int64_t frame)
  {
    retire(frame);
    if(!m_retired.empty())
      rhi.finish();
    std::lock_guard lock{ctx.calls};
    if(!m_retired.empty())
      ctx.m_resized.start();
    for(auto& [handle, since] : m_retired)
      NVSDK_NGX_VULKAN_ReleaseFeature(handle);
    m_retired.clear();
    if(m_params)
      NVSDK_NGX_VULKAN_DestroyParameters(m_params);
    m_params = nullptr;
  }

private:
  using Bound = std::array<std::pair<quint64, VkImageView>, FrameInputs::Count>;

  NVSDK_NGX_Handle* m_handle{};
  /// The named parameters of this denoiser. One map per feature: what a
  /// frame leaves in it is what the next one starts from.
  NVSDK_NGX_Parameter* m_params{};
  rr::Sizes m_sizes;
  /// What the map's picture parameters point at, and the images they were
  /// filled from.
  std::array<NVSDK_NGX_Resource_VK, FrameInputs::Count> m_resources{};
  Bound m_bound{};
  bool m_boundValid{false};
  ossia::small_vector<std::pair<NVSDK_NGX_Handle*, int64_t>, 2> m_retired;
};
}
#endif
