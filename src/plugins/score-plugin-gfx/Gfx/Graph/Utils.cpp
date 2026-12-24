#include <Gfx/Graph/RhiIndirectCompat.hpp>
#include <Gfx/Graph/ISFNode.hpp>
#include <Gfx/Graph/ISFVisitors.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/PipelineStateHelpers.hpp>
#include <Gfx/Graph/ShaderCache.hpp>
#include <Gfx/Graph/Utils.hpp>
#include <Gfx/Graph/VertexFallbackDefaults.hpp>
#include <Gfx/Graph/VertexFallbackPool.hpp>

#include <isf.hpp>

#include <score/gfx/OpenGL.hpp>
#include <score/gfx/Vulkan.hpp>

#include <score/tools/Debug.hpp>

#include <ossia/detail/hash.hpp>
#include <ossia/detail/hash_map.hpp>

#include <QMutex>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QOpenGLFunctions>
#if QT_HAS_VULKAN
#include <QVulkanFunctions>
#include <QVulkanInstance>
#if __has_include(<QtGui/rhi/qrhi_platform.h>)
#include <QtGui/rhi/qrhi_platform.h>
#else
#include <QtGui/private/qrhivulkan_p.h>
#endif
#endif
#include <QRegularExpression>

#include <algorithm>
#include <tuple>
#include <unordered_set>

#if defined(__EMSCRIPTEN__)
#include <emscripten/em_asm.h>
#include <emscripten/val.h>
#endif
#include <QDebug>

#include <mutex>

namespace score::gfx
{
namespace
{
// A create() failure here is the backend refusing a configuration -- an MSAA
// depth attachment it does not implement, a format it will not render to, a
// size past its limits. That is a runtime condition, so the node that asked
// renders nothing and the rest of the graph carries on.
//
// Releases only what the failing function allocated: in the overload handed a
// `texture`, that texture belongs to the caller.
TextureRenderTarget renderTargetFailed(TextureRenderTarget& ret, const char* what)
{
  qWarning() << "createRenderTarget: the backend would not create" << what
             << "- this render target is unavailable";

  if(ret.renderTarget)
    ret.renderTarget->deleteLater();
  if(ret.renderPass)
    ret.renderPass->deleteLater();
  if(ret.msDepthTexture)
    ret.msDepthTexture->deleteLater();
  if(ret.depthTexture)
    ret.depthTexture->deleteLater();
  if(ret.depthRenderBuffer)
    ret.depthRenderBuffer->deleteLater();
  if(ret.colorRenderBuffer)
    ret.colorRenderBuffer->deleteLater();
  for(auto* rb : ret.additionalColorRenderBuffers)
    rb->deleteLater();
  if(ret.dummyColorTexture)
    ret.dummyColorTexture->deleteLater();

  return {};
}

int samplesWithTextures(const RenderState& state, int samples, const char* who)
{
  if(samples <= 1 || state.caps.multisampleTexture)
    return samples;
  qWarning() << who << ": samples=" << samples
             << "needs a multisample texture, which this backend cannot create"
             << "— degrading this RT to samples=1.";
  return 1;
}
}

bool multisampleTextureSupported(QRhi& rhi) noexcept
{
  if(!rhi.isFeatureSupported(QRhi::MultisampleTexture))
    return false;
#if QT_CONFIG(opengl)
  if(rhi.backend() == QRhi::OpenGLES2)
  {
    if(!rhi.makeThreadLocalNativeContextCurrent())
      return false;
    auto* ctx = QOpenGLContext::currentContext();
    return ctx && ctx->getProcAddress("glTexStorage2DMultisample");
  }
#endif
  return true;
}

bool multiviewSupported(QRhi& rhi) noexcept
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
  if(!rhi.isFeatureSupported(QRhi::MultiView))
    return false;
  if(rhi.backend() == QRhi::OpenGLES2)
    return score::openGLCompilesMultiviewShaders();
  return true;
#else
  return false;
#endif
}

bool takeOpenGLErrors(QRhi& rhi) noexcept
{
  bool any = false;
#if QT_CONFIG(opengl)
  if(rhi.backend() != QRhi::OpenGLES2 || !rhi.makeThreadLocalNativeContextCurrent())
    return false;
  auto* ctx = QOpenGLContext::currentContext();
  if(!ctx)
    return false;
  // Bounded: a lost context reports an error for ever.
  for(int i = 0; i < 32 && ctx->functions()->glGetError() != GL_NO_ERROR; i++)
    any = true;
#endif
  return any;
}

TextureRenderTarget
createRenderTarget(const RenderState& state, QRhiTexture* tex, int samples, bool depth, bool samplableDepth)
{
  TextureRenderTarget ret;
  SCORE_ASSERT(tex);
  ret.texture = tex;
  if(depth || samplableDepth)
    samples = samplesWithTextures(state, samples, "createRenderTarget");

  // The color "tex" is the resolve target — it is always single-sampled.
  //
  // When samplable depth is requested alongside MSAA we need depth resolve:
  // render into a multisample depth attachment, resolve into a single-sample
  // depth texture that downstream shaders can sample. This requires the
  // QRhi::ResolveDepthStencil feature, which is supported on Vulkan 1.2+ and
  // Metal but NOT on D3D11/12. On unsupported backends we degrade the RT to
  // samples=1 — Vulkan/Metal otherwise reject the render pass for mixed
  // sample counts across attachments.
  int effectiveSamples = samples;
  bool useDepthResolve = false;
  if(samplableDepth && samples > 1)
  {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    useDepthResolve = state.rhi->isFeatureSupported(QRhi::ResolveDepthStencil);
#endif
    if(!useDepthResolve)
    {
      qWarning() << "createRenderTarget: samplable depth + samples=" << samples
                 << "but QRhi::ResolveDepthStencil is unsupported on this backend"
                 << "— degrading this RT to samples=1.";
      effectiveSamples = 1;
    }
  }

  QRhiTextureRenderTargetDescription desc;
  if(effectiveSamples == 1)
  {
    QRhiColorAttachment color0(tex);
    desc.setColorAttachments({color0});
  }
  else
  {
    ret.colorRenderBuffer = state.rhi->newRenderBuffer(
        QRhiRenderBuffer::Color, tex->pixelSize(), effectiveSamples, {}, tex->format());
    ret.colorRenderBuffer->setName("createRenderTarget::ret.colorRenderBuffer");
    if(!ret.colorRenderBuffer->create())
      return renderTargetFailed(ret, "the multisample color buffer");

    QRhiColorAttachment color0(ret.colorRenderBuffer);
    color0.setResolveTexture(tex);
    desc.setColorAttachments({color0});
  }
  if(samplableDepth)
  {
    // The single-sample depth texture is what downstream shaders sample.
    ret.depthTexture = state.rhi->newTexture(
        QRhiTexture::D32F, tex->pixelSize(), 1,
        QRhiTexture::RenderTarget);
    ret.depthTexture->setName("createRenderTarget::depthTexture");
    if(!ret.depthTexture->create())
      return renderTargetFailed(ret, "the depth texture");

    if(useDepthResolve)
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
      // Multisample depth attachment used during rendering; resolves into
      // ret.depthTexture at endPass(). Owned via ret.msDepthTexture so it
      // is released alongside the rest of the RT.
      ret.msDepthTexture = state.rhi->newTexture(
          QRhiTexture::D32F, tex->pixelSize(), effectiveSamples,
          QRhiTexture::RenderTarget);
      ret.msDepthTexture->setName("createRenderTarget::msDepthTexture");
      if(!ret.msDepthTexture->create())
      return renderTargetFailed(ret, "the multisample depth texture");

      desc.setDepthTexture(ret.msDepthTexture);
      desc.setDepthResolveTexture(ret.depthTexture);
#endif
    }
    else
    {
      desc.setDepthTexture(ret.depthTexture);
    }
  }
  else if(depth)
  {
    // Reverse-Z project rule: intermediate 3D render targets always use
    // D32F float depth. D24 fixed-point combined with reverse-Z yields
    // strictly worse precision than standard-Z would, so renderbuffer
    // depth is not an option here. Stencil is dropped (no shader in
    // the codebase currently uses it — revisit via D32FS8 if needed).
    ret.depthTexture = state.rhi->newTexture(
        QRhiTexture::D32F, tex->pixelSize(), effectiveSamples,
        QRhiTexture::RenderTarget);
    ret.depthTexture->setName("createRenderTarget::depthTexture (D32F, non-samplable)");
    if(!ret.depthTexture->create())
      return renderTargetFailed(ret, "the depth texture");

    desc.setDepthTexture(ret.depthTexture);
  }

  auto renderTarget = state.rhi->newTextureRenderTarget(desc);
  if(!renderTarget)
    return renderTargetFailed(ret, "the render target object");
  renderTarget->setName("createRenderTarget::renderTarget");

  auto renderPass = renderTarget->newCompatibleRenderPassDescriptor();
  renderPass->setName("createRenderTarget::renderPass");
  if(!renderPass)
    return renderTargetFailed(ret, "the render pass descriptor");

  renderTarget->setRenderPassDescriptor(renderPass);
  if(!renderTarget->create())
    return renderTargetFailed(ret, "the render target");

  ret.renderTarget = renderTarget;
  ret.renderPass = renderPass;
  return ret;
}

static int zeroUploadBytesPerPixel(QRhiTexture::Format f) noexcept
{
  switch(f)
  {
    case QRhiTexture::R8:
    case QRhiTexture::RED_OR_ALPHA8:
      return 1;
    case QRhiTexture::RG8:
    case QRhiTexture::R16:
    case QRhiTexture::R16F:
      return 2;
    case QRhiTexture::RGBA8:
    case QRhiTexture::BGRA8:
    case QRhiTexture::RG16:
    case QRhiTexture::R32F:
    case QRhiTexture::RGB10A2:
      return 4;
    case QRhiTexture::RGBA16F:
      return 8;
    case QRhiTexture::RGBA32F:
      return 16;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    case QRhiTexture::R8SI:
    case QRhiTexture::R8UI:
      return 1;
    case QRhiTexture::R32SI:
    case QRhiTexture::R32UI:
      return 4;
    case QRhiTexture::RG32SI:
    case QRhiTexture::RG32UI:
      return 8;
    case QRhiTexture::RGBA32SI:
    case QRhiTexture::RGBA32UI:
      return 16;
#endif
    default:
      return 0;
  }
}

namespace
{
// Edge of the zeroed tile that zeroTexture copies over a texture: the staging
// a clear costs is one tile (1 MiB at 16 bytes per pixel), whatever the size
// of the texture.
constexpr int zeroTileEdge = 256;

struct ZeroTile
{
  QRhiTexture* texture{};
  QByteArray bytes;
};

// One tile per format and QRhi, released with the QRhi.
QMutex zeroTilesMutex;
ossia::hash_map<QRhi*, ossia::hash_map<int, ZeroTile>> zeroTiles;

const ZeroTile* zeroTileFor(QRhi& rhi, QRhiTexture::Format format, int bpp)
{
  QMutexLocker lock{&zeroTilesMutex};
  auto [perRhi, firstUse] = zeroTiles.try_emplace(&rhi);
  if(firstUse)
  {
    rhi.addCleanupCallback([](QRhi* r) {
      QMutexLocker lock{&zeroTilesMutex};
      if(auto it = zeroTiles.find(r); it != zeroTiles.end())
      {
        for(auto& [fmt, tile] : it->second)
          delete tile.texture;
        zeroTiles.erase(it);
      }
    });
  }

  auto& tiles = perRhi->second;
  if(auto it = tiles.find((int)format); it != tiles.end())
    return it->second.texture ? &it->second : nullptr;

  auto& tile = tiles[(int)format];
  auto* t = rhi.newTexture(
      format, QSize(zeroTileEdge, zeroTileEdge), 1, QRhiTexture::UsedAsTransferSource);
  t->setName("zeroTexture::tile");
  if(!t->create())
  {
    delete t;
    return nullptr;
  }
  tile.texture = t;
  tile.bytes = QByteArray(qsizetype(zeroTileEdge) * zeroTileEdge * bpp, 0);
  return &tile;
}

int zeroLayerCount(const QRhiTexture& tex, int level) noexcept
{
  const auto flags = tex.flags();
  if(flags.testFlag(QRhiTexture::CubeMap))
    return 6;
  if(flags.testFlag(QRhiTexture::TextureArray))
    return std::max(1, tex.arraySize());
  // A 3D texture is addressed one depth slice at a time, its index as the layer.
  if(flags.testFlag(QRhiTexture::ThreeDimensional))
    return std::max(1, tex.depth() >> level);
  return 1;
}
}

bool zeroTexture(QRhi& rhi, QRhiResourceUpdateBatch& res, QRhiTexture& tex)
{
  const int bpp = zeroUploadBytesPerPixel(tex.format());
  const QSize size = tex.pixelSize();
  if(bpp == 0 || size.isEmpty())
    return false;

  const int levels
      = tex.flags().testFlag(QRhiTexture::MipMapped) ? rhi.mipLevelsForSize(size) : 1;

  if(auto* tile = zeroTileFor(rhi, tex.format(), bpp))
  {
    // The tile is zeroed again in this batch, so that the copies below never
    // depend on another batch having been submitted first.
    QRhiTextureSubresourceUploadDescription zeros(tile->bytes);
    zeros.setSourceSize(QSize(zeroTileEdge, zeroTileEdge));
    res.uploadTexture(
        tile->texture, QRhiTextureUploadDescription(QRhiTextureUploadEntry(0, 0, zeros)));

    for(int level = 0; level < levels; ++level)
    {
      const QSize sz = rhi.sizeForMipLevel(level, size);
      const int layers = zeroLayerCount(tex, level);
      for(int layer = 0; layer < layers; ++layer)
      {
        for(int y = 0; y < sz.height(); y += zeroTileEdge)
        {
          for(int x = 0; x < sz.width(); x += zeroTileEdge)
          {
            QRhiTextureCopyDescription desc;
            desc.setPixelSize(QSize(
                std::min(zeroTileEdge, sz.width() - x),
                std::min(zeroTileEdge, sz.height() - y)));
            desc.setDestinationLevel(level);
            desc.setDestinationLayer(layer);
            desc.setDestinationTopLeft(QPoint(x, y));
            res.copyTexture(&tex, tile->texture, desc);
          }
        }
      }
    }
    return true;
  }

  // No tile for this format: upload zeros to every subresource.
  QVarLengthArray<QRhiTextureUploadEntry, 16> entries;
  for(int level = 0; level < levels; ++level)
  {
    const QSize sz = rhi.sizeForMipLevel(level, size);
    // One zero buffer per level, shared by every layer through QByteArray's
    // implicit sharing.
    QRhiTextureSubresourceUploadDescription desc(
        QByteArray(qsizetype(sz.width()) * sz.height() * bpp, 0));
    desc.setSourceSize(sz);
    const int count = zeroLayerCount(tex, level);
    for(int layer = 0; layer < count; ++layer)
      entries.append(QRhiTextureUploadEntry(layer, level, desc));
  }

  QRhiTextureUploadDescription upload;
  upload.setEntries(entries.cbegin(), entries.cend());
  res.uploadTexture(&tex, upload);
  return true;
}

