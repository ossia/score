#pragma once

/**
 * @file CpuStagedCapture.hpp
 * @brief Generic CPU-staging (host-staged) video capture strategy.
 *
 * The portable capture fallback shared by every vendor: the card DMAs each
 * arrived frame into one of a small fixed ring of page-locked host buffers;
 * the render thread uploads the freshest slot into the decoder's input texture.
 * Works on every QRhi backend.
 *
 * A `Policy` supplies the small per-vendor deltas:
 *   - `has_dma_lock` : page-lock each slot for the card's DMA engine (AJA
 *     `DMABufferLock(inRDMA=false)`); the CPU-only vendors leave it false.
 *     Such a policy provides `dmaLock(ptr, bytes)` and `dmaUnlock(ptr, bytes)`;
 *     release() unpins every slot before freeing it.
 *   - `has_gl_fast_path` : on the GL backend, upload via a single raw
 *     `glTexSubImage2D` (one driver copy) instead of the portable
 *     `QRhiResourceUpdateBatch::uploadTexture` (which stages an extra
 *     full-frame memcpy). Only AJA uses it today.
 *
 * The upload row stride is `frameByteSize / height` universally: for the
 * CPU-only vendors this is the card raster's true (possibly v210-padded) pitch;
 * for AJA the slot is tightly packed so it equals width*4.
 */

#include <Gfx/Graph/interop/CaptureStrategyCommon.hpp>
#include <Gfx/Graph/interop/VideoCaptureStrategy.hpp>
#include <Gfx/Graph/interop/D3D12HostImportUpload.hpp>
#include <Gfx/Graph/interop/VkHostImportUpload.hpp>

#include <QtGui/private/qrhi_p.h>

#if QT_CONFIG(opengl)
#include <Gfx/Graph/interop/GLCaptureUpload.hpp>

#include <QtGui/private/qrhigles2_p.h>
#include <QOpenGLContext>
#endif

#include <QDebug>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

namespace score::gfx::interop
{

/**
 * @brief Default policy: a pure sysmem ring with no card DMA page-lock and no
 *        raw-GL fast path. Used directly (via a `using` alias) by the CPU-only
 *        vendor captures — each supplies its own `fixed_name`.
 */
struct CpuStagedNoLockPolicy
{
  static constexpr bool has_dma_lock = false;
  static constexpr bool has_gl_fast_path = false;
  static constexpr const char* fixed_name = "CPU";
};

template <typename Policy>
struct CpuStagedCapture final : VideoCaptureStrategy
{
  CpuStagedCapture() = default;
  /// Forward constructor args to the policy (e.g. AJA's card + pixel format).
  template <typename A, typename... Rest>
  explicit CpuStagedCapture(A&& a, Rest&&... rest)
      : m_policy{std::forward<A>(a), std::forward<Rest>(rest)...}
  {
  }

  Policy m_policy{};
  VideoCaptureStrategyConfig cfg{};

  static constexpr std::size_t kSlotCount = 3;
  /// Raw rather than std::vector because the Vulkan host-import path needs the
  /// pages page-aligned; the allocation is freed in release().
  std::array<std::uint8_t*, kSlotCount> m_slots{};
  std::array<bool, kSlotCount> m_dmaLocked{};
  CaptureSlotPublisher m_publisher;
  /// Which allocator the slots came from, so release() frees them the same way.
  bool m_slotsImportable{};

  /// Producer row stride in bytes; 0 when unknown.
  std::size_t m_rowPitch{};

  /// Non-null only on Vulkan with VK_EXT_external_memory_host: the slots are
  /// imported as VkDeviceMemory and the GPU DMAs straight out of them, so the
  /// per-frame staging copy disappears entirely.
  VkHostImportUpload m_hostImport;
  /// The same trick on D3D12, through OpenExistingHeapFromAddress.
  D3D12HostImportUpload m_d3dImport;

#if QT_CONFIG(opengl)
  // Non-null when the raw-GL fast path is engaged (GL backend, not forced
  // portable). Only ever set when Policy::has_gl_fast_path.
  QOpenGLContext* m_glCtx{};
#endif