TextureRenderTarget createRenderTarget(
    const RenderState& state, QRhiTexture::Format fmt, QSize sz, int samples, bool depth,
    bool samplableDepth, QRhiTexture::Flags flags)
{
  // Mip levels are opt-in through `flags`: nothing in the graph runs
  // generateMips() on the render targets allocated here, so any mip beyond
  // level 0 would stay uninitialized for the lifetime of the texture while
  // still being covered by the SRV every sampler binds.
  auto texture = state.rhi->newTexture(
      fmt, sz, 1,
      QRhiTexture::RenderTarget | QRhiTexture::UsedWithLoadStore
          | QRhiTexture::UsedAsTransferSource | flags);
  texture->setName("createRenderTarget::texture");
  if(!texture->create())
  {
    // This overload owns nothing but the texture it just tried to allocate.
    qWarning() << "createRenderTarget: the backend would not create the color"
               << "texture - this render target is unavailable";
    texture->deleteLater();
    return {};
  }
  auto ret = createRenderTarget(state, texture, samples, depth, samplableDepth);
  if(!ret)
  {
    // The overload above leaves `tex` alone when the backend refuses one of the
    // attachments it has to build around it, because there `tex` is the
    // caller's. Here the caller is this function: the texture was allocated two
    // statements ago and nothing else has a pointer to it, so dropping the
    // empty result on the floor would strand a live VkImage on the QRhi. It
    // survives until vmaDestroyAllocator finds the block still occupied and
    // aborts the process from inside ~QRhi.
    texture->deleteLater();
  }
  return ret;
}

TextureRenderTarget createRenderTarget(
    const RenderState& state,
    std::span<QRhiTexture* const> colorTextures,
    QRhiTexture* depthTex,
    int samples)
{
  TextureRenderTarget ret;
  SCORE_ASSERT(!colorTextures.empty());

  ret.texture = colorTextures[0];
  for(std::size_t i = 1; i < colorTextures.size(); i++)
    ret.additionalColorTextures.push_back(colorTextures[i]);
  if(depthTex)
    samples = samplesWithTextures(state, samples, "createRenderTarget(MRT)");

  // depthTex is the single-sample resolve target supplied by the caller; if
  // MSAA is requested we need depth-resolve support to keep both. Without it
  // (e.g. D3D11/12) all attachments must share a sample count, so degrade
  // this RT to samples=1 — see the matching comment in the non-MRT overload.
  int effectiveSamples = samples;
  bool useDepthResolve = false;
  if(depthTex && samples > 1)
  {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    useDepthResolve = state.rhi->isFeatureSupported(QRhi::ResolveDepthStencil);
#endif
    if(!useDepthResolve)
    {
      qWarning() << "createRenderTarget(MRT): samplable depth + samples=" << samples
                 << "but QRhi::ResolveDepthStencil is unsupported on this backend"
                 << "— degrading this RT to samples=1.";
      effectiveSamples = 1;
    }
  }

  QList<QRhiColorAttachment> attachments;
  for(auto* tex : colorTextures)
  {
    if(effectiveSamples == 1)
    {
      attachments.append(QRhiColorAttachment(tex));
    }
    else
    {
      auto* rb = state.rhi->newRenderBuffer(
          QRhiRenderBuffer::Color, tex->pixelSize(), effectiveSamples, {}, tex->format());
      rb->setName("createRenderTarget::MRT::colorRB");
      // Record the MSAA attachments on the RT: sampleCount() reads
      // colorRenderBuffer first, and every attachment has to be released.
      if(!ret.colorRenderBuffer)
        ret.colorRenderBuffer = rb;
      else
        ret.additionalColorRenderBuffers.push_back(rb);
      if(!rb->create())
        return renderTargetFailed(ret, "an MRT color buffer");

      QRhiColorAttachment att(rb);
      att.setResolveTexture(tex);
      attachments.append(att);
    }
  }

  QRhiTextureRenderTargetDescription desc;
  desc.setColorAttachments(attachments.begin(), attachments.end());

  if(depthTex)
  {
    ret.depthTexture = depthTex;
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    if(useDepthResolve)
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
      // Multisample depth attachment used during rendering, resolves into
      // the caller-supplied depthTex on endPass(). We own msDepthTexture.
      ret.msDepthTexture = state.rhi->newTexture(
          QRhiTexture::D32F, depthTex->pixelSize(), effectiveSamples,
          QRhiTexture::RenderTarget);
      ret.msDepthTexture->setName("createRenderTarget::MRT::msDepthTexture");
      if(!ret.msDepthTexture->create())
      return renderTargetFailed(ret, "the multisample depth texture");

      desc.setDepthTexture(ret.msDepthTexture);
      desc.setDepthResolveTexture(depthTex);
#endif
    }
    else
    {
      desc.setDepthTexture(depthTex);
    }
#else
    // Qt < 6.6 doesn't support sampleable depth textures in render targets;
    // fall back to a depth renderbuffer (depth won't be sampleable)
    ret.depthRenderBuffer = state.rhi->newRenderBuffer(
        QRhiRenderBuffer::DepthStencil, colorTextures[0]->pixelSize(), effectiveSamples, {},
        QRhiTexture::D32F);
    ret.depthRenderBuffer->setName("createRenderTarget::MRT::depthRB_fallback");
    if(!ret.depthRenderBuffer->create())
      return renderTargetFailed(ret, "the depth buffer");
    desc.setDepthStencilBuffer(ret.depthRenderBuffer);
#endif
  }

  auto renderTarget = state.rhi->newTextureRenderTarget(desc);
  renderTarget->setName("createRenderTarget::MRT::renderTarget");
  if(!renderTarget)
    return renderTargetFailed(ret, "the render target object");

  auto renderPass = renderTarget->newCompatibleRenderPassDescriptor();
  renderPass->setName("createRenderTarget::MRT::renderPass");
  if(!renderPass)
    return renderTargetFailed(ret, "the render pass descriptor");

  renderTarget->setRenderPassDescriptor(renderPass);
  if(!renderTarget->create())
    return renderTargetFailed(ret, "the render target");

  ret.renderTarget = renderTarget;
  ret.renderPass = renderPass;
  return ret;
}

// The reinterpret_cast<QRhiShaderResourceBinding::Data*> below, and in
// replaceSampler / replaceTexture, exists because QRhiShaderResourceBinding
// keeps its payload in a private nested ::Data whose only public accessor is
// the const data(). Rebinding in place relies on the class being a thin wrapper
// whose only data member is that struct -- stable across Qt 6.4..dev, but not a
// guaranteed ABI. Revisit if QRhi ever exposes a public mutator.
void replaceBuffer(
    std::vector<QRhiShaderResourceBinding>& tmp, int binding, QRhiBuffer* newBuffer)
{
  // const auto bufType = newBuffer->resourceType();
  for(QRhiShaderResourceBinding& b : tmp)
  {
    auto d = reinterpret_cast<QRhiShaderResourceBinding::Data*>(&b);
    if(d->binding == binding)
    {
      switch(d->type)
      {
        case QRhiShaderResourceBinding::Type::UniformBuffer:
          d->u.ubuf.buf = newBuffer;
          break;
        case QRhiShaderResourceBinding::Type::BufferLoad:
        case QRhiShaderResourceBinding::Type::BufferStore:
        case QRhiShaderResourceBinding::Type::BufferLoadStore:
          d->u.sbuf.buf = newBuffer;
          break;
        default:
          break;
      }
    }
  }
}

BufferRange bindableRange(
    const QRhiBuffer* buf, int64_t offset, int64_t size, const char* who,
    bool uniform) noexcept
{
  const int64_t capacity = buf ? (int64_t)buf->size() : 0;
  if(!buf || offset < 0 || offset >= capacity)
    return {};
  // At the start: a storage block gets the published bytes, so that its
  // .length() is the producer's count rather than the buffer's capacity. A
  // uniform block has no length: it keeps the whole buffer, so that it never
  // misses bytes its producer uploaded beyond a published extent that lags
  // (the Scene Preprocessor's camera extent follows the camera count a frame
  // after the cameras themselves).
  if(offset == 0)
    return !uniform && size > 0 && size < capacity ? BufferRange{0, quint32(size)}
                                                    : BufferRange{};
  // blockRefusal refuses an offset the device cannot bind at, so a refused
  // buffer never reaches here; this is the safety net, warned once per buffer.
  QRhi* const bufRhi = resourceRhi(*buf);
  const int64_t alignment = bufRhi ? bufferOffsetAlignment(*bufRhi, uniform) : 256;
  if(offset % alignment != 0)
  {
    static std::unordered_set<std::size_t> warned;
    std::size_t key = std::hash<quint64>{}(buf->globalResourceId());
    ossia::hash_combine(key, offset);
    if(warned.insert(key).second)
      qWarning().nospace()
          << "score.gfx: " << who << " (" << buf->name()
          << ") is published at byte offset " << offset << ", not a multiple of the "
          << alignment
          << "-byte offset alignment; the whole buffer is bound from byte 0, so the "
             "shader sees the published data "
          << offset << " bytes in";
    return {};
  }
  const int64_t avail = capacity - offset;
  return {quint32(offset), quint32(size > 0 ? std::min(size, avail) : avail)};
}

QString blockRefusal(
    const QRhiBuffer* buf, bool uniform, int64_t offset, int64_t range,
    int64_t declared)
{
  if(!buf)
    return {};
  const auto usage = buf->usage();
  if(uniform && !usage.testFlag(QRhiBuffer::UniformBuffer))
    return QStringLiteral(
        "is declared uniform but the producer publishes a buffer without "
        "UniformBuffer usage; the block keeps its zero-filled placeholder. Declare "
        "it as storage, or have the producer publish a uniform buffer.");
  if(!uniform && !usage.testFlag(QRhiBuffer::StorageBuffer))
    return QStringLiteral(
        "is declared storage but the producer publishes a buffer without "
        "StorageBuffer usage; the block keeps its zero-filled placeholder. Declare "
        "it as uniform, or have the producer publish a storage buffer.");
  if(QRhi* const bufRhi = resourceRhi(*buf); offset > 0 && bufRhi)
  {
    const int64_t alignment = bufferOffsetAlignment(*bufRhi, uniform);
    if(offset % alignment != 0)
      return QStringLiteral(
                 "is published at byte offset %1, which this device cannot bind a "
                 "buffer at (offsets are multiples of %2 bytes); the block keeps its "
                 "zero-filled placeholder. Have the producer publish at an aligned "
                 "offset.")
          .arg(offset)
          .arg(alignment);
  }
  if(uniform && declared > 0)
  {
    const int64_t avail
        = range > 0 ? range : std::max<int64_t>(0, (int64_t)buf->size() - offset);
    if(avail < declared)
      return QStringLiteral(
                 "receives %1 bytes, smaller than the %2-byte block the shader "
                 "declares; the block keeps its zero-filled placeholder.")
          .arg(avail)
          .arg(declared);
  }
  return {};
}

void replaceBuffer(
    std::vector<QRhiShaderResourceBinding>& tmp, int binding, QRhiBuffer* newBuffer,
    BufferRange range)
{
  for(QRhiShaderResourceBinding& b : tmp)
  {
    auto d = reinterpret_cast<QRhiShaderResourceBinding::Data*>(&b);
    if(d->binding != binding)
      continue;
    switch(d->type)
    {
      case QRhiShaderResourceBinding::Type::UniformBuffer:
        d->u.ubuf.buf = newBuffer;
        d->u.ubuf.offset = range.offset;
        d->u.ubuf.maybeSize = range.size;
        break;
      case QRhiShaderResourceBinding::Type::BufferLoad:
      case QRhiShaderResourceBinding::Type::BufferStore:
      case QRhiShaderResourceBinding::Type::BufferLoadStore:
        d->u.sbuf.buf = newBuffer;
        d->u.sbuf.offset = range.offset;
        d->u.sbuf.maybeSize = range.size;
        break;
      default:
        break;
    }
  }
}

void replaceBuffer(
    QRhiShaderResourceBindings& srb, int binding, QRhiBuffer* newBuffer, BufferRange range)
{
  std::vector<QRhiShaderResourceBinding> tmp;
  tmp.assign(srb.cbeginBindings(), srb.cendBindings());
  replaceBuffer(tmp, binding, newBuffer, range);
  srb.setBindings(tmp.begin(), tmp.end());
  srb.updateResources();
}

void replaceSampler(
    std::vector<QRhiShaderResourceBinding>& tmp, int binding, QRhiSampler* newSampler)
{
  for(QRhiShaderResourceBinding& b : tmp)
  {
    auto d = reinterpret_cast<QRhiShaderResourceBinding::Data*>(&b);
    if(d->binding == binding)
    {
      if(d->type == QRhiShaderResourceBinding::Type::SampledTexture)
      {
        d->u.stex.texSamplers[0].sampler = newSampler;
      }
    }
  }
}

void replaceTexture(
    std::vector<QRhiShaderResourceBinding>& tmp, int binding, QRhiTexture* newTexture)
{
  // Writing a null texture into a sampledTexture / ImageLoad binding crashes the
  // next vkUpdateDescriptorSets. A caller that wants to detach should pass a
  // RenderList empty-fallback matching the sampler's kind; reaching here with
  // null leaves the existing binding in place.
  if(!newTexture)
    return;
  for(QRhiShaderResourceBinding& b : tmp)
  {
    auto d = reinterpret_cast<QRhiShaderResourceBinding::Data*>(&b);
    if(d->binding == binding)
    {
      switch(d->type)
      {
        case QRhiShaderResourceBinding::Type::SampledTexture:
          d->u.stex.texSamplers[0].tex = newTexture;
          break;
        case QRhiShaderResourceBinding::Type::ImageLoad:
        case QRhiShaderResourceBinding::Type::ImageStore:
        case QRhiShaderResourceBinding::Type::ImageLoadStore:
          d->u.simage.tex = newTexture;
          break;
        default:
          break;
      }
    }
  }
}

void replaceTextureElement(
    std::vector<QRhiShaderResourceBinding>& tmp, int binding, int element,
    QRhiTexture* newTexture)
{
  if(!newTexture || element < 0)
    return;
  for(QRhiShaderResourceBinding& b : tmp)
  {
    auto d = reinterpret_cast<QRhiShaderResourceBinding::Data*>(&b);
    if(d->binding != binding)
      continue;
    switch(d->type)
    {
      case QRhiShaderResourceBinding::Type::SampledTexture:
      case QRhiShaderResourceBinding::Type::Texture:
        if(element < d->u.stex.count)
          d->u.stex.texSamplers[element].tex = newTexture;
        break;
      default:
        break;
    }
  }
}

void replaceTextureElement(
    QRhiShaderResourceBindings& srb, int binding, int element,
    QRhiTexture* newTexture)
{
  std::vector<QRhiShaderResourceBinding> tmp;
  tmp.assign(srb.cbeginBindings(), srb.cendBindings());

  replaceTextureElement(tmp, binding, element, newTexture);

  srb.setBindings(tmp.begin(), tmp.end());
  srb.updateResources();
}

// The replace*() overloads only rewrite the resources inside an existing layout
// -- a buffer, texture or sampler pointer in the same binding slot -- which is
// exactly QRhi's updateResources() fast path: reuse the native descriptor set
// layout and pool slot, bump the generation, rewrite only the changed
// descriptors. destroy()+create() would free the pool slot on every live edit.
// All five backends implement the virtual.
void replaceBuffer(QRhiShaderResourceBindings& srb, int binding, QRhiBuffer* newBuffer)
{
  std::vector<QRhiShaderResourceBinding> tmp;
  tmp.assign(srb.cbeginBindings(), srb.cendBindings());

  replaceBuffer(tmp, binding, newBuffer);

  srb.setBindings(tmp.begin(), tmp.end());
  srb.updateResources();
}

void replaceSampler(
    QRhiShaderResourceBindings& srb, int binding, QRhiSampler* newSampler)
{
  std::vector<QRhiShaderResourceBinding> tmp;
  tmp.assign(srb.cbeginBindings(), srb.cendBindings());

  replaceSampler(tmp, binding, newSampler);

  srb.setBindings(tmp.begin(), tmp.end());
  srb.updateResources();
}

void replaceTexture(
    QRhiShaderResourceBindings& srb, int binding, QRhiTexture* newTexture)
{
  std::vector<QRhiShaderResourceBinding> tmp;
  tmp.assign(srb.cbeginBindings(), srb.cendBindings());

  replaceTexture(tmp, binding, newTexture);

  srb.setBindings(tmp.begin(), tmp.end());
  srb.updateResources();
}

void replaceSampler(
    QRhiShaderResourceBindings& srb, QRhiSampler* oldSampler, QRhiSampler* newSampler)
{
  std::vector<QRhiShaderResourceBinding> tmp;
  tmp.assign(srb.cbeginBindings(), srb.cendBindings());
  for(QRhiShaderResourceBinding& b : tmp)
  {
    auto d = reinterpret_cast<QRhiShaderResourceBinding::Data*>(&b);
    if(d->type == QRhiShaderResourceBinding::Type::SampledTexture)
    {
      SCORE_ASSERT(d->u.stex.count >= 1);
      if(d->u.stex.texSamplers[0].sampler == oldSampler)
      {
        d->u.stex.texSamplers[0].sampler = newSampler;
      }
    }
  }

  srb.setBindings(tmp.begin(), tmp.end());
  srb.updateResources();
}

void replaceSamplerAndTexture(
    QRhiShaderResourceBindings& srb, QRhiSampler* oldSampler, QRhiSampler* newSampler,
    QRhiTexture* newTexture)
{
  std::vector<QRhiShaderResourceBinding> tmp;
  tmp.assign(srb.cbeginBindings(), srb.cendBindings());
  for(QRhiShaderResourceBinding& b : tmp)
  {
    auto d = reinterpret_cast<QRhiShaderResourceBinding::Data*>(&b);
    if(d->type == QRhiShaderResourceBinding::Type::SampledTexture)
    {
      SCORE_ASSERT(d->u.stex.count >= 1);
      if(d->u.stex.texSamplers[0].sampler == oldSampler)
      {
        d->u.stex.texSamplers[0].sampler = newSampler;
        d->u.stex.texSamplers[0].tex = newTexture;
      }
    }
  }

  srb.setBindings(tmp.begin(), tmp.end());
  srb.updateResources();
}

void replaceTexture(
    QRhiShaderResourceBindings& srb, QRhiSampler* sampler, QRhiTexture* newTexture)
{
  // Defensive null-guard: see the other replaceTexture overload. Null
  // leaves the current binding intact so subsequent setShaderResources
  // calls don't hit vkUpdateDescriptorSets with VK_NULL_HANDLE.
  if(!newTexture)
    return;
  std::vector<QRhiShaderResourceBinding> tmp;
  tmp.assign(srb.cbeginBindings(), srb.cendBindings());
  int matches = 0;
  for(QRhiShaderResourceBinding& b : tmp)
  {
    auto d = reinterpret_cast<QRhiShaderResourceBinding::Data*>(&b);
    if(d->type == QRhiShaderResourceBinding::Type::SampledTexture)
    {
      SCORE_ASSERT(d->u.stex.count >= 1);
      if(d->u.stex.texSamplers[0].sampler == sampler)
      {
        d->u.stex.texSamplers[0].tex = newTexture;
        matches++;
      }
    }
  }
  if(matches == 0)
    return;

  srb.setBindings(tmp.begin(), tmp.end());
  srb.updateResources();
}

void replaceTexture(
    QRhiShaderResourceBindings& srb, QRhiTexture* old_tex, QRhiTexture* new_tex)
{
  QVarLengthArray<QRhiShaderResourceBinding> bindings;
  for(auto it = srb.cbeginBindings(); it != srb.cendBindings(); ++it)
  {
    bindings.push_back(*it);

    auto& binding = bindings.back();

    auto& d = *reinterpret_cast<QRhiShaderResourceBinding::Data*>(&binding);
    if(d.type == QRhiShaderResourceBinding::SampledTexture)
    {
      if(d.u.stex.texSamplers[0].tex == old_tex)
      {
        d.u.stex.texSamplers[0].tex = new_tex;
      }
    }
  }
  srb.setBindings(bindings.begin(), bindings.end());
  srb.updateResources();
}

// Unified geometry-attribute lookup, used by raw raster and CSF alike. Matches
// the request (name plus optional semantic key) to an upstream
// ossia::geometry::attribute in three stages:
//
//   1. resolve `semantic_key`, defaulting to `name`, through name_to_semantic
//      and look that semantic up on the geometry; a key that is no known
//      semantic (other than "custom") names the custom attribute to find
//   2. fall back to a custom-attribute lookup by `name`
//   3. match on display_name, so { NAME: "position", SEMANTIC: "custom" }
//      still binds to the real position attribute when only that exists
const ossia::geometry::attribute* findGeometryAttribute(
    const ossia::geometry& geom, std::string_view name, std::string_view semantic_key)
{
  if(semantic_key.empty())
    semantic_key = name;
  const auto sem = ossia::name_to_semantic(semantic_key);

  const ossia::geometry::attribute* match = nullptr;
  if(sem != ossia::attribute_semantic::custom)
    match = geom.find(sem);
  else if(semantic_key != name && semantic_key != "custom")
    match = geom.find(semantic_key);
  if(!match)
    match = geom.find(name);
  if(!match)
  {
    for(const auto& a : geom.attributes)
    {
      if(ossia::geometry::display_name(a) == name)
      {
        match = &a;
        break;
      }
    }
  }
  return match;
}


namespace
{

// Convert the parser's attribute_type enumerator to the lowercase GLSL
// type name the VertexFallbackDefaults resolver expects. Only the
// fallback-eligible float and integer scalar / vector entries map to a
// non-empty string; everything else (mat*, bool, sampler / image types)
// returns empty, which the caller treats as "REQUIRED:false on
// unsupported type" and fails pipeline-build.
std::string_view declTypeFromAttributeType(isf::attribute_type t) noexcept
{
  switch(t)
  {
    case isf::attribute_type::Float: return "float";
    case isf::attribute_type::Vec2:  return "vec2";
    case isf::attribute_type::Vec3:  return "vec3";
    case isf::attribute_type::Vec4:  return "vec4";
    case isf::attribute_type::Int:   return "int";
    case isf::attribute_type::Int2:  return "ivec2";
    case isf::attribute_type::Int3:  return "ivec3";
    case isf::attribute_type::Int4:  return "ivec4";
    case isf::attribute_type::Uint:  return "uint";
    case isf::attribute_type::Uint2: return "uvec2";
    case isf::attribute_type::Uint3: return "uvec3";
    case isf::attribute_type::Uint4: return "uvec4";
    default: return {};
  }
}

// The one vertex-input resolver behind both public overloads. `desc` carries
// the explicit SEMANTIC overrides and the "REQUIRED": false opt-ins;
// `rhi`/`pool`/`batch` carry the context a fallback buffer needs. The strict
// callers pass none of them, which leaves every input required, so the pool
// is never reached.
bool remapVertexInputs(
    QRhiGraphicsPipeline& pip, const QShader& vertexShader,
    const ossia::geometry& geom, const isf::descriptor* desc, QRhi* rhi,
    VertexFallbackPool* pool, QRhiResourceUpdateBatch* batch,
    FallbackBindingPlan& outPlan)
{
  outPlan.clear();

  // A shader that reads no attribute (gl_VertexIndex only) consumes none of
  // the mesh's streams. Leaving them in the layout makes the draw bind every
  // one of them: on Metal they then sit past the shader's buffers in the
  // 31-slot table and can overflow it.
  const auto& shader_inputs = vertexShader.description().inputVariables();
  if(shader_inputs.empty())
  {
    outPlan.compacted = true;
    pip.setVertexInputLayout({});
    return true;
  }

  // Shader reflection order is driver-dependent; we don't rely on it
  // matching descriptor declaration order.
  ossia::small_flat_map<std::string_view, const isf::vertex_input*, 16> descByName;
  if(desc)
    for(const auto& vi : desc->vertex_inputs)
      descByName[vi.name] = &vi;

  // The bindings the pipeline already has are the mesh's: one per stream
  // the upstream geometry publishes, whether or not this shader reads it.
  // We keep only the ones an attribute lands on, in first-use order, and
  // append the fallback bindings after them -- see FallbackBindingPlan
  // for why the count matters.
  QVarLengthArray<QRhiVertexInputBinding> meshBindings;
  {
    const auto& prev = pip.vertexInputLayout();
    for(auto it = prev.cbeginBindings(); it != prev.cendBindings(); ++it)
      meshBindings.append(*it);
  }
  const int meshBindingCount = meshBindings.size();

  // Attributes are collected against the ORIGINAL mesh binding indices
  // and renumbered once the consumed set is known; a fallback attribute
  // is the one whose `fallbackOfAttr` entry is not -1.
  QVarLengthArray<QRhiVertexInputAttribute> remappedAttrs;
  QVarLengthArray<int> attrMeshBinding;
  QVarLengthArray<int> fallbackOfAttr;
  QVarLengthArray<QRhiVertexInputBinding> fallbackBindings;
  const auto appendAttr
      = [&](int mesh_binding, int fallback_index, QRhiVertexInputAttribute a) {
    remappedAttrs.append(a);
    attrMeshBinding.append(mesh_binding);
    fallbackOfAttr.append(fallback_index);
  };

  for(const auto& shader_var : shader_inputs)
  {
    const std::string_view var_name(
        shader_var.name.constData(), shader_var.name.size());

    // SEMANTIC field wins when the descriptor sets one, else NAME is the key.
    std::string_view sem_key = var_name;
    auto descIt = descByName.find(var_name);
    const isf::vertex_input* descEntry
        = (descIt != descByName.end()) ? descIt->second : nullptr;
    if(descEntry && !descEntry->semantic.empty())
      sem_key = descEntry->semantic;

    if(const auto* match = findGeometryAttribute(geom, var_name, sem_key))
    {
      // An attribute pointing past the layout the mesh actually prepared
      // has no stream to read: the pipeline is refused.
      if(!(match->binding >= 0 && match->binding < meshBindingCount))
      {
        qDebug() << "remapPipelineVertexInputs: VERTEX_INPUT '"
                 << QString::fromUtf8(var_name.data(), (int)var_name.size())
                 << "' matched geometry binding" << match->binding
                 << "which is outside the pipeline's" << meshBindingCount
                 << "mesh bindings";
        return false;
      }
      // A bool, matrix or struct element has no vertex format: casting the
      // enum would hand QRhi an unrelated format (C42). Nor have the raw 8-bit
      // and 64-bit columns of a primitive cloud.
      using GA = ossia::geometry::attribute;
      if(match->format == GA::ubyte1 || match->format == GA::sbyte1
         || match->format == GA::double1)
      {
        qWarning().noquote()
            << "score.gfx: VERTEX_INPUT"
            << QString::fromUtf8(var_name.data(), (int)var_name.size())
            << "matches an unnormalised 8-bit or a 64-bit column, which has no "
               "vertex format; read it in a compute shader (COLUMNS)";
        return false;
      }
      if(match->format == ossia::geometry::attribute::user_struct)
      {
        qWarning().noquote()
            << "score.gfx: VERTEX_INPUT"
            << QString::fromUtf8(var_name.data(), (int)var_name.size())
            << "matches an attribute of type"
            << QString::fromStdString(
                   match->user_type_name.empty() ? std::string("(unnamed)")
                                                 : match->user_type_name)
            << "which has no vertex format; read it in a compute shader and "
               "publish scalars or vectors for the raster";
        return false;
      }

      appendAttr(
          match->binding, -1,
          QRhiVertexInputAttribute(
              match->binding, shader_var.location,
              static_cast<QRhiVertexInputAttribute::Format>(match->format),
              match->byte_offset));
      continue;
    }

    // Miss. Strict mode (no descriptor entry or REQUIRED=true) fails.
    if(!descEntry || descEntry->required)
    {
      qDebug() << "remapPipelineVertexInputs: required VERTEX_INPUT '"
               << QString::fromUtf8(var_name.data(), (int)var_name.size())
               << "' has no matching attribute on upstream geometry";
      return false;
    }

    // Only the fallback-aware overload declares opt-ins, so it is the only
    // one that can get here, and it always brings the pool along.
    SCORE_ASSERT(rhi && pool && batch);

    // Optional path — synthesise a fallback buffer. Two failure modes
    // still reject the pipeline build:
    //   - declared GLSL TYPE is unsupported (mat4 / integer / sampler)
    //   - the semantic has no whitelist neutral AND the shader did not
    //     supply DEFAULT in its JSON header
    const std::string_view decl_type = declTypeFromAttributeType(descEntry->type);
    if(decl_type.empty())
    {
      qDebug() << "remapPipelineVertexInputs: optional VERTEX_INPUT '"
               << QString::fromUtf8(var_name.data(), (int)var_name.size())
               << "' uses a type (mat4 / bool / sampler) that has no"
                  " fallback; bind a real"
                  " attribute or declare it REQUIRED: true";
      return false;
    }

    const auto sem = ossia::name_to_semantic(sem_key);
    auto spec = resolveVertexFallback(sem, decl_type, descEntry->default_val);
    if(!spec)
    {
      qDebug() << "remapPipelineVertexInputs: optional VERTEX_INPUT '"
               << QString::fromUtf8(var_name.data(), (int)var_name.size())
               << "' (semantic '"
               << QString::fromUtf8(sem_key.data(), (int)sem_key.size())
               << "') has no whitelist default and no explicit DEFAULT"
                  " was provided in the JSON header";
      return false;
    }

    const auto fallbackEntry = pool->acquire(*rhi, *batch, *spec);
    if(!fallbackEntry.buffer)
    {
      qDebug() << "remapPipelineVertexInputs: failed to allocate fallback"
                  " buffer for VERTEX_INPUT '"
               << QString::fromUtf8(var_name.data(), (int)var_name.size())
               << "'";
      return false;
    }

    // Append a PerInstance step_rate=1 binding to the layout, pointing
    // at a fresh binding index. Semantically: "one instance's worth of
    // this attribute is packed into a single-element buffer, broadcast
    // to every vertex and every instance of the draw". The index is
    // assigned below, once the surviving mesh bindings are counted.
    const int fallback_index = fallbackBindings.size();
    fallbackBindings.append(QRhiVertexInputBinding(
        fallbackEntry.stride,
        QRhiVertexInputBinding::PerInstance,
        /*stepRate=*/1));

    appendAttr(
        -1, fallback_index,
        QRhiVertexInputAttribute(
            0, shader_var.location,
            static_cast<QRhiVertexInputAttribute::Format>(fallbackEntry.format),
            /*offset=*/0));

    outPlan.slots.push_back(
        FallbackBindingPlan::Slot{
            .binding_index = -1, .buffer = fallbackEntry.buffer});
  }

  // Renumber. `keep[old]` is the new index of a surviving mesh binding,
  // -1 for the ones no attribute touched; first-use order keeps the
  // relative order of the streams the shader does read.
  QVarLengthArray<int> keep(meshBindingCount);
  std::fill(keep.begin(), keep.end(), -1);
  for(const auto old : attrMeshBinding)
  {
    if(old >= 0 && old < meshBindingCount && keep[old] < 0)
    {
      keep[old] = (int)outPlan.mesh_bindings.size();
      outPlan.mesh_bindings.push_back(old);
    }
  }
  outPlan.compacted = true;

  QVarLengthArray<QRhiVertexInputBinding> bindings;
  for(const auto old : outPlan.mesh_bindings)
    bindings.append(meshBindings[old]);
  const int firstFallbackBinding = bindings.size();
  for(const auto& fb : fallbackBindings)
    bindings.append(fb);

  for(int i = 0; i < remappedAttrs.size(); ++i)
  {
    const int old = attrMeshBinding[i];
    const int binding
        = fallbackOfAttr[i] >= 0
              ? firstFallbackBinding + fallbackOfAttr[i]
              : ((old >= 0 && old < meshBindingCount && keep[old] >= 0) ? keep[old]
                                                                        : 0);
    remappedAttrs[i] = QRhiVertexInputAttribute(
        binding, remappedAttrs[i].location(), remappedAttrs[i].format(),
        remappedAttrs[i].offset());
  }
  for(std::size_t i = 0; i < outPlan.slots.size(); ++i)
    outPlan.slots[i].binding_index = firstFallbackBinding + (int)i;

  // Qt's D3D11 command buffer records at most
  // QD3D11CommandBuffer::MAX_VERTEX_BUFFER_BINDING_COUNT == 8 vertex
  // buffers per setVertexInput (qrhid3d11.cpp, "Too many vertex buffer
  // bindings"): past that it warns and DROPS the tail, so the attributes
  // on those bindings read zero and the draw is quietly wrong. D3D11
  // itself allows 32; the cap is Qt's. Nothing here can raise it, so say
  // which shader wanted what, once per pipeline build.
  const QRhi* backendRhi = rhi;
  if(backendRhi && backendRhi->backend() == QRhi::D3D11 && bindings.size() > 8)
  {
    // Name the attributes that land past binding 7, not merely the shader's
    // whole input list: those are the ones whose buffer is never recorded,
    // and reading an unbound D3D11 vertex slot yields zeroes rather than an
    // error. Binding order here is first-use order over the shader's input
    // variables, so which input falls off is a property of the reflection
    // order, not of the geometry's own stream order.
    QStringList dropped;
    for(int i = 0; i < remappedAttrs.size(); ++i)
      if(remappedAttrs[i].binding() >= 8)
        dropped << QString::fromUtf8(shader_inputs[i].name);
    qWarning() << "remapPipelineVertexInputs: this shader needs"
               << bindings.size()
               << "vertex bindings; Qt's D3D11 backend records only 8 and will"
                  " drop the rest. Reading zeroes:"
               << dropped.join(", ");
  }

  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings(bindings.begin(), bindings.end());
  inputLayout.setAttributes(remappedAttrs.begin(), remappedAttrs.end());
  warnOrphanVertexBindings(inputLayout, "remapPipelineVertexInputs");
  pip.setVertexInputLayout(inputLayout);
  return true;
}

} // namespace