  const char* name() const noexcept override
  {
    // The engaged rung, not the configured one: matrix results are only
    // meaningful if the row says which path actually ran.
    if(m_hostImport.valid() || m_d3dImport.valid())
      return "CPU-hostimport";
    if constexpr(Policy::has_gl_fast_path)
    {
#if QT_CONFIG(opengl)
      return m_glCtx ? Policy::gl_engaged_name : Policy::gl_fallback_name;
#else
      return Policy::gl_fallback_name;
#endif
    }
    else
    {
      return Policy::fixed_name;
    }
  }

  bool init(const VideoCaptureStrategyConfig& c) override
  {
    cfg = c;
    if(!cfg.rhi || !cfg.outputTexture)
      return false;

    if constexpr(Policy::has_dma_lock)
    {
      // AJA: needs the card handle + an exact texture/frame byte match (the
      // slot is DMA'd into a tightly-packed buffer sampled 1:1 by the decoder).
      if(!m_policy.valid())
        return false;
      if(!validateCaptureTextureBytes(
             cfg.outputTexture, cfg.frameByteSize, Policy::log_tag))
        return false;
    }
    else
    {
      if(cfg.frameByteSize == 0)
        return false;
    }

#if QT_CONFIG(opengl)
    if constexpr(Policy::has_gl_fast_path)
    {
      if(cfg.rhi->backend() == QRhi::OpenGLES2
         && !qEnvironmentVariableIsSet(Policy::force_portable_env))
      {
        if(auto* native = static_cast<const QRhiGles2NativeHandles*>(
               cfg.rhi->nativeHandles());
           native && native->context)
          m_glCtx = native->context;
      }
    }
#endif

    // Bottom two rungs of the capture ladder (RDMA -> DVP -> host-import ->
    // uploadTexture). SCORE_GFX_CAPTURE_STRATEGY pins one:
    //   "uploadtexture" skips the import; "hostimport" requires it and fails
    //   init when unavailable, so the ladder reports honestly instead of
    //   silently landing a rung lower than asked for.
    const auto wantRung = qEnvironmentVariable("SCORE_GFX_CAPTURE_STRATEGY").toLower();
    const bool forceUpload = wantRung == "uploadtexture"
                             || qEnvironmentVariableIsSet("SCORE_GFX_NO_VK_HOST_IMPORT");
    const bool requireImport = wantRung == "hostimport";
    const std::size_t vkAlign
        = forceUpload ? 0u : VkHostImportUpload::requiredAlignment(*cfg.rhi);
    std::size_t d3dAlign
        = forceUpload ? 0u : D3D12HostImportUpload::requiredAlignment(*cfg.rhi);
    // Test seam: lets a test on a backend without host import reach the
    // import failure after the slots have been allocated and pinned.
    if constexpr(requires { Policy::test_d3d12_import_alignment; })
      d3dAlign = Policy::test_d3d12_import_alignment;
    const std::size_t importAlign = vkAlign ? vkAlign : d3dAlign;
    const std::size_t rowPitch
        = cfg.height > 0 ? cfg.frameByteSize / std::size_t(cfg.height) : 0;
    // Both host-import paths need the row pitch.
    m_rowPitch = rowPitch;
    // D3D12 additionally constrains the row pitch; refusing here keeps the
    // ladder honest rather than importing and then failing every copy.
    const bool d3dUsable = d3dAlign != 0 && D3D12HostImportUpload::pitchUsable(rowPitch);
    if(requireImport && importAlign == 0)
    {
      qWarning() << "CpuStagedCapture: SCORE_GFX_CAPTURE_STRATEGY=hostimport but "
                    "no host-import path is available on this backend";
      return false;
    }
    // Align to the import requirement when it is available so the same slots
    // can serve both paths; otherwise plain max_align is enough.
    const std::size_t slotAlign = importAlign ? importAlign : alignof(std::max_align_t);
    m_slotsImportable = importAlign != 0;

    for(std::size_t i = 0; i < kSlotCount; ++i)
    {
      // importableAlloc when a GPU is going to import these pages: D3D12 needs
      // a 64 KB-granularity VirtualAlloc address and refuses _aligned_malloc.
      m_slots[i] = static_cast<std::uint8_t*>(
          importAlign ? importableAlloc(cfg.frameByteSize)
                      : alignedSlotAlloc(cfg.frameByteSize, slotAlign));
      if(!m_slots[i])
      {
        release();
        return false;
      }
      std::memset(m_slots[i], 0, cfg.frameByteSize);
      if constexpr(Policy::has_dma_lock)
      {
        // Page-lock (paged, not RDMA) so the card's DMA into the host buffer
        // doesn't re-pin pages every frame.
        if(m_policy.dmaLock(m_slots[i], cfg.frameByteSize))
          m_dmaLocked[i] = true;
      }
    }

    if(importAlign)
    {
      std::vector<void*> ptrs;
      ptrs.reserve(kSlotCount);
      for(auto* p : m_slots)
        ptrs.push_back(p);
      const bool ok
          = vkAlign ? m_hostImport.init(*cfg.rhi, ptrs, cfg.frameByteSize)
                    : (d3dUsable
                       && m_d3dImport.init(
                           *cfg.rhi, ptrs, cfg.frameByteSize, rowPitch));
      if(ok)
      {
        qDebug() << "DMA capture:" << (vkAlign ? "Vulkan" : "D3D12")
                 << "host-import upload engaged (zero-copy)";
      }
      else if(requireImport)
      {
        qWarning() << "CpuStagedCapture: host-import rung was pinned but the "
                      "import failed";
        // The slots are allocated and pinned: unpin and free them here, the
        // caller drops a strategy whose init() failed without release().
        release();
        return false;
      }
      else
      {
        m_hostImport.release();
        m_d3dImport.release();
      }
    }
    return true;
  }