bool remapPipelineVertexInputs(
    QRhiGraphicsPipeline& pip, const QShader& vertexShader,
    const ossia::geometry& geom, FallbackBindingPlan* outPlan, QRhi* rhi)
{
  FallbackBindingPlan scratch;
  return remapVertexInputs(
      pip, vertexShader, geom, nullptr, rhi, nullptr, nullptr,
      outPlan ? *outPlan : scratch);
}

bool remapPipelineVertexInputs(
    QRhiGraphicsPipeline& pip, const QShader& vertexShader,
    const ossia::geometry& geom, const isf::descriptor& desc,
    QRhi& rhi, VertexFallbackPool& pool, QRhiResourceUpdateBatch& batch,
    FallbackBindingPlan& outPlan)
{
  return remapVertexInputs(
      pip, vertexShader, geom, &desc, &rhi, &pool, &batch, outPlan);
}

void dropTrailingOrphanVertexBindings(QRhiVertexInputLayout& layout) noexcept
{
  const int n = int(std::distance(layout.cbeginBindings(), layout.cendBindings()));
  if(n <= 0)
    return;
  int highestUsed = -1;
  for(auto it = layout.cbeginAttributes(); it != layout.cendAttributes(); ++it)
    if(it->binding() > highestUsed)
      highestUsed = it->binding();
  if(highestUsed < 0 || highestUsed >= n - 1)
    return;

  QVarLengthArray<QRhiVertexInputBinding, 8> kept;
  int i = 0;
  for(auto it = layout.cbeginBindings(); it != layout.cendBindings() && i <= highestUsed; ++it, ++i)
    kept.append(*it);
  layout.setBindings(kept.begin(), kept.end());
}

void warnOrphanVertexBindings(
    const QRhiVertexInputLayout& layout, const char* where) noexcept
{
  const int n = int(std::distance(layout.cbeginBindings(), layout.cendBindings()));
  QVarLengthArray<bool> used(n);
  std::fill(used.begin(), used.end(), false);
  for(auto it = layout.cbeginAttributes(); it != layout.cendAttributes(); ++it)
    if(it->binding() >= 0 && it->binding() < n)
      used[it->binding()] = true;

  int i = 0;
  for(auto it = layout.cbeginBindings(); it != layout.cendBindings(); ++it, ++i)
    if(!used[i])
      qWarning() << where << ": vertex binding" << i << "(stride" << it->stride()
                 << ") has no attribute reading it; Metal rejects such a layout";
}

Edge::Edge(Port* source, Port* sink, Process::CableType t)
    : source{source}
    , sink{sink}
    , type{t}
{
  generation.fetch_add(1, std::memory_order_relaxed);
  source->edges.push_back(this);

  const auto order = [](const Edge* e) {
    const Node* node = e->source->node;
    if(!node)
      return std::tuple<bool, double, int32_t, int>{false, 0., invalid_node_index, 0};
    const auto* isf = dynamic_cast<const ISFNode*>(node);
    const bool transparent = isf && isf::draws_transparent(isf->descriptor());
    const auto it = std::find(node->output.begin(), node->output.end(), e->source);
    return std::tuple<bool, double, int32_t, int>{
        transparent, node->order, node->nodeId,
        int(std::distance(node->output.begin(), it))};
  };
  auto pos = std::upper_bound(
      sink->edges.begin(), sink->edges.end(), this,
      [&](const Edge* a, const Edge* b) { return order(a) < order(b); });
  sink->edges.insert(pos, this);
}

static Pipeline buildPipelineImpl(
    const RenderList& renderer, const Mesh& mesh, const QShader& vertexS,
    const QShader& fragmentS, const TextureRenderTarget& rt,
    QRhiShaderResourceBindings* srb, const QRhiGraphicsPipeline::TargetBlend& blend)
{
  auto& rhi = *renderer.state.rhi;
  Pipeline ret;
  auto ps = rhi.newGraphicsPipeline();
  ps->setName("buildPipeline::ps");
  SCORE_ASSERT(ps);

  int numColorAttachments = rt.colorAttachmentCount();
  QList<QRhiGraphicsPipeline::TargetBlend> blends;
  for(int i = 0; i < std::max(1, numColorAttachments); i++)
    blends.append(blend);
  ps->setTargetBlends(blends.begin(), blends.end());

  // Use the render target's actual sample count whenever it can be queried,
  // NOT renderer.samples(). The two can differ when an RT was degraded
  // (e.g. samplable-depth + MSAA without depth-resolve support) — in that
  // case the pipeline must agree with the RT or Vulkan will reject the
  // render pass. When only renderPass is set (e.g. MultiWindowNode passes
  // a placeholder rt that targets a swap chain), sampleCount() returns -1
  // and we have to trust the renderlist value.
  const int rtSamplesQueried = rt.sampleCount();
  const int pipelineSamples = (rtSamplesQueried > 0) ? rtSamplesQueried : renderer.samples();
  // A single-sample target is either chosen (the passes that copy an output's
  // resolved picture) or a degradation createRenderTarget already reported.
  if(rtSamplesQueried > 1 && rtSamplesQueried != renderer.samples())
  {
    qWarning() << "buildPipeline: RT sampleCount=" << rtSamplesQueried
               << "differs from renderer.samples()=" << renderer.samples()
               << "— pipeline will use" << pipelineSamples;
  }
  ps->setSampleCount(pipelineSamples);

  // An empty mesh has no vertex-input layout and cannot satisfy a vertex
  // shader that declares inputs; creating the pipeline anyway is a
  // VUID-VkGraphicsPipelineCreateInfo-Input-07904 violation.
  if(!mesh.hasGeometry())
  {
    delete ps;
    return {nullptr, srb};
  }

  mesh.preparePipeline(*ps);

  // Remap vertex inputs by semantic if the mesh provides semantic geometry.
  // This matches shader input variable names to geometry attribute semantics,
  // so that locations are determined by the shader, not by the geometry producer.
  if(auto* geom = mesh.semanticGeometry())
  {
    if(!remapPipelineVertexInputs(*ps, vertexS, *geom, &ret.plan, &rhi))
    {
      qDebug() << "Warning! Shader requires attributes not present in mesh";
      delete ps;
      return {nullptr, srb};
    }
  }

  // `anyNodeRequiresDepth()` is a GRAPH-GLOBAL question: it stays true as soon
  // as any node anywhere in the graph wants depth, and says nothing about THIS
  // render target. On its own it leaves depth test and write enabled on a
  // pipeline drawing into a depth-less RT whenever some unrelated node needs
  // depth. Vulkan/D3D/GL tolerate that; Metal's API validation aborts the
  // process on a depth-enabled draw whose depthAttachment is nil. The predicate
  // that matters is whether this rt has a depth attachment -- the same one
  // buildPipelineWithState() already computes as `depthAvailable` before
  // handing it to applyPipelineState(). The graph-global term is kept as the
  // opt-out for graphs that need no depth at all.
  const bool depthAvailable
      = (rt.depthTexture != nullptr) || (rt.depthRenderBuffer != nullptr)
        || (rt.msDepthTexture != nullptr);
  if(!depthAvailable || !renderer.anyNodeRequiresDepth())
  {
    ps->setDepthTest(false);
    ps->setDepthWrite(false);
  }

  ps->setShaderStages(
      {{QRhiShaderStage::Vertex, vertexS}, {QRhiShaderStage::Fragment, fragmentS}});

  ps->setShaderResourceBindings(srb);

  // An invalid render target reaches here when createRenderTarget could not
  // build one; the pipeline cannot be created without its render pass, so the
  // node renders nothing rather than the process dying.
  if(!rt.renderPass)
  {
    qWarning() << "buildPipeline: no render pass - the render target was not created";
    ps->deleteLater();
    return {nullptr, srb};
  }
  ps->setRenderPassDescriptor(rt.renderPass);

  if(!ps->create())
  {
    qDebug() << "Warning! Pipeline not created";
    delete ps;
    ps = nullptr;
  }
  ret.pipeline = ps;
  ret.srb = srb;
  return ret;
}

QVarLengthArray<QRhiShaderResourceBinding, 8> defaultBindingList(
    const RenderList& renderer, const TextureRenderTarget& rt, QRhiBuffer* processUBO,
    QRhiBuffer* materialUBO, std::span<const Sampler> samplers,
    std::span<QRhiShaderResourceBinding> additionalBindings, int firstSamplerBinding,
    int sampleCount)
{
  QVarLengthArray<QRhiShaderResourceBinding, 8> bindings;

  const auto bindingStages = QRhiShaderResourceBinding::VertexStage
                             | QRhiShaderResourceBinding::FragmentStage;

  {
    const auto rendererBinding = QRhiShaderResourceBinding::uniformBuffer(
        0, bindingStages, &renderer.outputUBO(sampleCount > 0 ? sampleCount : rt.sampleCount()));
    bindings.push_back(rendererBinding);
  }

  if(processUBO)
  {
    const auto standardUniformBinding
        = QRhiShaderResourceBinding::uniformBuffer(1, bindingStages, processUBO);
    bindings.push_back(standardUniformBinding);
  }

  // Bind materials
  if(materialUBO)
  {
    const auto materialBinding
        = QRhiShaderResourceBinding::uniformBuffer(2, bindingStages, materialUBO);
    bindings.push_back(materialBinding);
  }

  // Bind samplers, substituting the view-type-matched empty texture carried by
  // Sampler::fallback for a null source. This keeps the SRB valid so
  // vkUpdateDescriptorSets cannot crash when an optional shader input has no
  // upstream producer; the pass samples the fallback and renders a neutral value.
  //
  // A null `sampler.fallback` is assumed to mean sampler2D and gets
  // RenderList::emptyTexture(). Call sites creating Samplers for sampler3D,
  // samplerCube or sampler2DArray slots MUST populate `fallback`, or Vulkan
  // rejects the binding on a view-type mismatch.
  int binding = firstSamplerBinding;
  for(auto sampler : samplers)
  {
    auto actual_texture = sampler.texture;

    // Multi-pass feedback short: can't sample the RT we're writing to.
    if(actual_texture && actual_texture == rt.texture)
      actual_texture = nullptr;

    if(!actual_texture)
      actual_texture = sampler.fallback ? sampler.fallback
                                        : &renderer.emptyTexture();

    bindings.push_back(
        QRhiShaderResourceBinding::sampledTexture(
            binding,
            QRhiShaderResourceBinding::VertexStage
                | QRhiShaderResourceBinding::FragmentStage,
            actual_texture, sampler.sampler));
    binding++;
  }

  for(auto& other : additionalBindings)
  {
    bindings.push_back(other);
  }
  return bindings;
}

QRhiShaderResourceBindings* createDefaultBindings(
    const RenderList& renderer, const TextureRenderTarget& rt, QRhiBuffer* processUBO,
    QRhiBuffer* materialUBO, std::span<const Sampler> samplers,
    std::span<QRhiShaderResourceBinding> additionalBindings, int firstSamplerBinding,
    int sampleCount)
{
  auto& rhi = *renderer.state.rhi;
  // Shader resource bindings
  auto srb = rhi.newShaderResourceBindings();
  SCORE_ASSERT(srb);

  const auto bindings = defaultBindingList(
      renderer, rt, processUBO, materialUBO, samplers, additionalBindings,
      firstSamplerBinding, sampleCount);

  srb->setBindings(bindings.begin(), bindings.end());
  SCORE_ASSERT(srb->create());
  return srb;
}

Pipeline buildPipeline(
    const RenderList& renderer, const Mesh& mesh, const QShader& vertexS,
    const QShader& fragmentS, const TextureRenderTarget& rt,
    QRhiShaderResourceBindings* srb)
{
  return buildPipelineImpl(
      renderer, mesh, vertexS, fragmentS, rt, srb, straightOverBlend());
}

Pipeline buildPipeline(
    const RenderList& renderer, const Mesh& mesh, const QShader& vertexS,
    const QShader& fragmentS, const TextureRenderTarget& rt,
    QRhiShaderResourceBindings* srb, const QRhiGraphicsPipeline::TargetBlend& blend)
{
  return buildPipelineImpl(renderer, mesh, vertexS, fragmentS, rt, srb, blend);
}

Pipeline buildPipeline(
    const RenderList& renderer, const Mesh& mesh, const QShader& vertexS,
    const QShader& fragmentS, const TextureRenderTarget& rt, QRhiBuffer* processUBO,
    QRhiBuffer* materialUBO, std::span<const Sampler> samplers,
    std::span<QRhiShaderResourceBinding> additionalBindings)
{
  auto bindings = createDefaultBindings(
      renderer, rt, processUBO, materialUBO, samplers, additionalBindings);
  return buildPipelineImpl(
      renderer, mesh, vertexS, fragmentS, rt, bindings, straightOverBlend());
}

Pipeline buildPipeline(
    const RenderList& renderer, const Mesh& mesh, const QShader& vertexS,
    const QShader& fragmentS, const TextureRenderTarget& rt, QRhiBuffer* processUBO,
    QRhiBuffer* materialUBO, std::span<const Sampler> samplers,
    const QRhiGraphicsPipeline::TargetBlend& blend,
    std::span<QRhiShaderResourceBinding> additionalBindings)
{
  auto bindings = createDefaultBindings(
      renderer, rt, processUBO, materialUBO, samplers, additionalBindings);
  return buildPipelineImpl(renderer, mesh, vertexS, fragmentS, rt, bindings, blend);
}

Pipeline buildPipelineWithState(
    const RenderList& renderer, const Mesh& mesh, const QShader& vertexS,
    const QShader& fragmentS, const TextureRenderTarget& rt, QRhiBuffer* processUBO,
    QRhiBuffer* materialUBO, std::span<const Sampler> samplers,
    std::span<QRhiShaderResourceBinding> extraBindings,
    const isf::pipeline_state& state,
    int multiViewCount,
    bool useShadingRate,
    int firstSamplerBinding,
    std::span<const QRhiGraphicsPipeline::TargetBlend> seedBlends)
{
  auto& rhi = *renderer.state.rhi;
  Pipeline ret;
  auto srb = createDefaultBindings(
      renderer, rt, processUBO, materialUBO, samplers, extraBindings,
      firstSamplerBinding);

  auto ps = rhi.newGraphicsPipeline();
  ps->setName("buildPipelineWithState::ps");
  SCORE_ASSERT(ps);

  // VRS opt-in. Only applies when the backend supports
  // variable-rate shading (cap set in ScreenNode::populateCaps). The
  // actual shading-rate map or per-draw rate is set on the render
  // target / command buffer; the pipeline just needs the flag.
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
  if(useShadingRate && renderer.state.caps.variableRateShading)
  {
    ps->setFlags(ps->flags() | QRhiGraphicsPipeline::UsesShadingRate);
  }
#endif

  const bool depthAvailable
      = (rt.depthTexture != nullptr) || (rt.depthRenderBuffer != nullptr)
        || (rt.msDepthTexture != nullptr);
  const bool wantsDepthByDefault = renderer.anyNodeRequiresDepth();

  // Sample count handling (same as buildPipeline()).
  const int rtSamplesQueried = rt.sampleCount();
  const int pipelineSamples
      = (rtSamplesQueried > 0) ? rtSamplesQueried : renderer.samples();
  ps->setSampleCount(pipelineSamples);

  // An empty mesh has no vertex-input layout and cannot satisfy a vertex
  // shader that declares inputs; creating the pipeline anyway is a
  // VUID-VkGraphicsPipelineCreateInfo-Input-07904 violation.
  if(!mesh.hasGeometry())
  {
    delete ps;
    return {nullptr, srb};
  }

  mesh.preparePipeline(*ps);

  // Seed the output blend on every colour attachment; applyPipelineState
  // overrides it only when the shader declares BLEND.
  {
    const int n = std::max(1, rt.colorAttachmentCount());
    QVarLengthArray<QRhiGraphicsPipeline::TargetBlend, 4> blends;
    blends.reserve(n);
    for(int i = 0; i < n; ++i)
      blends.push_back(
          seedBlends.empty()
              ? straightOverBlend()
              : seedBlends[std::min<std::size_t>(i, seedBlends.size() - 1)]);
    ps->setTargetBlends(blends.begin(), blends.end());
  }

  // Apply pipeline_state: depth, cull, front-face, blend (per-attachment),
  // stencil, polygon mode, line width. Only fields explicitly set in `state`
  // override the seeded defaults above + mesh.preparePipeline()'s setup.
  applyPipelineState(
      rhi, *ps, state, rt.colorAttachmentCount(), depthAvailable, wantsDepthByDefault);
  dropStencilWithoutAttachment(*ps, rt.hasStencil(), ps->name().toStdString());

  // isf_vertShaderApplyClipSpace() maps OpenGL's clip space to the backend's
  // with clipSpaceCorrMatrix, which QRhi defines so that winding is preserved
  // (its Y negation on Vulkan cancels against Vulkan's Y-down viewport), then
  // negates Y under QSHADER_HLSL / QSHADER_MSL. That extra mirror on D3D11/12
  // and Metal reverses window-space winding, and so which faces a FrontFace
  // culls and what gl_FrontFacing reports; the swap undoes it so that
  // CULL_MODE, FRONT_FACE and gl_FrontFacing mean what they mean on OpenGL.
  // It applies under CULL_MODE none too, for gl_FrontFacing.
  // RenderedRawRasterPipelineNode compensates for itself and does not come
  // through here.
  switch(renderer.state.api)
  {
    case score::gfx::D3D11:
    case score::gfx::D3D12:
    case score::gfx::Metal:
      ps->setFrontFace(
          ps->frontFace() == QRhiGraphicsPipeline::CCW ? QRhiGraphicsPipeline::CW
                                                       : QRhiGraphicsPipeline::CCW);
      break;
    default:
      break;
  }

  // Semantic vertex input remapping (same as buildPipeline()).
  if(auto* geom = mesh.semanticGeometry())
  {
    if(!remapPipelineVertexInputs(*ps, vertexS, *geom, &ret.plan, &rhi))
    {
      qDebug() << "Warning! Shader requires attributes not present in mesh";
      delete ps;
      return {nullptr, srb};
    }
  }

  ps->setShaderStages(
      {{QRhiShaderStage::Vertex, vertexS}, {QRhiShaderStage::Fragment, fragmentS}});
  ps->setShaderResourceBindings(srb);

  // An invalid render target reaches here when createRenderTarget could not
  // build one; the pipeline cannot be created without its render pass, so the
  // node renders nothing rather than the process dying.
  if(!rt.renderPass)
  {
    qWarning() << "buildPipeline: no render pass - the render target was not created";
    ps->deleteLater();
    return {nullptr, srb};
  }
  ps->setRenderPassDescriptor(rt.renderPass);

  // Multiview: on Vulkan/GL the multiViewCount is picked up from the render
  // pass descriptor's color attachment (see createMultiViewRenderTarget), but
  // D3D12 ViewInstancing and Metal vertex amplification read it from the
  // pipeline itself via QRhiGraphicsPipeline::multiViewCount(). So we must set
  // it explicitly here for those backends to produce correct multiview output.
  //
  // It must ALSO respect the pass-index fallback: when the shader has been
  // lowered to read PASSINDEX, the node renders the views as N separate passes,
  // and leaving the count on the pipeline makes D3D12 view-instance every one
  // of those draws 6x on top of that. D3D11 has no ViewInstancing and is
  // unaffected either way.
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
  if(multiViewCount > 1 && renderer.state.caps.multiview
     && !viewIndexNeedsPassIndexFallback(
         renderer.state.api, renderer.state.version, multiViewCount))
    ps->setMultiViewCount(multiViewCount);
#else
  (void)multiViewCount;
#endif

  if(!ps->create())
  {
    qDebug() << "Warning! Pipeline not created";
    delete ps;
    ps = nullptr;
  }
  ret.pipeline = ps;
  ret.srb = srb;
  return ret;
}

std::pair<QShader, QShader>
makeShaders(const RenderState& v, QString vert, QString frag, int multiViewCount)
{
  auto [vertexS, vertexError]
      = ShaderCache::get(v, vert.toUtf8(), QShader::VertexStage, multiViewCount);
  if(!vertexError.isEmpty())
  {
    qWarning() << "Vertex shader bake failed:" << vertexError;
    qWarning().noquote() << vert;
  }

  auto [fragmentS, fragmentError]
      = ShaderCache::get(v, frag.toUtf8(), QShader::FragmentStage, multiViewCount);
  if(!fragmentError.isEmpty())
  {
    qWarning() << "Fragment shader bake failed:" << fragmentError;
    qWarning().noquote() << frag;
  }

  // QShaderBaker is configured with setPerTargetCompilation(true), so a
  // failure on the only requested target leaves errorMessage() non-empty
  // even when the QShader itself is "valid" via some intermediate variant.
  // Treat any non-empty error as fatal so backend-specific bake failures
  // (e.g. SPIRV-Cross HLSL refusing gl_NumWorkGroups) are not silent.
  if(!vertexError.isEmpty() || !vertexS.isValid())
    throw std::runtime_error("invalid vertex shader");
  if(!fragmentError.isEmpty() || !fragmentS.isValid())
    throw std::runtime_error("invalid fragment shader");

  // A storage buffer read from the VERTEX stage cannot work on D3D11, and it
  // fails silently, which is worth one line in the log.
  //
  // Qt bakes HLSL with SPVC_COMPILER_OPTION_HLSL_FORCE_STORAGE_BUFFER_AS_UAV
  // set unconditionally (qspirvshader.cpp), so every SSBO -- `readonly` ones
  // included -- lands in the vertex DXBC as `RWByteAddressBuffer : register(u#)`.
  // QRhiD3D11 then reports MaxVertexStorageBuffers == 0 (qrhid3d11.cpp) and its
  // SRB translation only ever appends storage-buffer UAVs to the compute and
  // fragment stages. How loudly that fails depends on how the buffer was
  // declared: an INPUTS entry with VISIBILITY "vertex" becomes a VertexStage-
  // only binding (visibilityToStages) and Qt does print "Unordered access only
  // supported at fragment/compute stage", while an AUXILIARY without VISIBILITY rides a blanket
  // VertexStage|FragmentStage whose fragment half satisfies the same check and
  // says nothing at all. Either way the vertex stage's u# register stays
  // unbound, and an unbound UAV reads zero -- which is what a shader indexing
  // per_draws[draw_id].model sees there.
  //
  // D3D12 reports 128 and binds by root-signature visibility, so it is unaffected.
  //
  // QRhi::MaxVertexStorageBuffers exists in no RELEASED Qt: qtbase added it in
  // "rhi: Report the per-stage storage buffer limits" (2026-08-17), after
  // v6.12.0-beta1, so it is absent from 6.9 and 6.12.0-beta1 alike and cannot
  // be queried unconditionally. Version-gating the whole diagnostic is wrong
  // too -- Nix and AppImage build against a released Qt, so the shipped
  // binaries are exactly the ones that would stop warning. The limit is only a
  // more precise way of asking a question already answerable: D3D11 is the sole
  // backend whose SRB translation never binds a storage-buffer UAV to the
  // vertex stage (qrhid3d11.cpp hardcodes MaxVertexStorageBuffers to 0 for
  // every feature level), so the fallback names the backend, which
  // QRhi::backend() has always exposed.
  //
  // Keep the query where it exists: it stays correct if a future backend gains
  // or loses the ability, which a hardcoded backend name would not.
  const bool cannot_bind_vertex_ssbo = v.rhi
#if QT_VERSION >= QT_VERSION_CHECK(6, 13, 0)
      && v.rhi->resourceLimit(QRhi::MaxVertexStorageBuffers) == 0;
#else
      && v.rhi->backend() == QRhi::D3D11;
#endif

  // With the SDK's readonly-SSBO-as-SRV patch, readonly blocks are SRVs and
  // ARE bound at the vertex stage on D3D11; only writable ones are lost.
  QStringList unbound_blocks;
  for(const auto& b : vertexS.description().storageBlocks())
  {
#if defined(QT_SHADERTOOLS_HAS_HLSL_READONLY_SSBO_SRV)
    if(v.rhi && v.rhi->backend() == QRhi::D3D11
       && b.qualifierFlags.testFlag(QShaderDescription::QualifierReadOnly))
      continue;
#endif
    unbound_blocks << QString::fromUtf8(b.blockName);
  }

  if(cannot_bind_vertex_ssbo && !unbound_blocks.isEmpty())
  {
    static std::unordered_set<std::size_t> warned;
    if(warned.insert(std::hash<std::string>{}(vert.toStdString())).second)
    {
      const QStringList& blocks = unbound_blocks;
      qWarning() << "This backend" << v.rhi->backendName()
                 << "cannot bind a storage buffer to the vertex stage, so these"
                    " blocks read ZERO in the vertex shader (they are not"
                    " bound, and an unbound UAV reads zero):"
                 << blocks.join(", ");
    }
  }

  return {vertexS, fragmentS};
}

// TODO move to ShaderCache
QShader makeCompute(const RenderState& v, QString compute)
{
  auto [computeS, computeError]
      = ShaderCache::get(v, compute.toUtf8(), QShader::ComputeStage);
  if(!computeError.isEmpty())
  {
    qWarning() << "Compute shader bake failed:" << computeError;
    qWarning().noquote() << compute;
  }

  if(!computeError.isEmpty() || !computeS.isValid())
    throw std::runtime_error("invalid compute shader");
  return computeS;
}

void DefaultShaderMaterial::init(
    RenderList& renderer, const std::vector<Port*>& input,
    ossia::small_vector<Sampler, 8>& samplers)
{
  auto& rhi = *renderer.state.rhi;

  // Set up shader inputs
  {
    size = 0;
    for(auto in : input)
    {
      switch(in->type)
      {
        case Types::Empty:
          break;
        case Types::Int:
        case Types::Float:
          size += 4;
          break;
        case Types::Vec2:
          size += 8;
          if(size % 8 != 0)
            size += 4;
          break;
        case Types::Vec3:
          while(size % 16 != 0)
          {
            size += 4;
          }
          size += 12;
          break;
        case Types::Vec4:
          while(size % 16 != 0)
          {
            size += 4;
          }
          size += 16;
          break;
        case Types::Image: {
          SCORE_TODO;
          /*
          auto sampler = rhi.newSampler(
              QRhiSampler::Linear,
              QRhiSampler::Linear,
              QRhiSampler::None,
              QRhiSampler::ClampToEdge,
              QRhiSampler::ClampToEdge);
          sampler->setName("DefaultShaderMaterial::sampler");
          SCORE_ASSERT(sampler->create());

          samplers.push_back(
              {sampler, renderer.textureTargetForInputPort(*in)});
*/
          break;
        }
        case Types::Audio:
          break;
        case Types::Geometry:
          break;
        case Types::Camera:
          size += sizeof(ModelCameraUBO);
          break;
      }
    }

    if(size > 0)
    {
      buffer = rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, size);
      buffer->setName("DefaultShaderMaterial::buffer");
      SCORE_ASSERT(buffer->create());
    }
  }
}

QSize resizeTextureSize(QSize sz, int min, int max) noexcept
{
  if(sz.width() >= min && sz.height() >= min && sz.width() <= max && sz.height() <= max)
  {
    return sz;
  }
  else
  {
    // To prevent division by zero
    if(sz.width() < 1)
    {
      sz.rwidth() = 1;
    }
    if(sz.height() < 1)
    {
      sz.rheight() = 1;
    }

    // Rescale to max dimension by maintaining aspect ratio
    if(sz.width() > max && sz.height() > max)
    {
      qreal factor = max / qreal(std::max(sz.width(), sz.height()));
      sz.rwidth() *= factor;
      sz.rheight() *= factor;
    }
    else if(sz.width() > max)
    {
      qreal factor = (qreal)max / sz.width();
      sz.rwidth() *= factor;
      sz.rheight() *= factor;
    }
    else if(sz.height() > max)
    {
      qreal factor = (qreal)max / sz.height();
      sz.rwidth() *= factor;
      sz.rheight() *= factor;
    }

    // In case we rescaled below min
    if(sz.width() < min)
    {
      sz.rwidth() = min;
    }
    if(sz.height() < min)
    {
      sz.rheight() = min;
    }
  }
  return sz;
}