  void release() override
  {
    m_hostImport.release();
    m_d3dImport.release();
    for(std::size_t i = 0; i < kSlotCount; ++i)
    {
      // Unpin before freeing. The AJA driver caches pins by virtual address and
      // size, so a slot freed while still pinned and re-allocated at the same
      // address would have the card DMA into the old pages. The capture node
      // stops the vendor thread before calling release() and drops the card
      // after it, so no DMA is in flight and the card is still open here.
      if constexpr(requires(Policy& p, void* ptr, std::uint32_t n) {
                     p.dmaUnlock(ptr, n);
                   })
      {
        if(m_dmaLocked[i])
          m_policy.dmaUnlock(m_slots[i], cfg.frameByteSize);
      }
      m_dmaLocked[i] = false;
      if(m_slotsImportable)
        importableFree(m_slots[i]);
      else
        alignedSlotFree(m_slots[i]);
      m_slots[i] = nullptr;
    }
#if QT_CONFIG(opengl)
    if constexpr(Policy::has_gl_fast_path)
      m_glCtx = nullptr;
#endif
    m_publisher.reset();
  }

  std::size_t slotCount() const noexcept override { return kSlotCount; }

  void* slotBuffer(std::size_t i) const noexcept override
  {
    return (i < kSlotCount) ? m_slots[i] : nullptr;
  }

  bool ingestFrame(std::size_t i) override
  {
    if(i >= kSlotCount)
      return false;
    m_publisher.publish(i);
    return true;
  }

  QRhiTexture* outputTexture() const noexcept override { return cfg.outputTexture; }

  // Raw-API path unused: the upload goes through the batch overload below.
  void acquireForRender() override { }

  void acquireForRender(QRhiResourceUpdateBatch& res) override
  {
    acquireForRender(res, nullptr);
  }