QImage resizeTexture(const QImage& img, int min, int max) noexcept
{
  QSize sz = img.size();
  QSize rescaled = resizeTextureSize(sz, min, max);
  if(rescaled == sz || sz.width() == 0 || sz.height() == 0)
    return img;

  return img.scaled(rescaled, Qt::KeepAspectRatio);
}

QSizeF computeScaleForMeshSizing(ScaleMode mode, QSizeF viewport, QSizeF texture)
{
  if(viewport.isEmpty() || texture.isEmpty())
    return QSizeF{1., 1.};
  switch(mode)
  {
    case score::gfx::ScaleMode::BlackBars: {
      const auto new_tex_size
          = viewport.scaled(texture, Qt::AspectRatioMode::KeepAspectRatioByExpanding);
      return {
          texture.width() / new_tex_size.width(),
          texture.height() / new_tex_size.height()};
    }
    case score::gfx::ScaleMode::Fill: {
      double correct_ratio_w = 2. * texture.width() / viewport.width();
      double correct_ratio_h = 2. * texture.height() / viewport.height();
      if(texture.width() >= viewport.width() && texture.height() >= viewport.height())
      {
        double rw = viewport.width() / texture.width();
        double rh = viewport.height() / texture.height();
        double min = std::max(rw, rh) / 2.;

        return {correct_ratio_w * min, correct_ratio_h * min};
      }
      const auto new_tex_size1
          = viewport.scaled(texture, Qt::AspectRatioMode::KeepAspectRatio);
      return {
          texture.width() / new_tex_size1.width(),
          texture.height() / new_tex_size1.height()};
    }
    case score::gfx::ScaleMode::Original: {
      return {texture.width() / viewport.width(), texture.height() / viewport.height()};
    }
    case score::gfx::ScaleMode::Stretch:
    default:
      return {1., 1.};
  }
}

QSizeF
computeScaleForTexcoordSizing(ScaleMode mode, QSizeF renderSize, QSizeF textureSize)
{
  if(renderSize.isEmpty() || textureSize.isEmpty())
    return QSizeF{1., 1.};
  switch(mode)
  {
    // Fits the viewport at the original texture aspect ratio, with black bars around
    case score::gfx::ScaleMode::BlackBars: {
      const auto textureAspect = textureSize.width() / textureSize.height();
      const auto renderAspect = renderSize.width() / renderSize.height();

      if(textureAspect > renderAspect)
        return {1.0, textureAspect / renderAspect};
      else
        return {renderAspect / textureAspect, 1.0};
    }

    // Fits the viewport by stretching
    case score::gfx::ScaleMode::Stretch:
      return {1., 1.};

    // Fits the viewport by filling, maintaining aspect ratio and cropping if necessary
    case score::gfx::ScaleMode::Fill: {
      const auto textureAspect = textureSize.width() / textureSize.height();
      const auto renderAspect = renderSize.width() / renderSize.height();

      if(textureAspect > renderAspect)
        return {renderAspect / textureAspect, 1.0};
      else
        return {1.0, textureAspect / renderAspect};
    }

    case score::gfx::ScaleMode::Original: {
      return {
          renderSize.width() / textureSize.width(),
          renderSize.height() / textureSize.height()};
    }
    default:
      return {};
  }
}

namespace
{
static QRhiSampler::CompareOp parseCompare(const std::string& s);
}

std::vector<Sampler> initInputSamplers(
    const score::gfx::Node& node, RenderList& renderer, const std::vector<Port*>& ports,
    const isf::descriptor* desc)
{
  std::vector<Sampler> samplers;
  QRhi& rhi = *renderer.state.rhi;

  // Per-port sampler-config lookup, indexed by the input port each image or
  // cubemap INPUTS entry creates (walk_descriptor_inputs mirrors ISFNode's
  // port creation: a raw raster's port 0 is its geometry input, and write-only
  // storage or images create no input port). Used by the GrabsFromSource
  // branch below to honor shader-declared WRAP/FILTER on array / 3D textures;
  // without it those are hardcoded to ClampToEdge, which is wrong for any glTF
  // whose UVs go outside [0,1].
  std::vector<const isf::sampler_config*> port_sampler_cfg(ports.size(), nullptr);
  if(desc)
  {
    const int first = isRawPipeline(*desc) ? 1 : 0;
    walk_descriptor_inputs(
        *desc, port_counts{first, 0, 0},
        [&](const isf::input& inp, const port_counts& before, const port_counts& delta) {
      if(delta.inlets < 1 || before.inlets >= (int)port_sampler_cfg.size())
        return;
      port_sampler_cfg[before.inlets] = inputSamplerConfig(inp);
    });
  }

  int cur_port = 0;
  for(Port* in : ports)
  {
    switch(in->type)
    {
      case Types::Image: {
        if((in->flags & Flag::GrabsFromSource) == Flag::GrabsFromSource)
        {
          // GrabsFromSource: the upstream node owns the texture (e.g. cubemap).
          // We don't create a render target — just grab the texture pointer
          // from the source renderer and create a sampler for it.
          QRhiTexture* srcTex = nullptr;

          for(auto* edge : in->edges)
          {
            if(auto* src_node = edge->source->node)
            {
              if(auto src_it = src_node->renderedNodes.find(&renderer);
                 src_it != src_node->renderedNodes.end())
              {
                if(auto* src_renderer = src_it->second)
                {
                  srcTex = src_renderer->textureForOutput(*edge->source);
                  break;
                }
              }
            }
          }

          // Pick a view-type-compatible placeholder when the upstream hasn't
          // produced a texture yet. Binding a 2D view to a sampler3D /
          // samplerCube / sampler2DArray shader input triggers
          // VUID-vkCmdDraw-viewType-07752 at every draw until a real texture
          // flows in (and forever if no edge ever connects).
          QRhiTexture* fallback = nullptr;
          if((in->flags & Flag::Cubemap) == Flag::Cubemap)
            fallback = &renderer.emptyTextureCube();
          else if((in->flags & Flag::ThreeDimensional) == Flag::ThreeDimensional)
            fallback = &renderer.emptyTexture3D();
          else if((in->flags & Flag::TextureArray) == Flag::TextureArray)
            fallback = &renderer.emptyTextureArray();
          else
            fallback = &renderer.emptyTexture();
          if(!srcTex)
            srcTex = fallback;

          // Honour the shader-declared sampler config when present
          // (WRAP / FILTER / MIPMAP_MODE / COMPARE / …). Falls back to
          // the historical Linear+ClampToEdge sampler when the
          // descriptor wasn't passed or the input had no sampler block.
          QRhiSampler* sampler = nullptr;
          // A cubemap input that declares no MIPMAP_MODE reads its texture's
          // mips when it has some (textureLod on a prefiltered cube), and none
          // otherwise: a raw raster CUBEMAP output has one level, and GL reads
          // a mip-filtered sampler on it as incomplete, i.e. black.
          bool mips_follow = false;
          if(cur_port < (int)port_sampler_cfg.size() && port_sampler_cfg[cur_port])
          {
            const isf::sampler_config& cfg = *port_sampler_cfg[cur_port];
            mips_follow = cfg.mipmap_mode.empty()
                          && (in->flags & Flag::Cubemap) == Flag::Cubemap;
            sampler = score::gfx::makeSampler(rhi, cfg);
          }
          else
          {
            // W too: a 3D texture otherwise repeated along W (shader board
            // C22).
            sampler = rhi.newSampler(
                QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::Linear,
                QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge,
                QRhiSampler::ClampToEdge);
            SCORE_ASSERT(sampler->create());
          }
          // What the user set on the inlet wins, field by field (U34).
          const auto spec = node.resolveRenderTargetSpecs(cur_port, renderer);
          if(mips_follow && !spec.mipmap_set)
            followTextureMips(*sampler, *srcTex);
          if(applySetSamplerFields(*sampler, spec))
            sampler->create();
          sampler->setName("initInputSamplers::grabs_sampler");

          samplers.push_back({sampler, srcTex, fallback, mips_follow, spec.mipmap_set});
        }
        else
        {
          // Look up the pre-created render target from the RenderList
          auto rt = renderer.renderTargetForInputPort(*in);
          // View-type-matched fallback when the render target has no texture yet. Same
          // reasoning as the GrabsFromSource branch above: binding a sampler2D view into
          // a sampler2DArray / samplerCube / sampler3D slot trips
          // VUID-...-viewType-07752 every frame and crashes some drivers.
          QRhiTexture* fallback = nullptr;
          if((in->flags & Flag::Cubemap) == Flag::Cubemap)
            fallback = &renderer.emptyTextureCube();
          else if((in->flags & Flag::ThreeDimensional) == Flag::ThreeDimensional)
            fallback = &renderer.emptyTexture3D();
          else if((in->flags & Flag::TextureArray) == Flag::TextureArray)
            fallback = &renderer.emptyTextureArray();
          else
            fallback = &renderer.emptyTexture();
          QRhiTexture* texture = rt.texture ? rt.texture : fallback;

          // Field by field: the inlet's setting, else the shader's JSON
          // (resolveSamplerFields, through resolveRenderTargetSpecs), else the
          // defaults (shader board U34). A comparison is the shader's alone.
          const isf::sampler_config* cfg
              = cur_port < (int)port_sampler_cfg.size() ? port_sampler_cfg[cur_port]
                                                        : nullptr;
          auto spec = node.resolveRenderTargetSpecs(cur_port, renderer);
          QRhiSampler* sampler = rhi.newSampler(
              spec.mag_filter, spec.min_filter, spec.mipmap_mode, spec.address_u,
              spec.address_v, spec.address_w);
          if(cfg)
            sampler->setTextureCompareOp(parseCompare(cfg->compare));
          SCORE_ASSERT(sampler->create());
          sampler->setName("initInputSamplers::sampler");

          samplers.push_back({sampler, texture, fallback});

          // If this port has sampleable depth, add depth sampler
          if((in->flags & Flag::SamplableDepth) == Flag::SamplableDepth)
          {
            auto depthSampler = rhi.newSampler(
                QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
                QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge);
            depthSampler->setName("initInputSamplers::depth_sampler");
            SCORE_ASSERT(depthSampler->create());

            auto* depthTex = rt.depthTexture ? rt.depthTexture : &renderer.emptyTexture();
            samplers.push_back({depthSampler, depthTex, &renderer.emptyTexture()});
          }
        }
        break;
      }

      default:
        break;
    }
    cur_port++;
  }
  return samplers;
}

void updateInputSamplerFilter(
    std::span<Sampler> samplers, const score::gfx::Node& node, const Port& input,
    const RenderTargetSpecs& spec)
{
  std::size_t sampler_idx = 0;
  for(auto* p : node.input)
  {
    if(p == &input)
      break;
    if(p->type == Types::Image)
    {
      sampler_idx++;
      if((p->flags & Flag::GrabsFromSource) != Flag::GrabsFromSource
         && (p->flags & Flag::SamplableDepth) == Flag::SamplableDepth)
        sampler_idx++;
    }
  }
  if(sampler_idx >= samplers.size())
    return;

  auto* sampler = samplers[sampler_idx].sampler;
  if(!sampler)
    return;
  // `spec` is resolved field by field against the shader's JSON (U34). A
  // grabbed input's sampler is the shader's or the grab default, and only
  // takes the fields its inlet sets.
  if((input.flags & Flag::GrabsFromSource) == Flag::GrabsFromSource)
  {
    auto& s = samplers[sampler_idx];
    s.mipmap_set = spec.mipmap_set;
    // An inlet whose mipmap mode goes back to unset reads the texture's mips
    // again; followTextureMips re-creates the sampler itself.
    if(s.mips_follow_texture && !s.mipmap_set && s.texture)
      followTextureMips(*sampler, *s.texture);
    if(applySetSamplerFields(*sampler, spec))
      sampler->create();
    return;
  }
  if(sampler->magFilter() == spec.mag_filter && sampler->minFilter() == spec.min_filter
     && sampler->mipmapMode() == spec.mipmap_mode
     && sampler->addressU() == spec.address_u && sampler->addressV() == spec.address_v
     && sampler->addressW() == spec.address_w)
    return;
  sampler->setMagFilter(spec.mag_filter);
  sampler->setMinFilter(spec.min_filter);
  sampler->setMipmapMode(spec.mipmap_mode);
  sampler->setAddressU(spec.address_u);
  sampler->setAddressV(spec.address_v);
  sampler->setAddressW(spec.address_w);
  sampler->create();
}

// ---------------------------------------------------------------------------
// Render-target overloads: depth-only, layered, multiview
// ---------------------------------------------------------------------------

TextureRenderTarget createDepthOnlyRenderTarget(
    const RenderState& state, QSize sz, int samples, bool samplableDepth,
    QRhiTexture::Format depthFmt)
{
  TextureRenderTarget ret;
  ret.texture = nullptr;
  ret.arrayLayers = 1;
  samples = samplesWithTextures(state, samples, "createDepthOnlyRenderTarget");

  // Depth resolve for MSAA sampleable depth — matches the main overload.
  int effectiveSamples = samples;
  bool useDepthResolve = false;
  if(samplableDepth && samples > 1)
  {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    useDepthResolve = state.rhi->isFeatureSupported(QRhi::ResolveDepthStencil);
#endif
    if(!useDepthResolve)
    {
      qWarning() << "createDepthOnlyRenderTarget: samplable depth + samples="
                 << samples
                 << "unsupported on this backend; degrading to samples=1.";
      effectiveSamples = 1;
    }
  }

  // Allocate the sampleable depth texture (what downstream shaders sample).
  if(samplableDepth)
  {
    ret.depthTexture = state.rhi->newTexture(
        depthFmt, sz, 1, QRhiTexture::RenderTarget);
    ret.depthTexture->setName("createDepthOnlyRenderTarget::depthTexture");
    if(!ret.depthTexture->create())
      return renderTargetFailed(ret, "the depth texture");

    if(useDepthResolve)
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
      ret.msDepthTexture = state.rhi->newTexture(
          depthFmt, sz, effectiveSamples, QRhiTexture::RenderTarget);
      ret.msDepthTexture->setName("createDepthOnlyRenderTarget::msDepthTexture");
      if(!ret.msDepthTexture->create())
      return renderTargetFailed(ret, "the multisample depth texture");
#endif
    }
  }
  else
  {
    ret.depthRenderBuffer = state.rhi->newRenderBuffer(
        QRhiRenderBuffer::DepthStencil, sz, effectiveSamples,
        depthStencilRenderBufferFlags(*state.rhi));
    ret.depthRenderBuffer->setName("createDepthOnlyRenderTarget::depthRB");
    if(!ret.depthRenderBuffer->create())
      return renderTargetFailed(ret, "the depth buffer");
  }

  // Some backends, notably GL ES, require a colour attachment, so allocate a
  // dummy that is never written; the depth-only RT owns it and releases it with
  // the RT. Desktop Vulkan, Metal and D3D usually accept a depth-only RT, but the
  // dummy is always allocated for portability.
  //
  // The dummy MUST match the depth extent, not be 1x1: the Vulkan backend derives
  // the framebuffer and renderArea from the FIRST colour attachment whenever
  // colorAttCount > 0, and only falls back to the depth texture's size at
  // colorAttCount == 0. A 1x1 dummy would clamp the render area to one pixel.
  ret.dummyColorTexture = state.rhi->newTexture(
      QRhiTexture::RGBA8, sz, effectiveSamples, QRhiTexture::RenderTarget);
  ret.dummyColorTexture->setName("createDepthOnlyRenderTarget::dummyColor");
  if(!ret.dummyColorTexture->create())
    return renderTargetFailed(ret, "the placeholder color texture");

  QRhiTextureRenderTargetDescription desc;
  {
    QRhiColorAttachment color0(ret.dummyColorTexture);
    desc.setColorAttachments({color0});
  }

  if(samplableDepth)
  {
    if(useDepthResolve)
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
      desc.setDepthTexture(ret.msDepthTexture);
      desc.setDepthResolveTexture(ret.depthTexture);
#else
      desc.setDepthTexture(ret.depthTexture);
#endif
    }
    else
    {
      desc.setDepthTexture(ret.depthTexture);
    }
  }
  else
  {
    desc.setDepthStencilBuffer(ret.depthRenderBuffer);
  }

  auto* renderTarget = state.rhi->newTextureRenderTarget(desc);
  renderTarget->setName("createDepthOnlyRenderTarget::rt");
  if(!renderTarget)
    return renderTargetFailed(ret, "the render target object");

  auto* renderPass = renderTarget->newCompatibleRenderPassDescriptor();
  renderPass->setName("createDepthOnlyRenderTarget::rp");
  if(!renderPass)
    return renderTargetFailed(ret, "the render pass descriptor");

  renderTarget->setRenderPassDescriptor(renderPass);
  if(!renderTarget->create())
    return renderTargetFailed(ret, "the render target");

  ret.renderTarget = renderTarget;
  ret.renderPass = renderPass;
  return ret;
}

TextureRenderTarget createLayeredRenderTarget(
    const RenderState& state, QRhiTexture* colorTextureArray, int renderLayer,
    QRhiTexture* depthTex, int samples)
{
  TextureRenderTarget ret;
  SCORE_ASSERT(colorTextureArray);
  SCORE_ASSERT(renderLayer >= 0);

  ret.texture = colorTextureArray;
  ret.arrayLayers = std::max(colorTextureArray->arraySize(), 1);
  ret.renderLayer = renderLayer;

  QRhiTextureRenderTargetDescription desc;
  {
    QRhiColorAttachment color0(colorTextureArray);
    color0.setLayer(renderLayer);
    desc.setColorAttachments({color0});
  }

  if(depthTex)
  {
    ret.depthTexture = depthTex;
    // Layered rendering with a depth *array* texture would need the layer set
    // too; the expected case here is a single shared 2D depth texture.
    desc.setDepthTexture(depthTex);
  }

  auto* renderTarget = state.rhi->newTextureRenderTarget(desc);
  renderTarget->setName("createLayeredRenderTarget::rt");
  if(!renderTarget)
    return renderTargetFailed(ret, "the render target object");

  auto* renderPass = renderTarget->newCompatibleRenderPassDescriptor();
  renderPass->setName("createLayeredRenderTarget::rp");
  if(!renderPass)
    return renderTargetFailed(ret, "the render pass descriptor");

  renderTarget->setRenderPassDescriptor(renderPass);
  if(!renderTarget->create())
    return renderTargetFailed(ret, "the render target");

  ret.renderTarget = renderTarget;
  ret.renderPass = renderPass;
  (void)samples;
  return ret;
}

TextureRenderTarget createMultiViewRenderTarget(
    const RenderState& state, QRhiTexture* colorTextureArray, int multiViewCount,
    QRhiTexture* depthTextureArray, int samples)
{
  TextureRenderTarget ret;
  SCORE_ASSERT(colorTextureArray);
  SCORE_ASSERT(multiViewCount >= 2);

  ret.texture = colorTextureArray;
  ret.arrayLayers = std::max(colorTextureArray->arraySize(), multiViewCount);
  ret.multiViewCount = multiViewCount;

  QRhiTextureRenderTargetDescription desc;
  {
    QRhiColorAttachment color0(colorTextureArray);
    // Render to layers [0..multiViewCount-1] via gl_ViewIndex.
    color0.setLayer(0);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    color0.setMultiViewCount(multiViewCount);
#endif
    desc.setColorAttachments({color0});
  }

  if(depthTextureArray)
  {
    ret.depthTexture = depthTextureArray;
    desc.setDepthTexture(depthTextureArray);
  }

  auto* renderTarget = state.rhi->newTextureRenderTarget(desc);
  renderTarget->setName("createMultiViewRenderTarget::rt");
  if(!renderTarget)
    return renderTargetFailed(ret, "the render target object");

  auto* renderPass = renderTarget->newCompatibleRenderPassDescriptor();
  renderPass->setName("createMultiViewRenderTarget::rp");
  if(!renderPass)
    return renderTargetFailed(ret, "the render pass descriptor");

  renderTarget->setRenderPassDescriptor(renderPass);
  if(!renderTarget->create())
    return renderTargetFailed(ret, "the render target");

  ret.renderTarget = renderTarget;
  ret.renderPass = renderPass;
  (void)samples;
  return ret;
}

TextureRenderTarget createDepthOnlyRenderTarget(
    const RenderState& state, QRhiTexture* externalDepthTexture, int samples,
    bool samplableDepth)
{
  // Like createDepthOnlyRenderTarget(sz, ...) but builds the RT around a
  // caller-supplied depth texture, which may be a plain 2D depth texture or a
  // TextureArray; QRhi attaches layer 0 by default for a depth-only pass.
  //
  // Ownership: `externalDepthTexture` becomes ret.depthTexture and is released
  // with the RT.
  TextureRenderTarget ret;
  SCORE_ASSERT(externalDepthTexture);
  ret.texture = nullptr;
  ret.arrayLayers = std::max(externalDepthTexture->arraySize(), 1);
  samples
      = samplesWithTextures(state, samples, "createDepthOnlyRenderTarget(external)");

  // Depth resolve for MSAA sampleable depth — matches the sz overload.
  int effectiveSamples = samples;
  bool useDepthResolve = false;
  if(samplableDepth && samples > 1)
  {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    useDepthResolve = state.rhi->isFeatureSupported(QRhi::ResolveDepthStencil);
#endif
    if(!useDepthResolve)
    {
      qWarning() << "createDepthOnlyRenderTarget(external): samplable depth + samples="
                 << samples
                 << "unsupported on this backend; degrading to samples=1.";
      effectiveSamples = 1;
    }
  }

  ret.depthTexture = externalDepthTexture;

  if(useDepthResolve)
  {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    ret.msDepthTexture = state.rhi->newTexture(
        externalDepthTexture->format(), externalDepthTexture->pixelSize(),
        effectiveSamples, QRhiTexture::RenderTarget);
    ret.msDepthTexture->setName(
        "createDepthOnlyRenderTarget(external)::msDepthTexture");
    if(!ret.msDepthTexture->create())
      return renderTargetFailed(ret, "the multisample depth texture");
#endif
  }

  // Some backends (notably GL ES) REQUIRE a color attachment — same dummy
  // color texture as the sz overload. It MUST match the depth extent, not be
  // 1×1: the Vulkan backend takes the render area from color attachment 0
  // (qrhivulkan.cpp:8290-8293), so a 1×1 dummy clamps the render area to 1×1
  // and every depth pixel past (0,0) is undefined. See the sz overload above.
  ret.dummyColorTexture = state.rhi->newTexture(
      QRhiTexture::RGBA8, externalDepthTexture->pixelSize(), effectiveSamples,
      QRhiTexture::RenderTarget);
  ret.dummyColorTexture->setName(
      "createDepthOnlyRenderTarget(external)::dummyColor");
  if(!ret.dummyColorTexture->create())
    return renderTargetFailed(ret, "the placeholder color texture");

  QRhiTextureRenderTargetDescription desc;
  {
    QRhiColorAttachment color0(ret.dummyColorTexture);
    desc.setColorAttachments({color0});
  }

  if(useDepthResolve)
  {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    desc.setDepthTexture(ret.msDepthTexture);
    desc.setDepthResolveTexture(ret.depthTexture);
#else
    desc.setDepthTexture(ret.depthTexture);
#endif
  }
  else
  {
    desc.setDepthTexture(ret.depthTexture);
  }

  auto* renderTarget = state.rhi->newTextureRenderTarget(desc);
  renderTarget->setName("createDepthOnlyRenderTarget(external)::rt");
  if(!renderTarget)
    return renderTargetFailed(ret, "the render target object");

  auto* renderPass = renderTarget->newCompatibleRenderPassDescriptor();
  renderPass->setName("createDepthOnlyRenderTarget(external)::rp");
  if(!renderPass)
    return renderTargetFailed(ret, "the render pass descriptor");

  renderTarget->setRenderPassDescriptor(renderPass);
  if(!renderTarget->create())
    return renderTargetFailed(ret, "the render target");

  ret.renderTarget = renderTarget;
  ret.renderPass = renderPass;
  return ret;
}

TextureRenderTarget createLayeredRenderTarget(
    const RenderState& state, std::span<QRhiTexture* const> colorTextures,
    int renderLayer, QRhiTexture* depthTex, int samples)
{
  // Multi-attachment (MRT) layered variant: attaches ALL color textures to
  // the render pass so the pipeline blend-state count (driven by
  // rt.colorAttachmentCount()) agrees with the actual attachment count.
  // Attaching only color[0] while the pipeline declares N blend targets is a
  // Vulkan pipeline-create validation error AND silently drops outputs 1..N.
  TextureRenderTarget ret;
  SCORE_ASSERT(!colorTextures.empty());
  SCORE_ASSERT(colorTextures[0]);
  SCORE_ASSERT(renderLayer >= 0);

  ret.texture = colorTextures[0];
  for(std::size_t i = 1; i < colorTextures.size(); i++)
    ret.additionalColorTextures.push_back(colorTextures[i]);
  ret.arrayLayers = std::max(colorTextures[0]->arraySize(), 1);
  ret.renderLayer = renderLayer;

  QList<QRhiColorAttachment> attachments;
  for(auto* tex : colorTextures)
  {
    QRhiColorAttachment att(tex);
    // Layered textures select the rendered layer; plain 2D color textures in
    // a mixed MRT keep their (single) layer 0 and ignore this.
    if(tex->arraySize() > 1)
      att.setLayer(renderLayer);
    attachments.append(att);
  }

  QRhiTextureRenderTargetDescription desc;
  desc.setColorAttachments(attachments.begin(), attachments.end());

  if(depthTex)
  {
    ret.depthTexture = depthTex;
    desc.setDepthTexture(depthTex);
  }

  auto* renderTarget = state.rhi->newTextureRenderTarget(desc);
  renderTarget->setName("createLayeredRenderTarget(MRT)::rt");
  if(!renderTarget)
    return renderTargetFailed(ret, "the render target object");

  auto* renderPass = renderTarget->newCompatibleRenderPassDescriptor();
  renderPass->setName("createLayeredRenderTarget(MRT)::rp");
  if(!renderPass)
    return renderTargetFailed(ret, "the render pass descriptor");

  renderTarget->setRenderPassDescriptor(renderPass);
  if(!renderTarget->create())
    return renderTargetFailed(ret, "the render target");

  ret.renderTarget = renderTarget;
  ret.renderPass = renderPass;
  (void)samples;
  return ret;
}

TextureRenderTarget createMultiViewRenderTarget(
    const RenderState& state, std::span<QRhiTexture* const> colorTextures,
    int multiViewCount, QRhiTexture* depthTextureArray, int samples)
{
  // Multi-attachment (MRT) multiview variant: attaches ALL color textures
  // (each a TextureArray with >= multiViewCount layers) with per-attachment
  // setMultiViewCount, so attachments == pipeline blend targets. See the
  // layered overload above for why attaching only color[0] is a bug.
  TextureRenderTarget ret;
  SCORE_ASSERT(!colorTextures.empty());
  SCORE_ASSERT(colorTextures[0]);
  SCORE_ASSERT(multiViewCount >= 2);

  ret.texture = colorTextures[0];
  for(std::size_t i = 1; i < colorTextures.size(); i++)
    ret.additionalColorTextures.push_back(colorTextures[i]);
  ret.arrayLayers = std::max(colorTextures[0]->arraySize(), multiViewCount);
  ret.multiViewCount = multiViewCount;

  QList<QRhiColorAttachment> attachments;
  for(auto* tex : colorTextures)
  {
    QRhiColorAttachment att(tex);
    // Render to layers [0..multiViewCount-1] via gl_ViewIndex.
    att.setLayer(0);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    att.setMultiViewCount(multiViewCount);
#endif
    attachments.append(att);
  }

  QRhiTextureRenderTargetDescription desc;
  desc.setColorAttachments(attachments.begin(), attachments.end());

  if(depthTextureArray)
  {
    ret.depthTexture = depthTextureArray;
    desc.setDepthTexture(depthTextureArray);
  }

  auto* renderTarget = state.rhi->newTextureRenderTarget(desc);
  renderTarget->setName("createMultiViewRenderTarget(MRT)::rt");
  if(!renderTarget)
    return renderTargetFailed(ret, "the render target object");

  auto* renderPass = renderTarget->newCompatibleRenderPassDescriptor();
  renderPass->setName("createMultiViewRenderTarget(MRT)::rp");
  if(!renderPass)
    return renderTargetFailed(ret, "the render pass descriptor");

  renderTarget->setRenderPassDescriptor(renderPass);
  if(!renderTarget->create())
    return renderTargetFailed(ret, "the render target");

  ret.renderTarget = renderTarget;
  ret.renderPass = renderPass;
  (void)samples;
  return ret;
}

QRhiTexture::Format parseOutputFormat(
    const std::string& fmt, QRhiTexture::Format fallback) noexcept
{
  std::string f = fmt;
  for(auto& c : f)
    c = (char)std::tolower((unsigned char)c);
  if(f == "rgba8")   return QRhiTexture::RGBA8;
  if(f == "bgra8")   return QRhiTexture::BGRA8;
  if(f == "r8")      return QRhiTexture::R8;
  if(f == "rg8")     return QRhiTexture::RG8;
  if(f == "r16")     return QRhiTexture::R16;
  if(f == "rg16")    return QRhiTexture::RG16;
  if(f == "r16f")    return QRhiTexture::R16F;
  if(f == "r32f")    return QRhiTexture::R32F;
  if(f == "rgba16f") return QRhiTexture::RGBA16F;
  if(f == "rgba32f") return QRhiTexture::RGBA32F;
  if(f == "d16")     return QRhiTexture::D16;
  if(f == "d24")     return QRhiTexture::D24;
  if(f == "d24s8")   return QRhiTexture::D24S8;
  if(f == "d32f")    return QRhiTexture::D32F;
  return fallback;
}