  void acquireForRender(QRhiResourceUpdateBatch& res, QRhiCommandBuffer* cb) override
  {
    const int slotIdx = m_publisher.consume();
    if(slotIdx < 0 || static_cast<std::size_t>(slotIdx) >= kSlotCount)
      return;
    const void* src = m_slots[static_cast<std::size_t>(slotIdx)];

    // Vulkan zero-copy: the slot pages are already imported, so all that is
    // left is the device-side DMA. Needs the command buffer, hence the overload.
    if(cb && (m_hostImport.valid() || m_d3dImport.valid()))
    {
      const auto doCopy = [&](QRhiTexture& t, std::size_t s, int w, int h,
                              std::size_t off) {
        return m_hostImport.valid()
                   ? m_hostImport.copyToTexture(*cb, t, s, w, h, off, m_rowPitch)
                   : m_d3dImport.copyToTexture(*cb, t, s, w, h, off);
      };
      // Planar frames are one contiguous slot holding N planes, so the
      // zero-copy path walks them exactly as the portable path below does:
      // uploading only plane 0 would leave chroma uninitialised.
      if(cfg.planes.size() > 1)
      {
        std::size_t offset = 0;
        bool all = true;
        for(auto* tex : cfg.planes)
        {
          if(!tex)
          {
            all = false;
            break;
          }
          const auto psz = tex->pixelSize();
          const std::size_t bytes
              = std::size_t(psz.width()) * texelBytes(tex->format()) * psz.height();
          if(offset + bytes > cfg.frameByteSize
             || !doCopy(
                 *tex, static_cast<std::size_t>(slotIdx), psz.width(),
                 psz.height(), offset))
          {
            all = false;
            break;
          }
          offset += bytes;
        }
        if(all)
          return;
        // Fall through to the portable path rather than ship a half-uploaded
        // frame.
      }
      else
      {
        const auto pxsz = cfg.outputTexture->pixelSize();
        if(doCopy(
               *cfg.outputTexture, static_cast<std::size_t>(slotIdx),
               pxsz.width(), pxsz.height(), 0))
          return;
      }
    }

#if QT_CONFIG(opengl)
    if constexpr(Policy::has_gl_fast_path)
    {
      if(m_glCtx)
      {
        // Raw-GL fast path: one glTexSubImage2D, no staging copy.
        uploadClientToGLTexture(
            *m_glCtx, *cfg.outputTexture, src, m_policy.bgra());
        return;
      }
    }
#endif

    // Portable path: backend-neutral QRhi upload.
    QRhiTextureSubresourceUploadDescription sub(src, cfg.frameByteSize);
    if constexpr(Policy::has_dma_lock)
    {
      // AJA: the slot is tightly packed to the texture's byte layout
      // (validateCaptureTextureBytes enforces frameByteSize == texW*4*texH),
      // so the stride is texWidth*4.
      const auto pxsz = cfg.outputTexture->pixelSize();
      sub.setDataStride(static_cast<quint32>(pxsz.width()) * 4u);
    }
    else
    {
      // CPU-only vendors: source stride = the card raster's true pitch (v210
      // rows are 48-pixel-group padded, wider than texWidth*4 when w % 48 != 0,
      // e.g. 720p, and a texture-width stride would shear the frame).
      sub.setDataStride(
          cfg.height > 0 ? cfg.frameByteSize / static_cast<quint32>(cfg.height)
                         : 0);
    }
    // Planar formats arrive as one contiguous buffer holding N planes back to
    // back. The decoder's own texture list defines the layout: each plane's
    // byte size is its texture geometry times its texel size, and offsets
    // accumulate in order. Deriving it this way keeps the strategy free of
    // per-format tables -- adding a planar decoder needs no change here.
    if(cfg.planes.size() > 1)
    {
      std::size_t offset = 0;
      for(std::size_t i = 0; i < cfg.planes.size(); ++i)
      {
        auto* tex = cfg.planes[i];
        if(!tex)
          continue;
        const auto psz = tex->pixelSize();
        const auto texel = texelBytes(tex->format());
        const auto stride = static_cast<quint32>(psz.width()) * texel;
        const std::size_t bytes = std::size_t(stride) * psz.height();
        if(offset + bytes > cfg.frameByteSize)
        {
          qWarning() << "CpuStagedCapture: plane" << i << "overruns the frame ("
                     << offset << "+" << bytes << ">" << cfg.frameByteSize
                     << ") - skipping the rest";
          break;
        }
        QRhiTextureSubresourceUploadDescription psub(
            static_cast<const char*>(src) + offset, bytes);
        psub.setDataStride(stride);
        res.uploadTexture(
            tex, QRhiTextureUploadDescription{QRhiTextureUploadEntry{0, 0, psub}});
        offset += bytes;
      }
      return;
    }

    res.uploadTexture(
        cfg.outputTexture,
        QRhiTextureUploadDescription{QRhiTextureUploadEntry{0, 0, sub}});
  }

  /// Bytes per texel for the formats the planar decoders actually allocate.
  static quint32 texelBytes(QRhiTexture::Format f) noexcept
  {
    switch(f)
    {
      case QRhiTexture::R8:
      case QRhiTexture::RED_OR_ALPHA8:
        return 1;
      case QRhiTexture::RG8:
      case QRhiTexture::R16:
        return 2;
      case QRhiTexture::RG16:
        return 4;
      case QRhiTexture::RGBA8:
      case QRhiTexture::BGRA8:
        return 4;
      default:
        return 4;
    }
  }

  void releaseAfterRender() override { }
};

} // namespace score::gfx::interop