// ---------------- makeSampler -----------------------------------------------
namespace
{
static QRhiSampler::Filter parseFilter(const std::string& s, QRhiSampler::Filter def)
{
  if(s.empty()) return def;
  std::string v = s;
  for(auto& c : v) c = (char)tolower(c);
  if(v == "nearest") return QRhiSampler::Nearest;
  if(v == "linear")  return QRhiSampler::Linear;
  if(v == "none")    return QRhiSampler::None;
  return def;
}
static QRhiSampler::AddressMode parseAddress(const std::string& s, QRhiSampler::AddressMode def)
{
  if(s.empty()) return def;
  std::string v = s;
  for(auto& c : v) c = (char)tolower(c);
  for(auto& c : v) if(c == '-') c = '_';
  if(v == "repeat")                                return QRhiSampler::Repeat;
  if(v == "clamp" || v == "clamp_to_edge")         return QRhiSampler::ClampToEdge;
  if(v == "mirror" || v == "mirrored_repeat")      return QRhiSampler::Mirror;
  //#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
  //  if(v == "mirror_once" || v == "mirror_clamp_to_edge")
  //    return QRhiSampler::MirrorOnce;
  //#endif
  return def;
}
static QRhiSampler::CompareOp parseCompare(const std::string& s)
{
  if(s.empty()) return QRhiSampler::Never;
  std::string v = s;
  for(auto& c : v) c = (char)tolower(c);
  for(auto& c : v) if(c == '-') c = '_';
  if(v == "never")                                    return QRhiSampler::Never;
  if(v == "less")                                     return QRhiSampler::Less;
  if(v == "equal")                                    return QRhiSampler::Equal;
  if(v == "less_equal"   || v == "lequal")            return QRhiSampler::LessOrEqual;
  if(v == "greater")                                  return QRhiSampler::Greater;
  if(v == "not_equal"    || v == "neq")               return QRhiSampler::NotEqual;
  if(v == "greater_equal"|| v == "gequal")            return QRhiSampler::GreaterOrEqual;
  if(v == "always")                                   return QRhiSampler::Always;
  return QRhiSampler::Never;
}
}

bool applySetSamplerFields(QRhiSampler& sampler, const RenderTargetSpecs& spec) noexcept
{
  bool changed = false;
  if(spec.filter_set
     && (sampler.magFilter() != spec.mag_filter || sampler.minFilter() != spec.min_filter))
  {
    sampler.setMagFilter(spec.mag_filter);
    sampler.setMinFilter(spec.min_filter);
    changed = true;
  }
  if(spec.mipmap_set && sampler.mipmapMode() != spec.mipmap_mode)
  {
    sampler.setMipmapMode(spec.mipmap_mode);
    changed = true;
  }
  if(spec.address_set
     && (sampler.addressU() != spec.address_u || sampler.addressV() != spec.address_v
         || sampler.addressW() != spec.address_w))
  {
    sampler.setAddressU(spec.address_u);
    sampler.setAddressV(spec.address_v);
    sampler.setAddressW(spec.address_w);
    changed = true;
  }
  return changed;
}

const isf::sampler_config* inputSamplerConfig(const isf::input& inp) noexcept
{
  if(auto* im = ossia::get_if<isf::image_input>(&inp.data))
    return &im->sampler;
  if(auto* cm = ossia::get_if<isf::cubemap_input>(&inp.data))
    return &cm->sampler;
  if(auto* tx = ossia::get_if<isf::texture_input>(&inp.data))
    return &tx->sampler;
  return nullptr;
}

bool declaresSampler(const isf::sampler_config& cfg) noexcept
{
  return !cfg.wrap.empty() || !cfg.wrap_s.empty() || !cfg.wrap_t.empty()
         || !cfg.wrap_r.empty() || !cfg.filter.empty() || !cfg.min_filter.empty()
         || !cfg.mag_filter.empty() || !cfg.mipmap_mode.empty() || !cfg.compare.empty();
}

bool declaresCompare(const isf::sampler_config& cfg) noexcept
{
  return parseCompare(cfg.compare) != QRhiSampler::Never;
}

QRhiSampler* makeSampler(QRhi& rhi, const isf::sampler_config& cfg)
{
  const auto defaultLinear = QRhiSampler::Linear;
  auto base = parseFilter(cfg.filter, defaultLinear);
  auto minF = parseFilter(cfg.min_filter, base);
  auto magF = parseFilter(cfg.mag_filter, base);
  auto mipF = parseFilter(cfg.mipmap_mode, QRhiSampler::None);

  const auto defaultWrap = QRhiSampler::ClampToEdge;
  auto baseWrap = parseAddress(cfg.wrap, defaultWrap);
  auto wrapU = parseAddress(cfg.wrap_s, baseWrap);
  auto wrapV = parseAddress(cfg.wrap_t, baseWrap);
  auto wrapW = parseAddress(cfg.wrap_r, baseWrap);

  auto* s = rhi.newSampler(magF, minF, mipF, wrapU, wrapV, wrapW);
  s->setTextureCompareOp(parseCompare(cfg.compare));
  s->create();
  return s;
}

void resolveSamplerFields(RenderTargetSpecs& spec, const isf::sampler_config& cfg) noexcept
{
  if(!declaresSampler(cfg))
    return;
  // As makeSampler reads the fields.
  if(!spec.filter_set)
  {
    const auto base = parseFilter(cfg.filter, QRhiSampler::Linear);
    spec.min_filter = parseFilter(cfg.min_filter, base);
    spec.mag_filter = parseFilter(cfg.mag_filter, base);
  }
  if(!spec.mipmap_set)
    spec.mipmap_mode = parseFilter(cfg.mipmap_mode, QRhiSampler::None);
  if(!spec.address_set)
  {
    const auto base = parseAddress(cfg.wrap, QRhiSampler::ClampToEdge);
    spec.address_u = parseAddress(cfg.wrap_s, base);
    spec.address_v = parseAddress(cfg.wrap_t, base);
    spec.address_w = parseAddress(cfg.wrap_r, base);
  }
}

bool retargetSampler(Sampler& s, QRhiTexture* tex)
{
  if(s.texture == tex)
    return false;
  s.texture = tex;
  if(tex && s.sampler && s.mips_follow_texture && !s.mipmap_set)
    followTextureMips(*s.sampler, *tex);
  return true;
}

bool followTextureMips(QRhiSampler& sampler, const QRhiTexture& texture)
{
  const auto mode = texture.flags().testFlag(QRhiTexture::MipMapped)
                        ? QRhiSampler::Linear
                        : QRhiSampler::None;
  if(sampler.mipmapMode() == mode)
    return false;
  sampler.setMipmapMode(mode);
  sampler.create();
  return true;
}

int storageImageUnitLimit(QRhi& rhi)
{
  if(rhi.backend() != QRhi::OpenGLES2)
    return std::numeric_limits<int>::max();
  int units = 0;
#if QT_CONFIG(opengl)
  if(rhi.makeThreadLocalNativeContextCurrent())
  {
    if(auto* ctx = QOpenGLContext::currentContext())
    {
      auto* f = ctx->functions();
      constexpr GLenum max_image_units = 0x8F38;
      GLint v = 0;
      f->glGetIntegerv(max_image_units, &v);
      while(f->glGetError() != GL_NO_ERROR)
        ;
      units = v;
    }
  }
#endif
  return units > 0 ? units : 8;
}

#if QT_HAS_VULKAN
//! The instance the Vulkan QRhi was created with. The native handles carry it
//! from Qt 6.6; below that it is the process's shared instance, as in
//! HWAccelSetup.cpp.
static QVulkanInstance* rhiVulkanInstance(const QRhiVulkanNativeHandles& nh) noexcept
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
  return nh.inst;
#else
  (void)nh;
  return staticVulkanInstance(false);
#endif
}
#endif

int64_t storageBufferSizeLimit(QRhi& rhi)
{
  constexpr int64_t rhi_limit = std::numeric_limits<quint32>::max();
  int64_t device = 0;
#if QT_HAS_VULKAN
  if(rhi.backend() == QRhi::Vulkan)
  {
    auto* nh = static_cast<const QRhiVulkanNativeHandles*>(rhi.nativeHandles());
    QVulkanInstance* const inst = nh ? rhiVulkanInstance(*nh) : nullptr;
    if(inst && nh->physDev)
    {
      VkPhysicalDeviceProperties props{};
      inst->functions()->vkGetPhysicalDeviceProperties(nh->physDev, &props);
      device = props.limits.maxStorageBufferRange;
    }
  }
#endif
#if QT_CONFIG(opengl)
  if(rhi.backend() == QRhi::OpenGLES2 && rhi.makeThreadLocalNativeContextCurrent())
  {
    if(auto* ctx = QOpenGLContext::currentContext())
    {
      constexpr GLenum max_ssbo_block_size = 0x90DE;
      GLint64 v = 0;
      ctx->extraFunctions()->glGetInteger64v(max_ssbo_block_size, &v);
      while(ctx->functions()->glGetError() != GL_NO_ERROR)
        ;
      device = v;
    }
  }
#endif
  return device > 0 ? std::min(device, rhi_limit) : rhi_limit;
}

int64_t bufferOffsetAlignment(QRhi& rhi, bool uniform)
{
  if(uniform)
    return std::max(1, rhi.ubufAlignment());

  // Per QRhi, dropped when it is destroyed: a new QRhi can land at a freed
  // one's address.
  static std::mutex mutex;
  static ossia::hash_map<const QRhi*, int64_t> cache;
  {
    std::lock_guard lock{mutex};
    if(auto it = cache.find(&rhi); it != cache.end())
      return it->second;
  }

  int64_t align = 0;
#if QT_HAS_VULKAN
  if(rhi.backend() == QRhi::Vulkan)
  {
    auto* nh = static_cast<const QRhiVulkanNativeHandles*>(rhi.nativeHandles());
    QVulkanInstance* const inst = nh ? rhiVulkanInstance(*nh) : nullptr;
    if(inst && nh->physDev)
    {
      VkPhysicalDeviceProperties props{};
      inst->functions()->vkGetPhysicalDeviceProperties(nh->physDev, &props);
      align = (int64_t)props.limits.minStorageBufferOffsetAlignment;
    }
  }
#endif
#if QT_CONFIG(opengl)
  if(rhi.backend() == QRhi::OpenGLES2 && rhi.makeThreadLocalNativeContextCurrent())
  {
    if(auto* ctx = QOpenGLContext::currentContext())
    {
      constexpr GLenum ssbo_offset_alignment = 0x90DF;
      GLint v = 0;
      ctx->functions()->glGetIntegerv(ssbo_offset_alignment, &v);
      while(ctx->functions()->glGetError() != GL_NO_ERROR)
        ;
      align = v;
    }
  }
#endif
  if(align <= 0)
    align = 256;
  qDebug("score.gfx: storage buffer offset alignment: %lld", (long long)align);

  std::lock_guard lock{mutex};
  if(cache.emplace(&rhi, align).second)
    rhi.addCleanupCallback([](QRhi* r) {
      std::lock_guard lock{mutex};
      cache.erase(r);
    });
  return align;
}

int maxStorageImageBinding(QStringView glsl)
{
  static const QRegularExpression decl{
      QStringLiteral(R"(layout\s*\(([^)]*)\)[^;{}()]*\buniform\b[^;{}()]*\b[iu]?image\w*\s+\w+\s*;)")};
  static const QRegularExpression binding{QStringLiteral(R"(\bbinding\s*=\s*(\d+))")};
  int maxBinding = -1;
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
  for(auto it = decl.globalMatchView(glsl); it.hasNext();)
  {
    const auto m = it.next();
    const auto b = binding.matchView(m.capturedView(1));
#else
  for(auto it = decl.globalMatch(glsl); it.hasNext();)
  {
    const auto m = it.next();
    const auto b = binding.match(m.capturedView(1));
#endif
    if(b.hasMatch())
      maxBinding = std::max(maxBinding, b.capturedView(1).toInt());
  }
  return maxBinding;
}

bool warnStorageImageUnits(
    QRhi& rhi, const char* kind, std::initializer_list<const QString*> sources)
{
  if(rhi.backend() != QRhi::OpenGLES2)
    return false;
  int maxBinding = -1;
  size_t key = 0;
  for(const QString* src : sources)
  {
    if(!src)
      continue;
    maxBinding = std::max(maxBinding, maxStorageImageBinding(*src));
    key = key * 31 + qHash(*src);
  }
  if(maxBinding < 0)
    return false;
  const int units = storageImageUnitLimit(rhi);
  if(maxBinding < units)
    return false;

  static QMutex mutex;
  static std::unordered_set<size_t> warned;
  {
    QMutexLocker lock{&mutex};
    if(!warned.insert(key).second)
      return false;
  }
  qWarning().nospace() << "score.gfx: " << kind
                       << " shader declares a storage image at binding " << maxBinding
                       << ", but this OpenGL context exposes " << units
                       << " image units (GL binds a storage image to the unit of its "
                          "binding): images at binding "
                       << units << " or above cannot be bound";
  return true;
}

QRhiTexture::Format imageFormatFromQualifier(std::string_view qualifier) noexcept
{
  std::string f{qualifier};
  for(auto& c : f)
    c = (char)std::tolower((unsigned char)c);
  if(f == "rgba8")    return QRhiTexture::RGBA8;
  if(f == "bgra8")    return QRhiTexture::BGRA8;
  if(f == "r8")       return QRhiTexture::R8;
  if(f == "rg8")      return QRhiTexture::RG8;
  if(f == "r16")      return QRhiTexture::R16;
  if(f == "rg16")     return QRhiTexture::RG16;
  if(f == "rgb10_a2" || f == "rgb10a2") return QRhiTexture::RGB10A2;
  if(f == "r16f")     return QRhiTexture::R16F;
  if(f == "r32f")     return QRhiTexture::R32F;
  if(f == "rgba16f")  return QRhiTexture::RGBA16F;
  if(f == "rgba32f")  return QRhiTexture::RGBA32F;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  if(f == "r8ui")                 return QRhiTexture::R8UI;
  if(f == "r32ui")                return QRhiTexture::R32UI;
  if(f == "rg32ui")               return QRhiTexture::RG32UI;
  if(f == "rgba32ui")             return QRhiTexture::RGBA32UI;
  if(f == "r8si" || f == "r8i")   return QRhiTexture::R8SI;
  if(f == "r32si" || f == "r32i") return QRhiTexture::R32SI;
  if(f == "rg32si" || f == "rg32i") return QRhiTexture::RG32SI;
  if(f == "rgba32si" || f == "rgba32i") return QRhiTexture::RGBA32SI;
#endif
  return QRhiTexture::RGBA8;
}

QRhiTexture* createStorageImagePlaceholder(
    QRhi& rhi, QRhiResourceUpdateBatch& res, std::string_view qualifier, int dimensions,
    bool array, bool cube, QSize size, int extent)
{
  const auto format = imageFormatFromQualifier(qualifier);
  QRhiTexture::Flags flags = QRhiTexture::UsedWithLoadStore;
  size = size.expandedTo(QSize{1, 1});
  extent = std::max(1, extent);
  QRhiTexture* tex{};
  if(cube)
    tex = rhi.newTexture(format, size, 1, flags | QRhiTexture::CubeMap);
  else if(dimensions == 3)
    tex = rhi.newTexture(
        format, size.width(), size.height(), extent, 1,
        flags | QRhiTexture::ThreeDimensional);
  else if(array)
    tex = rhi.newTextureArray(format, extent, size, 1, flags | QRhiTexture::TextureArray);
  else
    tex = rhi.newTexture(format, size, 1, flags);
  tex->setName(QByteArray("storage_image_placeholder_") + QByteArray(qualifier.data(), qualifier.size()));
  if(!tex->create())
  {
    delete tex;
    return nullptr;
  }

  // 16 bytes per texel covers every storage format (rgba32f / rgba32ui).
  const QByteArray zero(qsizetype(size.width()) * size.height() * 16, 0);
  QRhiTextureUploadDescription desc;
  const int layers = cube ? 6 : (dimensions == 3 || array) ? extent : 1;
  QList<QRhiTextureUploadEntry> entries;
  for(int layer = 0; layer < layers; layer++)
  {
    QRhiTextureSubresourceUploadDescription sub{zero};
    sub.setSourceSize(size);
    entries.push_back(QRhiTextureUploadEntry{layer, 0, sub});
  }
  desc.setEntries(entries.begin(), entries.end());
  res.uploadTexture(tex, desc);
  return tex;
}
}
