#include "ossia/detail/fmt.hpp"
#include <Gfx/Graph/MipGeneration.hpp>

#include <Gfx/Graph/CommonUBOs.hpp>
#include <Gfx/Graph/GpuResourceRegistry.hpp>
#include <Gfx/Graph/ISFNode.hpp>
#include <Gfx/Graph/ISFVisitors.hpp>
#include <Gfx/Graph/IsfBindingsBuilder.hpp>
#include <Gfx/Graph/RenderedCSFNode.hpp>

#include <Gfx/Graph/RhiClearBuffer.hpp>
#include <Gfx/Graph/RhiIndirectCompat.hpp>
#include <Gfx/Graph/PipelineStateHelpers.hpp>
#include <Gfx/Graph/RenderedISFSamplerUtils.hpp>
#include <Gfx/Graph/RhiComputeBarrier.hpp>
#include <Gfx/Graph/SSBO.hpp>
#include <Gfx/Graph/rt/RtRenderList.hpp>
#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)
#include <Gfx/Graph/rt/RtCompute.hpp>
#include <Gfx/Graph/rt/RtDescriptors.hpp>
#include <Gfx/Graph/rt/RtQRhi.hpp>
#include <Gfx/Graph/rt/RtSceneAccel.hpp>
#define SCORE_CSF_RAY_QUERIES 1
#endif
#include <Gfx/Graph/Utils.hpp>

#include <score/tools/Debug.hpp>

#include <ossia/dataflow/geometry_port.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/hash.hpp>
#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/math/math_expression.hpp>

#include <boost/algorithm/string/replace.hpp>

#include <ctre.hpp>

#include <QRegularExpression>

#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace score::gfx
{

decltype(ossia::geometry::attribute::format) csfAttributeFormat(std::string_view type) noexcept
{
  using A = ossia::geometry::attribute;
  if(type == "float") return A::float1;
  if(type == "vec2") return A::float2;
  if(type == "vec3") return A::float3;
  if(type == "vec4") return A::float4;
  if(type == "int") return A::sint1;
  if(type == "ivec2") return A::sint2;
  if(type == "ivec3") return A::sint3;
  if(type == "ivec4") return A::sint4;
  if(type == "uint") return A::uint1;
  if(type == "uvec2") return A::uint2;
  if(type == "uvec3") return A::uint3;
  if(type == "uvec4") return A::uint4;
  return A::float4;
}

namespace
{
bool hasVertexFormat(std::string_view type) noexcept
{
  return csfAttributeFormat(type) != ossia::geometry::attribute::float4 || type == "vec4";
}
}

void describeCsfAttribute(
    ossia::geometry::attribute& attr, std::string_view type,
    const isf::descriptor& d) noexcept
{
  if(hasVertexFormat(type))
  {
    attr.format = csfAttributeFormat(type);
    attr.user_type_name.clear();
    attr.element_byte_size = 0;
    return;
  }
  attr.format = ossia::geometry::attribute::user_struct;
  attr.user_type_name = std::string(type);
  attr.element_byte_size = (uint32_t)std430ArrayStride(type, d);
}

QString csfAttributeRefusal(
    const ossia::geometry::attribute& upstream, std::string_view type,
    const isf::descriptor& d)
{
  const bool upstreamElement = upstream.format == ossia::geometry::attribute::user_struct;
  const bool declaredElement = !hasVertexFormat(type);
  const QString declared = QString::fromUtf8(type.data(), (qsizetype)type.size());
  if(!upstreamElement && !declaredElement)
    return {};
  if(!upstreamElement)
    return QStringLiteral(
               "is declared %1, but the upstream attribute is a scalar or vector; "
               "it is not converted")
        .arg(declared);
  const QString upstreamName = QString::fromStdString(upstream.user_type_name);
  const int64_t stride = std430ArrayStride(type, d);
  if(!declaredElement || upstream.user_type_name != type
     || (int64_t)upstream.element_byte_size != stride)
    return QStringLiteral(
               "is declared %1 (%2 bytes per element), but the upstream attribute "
               "holds %3 (%4 bytes per element); it is not converted")
        .arg(declared)
        .arg(stride)
        .arg(upstreamName.isEmpty() ? QStringLiteral("an unnamed type") : upstreamName)
        .arg(upstream.element_byte_size);
  return {};
}

namespace
{
// Every layer / slice / face of `src` into `dst`, which has the same shape:
// QRhi copies one subresource per copyTexture.
void copyWholeTexture(QRhiResourceUpdateBatch& res, QRhiTexture* dst, QRhiTexture* src)
{
  const auto flags = src->flags();
  const int layers = flags.testFlag(QRhiTexture::ThreeDimensional) ? src->depth()
                     : flags.testFlag(QRhiTexture::CubeMap)        ? 6
                     : flags.testFlag(QRhiTexture::TextureArray)   ? src->arraySize()
                                                                   : 1;
  for(int layer = 0; layer < std::max(1, layers); layer++)
  {
    QRhiTextureCopyDescription desc;
    desc.setSourceLayer(layer);
    desc.setDestinationLayer(layer);
    res.copyTexture(dst, src, desc);
  }
}

// Whether the geometry names GPU objects: those belong to the renderer that
// published it, and do not outlive that renderer's release().
bool holdsGpuResources(const ossia::geometry_spec& spec) noexcept
{
  if(!spec.meshes)
    return false;
  for(const auto& mesh : spec.meshes->meshes)
  {
    for(const auto& buf : mesh.buffers)
      if(ossia::get_if<ossia::geometry::gpu_buffer>(&buf.data))
        return true;
    if(!mesh.auxiliary_textures.empty())
      return true;
  }
  return false;
}

std::string_view customAttributeName(
    const isf::geometry_input::attribute_request& req) noexcept
{
  if(req.semantic.empty() || req.semantic == "custom")
    return req.name;
  return req.semantic;
}

// Publish (or refresh) the GPU-written draw-count buffer on an output
// geometry as the "_indirect_draw_count" auxiliary — a buffers[] entry
// holding the gpu_buffer plus an auxiliary_buffer pointing at it. Idempotent:
// the fast update path calls this every frame on a persistent geometry, so an
// existing entry is updated in place instead of duplicated.
void publishIndirectCountAux(ossia::geometry& out_geo, QRhiBuffer* cbuf)
{
  using aux_t = ossia::geometry::auxiliary_buffer;
  constexpr int64_t count_size = 16;
  for(aux_t& aux : out_geo.auxiliary)
  {
    if(aux.name == "_indirect_draw_count")
    {
      if(aux.buffer >= 0 && aux.buffer < (int)out_geo.buffers.size())
      {
        out_geo.buffers[aux.buffer].data
            = ossia::geometry::gpu_buffer{cbuf, count_size};
        return;
      }
      aux.buffer = (int)out_geo.buffers.size();
      out_geo.buffers.push_back(
          {.data = ossia::geometry::gpu_buffer{cbuf, count_size}});
      return;
    }
  }
  const int buf_idx = (int)out_geo.buffers.size();
  out_geo.buffers.push_back(
      {.data = ossia::geometry::gpu_buffer{cbuf, count_size}});
  out_geo.auxiliary.push_back(aux_t{
      .name = "_indirect_draw_count",
      .buffer = buf_idx,
      .byte_offset = 0,
      .byte_size = count_size});
}

template <typename AuxList>
ossia::geometry::gpu_buffer
forwardedIndirectCommands(const ossia::geometry& upstream, const AuxList& aux_ssbos)
{
  const auto& ic = upstream.indirect_count;
  if(!ic.handle)
    return ic;
  for(const auto& in_aux : upstream.auxiliary)
  {
    if(in_aux.byte_offset != 0 || in_aux.buffer < 0
       || in_aux.buffer >= (int)upstream.buffers.size())
      continue;
    const auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(
        &upstream.buffers[in_aux.buffer].data);
    if(!gpu || gpu->handle != ic.handle)
      continue;
    for(const auto& aux : aux_ssbos)
    {
      if(aux.name != in_aux.name || aux.is_uniform || !aux.owned || !aux.buffer
         || aux.buffer == ic.handle || aux.access == "read_only" || aux.size <= 0)
        continue;
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
      // The rasterizer draws from it with drawIndexedIndirect.
      if(!aux.buffer->usage().testFlag(QRhiBuffer::IndirectBuffer))
        continue;
#endif
      return ossia::geometry::gpu_buffer{aux.buffer, std::min(aux.size, ic.byte_size)};
    }
  }
  return ic;
}

// Whether this CSF writes the upstream's indirect command buffer itself (a
// write_only auxiliary, or one bound in place): the handle stays the same,
// and the upstream's CPU copy of the commands no longer describes it.
template <typename AuxList>
bool rewritesIndirectInPlace(const ossia::geometry& upstream, const AuxList& aux_ssbos)
{
  const auto* ic = upstream.indirect_count.handle;
  if(!ic)
    return false;
  for(const auto& aux : aux_ssbos)
    if(aux.buffer == ic && !aux.is_uniform && aux.access != "read_only")
      return true;
  return false;
}

thread_local std::unordered_set<std::size_t> g_warnedUnalignedOffsets;

void warnUnalignedOffset(
    const char* kind, int binding, const QRhiBuffer* buf, int64_t offset,
    int64_t alignment)
{
  std::size_t key = std::hash<quint64>{}(buf ? buf->globalResourceId() : 0);
  ossia::hash_combine(key, binding);
  ossia::hash_combine(key, offset);
  if(!g_warnedUnalignedOffsets.insert(key).second)
    return;
  qWarning().nospace() << "score.gfx: CSF " << kind << " binding " << binding << " ("
                       << (buf ? buf->name() : QByteArray{})
                       << "): the upstream publishes its data at byte offset " << offset
                       << ", not a multiple of the " << alignment
                       << "-byte offset alignment; the whole buffer is bound from byte "
                          "0, so the shader sees the published data "
                       << offset << " bytes in";
}

QRhiShaderResourceBinding storageBufferBinding(
    QRhiShaderResourceBinding::Type type, int binding, QRhiBuffer* buf,
    int64_t offset, int64_t size, std::size_t& rangeHash) noexcept
{
  constexpr auto stage = QRhiShaderResourceBinding::ComputeStage;
  const int64_t capacity = buf ? (int64_t)buf->size() : 0;
  // A refused offset never reaches here (blockRefusal at adoption); this is
  // the safety net.
  const int64_t alignment
      = buf && score::gfx::resourceRhi(*buf)
            ? score::gfx::bufferOffsetAlignment(*score::gfx::resourceRhi(*buf), false)
            : 256;
  const bool aligned = offset % alignment == 0;
  const bool ranged = size > 0 && offset >= 0 && offset < capacity && aligned
                      && (offset > 0 || size < capacity);
  if(!aligned && size > 0 && offset > 0 && offset < capacity)
    warnUnalignedOffset("storage", binding, buf, offset, alignment);
  if(!ranged)
  {
    switch(type)
    {
      case QRhiShaderResourceBinding::BufferLoad:
        return QRhiShaderResourceBinding::bufferLoad(binding, stage, buf);
      case QRhiShaderResourceBinding::BufferStore:
        return QRhiShaderResourceBinding::bufferStore(binding, stage, buf);
      default:
        return QRhiShaderResourceBinding::bufferLoadStore(binding, stage, buf);
    }
  }

  const auto off = (quint32)offset;
  const auto len = (quint32)std::min(size, capacity - offset);
  ossia::hash_combine(rangeHash, binding);
  ossia::hash_combine(rangeHash, off);
  ossia::hash_combine(rangeHash, len);
  switch(type)
  {
    case QRhiShaderResourceBinding::BufferLoad:
      return QRhiShaderResourceBinding::bufferLoad(binding, stage, buf, off, len);
    case QRhiShaderResourceBinding::BufferStore:
      return QRhiShaderResourceBinding::bufferStore(binding, stage, buf, off, len);
    default:
      return QRhiShaderResourceBinding::bufferLoadStore(binding, stage, buf, off, len);
  }
}

QRhiShaderResourceBinding uniformBufferBinding(
    QRhi& rhi, int binding, QRhiBuffer* buf, int64_t offset, int64_t size,
    std::size_t& rangeHash) noexcept
{
  constexpr auto stage = QRhiShaderResourceBinding::ComputeStage;
  const int64_t capacity = buf ? (int64_t)buf->size() : 0;
  const int64_t alignment = rhi.ubufAlignment();
  const bool aligned = offset % alignment == 0;
  if(!aligned && size > 0 && offset > 0 && offset < capacity)
    warnUnalignedOffset("uniform", binding, buf, offset, alignment);
  if(offset <= 0 || offset >= capacity || !aligned)
    return QRhiShaderResourceBinding::uniformBuffer(binding, stage, buf);

  const auto off = (quint32)offset;
  const auto len = (quint32)(capacity - offset);
  ossia::hash_combine(rangeHash, binding);
  ossia::hash_combine(rangeHash, off);
  ossia::hash_combine(rangeHash, len);
  return QRhiShaderResourceBinding::uniformBuffer(binding, stage, buf, off, len);
}
}

// A CSF FORMAT is a GLSL image format qualifier (libisf emits it as one); the
// texture is allocated from the same table every storage image uses.
static QRhiTexture::Format
getTextureFormat(const QString& format)  noexcept
{
  return score::gfx::imageFormatFromQualifier(format.toStdString());
}

static QString rhiTextureFormatToShaderLayoutFormatString(QRhiTexture::Format fmt)
{
  switch(fmt)
  {
    case QRhiTexture::Format::RGBA8:
    case QRhiTexture::Format::BGRA8:
      return QStringLiteral("rgba8");
    case QRhiTexture::Format::RGBA16F:
      return QStringLiteral("rgba16f");
    case QRhiTexture::Format::RGBA32F:
      return QStringLiteral("rgba32f");

    case QRhiTexture::Format::R8:
    case QRhiTexture::Format::RED_OR_ALPHA8:
      return QStringLiteral("r8");

    case QRhiTexture::Format::R16:
      return QStringLiteral("r16");
    case QRhiTexture::Format::R16F:
      return QStringLiteral("r16f");
    case QRhiTexture::Format::R32F:
      return QStringLiteral("r32f");

#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0)
    case QRhiTexture::RG8:
      return QStringLiteral("rg8");
    case QRhiTexture::RG16:
      return QStringLiteral("rg16");
    case QRhiTexture::RGB10A2:
      return QStringLiteral("rgb10_a2");
    case QRhiTexture::Format::D24:
      return QStringLiteral("r32ui");
    case QRhiTexture::Format::D24S8:
      return QStringLiteral("r32ui");
#endif

#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    case QRhiTexture::Format::R8UI:
      return QStringLiteral("r8ui");
    case QRhiTexture::Format::R32UI:
      return QStringLiteral("r32ui");
    case QRhiTexture::RG32UI:
      return QStringLiteral("rg32ui");
    case QRhiTexture::RGBA32UI:
      return QStringLiteral("rgba32ui");
    case QRhiTexture::Format::D32FS8:
      // ???
      break;
#endif

#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    case QRhiTexture::Format::R8SI:
      return QStringLiteral("r8i");
    case QRhiTexture::Format::R32SI:
      return QStringLiteral("r32i");
    case QRhiTexture::RG32SI:
      return QStringLiteral("rg32i");
    case QRhiTexture::RGBA32SI:
      return QStringLiteral("rgba32i");
#endif

    case QRhiTexture::Format::D16:
      return QStringLiteral("r16");
    case QRhiTexture::Format::D32F:
      return QStringLiteral("r32f");
      break;
    case QRhiTexture::UnknownFormat:
    default:
      break;
  }
  return QStringLiteral("rgba8");
}


RenderedCSFNode::RenderedCSFNode(const ISFNode& node) noexcept
    : NodeRenderer{node}
    , n{const_cast<ISFNode&>(node)}
{
}

RenderedCSFNode::~RenderedCSFNode() { }


// D3D11 is the only QRhi backend with no deferred release queue:
// qrhid3d12.cpp, qrhivulkan.cpp and qrhigles2.cpp each implement a
// releaseQueue/DeferredReleaseEntry, qrhid3d11.cpp does not. It also records RAW
// ID3D11Resource* into a command list it only replays at endFrame
// (qrhid3d11.cpp:1958-1959 -> :3207), and QD3D11Buffer::destroy() is an
// immediate Release().
//
// These resizes run inside BackgroundNode::render's
// beginOffscreenFrame/endOffscreenFrame bracket, so destroy()ing a live buffer
// frees an ID3D11Buffer that an uploadStaticBuffer already recorded THIS frame
// still points at. Replaying it gives "D3D11 CORRUPTION:
// ID3D11DeviceContext::UpdateSubresource: First parameter is corrupt or NULL"
// and then an access violation inside QRhiD3D11::executeCommandBuffer, which
// is why it reads as a flaky d3d11-only SEGFAULT and why a debugger
// hides it.
// Every other backend keeps the native object alive on its release queue, so
// the identical score code is harmless there.
//
// RenderList::releaseBuffer is the discipline this file already follows at its
// six other call sites, and its own comment says why: deleteLater() keeps the
// handle valid for operations queued this frame. QRhi drains
// pendingDeleteResources AFTER endOffscreenFrame (qrhi.cpp), which is what
// makes it safe.
static QRhiBuffer* regrowBuffer(
    score::gfx::RenderList& renderer, QRhiBuffer* old, int64_t newSize) noexcept
{
  if(!old)
    return old;
  auto* fresh = renderer.state.rhi->newBuffer(old->type(), old->usage(), newSize);
  fresh->setName(old->name());
  if(!fresh->create())
  {
    qWarning() << "RenderedCSFNode: buffer regrow to" << newSize << "failed";
    delete fresh;
    return old;
  }
  renderer.releaseBuffer(old);
  return fresh;
}

static bool inputClosesCycle(const score::gfx::Node& self, const score::gfx::Port& input)
{
  std::vector<const score::gfx::Node*> sources;
  for(auto* e : input.edges)
    if(e->source && e->source->node)
      sources.push_back(e->source->node);
  if(sources.empty())
    return false;
  if(ossia::contains(sources, &self))
    return true;

  std::vector<const score::gfx::Node*> stack{&self};
  std::unordered_set<const score::gfx::Node*> seen{&self};
  while(!stack.empty())
  {
    const auto* n = stack.back();
    stack.pop_back();
    for(auto* out : n->output)
    {
      for(auto* e : out->edges)
      {
        if(!e->sink || !e->sink->node)
          continue;
        const auto* next = e->sink->node;
        if(ossia::contains(sources, next))
          return true;
        if(seen.insert(next).second)
          stack.push_back(next);
      }
    }
  }
  return false;
}

// A slot is {buffer, size, owned}. Owned means this node created the buffer
// and retires it through RenderList::releaseBuffer; borrowed (owned == false)
// means the pointer was read from upstream geometry and is a reference in
// RenderList's adoption registry. These two are the only ways a slot changes
// what it points at, so the reference count follows the slot exactly: the
// producer's release of a borrowed buffer is deferred until the slot lets go,
// and the binding built from the slot never names a freed object.
static void applyDeclaredTopology(ossia::geometry& geo, const std::string& t) noexcept
{
  if(t.empty())
    return;
  if(t == "triangles")
    geo.topology = ossia::geometry::triangles;
  else if(t == "triangle_strip")
    geo.topology = ossia::geometry::triangle_strip;
  else if(t == "triangle_fan")
    geo.topology = ossia::geometry::triangle_fan;
  else if(t == "lines")
    geo.topology = ossia::geometry::lines;
  else if(t == "line_strip")
    geo.topology = ossia::geometry::line_strip;
  else if(t == "points")
    geo.topology = ossia::geometry::points;
}

// What an attribute the upstream lacks reads: zeros, or its DEFAULT in every
// element. `stride` is the std430 array stride, so a vec3 keeps its pad word.
static QByteArray attributeFallbackData(
    const isf::geometry_input::attribute_request& req, int64_t size, int64_t stride)
{
  QByteArray data(size, 0);
  const auto& words = req.default_value;
  const int64_t bytes = int64_t(words.size() * sizeof(uint32_t));
  if(words.empty() || stride < bytes)
    return data;
  for(int64_t offset = 0; offset + bytes <= size; offset += stride)
    std::memcpy(data.data() + offset, words.data(), bytes);
  return data;
}

template <typename Slot>
static void releaseSlot(score::gfx::RenderList& renderer, Slot& slot) noexcept
{
  if(!slot.buffer)
    return;
  if(slot.owned)
    renderer.releaseBuffer(slot.buffer);
  else
    score::gfx::RenderList::dropAdoptedBuffer(*renderer.state.rhi, slot.buffer);
  slot.buffer = nullptr;
  if constexpr(requires { slot.offset; })
    slot.offset = 0;
}

template <typename Slot>
static void dropRestoreSource(score::gfx::RenderList& renderer, Slot& slot) noexcept
{
  if(slot.restore_source)
    score::gfx::RenderList::dropAdoptedBuffer(*renderer.state.rhi, slot.restore_source);
  slot.restore_source = nullptr;
  slot.restore_offset = 0;
  slot.restore_size = 0;
}

template <typename Slot>
static void setRestoreSource(
    score::gfx::RenderList& renderer, Slot& slot, QRhiBuffer* src, int64_t offset,
    int64_t size) noexcept
{
  if(slot.restore_source != src)
  {
    dropRestoreSource(renderer, slot);
    score::gfx::RenderList::adoptBuffer(src);
    slot.restore_source = src;
  }
  slot.restore_offset = offset;
  slot.restore_size = size;
  slot.restore_seen = true;
}

template <typename Slot>
static void adoptIntoSlot(
    score::gfx::RenderList& renderer, Slot& slot, QRhiBuffer* buf,
    int64_t size) noexcept
{
  if(slot.buffer != buf)
  {
    releaseSlot(renderer, slot);
    score::gfx::RenderList::adoptBuffer(buf);
    slot.buffer = buf;
  }
  slot.size = size;
  slot.owned = false;
}

template <typename Slot>
static void dropScatterSource(score::gfx::RenderList& renderer, Slot& slot) noexcept
{
  if(slot.scatter_source)
    score::gfx::RenderList::dropAdoptedBuffer(*renderer.state.rhi, slot.scatter_source);
  slot.scatter_source = nullptr;
}

template <typename Slot>
static void setScatterSource(
    score::gfx::RenderList& renderer, Slot& slot, QRhiBuffer* src) noexcept
{
  if(slot.scatter_source != src)
  {
    dropScatterSource(renderer, slot);
    score::gfx::RenderList::adoptBuffer(src);
    slot.scatter_source = src;
  }
  slot.scatter_seen = true;
}

static bool isFloatAttribute(const ossia::geometry::attribute& a) noexcept
{
  using F = ossia::geometry::attribute;
  return a.format == F::float1 || a.format == F::float2 || a.format == F::float3
         || a.format == F::float4;
}

static bool isFloatType(std::string_view type) noexcept
{
  return type == "float" || type == "vec2" || type == "vec3" || type == "vec4";
}

//! How the scatter reads a geometry attribute; nullopt when it cannot
//! (user_struct and other layouts it has no decoder for).
struct ScatterSource
{
  GPUBufferScatter::SourceFormat format;
  uint32_t components;
};
static std::optional<ScatterSource>
scatterSource(const ossia::geometry::attribute& a) noexcept
{
  using F = ossia::geometry::attribute;
  using S = GPUBufferScatter::SourceFormat;
  switch(a.format)
  {
    case F::float1: return ScatterSource{S::Float32, 1};
    case F::float2: return ScatterSource{S::Float32, 2};
    case F::float3: return ScatterSource{S::Float32, 3};
    case F::float4: return ScatterSource{S::Float32, 4};
    case F::unormbyte1: return ScatterSource{S::Unorm8, 1};
    case F::unormbyte2: return ScatterSource{S::Unorm8, 2};
    case F::unormbyte4: return ScatterSource{S::Unorm8, 4};
    case F::half1: return ScatterSource{S::Half, 1};
    case F::half2: return ScatterSource{S::Half, 2};
    case F::half3: return ScatterSource{S::Half, 3};
    case F::half4: return ScatterSource{S::Half, 4};
    case F::uint1: return ScatterSource{S::Uint32, 1};
    case F::uint2: return ScatterSource{S::Uint32, 2};
    case F::uint3: return ScatterSource{S::Uint32, 3};
    case F::uint4: return ScatterSource{S::Uint32, 4};
    case F::sint1: return ScatterSource{S::Sint32, 1};
    case F::sint2: return ScatterSource{S::Sint32, 2};
    case F::sint3: return ScatterSource{S::Sint32, 3};
    case F::sint4: return ScatterSource{S::Sint32, 4};
    default: return std::nullopt;
  }
}

//! The scatter destination for a declared attribute type; nullopt for a
//! type that is not a float / int / uint scalar or vector.
static std::optional<GPUBufferScatter::DestinationKind>
scatterDestination(std::string_view type) noexcept
{
  using D = GPUBufferScatter::DestinationKind;
  if(isFloatType(type))
    return D::Float;
  if(type == "uint" || type == "uvec2" || type == "uvec3" || type == "uvec4")
    return D::Uint;
  if(type == "int" || type == "ivec2" || type == "ivec3" || type == "ivec4")
    return D::Int;
  return std::nullopt;
}

//! Whether the attribute's bits differ from what the declared type reads: a
//! byte, half or integer attribute declared vec*, a float one declared ivec*.
static bool scatterConverts(
    const ScatterSource& src, GPUBufferScatter::DestinationKind dst) noexcept
{
  using S = GPUBufferScatter::SourceFormat;
  using D = GPUBufferScatter::DestinationKind;
  return !(
      (src.format == S::Float32 && dst == D::Float)
      || (src.format == S::Uint32 && dst == D::Uint)
      || (src.format == S::Sint32 && dst == D::Int));
}

void RenderedCSFNode::bindInputSampler(std::size_t samplerIndex, QRhiTexture* t)
{
  if(samplerIndex >= m_inputSamplers.size())
    return;
  auto& sampl = m_inputSamplers[samplerIndex];
  if(!score::gfx::retargetSampler(sampl, t))
    return;
  for(auto& [e, cp] : m_computePasses)
    if(cp.srb)
      score::gfx::replaceTexture(*cp.srb, sampl.sampler, t);
  for(auto& [e, gp] : m_graphicsPasses)
    if(gp.pipeline.srb)
      score::gfx::replaceTexture(*gp.pipeline.srb, sampl.sampler, t);
}

void RenderedCSFNode::updateInputSamplerFilter(
    const Port& input, const RenderTargetSpecs& spec)
{
  score::gfx::updateInputSamplerFilter(m_inputSamplers, node, input, spec);
}

void RenderedCSFNode::updateInputTexture(const Port& input, QRhiTexture* tex, QRhiTexture* depthTex)
{
  // A "RUN_ONCE" shader reads this texture: its passes run again, when it is
  // another texture (the render list points a STATIC, 3D, array or cube input
  // at its source's texture in every frame).
  if(m_runOnceInputs.changed(input, tex, depthTex))
    m_runOnceFrames = 0;
  std::size_t sampler_idx = 0;
  for(auto* p : node.input)
  {
    if(p == &input)
      break;
    if(p->type == Types::Image)
    {
      sampler_idx++;
      if((p->flags & Flag::SamplableDepth) == Flag::SamplableDepth)
        sampler_idx++;
    }
  }

  if(sampler_idx >= m_inputSamplers.size())
    return;

  auto own = m_storageImages.end();
  if(tex)
  {
    own = std::find_if(
        m_storageImages.begin(), m_storageImages.end(), [tex](const StorageImage& si) {
      return si.access.contains("write") && (si.texture == tex || si.read_texture == tex);
    });
  }

  auto fb = std::find_if(
      m_selfFeedbackInputs.begin(), m_selfFeedbackInputs.end(),
      [sampler_idx](const SelfFeedbackInput& f) { return f.sampler == sampler_idx; });
  if(own != m_storageImages.end())
  {
    const std::size_t storage_idx = std::distance(m_storageImages.begin(), own);
    if(fb == m_selfFeedbackInputs.end())
    {
      m_selfFeedbackInputs.push_back({.sampler = sampler_idx, .storage = storage_idx});
      return;
    }
    fb->storage = storage_idx;
    if(fb->snapshot && fb->filled)
      bindInputSampler(sampler_idx, fb->snapshot);
    return;
  }
  else if(fb != m_selfFeedbackInputs.end())
  {
    if(fb->snapshot)
      fb->snapshot->deleteLater();
    m_selfFeedbackInputs.erase(fb);
  }

  bindInputSampler(sampler_idx, tex);

  if(depthTex
     && (input.flags & Flag::SamplableDepth) == Flag::SamplableDepth
     && sampler_idx + 1 < m_inputSamplers.size())
  {
    bindInputSampler(sampler_idx + 1, depthTex);
  }
}

void RenderedCSFNode::prepareSelfFeedbackInputs(
    RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  std::size_t sampler_idx = 0;
  for(auto* p : node.input)
  {
    if(p->type != Types::Image)
      continue;
    if((p->flags & Flag::GrabsFromSource) == Flag::GrabsFromSource)
    {
      for(auto* e : p->edges)
      {
        if(!e->source || e->source->node != &node)
          continue;
        QRhiTexture* t = textureForOutput(*e->source);
        auto own = std::find_if(
            m_storageImages.begin(), m_storageImages.end(), [t](const StorageImage& si) {
          return t && si.access.contains("write")
                 && (si.texture == t || si.read_texture == t);
        });
        if(own == m_storageImages.end())
          continue;
        const std::size_t storage_idx = std::distance(m_storageImages.begin(), own);
        auto fb = std::find_if(
            m_selfFeedbackInputs.begin(), m_selfFeedbackInputs.end(),
            [sampler_idx](const SelfFeedbackInput& f) { return f.sampler == sampler_idx; });
        if(fb == m_selfFeedbackInputs.end())
          m_selfFeedbackInputs.push_back({.sampler = sampler_idx, .storage = storage_idx});
        else
          fb->storage = storage_idx;
      }
    }
    sampler_idx++;
    if((p->flags & Flag::SamplableDepth) == Flag::SamplableDepth)
      sampler_idx++;
  }

  QRhi& rhi = *renderer.state.rhi;
  for(auto& fb : m_selfFeedbackInputs)
  {
    if(fb.storage >= m_storageImages.size())
      continue;
    const auto& si = m_storageImages[fb.storage];
    QRhiTexture* src = (si.persistent && si.read_texture) ? si.read_texture : si.texture;
    if(!src)
      continue;

    constexpr auto kindMask = QRhiTexture::ThreeDimensional | QRhiTexture::CubeMap
                              | QRhiTexture::TextureArray;
    const auto kind = src->flags() & kindMask;
    if(!fb.snapshot || fb.snapshot->format() != src->format()
       || fb.snapshot->pixelSize() != src->pixelSize()
       || fb.snapshot->depth() != src->depth()
       || fb.snapshot->arraySize() != src->arraySize()
       || (fb.snapshot->flags() & kindMask) != kind)
    {
      if(fb.snapshot)
        fb.snapshot->deleteLater();
      fb.snapshot = nullptr;
      fb.filled = false;
      QRhiTexture* t{};
      if(kind.testFlag(QRhiTexture::ThreeDimensional))
        t = rhi.newTexture(
            src->format(), src->pixelSize().width(), src->pixelSize().height(),
            src->depth(), 1,
            QRhiTexture::ThreeDimensional | QRhiTexture::UsedWithLoadStore);
      else if(kind.testFlag(QRhiTexture::TextureArray))
        t = rhi.newTextureArray(
            src->format(), src->arraySize(), src->pixelSize(), 1,
            QRhiTexture::UsedWithLoadStore);
      else
        t = rhi.newTexture(
            src->format(), src->pixelSize(), 1, kind | QRhiTexture::UsedWithLoadStore);
      t->setName("RenderedCSFNode::selfFeedbackSnapshot");
      if(t->create())
        fb.snapshot = t;
      else
        delete t;
    }

    if(fb.snapshot && fb.filled)
    {
      const int layers = kind.testFlag(QRhiTexture::ThreeDimensional) ? src->depth()
                         : kind.testFlag(QRhiTexture::CubeMap)       ? 6
                         : kind.testFlag(QRhiTexture::TextureArray)  ? src->arraySize()
                                                                     : 1;
      for(int layer = 0; layer < std::max(1, layers); layer++)
      {
        QRhiTextureCopyDescription desc;
        desc.setSourceLayer(layer);
        desc.setDestinationLayer(layer);
        res.copyTexture(fb.snapshot, src, desc);
      }
      bindInputSampler(fb.sampler, fb.snapshot);
    }
    else
    {
      QRhiTexture* placeholder = &renderer.emptyTexture();
      if(kind.testFlag(QRhiTexture::ThreeDimensional))
        placeholder = &renderer.emptyTexture3D();
      else if(kind.testFlag(QRhiTexture::CubeMap))
        placeholder = &renderer.emptyTextureCube();
      else if(kind.testFlag(QRhiTexture::TextureArray))
        placeholder = &renderer.emptyTextureArray();
      bindInputSampler(fb.sampler, placeholder);
    }
  }
}

QRhiTexture* RenderedCSFNode::textureForOutput(const Port& output)
{
  // Look up the specific texture for this output port
  for(auto& [port, index] : m_outStorageImages)
  {
    if(&output == port)
    {
      if(index < (int)m_storageImages.size())
      {
        // A persistent image's last written frame is its read texture once
        // a frame has run (see the ping-pong swap in runInitialPasses).
        const auto& si = m_storageImages[index];
        return si.persistent && si.read_texture && !si.pending_initial_copy
                   ? si.read_texture
                   : si.texture;
      }
    }
  }

  // Fallback: return the first output texture (for default output port)
  if(output.type == Types::Image && m_outputTexture)
    return m_outputTexture;
  return nullptr;
}

std::vector<Sampler> RenderedCSFNode::allSamplers() const noexcept
{
  return m_inputSamplers;
}

struct is_output
{
  bool operator()(const isf::storage_input& v) { return v.access != "read_only"; }
  bool operator()(const isf::csf_image_input& v) { return v.access != "read_only"; }
  bool operator()(const isf::geometry_input& v)
  {
    for(const auto& attr : v.attributes)
      if(attr.access != "read_only")
        return true;
    return false;
  }
  bool operator()(const auto& v) { return false; }
};

// Thin adapter over the canonical isf_input_port_count_vis (ISFVisitors.hpp) so
// the existing call sites that do `ossia::visit(p, input.data)` keep working.
// Use walk_descriptor_inputs() in new code; this shim preserves the
// "inlet_i / outlet_i mid-loop" pattern these consumers rely on.
struct port_indices
{
  int inlet_i = 0;
  int outlet_i = 0;
  template <typename T>
  void operator()(const T& v) noexcept
  {
    auto c = isf_input_port_count_vis{}(v);
    inlet_i += c.inlets;
    outlet_i += c.outlets;
  }
};
// A size given as a plain integer ("512"), which is what most shaders write:
// its value, without an expression evaluator. Building one registers every
// constant and function of the expression language, and this runs for every
// image of every compute shader in every frame.
static bool literalDimension(const std::string& expr, int& out) noexcept
{
  std::size_t i = 0;
  while(i < expr.size() && std::isspace((unsigned char)expr[i]))
    ++i;
  const std::size_t first = i;
  long v = 0;
  while(i < expr.size() && std::isdigit((unsigned char)expr[i]))
  {
    v = v * 10 + (expr[i] - '0');
    if(v > 1'000'000)
      return false;
    ++i;
  }
  const std::size_t last = i;
  while(i < expr.size() && std::isspace((unsigned char)expr[i]))
    ++i;
  if(first == last || i != expr.size() || !is_texture_dimension(double(v)))
    return false;
  out = int(v);
  return true;
}

QSize RenderedCSFNode::computeTextureSize(
    const isf::csf_image_input& pass) const noexcept
{
  {
    int w = 0, h = 0;
    const bool wOk = pass.width_expression.empty() || literalDimension(pass.width_expression, w);
    const bool hOk
        = pass.height_expression.empty() || literalDimension(pass.height_expression, h);
    if(wOk && hOk)
    {
      QSize res;
      if(!pass.width_expression.empty())
        res.setWidth(w);
      if(!pass.height_expression.empty())
        res.setHeight(h);
      return res;
    }
  }

  QSize res;
  if(const auto& expr = pass.width_expression; !expr.empty())
    if(const auto v = evaluateCached(expr); v && is_texture_dimension(*v))
      res.setWidth(*v);
  if(const auto& expr = pass.height_expression; !expr.empty())
    if(const auto v = evaluateCached(expr); v && is_texture_dimension(*v))
      res.setHeight(*v);

  return res;
}

int RenderedCSFNode::resolveCountExpression(
    const std::string& expr, const isf::geometry_input& geo,
    const std::string& fieldName) const
{
  if(expr.empty())
    return 0;

  // Try fixed integer first — but only when the whole string is a pure
  // integer literal. std::stoi greedily parses the leading digits and
  // silently stops at the first non-digit, so "6 * $x * $x" would
  // otherwise be accepted as the integer 6 and the expression evaluator
  // never runs. Require every character after optional leading whitespace
  // to be a digit before taking the fast path.
  {
    std::size_t i = 0;
    while(i < expr.size() && std::isspace((unsigned char)expr[i]))
      ++i;
    const std::size_t first_digit = i;
    while(i < expr.size() && std::isdigit((unsigned char)expr[i]))
      ++i;
    std::size_t last_digit = i;
    while(i < expr.size() && std::isspace((unsigned char)expr[i]))
      ++i;
    if(first_digit < last_digit && i == expr.size())
    {
      try
      {
        return std::max(1, std::stoi(expr));
      }
      catch(...)
      {
      }
    }
  }

  const auto& desc = n.descriptor();

  // Find the $USER port for this specific geometry field
  port_indices p;
  int user_port_index = -1;
  for(const auto& input : desc.inputs)
  {
    auto* geo_inp = ossia::get_if<isf::geometry_input>(&input.data);

    // For the matching geometry_input, find the $USER port index
    if(geo_inp && geo_inp == &geo)
    {
      // Skip past geometry inlet port (exists if any attr reads from upstream)
      int cur = p.inlet_i;
      if(geo.reads_upstream())
        cur++;

      if(fieldName == "vertex_count" && geo.vertex_count.find("$USER") != std::string::npos)
      {
        user_port_index = cur;
      }
      cur += (geo.vertex_count.find("$USER") != std::string::npos) ? 1 : 0;

      if(fieldName == "instance_count" && geo.instance_count.find("$USER") != std::string::npos)
      {
        user_port_index = cur;
      }
      cur += (geo.instance_count.find("$USER") != std::string::npos) ? 1 : 0;

      for(const auto& aux : geo.auxiliary)
      {
        if(aux.size.find("$USER") != std::string::npos)
        {
          if(fieldName == aux.name)
            user_port_index = cur;
          cur++;
        }
      }
      break;
    }

    ossia::visit(p, input.data);
  }

  if(const auto v = evaluateCached(expr, user_port_index))
    return is_texture_dimension(*v) ? int(*v) : 1;
  return 0;
}

std::size_t RenderedCSFNode::expressionSymbolReserveCount() const noexcept
{
  // registerCommonExpressionVariables emplaces up to 4 doubles per image-type
  // input plus 4 one-time unsuffixed, 1 per scalar input, 4 per geometry binding
  // plus 2 one-time, and 2 ($COUNT/$BYTESIZE) per addressable SSBO or UBO.
  // Callers add a couple of $USER constants. Each descriptor input falls in
  // exactly one category, so 6*inputs bounds the image+scalar contribution and
  // the fixed 16 absorbs the one-time and $USER registrations. Overrunning the
  // inline capacity reallocates and dangles every exprtk reference.
  const auto& desc = n.descriptor();
  std::size_t buffers = m_storageBuffers.size() + desc.auxiliary.size();
  for(const auto& binding : m_geometryBindings)
    buffers += binding.auxiliary_ssbos.size();
  for(const auto& inp : desc.inputs)
    if(auto* geo = ossia::get_if<isf::geometry_input>(&inp.data))
      buffers += geo->auxiliary.size();
  return 16 + 6 * desc.inputs.size() + 6 * m_geometryBindings.size() + 2 * buffers;
}

template <typename Sink>
void RenderedCSFNode::registerCommonExpressionVariables(
    Sink& e, ossia::small_pod_vector<double, 16>& data) const
{
  const auto& desc = n.descriptor();

  // Register the full geometry of each input image: $WIDTH_<name>,
  // $HEIGHT_<name>, $DEPTH_<name>, $LAYERS_<name>.
  //
  // DEPTH and LAYERS come from the live QRhiTexture when available and fall back
  // to 1, so "$DEPTH_vol" stays defined whether or not the bound texture is
  // volumetric. The first input image also exposes the unsuffixed forms for the
  // common "filter inherits its input's size" case.
  auto register_texture_size = [&](const std::string& name, QRhiTexture* tex,
                                   bool& first) {
    QSize px = tex ? tex->pixelSize() : QSize{1280, 720};
    int depth = 1;
    int layers = 1;
    if(tex)
    {
      if((int)(tex->flags() & QRhiTexture::ThreeDimensional))
        depth = std::max(1, tex->depth());
      if((int)(tex->flags() & QRhiTexture::TextureArray))
        layers = std::max(1, tex->arraySize());
    }
    if(px.width() <= 0)
      px.setWidth(1280);
    if(px.height() <= 0)
      px.setHeight(720);

    e.add_constant(fmt::format("var_WIDTH_{}", name), data.emplace_back(px.width()));
    e.add_constant(fmt::format("var_HEIGHT_{}", name), data.emplace_back(px.height()));
    e.add_constant(fmt::format("var_DEPTH_{}", name), data.emplace_back(depth));
    e.add_constant(fmt::format("var_LAYERS_{}", name), data.emplace_back(layers));
    if(first)
    {
      e.add_constant("var_WIDTH", data.emplace_back(px.width()));
      e.add_constant("var_HEIGHT", data.emplace_back(px.height()));
      e.add_constant("var_DEPTH", data.emplace_back(depth));
      e.add_constant("var_LAYERS", data.emplace_back(layers));
      first = false;
    }
  };

  bool first_image = true;
  int input_image_index = 0;
  for(const auto& img : desc.inputs)
  {
    if(ossia::get_if<isf::texture_input>(&img.data))
    {
      QRhiTexture* t = nullptr;
      if(input_image_index < (int)m_inputSamplers.size())
        t = this->m_inputSamplers[input_image_index].texture;
      register_texture_size(img.name, t, first_image);
      input_image_index++;
    }
    else if(auto* img_input = ossia::get_if<isf::csf_image_input>(&img.data))
    {
      // Resolve dimensions for ALL csf_image_input access modes:
      //   - read_only: bound as sampled texture in m_inputSamplers
      //   - write_only / read_write: bound as storage image in m_storageImages
      QRhiTexture* t = nullptr;
      if(img_input->access == "read_only")
      {
        if(input_image_index < (int)m_inputSamplers.size())
          t = this->m_inputSamplers[input_image_index].texture;
        input_image_index++;
      }
      else
      {
        auto it = std::find_if(
            m_storageImages.begin(), m_storageImages.end(),
            [&](const StorageImage& si) { return si.name.toStdString() == img.name; });
        if(it != m_storageImages.end())
          t = it->texture;
      }
      register_texture_size(img.name, t, first_image);
    }
  }

  // Register scalar inputs ($<inputName>)
  port_indices p;
  for(const auto& input : desc.inputs)
  {
    if(ossia::get_if<isf::float_input>(&input.data))
    {
      auto port = n.input[p.inlet_i];
      if(port && port->value)
        e.add_constant("var_" + input.name, data.emplace_back(*(float*)port->value));
    }
    else if(ossia::get_if<isf::long_input>(&input.data))
    {
      auto port = n.input[p.inlet_i];
      if(port && port->value)
        e.add_constant("var_" + input.name, data.emplace_back(*(int*)port->value));
    }

    ossia::visit(p, input.data);
  }

  // Named geometry vertex/instance counts: $VERTEX_COUNT_<name>,
  // $INSTANCE_COUNT_<name>, and the first one unsuffixed.
  //
  // Always registered so the expression parses even before any upstream geometry
  // has flowed, falling back to the descriptor's static counts and then to 1.
  // Otherwise every dispatch evaluated before updateGeometryBindings populates
  // geo_bind raises ERR232 Undefined symbol.
  auto parse_static_count = [](const std::string& s, int fallback) -> int {
    if(s.empty()) return fallback;
    try
    {
      int v = std::stoi(s);
      return v > 0 ? v : fallback;
    }
    catch(...)
    {
      return fallback;
    }
  };

  int geo_idx = 0;
  bool first_geo = true;
  for(const auto& input : desc.inputs)
  {
    if(auto* geo = ossia::get_if<isf::geometry_input>(&input.data))
    {
      int vertex_count = 0;
      int instance_count = 0;
      if(geo_idx < (int)m_geometryBindings.size())
      {
        const auto& geo_bind = m_geometryBindings[geo_idx];
        vertex_count = geo_bind.vertex_count;
        instance_count = geo_bind.instance_count;
      }
      if(vertex_count <= 0)
        vertex_count = parse_static_count(geo->vertex_count, 1);
      if(instance_count <= 0)
        instance_count = parse_static_count(geo->instance_count, 1);

      e.add_constant(
          fmt::format("var_VERTEX_COUNT_{}", input.name),
          data.emplace_back(vertex_count));
      e.add_constant(
          fmt::format("var_INSTANCE_COUNT_{}", input.name),
          data.emplace_back(instance_count));
      // Capacities for allocations sized by what the draws reach.
      const bool bound = geo_idx < (int)m_geometryBindings.size();
      e.add_constant(
          fmt::format("var_ELEMENT_COUNT_{}", input.name),
          data.emplace_back(bound ? m_geometryBindings[geo_idx].element_count : 0));
      e.add_constant(
          fmt::format("var_TRIANGLE_COUNT_{}", input.name),
          data.emplace_back(bound ? m_geometryBindings[geo_idx].triangle_count : 0));
      if(first_geo)
      {
        e.add_constant("var_VERTEX_COUNT", data.emplace_back(vertex_count));
        e.add_constant("var_INSTANCE_COUNT", data.emplace_back(instance_count));
        first_geo = false;
      }
      geo_idx++;
    }
  }

  // Register $COUNT_<name> and $BYTESIZE_<name> for every addressable SSBO / UBO
  // the node binds, input or output, so SIZE / TARGET / WIDTH / HEIGHT
  // expressions can size themselves to upstream extents by name.
  //
  // On a name collision the resource the shader declares at the top level wins
  // over a nested geometry auxiliary of the same name (shader board C49): it is
  // registered first and the nested registration is skipped. A top-level
  // resource name-matched to an upstream auxiliary is that auxiliary's buffer,
  // so `$COUNT_scene_lights` there is still the upstream count.
  //
  // $COUNT is the element count of the buffer's trailing array member, the
  // array a buffer holds: for a flexible array (`T[]`) the elements its
  // allocation holds, stride from calculateStorageBufferSize(layout, 1) minus
  // calculateStorageBufferSize(layout, 0); for a fixed one the product of its
  // extents. A layout that ends in no array is one element. UBOs and SSBOs
  // alike (shader board C25). It is a capacity: the CPU does not know how many
  // elements a shader has written. $BYTESIZE is the allocation's byte size,
  // or for a block borrowed from a producer the extent it published.
  {
    ossia::hash_set<std::string> registered;
    const auto& eff_desc = n.descriptor();

    auto register_buffer = [&](const std::string& name, int64_t byte_size,
                               bool is_uniform, const auto& layout) {
      if(name.empty() || registered.contains(name))
        return;
      int64_t element_count = 1;
      const auto trailing = std::empty(layout)
                                ? isf::array_type{}
                                : isf::parse_array_type(std::rbegin(layout)->type);
      if(!trailing.extents.empty() && trailing.extents.front() == 0 && !is_uniform)
      {
        if constexpr(requires {
                       score::gfx::calculateStorageBufferSize(layout, 0, eff_desc);
                     })
        {
          const int64_t fixed_part
              = score::gfx::calculateStorageBufferSize(layout, 0, eff_desc);
          const int64_t with_one
              = score::gfx::calculateStorageBufferSize(layout, 1, eff_desc);
          const int64_t stride = with_one - fixed_part;
          if(stride > 0 && byte_size > fixed_part)
            element_count = (byte_size - fixed_part) / stride;
        }
      }
      else if(!trailing.extents.empty())
      {
        for(const int64_t extent : trailing.extents)
          if(extent > 0)
            element_count *= extent;
      }
      if(element_count < 1)
        element_count = 1;
      e.add_constant(
          fmt::format("var_COUNT_{}", name),
          data.emplace_back((double)element_count));
      e.add_constant(
          fmt::format("var_BYTESIZE_{}", name),
          data.emplace_back((double)byte_size));
      registered.insert(name);
    };

    // First the top-level storage buffers (INPUTS storage_input +
    // top-level AUXILIARY writes): the resources the shader declares.
    for(const auto& sb : m_storageBuffers)
    {
      // Whether this top-level buffer is a UBO or SSBO depends on the
      // descriptor input it came from; look up by name.
      bool is_uniform = false;
      for(const auto& inp : eff_desc.inputs)
      {
        if(inp.name == sb.name.toStdString())
        {
          if(ossia::get_if<isf::uniform_input>(&inp.data))
            is_uniform = true;
          break;
        }
      }
      // A read-only input fed by its Buffer port reads the port's extent, not
      // the placeholder's.
      const auto name = sb.name.toStdString();
      int64_t size = sb.size;
      if(auto ext = m_portBlockExtents.find(name);
         ext != m_portBlockExtents.end() && ext->second >= 0)
        size = ext->second;
      register_buffer(name, size, is_uniform, sb.layout);
    }

    // Top-level uniform blocks (TYPE "uniform"): not storage buffers. The
    // extent their producer published, or with nothing cabled the block the
    // LAYOUT declares.
    for(const auto& inp : eff_desc.inputs)
      if(auto* ub = ossia::get_if<isf::uniform_input>(&inp.data))
      {
        const auto ext = m_portBlockExtents.find(inp.name);
        register_buffer(
            inp.name,
            ext != m_portBlockExtents.end() && ext->second >= 0
                ? ext->second
                : score::gfx::calculateUniformBlockSize(ub->layout, 0, eff_desc),
            true, ub->layout);
      }

    // Then nested auxiliaries on every geometry input (the "upstream side"
    // of filters), for the names no top-level resource took. The COLUMNS
    // blocks are not resources of the shader: every name costs each
    // expression evaluated, every frame.
    for(const auto& binding : m_geometryBindings)
    {
      for(const auto& aux : binding.auxiliary_ssbos)
      {
        if(!aux.column_block)
          register_buffer(aux.name, aux.size, aux.is_uniform, aux.layout);
      }
    }

    auto register_pending = [&](const isf::geometry_input::auxiliary_request& aux) {
      if(aux.access == "read_only" && !aux.column_block)
        register_buffer(aux.name, 0, aux.is_uniform, aux.layout);
    };
    for(const auto& inp : eff_desc.inputs)
      if(auto* geo = ossia::get_if<isf::geometry_input>(&inp.data))
        for(const auto& aux : geo->auxiliary)
          register_pending(aux);
    for(const auto& aux : eff_desc.auxiliary)
      register_pending(aux);
  }
}

// ceil(items / (local * stride)) in 64-bit: a 1024-wide workgroup times a
// stride of 2^21 is past int. Clamped to int, which the device limit is below.
static int workgroupsFor(int64_t items, int local, int stride) noexcept
{
  const int64_t per = std::max<int64_t>(1, int64_t(local) * std::max(1, stride));
  return (int)std::min<int64_t>((items + per - 1) / per, INT32_MAX);
}

int RenderedCSFNode::resolveDispatchExpression(const std::string& expr) const
{
  if(expr.empty())
    return 1;

  // Pure integer literal fast-path. Same guard as resolveCountExpression:
  // std::stoi would otherwise silently accept "6 * $x" as 6.
  {
    std::size_t i = 0;
    while(i < expr.size() && std::isspace((unsigned char)expr[i]))
      ++i;
    const std::size_t first_digit = i;
    while(i < expr.size() && std::isdigit((unsigned char)expr[i]))
      ++i;
    std::size_t last_digit = i;
    while(i < expr.size() && std::isspace((unsigned char)expr[i]))
      ++i;
    if(first_digit < last_digit && i == expr.size())
    {
      try
      {
        return std::max(1, std::stoi(expr));
      }
      catch(...)
      {
      }
    }
  }

  if(const auto v = evaluateCached(expr))
    return is_texture_dimension(*v) ? int(*v) : 1;
  return 1;
}

std::optional<double> RenderedCSFNode::evaluateCached(const std::string& expr) const
{
  return evaluateCached(expr, -1);
}

std::optional<double>
RenderedCSFNode::evaluateCached(const std::string& expr, int userPort) const
{
  const bool hasUser = ossia::valid_index(userPort, n.input);
  double user = 1.;
  if(hasUser)
    if(const auto* port = n.input[userPort]; port && port->value)
      user = *(const int*)port->value;

  auto& cache = hasUser ? m_userExpressionCache[userPort] : m_expressionCache;
  // +1 for $USER.
  return cache.evaluate(
      expr, expressionSymbolReserveCount() + 1,
      [&](auto& sink, CsfExpressionCache::Values& values) {
    if constexpr(std::is_same_v<std::decay_t<decltype(sink)>, ossia::math_expression>)
      m_expressionsCompiled++;
    registerCommonExpressionVariables(sink, values);
    if(hasUser)
      sink.add_constant("var_USER", values.emplace_back(user));
  });
}

std::optional<double> RenderedCSFNode::evaluateExpression(const std::string& expr) const
{
  return evaluateCached(expr);
}

bool RenderedCSFNode::hasRepeats() const noexcept
{
  return !n.m_descriptor.csf_repeats.empty();
}

QRhiShaderResourceBinding
RenderedCSFNode::processUBOBinding(QRhiBuffer* ubo) const noexcept
{
  constexpr auto stage = QRhiShaderResourceBinding::ComputeStage;
  if(hasRepeats())
    return QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
        m_uboBinding + 1, stage, ubo, sizeof(ProcessUBO));
  return QRhiShaderResourceBinding::uniformBuffer(m_uboBinding + 1, stage, ubo);
}

// More dispatches than this in one frame is a count gone wrong, not an
// algorithm: the node's passes are refused instead.
static constexpr std::size_t maxScheduledDispatches = 1 << 16;

void RenderedCSFNode::buildSchedule()
{
  const auto& desc = n.m_descriptor;
  const auto& groups = desc.csf_repeats;
  const std::size_t passes = desc.csf_passes.size();
  m_schedule.clear();
  m_passDispatches.assign(passes, 0);
  m_repeatCounts.resize(groups.size());

  std::string refusal;
  for(std::size_t g = 0; g < groups.size() && refusal.empty(); g++)
  {
    const auto& expr = groups[g].count;
    const auto value = evaluateExpression(expr);
    if(!value)
      refusal = "does not evaluate";
    else if(!std::isfinite(*value) || *value < 0.)
      refusal = "is " + std::to_string(*value) + ", not a count";
    else if(*value != std::floor(*value))
      refusal = "is " + std::to_string(*value)
                + ", not a whole number: round it in the expression";
    else if(*value > double(maxScheduledDispatches))
      refusal = "is " + std::to_string(*value) + ", more dispatches than a frame runs";
    else
      m_repeatCounts[g] = int64_t(*value);
    if(!refusal.empty())
      refusal = "REPEAT \"" + expr + "\" " + refusal;
  }

  bool overflow = false;
  auto emit = [&](auto& self, std::size_t first, std::size_t end, int parent,
                  int32_t iteration) -> void {
    for(std::size_t p = first; p < end && !overflow;)
    {
      int child = -1;
      for(std::size_t g = 0; g < groups.size(); g++)
        if(groups[g].parent == parent && groups[g].first == p)
        {
          child = int(g);
          break;
        }
      if(child < 0)
      {
        if(m_schedule.size() >= maxScheduledDispatches)
        {
          overflow = true;
          return;
        }
        m_schedule.push_back({uint32_t(p), iteration, m_passDispatches[p]++});
        ++p;
        continue;
      }
      for(int64_t it = 0; it < m_repeatCounts[child] && !overflow; it++)
        self(self, groups[child].first, groups[child].end, child, int32_t(it));
      p = groups[child].end;
    }
  };
  if(refusal.empty())
  {
    emit(emit, 0, passes, -1, 0);
    if(overflow)
      refusal = "REPEAT counts amount to more than "
                + std::to_string(maxScheduledDispatches) + " dispatches in a frame";
  }

  m_scheduleRefused = !refusal.empty();
  if(m_scheduleRefused)
  {
    m_schedule.clear();
    std::fill(m_passDispatches.begin(), m_passDispatches.end(), 0);
    if(refusal != m_scheduleRefusal)
      qWarning().noquote() << "CSF:" << QString::fromStdString(refusal)
                           << "; the passes do not run.";
  }
  m_scheduleRefusal = std::move(refusal);
}

void RenderedCSFNode::ensureProcessUBOSlices(RenderList& renderer)
{
  if(!hasRepeats())
    return;
  auto& rhi = *renderer.state.rhi;
  for(std::size_t p = 0; p < m_computePasses.size(); p++)
  {
    auto& pass = m_computePasses[p].second;
    const uint32_t needed
        = std::max<uint32_t>(1, p < m_passDispatches.size() ? m_passDispatches[p] : 1);
    if(!pass.processUBO || pass.uboSlices >= needed)
      continue;
    auto* ubo = rhi.newBuffer(
        QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, needed * m_uboStride);
    ubo->setName(pass.processUBO->name());
    if(!ubo->create())
    {
      delete ubo;
      continue;
    }
    renderer.releaseBuffer(pass.processUBO);
    pass.processUBO = ubo;
    pass.uboSlices = needed;
  }
}

QSize RenderedCSFNode::getImageSize(
    const isf::csf_image_input& img, QSize fallback) const noexcept
{
  // An axis without an expression keeps the default size's: giving only WIDTH
  // must not throw the authored width away.
  QSize res = fallback;
  if(!this->m_inputSamplers.empty() && this->m_inputSamplers[0].texture)
    res = this->m_inputSamplers[0].texture->pixelSize();

  if(!img.width_expression.empty() || !img.height_expression.empty())
  {
    const QSize expr = computeTextureSize(img);
    if(expr.width() >= 1)
      res.setWidth(expr.width());
    if(expr.height() >= 1)
      res.setHeight(expr.height());
  }
  return res;
}

BufferView RenderedCSFNode::createStorageBuffer(
    RenderList& renderer, const QString& name, const QString& access, int64_t size)
{
  QRhi& rhi = *renderer.state.rhi;
  QRhiBuffer* buffer = rhi.newBuffer(
      QRhiBuffer::Static, QRhiBuffer::VertexBuffer | QRhiBuffer::StorageBuffer, size);
  if(buffer)
  {
    buffer->setName(QStringLiteral("CSF_StorageBuffer_%1").arg(name).toLocal8Bit());
    if(!buffer->create())
    {
      qWarning() << "Failed to create storage buffer" << name << "of size" << size;
      delete buffer;
      buffer = nullptr;
    }
  }

  return {buffer, 0, size};
}

int RenderedCSFNode::getArraySizeFromUI(const QString& bufferName) const
{
  // A read_only buffer has no sizing port: it binds its upstream's buffer, and
  // the one allocated here is only the placeholder bound while unconnected.
  const int port = storage_array_size_port(n.m_descriptor, bufferName.toStdString());
  if(port < 0)
    return 1024;

  if(port < std::ssize(n.input) && n.input[port]->value)
    return std::max(1, *static_cast<const int*>(n.input[port]->value));

  qWarning() << "RenderedCSFNode: storage size port" << port << "of" << bufferName
             << "has no value; falling back to 1024.";
  return 1024;
}

BufferView RenderedCSFNode::bufferForOutput(const Port& output)
{
  for(auto& [port, index] : this->m_outStorageBuffers) {
    if(&output == port) {
      auto& sb = this->m_storageBuffers[index];
      BufferView bv{
          sb.buffer, sb.owned ? 0 : sb.offset,
          !sb.buffer ? 0 : sb.owned ? (int64_t)sb.buffer->size() : sb.size};
      if(sb.buffer_usage == "indirect_draw")
        bv.usage = BufferView::Usage::IndirectDraw;
      else if(sb.buffer_usage == "indirect_draw_indexed")
        bv.usage = BufferView::Usage::IndirectDrawIndexed;
      return bv;
    }
  }
  return {};
}

void RenderedCSFNode::updateStorageBuffers(RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  bool buffersChanged = false;

  // A buffer that cannot be allocated at its declared size stops the passes:
  // run against a smaller one, the shader reads and writes past its end.
  m_storageUnallocated = false;
  const int64_t maxSize = renderer.state.caps.maxStorageBufferSize;
  auto unallocated = [&](const StorageBuffer& sb, int64_t bytes) {
    m_storageUnallocated = true;
    if(!std::exchange(m_warnedStorageUnallocated, true))
      qWarning().noquote()
          << "CSF: storage buffer" << sb.name << "needs" << bytes
          << "bytes and cannot be allocated (this device binds at most" << maxSize
          << "bytes, and may refuse less). The shader's passes are skipped until"
          << "its size is reduced.";
  };

  // Check each storage buffer to see if it needs resizing
  for(auto& storageBuffer : m_storageBuffers)
  {
    // Check if any incoming geometry port has a matching auxiliary buffer.
    // If so, use that GPU buffer directly instead of creating our own.
    // Search all port geometries since storage buffers aren't tied to a specific port.
    const auto stdName = storageBuffer.name.toStdString();
    bool found_aux = false;
    for(const auto& [port_key, geo_spec] : m_portGeometries)
    {
      if(!geo_spec.meshes || geo_spec.meshes->meshes.empty())
        continue;
      const auto& mesh = geo_spec.meshes->meshes[0];
      if(auto* aux = mesh.find_auxiliary(stdName))
      {
        if(aux->buffer >= 0 && aux->buffer < (int)mesh.buffers.size())
        {
          const auto& geo_buf = mesh.buffers[aux->buffer];
          if(auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&geo_buf.data))
          {
            if(gpu->handle)
            {
              auto* rhi_buf = static_cast<QRhiBuffer*>(gpu->handle);
              const int64_t published = aux->byte_size > 0
                                            ? aux->byte_size
                                            : gpu->byte_size - aux->byte_offset;
              if(storageBuffer.buffer != rhi_buf || storageBuffer.size != published
                 || storageBuffer.offset != aux->byte_offset)
              {
                adoptIntoSlot(renderer, storageBuffer, rhi_buf, published);
                storageBuffer.offset = aux->byte_offset;
                storageBuffer.lastKnownSize = storageBuffer.size;
                buffersChanged = true;
              }
              found_aux = true;
              break;
            }
          }
        }
      }
      if(found_aux)
        break;
    }
    if(found_aux)
      continue;

    // No auxiliary buffer match — manage our own buffer
    if(!storageBuffer.owned)
    {
      // Was using an auxiliary buffer that's no longer available;
      // need to create our own
      releaseSlot(renderer, storageBuffer);
      storageBuffer.owned = true;
    }

    // Get current array size from UI
    int currentArraySize = getArraySizeFromUI(storageBuffer.name);

    // Calculate required buffer size
    auto requiredSize = score::gfx::calculateStorageBufferSize(
        storageBuffer.layout, currentArraySize, this->n.descriptor());
    if(requiredSize > maxSize)
    {
      unallocated(storageBuffer, requiredSize);
      continue;
    }

    // Check if buffer needs to be resized
    if(requiredSize != storageBuffer.lastKnownSize || !storageBuffer.buffer)
    {
      // Create new buffer with correct size
      if(storageBuffer.buffer)
      {
        // On failure regrowBuffer keeps the old, smaller buffer: keep its
        // size too, and retry next frame.
        auto* old = storageBuffer.buffer;
        storageBuffer.buffer = regrowBuffer(renderer, old, requiredSize);
        if(storageBuffer.buffer == old)
        {
          unallocated(storageBuffer, requiredSize);
          continue;
        }
      }
      else
      {
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
        if(!storageBuffer.buffer_usage.empty()
           && (storageBuffer.buffer_usage == "indirect_draw"
               || storageBuffer.buffer_usage == "indirect_draw_indexed"
               // "dispatch_args": holds a QRhiDispatchIndirectCommand for an
               // EXECUTION_MODEL TYPE "INDIRECT" pass; needs IndirectBuffer
               // usage for QRhiCommandBuffer::dispatchIndirect.
               || storageBuffer.buffer_usage == "dispatch_args"))
        {
          QRhi& rhi = *renderer.state.rhi;
          storageBuffer.buffer = rhi.newBuffer(
              QRhiBuffer::Static,
              QRhiBuffer::VertexBuffer | QRhiBuffer::StorageBuffer
                  | QRhiBuffer::IndirectBuffer,
              requiredSize);
          if(storageBuffer.buffer)
          {
            storageBuffer.buffer->setName(
                QStringLiteral("CSF_IndirectStorageBuffer_%1")
                    .arg(storageBuffer.name)
                    .toLocal8Bit());
            if(!storageBuffer.buffer->create())
            {
              delete storageBuffer.buffer;
              storageBuffer.buffer = nullptr;
            }
          }
        }
        else
#endif
        {
          storageBuffer.buffer
              = createStorageBuffer(
                    renderer, storageBuffer.name, storageBuffer.access, requiredSize)
                    .handle;
        }
      }
      if(!storageBuffer.buffer)
      {
        unallocated(storageBuffer, requiredSize);
        continue;
      }
      storageBuffer.size = requiredSize;
      storageBuffer.lastKnownSize = requiredSize;

      if(storageBuffer.buffer)
      {
        // Initialize buffer with zero data for predictable behavior
        QByteArray zeroData(requiredSize, 0);
        score::gfx::uploadStaticBufferWithStoredData(&res, storageBuffer.buffer, 0, std::move(zeroData));
      }

      buffersChanged = true;
    }
  }

  if(!m_storageUnallocated)
    m_warnedStorageUnallocated = false;

  // The previous-frame copy of a PERSISTENT buffer follows its size.
  for(auto& storageBuffer : m_storageBuffers)
  {
    if(!storageBuffer.persistent || !storageBuffer.buffer)
      continue;
    const int64_t size = storageBuffer.owned ? (int64_t)storageBuffer.buffer->size()
                                             : storageBuffer.size;
    if(size <= 0 || (storageBuffer.prev && storageBuffer.prev->size() == size))
      continue;
    if(storageBuffer.prev)
      renderer.releaseBuffer(storageBuffer.prev);
    storageBuffer.prev
        = createStorageBuffer(
              renderer, storageBuffer.name + "_prev", QStringLiteral("read_only"), size)
              .handle;
    if(storageBuffer.prev)
      score::gfx::uploadStaticBufferWithStoredData(
          &res, storageBuffer.prev, 0, QByteArray(size, 0));
    buffersChanged = true;
  }

  // SRBs will be recreated once at the end of update(), after all buffer
  // mutations (storage + geometry) are finalized. This prevents building
  // intermediate SRBs that reference stale/dangling buffer pointers.
}

// GLSL type → byte size lives in IsfBindingsBuilder.hpp
// (score::gfx::glslTypeSizeBytes for the bare type, std430ArrayStride for
// the per-element stride inside an std430 SSBO array — these differ for
// vec3, see header doc for the rationale). All call sites below resolve
// via ADL inside `namespace score::gfx`.

// Returns the byte size of one upstream-side element of an
// ossia::geometry attribute. For the user_struct format the producer
// carries the size out-of-line on `element_byte_size` (sizeof of the
// user-defined struct in std430); otherwise dispatches on the format
// enum.
static int geometryFormatSizeBytes(const ossia::geometry::attribute& a) noexcept
{
  using F = ossia::geometry::attribute;
  switch(a.format)
  {
    case F::float4: return 16;
    case F::float3: return 12;
    case F::float2: return 8;
    case F::float1: return 4;
    case F::unormbyte4: return 4;
    case F::unormbyte2: return 2;
    case F::unormbyte1: return 1;
    case F::uint4: return 16;
    case F::uint3: return 12;
    case F::uint2: return 8;
    case F::uint1: return 4;
    case F::sint4: return 16;
    case F::sint3: return 12;
    case F::sint2: return 8;
    case F::sint1: return 4;
    case F::half4: return 8;
    case F::half3: return 6;
    case F::half2: return 4;
    case F::half1: return 2;
    case F::user_struct: return (int)a.element_byte_size;
    case F::ubyte1: return 1;
    case F::sbyte1: return 1;
    case F::double1: return 8;
    default: return 4;
  }
}

//! The COLUMNS format code of an attribute (isf_emit_column_accessors), 0
//! for one a column cannot read: vectors and structs.
static uint32_t columnFormatCode(const ossia::geometry::attribute& a) noexcept
{
  using F = ossia::geometry::attribute;
  switch(a.format)
  {
    case F::float1: return 1;
    case F::double1: return 2;
    case F::half1: return 3;
    case F::sbyte1: return 4;
    case F::ubyte1: return 5;
    case F::sshort1: return 6;
    case F::ushort1: return 7;
    case F::sint1: return 8;
    case F::uint1: return 9;
    case F::unormbyte1: return 10;
    default: return 0;
  }
}

template <typename ColumnSlot>
static bool sameColumnLayout(const ColumnSlot& slot, const ossia::geometry& mesh) noexcept
{
  if(slot.column_attributes.size() != mesh.attributes.size()
     || slot.column_layout.size() != 2 * mesh.input.size() + mesh.bindings.size())
    return false;
  for(std::size_t i = 0; i < mesh.attributes.size(); i++)
  {
    const auto& a = mesh.attributes[i];
    const auto& c = slot.column_attributes[i];
    if(c.byte_offset != a.byte_offset || c.format != (int)a.format
       || c.binding != a.binding || c.semantic != (int)a.semantic || c.name != a.name)
      return false;
  }
  std::size_t k = 0;
  for(const auto& in : mesh.input)
  {
    if(slot.column_layout[k++] != in.buffer || slot.column_layout[k++] != in.byte_offset)
      return false;
  }
  for(const auto& b : mesh.bindings)
    if(slot.column_layout[k++] != (int64_t)b.byte_stride)
      return false;
  return true;
}

static std::pair<const void*, int64_t> columnBufferKey(const ossia::geometry::buffer& b) noexcept
{
  if(auto* g = ossia::get_if<ossia::geometry::gpu_buffer>(&b.data))
    return {g->handle, g->byte_size};
  return {nullptr, -1};
}

template <typename ColumnSlot>
static bool sameColumnBuffers(const ColumnSlot& slot, const ossia::geometry& mesh) noexcept
{
  if(slot.column_buffers.size() != mesh.buffers.size())
    return false;
  for(std::size_t i = 0; i < mesh.buffers.size(); i++)
    if(slot.column_buffers[i] != columnBufferKey(mesh.buffers[i]))
      return false;
  return true;
}

template <typename ColumnSlot>
static void storeColumnLayout(ColumnSlot& slot, const ossia::geometry& mesh)
{
  slot.column_attributes.resize(mesh.attributes.size());
  for(std::size_t i = 0; i < mesh.attributes.size(); i++)
  {
    const auto& a = mesh.attributes[i];
    auto& c = slot.column_attributes[i];
    c.name = a.name;
    c.byte_offset = a.byte_offset;
    c.format = (int)a.format;
    c.binding = a.binding;
    c.semantic = (int)a.semantic;
  }
  slot.column_layout.clear();
  for(const auto& in : mesh.input)
  {
    slot.column_layout.push_back(in.buffer);
    slot.column_layout.push_back(in.byte_offset);
  }
  for(const auto& b : mesh.bindings)
    slot.column_layout.push_back((int64_t)b.byte_stride);
  slot.column_buffers.clear();
  for(const auto& b : mesh.buffers)
    slot.column_buffers.push_back(columnBufferKey(b));
}

void RenderedCSFNode::resolveColumns(
    RenderList& renderer, QRhiResourceUpdateBatch& res, GeometryBinding& binding,
    const isf::geometry_input& geo, const ossia::geometry* mesh)
{
  GeometryBinding::AuxiliarySSBO* data{};
  GeometryBinding::AuxiliarySSBO* meta{};
  for(auto& aux : binding.auxiliary_ssbos)
  {
    if(aux.column_block == 1)
      data = &aux;
    else if(aux.column_block == 2)
      meta = &aux;
  }
  if(!data || !meta)
    return;

  // The geometry's layout: which attributes, where its buffers are.
  const bool sameBound = data->buffer == data->column_bound
                         && meta->buffer == meta->column_table_buffer && meta->buffer;
  if(mesh)
  {
    if(sameBound && data->column_from_mesh && sameColumnLayout(*data, *mesh)
       && sameColumnBuffers(*data, *mesh))
      return;
  }
  else if(sameBound && data->column_bound && !data->column_from_mesh)
  {
    // Already bound to the absent block.
    return;
  }

  // One uvec4 per declared column: byte offset of row 0, byte stride, format
  // code, 1 when both are word multiples. All zero: the column is absent.
  const std::size_t count = geo.columns.size();
  auto& table = m_columnTableScratch;
  table.assign(4 * count, 0u);
  QRhiBuffer* source{};
  int64_t sourceSize{};
  QString why;
  if(mesh)
  {
    for(std::size_t k = 0; k < count; k++)
    {
      const auto& name = geo.columns[k].name;
      const auto* attr = score::gfx::findGeometryAttribute(*mesh, name, "custom");
      if(!attr)
        continue;
      const auto col = [&] { return QString::fromStdString(name); };
      const uint32_t code = columnFormatCode(*attr);
      if(code == 0)
      {
        why = QStringLiteral("column %1 is not a scalar attribute").arg(col());
        continue;
      }
      const int b = attr->binding;
      if(b < 0 || b >= (int)mesh->input.size() || b >= (int)mesh->bindings.size())
        continue;
      const auto& in = mesh->input[b];
      if(in.buffer < 0 || in.buffer >= (int)mesh->buffers.size())
        continue;
      const auto* gpu
          = ossia::get_if<ossia::geometry::gpu_buffer>(&mesh->buffers[in.buffer].data);
      auto* buf = gpu ? static_cast<QRhiBuffer*>(gpu->handle) : nullptr;
      if(!buf)
      {
        why = QStringLiteral("column %1 is not in a GPU buffer").arg(col());
        continue;
      }
      if(!(buf->usage() & QRhiBuffer::StorageBuffer))
      {
        why = QStringLiteral("column %1 is in a buffer without StorageBuffer usage").arg(col());
        continue;
      }
      if(!source)
      {
        source = buf;
        sourceSize = gpu->byte_size;
      }
      else if(buf != source)
      {
        why = QStringLiteral("column %1 is in another buffer than the first column")
                  .arg(col());
        continue;
      }
      const int64_t offset = in.byte_offset + attr->byte_offset;
      const int64_t stride = mesh->bindings[b].byte_stride != 0
                                 ? mesh->bindings[b].byte_stride
                                 : geometryFormatSizeBytes(*attr);
      if(offset < 0 || offset > (int64_t)UINT32_MAX || stride > (int64_t)UINT32_MAX)
        continue;
      table[4 * k + 0] = (uint32_t)offset;
      table[4 * k + 1] = (uint32_t)stride;
      table[4 * k + 2] = code;
      table[4 * k + 3] = (offset % 4 == 0 && stride % 4 == 0) ? 1u : 0u;
    }
  }
  if(why != meta->column_refusal)
  {
    if(!why.isEmpty())
      qWarning().noquote() << "score.gfx: CSF COLUMNS of"
                           << QString::fromStdString(binding.input_name) << ":" << why
                           << "; it reads as absent";
    meta->column_refusal = why;
  }

  // The rows are read where they are: the upstream buffer itself is bound.
  if(source)
  {
    adoptIntoSlot(renderer, *data, source, sourceSize);
    data->offset = 0;
  }
  else if(!data->owned || !data->buffer)
  {
    releaseSlot(renderer, *data);
    auto* buf = renderer.state.rhi->newBuffer(
        QRhiBuffer::Static, QRhiBuffer::StorageBuffer, 16);
    buf->setName("CSF_ColumnsAbsent");
    if(buf->create())
    {
      const char zero[16]{};
      res.uploadStaticBuffer(buf, 0, 16, zero);
      data->buffer = buf;
      data->size = 16;
    }
    else
    {
      delete buf;
    }
    data->owned = true;
  }

  const int64_t tableBytes = (int64_t)(table.size() * sizeof(uint32_t));
  if(!meta->owned || !meta->buffer || meta->size < tableBytes)
  {
    releaseSlot(renderer, *meta);
    auto* buf = renderer.state.rhi->newBuffer(
        QRhiBuffer::Static, QRhiBuffer::StorageBuffer, tableBytes);
    buf->setName("CSF_ColumnTable");
    if(!buf->create())
    {
      delete buf;
      meta->owned = true;
      return;
    }
    meta->buffer = buf;
    meta->size = tableBytes;
    meta->owned = true;
  }
  const bool tableChanged = meta->column_table != table;
  if(meta->column_table_buffer != meta->buffer || tableChanged)
  {
    res.uploadStaticBuffer(meta->buffer, 0, tableBytes, table.data());
    ++renderer.registry().columnTableUploads.tables;
    renderer.registry().columnTableUploads.bytes += (uint64_t)tableBytes;
    meta->column_table = table;
    meta->column_table_buffer = meta->buffer;
  }
  // Only the table and whether it comes from an upstream specialize the
  // shader: a new buffer handle (a ping-pong upstream) does not.
  if(tableChanged || data->column_from_mesh != (mesh != nullptr))
    ++m_columnTablesGeneration;
  if(mesh)
    storeColumnLayout(*data, *mesh);
  else
  {
    data->column_attributes.clear();
    data->column_layout.clear();
    data->column_buffers.clear();
  }
  data->column_from_mesh = mesh != nullptr;
  data->column_bound = data->buffer;
}

static int64_t topologyTriangles(int topology, int64_t elements) noexcept
{
  switch(topology)
  {
    case ossia::geometry::triangles:
      return elements / 3;
    case ossia::geometry::triangle_strip:
    case ossia::geometry::triangle_fan:
      return elements >= 3 ? elements - 2 : 0;
    default:
      return 0;
  }
}

// The elements and triangles the draws of `mesh` reach as far as the CPU
// knows: its CPU draw commands, else its stored index or vertex count. GPU
// draw records may reach fewer.
static std::pair<int, int> drawCapacity(const ossia::geometry& mesh) noexcept
{
  int64_t elements = 0;
  int64_t triangles = 0;
  if(!mesh.cpu_draw_commands.empty())
  {
    for(const auto& c : mesh.cpu_draw_commands)
    {
      elements += c.index_or_vertex_count;
      triangles += topologyTriangles(mesh.topology, c.index_or_vertex_count);
    }
  }
  else
  {
    elements = std::max(0, mesh.index.buffer >= 0 ? mesh.indices : mesh.vertices);
    triangles = topologyTriangles(mesh.topology, elements);
  }
  constexpr int64_t max = std::numeric_limits<int>::max();
  return {int(std::min(elements, max)), int(std::min(triangles, max))};
}

void RenderedCSFNode::resolveRuntime(
    RenderList& renderer, QRhiResourceUpdateBatch& res, GeometryBinding& binding,
    const isf::geometry_input& geo, const ossia::geometry* mesh)
{
  auto& rhi = *renderer.state.rhi;
  const auto adoptSource = [&](QRhiBuffer*& slot, QRhiBuffer* buf) {
    if(slot == buf)
      return;
    if(slot)
      RenderList::dropAdoptedBuffer(rhi, slot);
    if(buf)
      RenderList::adoptBuffer(buf);
    slot = buf;
  };

  const bool indexed = mesh && mesh->index.buffer >= 0
                       && mesh->index.buffer < (int)mesh->buffers.size();
  const uint32_t attributes = geo.attributes.size();
  const uint32_t header = 8 + attributes;
  auto& words = m_runtimeScratch;
  words.assign(header, 0);
  words[6] = attributes;

  QRhiBuffer* drawSource = nullptr;
  int64_t drawBytes = 0;
  QRhiBuffer* countSource = nullptr;
  int64_t countOffset = 0;
  uint32_t records = 0;
  if(mesh)
  {
    words[0] = uint32_t(std::max(0, mesh->vertices));
    words[1] = uint32_t(mesh->topology);
    words[2] = !indexed ? 0 : mesh->index.format == decltype(mesh->index)::uint16 ? 2 : 4;
    words[3] = indexed ? uint32_t(std::max<int64_t>(0, mesh->index.byte_offset)) : 0;
    for(uint32_t a = 0; a < attributes; a++)
    {
      const auto& req = geo.attributes[a];
      const auto* attr = findGeometryAttribute(*mesh, req.name, req.semantic);
      words[8 + a] = attr && csfAttributeRefusal(*attr, req.type, n.m_descriptor).isEmpty();
    }

    if(mesh->indirect_count.handle)
    {
      // GPU draw records, copied every frame: they are what the GPU wrote.
      drawSource = static_cast<QRhiBuffer*>(mesh->indirect_count.handle);
      records = uint32_t(std::max<int64_t>(0, mesh->indirect_count.byte_size) / 20);
      drawBytes = int64_t(records) * 20;
      if(const auto* aux = mesh->find_auxiliary("_indirect_draw_count");
         aux && aux->buffer >= 0 && aux->buffer < (int)mesh->buffers.size()
         && aux->byte_offset >= 0 && aux->byte_offset % 4 == 0)
        if(const auto* gpu
           = ossia::get_if<ossia::geometry::gpu_buffer>(&mesh->buffers[aux->buffer].data);
           gpu && gpu->handle && gpu->byte_size >= aux->byte_offset + 4)
        {
          countSource = static_cast<QRhiBuffer*>(gpu->handle);
          countOffset = aux->byte_offset;
        }
    }
    else if(!mesh->cpu_draw_commands.empty())
    {
      for(const auto& c : mesh->cpu_draw_commands)
      {
        words.push_back(c.index_or_vertex_count);
        words.push_back(c.instance_count);
        words.push_back(c.first_index_or_vertex);
        words.push_back(indexed ? uint32_t(c.base_vertex) : c.first_instance);
        words.push_back(indexed ? c.first_instance : 0);
      }
      records = mesh->cpu_draw_commands.size();
    }
    else
    {
      words.push_back(uint32_t(std::max(0, indexed ? mesh->indices : mesh->vertices)));
      words.push_back(uint32_t(std::max(0, mesh->instances)));
      words.push_back(0);
      words.push_back(0);
      words.push_back(0);
      records = 1;
    }
    words[4] = records;
    words[5] = records;
  }
  adoptSource(binding.runtime_draw_source, drawSource);
  binding.runtime_draw_bytes = drawBytes;
  binding.runtime_draw_offset = int64_t(header) * 4;
  adoptSource(binding.runtime_count_source, countSource);
  binding.runtime_count_offset = countOffset;

  auto& info = binding.runtime_info;
  const int64_t size = std::max<int64_t>(16, (int64_t(header) + 5 * int64_t(records)) * 4);
  if(!info.buffer || info.size != size)
  {
    releaseSlot(renderer, info);
    info.buffer = rhi.newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer, size);
    info.buffer->setName("CSF_GeomRuntime");
    if(!info.buffer->create())
    {
      delete info.buffer;
      info.buffer = nullptr;
    }
    info.size = info.buffer ? size : 0;
    info.owned = true;
    binding.runtime_words.clear();
  }
  if(info.buffer && words != binding.runtime_words)
  {
    // A fresh buffer is zero-filled past the words too, so a stale record
    // never reads as a draw.
    if(binding.runtime_words.empty())
      RhiClearBuffer::clearBuffer(rhi, res, info.buffer, 0, (quint32)info.size);
    res.uploadStaticBuffer(info.buffer, 0, words.size() * 4, words.data());
    binding.runtime_words.assign(words.begin(), words.end());
  }

  auto& index = binding.runtime_index;
  const ossia::geometry::buffer* indexBuffer
      = indexed ? &mesh->buffers[mesh->index.buffer] : nullptr;
  const auto* gpu = indexBuffer
                        ? ossia::get_if<ossia::geometry::gpu_buffer>(&indexBuffer->data)
                        : nullptr;
  const auto* cpu = indexBuffer
                        ? ossia::get_if<ossia::geometry::cpu_buffer>(&indexBuffer->data)
                        : nullptr;
  const auto ownIndexCopy = [&](int64_t bytes) {
    const int64_t size = std::max<int64_t>(4, (bytes + 3) & ~int64_t(3));
    if(index.owned && index.buffer && index.size == size)
      return true;
    releaseSlot(renderer, index);
    index.buffer = rhi.newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer, size);
    index.buffer->setName("CSF_GeomRuntimeIndex");
    if(!index.buffer->create())
    {
      delete index.buffer;
      index.buffer = nullptr;
      index.size = 0;
      return false;
    }
    index.size = size;
    index.owned = true;
    binding.runtime_index_data = nullptr;
    RhiClearBuffer::clearBuffer(rhi, res, index.buffer, 0, (quint32)size);
    return true;
  };
  if(gpu && gpu->handle && gpu->byte_size > 0)
  {
    auto* buf = static_cast<QRhiBuffer*>(gpu->handle);
    binding.runtime_index_data = nullptr;
    if(buf->usage().testFlag(QRhiBuffer::StorageBuffer))
    {
      dropRestoreSource(renderer, index);
      adoptIntoSlot(renderer, index, buf, gpu->byte_size);
    }
    else if(ownIndexCopy(gpu->byte_size))
      setRestoreSource(renderer, index, buf, 0, gpu->byte_size);
  }
  else if(cpu && cpu->raw_data && cpu->byte_size > 0)
  {
    dropRestoreSource(renderer, index);
    if(ownIndexCopy(cpu->byte_size)
       && (binding.runtime_index_data != cpu->raw_data.get()
           || binding.runtime_index_bytes != cpu->byte_size || indexBuffer->dirty))
    {
      res.uploadStaticBuffer(index.buffer, 0, cpu->byte_size, cpu->raw_data.get());
      binding.runtime_index_data = cpu->raw_data.get();
      binding.runtime_index_bytes = cpu->byte_size;
    }
  }
  else
  {
    dropRestoreSource(renderer, index);
    releaseSlot(renderer, index);
    index.owned = true;
    binding.runtime_index_data = nullptr;
  }
}

static void releaseRuntime(score::gfx::RenderList& r, auto& binding) noexcept
{
  releaseSlot(r, binding.runtime_info);
  releaseSlot(r, binding.runtime_index);
  dropRestoreSource(r, binding.runtime_index);
  for(QRhiBuffer** src : {&binding.runtime_draw_source, &binding.runtime_count_source})
  {
    if(*src)
      score::gfx::RenderList::dropAdoptedBuffer(*r.state.rhi, *src);
    *src = nullptr;
  }
  binding.runtime_words.clear();
  binding.runtime_index_data = nullptr;
}

void RenderedCSFNode::updateWriteOnlyAttribute(
    RenderList& renderer, QRhiResourceUpdateBatch& res, GeometryBinding& binding,
    int index, const isf::geometry_input::attribute_request& req,
    const ossia::geometry& mesh)
{
  auto& ssbo = binding.attribute_ssbos[index];
  const auto* upstream = score::gfx::findGeometryAttribute(mesh, req.name, req.semantic);
  const int64_t stride = std430ArrayStride(req.type, n.m_descriptor);

  int64_t count = ssbo.per_instance ? mesh.instances : mesh.vertices;
  if(binding.has_vertex_count_spec || binding.has_instance_count_spec)
  {
    count = ssbo.per_instance ? binding.instance_count : binding.vertex_count;
  }
  else if(
      upstream && upstream->binding >= 0 && upstream->binding < (int)mesh.input.size()
      && upstream->binding < (int)mesh.bindings.size()
      && mesh.bindings[upstream->binding].byte_stride == stride)
  {
    // The commands of a scene may draw any element the upstream's buffer has.
    const auto& in = mesh.input[upstream->binding];
    if(ossia::valid_index(in.buffer, mesh.buffers))
      if(auto* gpu
         = ossia::get_if<ossia::geometry::gpu_buffer>(&mesh.buffers[in.buffer].data))
        count = std::max<int64_t>(
            count, (gpu->byte_size - in.byte_offset - upstream->byte_offset) / stride);
  }

  // Not while the shader is switched off, nor once it has been for a while:
  // for the 22 million instances of a large scene, six attributes are 2 GB.
  // Nothing downstream has the buffer then, the upstream's geometry goes on.
  const bool released = m_framesOff >= kReleaseOutputsAfter;
  if(released)
    count = 1;

  const int64_t needed = stride * std::max<int64_t>(count, 1);
  const bool fallback = !upstream;
  const bool defaults = fallback && !req.default_value.empty();
  if(ssbo.owned && ssbo.buffer && ssbo.size == needed && (ssbo.fallback || !defaults))
  {
    ssbo.fallback = fallback;
    return;
  }

  releaseSlot(renderer, ssbo);
  if(released)
    binding.outputGeometry = {};
  ssbo.owned = true;
  ssbo.fallback = fallback;
  ssbo.lastUploadSrc = nullptr;
  auto* buf = renderer.state.rhi->newBuffer(
      QRhiBuffer::Static, QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer, needed);
  buf->setName(QByteArray("CSF_GeomWrite_") + req.name.c_str());
  if(!buf->create())
  {
    qWarning() << "CSF: could not create" << needed << "bytes for the attribute"
               << req.name.c_str();
    delete buf;
    return;
  }
  if(defaults)
    res.uploadStaticBuffer(
        buf, 0, needed, attributeFallbackData(req, needed, stride).constData());
  else
    RhiClearBuffer::clearBuffer(*renderer.state.rhi, res, buf, 0, (quint32)needed);
  ssbo.buffer = buf;
  ssbo.size = needed;
}

void RenderedCSFNode::updateGeometryBindings(
    RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  for(auto& binding : m_geometryBindings)
  {
    for(auto& ssbo : binding.attribute_ssbos)
    {
      ssbo.restore_seen = false;
      ssbo.scatter_seen = false;
    }
    for(auto& aux : binding.auxiliary_ssbos)
      aux.restore_seen = false;
  }

  // Pre-pass: populate vertex/instance counts from upstream for ALL bindings first,
  // so that expression resolution (e.g. $VERTEX_COUNT_geoIn) can reference any binding.
  {
    int pre_idx = 0;
    for(const auto& input : n.m_descriptor.inputs)
    {
      auto* geo_input = ossia::get_if<isf::geometry_input>(&input.data);
      if(!geo_input)
        continue;
      if(pre_idx >= (int)m_geometryBindings.size())
        break;
      auto& binding = m_geometryBindings[pre_idx];
      const auto* mesh = upstreamMesh(binding.input_port_index);
      if(mesh && !binding.has_vertex_count_spec)
      {
        binding.vertex_count = mesh->vertices;
        if(mesh->instances > 0)
          binding.instance_count = mesh->instances;
      }
      else if(!mesh && !binding.has_vertex_count_spec)
      {
        // No producer, or it left: its elements left with it.
        binding.vertex_count = 0;
        if(!binding.has_instance_count_spec)
          binding.instance_count = 1;
      }
      if(mesh)
      {
        std::tie(binding.element_count, binding.triangle_count) = drawCapacity(*mesh);
      }
      else
      {
        const auto& t = geo_input->topology;
        const int topology = t.empty() || t == "triangles" ? ossia::geometry::triangles
                             : t == "triangle_strip"       ? ossia::geometry::triangle_strip
                             : t == "triangle_fan"         ? ossia::geometry::triangle_fan
                                                           : ossia::geometry::points;
        binding.element_count = std::max(0, binding.vertex_count);
        binding.triangle_count = int(topologyTriangles(topology, binding.element_count));
      }
      pre_idx++;
    }
  }

  int geo_binding_idx = 0;

  for(const auto& input : n.m_descriptor.inputs)
  {
    auto* geo_input = ossia::get_if<isf::geometry_input>(&input.data);
    if(!geo_input)
      continue;

    if(geo_binding_idx >= (int)m_geometryBindings.size())
      break;

    auto& binding = m_geometryBindings[geo_binding_idx];

    // A compute shader reads one geometry per input: with several cables, the
    // first stored one is read and the others are dropped.
    if(binding.input_port_index >= 0 && binding.input_port_index < (int)n.input.size())
    {
      const auto cables = n.input[binding.input_port_index]->edges.size();
      if(cables > 1 && !std::exchange(binding.warned_multiple_cables, true))
        qWarning() << "CSF: geometry input" << QString::fromStdString(input.name) << "has"
                   << cables << "cables; only one geometry is read";
      else if(cables <= 1)
        binding.warned_multiple_cables = false;
    }

    // Per-binding upstream lookup: use this binding's port index
    bool binding_has_upstream = false;
    const ossia::geometry* upstream_mesh = nullptr;
    if(binding.input_port_index >= 0)
    {
      if(auto* mesh = upstreamMesh(binding.input_port_index))
      {
        binding_has_upstream = true;
        upstream_mesh = mesh;
      }
    }
    if(binding.runtime)
      resolveRuntime(renderer, res, binding, *geo_input, upstream_mesh);

    bool in_place = geo_input->persistent;
    if(!in_place && binding.input_port_index >= 0
       && binding.input_port_index < (int)node.input.size())
    {
      const auto generation = Edge::generation.load(std::memory_order_relaxed);
      if(binding.closesCycleGeneration != generation)
      {
        binding.closesCycle
            = inputClosesCycle(node, *node.input[binding.input_port_index]);
        binding.closesCycleGeneration = generation;
      }
      in_place = binding.closesCycle;
    }


    // Resolve vertex_count expression if specified
    if(binding.has_vertex_count_spec)
    {
      int count = resolveCountExpression(geo_input->vertex_count, *geo_input, "vertex_count");
      if(count > 0)
        binding.vertex_count = count;
    }

    // Resolve instance_count expression if specified
    if(binding.has_instance_count_spec)
    {
      int ic = resolveCountExpression(geo_input->instance_count, *geo_input, "instance_count");
      if(ic > 0)
        binding.instance_count = ic;
    }

    // Detect feedback receiver: a GENERATOR (has vertex_count_spec) that receives
    // upstream geometry ON ITS OWN PORT. Only then is it a feedback loop.
    // Bindings whose port receives external data (from a different node) should
    // NOT be marked as feedback receivers.
    if(binding.has_vertex_count_spec && binding_has_upstream && !binding.is_feedback_receiver)
    {
      // Heuristic: check if the upstream buffer pointers match our OWN (owned)
      // SSBOs. If they do, this is genuine feedback (our own output looped back).
      // If the matching buffer is merely ADOPTED from upstream (ssbo.owned==false),
      // this is a linear chain where last frame's adoption left ssbo.buffer pointing
      // at the upstream node's buffer — that must NOT be treated as self-feedback.
      bool is_self_feedback = false;
      if(upstream_mesh)
      {
        for(const auto& up_attr : upstream_mesh->attributes)
        {
          if(up_attr.binding < 0 || up_attr.binding >= (int)upstream_mesh->buffers.size())
            continue;
          const auto& up_buf = upstream_mesh->buffers[up_attr.binding];
          if(auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&up_buf.data))
          {
            if(gpu->handle)
            {
              // Check if this GPU handle matches one of our own SSBOs
              for(const auto& ssbo : binding.attribute_ssbos)
              {
                if(ssbo.owned
                   && ssbo.buffer == static_cast<QRhiBuffer*>(gpu->handle))
                {
                  is_self_feedback = true;
                  break;
                }
              }
              if(is_self_feedback)
                break;
            }
          }
        }
      }


      if(is_self_feedback)
      {
        binding.is_feedback_receiver = true;
        binding.pending_initial_copy = true;
        for(int attr_idx = 0; attr_idx < (int)geo_input->attributes.size(); attr_idx++)
        {
          if(attr_idx >= (int)binding.attribute_ssbos.size())
            break;
          const auto& req = geo_input->attributes[attr_idx];
          auto& ssbo = binding.attribute_ssbos[attr_idx];
          if(ssbo.read_buffer && ssbo.read_buffer_is_snapshot)
          {
            renderer.releaseBuffer(ssbo.read_buffer);
            ssbo.read_buffer = nullptr;
            ssbo.read_buffer_is_snapshot = false;
          }
          if(req.access == "read_write" && !ssbo.read_buffer)
          {
            const int64_t elem_stride = std430ArrayStride(req.type, n.m_descriptor);
            const int count = ssbo.per_instance ? binding.instance_count : binding.vertex_count;
            const int64_t buf_size = elem_stride * count;
            if(buf_size > 0)
            {
              auto* buf = renderer.state.rhi->newBuffer(
                  QRhiBuffer::Static,
                  QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer, buf_size);
              buf->setName(QByteArray("CSF_GeomPP_") + req.name.c_str());
              buf->create();
              QByteArray zero(buf_size, 0);
              res.uploadStaticBuffer(buf, 0, buf_size, zero.constData());
              ssbo.read_buffer = buf;
            }
          }
        }

        // Auxiliary SSBOs get no ping-pong half: the shader's `_in`, `_out` and
        // bare names all alias the one binding, so a feedback receiver's
        // auxiliary is one buffer that keeps its contents from frame to frame.
        // A twin swapped every frame showed the shader its real buffer one
        // frame and a zeroed copy the next (shader board C45).
      }
    }

    if(!binding_has_upstream)
    {
      resolveColumns(renderer, res, binding, *geo_input, nullptr);
      // No upstream geometry on this binding's port: never wired, or the
      // producer was just removed. Unowned pointers adopted from a departed
      // upstream may already be DANGLING -- reconcile /
      // removeNodeFromRenderLists destroys the producer renderer's buffers
      // before our next update() -- so they must be dropped here for EVERY
      // binding, not only the !has_vertex_count_spec case: keeping them on a
      // binding with a vertex-count expression crashes the recreated SRB in
      // setShaderResources
      // (tests/gfx/GfxGeometryProducerRemoval.cpp). Each dropped pointer is
      // replaced by an owned zero-filled buffer of the same size (same
      // treatment as the attribute-not-found fallback below) so the SRB
      // stays complete and the dispatch stays valid -- a pass that has a
      // count of its own then reads zeros until a new producer arrives.
      const auto orphan = [&](auto& ssbo, const char* kind) {
        if(ssbo.owned)
          return;
        releaseSlot(renderer, ssbo);
        // An AUXILIARY declared as a uniform block is bound as a UBO: the
        // fallback must have that usage (and UBO alignment), like the regular
        // auxiliary allocation, or QRhi asserts on the binding (Vulkan:
        // qrhivulkan.cpp "m_usage.testFlag(UniformBuffer)",
        // examples/3d/3dgs.score after its producer is removed).
        bool uniform = false;
        if constexpr(requires { ssbo.is_uniform; })
          uniform = ssbo.is_uniform;
        const int64_t sz = std::max<int64_t>(ssbo.size, uniform ? 256 : 16);
        auto* buf = renderer.state.rhi->newBuffer(
            QRhiBuffer::Static,
            uniform ? QRhiBuffer::UsageFlags{QRhiBuffer::UniformBuffer}
                    : QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer,
            sz);
        buf->setName(QByteArray("CSF_GeomOrphanFallback_") + kind);
        if(buf->create())
        {
          QByteArray zero(sz, 0);
          res.uploadStaticBuffer(buf, 0, sz, zero.constData());
          ssbo.buffer = buf;
          ssbo.size = sz;
        }
        else
        {
          delete buf;
          ssbo.buffer = nullptr;
        }
        ssbo.owned = true;
      };
      for(std::size_t a = 0; a < binding.attribute_ssbos.size(); a++)
      {
        auto& ssbo = binding.attribute_ssbos[a];
        const bool borrowed = ssbo.buffer && !ssbo.owned;
        orphan(ssbo, "attr");
        if(borrowed)
          ssbo.fallback = true;
        if(a >= geo_input->attributes.size())
          continue;
        const auto& req = geo_input->attributes[a];
        if(!req.default_value.empty() && ssbo.buffer && ssbo.owned
           && (borrowed || !ssbo.fallback))
        {
          const QByteArray data = attributeFallbackData(
              req, ssbo.size, std430ArrayStride(req.type, n.m_descriptor));
          res.uploadStaticBuffer(ssbo.buffer, 0, ssbo.size, data.constData());
          ssbo.fallback = true;
          ssbo.lastUploadSrc = nullptr;
        }
      }
      for(auto& aux : binding.auxiliary_ssbos)
        orphan(aux, "aux");
      if(!binding.has_vertex_count_spec)
      {
        geo_binding_idx++;
        continue;
      }
    }

    if(binding_has_upstream && upstream_mesh)
    {
      const auto& mesh = *upstream_mesh;
      if(!binding.has_vertex_count_spec)
        binding.vertex_count = mesh.vertices;

      // For each attribute the shader declared interest in
      for(int attr_idx = 0; attr_idx < (int)geo_input->attributes.size(); attr_idx++)
      {
        if(attr_idx >= (int)binding.attribute_ssbos.size())
          break;

        const auto& req = geo_input->attributes[attr_idx];
        auto& ssbo = binding.attribute_ssbos[attr_idx];

        if(req.access == "write_only" && !in_place && !binding.is_feedback_receiver)
        {
          updateWriteOnlyAttribute(renderer, res, binding, attr_idx, req, mesh);
          continue;
        }

        // Match against upstream geometry — same 3-stage cascade as raw
        // raster (findGeometryAttribute in Utils.cpp). The display_name
        // stage handles `{ NAME: "position", SEMANTIC: "custom" }` falling
        // back to the real position attribute when no shadowing custom one
        // exists.
        const ossia::geometry::attribute* geo_attr
            = score::gfx::findGeometryAttribute(mesh, req.name, req.semantic);

        // An attribute whose element type the declaration cannot read is
        // treated as absent: the shader reads zeros, not reinterpreted bytes.
        if(geo_attr)
        {
          const QString why = csfAttributeRefusal(*geo_attr, req.type, n.m_descriptor);
          auto& said = m_uniformRefusals[input.name + "." + req.name];
          if(!why.isEmpty())
          {
            if(why != said)
              qWarning().noquote() << "score.gfx: CSF attribute"
                                   << QString::fromStdString(req.name) << why;
            geo_attr = nullptr;
          }
          said = why;
        }

        if(!geo_attr)
        {
          // Create or keep a fallback buffer of zeros or of the DEFAULT.
          // std430ArrayStride ensures vec3 attributes get 16-byte stride to
          // match what the shader's `T array[]` SSBO actually reads in std430.
          // A slot still holding an earlier upstream's data, or its buffer, is
          // replaced when the shader only reads it, or reads it from a DEFAULT:
          // that data would read as present.
          const int64_t elem_stride = std430ArrayStride(req.type, n.m_descriptor);
          const int fallback_count = ssbo.per_instance ? std::max(1, mesh.instances) : std::max(1, mesh.vertices);
          const int64_t needed = elem_stride * fallback_count;
          const bool stale
              = !ssbo.fallback && !binding.is_feedback_receiver
                && (req.access == "read_only" || !req.default_value.empty());
          if(!ssbo.buffer || ssbo.size < needed || stale)
          {
            if(req.required && req.access == "read_only")
              qWarning() << "CSF geometry: required read_only attribute"
                         << req.name.c_str() << "not found"
                         << "(semantic=" << req.semantic.c_str() << ")";

            releaseSlot(renderer, ssbo);
            auto* buf = renderer.state.rhi->newBuffer(
                QRhiBuffer::Static,
                QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer, needed);
            buf->setName(QByteArray("CSF_GeomFallback_") + req.name.c_str());
            buf->create();
            const QByteArray zero = attributeFallbackData(req, needed, elem_stride);
            res.uploadStaticBuffer(buf, 0, needed, zero.constData());
            ssbo.buffer = buf;
            ssbo.size = needed;
            ssbo.owned = true;
            ssbo.fallback = true;
            ssbo.lastUploadSrc = nullptr;

            // Keep read_buffer in sync for feedback receivers
            if(ssbo.read_buffer)
            {
              ssbo.read_buffer = regrowBuffer(renderer, ssbo.read_buffer, needed);
              res.uploadStaticBuffer(ssbo.read_buffer, 0, needed, zero.constData());
            }
          }
          continue;
        }

        // Found the attribute — extract its buffer data.
        // The attribute's binding index maps to a binding (stride/classification)
        // and an input entry (which buffer + byte offset within that buffer).
        ssbo.fallback = false;
        const int binding_idx = geo_attr->binding;
        if(binding_idx < 0 || binding_idx >= (int)mesh.input.size())
          continue;

        const auto& geo_inp = mesh.input[binding_idx];
        const int buf_idx = geo_inp.buffer;
        if(buf_idx < 0 || buf_idx >= (int)mesh.buffers.size())
          continue;

        const int64_t input_byte_offset = geo_inp.byte_offset;
        const auto& geo_buf = mesh.buffers[buf_idx];
        const auto& geo_bind = (binding_idx < (int)mesh.bindings.size())
                                   ? mesh.bindings[binding_idx]
                                   : mesh.bindings[0];

        const int attr_size = geometryFormatSizeBytes(*geo_attr);
        const int64_t csf_elem_stride = std430ArrayStride(req.type, n.m_descriptor);
        const int stride = geo_bind.byte_stride;
        // SoA upstream is bindable directly when the binding stride matches
        // either the bare attribute size (tightly-packed mesh vertex buffer)
        // or the std430 element stride (CSF SSBO output, vec3-padded). Both
        // shapes are valid sources for an std430 SSBO consumer.
        const bool is_soa = (stride == 0 || stride == attr_size
                             || stride == (int)csf_elem_stride);

        if(auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&geo_buf.data))
        {
          const int elem_size = glslTypeSizeBytes(req.type, n.m_descriptor);
          // Data whose elements are not csf_elem_stride apart (a tightly
          // packed float3, an interleaved buffer), or not stored as the
          // declared type reads it (bytes, halves, integers declared vec*:
          // shader board C40), is repacked on the GPU.
          const int src_stride = stride != 0 ? stride : attr_size;
          const int64_t src_offset = input_byte_offset + geo_attr->byte_offset;
          const auto scatter_src = scatterSource(*geo_attr);
          const auto scatter_dst = scatterDestination(req.type);
          const bool converts
              = scatter_src && scatter_dst && scatterConverts(*scatter_src, *scatter_dst);
          const bool repack = scatter_src && scatter_dst
                              && (src_stride != (int)csf_elem_stride || converts);
          if(repack && gpu->handle && m_gpuScatterAvailable && src_offset >= 0
             && (static_cast<QRhiBuffer*>(gpu->handle)->usage() & QRhiBuffer::StorageBuffer))
          {
            if(binding.is_feedback_receiver && req.access == "read_write")
              continue;

            auto* rhi_buf = static_cast<QRhiBuffer*>(gpu->handle);
            const int data_count = ssbo.per_instance ? mesh.instances : mesh.vertices;
            const int count = (binding.has_vertex_count_spec || binding.has_instance_count_spec)
                                  ? (ssbo.per_instance ? binding.instance_count
                                                       : binding.vertex_count)
                                  : data_count;
            const int64_t available
                = gpu->byte_size >= src_offset + attr_size
                      ? (gpu->byte_size - src_offset - attr_size) / src_stride + 1
                      : 0;
            const int64_t needed = csf_elem_stride * std::max(count, 1);
            if(!ssbo.owned || !ssbo.buffer || ssbo.size != needed)
            {
              releaseSlot(renderer, ssbo);
              auto* buf = renderer.state.rhi->newBuffer(
                  QRhiBuffer::Static,
                  QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer, needed);
              buf->setName(QByteArray("CSF_GeomRepack_") + req.name.c_str());
              if(!buf->create())
              {
                delete buf;
                ssbo.owned = true;
                continue;
              }
              RhiClearBuffer::clearBuffer(*renderer.state.rhi, res, buf, 0, (quint32)needed);
              ssbo.buffer = buf;
              ssbo.size = needed;
              ssbo.owned = true;
              if(ssbo.read_buffer)
              {
                ssbo.read_buffer = regrowBuffer(renderer, ssbo.read_buffer, needed);
                RhiClearBuffer::clearBuffer(
                    *renderer.state.rhi, res, ssbo.read_buffer, 0, (quint32)needed);
              }
            }

            // Of a geometry worked on in place: see updateWriteOnlyAttribute.
            if(req.access == "write_only")
            {
              ssbo.scatterPending = false;
              ssbo.lastUploadSrc = nullptr;
              continue;
            }

            // Every frame, like the copy a read_write attribute works on.
            setScatterSource(renderer, ssbo, rhi_buf);
            ssbo.scatterParams = GPUBufferScatter::Params{
                .staging = rhi_buf,
                .output = ssbo.buffer,
                .element_count = (uint32_t)std::min<int64_t>(count, available),
                .src_components = scatter_src->components,
                .dst_components = (uint32_t)(elem_size / sizeof(float)),
                .src_stride_bytes = (uint32_t)src_stride,
                .src_offset_bytes = (uint32_t)src_offset,
                .dst_stride_floats = (uint32_t)(csf_elem_stride / sizeof(float)),
                .src_format = scatter_src->format,
                .dst_kind = *scatter_dst,
            };
            if(!ssbo.scatterOp.srb)
              ssbo.scatterOp = m_gpuScatter.prepare(*renderer.state.rhi, ssbo.scatterParams);
            ssbo.scatterPending = true;
            ssbo.lastUploadSrc = nullptr;
            continue;
          }
          if(!repack && is_soa && gpu->handle
             && (attr_size == elem_size || stride == (int)csf_elem_stride))
          {
            // SoA GPU buffer with matching element size: bind directly (zero-copy)
            auto* rhi_buf = static_cast<QRhiBuffer*>(gpu->handle);

            // If this node has a vertex_count_spec ($USER), its own SSBOs are
            // authoritative. Don't replace a properly-sized owned buffer with
            // an undersized upstream one (happens on the first frame of a
            // feedback loop when the downstream node hasn't produced data yet).
            if(binding.has_vertex_count_spec && ssbo.owned && ssbo.buffer)
            {
              const int attr_count = ssbo.per_instance ? binding.instance_count : binding.vertex_count;
              const int64_t needed = csf_elem_stride * attr_count;
              if(needed > 0 && gpu->byte_size < needed)
              {
                continue;
              }
            }

            // For feedback receivers, never adopt upstream buffers for read_write
            // attributes. The node uses its own ping-pong pair; upstream data is
            // this node's own previous output routed through feedback.
            if(binding.is_feedback_receiver && req.access == "read_write")
            {
              continue;
            }

            const int64_t region_offset = input_byte_offset + geo_attr->byte_offset;
            if(req.access == "read_write" && !in_place && rhi_buf != ssbo.read_buffer
               && (!ssbo.owned || rhi_buf != ssbo.buffer))
            {
              const int64_t region_size = std::min<int64_t>(
                  gpu->byte_size, rhi_buf->size()) - region_offset;
              if(region_offset < 0 || region_size <= 0)
                continue;
              int64_t owned_size = region_size;
              if(binding.has_vertex_count_spec)
              {
                const int attr_count = ssbo.per_instance ? binding.instance_count
                                                         : binding.vertex_count;
                if(attr_count > 0)
                  owned_size = csf_elem_stride * attr_count;
              }
              if(!ssbo.owned || !ssbo.buffer || ssbo.size != owned_size)
              {
                releaseSlot(renderer, ssbo);
                auto* buf = renderer.state.rhi->newBuffer(
                    QRhiBuffer::Static,
                    QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer, owned_size);
                buf->setName(QByteArray("CSF_GeomRestore_") + req.name.c_str());
                if(!buf->create())
                {
                  delete buf;
                  ssbo.owned = true;
                  continue;
                }
                ssbo.buffer = buf;
                ssbo.size = owned_size;
                ssbo.owned = true;
                if(ssbo.read_buffer)
                {
                  ssbo.read_buffer = regrowBuffer(renderer, ssbo.read_buffer, owned_size);
                  RhiClearBuffer::clearBuffer(
                      *renderer.state.rhi, res, ssbo.read_buffer, 0, (quint32)owned_size);
                }
              }
              setRestoreSource(
                  renderer, ssbo, rhi_buf, region_offset,
                  std::min(region_size, owned_size));
              ssbo.lastUploadSrc = nullptr;
              continue;
            }

            // Size too, not just the handle: a producer can publish the
            // buffer one frame before it fills it, keeping the same
            // QRhiBuffer while byte_size goes 0 -> n. Comparing handles alone
            // leaves the slot advertising size 0 for the rest of the run, and
            // every consumer downstream sees an empty attribute.
            if(ssbo.buffer != rhi_buf || ssbo.size != (int64_t)gpu->byte_size)
            {
              adoptIntoSlot(renderer, ssbo, rhi_buf, gpu->byte_size);
              ssbo.lastUploadSrc = nullptr;
            }
            ssbo.offset = region_offset;
            continue;
          }
          // A format the repack has no decoder for, or a source it cannot read
          // (not a storage buffer, no compute): read as zeros, one per
          // element, rather than bound misaligned.
          qWarning() << "CSF geometry: cannot repack the GPU attribute"
                      << req.name.c_str()
                      << "(upstream_size=" << attr_size << "shader_size=" << elem_size
                      << "stride=" << stride << ")";
          const int fallback_count = ssbo.per_instance ? std::max(1, mesh.instances)
                                                       : std::max(1, mesh.vertices);
          const int64_t needed = csf_elem_stride * fallback_count;
          if(!ssbo.owned || !ssbo.buffer || ssbo.size != needed)
          {
            releaseSlot(renderer, ssbo);
            auto* buf = renderer.state.rhi->newBuffer(
                QRhiBuffer::Static,
                QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer, needed);
            buf->setName(QByteArray("CSF_GeomFallback_") + req.name.c_str());
            if(!buf->create())
            {
              delete buf;
              ssbo.owned = true;
              continue;
            }
            RhiClearBuffer::clearBuffer(*renderer.state.rhi, res, buf, 0, (quint32)needed);
            ssbo.buffer = buf;
            ssbo.size = needed;
            ssbo.owned = true;
            if(ssbo.read_buffer)
            {
              ssbo.read_buffer = regrowBuffer(renderer, ssbo.read_buffer, needed);
              RhiClearBuffer::clearBuffer(
                  *renderer.state.rhi, res, ssbo.read_buffer, 0, (quint32)needed);
            }
          }
          ssbo.offset = 0;
          ssbo.lastUploadSrc = nullptr;
          continue;
        }

        if(auto* cpu = ossia::get_if<ossia::geometry::cpu_buffer>(&geo_buf.data))
        {
          if(!cpu->raw_data || cpu->byte_size <= 0)
            continue;

          const auto* src = static_cast<const char*>(cpu->raw_data.get());
          const int64_t elem_size = glslTypeSizeBytes(req.type, n.m_descriptor);
          const int64_t elem_stride = std430ArrayStride(req.type, n.m_descriptor);
          const int data_count = ssbo.per_instance ? mesh.instances : mesh.vertices;
          const int64_t needed = elem_stride * data_count;

          // Skip re-upload if we already own a correctly-sized buffer
          // and the upstream data hasn't changed (same CPU pointer as last upload).
          // This avoids expensive per-frame scatter+upload for static geometry.
          if(ssbo.buffer && ssbo.owned && ssbo.size >= needed && ssbo.lastUploadSrc == src)
          {
            if(req.access != "read_write" || binding.is_feedback_receiver)
              continue;
            if(ssbo.scatterStaging && ssbo.scatterOp.srb
               && ssbo.scatterParams.output == ssbo.buffer)
            {
              ssbo.scatterPending = true;
              continue;
            }
          }

          // Create or resize the SSBO
          if(!ssbo.buffer || ssbo.size < needed || !ssbo.owned)
          {
            releaseSlot(renderer, ssbo);
            auto* buf = renderer.state.rhi->newBuffer(
                QRhiBuffer::Static,
                QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer, needed);
            buf->setName(QByteArray("CSF_Geom_") + req.name.c_str());
            buf->create();
            ssbo.buffer = buf;
            ssbo.size = needed;
            ssbo.owned = true;

            // Resize read_buffer to keep both halves the same size. Otherwise
            // after the swap, ssbo.buffer would be the old undersized
            // read_buffer while ssbo.size reflects the new size, causing buffer
            // overruns. The grown region is zeroed: nothing else initialises it
            // before a swap makes it the live buffer.
            if(ssbo.read_buffer)
            {
              ssbo.read_buffer = regrowBuffer(renderer, ssbo.read_buffer, needed);
              RhiClearBuffer::clearBuffer(*renderer.state.rhi, res, ssbo.read_buffer, 0, (quint32)needed);
            }
          }

          // Total byte offset into the buffer: input entry offset + attribute offset within stride
          const int64_t base_offset = input_byte_offset + geo_attr->byte_offset;

          // Direct upload only when source and destination strides match
          // exactly. For vec3 attributes, that means upstream must already
          // be std430-strided (16 bytes per element) — a tightly-packed
          // upstream vec3 (stride 12) routes through scatter so the
          // destination's 4-byte trailing padding stays zeroed.
          // Bytes, halves or integers declared vec* (or the reverse) are
          // decoded by the scatter, never uploaded as is (C40). A layout it
          // cannot decode keeps the float-word copy.
          const auto scatter_src = scatterSource(*geo_attr);
          const auto scatter_dst = scatterDestination(req.type);
          const bool converts
              = scatter_src && scatter_dst && scatterConverts(*scatter_src, *scatter_dst);
          const int src_stride = stride != 0 ? stride : attr_size;
          const GPUBufferScatter::Params cpuScatter{
              .element_count = (uint32_t)data_count,
              .src_components = scatter_src && scatter_dst
                                    ? scatter_src->components
                                    : (uint32_t)(attr_size / sizeof(float)),
              .dst_components = (uint32_t)(elem_size / sizeof(float)),
              .src_stride_bytes = (uint32_t)src_stride,
              .src_offset_bytes = (uint32_t)base_offset,
              .dst_stride_floats = (uint32_t)(elem_stride / sizeof(float)),
              .src_format = scatter_src && scatter_dst
                                ? scatter_src->format
                                : GPUBufferScatter::SourceFormat::Float32,
              .dst_kind = scatter_dst.value_or(GPUBufferScatter::DestinationKind::Float),
          };

          if(is_soa && (int64_t)stride == elem_stride && !converts)
          {
            // SoA CPU buffer with matching stride: upload directly
            const int64_t upload_size = std::min(needed, cpu->byte_size - base_offset);
            if(upload_size > 0)
              res.uploadStaticBuffer(ssbo.buffer, 0, upload_size, src + base_offset);
          }
          else if(m_gpuScatterAvailable)
          {
            // GPU scatter: upload raw data to staging SSBO, dispatch compute to convert.
            // This avoids expensive per-element CPU memcpy for large point clouds.
            const int64_t raw_size = (int64_t)data_count * src_stride;
            const int64_t staging_needed = base_offset + raw_size;

            if(!ssbo.scatterStaging || ssbo.scatterStagingSize < staging_needed)
            {
              delete ssbo.scatterStaging;
              ssbo.scatterStaging = renderer.state.rhi->newBuffer(
                  QRhiBuffer::Static, QRhiBuffer::StorageBuffer, staging_needed);
              ssbo.scatterStaging->setName(QByteArray("CSF_ScatterStaging_") + req.name.c_str());
              ssbo.scatterStaging->create();
              ssbo.scatterStagingSize = staging_needed;
            }

            // Bulk upload the raw CPU data as-is (no per-element processing)
            const int64_t upload_size = std::min(staging_needed, cpu->byte_size);
            res.uploadStaticBuffer(ssbo.scatterStaging, 0, upload_size, src);

            // The scatter compute lays out destination elements elem_stride
            // apart: for vec3 in std430 that is 12 bytes of data inside the
            // 16-byte stride.
            ssbo.scatterParams = cpuScatter;
            ssbo.scatterParams.staging = ssbo.scatterStaging;
            ssbo.scatterParams.output = ssbo.buffer;

            if(!ssbo.scatterOp.srb)
              ssbo.scatterOp = m_gpuScatter.prepare(*renderer.state.rhi, ssbo.scatterParams);

            ssbo.scatterPending = true;
          }
          else
          {
            // CPU fallback (no compute shaders): the same decoding as the
            // scatter shader. Destination slots are elem_stride bytes apart;
            // any trailing std430 padding stays zero.
            QByteArray scattered(needed, 0);
            GPUBufferScatter::scatterOnCpu(
                cpuScatter, src, cpu->byte_size, scattered.data(), needed);
            res.uploadStaticBuffer(ssbo.buffer, 0, needed, scattered.constData());
          }
          ssbo.lastUploadSrc = src;
        }
      }

      // Handle auxiliary SSBOs: match against geometry's auxiliary buffers by name.
      // For feedback receivers, keep our own auxiliary SSBOs — the upstream data
      // traveled through the feedback loop and intermediate nodes may have created
      // their own buffers for auxiliaries they didn't receive (e.g. ColorByLife
      // doesn't forward dead/alive_b, so ParticleFeedback creates empty ones).
      // Adopting those would replace our live data with zeros.
      resolveColumns(renderer, res, binding, *geo_input, &mesh);
      for(auto& aux : binding.auxiliary_ssbos)
      {
        if(binding.is_feedback_receiver || aux.column_block)
          continue;

        if(auto* geo_aux = mesh.find_auxiliary(aux.name))
        {
          if(geo_aux->buffer >= 0 && geo_aux->buffer < (int)mesh.buffers.size())
          {
            const auto& geo_buf = mesh.buffers[geo_aux->buffer];
            if(auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&geo_buf.data))
            {
              if(gpu->handle)
              {
                auto* rhi_buf = static_cast<QRhiBuffer*>(gpu->handle);
                const int64_t published
                    = geo_aux->byte_size > 0 ? geo_aux->byte_size
                                             : gpu->byte_size - geo_aux->byte_offset;
                if(!in_place && !aux.is_uniform && aux.access == "read_write"
                   && published > 0 && (!aux.owned || rhi_buf != aux.buffer))
                {
                  if(!aux.owned || !aux.buffer
                     || (aux.size_expr.empty() && aux.size != published))
                  {
                    releaseSlot(renderer, aux);
                    QRhiBuffer::UsageFlags usage = QRhiBuffer::StorageBuffer;
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
                    usage |= QRhiBuffer::IndirectBuffer;
#endif
                    auto* buf = renderer.state.rhi->newBuffer(
                        QRhiBuffer::Static, usage, published);
                    buf->setName(QByteArray("CSF_GeoAuxRestore_") + aux.name.c_str());
                    if(!buf->create())
                    {
                      delete buf;
                      aux.owned = true;
                      continue;
                    }
                    aux.buffer = buf;
                    aux.size = published;
                    aux.owned = true;
                  }
                  setRestoreSource(
                      renderer, aux, rhi_buf, geo_aux->byte_offset, published);
                  continue;
                }
                // A buffer this block cannot be bound to (another kind, or an
                // offset the device cannot bind at) is refused: the block
                // keeps a zero-filled buffer of its own, below (U42).
                const QString why = score::gfx::blockRefusal(
                    rhi_buf, aux.is_uniform, geo_aux->byte_offset, published, 0);
                auto& said = m_uniformRefusals["aux:" + aux.name];
                if(why.isEmpty())
                {
                  said.clear();
                  adoptIntoSlot(renderer, aux, rhi_buf, published);
                  aux.offset = geo_aux->byte_offset;
                  continue;
                }
                if(why != said)
                {
                  qWarning().noquote()
                      << "score.gfx: CSF auxiliary" << QString::fromStdString(aux.name)
                      << why;
                  said = why;
                }
              }
            }
          }
        }

        // No match from upstream geometry — create/resize our own buffer if no size_expr
        if(aux.size_expr.empty())
        {
          if(!aux.owned)
          {
            releaseSlot(renderer, aux);
            aux.owned = true;
          }

          const int64_t requiredSize = std::max<int64_t>(
              aux.is_uniform ? score::gfx::calculateUniformBlockSize(
                                   aux.layout, 0, this->n.descriptor())
                             : score::gfx::calculateStorageBufferSize(
                                   aux.layout, 1, this->n.descriptor()),
              aux.is_uniform ? 256 : 16);
          if(!aux.buffer || aux.size < requiredSize)
          {
            if(aux.owned && aux.buffer)
            {
              renderer.releaseBuffer(aux.buffer);
            }
            // Usage flag matches the aux kind so the created buffer can
            // be bound as the intended descriptor type.
            const auto usage = aux.is_uniform ? QRhiBuffer::UniformBuffer
                                              : QRhiBuffer::StorageBuffer;
            auto* buf = renderer.state.rhi->newBuffer(
                QRhiBuffer::Static, usage, requiredSize);
            buf->setName(QByteArray("CSF_GeoAux_") + aux.name.c_str());
            buf->create();
            QByteArray zero(requiredSize, 0);
            res.uploadStaticBuffer(buf, 0, requiredSize, zero.constData());
            aux.buffer = buf;
            aux.size = requiredSize;
            aux.owned = true;
          }
        }
      }

      // Auxiliary textures: matched by name against the mesh's auxiliary_textures,
      // falling back to the shape-matched placeholder rather than keeping a stale
      // upstream handle. Only the cached texture pointer is updated here; the SRB
      // rebuild is driven by initComputeSRBAndPasses / recreateSRB.
      for(auto& at : binding.auxiliary_textures)
      {
        // Owned textures (auto-allocated writable storage images) are
        // never overwritten by upstream resolution — we own the data,
        // there's no upstream contributor.
        if(at.owned)
          continue;
        const auto* aux = mesh.find_auxiliary_texture(at.name);
        auto* tex = aux
            ? static_cast<QRhiTexture*>(aux->native_handle)
            : nullptr;
        if(!tex)
          tex = at.placeholder;
        if(tex && tex != at.texture && at.sampler && at.mips_follow_texture)
          score::gfx::followTextureMips(*at.sampler, *tex);
        at.texture = tex;
      }

      // When has_vertex_count_spec AND the upstream is a feedback loop (our own
      // SSBOs came back as gpu handles, identity check kept them owned), we must
      // still resize if $USER changed. Without this, the SSBOs stay at whatever
      // size was allocated during init() (possibly 1 element).
      if((binding.has_vertex_count_spec && binding.vertex_count > 0)
         || (binding.has_instance_count_spec && binding.instance_count > 0))
      {
        for(int attr_idx = 0; attr_idx < (int)geo_input->attributes.size(); attr_idx++)
        {
          if(attr_idx >= (int)binding.attribute_ssbos.size())
            break;
          auto& ssbo = binding.attribute_ssbos[attr_idx];
          if(!ssbo.owned || !ssbo.buffer)
          {
            continue;
          }
          // Sized by updateWriteOnlyAttribute().
          if(ssbo.access == "write_only" && !in_place && !binding.is_feedback_receiver)
            continue;
          const int64_t elem_stride = std430ArrayStride(geo_input->attributes[attr_idx].type, n.m_descriptor);
          const int attr_count = ssbo.per_instance ? binding.instance_count : binding.vertex_count;
          const int64_t needed = elem_stride * attr_count;
          if(needed > 0 && ssbo.size != needed)
          {
            ssbo.buffer = regrowBuffer(renderer, ssbo.buffer, needed);
            QByteArray zero(needed, 0);
            res.uploadStaticBuffer(ssbo.buffer, 0, needed, zero.constData());
            ssbo.size = needed;

            // A read_buffer is either half of a ping-pong pair or a snapshot;
            // both are read at the same indices as buffer and must match its size.
            if(ssbo.read_buffer)
            {
              ssbo.read_buffer = regrowBuffer(renderer, ssbo.read_buffer, needed);
              res.uploadStaticBuffer(ssbo.read_buffer, 0, needed, zero.constData());
            }
          }
        }
      }
    }
    else if(binding.has_vertex_count_spec)
    {
      // No upstream geometry, but vertex_count expression provides the count.
      // Let go of borrowed pointers first: the upstream that published them
      // is gone, and this node allocates its own below.
      for(auto& ssbo : binding.attribute_ssbos)
      {
        if(!ssbo.owned)
        {
          releaseSlot(renderer, ssbo);
          ssbo.owned = true;
        }
      }
      for(auto& aux : binding.auxiliary_ssbos)
      {
        if(!aux.owned)
        {
          releaseSlot(renderer, aux);
          aux.owned = true;
        }
      }

      // Create/resize attribute SSBOs based on resolved count.
      if(binding.vertex_count > 0 || binding.instance_count > 0)
      {
        bool resized = false;
        for(int attr_idx = 0; attr_idx < (int)geo_input->attributes.size(); attr_idx++)
        {
          if(attr_idx >= (int)binding.attribute_ssbos.size())
            break;
          const auto& req = geo_input->attributes[attr_idx];
          auto& ssbo = binding.attribute_ssbos[attr_idx];
          if(req.access == "none")
            continue;
          const int count = ssbo.per_instance ? binding.instance_count : binding.vertex_count;
          if(count <= 0)
            continue;
          const int64_t elem_stride = std430ArrayStride(req.type, n.m_descriptor);
          const int64_t needed = elem_stride * count;

          if(!ssbo.buffer || ssbo.size != needed)
          {
            if(ssbo.owned && ssbo.buffer)
            {
              ssbo.buffer = regrowBuffer(renderer, ssbo.buffer, needed);
            }
            else
            {
              auto* buf = renderer.state.rhi->newBuffer(
                  QRhiBuffer::Static,
                  QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer, needed);
              buf->setName(QByteArray("CSF_GeomSpec_") + req.name.c_str());
              buf->create();
              ssbo.buffer = buf;
              ssbo.owned = true;
            }
            QByteArray zero(needed, 0);
            res.uploadStaticBuffer(ssbo.buffer, 0, needed, zero.constData());
            ssbo.size = needed;
            resized = true;

            // A read_buffer is either half of a ping-pong pair or a snapshot;
            // both are read at the same indices as buffer and must match its size.
            if(ssbo.read_buffer)
            {
              ssbo.read_buffer = regrowBuffer(renderer, ssbo.read_buffer, needed);
              res.uploadStaticBuffer(ssbo.read_buffer, 0, needed, zero.constData());
            }
          }
        }

        // When attribute buffers are resized, zero-fill auxiliary buffers
        // to force shader re-initialization (e.g. particle dead lists).
        if(resized)
        {
          for(auto& aux : binding.auxiliary_ssbos)
          {
            if(aux.buffer && aux.size > 0 && !aux.column_block)
            {
              QByteArray zero(aux.size, 0);
              res.uploadStaticBuffer(aux.buffer, 0, aux.size, zero.constData());
            }
          }
        }
      }
    }

    geo_binding_idx++;
  }

  geo_binding_idx = 0;
  m_auxSizeUnresolved = false;
  for(const auto& input : n.m_descriptor.inputs)
  {
    auto* geo_input = ossia::get_if<isf::geometry_input>(&input.data);
    if(!geo_input)
      continue;
    if(geo_binding_idx >= (int)m_geometryBindings.size())
      break;
    auto& binding = m_geometryBindings[geo_binding_idx++];
    for(int aux_idx = 0; aux_idx < (int)binding.auxiliary_ssbos.size(); aux_idx++)
    {
      auto& aux = binding.auxiliary_ssbos[aux_idx];
      if(aux.size_expr.empty() || !aux.owned)
        continue;

      int arrayCount = resolveCountExpression(aux.size_expr, *geo_input, aux.name);
      if(arrayCount <= 0)
      {
        if(aux.access != "read_only")
          m_auxSizeUnresolved = true;
        continue;
      }

      const int64_t requiredSize = aux.is_uniform
          ? score::gfx::calculateUniformBlockSize(
                aux.layout, arrayCount, this->n.descriptor())
          : score::gfx::calculateStorageBufferSize(
                aux.layout, arrayCount, this->n.descriptor());
      if(requiredSize > 0 && requiredSize != aux.size)
      {
        if(aux.buffer && aux.owned)
        {
          aux.buffer = regrowBuffer(renderer, aux.buffer, requiredSize);
        }
        else
        {
          releaseSlot(renderer, aux);
          auto* buf = renderer.state.rhi->newBuffer(
              QRhiBuffer::Static,
              QRhiBuffer::StorageBuffer, requiredSize);
          buf->setName(QByteArray("CSF_GeoAux_") + aux.name.c_str());
          if(!buf->create())
          {
            delete buf;
            aux.size = 0;
            aux.owned = true;
            m_auxSizeUnresolved = true;
            continue;
          }
          aux.buffer = buf;
          aux.owned = true;
        }
        QByteArray zero(requiredSize, 0);
        res.uploadStaticBuffer(aux.buffer, 0, requiredSize, zero.constData());
        aux.size = requiredSize;
      }
    }

  }

  for(auto& binding : m_geometryBindings)
  {
    for(auto& ssbo : binding.attribute_ssbos)
    {
      if(!ssbo.restore_seen)
        dropRestoreSource(renderer, ssbo);
      if(!ssbo.scatter_seen)
        dropScatterSource(renderer, ssbo);
    }
    for(auto& aux : binding.auxiliary_ssbos)
      if(!aux.restore_seen)
        dropRestoreSource(renderer, aux);
  }
}

const ossia::geometry* RenderedCSFNode::copyFromMesh(int port) const
{
  for(const auto& [key, spec] : m_portGeometries)
    if(key.first == port && spec.meshes && !spec.meshes->meshes.empty())
      return &spec.meshes->meshes[std::min<std::size_t>(
          m_meshIndex, spec.meshes->meshes.size() - 1)];
  return nullptr;
}

// How the streams of a mesh are read: what a rebuild copies of an attribute
// that is published as it is, but for its buffer.
static uint64_t streamLayout(const ossia::geometry& mesh) noexcept
{
  uint64_t layout = mesh.attributes.size();
  const auto mix = [&](auto v) { ossia::hash_combine(layout, uint64_t(v)); };
  for(const auto& attr : mesh.attributes)
  {
    mix(ossia::hash_string(ossia::geometry::display_name(attr)));
    mix(attr.semantic);
    mix(attr.binding);
    mix(attr.format);
    mix(attr.byte_offset);
  }
  for(const auto& bind : mesh.bindings)
  {
    mix(bind.byte_stride);
    mix(bind.classification);
    mix(bind.step_rate);
  }
  for(const auto& in : mesh.input)
  {
    mix(in.buffer);
    mix(in.byte_offset);
  }
  return layout;
}

uint64_t RenderedCSFNode::copyFromLayout(const isf::geometry_input& output) const
{
  ossia::small_vector<int, 4> ports;
  const auto add = [&](const std::string& geometry) {
    std::size_t binding = 0;
    for(const auto& input : n.m_descriptor.inputs)
    {
      if(!ossia::get_if<isf::geometry_input>(&input.data))
        continue;
      if(binding >= m_geometryBindings.size())
        break;
      const int port = m_geometryBindings[binding++].input_port_index;
      if(input.name == geometry && port >= 0 && !ossia::contains(ports, port))
        ports.push_back(port);
    }
  };
  for(const auto& req : output.attributes)
    if(req.forward)
      add(req.forward->geometry);
  for(const auto& req : output.auxiliary)
    if(req.forward)
      add(req.forward->geometry);

  uint64_t layout = 0;
  const auto mix = [&](auto v) { ossia::hash_combine(layout, uint64_t(v)); };
  for(const int port : ports)
  {
    const auto* mesh = copyFromMesh(port);
    mix(port);
    mix(mesh != nullptr);
    if(!mesh)
      continue;
    mix(streamLayout(*mesh));
    for(const auto& aux : mesh->auxiliary)
    {
      mix(ossia::hash_string(aux.name));
      mix(aux.buffer);
      mix(aux.byte_offset);
      mix(aux.byte_size);
    }
    // Buffers of the GPU may be other ones in every frame: they are followed
    // without a rebuild. Those in CPU memory are uploaded by it.
    bool cpu = false;
    for(const auto& buf : mesh->buffers)
    {
      const auto* data = ossia::get_if<ossia::geometry::cpu_buffer>(&buf.data);
      mix(data != nullptr);
      if(data)
      {
        mix(reinterpret_cast<uintptr_t>(data->raw_data.get()));
        mix(data->byte_size);
        cpu = true;
      }
    }
    if(cpu)
      if(const auto* spec = findGeometryByPort(port); spec && spec->meshes)
        mix(spec->meshes->dirty_index);
  }
  return layout;
}

bool RenderedCSFNode::missesAuxiliary() const
{
  if(n.descriptor().enabled_by.empty())
    return false;
  int port = 0;
  for(const auto& input : n.descriptor().inputs)
  {
    auto* geo = ossia::get_if<isf::geometry_input>(&input.data);
    if(!geo || port >= (int)m_geometryBindings.size())
      continue;
    const int inlet = m_geometryBindings[port++].input_port_index;
    const auto* mesh = inlet >= 0 ? upstreamMesh(inlet) : nullptr;
    if(!mesh)
      continue;
    for(const auto& aux : geo->auxiliary)
      if(!aux.is_uniform && !aux.forward && !aux.generated && aux.size.empty()
         && aux.access == "read_only" && !mesh->find_auxiliary(aux.name))
        return true;
  }
  return false;
}

void RenderedCSFNode::followEnabledBy()
{
  const auto& name = n.descriptor().enabled_by;
  if(name.empty())
  {
    m_framesOff = 0;
    return;
  }
  if(m_enabledByExpression.empty())
    m_enabledByExpression = "$" + name;
  const auto v = evaluateCached(m_enabledByExpression);
  m_switchedOff = (v && *v == 0.) || missesAuxiliary();
  m_framesOff = m_switchedOff ? std::min(m_framesOff + 1, kReleaseOutputsAfter) : 0;
}

void RenderedCSFNode::pushOutputGeometry(RenderList& renderer, QRhiResourceUpdateBatch& res, Edge& edge)
{
  // For each geometry_input with writable attributes, construct output geometry
  // and push to downstream node's renderer
  int geo_binding_idx = 0;

  for(const auto& input : n.m_descriptor.inputs)
  {
    auto* geo_input = ossia::get_if<isf::geometry_input>(&input.data);
    if(!geo_input)
      continue;

    if(geo_binding_idx >= (int)m_geometryBindings.size())
      break;

    auto& binding = m_geometryBindings[geo_binding_idx];

    if(!binding.has_output)
    {
      geo_binding_idx++;
      continue;
    }

    // "ENABLED_BY": the geometry goes on as it came.
    if(m_switchedOff && binding.input_port_index >= 0)
    {
      auto* spec = findGeometryByPort(binding.input_port_index);
      if(spec && spec->meshes)
      {
        sendGeometry(renderer, binding.outlet_index, *spec);
        geo_binding_idx++;
        continue;
      }
    }

    // Determine upstream geometry for this binding
    const ossia::geometry* binding_upstream = nullptr;
    if(binding.input_port_index >= 0)
      binding_upstream = upstreamMesh(binding.input_port_index);

    // The change counter of the list the upstream mesh is in: a producer
    // that rewrites buffers where they are moves it. The marks of those
    // buffers say the same, until a rasterizer wired to the same producer
    // has uploaded the mesh and cleared them, which may be before this node
    // reads them in that frame. Another list with the same counter and the
    // same buffers is the same geometry published again.
    int64_t upstream_now = -1;
    if(binding_upstream)
      if(auto* spec = findGeometryByPort(binding.input_port_index); spec && spec->meshes)
        upstream_now = spec->meshes->dirty_index;
    const bool upstream_moved = upstream_now != binding.upstream_seen;
    binding.upstream_seen = upstream_now;

    // Count upstream pass-through attributes for structural change detection
    int upstream_attr_count = 0;
    if(binding_upstream)
    {
      for(const auto& in_attr : binding_upstream->attributes)
      {
        bool already_declared = false;
        for(const auto& req : geo_input->attributes)
        {
          const auto sem = ossia::name_to_semantic(req.semantic);
          if(in_attr.semantic != ossia::attribute_semantic::custom)
          {
            if(sem == in_attr.semantic) { already_declared = true; break; }
          }
          else
          {
            if(customAttributeName(req) == in_attr.name) { already_declared = true; break; }
          }
        }
        if(!already_declared)
          upstream_attr_count++;
      }
    }

    // Forwarded upstream auxiliaries are appended by name in the structural
    // rebuild and refreshed by name on the fast path, so the fast path must
    // not outlive a change in how many there are.
    const int upstream_aux_count
        = binding_upstream ? (int)binding_upstream->auxiliary.size() : 0;

    // The further meshes' own outputs, or the upstream meshes forwarded as is.
    // They were pushed before this one, so their structure is known here.
    const auto furtherMesh = [&](std::size_t layer) -> std::pair<const ossia::mesh_list*, const ossia::geometry*> {
      if(m_meshIndex != 0 || binding.outlet_index < 0 || layer >= m_meshLayers.size())
        return {};
      const auto& l = m_meshLayers[layer];
      if(l.passthrough)
      {
        auto* spec = findGeometryByPort(binding.input_port_index);
        if(spec && spec->meshes && (int)spec->meshes->meshes.size() > l.meshIndex)
          return {spec->meshes.get(), &spec->meshes->meshes[l.meshIndex]};
        return {};
      }
      if(geo_binding_idx < (int)l.bindings.size())
        if(const auto& out = l.bindings[geo_binding_idx].outputGeometry.meshes;
           out && !out->meshes.empty())
          return {out.get(), &out->meshes[0]};
      return {};
    };
    const int mesh_count = m_meshIndex == 0 && binding.outlet_index >= 0
                               ? 1 + (int)m_meshLayers.size()
                               : 1;
    bool further_structure_changed = false;
    for(std::size_t k = 0; k + 1 < (std::size_t)mesh_count; k++)
      if(k >= binding.mesh_seen.size()
         || furtherMesh(k).first != binding.mesh_seen[k].first)
        further_structure_changed = true;

    // What a COPY_FROM names in another input goes, comes back or moves with
    // that input's producer.
    const uint64_t copy_from = copyFromLayout(*geo_input);
    const uint64_t upstream_layout
        = binding_upstream ? streamLayout(*binding_upstream) : 0;

    // Detect structural changes that require rebuilding the geometry from scratch
    const int cur_attr_count = (int)geo_input->attributes.size();
    bool structure_changed =
        !binding.outputGeometry.meshes
        || binding.prev_vertex_count != binding.vertex_count
        || binding.prev_instance_count != binding.instance_count
        || binding.prev_attribute_count != cur_attr_count
        || binding.prev_upstream_attr_count != upstream_attr_count
        || binding.prev_upstream_layout != upstream_layout
        || binding.prev_upstream_aux_count != upstream_aux_count
        || binding.prev_mesh_count != mesh_count || further_structure_changed
        || binding.prev_copy_from != copy_from;

    if(structure_changed)
    {
      // Release previous COPY_FROM buffers (they escape into output geometry)
      for(auto* buf : binding.copyFromBuffers)
        renderer.releaseBuffer(buf);
      binding.copyFromBuffers.clear();

      // Full rebuild: allocate new mesh_list and populate from scratch
      auto meshes = std::make_shared<ossia::mesh_list>();
      ossia::geometry out_geo;
      out_geo.vertices = binding.vertex_count;
      out_geo.instances = binding.instance_count;
      out_geo.topology = ossia::geometry::points;
      out_geo.cull_mode = ossia::geometry::none;
      out_geo.front_face = ossia::geometry::counter_clockwise;

      auto& slots = binding.outputSlots;
      slots = {};
      slots.declared.assign(geo_input->attributes.size(), -1);

      if(binding_upstream)
      {
        out_geo.bounds = binding_upstream->bounds;
        // Inherit topology / cull / face / blend / depth-write / filter
        // metadata from upstream for filter-type nodes.
        out_geo.topology   = (decltype(out_geo.topology))binding_upstream->topology;
        out_geo.cull_mode  = (decltype(out_geo.cull_mode))binding_upstream->cull_mode;
        out_geo.front_face = (decltype(out_geo.front_face))binding_upstream->front_face;
        out_geo.blend       = binding_upstream->blend;
        out_geo.depth_write = binding_upstream->depth_write;
        out_geo.filter_tag            = binding_upstream->filter_tag;
        out_geo.filter_material_index = binding_upstream->filter_material_index;
      }
      applyDeclaredTopology(out_geo, geo_input->topology);

      for(int attr_idx = 0; attr_idx < (int)geo_input->attributes.size(); attr_idx++)
      {
        if(attr_idx >= (int)binding.attribute_ssbos.size())
          break;

        const auto& req = geo_input->attributes[attr_idx];
        auto& ssbo = binding.attribute_ssbos[attr_idx];

        if(!ssbo.buffer)
          continue;

        const int buf_index = (int)out_geo.buffers.size();
        slots.declared[attr_idx] = buf_index;
        // The buffer underneath is sized at std430 stride (16 bytes per
        // vec3 element); the binding stride must match, otherwise a
        // downstream raw-raster vertex shader reads these attributes with a
        // silent vec3-padding drift that misaligns every fourth element.
        const int64_t elem_stride = std430ArrayStride(req.type, n.m_descriptor);

        ossia::geometry::buffer buf{
            .data = ossia::geometry::gpu_buffer{ssbo.buffer, ssbo.size},
            .dirty = false};
        out_geo.buffers.push_back(std::move(buf));

        ossia::geometry::binding bind;
        bind.byte_stride = (uint32_t)elem_stride;
        bind.classification = ssbo.per_instance
            ? ossia::geometry::binding::per_instance
            : ossia::geometry::binding::per_vertex;
        bind.step_rate = ssbo.per_instance ? 1 : 0;
        out_geo.bindings.push_back(bind);

        ossia::geometry::attribute attr;
        attr.binding = buf_index;
        attr.location = attr_idx;
        const auto sem = ossia::name_to_semantic(req.semantic);
        attr.semantic = sem;
        if(sem == ossia::attribute_semantic::custom)
          attr.name = customAttributeName(req);

        describeCsfAttribute(attr, req.type, n.m_descriptor);

        attr.byte_offset = 0;
        out_geo.attributes.push_back(attr);

        struct ossia::geometry::input geo_inp;
        geo_inp.buffer = buf_index;
        geo_inp.byte_offset = ssbo.owned ? 0 : ssbo.offset;
        out_geo.input.push_back(geo_inp);
      }

      // Forward upstream attributes not declared by this node
      if(binding_upstream)
      {
        const auto& in_mesh = *binding_upstream;
        for(int in_attr_idx = 0; in_attr_idx < (int)in_mesh.attributes.size(); in_attr_idx++)
        {
          const auto& in_attr = in_mesh.attributes[in_attr_idx];
          bool already_present = false;
          for(const auto& out_attr : out_geo.attributes)
          {
            if(in_attr.semantic != ossia::attribute_semantic::custom)
            {
              if(out_attr.semantic == in_attr.semantic) { already_present = true; break; }
            }
            else
            {
              if(out_attr.name == in_attr.name) { already_present = true; break; }
            }
          }
          if(already_present)
            continue;

          // Look up the actual buffer through the input array (binding→buffer indirection)
          const int in_binding_idx = in_attr.binding;
          if(in_binding_idx < 0 || in_binding_idx >= (int)in_mesh.input.size())
            continue;
          const auto& in_inp = in_mesh.input[in_binding_idx];
          if(in_inp.buffer < 0 || in_inp.buffer >= (int)in_mesh.buffers.size())
            continue;

          const int buf_index = (int)out_geo.buffers.size();
          slots.forwarded.emplace_back(buf_index, in_attr_idx);
          out_geo.buffers.push_back(in_mesh.buffers[in_inp.buffer]);

          ossia::geometry::binding bind;
          if(in_binding_idx < (int)in_mesh.bindings.size())
            bind = in_mesh.bindings[in_binding_idx];
          else
            bind.classification = ossia::geometry::binding::per_vertex;
          out_geo.bindings.push_back(bind);

          ossia::geometry::attribute attr = in_attr;
          attr.binding = buf_index;
          attr.location = (int)out_geo.attributes.size();
          out_geo.attributes.push_back(attr);

          struct ossia::geometry::input inp;
          inp.buffer = buf_index;
          inp.byte_offset = in_inp.byte_offset;
          out_geo.input.push_back(inp);
        }
      }

      // Attach geometry-level auxiliary SSBOs. The COLUMNS blocks are how this
      // shader reads its input, not data it publishes.
      for(const auto& aux : binding.auxiliary_ssbos)
      {
        if(aux.column_block)
        {
          slots.auxiliary.push_back(-1);
          continue;
        }
        slots.auxiliary.push_back(aux.buffer ? (int)out_geo.buffers.size() : -1);
        if(aux.buffer)
        {
          const int aux_buf_idx = (int)out_geo.buffers.size();
          const int64_t aux_offset = aux.owned ? 0 : aux.offset;
          out_geo.buffers.push_back({
              .data = ossia::geometry::gpu_buffer{aux.buffer, aux_offset + aux.size},
              .dirty = false});

          out_geo.auxiliary.push_back({
              .name = aux.name, .buffer = aux_buf_idx,
              .byte_offset = aux_offset, .byte_size = aux.size});
        }
      }

      // Attach standalone storage buffers as auxiliary. One adopted from an
      // upstream auxiliary is that auxiliary's range of the producer's buffer,
      // and is published at it: it takes the name, so the upstream entry is
      // not forwarded below.
      for(const auto& sb : m_storageBuffers)
      {
        slots.storage.push_back(sb.buffer ? (int)out_geo.buffers.size() : -1);
        if(sb.buffer)
        {
          const int aux_buf_idx = (int)out_geo.buffers.size();
          const int64_t sb_offset = sb.owned ? 0 : sb.offset;
          out_geo.buffers.push_back({
              .data = ossia::geometry::gpu_buffer{sb.buffer, sb_offset + sb.size},
              .dirty = false});

          out_geo.auxiliary.push_back({
              .name = sb.name.toStdString(), .buffer = aux_buf_idx,
              .byte_offset = sb_offset, .byte_size = sb.size});
        }
      }

      // Forward upstream auxiliary buffers from this binding's own upstream only.
      // (Single-geometry case: implicit forwarding for pass-through nodes.)
      slots.forwarded_aux_begin = (int)out_geo.buffers.size();
      slots.forwarded_aux_end = slots.forwarded_aux_begin;
      if(binding_upstream)
      {
        // What describes the upstream's draw commands one by one says nothing
        // of the commands this shader writes, nor of a TOPOLOGY it declares.
        const bool own_commands = binding.uses_indirect_draw && binding.indirectBuffer;
        const auto of_other_commands = [&](const std::string& name) {
          return (name == "draw_topologies"
                  && (own_commands || !geo_input->topology.empty()))
                 || (name == "_blend_draw_cmds" && own_commands);
        };
        for(const auto& in_aux : binding_upstream->auxiliary)
        {
          if(of_other_commands(in_aux.name))
            continue;
          bool already_present = false;
          for(const auto& existing : out_geo.auxiliary)
            if(existing.name == in_aux.name) { already_present = true; break; }
          if(already_present)
            continue;

          if(in_aux.buffer >= 0 && in_aux.buffer < (int)binding_upstream->buffers.size())
          {
            const int aux_buf_idx = (int)out_geo.buffers.size();
            out_geo.buffers.push_back(binding_upstream->buffers[in_aux.buffer]);
            out_geo.auxiliary.push_back({
                .name = in_aux.name, .buffer = aux_buf_idx,
                .byte_offset = in_aux.byte_offset, .byte_size = in_aux.byte_size});
          }
        }
        slots.forwarded_aux_end = (int)out_geo.buffers.size();
      }

      // A geometry for which no shader has a TOPOLOGY is published as points
      // whatever it holds: who cannot take that for the points of a cloud (PBR
      // Mesh) looks for this name. It has no buffer.
      if(geo_input->topology.empty()
         && (!binding_upstream
             || binding_upstream->find_auxiliary("_undeclared_topology")))
        out_geo.auxiliary.push_back({.name = "_undeclared_topology", .buffer = -1});

      {
        // First: publish THIS CSF's own writable storage images so they
        // ride the geometry cable downstream and ExtractTexture / flat
        // AUXILIARY rasterizer reads can resolve them by name. Mirrors
        // the m_storageBuffers → out_geo.buffers forward done above.
        for(const auto& si : m_storageImages)
        {
          if(si.access == "read_only" || !si.texture)
            continue;
          out_geo.auxiliary_textures.push_back(
              ossia::geometry::auxiliary_texture{
                  .name = si.name.toStdString(),
                  .native_handle = si.texture,
                  .sampler_handle = nullptr});
        }

        // Same forward for nested-aux storage images this binding
        // auto-allocated (at.owned == true). Lets a CSF declare its
        // writable storage image under the geometry-input AUXILIARY
        // block and have it published to downstream consumers
        // identically to the top-level csf_image_input case.
        for(const auto& at : binding.auxiliary_textures)
        {
          if(!at.owned || !at.texture)
            continue;
          bool already_present = false;
          for(const auto& existing : out_geo.auxiliary_textures)
            if(existing.name == at.name) { already_present = true; break; }
          if(already_present)
            continue;
          out_geo.auxiliary_textures.push_back(
              ossia::geometry::auxiliary_texture{
                  .name = at.name,
                  .native_handle = at.texture,
                  .sampler_handle = nullptr});
        }
      }

      if(binding_upstream)
      {
        // Forward upstream auxiliary TEXTURES (skybox, irradiance_map, baseColorArray*,
        // normalArray*, shadow_map_array, ...) so rasterizers sampling material texture
        // arrays through sample_slot_* find them bound. Same name-collision rule as the
        // buffer forward: an aux texture this CSF declares itself keeps its binding.
        for(const auto& in_atx : binding_upstream->auxiliary_textures)
        {
          bool already_present = false;
          for(const auto& existing : out_geo.auxiliary_textures)
            if(existing.name == in_atx.name) { already_present = true; break; }
          if(already_present)
            continue;
          out_geo.auxiliary_textures.push_back(in_atx);
        }
        // And the acceleration structures the upstream geometry carries: a
        // ray tracing consumer downstream traces the scene they were built
        // from.
        if(!binding_upstream->auxiliary_acceleration_structures.empty()
           || !out_geo.auxiliary_acceleration_structures.empty())
          out_geo.auxiliary_acceleration_structures
              = binding_upstream->auxiliary_acceleration_structures;
      }

      // Explicit COPY_FROM: forward auxiliary buffers from other geometries
      for(const auto& aux_req : geo_input->auxiliary)
      {
        if(!aux_req.forward)
          continue;

        // Already attached by this binding's own auxiliary SSBOs?
        bool already_present = false;
        for(const auto& existing : out_geo.auxiliary)
          if(existing.name == aux_req.name) { already_present = true; break; }
        if(already_present)
          continue;

        // Find the source geometry by name
        const std::string& src_geo_name = aux_req.forward->geometry;
        const std::string src_aux_name
            = aux_req.forward->auxiliary.empty() ? aux_req.name : aux_req.forward->auxiliary;

        // Search all input port geometries for the source
        for(const auto& [port_key, geo_spec] : m_portGeometries)
        {
          if(!geo_spec.meshes || geo_spec.meshes->meshes.empty())
            continue;

          const int port_idx = port_key.first;

          // Match by geometry resource name → find the binding with that name
          int src_binding_idx = 0;
          bool found_geo = false;
          for(const auto& inp : n.m_descriptor.inputs)
          {
            auto* src_geo = ossia::get_if<isf::geometry_input>(&inp.data);
            if(!src_geo) continue;
            if(src_binding_idx >= (int)m_geometryBindings.size()) break;
            auto& src_binding = m_geometryBindings[src_binding_idx];
            if(inp.name == src_geo_name && src_binding.input_port_index == port_idx)
            {
              found_geo = true;
              break;
            }
            src_binding_idx++;
          }

          if(!found_geo)
            continue;

          const auto& src_mesh = geo_spec.meshes->meshes[std::min<std::size_t>(
              m_meshIndex, geo_spec.meshes->meshes.size() - 1)];
          if(auto* src_aux = src_mesh.find_auxiliary(src_aux_name))
          {
            if(src_aux->buffer >= 0 && src_aux->buffer < (int)src_mesh.buffers.size())
            {
              const int aux_buf_idx = (int)out_geo.buffers.size();
              slots.copied.push_back({aux_buf_idx, port_idx, src_aux->buffer});
              out_geo.buffers.push_back(src_mesh.buffers[src_aux->buffer]);
              out_geo.auxiliary.push_back({
                  .name = aux_req.name, .buffer = aux_buf_idx,
                  .byte_offset = src_aux->byte_offset, .byte_size = src_aux->byte_size});
              break;
            }
          }
        }
      }

      // Explicit COPY_FROM: forward attributes from other geometries
      for(const auto& attr_req : geo_input->attributes)
      {
        if(!attr_req.forward)
          continue;

        // Already present in output?
        bool already_present = false;
        for(const auto& out_attr : out_geo.attributes)
        {
          const auto sem = ossia::name_to_semantic(attr_req.semantic);
          if(sem != ossia::attribute_semantic::custom && out_attr.semantic == sem)
          { already_present = true; break; }
          if(sem == ossia::attribute_semantic::custom
             && out_attr.name == customAttributeName(attr_req))
          { already_present = true; break; }
        }
        if(already_present)
        {
          continue;
        }

        const std::string& src_geo_name = attr_req.forward->geometry;
        const std::string& src_attr_name = attr_req.forward->attribute;

        // COPY_FROM names the source attribute as this shader's own declaration
        // of it ("in_color"), not as the upstream mesh publishes it ("color0").
        // Resolve it to a semantic, which both sides do share.
        auto declared_semantic = ossia::attribute_semantic::custom;
        for(const auto& inp : n.m_descriptor.inputs)
        {
          if(inp.name != src_geo_name)
            continue;
          auto* src_geo = ossia::get_if<isf::geometry_input>(&inp.data);
          if(!src_geo)
            break;
          for(const auto& src_attr : src_geo->attributes)
          {
            if(src_attr.name == src_attr_name)
            {
              declared_semantic = ossia::name_to_semantic(src_attr.semantic);
              break;
            }
          }
          break;
        }

        for(const auto& [port_key, geo_spec] : m_portGeometries)
        {
          if(!geo_spec.meshes || geo_spec.meshes->meshes.empty())
            continue;

          const int port_idx = port_key.first;

          // Find the matching source geometry binding
          int src_binding_idx = 0;
          bool found_geo = false;
          for(const auto& inp : n.m_descriptor.inputs)
          {
            auto* src_geo = ossia::get_if<isf::geometry_input>(&inp.data);
            if(!src_geo) continue;
            if(src_binding_idx >= (int)m_geometryBindings.size()) break;
            auto& src_binding = m_geometryBindings[src_binding_idx];
            if(inp.name == src_geo_name && src_binding.input_port_index == port_idx)
            {
              found_geo = true;
              break;
            }
            src_binding_idx++;
          }

          if(!found_geo)
            continue;

          const auto& src_mesh = geo_spec.meshes->meshes[std::min<std::size_t>(
              m_meshIndex, geo_spec.meshes->meshes.size() - 1)];
          // Find the source attribute by name
          for(const auto& in_attr : src_mesh.attributes)
          {
            std::string_view attr_display = ossia::geometry::display_name(in_attr);
            bool name_match = (!src_attr_name.empty() && attr_display == src_attr_name);
            if(!name_match)
            {
              auto src_sem = ossia::name_to_semantic(src_attr_name);
              name_match = (src_sem != ossia::attribute_semantic::custom
                            && in_attr.semantic == src_sem);
            }
            if(!name_match && declared_semantic != ossia::attribute_semantic::custom)
              name_match = (in_attr.semantic == declared_semantic);
            if(!name_match)
              continue;

            const int in_binding_idx = in_attr.binding;
            if(in_binding_idx < 0 || in_binding_idx >= (int)src_mesh.input.size())
              break;
            const auto& in_inp = src_mesh.input[in_binding_idx];
            if(in_inp.buffer < 0 || in_inp.buffer >= (int)src_mesh.buffers.size())
              break;

            const int buf_index = (int)out_geo.buffers.size();
            slots.copied.push_back({buf_index, port_idx, in_inp.buffer});

            // Upload CPU buffers to GPU so the output geometry is uniform.
            const auto& src_buf = src_mesh.buffers[in_inp.buffer];
            if(auto* cpu = ossia::get_if<ossia::geometry::cpu_buffer>(&src_buf.data))
            {
              if(cpu->raw_data && cpu->byte_size > 0)
              {
                auto& rhi = *renderer.state.rhi;
                auto* gpu_buf = rhi.newBuffer(
                    QRhiBuffer::Static,
                    QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer,
                    cpu->byte_size);
                gpu_buf->setName(QByteArray("CSF_CopyFrom_") + attr_req.name.c_str());
                gpu_buf->create();
                res.uploadStaticBuffer(gpu_buf, 0, cpu->byte_size, cpu->raw_data.get());

                binding.copyFromBuffers.push_back(gpu_buf);

                out_geo.buffers.push_back({
                    .data = ossia::geometry::gpu_buffer{gpu_buf, cpu->byte_size},
                    .dirty = false});
              }
              else
              {
                out_geo.buffers.push_back(src_buf);
              }
            }
            else
            {
              out_geo.buffers.push_back(src_buf);
            }

            // binding index = next slot in bindings array (NOT the buffer index)
            const int binding_index = (int)out_geo.bindings.size();

            ossia::geometry::binding bind;
            if(in_binding_idx < (int)src_mesh.bindings.size())
              bind = src_mesh.bindings[in_binding_idx];
            else
              bind.classification = ossia::geometry::binding::per_vertex;

            // Override classification from the COPY_FROM attribute's rate
            if(attr_req.rate == "instance")
            {
              bind.classification = ossia::geometry::binding::per_instance;
              bind.step_rate = 1;
            }
            out_geo.bindings.push_back(bind);

            ossia::geometry::attribute attr = in_attr;
            attr.binding = binding_index;
            attr.location = (int)out_geo.attributes.size();
            // Override semantic from the request
            auto sem = ossia::name_to_semantic(attr_req.semantic);
            attr.semantic = sem;
            attr.name = sem == ossia::attribute_semantic::custom
                            ? std::string(customAttributeName(attr_req))
                            : attr_req.name;

            // The request's type describes the copied attribute.
            describeCsfAttribute(attr, attr_req.type, n.m_descriptor);

            out_geo.attributes.push_back(attr);

            struct ossia::geometry::input inp_out;
            inp_out.buffer = buf_index;
            inp_out.byte_offset = in_inp.byte_offset;
            out_geo.input.push_back(inp_out);

            break;
          }
          break;
        }
      }

      // Forward index buffer from upstream
      if(binding_upstream && binding_upstream->index.buffer >= 0
         && binding_upstream->index.buffer < (int)binding_upstream->buffers.size())
      {
        const int idx_buf_idx = (int)out_geo.buffers.size();
        out_geo.buffers.push_back(binding_upstream->buffers[binding_upstream->index.buffer]);
        out_geo.index.buffer = idx_buf_idx;
        out_geo.index.byte_offset = binding_upstream->index.byte_offset;
        out_geo.index.format = (decltype(out_geo.index.format))binding_upstream->index.format;
        out_geo.indices = binding_upstream->indices;
      }

      if(binding.uses_indirect_draw && binding.indirectBuffer)
      {
        out_geo.indirect_count = ossia::geometry::gpu_buffer{
            binding.indirectBuffer,
            binding.indirectBufferSize};
        if(binding.uses_indirect_count && binding.indirectCountBuffer)
          publishIndirectCountAux(out_geo, binding.indirectCountBuffer);
      }
      else if(binding_upstream
              && binding_upstream->indirect_count.handle)
      {
        // Forward upstream's indirect-draw buffer when this CSF produces none.
        // ScenePreprocessor sets indirect_count to the MDI indirect_draw_cmds buffer,
        // which a downstream MDI rasterizer reads from out_geo.indirect_count for its
        // vkCmdDrawIndexedIndirect.
        out_geo.indirect_count
            = forwardedIndirectCommands(*binding_upstream, binding.auxiliary_ssbos);
      }

      // Forward CPU-side draw commands: ScenePreprocessor populates cpu_draw_commands
      // for the non-GPU-indirect fallback path, and without the forward
      // CustomMesh::update skips its assign() and the fallback issues drawIndexed with
      // whatever output_meshbuf.cpuDrawCommands still held.
      // Not when this CSF rewrites those commands in place (shader board
      // P34): the downstream CPU rung then reads the buffer back.
      if(binding_upstream && !binding_upstream->cpu_draw_commands.empty()
         && out_geo.indirect_count.handle == binding_upstream->indirect_count.handle
         && !rewritesIndirectInPlace(*binding_upstream, binding.auxiliary_ssbos))
      {
        out_geo.cpu_draw_commands.assign(
            binding_upstream->cpu_draw_commands.begin(),
            binding_upstream->cpu_draw_commands.end());
      }

      // Stamp format_id from the descriptor's RESOURCES[geoOut] so a
      // CSF that produces a primitive-cloud-shaped output declares its
      // format identity in JSON and downstream FlattenedSceneFilter
      // mode-12 can route it. Same hash + truncation as the
      // ScenePreprocessor splat-bucket stamp.
      if(!geo_input->format_id.empty())
        out_geo.filter_tag = (uint32_t)ossia::hash_string(geo_input->format_id);

      meshes->meshes.push_back(std::move(out_geo));
      meshes->dirty_index = 1; // Initial structural build

      binding.outputGeometry.meshes = meshes;
      binding.outputGeometry.filters = {};
      binding.prev_vertex_count = binding.vertex_count;
      binding.prev_instance_count = binding.instance_count;
      binding.prev_attribute_count = cur_attr_count;
      binding.prev_upstream_attr_count = upstream_attr_count;
      binding.prev_upstream_layout = upstream_layout;
      binding.prev_upstream_aux_count = upstream_aux_count;
      binding.prev_mesh_count = mesh_count;
      binding.prev_copy_from = copy_from;
      binding.mesh_seen.clear();
    }
    else
    {
      // Fast path: same structure, just update buffer handles in place.
      // The mesh_list shared_ptr stays the same → downstream sees same pointer
      // → geometryChanged not set → no pipeline recreation.
      auto& out_geo = binding.outputGeometry.meshes->meshes[0];
      out_geo.vertices = binding.vertex_count;
      out_geo.instances = binding.instance_count;
      bool any_handle_changed = false;

      // A buffer's mark is for the frame in which the buffer changed: the
      // readers of that frame were all handed it (the push below), and one
      // that stayed would have a ray tracing node hash the mesh, and any
      // NodeRenderer see a changed geometry, in every frame from then on.
      // Those of the last frame go; what changes in this one is marked below.
      for(auto& buf : out_geo.buffers)
        buf.dirty = false;

      // A CPU buffer is the upstream's own, shared: whoever rewrites its
      // bytes is upstream, and says so with the mark it has now. Another
      // buffer than the one published is a change of this geometry.
      const auto forwardCpuBuffer
          = [&](ossia::geometry::buffer& dst, const ossia::geometry::buffer& src) {
        const auto* src_cpu = ossia::get_if<ossia::geometry::cpu_buffer>(&src.data);
        const auto* dst_cpu = ossia::get_if<ossia::geometry::cpu_buffer>(&dst.data);
        const bool same = src_cpu && dst_cpu && dst_cpu->raw_data == src_cpu->raw_data
                          && dst_cpu->byte_size == src_cpu->byte_size;
        dst = src;
        if(!same)
        {
          dst.dirty = true;
          any_handle_changed = true;
        }
      };

      if(binding_upstream)
      {
        out_geo.bounds = binding_upstream->bounds;
        out_geo.topology = (decltype(out_geo.topology))binding_upstream->topology;
        out_geo.cull_mode = (decltype(out_geo.cull_mode))binding_upstream->cull_mode;
        out_geo.front_face = (decltype(out_geo.front_face))binding_upstream->front_face;
        applyDeclaredTopology(out_geo, geo_input->topology);

        // Update index buffer handle from upstream
        if(out_geo.index.buffer >= 0 && out_geo.index.buffer < (int)out_geo.buffers.size()
           && binding_upstream->index.buffer >= 0
           && binding_upstream->index.buffer < (int)binding_upstream->buffers.size())
        {
          const auto& src = binding_upstream->buffers[binding_upstream->index.buffer];
          auto& dst = out_geo.buffers[out_geo.index.buffer];
          if(auto* src_gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&src.data))
          {
            auto* dst_gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&dst.data);
            if(dst_gpu && (dst_gpu->handle != src_gpu->handle || dst_gpu->byte_size != src_gpu->byte_size))
            {
              dst_gpu->handle = src_gpu->handle;
              dst_gpu->byte_size = src_gpu->byte_size;
              dst.dirty = true;
              any_handle_changed = true;
            }
          }
          else
          {
            forwardCpuBuffer(dst, src);
          }
          out_geo.indices = binding_upstream->indices;
        }
      }

      const auto& slots = binding.outputSlots;
      const auto refreshGpuSlot = [&](int slot, QRhiBuffer* handle, int64_t size) {
        if(!handle || slot < 0 || slot >= (int)out_geo.buffers.size())
          return;
        auto& buf = out_geo.buffers[slot];
        auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&buf.data);
        if(gpu && (gpu->handle != handle || gpu->byte_size != size))
        {
          gpu->handle = handle;
          gpu->byte_size = size;
          buf.dirty = true;
          any_handle_changed = true;
        }
      };

      for(int attr_idx = 0; attr_idx < (int)slots.declared.size()
                            && attr_idx < (int)binding.attribute_ssbos.size();
          attr_idx++)
      {
        const auto& ssbo = binding.attribute_ssbos[attr_idx];
        const int slot = slots.declared[attr_idx];
        refreshGpuSlot(slot, ssbo.buffer, ssbo.size);
        const int64_t offset = ssbo.owned ? 0 : ssbo.offset;
        if(slot >= 0 && slot < (int)out_geo.input.size()
           && out_geo.input[slot].byte_offset != offset)
        {
          out_geo.input[slot].byte_offset = offset;
          any_handle_changed = true;
        }
      }

      // The buffers of a COPY_FROM belong to another producer, which replaces
      // and frees them. Those it has in CPU memory were uploaded by the
      // rebuild, which copyFromLayout() asks for again when they change.
      for(const auto& c : slots.copied)
      {
        const auto* src = copyFromMesh(c.port);
        if(!src || c.source_buffer >= (int)src->buffers.size())
          continue;
        if(auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(
               &src->buffers[c.source_buffer].data))
          refreshGpuSlot(c.slot, static_cast<QRhiBuffer*>(gpu->handle), gpu->byte_size);
      }

      if(binding_upstream)
      {
        const auto& in_mesh = *binding_upstream;
        for(const auto& [slot, in_attr_idx] : slots.forwarded)
        {
          if(in_attr_idx >= (int)in_mesh.attributes.size()
             || slot >= (int)out_geo.buffers.size())
            continue;
          const auto& in_attr = in_mesh.attributes[in_attr_idx];
          const int in_binding_idx = in_attr.binding;
          if(in_binding_idx >= 0 && in_binding_idx < (int)in_mesh.input.size()
             && in_mesh.input[in_binding_idx].buffer >= 0
             && in_mesh.input[in_binding_idx].buffer < (int)in_mesh.buffers.size())
          {
            auto& src = in_mesh.buffers[in_mesh.input[in_binding_idx].buffer];
            auto& dst = out_geo.buffers[slot];
            if(auto* src_gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&src.data))
            {
              auto* dst_gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&dst.data);
              if(dst_gpu && (dst_gpu->handle != src_gpu->handle || dst_gpu->byte_size != src_gpu->byte_size))
              {
                dst_gpu->handle = src_gpu->handle;
                dst_gpu->byte_size = src_gpu->byte_size;
                dst.dirty = true;
                any_handle_changed = true;
              }
            }
            else
            {
              forwardCpuBuffer(dst, src);
            }
          }
        }
      }

      for(std::size_t i = 0;
          i < slots.auxiliary.size() && i < binding.auxiliary_ssbos.size(); i++)
      {
        const auto& aux = binding.auxiliary_ssbos[i];
        const int64_t aux_offset = aux.owned ? 0 : aux.offset;
        refreshGpuSlot(slots.auxiliary[i], aux.buffer, aux_offset + aux.size);
        for(auto& oa : out_geo.auxiliary)
        {
          if(oa.buffer != slots.auxiliary[i] || oa.buffer < 0)
            continue;
          if(oa.byte_offset != aux_offset || oa.byte_size != aux.size)
          {
            oa.byte_offset = aux_offset;
            oa.byte_size = aux.size;
            any_handle_changed = true;
          }
          break;
        }
      }

      for(std::size_t i = 0; i < slots.storage.size() && i < m_storageBuffers.size(); i++)
      {
        // As the auxiliaries above: the published range follows the buffer's.
        const auto& sb = m_storageBuffers[i];
        const int64_t sb_offset = sb.owned ? 0 : sb.offset;
        refreshGpuSlot(slots.storage[i], sb.buffer, sb_offset + sb.size);
        for(auto& oa : out_geo.auxiliary)
        {
          if(oa.buffer != slots.storage[i] || oa.buffer < 0)
            continue;
          if(oa.byte_offset != sb_offset || oa.byte_size != sb.size)
          {
            oa.byte_offset = sb_offset;
            oa.byte_size = sb.size;
            any_handle_changed = true;
          }
          break;
        }
      }

      // Forwarded upstream auxiliaries. The structural rebuild appended them
      // after this node's own auxiliaries and storage buffers, and this fast
      // path used to leave them alone: an upstream that regrew or re-adopted
      // the buffer behind a forwarded name then kept being published through
      // this node under its OLD handle, and a consumer two hops down bound a
      // buffer its owner had retired. Matched by name, not position, so an
      // upstream whose auxiliary list changed shape cannot alias one name
      // onto another's buffer; a count change rebuilds instead (above).
      if(binding_upstream)
      {
        for(auto& oa : out_geo.auxiliary)
        {
          if(oa.buffer < slots.forwarded_aux_begin || oa.buffer >= slots.forwarded_aux_end
             || oa.buffer >= (int)out_geo.buffers.size())
            continue;
          const auto* in_aux = binding_upstream->find_auxiliary(oa.name);
          if(!in_aux || in_aux->buffer < 0
             || in_aux->buffer >= (int)binding_upstream->buffers.size())
            continue;
          const auto& src = binding_upstream->buffers[in_aux->buffer];
          auto& dst = out_geo.buffers[oa.buffer];
          if(auto* src_gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&src.data))
          {
            auto* dst_gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&dst.data);
            if(!dst_gpu)
            {
              dst = src;
              dst.dirty = true;
              any_handle_changed = true;
            }
            else if(
                dst_gpu->handle != src_gpu->handle
                || dst_gpu->byte_size != src_gpu->byte_size)
            {
              dst_gpu->handle = src_gpu->handle;
              dst_gpu->byte_size = src_gpu->byte_size;
              dst.dirty = true;
              any_handle_changed = true;
            }
          }
          else if(ossia::get_if<ossia::geometry::cpu_buffer>(&src.data))
          {
            forwardCpuBuffer(dst, src);
          }
          oa.byte_offset = in_aux->byte_offset;
          oa.byte_size = in_aux->byte_size;
        }
      }

      if(binding.uses_indirect_draw && binding.indirectBuffer)
      {
        out_geo.indirect_count = ossia::geometry::gpu_buffer{
            binding.indirectBuffer,
            binding.indirectBufferSize};
        if(binding.uses_indirect_count && binding.indirectCountBuffer)
          publishIndirectCountAux(out_geo, binding.indirectCountBuffer);
      }
      else if(binding_upstream
              && binding_upstream->indirect_count.handle)
      {
        // Mirror the full-rebuild path: forward upstream's indirect-draw buffer when
        // this CSF produces none.
        const auto ic
            = forwardedIndirectCommands(*binding_upstream, binding.auxiliary_ssbos);
        if(out_geo.indirect_count.handle != ic.handle
           || out_geo.indirect_count.byte_size != ic.byte_size)
        {
          out_geo.indirect_count = ic;
          any_handle_changed = true;
        }
      }

      // Re-forward upstream's CPU draw commands every frame. The vector
      // contents are immutable in the typical scene flow but the
      // binding's outputGeometry mesh holds a copy that can drift if
      // upstream rebuilds (e.g. a scene reload). Cheap re-assign each
      // frame; ScenePreprocessor's command list is at most ~1k entries.
      if(binding_upstream
         && (out_geo.indirect_count.handle != binding_upstream->indirect_count.handle
             || rewritesIndirectInPlace(*binding_upstream, binding.auxiliary_ssbos)))
      {
        out_geo.cpu_draw_commands.clear();
      }
      else if(binding_upstream && !binding_upstream->cpu_draw_commands.empty())
      {
        out_geo.cpu_draw_commands.assign(
            binding_upstream->cpu_draw_commands.begin(),
            binding_upstream->cpu_draw_commands.end());
      }

      // Re-forward upstream metadata that the rasterizer reads but the
      // CSF doesn't override: pipeline-state hints (blend, depth_write)
      // and filter metadata (filter_tag, filter_material_index).
      if(binding_upstream)
      {
        out_geo.blend                 = binding_upstream->blend;
        out_geo.depth_write           = binding_upstream->depth_write;
        out_geo.filter_tag            = binding_upstream->filter_tag;
        out_geo.filter_material_index = binding_upstream->filter_material_index;
      }

      {
        // Re-forward upstream auxiliary TEXTURES (skybox, baseColorArray,
        // shadow_map_array, …). Same forward as the structural-rebuild
        // path; needed every frame in case upstream rebakes (CubemapLoader
        // refresh, IBL bake, etc.). Skip names already declared by this
        // CSF or already pushed in this frame.
        out_geo.auxiliary_textures.clear();

        // Publish this CSF's own writable storage images (write_only and read_write
        // csf_image_input declarations) into the geometry cable's auxiliary_textures so
        // downstream consumers can resolve them by name -- the mirror of how
        // m_storageBuffers is forwarded into out_geo.buffers above.
        for(const auto& si : m_storageImages)
        {
          if(si.access == "read_only" || !si.texture)
            continue;
          out_geo.auxiliary_textures.push_back(
              ossia::geometry::auxiliary_texture{
                  .name = si.name.toStdString(),
                  .native_handle = si.texture,
                  .sampler_handle = nullptr});
        }

        // Same forward for write_only / read_write storage images
        // declared as nested aux on the geometry input (auto-allocated
        // in the binding setup with at.owned = true). Required for
        // voxelize_scene_aabb.csf's `voxel_grid` to ship downstream
        // when declared as a nested aux on the scene geometry input
        // rather than as a top-level csf_image_input.
        for(const auto& at : binding.auxiliary_textures)
        {
          if(!at.owned || !at.texture)
            continue;
          bool already_present = false;
          for(const auto& existing : out_geo.auxiliary_textures)
            if(existing.name == at.name) { already_present = true; break; }
          if(already_present)
            continue;
          out_geo.auxiliary_textures.push_back(
              ossia::geometry::auxiliary_texture{
                  .name = at.name,
                  .native_handle = at.texture,
                  .sampler_handle = nullptr});
        }
      }

      if(binding_upstream)
      {
        // Then forward upstream auxiliary textures, skipping any name
        // this CSF already published above so producer-side overrides
        // win over upstream defaults (consistent with the buffer-forward
        // shadowing rule).
        for(const auto& in_atx : binding_upstream->auxiliary_textures)
        {
          bool already_present = false;
          for(const auto& existing : out_geo.auxiliary_textures)
            if(existing.name == in_atx.name) { already_present = true; break; }
          if(already_present)
            continue;
          out_geo.auxiliary_textures.push_back(in_atx);
        }
        // And the acceleration structures the upstream geometry carries: a
        // ray tracing consumer downstream traces the scene they were built
        // from.
        if(!binding_upstream->auxiliary_acceleration_structures.empty()
           || !out_geo.auxiliary_acceleration_structures.empty())
          out_geo.auxiliary_acceleration_structures
              = binding_upstream->auxiliary_acceleration_structures;
      }

      // Only bump dirty_index if any handle actually changed,
      // so downstream acquireMesh picks up the new buffers, or if the
      // upstream list changed or was written: what this geometry passes on
      // of it (indices, attributes this node does not write) is the
      // upstream's own buffers.
      if(any_handle_changed || upstream_moved)
      {
        binding.outputGeometry.meshes->dirty_index++;
      }
    }

    // One output mesh per input mesh.
    if(mesh_count > 1)
    {
      auto& list = *binding.outputGeometry.meshes;
      list.meshes.resize(mesh_count);
      binding.mesh_seen.resize(mesh_count - 1);
      bool changed = false;
      for(std::size_t k = 0; k + 1 < (std::size_t)mesh_count; k++)
      {
        const auto [src_list, src] = furtherMesh(k);
        if(!src)
          continue;
        const std::pair seen{src_list, src_list->dirty_index};
        if(binding.mesh_seen[k] != seen)
        {
          list.meshes[k + 1] = *src;
          binding.mesh_seen[k] = seen;
          changed = true;
        }
        else if(auto& dst = list.meshes[k + 1];
                dst.buffers.size() == src->buffers.size())
        {
          // The same mesh as copied: its marks are those it has now.
          for(std::size_t b = 0; b < dst.buffers.size(); b++)
            dst.buffers[b].dirty = src->buffers[b].dirty;
        }
      }
      if(changed && !structure_changed)
        list.dirty_index++;
    }

    // Push to downstream; the further meshes are pushed with the first.
    if(m_meshIndex == 0)
      sendGeometry(renderer, binding.outlet_index, binding.outputGeometry);

    geo_binding_idx++;
  }
}

void RenderedCSFNode::sendGeometry(
    RenderList& renderer, int outlet, const ossia::geometry_spec& geometry)
{
  if(outlet < 0 || outlet >= (int)n.output.size())
    return;
  for(auto* out_edge : n.output[outlet]->edges)
  {
    auto* sink = out_edge->sink;
    if(!sink || !sink->node)
      continue;

    auto rendered = sink->node->renderedNodes.find(&renderer);
    if(rendered == sink->node->renderedNodes.end())
      continue;

    auto it = std::find(sink->node->input.begin(), sink->node->input.end(), sink);
    if(it == sink->node->input.end())
      continue;

    int port_idx = it - sink->node->input.begin();
    rendered->second->process(port_idx, geometry, out_edge->source);
  }
}


void RenderedCSFNode::createGraphicsPass(
    const TextureRenderTarget& rt, RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res)
{
  // Create a graphics pass to render our compute output texture to the render target
  static const constexpr auto vertex_shader = R"_(#version 450
layout(location = 0) in vec2 position;
layout(location = 1) in vec2 texcoord;

layout(location = 0) out vec2 v_texcoord;

layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

out gl_PerVertex { vec4 gl_Position; };

void main()
{
  v_texcoord = texcoord;
  gl_Position = renderer.clipSpaceCorrMatrix * vec4(position.xy, 0.0, 1.);
#if defined(QSHADER_SPIRV) || defined(QSHADER_HLSL) || defined(QSHADER_MSL)
  gl_Position.y = - gl_Position.y;
#endif
}
)_";

  static const constexpr auto fragment_shader_rgba = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform sampler2D outputTexture;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main() { fragColor = texture(outputTexture, v_texcoord); }
)_";
  static const constexpr auto fragment_shader_r = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform sampler2D outputTexture;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main() { fragColor = vec4(texture(outputTexture, v_texcoord).rrr, 1.0); }
)_";

  static const constexpr auto fragment_shader_rgba_3d = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform sampler3D outputTexture;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main()
{
  // The centre of a slice: of an even number of them, 0.5 is the edge between
  // two, where linear filtering gives their mean.
  float depth = float(textureSize(outputTexture, 0).z);
  float z = (floor(depth * 0.5) + 0.5) / depth;
  fragColor = texture(outputTexture, vec3(v_texcoord, z));
}
)_";
  static const constexpr auto fragment_shader_r_3d = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform sampler3D outputTexture;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main()
{
  // The centre of a slice: of an even number of them, 0.5 is the edge between
  // two, where linear filtering gives their mean.
  float depth = float(textureSize(outputTexture, 0).z);
  float z = (floor(depth * 0.5) + 0.5) / depth;
  fragColor = vec4(texture(outputTexture, vec3(v_texcoord, z)).rrr, 1.0);
}
)_";
  static const constexpr auto fragment_shader_rgba_array = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform sampler2DArray outputTexture;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main() { fragColor = texture(outputTexture, vec3(v_texcoord, 0.0)); }
)_";
  static const constexpr auto fragment_shader_r_array = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform sampler2DArray outputTexture;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main() { fragColor = vec4(texture(outputTexture, vec3(v_texcoord, 0.0)).rrr, 1.0); }
)_";
  static const constexpr auto fragment_shader_rgba_cube = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform samplerCube outputTexture;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main() { fragColor = texture(outputTexture, vec3(v_texcoord * 2.0 - 1.0, 1.0)); }
)_";
  static const constexpr auto fragment_shader_r_cube = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform samplerCube outputTexture;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main() { fragColor = vec4(texture(outputTexture, vec3(v_texcoord * 2.0 - 1.0, 1.0)).rrr, 1.0); }
)_";

  static const constexpr auto fragment_shader_uint_2d = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform usampler2D outputTexture;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main()
{
  const ivec2 size = textureSize(outputTexture, 0);
  const ivec2 p = min(ivec2(v_texcoord * vec2(size)), size - 1);
  fragColor = vec4(vec3(clamp(float(texelFetch(outputTexture, p, 0).r), 0.0, 1.0)), 1.0);
}
)_";
  static const constexpr auto fragment_shader_uint_3d = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform usampler3D outputTexture;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main()
{
  const ivec3 size = textureSize(outputTexture, 0);
  const ivec2 p = min(ivec2(v_texcoord * vec2(size.xy)), size.xy - 1);
  fragColor = vec4(vec3(clamp(float(texelFetch(outputTexture, ivec3(p, size.z / 2), 0).r), 0.0, 1.0)), 1.0);
}
)_";
  static const constexpr auto fragment_shader_uint_array = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform usampler2DArray outputTexture;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main()
{
  const ivec2 size = textureSize(outputTexture, 0).xy;
  const ivec2 p = min(ivec2(v_texcoord * vec2(size)), size - 1);
  fragColor = vec4(vec3(clamp(float(texelFetch(outputTexture, ivec3(p, 0), 0).r), 0.0, 1.0)), 1.0);
}
)_";
  static const constexpr auto fragment_shader_uint_cube = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform usamplerCube outputTexture;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main() { fragColor = vec4(vec3(clamp(float(texture(outputTexture, vec3(v_texcoord * 2.0 - 1.0, 1.0)).r), 0.0, 1.0)), 1.0); }
)_";
  static const constexpr auto fragment_shader_iint_2d = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform isampler2D outputTexture;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main()
{
  const ivec2 size = textureSize(outputTexture, 0);
  const ivec2 p = min(ivec2(v_texcoord * vec2(size)), size - 1);
  fragColor = vec4(vec3(clamp(float(texelFetch(outputTexture, p, 0).r), 0.0, 1.0)), 1.0);
}
)_";
  static const constexpr auto fragment_shader_iint_3d = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform isampler3D outputTexture;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main()
{
  const ivec3 size = textureSize(outputTexture, 0);
  const ivec2 p = min(ivec2(v_texcoord * vec2(size.xy)), size.xy - 1);
  fragColor = vec4(vec3(clamp(float(texelFetch(outputTexture, ivec3(p, size.z / 2), 0).r), 0.0, 1.0)), 1.0);
}
)_";
  static const constexpr auto fragment_shader_iint_array = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform isampler2DArray outputTexture;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main()
{
  const ivec2 size = textureSize(outputTexture, 0).xy;
  const ivec2 p = min(ivec2(v_texcoord * vec2(size)), size - 1);
  fragColor = vec4(vec3(clamp(float(texelFetch(outputTexture, ivec3(p, 0), 0).r), 0.0, 1.0)), 1.0);
}
)_";
  static const constexpr auto fragment_shader_iint_cube = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding = 3) uniform isamplerCube outputTexture;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main() { fragColor = vec4(vec3(clamp(float(texture(outputTexture, vec3(v_texcoord * 2.0 - 1.0, 1.0)).r), 0.0, 1.0)), 1.0); }
)_";

  const auto& mesh = renderer.defaultTriangle();

  // Find the texture for the specific output port this edge is connected to
  QRhiTexture* textureToRender = textureForOutput(*edge.source);
  if(!textureToRender)
  {
    qWarning() << "No output texture available for graphics pass";
    return;
  }

  // Integer storage formats need an INTEGER sampler: a usampler/isampler fetch
  // returns uvec4/ivec4, and binding one to a float `sampler` is
  // VUID-vkCmdDraw-format-07753 ("requires SINT/UINT component type"). These
  // formats exist precisely so a CSF can pack counters per voxel, so the
  // display pass has to be able to show them. Values are shown as occupancy --
  // clamped to [0,1] -- because an arbitrary counter has no natural mapping to
  // a colour, and 0-vs-nonzero is what these grids are usually inspected for.
  const auto formatSignedness = [](QRhiTexture::Format f) -> int {
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    switch(f)
    {
      case QRhiTexture::Format::R8UI:
      case QRhiTexture::Format::R32UI:
      case QRhiTexture::Format::RG32UI:
      case QRhiTexture::Format::RGBA32UI:
        return 1; // unsigned -> usampler
      case QRhiTexture::Format::R8SI:
      case QRhiTexture::Format::R32SI:
      case QRhiTexture::Format::RG32SI:
      case QRhiTexture::Format::RGBA32SI:
        return 2; // signed -> isampler
      default:
        break;
    }
#else
    Q_UNUSED(f);
#endif
    return 0; // float sampler
  };

  // Same format set the switch below treats as single-channel; factored out so
  // the kind-specific variants agree with the 2D path by construction.
  const auto isSingleChannelFormat = [](QRhiTexture::Format f) {
    switch(f)
    {
      case QRhiTexture::Format::R8:
      case QRhiTexture::Format::RED_OR_ALPHA8:
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
      case QRhiTexture::Format::R8UI:
      case QRhiTexture::Format::R32UI:
#endif
      case QRhiTexture::Format::R16:
      case QRhiTexture::Format::R16F:
      case QRhiTexture::Format::R32F:
      case QRhiTexture::Format::D16:
#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0)
      case QRhiTexture::Format::D24:
      case QRhiTexture::Format::D24S8:
#endif
      case QRhiTexture::Format::D32F:
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
      case QRhiTexture::Format::D32FS8:
#endif
        return true;
      default:
        return false;
    }
  };

  // Pick the display shader by the texture's KIND first, then its format.
  // Selecting on the format alone binds a 3D / cube / array view into a
  // `sampler2D`, which Vulkan rejects on every draw:
  //     VUID-vkCmdDraw-viewType-07752: ImageView type is
  //     VK_IMAGE_VIEW_TYPE_3D but the OpTypeImage has Dim = 2D
  // and the pass renders black.
  // SimpleRenderedISFNode::initMRTBlitPass applies the same rule to its
  // layered case.
  const auto texFlags = textureToRender->flags();
  const bool tex3D = texFlags.testFlag(QRhiTexture::ThreeDimensional);
  const bool texCube = texFlags.testFlag(QRhiTexture::CubeMap);
  const bool texArray = texFlags.testFlag(QRhiTexture::TextureArray);

  auto fmt = textureToRender->format();
  const int intKind = formatSignedness(fmt);
  const char* fragment_shader{};
  if(intKind != 0)
  {
    // Integer sampler type is forced by the FORMAT; kind still picks the Dim.
    if(intKind == 1)
      fragment_shader = tex3D     ? fragment_shader_uint_3d
                        : texCube ? fragment_shader_uint_cube
                        : texArray ? fragment_shader_uint_array
                                   : fragment_shader_uint_2d;
    else
      fragment_shader = tex3D     ? fragment_shader_iint_3d
                        : texCube ? fragment_shader_iint_cube
                        : texArray ? fragment_shader_iint_array
                                   : fragment_shader_iint_2d;
  }
  else if(tex3D || texCube || texArray)
  {
    // Single-channel and RGBA share one declaration per kind: the swizzle
    // differs, not the sampler type, so branch on format inside each.
    const bool single = isSingleChannelFormat(fmt);
    if(tex3D)
      fragment_shader = single ? fragment_shader_r_3d : fragment_shader_rgba_3d;
    else if(texCube)
      fragment_shader = single ? fragment_shader_r_cube : fragment_shader_rgba_cube;
    else
      fragment_shader = single ? fragment_shader_r_array : fragment_shader_rgba_array;
  }
  else
  switch(fmt)
  {
    case QRhiTexture::Format::R8:
    case QRhiTexture::Format::RED_OR_ALPHA8:
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    case QRhiTexture::Format::R8UI:
    case QRhiTexture::Format::R32UI:
#endif
    case QRhiTexture::Format::R16:
    case QRhiTexture::Format::R16F:
    case QRhiTexture::Format::R32F:
    case QRhiTexture::Format::D16:
#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0)
    case QRhiTexture::Format::D24:
    case QRhiTexture::Format::D24S8:
#endif
    case QRhiTexture::Format::D32F:
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    case QRhiTexture::Format::D32FS8:
#endif
      fragment_shader = fragment_shader_r;
      break;
    default:
      fragment_shader = fragment_shader_rgba;
      break;
  }

  const isf::csf_image_input* outImage{};
  for(const auto& [port, index] : m_outStorageImages)
  {
    if(port != edge.source || index >= (int)m_storageImages.size())
      continue;
    const auto name = m_storageImages[index].name.toStdString();
    for(const auto& in : n.m_descriptor.inputs)
      if(in.name == name)
        outImage = ossia::get_if<isf::csf_image_input>(&in.data);
  }
  const auto alpha = isf::resolve_alpha(n.m_descriptor);
  const auto composite = outImage ? isf::resolve_composite(n.m_descriptor, *outImage)
                                  : isf::resolve_composite(n.m_descriptor);
  QString copyShader = QString::fromLatin1(fragment_shader);
  if(isf::premultiplied_by_engine(alpha, composite))
    copyShader.insert(copyShader.lastIndexOf('}'), QStringLiteral("fragColor.rgb *= fragColor.a; "));

  auto [vertexS, fragmentS] = score::gfx::makeShaders(renderer.state, vertex_shader, copyShader);

  // Create a sampler for our output texture
  // Integer formats do not support linear filtering -- VUID-vkCmdDraw-magFilter-
  // 04553 requires the format to advertise SAMPLED_IMAGE_FILTER_LINEAR, and the
  // R/RG/RGBA {UI,SI} families do not. Nearest is also the only meaningful
  // filter for a counter: interpolating two voxel occupancy values invents data.
  const auto outputFilter
      = (intKind != 0) ? QRhiSampler::Nearest : QRhiSampler::Linear;
  QRhiSampler* outputSampler = renderer.state.rhi->newSampler(
    outputFilter, outputFilter, QRhiSampler::None,
    QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge);
  outputSampler->setName("RenderedCSFNode::OutputSampler");
  outputSampler->create();
    
  MeshBuffers meshBuffers = renderer.initMeshBuffer(mesh, res);
  
  auto pip = score::gfx::buildPipeline(
      renderer, mesh, vertexS, fragmentS, rt, nullptr, nullptr, 
      std::array<Sampler, 1>{Sampler{outputSampler, textureToRender}});
      
  if(pip.pipeline)
  {
    QRhiGraphicsPipeline::TargetBlend copyBlend = blendFor(alpha, composite);
    if(rt.texture && !formatSupportsBlending(rt.texture->format()))
      copyBlend = {};
    const QList<QRhiGraphicsPipeline::TargetBlend> copyBlends(
        std::max(1, rt.colorAttachmentCount()), copyBlend);
    pip.pipeline->setTargetBlends(copyBlends.begin(), copyBlends.end());
    if(!pip.pipeline->create())
    {
      pip.release();
      delete outputSampler;
      return;
    }
    m_graphicsPasses.emplace_back(&edge, GraphicsPass{pip, outputSampler, meshBuffers});
  }
  else
  {
    delete outputSampler;
  }
}

QString RenderedCSFNode::updateShaderWithImageFormats(QString current)
{
  int sampler_index = 0;
  for(const auto& input : n.m_descriptor.inputs)
  {
    if(auto tex_input = ossia::get_if<isf::texture_input>(&input.data))
    {
      sampler_index++;
    }
    if(auto image = ossia::get_if<isf::csf_image_input>(&input.data))
    {
      if(image->access == "read_only")
      {
        SCORE_ASSERT(sampler_index < m_inputSamplers.size());
        auto tex_n = m_inputSamplers[sampler_index].texture;
        if(!tex_n)
          return current;

        const auto fmt = tex_n->format();
        const auto layout_fmt = rhiTextureFormatToShaderLayoutFormatString(fmt);

        const auto before = QStringLiteral(", rgba8) readonly uniform image2D %1;").arg(input.name.c_str());
        const auto after = QStringLiteral(", %1) readonly uniform image2D %2;").arg(layout_fmt).arg(input.name.c_str());

        current.replace(before, after);
        sampler_index++;
      }
    }
  }
  return current;

}

//! The row length, in 32-bit words, the COLUMNS data block is read as: the
//! stride the word-aligned 32-bit columns of `table` share, 0 when they do
//! not share one (isf::column_accessors).
static uint32_t columnRowWords(const std::vector<uint32_t>& table) noexcept
{
  uint32_t stride = 0;
  for(std::size_t k = 0; k + 3 < table.size(); k += 4)
  {
    const uint32_t code = table[k + 2];
    if(table[k + 3] != 1 || (code != 1 && code != 8 && code != 9))
      continue;
    if(stride != 0 && table[k + 1] != stride)
      return 0;
    stride = table[k + 1];
  }
  return stride / 4;
}

std::vector<std::vector<uint32_t>> RenderedCSFNode::columnSpecialization() const
{
  std::vector<std::vector<uint32_t>> spec;
  const auto tableOf = [](const GeometryBinding& b) -> const std::vector<uint32_t>* {
    const GeometryBinding::AuxiliarySSBO* data{};
    const GeometryBinding::AuxiliarySSBO* meta{};
    for(const auto& a : b.auxiliary_ssbos)
    {
      if(a.column_block == 1)
        data = &a;
      else if(a.column_block == 2)
        meta = &a;
    }
    // A table resolved against an upstream geometry.
    if(!data || !meta || !data->column_from_mesh)
      return nullptr;
    return &meta->column_table;
  };
  int idx = 0;
  for(const auto& inp : n.m_descriptor.inputs)
  {
    auto* g = ossia::get_if<isf::geometry_input>(&inp.data);
    if(!g)
      continue;
    const int b = idx++;
    if(g->columns.empty())
      continue;
    auto& out = spec.emplace_back();
    if(b >= (int)m_geometryBindings.size())
      continue;
    const auto* t = tableOf(m_geometryBindings[b]);
    if(!t)
      continue;
    bool same = true;
    for(const auto& layer : m_meshLayers)
    {
      if(layer.passthrough || b >= (int)layer.bindings.size())
        continue;
      const auto* lt = tableOf(layer.bindings[b]);
      if(!lt || *lt != *t)
        same = false;
    }
    // The table, then the row length.
    if(same)
    {
      out = *t;
      out.push_back(columnRowWords(*t));
    }
  }
  return spec;
}

QString RenderedCSFNode::specializeColumns(
    QString src, const std::vector<std::vector<uint32_t>>& spec) const
{
  std::size_t k = 0;
  for(const auto& inp : n.m_descriptor.inputs)
  {
    auto* g = ossia::get_if<isf::geometry_input>(&inp.data);
    if(!g || g->columns.empty())
      continue;
    if(m_specializeColumns && k < spec.size() && spec[k].size() == 4 * g->columns.size() + 1)
    {
      const std::vector<uint32_t> table(spec[k].begin(), spec[k].end() - 1);
      const uint32_t rowWords = spec[k].back();
      const auto generic = isf::column_accessors(inp.name, g->columns);
      const auto fixed = isf::column_accessors(inp.name, g->columns, table, rowWords);
      src.replace(QString::fromStdString(generic), QString::fromStdString(fixed));
      src.replace(
          QString::fromStdString(isf::column_data_block(inp.name, 0)),
          QString::fromStdString(isf::column_data_block(inp.name, rowWords)));
    }
    k++;
  }
  return src;
}

void RenderedCSFNode::rebuildComputePipelines(RenderList& renderer)
{
  // Whatever fails below, the passes keep running the previous shader, and
  // the specialization it was compiled for stays the one compared against.
  CompiledComputePipelines fresh;
  if(!compileComputePipelines(renderer, fresh)
     || fresh.perPass.size() < m_computePasses.size())
    return;
  for(std::size_t i = 0; i < m_computePasses.size(); i++)
  {
    auto& pass = m_computePasses[i].second;
    if(pass.srb)
      fresh.perPass[i]->setShaderResourceBindings(pass.srb);
    if(!readsAccelerationStructures() && !fresh.perPass[i]->create())
    {
      qWarning() << "CSF: could not create the compute pipeline of pass" << i
                 << "; keeping the previous one";
      return;
    }
  }

  auto old = std::move(m_ownedPipelines);
  commitComputePipelines(fresh);
  for(std::size_t i = 0; i < m_computePasses.size(); i++)
  {
    auto& pass = m_computePasses[i].second;
    auto* p = m_perPassPipelines[i];
    for(auto& layer : m_meshLayers)
      if(i < layer.passes.size() && layer.passes[i].pipeline == pass.pipeline)
        layer.passes[i].pipeline = p;
    pass.pipeline = p;
  }
  for(auto* p : old)
    p->deleteLater();
}

// The bindings the storage images take: one each, two with a previous frame.
static int storageImageBindingCount(const isf::descriptor& desc) noexcept
{
  int count = 0;
  for(const auto& input : desc.inputs)
  {
    if(auto* img = ossia::get_if<isf::csf_image_input>(&input.data))
      count += img->persistent ? 2 : 1;
    else if(auto* geo = ossia::get_if<isf::geometry_input>(&input.data))
      for(const auto& atx : geo->auxiliary_textures)
        if(atx.is_storage)
          count++;
  }
  return count;
}

// libisf numbers the uniform blocks first, then the storage images. OpenGL
// binds an image to the unit of its number and may have only 8 units, while
// the blocks can have any number: `source` with the images from 0 and the
// blocks after them. Every other binding keeps its number.
static QString storageImagesFirst(const QString& source, int blocks, int images)
{
  const std::u16string_view text{
      reinterpret_cast<const char16_t*>(source.utf16()), std::size_t(source.size())};
  QString out;
  out.reserve(source.size() + 16);
  qsizetype copied = 0;
  for(auto m : ctre::search_all<"\\blayout\\s*\\([^)]*?\\bbinding\\s*=\\s*([0-9]+)">(text))
  {
    const auto digits = m.get<1>().to_view();
    const int number = QStringView{digits}.toInt();
    if(number >= blocks + images)
      continue;
    const qsizetype at = digits.data() - text.data();
    out += QStringView{source}.mid(copied, at - copied);
    out += QString::number(number < blocks ? number + images : number - blocks);
    copied = at + qsizetype(digits.size());
  }
  out += QStringView{source}.mid(copied);
  return out;
}

static int nextFreeBinding(const QString& source)
{
  static const QRegularExpression binding{QStringLiteral(R"(\bbinding\s*=\s*(\d+))")};
  int next = 0;
  for(auto it = binding.globalMatch(source); it.hasNext();)
    next = std::max(next, it.next().captured(1).toInt() + 1);
  return next;
}

bool RenderedCSFNode::compileComputePipelines(
    RenderList& renderer, CompiledComputePipelines& out)
{
  QRhi& rhi = *renderer.state.rhi;

  if(!rhi.isFeatureSupported(QRhi::Compute))
  {
    qWarning() << "Compute shaders not supported on this backend";
    return false;
  }

  try
  {
    // Prepare the shader template with image format substitution.
    // LOCAL_SIZE placeholders will be substituted per-pass below.
    out.source = updateShaderWithImageFormats(n.m_computeS);
    if(m_hasColumns)
    {
      out.spec = columnSpecialization();
      out.source = specializeColumns(out.source, out.spec);
    }
    if(const int images = storageImageBindingCount(n.m_descriptor);
       images > 0 && rhi.backend() == QRhi::OpenGLES2)
    {
      out.source = storageImagesFirst(out.source, m_materialUBO ? 3 : 2, images);
      m_uboBinding = images;
    }
    warnStorageImageUnits(rhi, "CSF", {&out.source});

    // One pipeline per LOCAL_SIZE; on D3D one per pass, its PASSINDEX a constant.
    const bool constantPassIndex = renderer.state.api == GraphicsApi::D3D11
                                   || renderer.state.api == GraphicsApi::D3D12;
    static constexpr char numWorkGroupsAlias[]
        = "#define gl_NumWorkGroups isf_process_uniforms.NUMWORKGROUPS_\n";
    const bool dispatchedCount
        = constantPassIndex && renderer.state.caps.dispatchIndirect
          && n.m_descriptor.csf_reads_num_workgroups
          && numWorkGroupsFromDispatchArgs(renderer.state.api)
          && out.source.contains(QLatin1String(numWorkGroupsAlias));
    if(dispatchedCount)
      out.dispatchedCountBinding = nextFreeBinding(out.source);

    std::map<std::pair<std::array<int, 3>, int>, QRhiComputePipeline*> pipelineCache;
    for(std::size_t passIdx = 0; passIdx < n.m_descriptor.csf_passes.size(); passIdx++)
    {
      const auto& passDesc = n.m_descriptor.csf_passes[passIdx];
      const auto key = std::make_pair(
          passDesc.local_size, constantPassIndex ? int(passIdx) : -1);
      const bool passDispatchedCount
          = dispatchedCount && passDesc.execution_type == "INDIRECT";
      out.dispatchedCountPasses.push_back(passDispatchedCount);

      auto it = pipelineCache.find(key);
      if(it != pipelineCache.end())
      {
        out.perPass.push_back(it->second);
      }
      else
      {
        QString src = out.source;
        src.replace("ISF_LOCAL_SIZE_X", QString::number(key.first[0]));
        src.replace("ISF_LOCAL_SIZE_Y", QString::number(key.first[1]));
        src.replace("ISF_LOCAL_SIZE_Z", QString::number(key.first[2]));
        if(key.second >= 0)
          src.replace(
              "#define PASSINDEX isf_process_uniforms.PASSINDEX_",
              QStringLiteral("#define PASSINDEX %1").arg(key.second));
        if(passDispatchedCount)
        {
          src.replace(
              QLatin1String(numWorkGroupsAlias),
              QStringLiteral("layout(std430, binding = %1) readonly buffer "
                             "isf_dispatched_workgroups_t { uvec4 count; } "
                             "isf_dispatched_workgroups;\n"
                             "#define gl_NumWorkGroups isf_dispatched_workgroups.count.xyz\n")
                  .arg(out.dispatchedCountBinding));
          src.replace(
              "#define isf_NumWorkGroups isf_process_uniforms.NUMWORKGROUPS_",
              "#define isf_NumWorkGroups gl_NumWorkGroups");
        }

        QShader compiled = score::gfx::makeCompute(renderer.state, src);

        auto& pipeline = out.owned.emplace_back(rhi.newComputePipeline());
        pipeline->setShaderStage(QRhiShaderStage(QRhiShaderStage::Compute, compiled));
        pipelineCache[key] = pipeline.get();
        out.perPass.push_back(pipeline.get());
      }
    }
  }
  catch(const std::exception& e)
  {
    qWarning() << "Failed to create compute shader:" << e.what();
    return false;
  }
  m_numWorkGroupsUniform = numWorkGroupsThroughUniform(renderer.state.api);
  return !out.perPass.empty();
}

void RenderedCSFNode::commitComputePipelines(CompiledComputePipelines& c)
{
  m_ownedPipelines.clear();
  for(auto& p : c.owned)
    m_ownedPipelines.push_back(p.release());
  c.owned.clear();
  m_perPassPipelines = std::move(c.perPass);
  m_computePipeline = m_perPassPipelines[0];
  m_computeShader = m_computePipeline->shaderStage().shader();
  m_computeShaderSource = std::move(c.source);
  m_columnSpec = std::move(c.spec);
  m_columnSpecGeneration = m_columnTablesGeneration;
  m_dispatchedCountPasses = std::move(c.dispatchedCountPasses);
  m_dispatchedCountBinding = c.dispatchedCountBinding;
}

void RenderedCSFNode::createComputePipeline(RenderList& renderer)
{
  CompiledComputePipelines c;
  if(compileComputePipelines(renderer, c))
    commitComputePipelines(c);
  else
    m_computePipeline = nullptr;
}

void RenderedCSFNode::dropSrbAdoptions(RenderList& renderer)
{
  // The render list releases once more when it is destroyed: no QRhi by then
  if(m_srbAdoptedBuffers.empty() && m_srbPreviousAdoptions.empty())
    return;

  QRhi& rhi = *renderer.state.rhi;
  for(auto* b : m_srbAdoptedBuffers)
    score::gfx::RenderList::dropAdoptedBuffer(rhi, b);
  m_srbAdoptedBuffers.clear();
  for(auto* b : m_srbPreviousAdoptions)
    score::gfx::RenderList::dropAdoptedBuffer(rhi, b);
  m_srbPreviousAdoptions.clear();
}

void RenderedCSFNode::adoptForSrb(QRhiBuffer* buf)
{
  auto& prev = m_srbPreviousAdoptions;
  if(auto it = std::find(prev.begin(), prev.end(), buf); it != prev.end())
    prev.erase(it);
  else
    score::gfx::RenderList::adoptBuffer(buf);
  m_srbAdoptedBuffers.push_back(buf);
}

namespace
{
// The bytes a producer published at `offset` in `buf`: `size`, or with 0 the
// rest of the buffer.
int64_t publishedExtent(const QRhiBuffer* buf, int64_t offset, int64_t size) noexcept
{
  if(size > 0)
    return size;
  return buf ? std::max<int64_t>(0, (int64_t)buf->size() - offset) : 0;
}
}

void RenderedCSFNode::refreshPortBlockExtents(RenderList& renderer)
{
  for(const auto& [name, src] : m_portBlockSources)
  {
    int64_t extent = -1;
    if(src.port_index < (int)this->node.input.size())
      if(auto* port = this->node.input[src.port_index]; !port->edges.empty())
        if(auto in = renderer.bufferForInput(*port->edges.front());
           in.handle
           && score::gfx::blockRefusal(
                  in.handle, src.uniform, in.byte_offset, in.byte_size, src.min_size)
                  .isEmpty())
          extent = publishedExtent(in.handle, in.byte_offset, in.byte_size);
    m_portBlockExtents[name] = extent;
  }
}

void RenderedCSFNode::buildComputeSrbBindings(
    RenderList& renderer, QRhiResourceUpdateBatch& res,
    QList<QRhiShaderResourceBinding>& bindings)
{
  QRhi& rhi = *renderer.state.rhi;

  // Both callers rebuild the whole list, every frame: a buffer the previous
  // build borrowed keeps its adoption, the others are dropped at the end.
  std::swap(m_srbAdoptedBuffers, m_srbPreviousAdoptions);
  m_srbAdoptedBuffers.clear();
  m_srbRangeHash = 0;

  // Pre-pass: collect physical buffers used with conflicting access modes
  // (read on one binding, write on another) so we can promote them to
  // bufferLoadStore. The Qt RHI / Vulkan validation layer rejects bindings
  // that reference the same buffer with different access flags within a pass.
  std::unordered_set<QRhiBuffer*> aliased_buffers;
  {
    std::unordered_map<QRhiBuffer*, int> access_flags; // 1=read, 2=write, 3=both
    int gb_idx = 0;
    for(const auto& inp : n.m_descriptor.inputs)
    {
      auto* g = ossia::get_if<isf::geometry_input>(&inp.data);
      if(!g)
        continue;
      if(gb_idx >= (int)m_geometryBindings.size())
        break;
      const auto& gb = m_geometryBindings[gb_idx++];

      for(int ai = 0; ai < (int)g->attributes.size() && ai < (int)gb.attribute_ssbos.size(); ai++)
      {
        const auto& req = g->attributes[ai];
        const auto& ssbo = gb.attribute_ssbos[ai];
        if(req.access == "none" || !ssbo.buffer)
          continue;
        int f = (req.access == "read_only") ? 1 : (req.access == "write_only") ? 2 : 3;
        access_flags[ssbo.buffer] |= f;
        if(req.access == "read_write" && ssbo.read_buffer
           && ssbo.read_buffer != ssbo.buffer)
          access_flags[ssbo.read_buffer] |= 1;
      }
      for(const auto& aux : gb.auxiliary_ssbos)
      {
        if(!aux.buffer)
          continue;
        int f = (aux.access == "read_only") ? 1 : (aux.access == "write_only") ? 2 : 3;
        access_flags[aux.buffer] |= f;
      }
    }
    for(const auto& [buf, flags] : access_flags)
      if(flags == 3)
        aliased_buffers.insert(buf);
  }

  // Binding 0: Renderer UBO (part of ProcessUBO in defaultUniforms). On OpenGL
  // the three UBOs come after the storage images (storageImagesFirst).
  bindings.append(QRhiShaderResourceBinding::uniformBuffer(
      m_uboBinding, QRhiShaderResourceBinding::ComputeStage, &renderer.outputUBO()));

  // Binding 1: Process UBO (time, passIndex, etc.)
  // Per-pass: actual pointer is patched by each caller after this returns.
  bindings.append(
      QRhiShaderResourceBinding::uniformBuffer(
          m_uboBinding + 1, QRhiShaderResourceBinding::ComputeStage, nullptr));

  // Binding 2: Material UBO (custom inputs)
  int bindingIndex = 2;
  if(m_materialUBO)
  {
    bindings.append(QRhiShaderResourceBinding::uniformBuffer(
        m_uboBinding + bindingIndex++, QRhiShaderResourceBinding::ComputeStage,
        m_materialUBO));
  }

  int imageBindingIndex = m_uboBinding > 0 ? 0 : bindingIndex;
  bindingIndex += storageImageBindingCount(n.m_descriptor);

  int input_port_index = 0;
  int input_image_index = 0;
  int output_port_index = 0;
  int output_image_index = 0;
  int geo_binding_index = 0;
  std::size_t audio_index = 0;
  // Process all resources in the order they appear in the descriptor
  // This ensures the binding indices match what the shader expects
  for(const auto& input : n.m_descriptor.inputs)
  {
    // Storage buffers
    if(auto* storage_in = ossia::get_if<isf::storage_input>(&input.data))
    {
      // Find the corresponding storage buffer
      auto it = std::find_if(m_storageBuffers.begin(), m_storageBuffers.end(),
          [&input](const StorageBuffer& sb) {
            return sb.name == QString::fromStdString(input.name);
          });

      if(it != m_storageBuffers.end() && it->buffer)
      {
        if(it->access == "read_only")
        {
          QRhiBuffer* buf = it->buffer; // Default dummy buffer
          int64_t buf_offset = it->owned ? 0 : it->offset;
          int64_t buf_size = it->owned ? 0 : it->size;
          int64_t port_extent = -1;
          auto port = this->node.input[input_port_index];
          if(!port->edges.empty())
          {
            auto input_buf = renderer.bufferForInput(*port->edges.front());
            // Only a buffer with StorageBuffer usage backs a storage block
            // (U42): a uniform-only one aborted Qt on OpenGL. The default
            // dummy stays bound instead.
            if(input_buf)
            {
              const QString why = score::gfx::blockRefusal(
                  input_buf.handle, false, input_buf.byte_offset, input_buf.byte_size, 0);
              auto& said = m_uniformRefusals[input.name];
              if(!why.isEmpty())
              {
                if(why != said)
                  qWarning().noquote()
                      << "score.gfx:" << QString::fromStdString(input.name) << why;
                said = why;
                input_buf = {};
              }
              else
                said.clear();
            }
            if(input_buf)
            {
              buf = input_buf.handle;
              buf_offset = input_buf.byte_offset;
              buf_size = input_buf.byte_size;
              port_extent = publishedExtent(buf, buf_offset, buf_size);
              // owned=false with no slot to hold it: without an adoption the
              // producer's release frees a buffer this SRB still binds.
              adoptForSrb(buf);
            }
          }
          m_portBlockExtents[input.name] = port_extent;
          m_portBlockSources[input.name] = {input_port_index, false, 0};
          bindings.append(storageBufferBinding(
              QRhiShaderResourceBinding::BufferLoad, bindingIndex++, buf, buf_offset,
              buf_size, m_srbRangeHash));
          input_port_index++;
        }
        else if(it->access == "write_only")
        {
          bindings.append(storageBufferBinding(
              QRhiShaderResourceBinding::BufferStore, bindingIndex++, it->buffer,
              it->owned ? 0 : it->offset, it->owned ? 0 : it->size, m_srbRangeHash));
          output_port_index++;
        }
        else // read_write
        {
          bindings.append(storageBufferBinding(
              QRhiShaderResourceBinding::BufferLoadStore, bindingIndex++, it->buffer,
              it->owned ? 0 : it->offset, it->owned ? 0 : it->size, m_srbRangeHash));
          output_port_index++;
        }
        if(storage_in->persistent)
          bindings.append(storageBufferBinding(
              QRhiShaderResourceBinding::BufferLoad, bindingIndex++,
              it->prev ? it->prev : it->buffer, 0, 0, m_srbRangeHash));
      }
      else
      {
        // Missing storage buffer: warn, and bump bindingIndex so the rest of
        // the layout stays in sync with the shader's expected slots.
        if(it == m_storageBuffers.end())
          qWarning() << "CSF: storage buffer not found for input"
                     << QString::fromStdString(input.name);
        else
          qWarning() << "CSF: cannot bind null buffer for input"
                     << QString::fromStdString(input.name);
        bindingIndex += storage_in->persistent ? 2 : 1;
      }

      // A write-access buffer whose layout ends in a flexible-array member gets a
      // synthesized "size" INPUT port on the model (setupCSF / isf_input_port_vis).
      // The write branches above only advance output_port_index, so advance the input
      // cursor here under the same flex-array condition used everywhere else; the
      // geometry branch does the equivalent for its $USER ports.
      if(storage_in->access.contains("write") && !storage_in->layout.empty()
         && storage_in->layout.back().type.find("[]") != std::string::npos)
      {
        input_port_index++;
      }
    }
    // Regular textures (sampled)
    else if(ossia::get_if<isf::texture_input>(&input.data))
    {
      // Regular sampled textures from m_inputSamplers
      if(input_image_index < m_inputSamplers.size())
      {
        auto sampler = m_inputSamplers[input_image_index].sampler;
        auto tex = m_inputSamplers[input_image_index].texture;
        if(sampler && tex)
        {
          bindings.append(
              QRhiShaderResourceBinding::sampledTexture(
                  bindingIndex, QRhiShaderResourceBinding::ComputeStage, tex, sampler));
        }
        else
        {
          qWarning() << "CSF: sampler/texture missing for texture_input"
                     << QString::fromStdString(input.name);
        }
      }
      else
      {
        qWarning() << "CSF: input_samplers under-allocated for texture_input"
                   << QString::fromStdString(input.name);
      }
      // Always bump bindingIndex to keep the shader-layout slot count stable.
      bindingIndex++;
      input_port_index++;
      input_image_index++;
    }
    // CSF storage images
    else if(auto image = ossia::get_if<isf::csf_image_input>(&input.data))
    {
      // Find the corresponding storage image
      auto it = std::find_if(m_storageImages.begin(), m_storageImages.end(),
          [&input](const StorageImage& si) {
            return si.name == QString::fromStdString(input.name);
          });

      if(it != m_storageImages.end())
      {
        if(it->access == "read_only")
        {
          if(input_image_index < m_inputSamplers.size())
          {
            auto sampler = m_inputSamplers[input_image_index].sampler;
            auto tex = m_inputSamplers[input_image_index].texture;
            if(tex)
            {
              bindings.append(
                  QRhiShaderResourceBinding::imageLoad(
                      imageBindingIndex, QRhiShaderResourceBinding::ComputeStage, tex, 0));
            }
            else
            {
              qWarning() << "CSF: missing read_only image texture for"
                         << QString::fromStdString(input.name);
            }
          }
          else
          {
            qWarning() << "CSF: input_samplers under-allocated for csf_image_input"
                       << QString::fromStdString(input.name);
          }
          imageBindingIndex++;
          input_port_index++;
          input_image_index++;
        }
        else
        {
          QRhiTexture::Format format
              = getTextureFormat(QString::fromStdString(image->format));
          QSize imageSize = getImageSize(*image, renderer.state.renderSize);
          if(imageSize.width() < 1 || imageSize.height() < 1)
            imageSize = renderer.state.renderSize;

          // Lazy-allocate the storage-image texture (and its persistent
          // _prev twin) on first emission. After init this branch is a
          // no-op (it->texture is already set), so the recreate path
          // re-emits against the existing handle.
          auto make_tex = [&](const char* suffix) -> QRhiTexture* {
            QRhiTexture* t{};
            if(image->isCube())
            {
              const int edge
                  = std::max(imageSize.width(), imageSize.height());
              QRhiTexture::Flags flags = QRhiTexture::CubeMap
                                         | QRhiTexture::UsedWithLoadStore
                                         | QRhiTexture::UsedAsTransferSource;
              t = rhi.newTexture(format, QSize(edge, edge), 1, flags);
            }
            else if(image->is3D())
            {
              int depth = !image->depth_expression.empty()
                  ? resolveDispatchExpression(image->depth_expression)
                  : imageSize.height();
              QRhiTexture::Flags flags = QRhiTexture::ThreeDimensional
                                         | QRhiTexture::UsedWithLoadStore
                                         | QRhiTexture::UsedAsTransferSource;
              t = rhi.newTexture(
                  format, imageSize.width(), imageSize.height(), depth, 1, flags);
            }
            else if(image->is_array)
            {
              int layers = !image->layers_expression.empty()
                  ? resolveDispatchExpression(image->layers_expression)
                  : 1;
              if(layers < 1) layers = 1;
              QRhiTexture::Flags flags
                  = QRhiTexture::UsedWithLoadStore | QRhiTexture::UsedAsTransferSource;
              t = rhi.newTextureArray(format, layers, imageSize, 1, flags);
            }
            else
            {
              // No RenderTarget flag: nothing attaches a CSF storage image to a
              // QRhiTextureRenderTarget; every consumer binds it as a sampler or a
              // load/store image. On D3D12 the flag is the sole trigger for
              // ALLOW_RENDER_TARGET, which puts the resource under the debug layer's
              // "must be initialized with a Discard/Clear/Copy" rule.
              QRhiTexture::Flags flags
                  = QRhiTexture::UsedWithLoadStore | QRhiTexture::UsedAsTransferSource;
              // Mip levels track the GENERATE_MIPS opt-in that gates the
              // generateMips() call in update(): without it nothing ever
              // writes levels > 0 and they stay uninitialized.
              if(image->generate_mips)
                flags |= QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips;
              t = rhi.newTexture(format, imageSize, 1, flags);
            }
            t->setName(
                ("RenderedCSFNode::storageImage::" + input.name + suffix).c_str());
            if(!t->create())
            {
              delete t;
              return nullptr;
            }
            // A read_write or persistent image is loaded before the first
            // dispatch stores into it. A write_only one is only stored.
            if(image->access != "write_only" || image->persistent)
              score::gfx::zeroTexture(rhi, res, *t);
            return t;
          };

          // Runtime resize (tests/gfx/CsfImage3dResize.cpp): a
          // $-driven WIDTH/HEIGHT/DEPTH (or layers) change must recreate the
          // allocation. Compare the
          // live texture against the freshly resolved size; on mismatch,
          // recreate and re-point every SRB that binds the old handle (same
          // replaceTexture idiom as the persistent ping-pong swap in
          // runInitialPasses). The downstream consumers sample the per-edge
          // render target the graphics blit pass draws into, so patching
          // this node's own passes is sufficient.
          const auto liveSizeMatches = [&](QRhiTexture* t) -> bool {
            if(!t)
              return true;
            if(image->isCube())
            {
              const int edge = std::max(imageSize.width(), imageSize.height());
              return t->pixelSize() == QSize(edge, edge);
            }
            if(image->is3D())
            {
              const int depth = !image->depth_expression.empty()
                  ? resolveDispatchExpression(image->depth_expression)
                  : imageSize.height();
              return t->pixelSize() == imageSize && t->depth() == depth;
            }
            if(image->is_array)
            {
              int layers = !image->layers_expression.empty()
                  ? resolveDispatchExpression(image->layers_expression)
                  : 1;
              if(layers < 1)
                layers = 1;
              return t->pixelSize() == imageSize && t->arraySize() == layers;
            }
            return t->pixelSize() == imageSize;
          };
          if(it->texture && !liveSizeMatches(it->texture))
          {
            QRhiTexture* oldTex = it->texture;
            QRhiTexture* oldRead = it->read_texture;
            if(QRhiTexture* newTex = make_tex(""))
            {
              it->texture = newTex;
              if(it->persistent && oldRead)
                it->read_texture = make_tex("_prev"); // null tolerated: guards below
              for(auto& [e2, cp] : m_computePasses)
              {
                if(!cp.srb)
                  continue;
                if(it->binding >= 0)
                  score::gfx::replaceTexture(*cp.srb, it->binding, newTex);
                if(it->prev_binding >= 0 && it->read_texture)
                  score::gfx::replaceTexture(
                      *cp.srb, it->prev_binding, it->read_texture);
              }
              const int myIndex = int(it - m_storageImages.begin());
              for(auto& [e2, gp] : m_graphicsPasses)
              {
                if(!gp.pipeline.srb || !gp.outputSampler)
                  continue;
                bool mine = false;
                bool own = false;
                for(const auto& [port, index] : m_outStorageImages)
                {
                  if(port == e2->source)
                  {
                    mine = (index == myIndex);
                    own = true;
                    break;
                  }
                }
                if(mine || (!own && m_outputTexture == oldTex))
                  score::gfx::replaceTexture(
                      *gp.pipeline.srb, gp.outputSampler, newTex);
              }
              if(m_outputTexture == oldTex)
                m_outputTexture = newTex;
              oldTex->deleteLater();
              if(oldRead && oldRead != it->read_texture)
                oldRead->deleteLater();
            }
          }
          if(!it->texture)
          {
            it->texture = make_tex("");
            if(it->texture && !m_outputTexture)
            {
              m_outputTexture = it->texture;
              m_outputFormat = format;
            }
          }
          if(it->persistent && !it->read_texture)
            it->read_texture = make_tex("_prev");

          it->binding = imageBindingIndex;
          if(it->access == "write_only" && it->texture)
          {
            bindings.append(
                QRhiShaderResourceBinding::imageStore(
                    imageBindingIndex++, QRhiShaderResourceBinding::ComputeStage, it->texture,
                    0));
          }
          else if(it->access == "read_write" && it->texture)
          {
            bindings.append(
                QRhiShaderResourceBinding::imageLoadStore(
                    imageBindingIndex++, QRhiShaderResourceBinding::ComputeStage, it->texture,
                    0));
          }
          else
          {
            if(!it->texture)
              qWarning() << "CSF: missing storage-image texture for"
                         << QString::fromStdString(input.name);
            imageBindingIndex++; // keep indices synchronized with shader layout
          }

          // Persistent pair: `<name>_prev` readonly at the adjacent slot, always
          // the read texture. On the first frame, which has no previous one,
          // runGeometryPasses copies `texture` into it before each pass, so a
          // pass reads what the earlier passes of that frame wrote (an init
          // pass, typically) but never the image it is writing: bound to
          // `texture` itself, a pass reading `_prev` at a texel it already
          // wrote read its own output (and on D3D11 the two UAVs of one
          // texture overlap, which drops the whole CSSetUnorderedAccessViews).
          if(it->persistent)
          {
            QRhiTexture* prev_tex = it->read_texture;
            if(!prev_tex)
              prev_tex = it->texture;
            it->prev_binding = imageBindingIndex;
            if(prev_tex)
            {
              bindings.append(
                  QRhiShaderResourceBinding::imageLoad(
                      imageBindingIndex++, QRhiShaderResourceBinding::ComputeStage,
                      prev_tex, 0));
            }
            else
            {
              qWarning() << "CSF: missing persistent _prev texture for"
                         << QString::fromStdString(input.name);
              imageBindingIndex++;
            }
          }
          output_port_index++;
          output_image_index++;
        }
      }
      else
      {
        qWarning() << "CSF: storage image not found for"
                   << QString::fromStdString(input.name);
        imageBindingIndex++;
        if(image->persistent)
          imageBindingIndex++;
      }
    }
    // Geometry inputs: bind per-attribute SSBOs
    else if(auto* geo_input = ossia::get_if<isf::geometry_input>(&input.data))
    {
      if(geo_binding_index < (int)m_geometryBindings.size())
      {
        auto& binding = m_geometryBindings[geo_binding_index];

        // Helper: emit a binding for buf with the given access mode, promoting
        // to bufferLoadStore when the buffer is aliased across multiple bindings
        // with conflicting accesses (avoids Vulkan validation warnings).
        auto appendBufBinding = [&](QRhiBuffer* buf, const std::string& access,
                                    int64_t offset = 0, int64_t size = 0)
        {
          const bool aliased = aliased_buffers.count(buf) > 0;
          const auto type = (access == "read_write" || aliased)
                                ? QRhiShaderResourceBinding::BufferLoadStore
                                : (access == "read_only")
                                      ? QRhiShaderResourceBinding::BufferLoad
                                      : QRhiShaderResourceBinding::BufferStore;
          bindings.append(storageBufferBinding(
              type, bindingIndex++, buf, offset, size, m_srbRangeHash));
        };

        // RUNTIME: the info words, then the index buffer (isf.cpp
        // runtime_accessors). Before the first update, no draws.
        if(geo_input->runtime)
        {
          auto& info = binding.runtime_info;
          if(!info.buffer)
          {
            info.buffer = rhi.newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer, 16);
            info.buffer->setName("CSF_GeomRuntime");
            info.buffer->create();
            info.size = 16;
            info.owned = true;
            RhiClearBuffer::clearBuffer(rhi, res, info.buffer, 0, 16);
            binding.runtime_words.clear();
          }
          appendBufBinding(info.buffer, "read_only");
          appendBufBinding(
              binding.runtime_index.buffer ? binding.runtime_index.buffer : info.buffer,
              "read_only");
        }

        for(int attr_idx = 0; attr_idx < (int)geo_input->attributes.size(); attr_idx++)
        {
          if(attr_idx >= (int)binding.attribute_ssbos.size())
            break;

          const auto& req = geo_input->attributes[attr_idx];
          auto& ssbo = binding.attribute_ssbos[attr_idx];

          // "none" access: forwarded via COPY_FROM, no binding needed
          if(req.access == "none")
            continue;

          if(!ssbo.buffer)
          {
            const int64_t elem_stride = std430ArrayStride(req.type, n.m_descriptor);
            ssbo.buffer = rhi.newBuffer(
                QRhiBuffer::Static,
                QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer, elem_stride);
            ssbo.buffer->setName(QByteArray("CSF_GeomFB_") + req.name.c_str());
            ssbo.buffer->create();
            ssbo.size = elem_stride;
            ssbo.owned = true;
            if(!req.default_value.empty())
            {
              const QByteArray data = attributeFallbackData(req, elem_stride, elem_stride);
              res.uploadStaticBuffer(ssbo.buffer, 0, elem_stride, data.constData());
              ssbo.fallback = true;
            }
            else
            {
              // A new buffer holds whatever its memory held before.
              RhiClearBuffer::clearBuffer(rhi, res, ssbo.buffer, 0, (quint32)elem_stride);
            }
          }

          // read_only and write_only bind one buffer; every read_write binds
          // two, _in and _out, whether or not it gathers.
          if(req.access == "read_only" || req.access == "write_only")
          {
            if(ssbo.owned)
              appendBufBinding(ssbo.buffer, req.access);
            else
              appendBufBinding(
                  ssbo.buffer, req.access, ssbo.offset, ssbo.size - ssbo.offset);
          }
          else // read_write -> 2 bindings: _in (readonly) + _out (read-write)
          {
            // On the first feedback frame (pending_initial_copy), use the same
            // buffer for both _in and _out so the shader can init + simulate
            // in the same frame.  After the frame we copy buffer->read_buffer.
            // The snapshot must MATCH the buffer it shadows. Allocating it once
            // behind a `!read_buffer` guard sized it from whatever the buffer
            // happened to be at first bind -- one element, before the vertex
            // count resolved -- and every later index then read past its end:
            // zeros under Vulkan robustness, and a diffusion stencil reading
            // zero neighbours collapses the field on its first dispatch.
            //
            // D3D11 needs the snapshot for EVERY read_write, gathering or not:
            // one buffer as both _in and _out is the same resource in two CS
            // slots (two views of one UAV, or an SRV next to a UAV once
            // readonly blocks are baked as SRVs), and the D3D11 runtime drops
            // the overlapping bind, so the dispatch writes nothing.
            // runGeometryPasses refreshes it before every pass, so a pass
            // still reads what the previous one wrote, as in place.
            const bool distinct_in = req.gathers || rhi.backend() == QRhi::D3D11;
            if(distinct_in && !binding.is_feedback_receiver && ssbo.buffer
               && ssbo.buffer->size() > 0
               && (!ssbo.read_buffer || ssbo.read_buffer->size() != ssbo.buffer->size()))
            {
              if(ssbo.read_buffer)
              {
                renderer.releaseBuffer(ssbo.read_buffer);
                ssbo.read_buffer = nullptr;
                ssbo.read_buffer_is_snapshot = false;
              }
              auto* snap = rhi.newBuffer(
                  QRhiBuffer::Static,
                  QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer,
                  ssbo.buffer->size());
              snap->setName(QByteArray("CSF_GeomSnap_") + req.name.c_str());
              if(snap->create())
              {
                RhiClearBuffer::clearBuffer(
                    rhi, res, snap, 0, (quint32)ssbo.buffer->size());
                ssbo.read_buffer = snap;
                ssbo.read_buffer_is_snapshot = true;
              }
              else
                delete snap;
            }

            // _in is read at the same indices as _out, so it must be the same
            // size: under robust access an out-of-range read returns zero and
            // the shader silently computes on zeros.
            if(ssbo.read_buffer && ssbo.buffer
               && ssbo.read_buffer->size() != ssbo.buffer->size()
               && !ssbo.warned_size_mismatch)
            {
              ssbo.warned_size_mismatch = true;
              qWarning("score.gfx: geometry attribute '%s': _in is %lld bytes "
                       "against a %lld-byte _out, reads past the end return zero",
                       req.name.c_str(), (long long)ssbo.read_buffer->size(),
                       (long long)ssbo.buffer->size());
            }

            // A feedback receiver owns the pair it swaps. Borrowed here means
            // the write half is still the shared upstream handle adopted before
            // the loop closed, so the swap pairs an owned read half against a
            // buffer this node does not own. Re-adoption is already prevented
            // once is_feedback_receiver is set; what persists is the handle
            // taken before that.
            if(binding.is_feedback_receiver && ssbo.read_buffer && !ssbo.owned
               && !ssbo.warned_borrowed_pair)
            {
              ssbo.warned_borrowed_pair = true;
              qWarning("score.gfx: geometry attribute '%s': feedback receiver is "
                       "ping-ponging a write half it does not own, so the pair is "
                       "shared with upstream",
                       req.name.c_str());
            }

            // No same-buffer first frame on D3D11 either (see above): the
            // receiver reads its read_buffer, which runGeometryPasses seeds
            // from the buffer before each pass of that frame.
            const bool same_buffer_first_frame = rhi.backend() != QRhi::D3D11;
            QRhiBuffer* read_buf
                = (ssbo.read_buffer
                   && (!binding.pending_initial_copy || !same_buffer_first_frame))
                      ? ssbo.read_buffer
                      : ssbo.buffer;
            // An upstream buffer the shader works on in place may be larger than
            // the data in it; a snapshot has the layout of the buffer it shadows.
            const int64_t offset = ssbo.owned ? 0 : ssbo.offset;
            const int64_t size = ssbo.owned ? 0 : ssbo.size - offset;
            if(read_buf == ssbo.buffer)
              appendBufBinding(read_buf, "read_write", offset, size);
            else if(ssbo.read_buffer_is_snapshot)
              appendBufBinding(read_buf, "read_only", offset, size);
            else
              appendBufBinding(read_buf, "read_only");
            appendBufBinding(ssbo.buffer, "read_write", offset, size);
          }
        }

        // Auxiliary SSBOs for this geometry input
        for(auto& aux : binding.auxiliary_ssbos)
        {

          if(!aux.buffer)
          {
            // Create a fallback buffer so no binding index is skipped. The usage flag must
            // match the aux kind: binding a StorageBuffer-only buffer as a UBO, or the
            // reverse, is rejected by the Vulkan validation layer.
            //
            // Sized from the shader's own LAYOUT rather than a fixed guess -- aux.size is 0
            // here, since it is only assigned where a buffer already exists.
            //
            // A storage fallback can later be forwarded as the geometry's
            // indirect-draw buffer (forwardedIndirectCommands), so it also
            // takes IndirectBuffer, like the CSF_GeoAuxRestore_ buffers.
            QRhiBuffer::UsageFlags fallback_usage = aux.is_uniform
                ? QRhiBuffer::UniformBuffer
                : QRhiBuffer::StorageBuffer;
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
            if(!aux.is_uniform)
              fallback_usage |= QRhiBuffer::IndirectBuffer;
#endif
            const int64_t declared_size = aux.is_uniform
                ? score::gfx::calculateUniformBlockSize(
                      aux.layout, 0, n.m_descriptor)
                : score::gfx::calculateStorageBufferSize(
                      aux.layout, 1, n.m_descriptor);
            const quint32 fallback_size = (quint32)std::max<int64_t>(
                declared_size, aux.is_uniform ? 256 : 16);
            aux.buffer = rhi.newBuffer(
                score::gfx::bufferTypeFor(fallback_usage, QRhiBuffer::Static),
                fallback_usage, fallback_size);
            aux.buffer->setName(QByteArray("CSF_AuxFB_") + aux.name.c_str());
            if(aux.buffer->create())
              RhiClearBuffer::clearBuffer(rhi, res, aux.buffer, 0, fallback_size);
            else
              qWarning() << "CSF: could not create the fallback buffer for"
                         << aux.name.c_str();
            aux.size = fallback_size;
            aux.owned = true;
          }

          if(aux.is_uniform)
          {
            // std140 UBO kind: bind as uniform, not load/store. Access
            // field is ignored (UBOs are read-only in GLSL).
            bindings.append(uniformBufferBinding(
                rhi, bindingIndex++, aux.buffer, aux.owned ? 0 : aux.offset,
                aux.owned ? 0 : aux.size, m_srbRangeHash));
          }
          else if(aux.owned)
          {
            appendBufBinding(aux.buffer, aux.access);
          }
          else
          {
            appendBufBinding(aux.buffer, aux.access, aux.offset, aux.size);
          }
        }

        // Auxiliary textures for this geometry input — placed right
        // after aux SSBOs, matching the GLSL emission order in
        // parse_csf. Sampled entries → sampledTexture binding; storage
        // entries → imageLoad / imageStore / imageLoadStore per access.
        for(auto& at : binding.auxiliary_textures)
        {
          if(!at.texture)
            at.texture = at.placeholder;

          QRhiShaderResourceBinding b;
          if(at.is_storage)
          {
            if(at.access == "read_only")
              b = QRhiShaderResourceBinding::imageLoad(
                  imageBindingIndex, QRhiShaderResourceBinding::ComputeStage,
                  at.texture, 0);
            else if(at.access == "write_only")
              b = QRhiShaderResourceBinding::imageStore(
                  imageBindingIndex, QRhiShaderResourceBinding::ComputeStage,
                  at.texture, 0);
            else
              b = QRhiShaderResourceBinding::imageLoadStore(
                  imageBindingIndex, QRhiShaderResourceBinding::ComputeStage,
                  at.texture, 0);
            bindings.append(b);
            at.binding = imageBindingIndex;
            imageBindingIndex++;
            continue;
          }
          b = QRhiShaderResourceBinding::sampledTexture(
              bindingIndex, QRhiShaderResourceBinding::ComputeStage,
              at.texture, at.sampler);
          bindings.append(b);
          at.binding = bindingIndex;
          bindingIndex++;
        }

        if(binding.uses_indirect_draw && binding.indirectBuffer)
        {
          bindings.append(QRhiShaderResourceBinding::bufferLoadStore(
              bindingIndex++, QRhiShaderResourceBinding::ComputeStage,
              binding.indirectBuffer));
          // Count SSBO immediately after the command SSBO — libisf emits the
          // two declarations adjacently in the same order (isf.cpp, the
          // ISF_INDIRECT_COUNT emit); the binding numbers must line up.
          if(binding.uses_indirect_count && binding.indirectCountBuffer)
          {
            bindings.append(QRhiShaderResourceBinding::bufferLoadStore(
                bindingIndex++, QRhiShaderResourceBinding::ComputeStage,
                binding.indirectCountBuffer));
          }
        }

        geo_binding_index++;
      }
      // Inlet port for upstream geometry, created either by empty ATTRIBUTES (pure
      // pass-through) or by at least one read_only / read_write attribute. Either way
      // the geometry input owns exactly one entry in node.input, which the following
      // storage_input / texture_input entries address by position, so the cursor must
      // advance past it.
      if(geo_input->passes_through() || geo_input->reads_upstream())
        input_port_index++;
      // Skip $USER ports for this geometry input. INDIRECT.COUNT is not
      // counted: ISFNode's visitor creates no port for a $USER in
      // INDIRECT.COUNT (ISFNode.cpp:244-287), so counting one here would shift
      // every later input port by one. (Mirrored in initState.)
      if(geo_input->vertex_count.find("$USER") != std::string::npos) input_port_index++;
      if(geo_input->instance_count.find("$USER") != std::string::npos) input_port_index++;
      for(const auto& aux : geo_input->auxiliary)
        if(aux.size.find("$USER") != std::string::npos) input_port_index++;
    }
    else if(
        ossia::get_if<isf::audio_input>(&input.data)
        || ossia::get_if<isf::audioFFT_input>(&input.data)
        || ossia::get_if<isf::audioHist_input>(&input.data))
    {
      if(audio_index < m_audioSamplers.size())
      {
        auto sampler = m_audioSamplers[audio_index].sampler;
        auto tex = m_audioSamplers[audio_index].texture;
        bindings.append(QRhiShaderResourceBinding::sampledTexture(
            bindingIndex, QRhiShaderResourceBinding::ComputeStage,
            tex ? tex : &renderer.emptyTexture(), sampler));
      }
      else
      {
        qWarning() << "CSF: audio samplers under-allocated for"
                   << QString::fromStdString(input.name);
      }
      bindingIndex++;
      input_port_index++;
      audio_index++;
    }
    else if(auto* uni = ossia::get_if<isf::uniform_input>(&input.data))
    {
      // A uniform block takes a binding at its position (isf.cpp parse_csf),
      // fed by its Buffer inlet, or zeros with nothing cabled.
      // At the range its producer publishes, and only when that buffer can
      // back the block (shader board U42): the whole buffer was bound from
      // byte 0, an undersized one too.
      QRhiBuffer* buf{};
      score::gfx::BufferRange range{};
      int64_t port_extent = -1;
      const int64_t min_size
          = score::gfx::minimumUniformBlockSize(uni->layout, n.m_descriptor);
      m_portBlockSources[input.name] = {input_port_index, true, min_size};
      if(input_port_index < (int)this->node.input.size())
        if(auto* port = this->node.input[input_port_index]; !port->edges.empty())
          if(auto in = renderer.bufferForInput(*port->edges.front()); in.handle)
          {
            const QString why = score::gfx::blockRefusal(
                in.handle, true, in.byte_offset, in.byte_size, min_size);
            auto& said = m_uniformRefusals[input.name];
            if(why.isEmpty())
            {
              said.clear();
              buf = in.handle;
              range = score::gfx::bindableRange(
                  buf, in.byte_offset, in.byte_size, input.name.c_str(), true);
              port_extent = publishedExtent(buf, in.byte_offset, in.byte_size);
              adoptForSrb(buf);
            }
            else if(why != said)
            {
              qWarning().noquote()
                  << "score.gfx:" << QString::fromStdString(input.name) << why;
              said = why;
            }
          }
      m_portBlockExtents[input.name] = port_extent;
      if(!buf)
      {
        auto& ph = m_uniformPlaceholders[input.name];
        if(!ph)
        {
          const auto size = (quint32)std::max<int64_t>(
              256, score::gfx::calculateUniformBlockSize(uni->layout, 0, n.m_descriptor));
          ph = rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, size);
          ph->setName(QByteArray("RenderedCSFNode::uniform::") + input.name.c_str());
          if(ph->create())
          {
            const std::vector<char> zeros(size, 0);
            res.updateDynamicBuffer(ph, 0, size, zeros.data());
          }
          else
          {
            delete ph;
            ph = nullptr;
          }
        }
        buf = ph;
      }
      if(buf && range.size > 0)
        bindings.append(QRhiShaderResourceBinding::uniformBuffer(
            bindingIndex, QRhiShaderResourceBinding::ComputeStage, buf, range.offset,
            range.size));
      else if(buf)
        bindings.append(QRhiShaderResourceBinding::uniformBuffer(
            bindingIndex, QRhiShaderResourceBinding::ComputeStage, buf));
      bindingIndex++;
      input_port_index++;
    }
    else
    {
      input_port_index++;
    }
  }

  if(m_dispatchedCountBinding >= 0)
  {
    if(!m_dispatchedCount)
    {
      m_dispatchedCount = rhi.newBuffer(
          QRhiBuffer::Static, QRhiBuffer::StorageBuffer, 4 * sizeof(quint32));
      m_dispatchedCount->setName("RenderedCSFNode::dispatchedWorkGroups");
      if(m_dispatchedCount->create())
      {
        const quint32 one[4]{1, 1, 1, 0};
        res.uploadStaticBuffer(m_dispatchedCount, 0, sizeof(one), one);
      }
      else
      {
        delete m_dispatchedCount;
        m_dispatchedCount = nullptr;
      }
    }
    if(m_dispatchedCount)
      bindings.append(QRhiShaderResourceBinding::bufferLoad(
          m_dispatchedCountBinding, QRhiShaderResourceBinding::ComputeStage,
          m_dispatchedCount));
  }

  for(auto* b : m_srbPreviousAdoptions)
    score::gfx::RenderList::dropAdoptedBuffer(rhi, b);
  m_srbPreviousAdoptions.clear();
}

void RenderedCSFNode::initComputeSRBAndPasses(
    RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  QRhi& rhi = *renderer.state.rhi;

  m_hasColumns = false;
  for(const auto& inp : n.m_descriptor.inputs)
    if(auto* g = ossia::get_if<isf::geometry_input>(&inp.data); g && !g->columns.empty())
      m_hasColumns = true;

  // COLUMNS compile against the upstream layout when it is already known:
  // resolve the geometry first.
  if(m_hasColumns)
  {
    updateStorageBuffers(renderer, res);
    updateGeometryBindings(renderer, res);
  }

  if(!m_computePipeline)
  {
    createComputePipeline(renderer);
  }

  if(!m_computePipeline)
    return;

  // Ensure storage buffers are created before setting up bindings
  updateStorageBuffers(renderer, res);

  // Eagerly populate geometry bindings so we can detect buffer aliasing across
  // attribute/auxiliary SSBOs (caused by feedback edges sharing the same
  // physical buffer with conflicting access modes) BEFORE we emit any binding.
  updateGeometryBindings(renderer, res);

  // Single source of truth for the bindings list (also used by
  // recreateShaderResourceBindings — see buildComputeSrbBindings).
  QList<QRhiShaderResourceBinding> bindings;
  buildComputeSrbBindings(renderer, res, bindings);

  // Set the SRB on the pipeline and create it
  {
    // Create one ComputePass entry for each CSF pass, each with their own pipeline, ProcessUBO and SRB
    for(std::size_t passIdx = 0; passIdx < n.m_descriptor.csf_passes.size(); passIdx++)
    {
      // Create a separate ProcessUBO for this pass
      QRhiBuffer* passProcessUBO = rhi.newBuffer(
          QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(ProcessUBO));
      passProcessUBO->setName(QStringLiteral("RenderedCSFNode::pass%1::processUBO")
                                  .arg(passIdx)
                                  .toLocal8Bit());
      if(!passProcessUBO->create())
      {
        qWarning() << "Failed to create ProcessUBO for CSF pass" << passIdx;
        delete passProcessUBO;
        continue;
      }

      // Create separate SRB for this pass with the specific ProcessUBO
      QRhiShaderResourceBindings* passSRB = rhi.newShaderResourceBindings();
      passSRB->setName(QString("passSRB.%1").arg(passIdx).toUtf8());

      // Replace the ProcessUBO binding (binding 1) with this pass's ProcessUBO
      // We know binding 1 is the ProcessUBO because we created it that way
      bindings[1] = processUBOBinding(passProcessUBO);

      passSRB->setBindings(bindings.cbegin(), bindings.cend());
      if(!passSRB->create())
      {
        qWarning() << "Failed to create SRB for CSF pass" << passIdx;
        delete passSRB;
        delete passProcessUBO;
        continue;
      }

      auto* passPipeline = (passIdx < m_perPassPipelines.size())
                              ? m_perPassPipelines[passIdx]
                              : m_computePipeline;

      // Each pipeline needs its SRB set and finalized
      passPipeline->setShaderResourceBindings(passSRB);
      // (A shader with ray queries runs on a native pipeline: QRhi's would
      // lack the acceleration structure in its layout.)
      if(!readsAccelerationStructures() && !passPipeline->create())
      {
        qWarning() << "Failed to create compute pipeline for pass" << passIdx;
        delete passSRB;
        delete passProcessUBO;
        continue;
      }

      m_computePasses.emplace_back(
          nullptr, ComputePass{passPipeline, passSRB, passProcessUBO});
    }
  }
}

void RenderedCSFNode::initState(RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  QRhi& rhi = *renderer.state.rhi;
  m_framesOff = kReleaseOutputsAfter;
  followEnabledBy();

  // Reset the "first frame" gate so that generateMips() in update() waits
  // for the upstream pass to actually write the input textures before being
  // called -- see the matching comment in update().
  m_inputsHaveBeenWritten = false;

  if(!rhi.isFeatureSupported(QRhi::Compute))
  {
    qWarning() << "Compute shaders not supported on this backend";
    return;
  }

  // ProcessUBO will be created per-pass in initComputeSRBAndPasses

  // Initialize GPU buffer scatter for format conversion
  m_gpuScatterAvailable = m_gpuScatter.init(renderer.state);
  m_uboStride = rhi.ubufAligned(sizeof(ProcessUBO));

  // Create the material UBO
  // Only the shader-visible part is bound: a USER pass appends dispatch-count
  // ports past it, and binding those would take the slot the shader assigns to
  // its first storage resource.
  m_materialSize = n.m_materialUBOSize;
  if(m_materialSize > 0)
  {
    m_materialUBO = rhi.newBuffer(
        QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, m_materialSize);
    m_materialUBO->setName("RenderedCSFNode::init::m_materialUBO");
    if(!m_materialUBO->create())
    {
      qWarning() << "Failed to create uniform buffer";
      delete m_materialUBO;
      m_materialUBO = nullptr;
    }
    else if(n.m_material_data)
    {
      res.updateDynamicBuffer(m_materialUBO, 0, m_materialSize, n.m_material_data.get());
    }
  }

  SCORE_ASSERT(m_computePasses.empty());
  SCORE_ASSERT(m_inputSamplers.empty());

  m_inputSamplers = initInputSamplers(this->n, renderer, n.input, &n.descriptor());
  m_audioSamplers = initAudioTextures(renderer, n.m_audio_textures);

  int sb_index = 0;
  int outlet_index = 0;
  int input_port_index = 0; // tracks which input port we're at
  auto& outlets = n.output;
  for(const auto& input : n.m_descriptor.inputs)
  {
    // Handle storage buffers
    if(auto* storage = ossia::get_if<isf::storage_input>(&input.data))
    {
      // Create storage buffer entry - actual buffer will be created/sized in updateStorageBuffers
      StorageBuffer sb;
      sb.buffer = nullptr; // Will be created in updateStorageBuffers
      sb.size = 0;
      sb.lastKnownSize = 0; // Force initial creation
      sb.name = QString::fromStdString(input.name);
      sb.buffer_usage = storage->buffer_usage;
      sb.access = QString::fromStdString(storage->access);
      sb.layout = storage->layout; // Store layout for size calculation
      sb.persistent = storage->persistent;
      m_storageBuffers.push_back(sb);

      if(sb.access.contains("write")) {
        if(outlet_index < (int)outlets.size())
          m_outStorageBuffers.push_back({outlets[outlet_index], sb_index});
        else
          qWarning() << "CSF: outlet index out of range for write storage_input"
                     << QString::fromStdString(input.name);
        outlet_index++;
      }
      // read_only storage creates an input port; a write buffer whose layout
      // ends in a flexible-array member also gets a synthesized long_input
      // sizing inlet (ISFNode.cpp:217-225 / isf_input_port_count_vis). Without
      // this increment every later input port resolves one slot too low --
      // buildComputeSrbBindings guards against the same drift.
      if(storage->access == "read_only")
        input_port_index++;
      else if(storage->access.contains("write") && !storage->layout.empty()
              && storage->layout.back().type.find("[]") != std::string::npos)
        input_port_index++;
      sb_index++;
    }
    // Handle CSF images
    else if(auto* image = ossia::get_if<isf::csf_image_input>(&input.data))
    {
      QRhiTexture::Format format = getTextureFormat(QString::fromStdString(image->format));
      StorageImage si;
      si.name = QString::fromStdString(input.name);
      si.access = QString::fromStdString(image->access);
      si.format = format;
      si.is3D = image->is3D();
      si.isCube = image->isCube();
      si.persistent = image->persistent;
      si.pending_initial_copy = image->persistent;
      // generateMips is only meaningful on plain 2D images — QRhi doesn't
      // define a mip chain for 3D, cubemaps would need per-face generation
      // that QRhi::generateMips doesn't promise across backends, and 2D
      // arrays similarly have per-layer semantics that aren't guaranteed.
      // Silently disable the flag outside of plain 2D so downstream samplers
      // don't hit a no-op they might have expected to work.
      si.generate_mips = image->generate_mips && !image->is3D()
                         && !image->isCube() && !image->is_array;
      m_storageImages.push_back(si);

      if(m_storageImages.back().access.contains("write")) {
        int img_index = (int)m_storageImages.size() - 1;
        if(outlet_index < (int)outlets.size())
          m_outStorageImages.push_back({outlets[outlet_index], img_index});
        else
          qWarning() << "CSF: outlet index out of range for write csf_image_input"
                     << QString::fromStdString(input.name);
        outlet_index++;
      }
      // read_only CSF image creates an input port
      if(image->access == "read_only")
        input_port_index++;
    }
    // Handle geometry inputs
    else if(auto* geo = ossia::get_if<isf::geometry_input>(&input.data))
    {
      // Determine if this geometry_input creates an input port
      // (mirrors ISFNode visitor logic: input port if any attribute is read_only or read_write)
      const bool needs_input = geo->passes_through() || geo->reads_upstream();

      GeometryBinding binding;
      binding.input_name = input.name;
      binding.input_port_index = needs_input ? input_port_index : -1;
      binding.has_output = geo->passes_through();
      binding.has_vertex_count_spec = !geo->vertex_count.empty();
      binding.has_instance_count_spec = !geo->instance_count.empty();
      binding.runtime = geo->runtime;

      for(const auto& attr : geo->attributes)
      {
        GeometryBinding::AttributeSSBO ssbo;
        ssbo.name = attr.name;
        ssbo.access = attr.access;
        ssbo.per_instance = (attr.rate == "instance");
        binding.attribute_ssbos.push_back(std::move(ssbo));

        if(attr.access != "read_only" && attr.access != "none")
          binding.has_output = true;
      }

      // If vertex_count is specified, resolve and pre-allocate attribute SSBOs
      if(binding.has_vertex_count_spec)
      {
        int count = resolveCountExpression(geo->vertex_count, *geo, "vertex_count");
        if(count > 0)
          binding.vertex_count = count;
      }

      // Resolve instance_count if specified
      if(binding.has_instance_count_spec)
      {
        int ic = resolveCountExpression(geo->instance_count, *geo, "instance_count");
        if(ic > 0)
          binding.instance_count = ic;
      }

      // Pre-allocate attribute SSBOs using the correct count based on rate
      {
        for(int attr_idx = 0; attr_idx < (int)geo->attributes.size(); attr_idx++)
        {
          if(attr_idx >= (int)binding.attribute_ssbos.size())
            break;
          auto& ssbo = binding.attribute_ssbos[attr_idx];
          if(ssbo.access == "none")
            continue;
          const int count = ssbo.per_instance ? binding.instance_count : binding.vertex_count;
          if(count <= 0)
            continue;
          // Switched off: updateWriteOnlyAttribute() allocates it when it is on.
          if(m_switchedOff && needs_input && ssbo.access == "write_only")
            continue;
          const int64_t elem_stride = std430ArrayStride(geo->attributes[attr_idx].type, n.m_descriptor);
          const int64_t needed = elem_stride * count;
          auto* buf = rhi.newBuffer(
              QRhiBuffer::Static,
              QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer, needed);
          buf->setName(QByteArray("CSF_GeomSpec_") + ssbo.name.c_str());
          buf->create();
          QByteArray zero(needed, 0);
          res.uploadStaticBuffer(buf, 0, needed, zero.constData());
          ssbo.buffer = buf;
          ssbo.size = needed;
          ssbo.owned = true;
        }
      }

      for(const auto& aux : geo->auxiliary)
      {
        // COPY_FROM auxiliaries are forwarded in pushOutputGeometry, no SSBO needed
        if(aux.forward)
          continue;

        GeometryBinding::AuxiliarySSBO ssbo;
        ssbo.name = aux.name;
        ssbo.access = aux.access;
        ssbo.is_uniform = aux.is_uniform;
        ssbo.layout = aux.layout;
        ssbo.size_expr = aux.size;
        ssbo.column_block = aux.column_block;

        // Create the buffer immediately so it's available for the first dispatch.
        // Usage flag matches the aux kind — UBO path uses UniformBuffer,
        // SSBO path uses StorageBuffer. Using the wrong usage flag is a
        // Vulkan validation error at bind time.
        int arrayCount = 0;
        if(!aux.size.empty())
          arrayCount = std::max(1, resolveCountExpression(aux.size, *geo, aux.name));

        // A uniform aux is declared `layout(std140) uniform`, so its block is
        // laid out by the std140 rules, not the std430 ones the SSBO path uses.
        const int64_t requiredSize = aux.is_uniform
            ? score::gfx::calculateUniformBlockSize(
                  aux.layout, arrayCount, this->n.descriptor())
            : score::gfx::calculateStorageBufferSize(
                  aux.layout, arrayCount, this->n.descriptor());
        if(requiredSize > 0)
        {
          const auto usage = aux.is_uniform ? QRhiBuffer::UniformBuffer
                                            : QRhiBuffer::StorageBuffer;
          const auto type
              = score::gfx::bufferTypeFor(usage, QRhiBuffer::Static);
          auto* buf = rhi.newBuffer(type, usage, requiredSize);
          buf->setName(QByteArray("CSF_GeoAux_") + aux.name.c_str());
          if(!buf->create())
            qWarning() << "CSF: could not create the geometry aux buffer for"
                       << aux.name.c_str();
          QByteArray zero(requiredSize, 0);
          if(type == QRhiBuffer::Dynamic)
            res.updateDynamicBuffer(
                buf, 0, (quint32)requiredSize, zero.constData());
          else
            res.uploadStaticBuffer(buf, 0, requiredSize, zero.constData());
          ssbo.buffer = buf;
          ssbo.size = requiredSize;
          ssbo.owned = true;
          // The column table starts zeroed: every column absent.
          if(aux.column_block == 2)
          {
            ssbo.column_table.assign(requiredSize / sizeof(uint32_t), 0u);
            ssbo.column_table_buffer = buf;
          }
        }

        binding.auxiliary_ssbos.push_back(std::move(ssbo));

        // UBOs are inherently read-only from GLSL, so they never flag
        // has_output. For SSBOs, any non-read_only access opts in.
        if(!aux.is_uniform && aux.access != "read_only")
          binding.has_output = true;
      }

      // Auxiliary textures: one entry per geometry_input AUXILIARY texture
      // declaration. The sampler is allocated now, or skipped for storage-image
      // entries, and a placeholder from the RenderList keeps the SRB valid before the
      // first upstream resolution; per-frame resolution happens in
      // updateGeometryBindings.
      //
      // write_only / read_write storage-image entries also allocate the texture here,
      // the analogue of the m_storageImages allocation top-level csf_image_input
      // entries get. The RGBA8 sample-only placeholder cannot serve an integer-format
      // imageStore or imageAtomicOr.
      for(const auto& atx : geo->auxiliary_textures)
      {
        RenderedCSFNode::GeometryBinding::AuxiliaryTexture at;
        at.name = atx.name;
        at.is_storage = atx.is_storage;
        at.access = atx.access;

        if(!atx.is_storage)
        {
          at.sampler = score::gfx::makeSampler(rhi, atx.sampler);
          at.sampler->setName(
              QByteArray("CSF_AuxTex_sampler::") + atx.name.c_str());
          at.mips_follow_texture = atx.sampler.mipmap_mode.empty();
        }

        if(atx.is_cubemap)
          at.placeholder = &renderer.emptyTextureCube();
        else if(atx.dimensions == 3)
          at.placeholder = &renderer.emptyTexture3D();
        else if(atx.is_array)
          at.placeholder = &renderer.emptyTextureArray();
        else
          at.placeholder = &renderer.emptyTexture();
        at.texture = at.placeholder;

        // Auto-allocate writable storage image. Resolves the size
        // expressions (WIDTH/HEIGHT/DEPTH/LAYERS) the same way
        // computeTextureSize does for top-level csf_image_input entries.
        if(atx.is_storage && atx.access != "read_only")
        {
          QRhiTexture::Format format = getTextureFormat(
              QString::fromStdString(atx.format));

          int w = !atx.width_expression.empty()
              ? std::max(1, resolveDispatchExpression(atx.width_expression))
              : renderer.state.renderSize.width();
          int h = !atx.height_expression.empty()
              ? std::max(1, resolveDispatchExpression(atx.height_expression))
              : renderer.state.renderSize.height();

          QRhiTexture* alloc = nullptr;
          if(atx.is_cubemap)
          {
            const int edge = std::max(w, h);
            alloc = rhi.newTexture(
                format, QSize(edge, edge), 1,
                QRhiTexture::CubeMap | QRhiTexture::UsedWithLoadStore);
          }
          else if(atx.dimensions == 3)
          {
            int d = !atx.depth_expression.empty()
                ? std::max(1, resolveDispatchExpression(atx.depth_expression))
                : h;  // square cube fallback
            alloc = rhi.newTexture(
                format, w, h, d, 1,
                QRhiTexture::ThreeDimensional | QRhiTexture::UsedWithLoadStore);
          }
          else if(atx.is_array)
          {
            int layers = !atx.layers_expression.empty()
                ? std::max(1, resolveDispatchExpression(atx.layers_expression))
                : 1;
            alloc = rhi.newTextureArray(
                format, layers, QSize(w, h), 1,
                QRhiTexture::UsedWithLoadStore);
          }
          else
          {
            alloc = rhi.newTexture(
                format, QSize(w, h), 1,
                QRhiTexture::UsedWithLoadStore);
          }

          if(alloc)
          {
            alloc->setName(
                ("CSF::auxStorageImage::" + atx.name).c_str());
            if(alloc->create())
            {
              // Loaded by the shader before its first store, like the
              // storage images above.
              if(atx.access != "write_only")
                score::gfx::zeroTexture(rhi, res, *alloc);
              at.texture = alloc;
              at.owned = true;
            }
            else
            {
              delete alloc;
            }
          }
        }

        binding.auxiliary_textures.push_back(std::move(at));
      }

      if(geo->indirect)
      {
        binding.uses_indirect_draw = true;
        binding.indirectCountExpr = geo->indirect->count;

        int count = resolveCountExpression(geo->indirect->count, *geo, "__indirect_count__");
        if(count <= 0) count = 1;
        binding.indirectCountResult = count;

        const int64_t indirectSize = (int64_t)count * 5 * sizeof(uint32_t);

        QRhiBuffer::UsageFlags usageFlags = QRhiBuffer::StorageBuffer;
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
        usageFlags |= QRhiBuffer::IndirectBuffer;
#endif

        auto* buf = rhi.newBuffer(QRhiBuffer::Static, usageFlags, indirectSize);
        buf->setName(QByteArray("CSF_Indirect_") + input.name.c_str());
        buf->create();

        QByteArray zero(indirectSize, 0);
        res.uploadStaticBuffer(buf, 0, indirectSize, zero.constData());

        binding.indirectBuffer = buf;
        binding.indirectBufferSize = indirectSize;

        // GPU-written draw count (INDIRECT: { DRAW_COUNT: true }). 16 bytes
        // so the allocation satisfies any backend's minimum storage-buffer
        // alignment; the shader and the draw only ever touch word 0.
        // Zero-initialized once: a shader that never writes it draws 0
        // commands, not stale garbage.
        if(geo->indirect->draw_count)
        {
          binding.uses_indirect_count = true;
          auto* cbuf = rhi.newBuffer(QRhiBuffer::Static, usageFlags, 16);
          cbuf->setName(QByteArray("CSF_IndirectCount_") + input.name.c_str());
          cbuf->create();
          QByteArray czero(16, 0);
          res.uploadStaticBuffer(cbuf, 0, 16, czero.constData());
          binding.indirectCountBuffer = cbuf;
        }
      }

      // A geometry_input creates a score Geometry OUTLET only when its attributes are
      // empty (pass-through) or at least one is writable, not when it merely has a
      // writable AUXILIARY (see isf_input_port_count_vis). binding.has_output is
      // broader -- it is also set for writable aux SSBOs, which publish no geometry
      // outlet -- so outlet_index must not advance on it.
      bool geo_creates_outlet = geo->passes_through();
      if(!geo_creates_outlet)
        for(const auto& attr : geo->attributes)
          if(attr.access == "write_only" || attr.access == "read_write")
          { geo_creates_outlet = true; break; }

      binding.outlet_index = geo_creates_outlet ? outlet_index : -1;
      m_geometryBindings.push_back(std::move(binding));

      if(needs_input)
        input_port_index++;
      if(geo_creates_outlet)
        outlet_index++;

      // $USER ports also create input ports (IntSpinBox), track them.
      // INDIRECT.COUNT is intentionally not counted here: ISFNode's visitor
      // (ISFNode.cpp:244-287) creates no port for a $USER in INDIRECT.COUNT,
      // so counting one would shift every subsequent input port by one.
      // (Mirrored in buildComputeSrbBindings.)
      if(geo->vertex_count.find("$USER") != std::string::npos)
        input_port_index++;
      if(geo->instance_count.find("$USER") != std::string::npos)
        input_port_index++;
      for(const auto& aux : geo->auxiliary)
        if(aux.size.find("$USER") != std::string::npos)
          input_port_index++;
    }
    else
    {
      // All other input types (float, long, bool, event, color, point2D, point3D,
      // image, audio, audioFFT, audioHist, cubemap, texture) create one input port each.
      input_port_index++;
    }
  }

  m_outputTexture = nullptr;

  // Create the compute passes (edge-independent: SRB, pipelines, processUBOs)
  initComputeSRBAndPasses(renderer, res);

  m_initialized = true;
}

void RenderedCSFNode::addOutputPass(
    RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res)
{
  if(!m_initialized)
    return;

  const auto& rt = renderer.renderTargetForOutput(edge);
  if(rt.renderTarget)
  {
    createGraphicsPass(rt, renderer, edge, res);
  }
}

void RenderedCSFNode::removeOutputPass(RenderList& renderer, Edge& edge)
{
  auto it = ossia::find_if(
      m_graphicsPasses, [&](const auto& p) { return p.first == &edge; });
  if(it != m_graphicsPasses.end())
  {
    it->second.pipeline.release();
    delete it->second.outputSampler;
    m_graphicsPasses.erase(it);
  }
}

bool RenderedCSFNode::hasOutputPassForEdge(Edge& edge) const
{
  return ossia::find_if(
             m_graphicsPasses, [&](const auto& p) { return p.first == &edge; })
         != m_graphicsPasses.end();
}

void RenderedCSFNode::releaseState(RenderList& r)
{
  dropSrbAdoptions(r);
  releaseRayQueries(r);

  // A re-initialisation (a full rebuild of the render list, or a resize of the
  // output re-initialising this node and its producers) can release the
  // producers too: the geometry they pushed before names buffers they have just
  // freed, and this node can dispatch before they push again (a delayed edge
  // renders it ahead of them). They publish their new buffers on every frame;
  // CPU-side geometry is kept, as its producers may only push it on a change.
  bool dropped = false;
  for(auto it = m_portGeometries.begin(); it != m_portGeometries.end();)
  {
    if(holdsGpuResources(it->second))
    {
      m_portScenes.erase(it->first);
      m_wrapCache.erase(it->first);
      it = m_portGeometries.erase(it);
      dropped = true;
    }
    else
    {
      ++it;
    }
  }
  if(holdsGpuResources(geometry))
    geometry = {};
  if(dropped)
  {
    m_mergeCacheInputs.clear();
    m_mergeCacheOutput = {};
  }

  if(!m_initialized)
    return;

  for(auto& layer : m_meshLayers)
    releaseMeshLayer(r, layer);
  m_meshLayers.clear();
  m_meshIndex = 0;

  for(auto& [edge, pass] : m_graphicsPasses)
  {
    pass.pipeline.release();
    delete pass.outputSampler;
  }
  m_graphicsPasses.clear();

  for(auto& [edge, pass] : m_computePasses)
  {
    delete pass.srb;
    if(pass.processUBO)
    {
      pass.processUBO->deleteLater();
    }
  }
  m_computePasses.clear();

  // Clean up pipelines (m_ownedPipelines has unique entries, m_perPassPipelines may have duplicates)
  for(auto* pip : m_ownedPipelines)
    delete pip;
  m_ownedPipelines.clear();
  m_perPassPipelines.clear();
  m_computePipeline = nullptr;
  m_dispatchedCountPasses.clear();
  m_dispatchedCountBinding = -1;
  if(m_dispatchedCount)
  {
    r.releaseBuffer(m_dispatchedCount);
    m_dispatchedCount = nullptr;
  }

  for(auto& storageBuffer : m_storageBuffers)
  {
    releaseSlot(r, storageBuffer);
    if(storageBuffer.prev)
      r.releaseBuffer(storageBuffer.prev);
    storageBuffer.prev = nullptr;
  }
  m_storageBuffers.clear();

  m_gpuScatter.release();
  m_gpuScatterAvailable = false;

  for(auto& binding : m_geometryBindings)
  {
    for(auto& ssbo : binding.attribute_ssbos)
    {
      if(ssbo.read_buffer)
      {
        r.releaseBuffer(ssbo.read_buffer);
        ssbo.read_buffer = nullptr;
      }
      ssbo.read_buffer_is_snapshot = false;
      releaseSlot(r, ssbo);
      dropRestoreSource(r, ssbo);
      dropScatterSource(r, ssbo);
      delete ssbo.scatterStaging;
      ssbo.scatterStaging = nullptr;
      delete ssbo.scatterOp.srb;
      ssbo.scatterOp.srb = nullptr;
      delete ssbo.scatterOp.paramsUBO;
      ssbo.scatterOp.paramsUBO = nullptr;
    }
    for(auto& aux : binding.auxiliary_ssbos)
    {
      releaseSlot(r, aux);
      dropRestoreSource(r, aux);
    }
    releaseRuntime(r, binding);
    for(auto& at : binding.auxiliary_textures)
    {
      if(at.sampler)
        at.sampler->deleteLater();
      at.sampler = nullptr;
      // For owned textures (auto-allocated writable storage images),
      // we created the QRhiTexture and must release it here. Sampled
      // entries point to either a RenderList-owned placeholder or an
      // upstream-geometry-owned handle — those we don't free.
      if(at.owned && at.texture)
        at.texture->deleteLater();
      at.texture = nullptr;
      at.owned = false;
    }
    binding.auxiliary_textures.clear();
    for(auto* buf : binding.copyFromBuffers)
      r.releaseBuffer(buf);
    binding.copyFromBuffers.clear();
    if(binding.indirectCountBuffer)
    {
      r.releaseBuffer(binding.indirectCountBuffer);
      binding.indirectCountBuffer = nullptr;
    }
    if(binding.indirectBuffer)
    {
      r.releaseBuffer(binding.indirectBuffer);
      binding.indirectBuffer = nullptr;
    }
  }
  m_geometryBindings.clear();

  // Clean up storage images (including persistent ping-pong pair)
  for(auto& storageImage : m_storageImages)
  {
    if(storageImage.texture)
      storageImage.texture->deleteLater();
    if(storageImage.read_texture)
      storageImage.read_texture->deleteLater();
  }
  m_storageImages.clear();

  m_outStorageImages.clear();
  m_outStorageBuffers.clear();
  m_outputTexture = nullptr;

  delete m_materialUBO;
  m_materialUBO = nullptr;

  for(auto& [name, buf] : m_uniformPlaceholders)
    delete buf;
  m_uniformPlaceholders.clear();
  m_portBlockExtents.clear();
  m_portBlockSources.clear();

  for(auto sampler : m_inputSamplers)
  {
    delete sampler.sampler;
    // texture is deleted elsewhere
  }
  m_inputSamplers.clear();

  for(auto& texture : n.m_audio_textures)
  {
    auto it = texture.samplers.find(&r);
    if(it != texture.samplers.end())
    {
      if(auto tex = it->second.texture)
      {
        if(tex != &r.emptyTexture())
          tex->deleteLater();
      }
      it->second.texture = nullptr;
    }
  }
  for(auto sampler : m_audioSamplers)
    delete sampler.sampler;
  m_audioSamplers.clear();

  for(auto& fb : m_selfFeedbackInputs)
    if(fb.snapshot)
      fb.snapshot->deleteLater();
  m_selfFeedbackInputs.clear();

  // Reset the once-per-frame guard so a RenderList rebuild starts a fresh cycle.
  m_lastRunFrame = -1;
  m_switchedOff = false;
  m_framesOff = kReleaseOutputsAfter;
  m_runOnceFrames = 0;
  m_runOnceInputs.clear();
  m_runOnceMaterialIndex = -1;
  m_runOnceSeen = 0;
  m_runOnceGeometry = 0;

  m_initialized = false;
}

void RenderedCSFNode::addInputEdge(
    RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res)
{
  if(edge.sink->type == Types::Image)
  {
    if(auto it = edge.source->node->renderedNodes.find(&renderer);
       it != edge.source->node->renderedNodes.end())
    {
      if(auto* tex = it->second->textureForOutput(*edge.source))
      {
        auto rt = renderer.renderTargetForInputPort(*edge.sink);
        updateInputTexture(*edge.sink, tex, rt.depthTexture);
      }
    }
  }
  // Geometry input edges will be picked up by updateGeometryBindings in update()
}

void RenderedCSFNode::removeInputEdge(RenderList& renderer, Edge& edge)
{
  // Evict the cached per-(port, source) geometry/scene first: without this,
  // findGeometryByPort keeps returning the departed producer's spec and
  // updateGeometryBindings re-adopts its FREED gpu buffers into the compute
  // SRB -> SIGSEGV in setShaderResources
  // (tests/gfx/GfxGeometryProducerRemoval.cpp). The base class does exactly
  // this eviction, so this override must chain to it.
  NodeRenderer::removeInputEdge(renderer, edge);
  if(edge.sink->type == Types::Image)
  {
    // See SimpleRenderedISFNode::removeInputEdge — same dangling-depth-
    // sampler issue applies here when DEPTH: true inputs get disconnected.
    const bool hasDepthCompanion
        = (edge.sink->flags & Flag::SamplableDepth) == Flag::SamplableDepth;
    QRhiTexture* depthFallback
        = hasDepthCompanion ? &renderer.emptyTexture() : nullptr;
    updateInputTexture(*edge.sink, &renderer.emptyTextureFor(*edge.sink), depthFallback);
  }
  // Geometry input edges will be picked up by updateGeometryBindings in update()
}

void RenderedCSFNode::init(RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  initState(renderer, res);

  for(auto* output_port : n.output)
  {
    for(Edge* edge : output_port->edges)
    {
      addOutputPass(renderer, *edge, res);
    }
  }
}

void RenderedCSFNode::update(
    RenderList& renderer, QRhiResourceUpdateBatch& res, Edge* edge)
{
  // Update standard ProcessUBO (time, renderSize, etc.)
  // passIndex will be set per-pass in runInitialPasses
  const bool firstUpdateOfFrame
      = advanceFrameIndex(n.standardUBO.frameIndex, m_frameIndexFrame, renderer.frame);
  std::copy_n(renderer.currentDate, 4, n.standardUBO.date);

  if(firstUpdateOfFrame)
  {
    followEnabledBy();
    std::size_t audio_idx = 0;
    for(auto& audio : n.m_audio_textures)
    {
      if(std::optional<Sampler> sampl
         = m_audioTex.updateAudioTexture(audio, renderer, n.m_material_data.get(), res))
      {
        auto& rhiSampler = (*sampl).sampler;
        auto& tex = (*sampl).texture;
        if(audio_idx < m_audioSamplers.size())
          m_audioSamplers[audio_idx].texture = tex;
        for(auto& [e, cp] : m_computePasses)
          if(cp.srb)
            score::gfx::replaceTexture(
                *cp.srb, rhiSampler, tex ? tex : &renderer.emptyTexture());
      }
      ++audio_idx;
    }
  }

  if(edge)
  {
    auto sz = renderer.renderSize(edge);
    n.standardUBO.renderSize[0] = sz.width();
    n.standardUBO.renderSize[1] = sz.height();
  }


  // Update ProcessUBO for each compute pass with the correct passIndex
  std::size_t passIdx = 0;
  for(auto& [edge, pass] : m_computePasses)
  {
    if(pass.processUBO)
    {
      n.standardUBO.passIndex = static_cast<int32_t>(passIdx);
      res.updateDynamicBuffer(pass.processUBO, 0, sizeof(ProcessUBO), &n.standardUBO);
      passIdx++;
    }
  }
  
  // $BYTESIZE_ / $COUNT_ of a port-fed block read this frame's extent.
  refreshPortBlockExtents(renderer);
  updateStorageBuffers(renderer, res);

  // Unowned buffer pointers reference external GPU buffers whose lifetime
  // we don't control — the upstream node may have freed them since last frame.
  // We must refresh them every frame before recreating SRBs.
  if(!m_geometryBindings.empty())
  {
    // A "RUN_ONCE" shader reads this geometry: its passes run again, and what
    // they write is reported again to who reads it.
    if(this->geometryChanged && n.descriptor().run_once)
      followRunOnceGeometry();
    updateGeometryBindings(renderer, res);
    this->geometryChanged = false;
  }

  // REPEAT counts read the geometry counts just updated.
  if(hasRepeats())
  {
    if(firstUpdateOfFrame || m_passDispatches.size() != n.m_descriptor.csf_passes.size())
      buildSchedule();
    ensureProcessUBOSlices(renderer);
  }

  // Recreate SRBs once after all buffer mutations are finalized.
  // This prevents building intermediate SRBs with stale/dangling pointers.
  recreateShaderResourceBindings(renderer, res);
  if(!m_geometryBindings.empty())
    updateMeshLayers(renderer, res);

  // A new upstream column layout: the shader is specialized to it again.
  if(m_hasColumns && m_computePipeline && m_columnSpecGeneration != m_columnTablesGeneration)
  {
    m_columnSpecGeneration = m_columnTablesGeneration;
    if(columnSpecialization() != m_columnSpec)
      rebuildComputePipelines(renderer);
  }

  // Update uniform buffer with current input values
  if(m_materialUBO && n.m_material_data)
  {
    res.updateDynamicBuffer(m_materialUBO, 0, m_materialSize, n.m_material_data.get());
    // CSF uploads the material UBO every frame (no materialChanged gate),
    // so resetting event ports here is enough — the zero value will
    // propagate to the GPU on the next frame's update().
    (void)n.resetEventPortsAfterFrame();
  }

  for(auto& input_sampler : this->m_inputSamplers)
  {
    auto* texture = input_sampler.texture;
    // Skip generateMips on textures that have not yet been written to.
    // Their Vulkan layout is still VK_IMAGE_LAYOUT_PREINITIALIZED, and Qt RHI's
    // GenMips path (qrhivulkan.cpp ~4685) transitions FROM TRANSFER_*_OPTIMAL
    // back to the texture's stored layout — which would be PREINITIALIZED here,
    // an invalid newLayout per VUID-VkImageMemoryBarrier-newLayout-01198.
    // Also skip non-mipmapped textures: nothing to generate.
    if(!texture)
      continue;
    if(!(texture->flags() & QRhiTexture::MipMapped))
      continue;
    if(!m_inputsHaveBeenWritten)
      continue;
    generateMipsIfAny(res, texture);
  }
  // After this update completes, the upstream nodes will run their render
  // passes for the current frame and the input textures will be transitioned
  // out of PREINITIALIZED — so the *next* update() can safely generate mips.
  m_inputsHaveBeenWritten = true;
  
  // Update output texture size if it has changed
  // TODO: Check if texture size inputs have changed and recreate texture if needed
}

// Hash the bindings list to detect frame-to-frame drift: two lists hash equal
// iff every entry's descriptor identity matches, which lets
// recreateShaderResourceBindings skip the destroy+setBindings+create cycle in
// the steady state. Uses Qt's own qHash(QRhiShaderResourceBinding) so the
// equivalence matches QRhi's canonical representation rather than a hand-packed
// copy of its private union. Per-binding hashes are seeded by the binding index
// so equal bindings at different slots differ, then combined with
// ossia::hash_bytes.
namespace
{
uint64_t hashBindings(const QList<QRhiShaderResourceBinding>& bindings) noexcept
{
  std::vector<size_t> per;
  per.reserve(bindings.size());
  size_t i = 0;
  for(const auto& b : bindings)
    per.push_back(qHash(b, /*seed=*/i++));
  return ossia::hash_bytes(per.data(), per.size() * sizeof(size_t));
}
} // namespace

void RenderedCSFNode::recreateShaderResourceBindings(RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  QRhi& rhi = *renderer.state.rhi;

  // Single source of truth for the bindings list (also used by
  // initComputeSRBAndPasses — see buildComputeSrbBindings). Geometry bindings
  // are assumed up-to-date here: the caller (update()) runs
  // updateGeometryBindings before calling this function.
  QList<QRhiShaderResourceBinding> bindings;
  buildComputeSrbBindings(renderer, res, bindings);

  // Everything bound here that this node did not borrow is alive by
  // construction: created here, not yet released. A retirement recorded at
  // one of those addresses is an earlier object the allocator recycled, and
  // left in place it makes the liveness check report the recycled address as
  // a use-after-free. Only the borrowed slots can name a retired object, and
  // those hold a reference that keeps theirs alive.
  if(RenderList::retiredBufferCount() > 0)
  {
    for(auto& gb : m_geometryBindings)
    {
      for(auto& ssbo : gb.attribute_ssbos)
      {
        if(ssbo.owned)
          RenderList::noteBufferLive(ssbo.buffer);
        RenderList::noteBufferLive(ssbo.read_buffer);
      }
      for(auto& aux : gb.auxiliary_ssbos)
      {
        if(aux.owned)
          RenderList::noteBufferLive(aux.buffer);
      }
      RenderList::noteBufferLive(gb.indirectBuffer);
      RenderList::noteBufferLive(gb.indirectCountBuffer);
    }
    for(auto& sb : m_storageBuffers)
    {
      if(sb.owned)
        RenderList::noteBufferLive(sb.buffer);
      RenderList::noteBufferLive(sb.prev);
    }
    RenderList::noteBufferLive(m_materialUBO);
    for(auto& [edge, pass] : m_computePasses)
      RenderList::noteBufferLive(pass.processUBO);
  }

  // Recreate SRBs for each compute pass — but only when the per-pass
  // binding list actually changed. Hash the bindings (post per-pass
  // ProcessUBO patch) and compare to the cached hash from the previous
  // frame: identical → skip the destroy+setBindings+create cycle.
  for(auto& [edge, pass] : m_computePasses)
  {
    // Set the ProcessUBO binding for this pass — must happen BEFORE
    // hashing so a change in pass.processUBO triggers a rebuild.
    if(pass.processUBO)
      bindings[1] = processUBOBinding(pass.processUBO);

    std::size_t newHash = hashBindings(bindings);
    ossia::hash_combine(newHash, m_srbRangeHash);
    if(pass.srb && pass.srbBindingsHash == newHash && newHash != 0)
      continue; // bindings unchanged from last frame

    if(pass.srb)
    {
      // Delete old SRB
      pass.srb->destroy();
    }
    else
    {
      // Create new SRB
      pass.srb = rhi.newShaderResourceBindings();
    }

    pass.srb->setBindings(bindings.cbegin(), bindings.cend());
    if(!pass.srb->create())
    {
      qWarning() << "Failed to recreate SRB for compute pass";
      delete pass.srb;
      pass.srb = nullptr;
      pass.srbBindingsHash = 0;
      continue;
    }
    pass.srbBindingsHash = newHash;
  }

  // Update the pipeline with one of the SRBs (they're all compatible)
  if(!m_computePasses.empty() && m_computePasses[0].second.srb)
  {
    m_computePipeline->setShaderResourceBindings(m_computePasses[0].second.srb);
  }
}

void RenderedCSFNode::release(RenderList& r)
{
  releaseState(r);
}

bool RenderedCSFNode::readsAccelerationStructures() const noexcept
{
  return !n.descriptor().raytrace.acceleration_structures.empty();
}

#if defined(SCORE_CSF_RAY_QUERIES)
struct RenderedCSFNode::RayQueryState
{
  // The native side of one set of bindings: one pipeline may serve several
  // passes and mesh layers, each with its own resources, and a set cannot be
  // written twice in a frame.
  struct Pass
  {
    // The QRhi bindings this is for, and which object they are: another one
    // may be created at the address of one that was destroyed.
    QRhiShaderResourceBindings* srb{};
    quint64 srbId{};
    // The QRhi pipeline whose SPIR-V the native one was made from: a pass
    // whose shader is compiled again gets another.
    QRhiComputePipeline* source{};
    quint64 sourceId{};
    RtComputePipeline pipeline;
    RtDescriptorSets sets;
    // What the bindings bind, described again when the pass says they
    // changed (ComputePass::srbBindingsHash), and the storage of what is
    // written to the set each frame.
    std::size_t describedHash{};
    bool describedKnown{false};
    std::vector<RtQRhiBinding> described;
    std::vector<RtBinding> bound;
    // RenderList::frame of the last dispatch.
    int64_t usedFrame{-1};
  };
  // A handful: a linear search is the fastest map. Each entry stays where it
  // is.
  std::vector<std::unique_ptr<Pass>> passes;
  bool warned{false};

  // An entry not dispatched for this many frames is for bindings that are
  // gone: its objects are given up.
  static constexpr int64_t unusedFrames = 120;

  static void retire(RenderListRayTracing& shared, Pass& p)
  {
    shared.retire.retire(p.pipeline, p.pipeline.lastUsedSlot);
    shared.retire.retire(p.sets, p.sets.lastUsedSlot);
    p.source = nullptr;
    p.describedKnown = false;
  }
};

void RenderedCSFNode::RayQueryStateDeleter::operator()(RayQueryState* state) const noexcept
{
  delete state;
}

bool RenderedCSFNode::dispatchRayQueryPass(
    RenderList& renderer, QRhiCommandBuffer& commands, QRhiResourceUpdateBatch*& res,
    const ComputePass& pass, int x, int y, int z)
{
  if(!m_rayQuery)
    m_rayQuery.reset(new RayQueryState);
  auto& state = *m_rayQuery;
  const auto refuse = [&](const std::string& why) {
    if(!state.warned)
      qWarning().noquote() << "CSF: a pass with ray queries does not run:" << why.c_str();
    state.warned = true;
    return false;
  };

  QRhi& rhi = *renderer.state.rhi;
  auto* shared = renderer.rayTracing();
  if(!shared || !shared->dev)
    return refuse("ray queries need Vulkan with the ray tracing extensions");
  RtDevice& dev = shared->dev;
  if(!pass.srb || !pass.pipeline)
    return refuse("the pass has no bindings");
  // A repeated pass reads its process block through a dynamic offset, one
  // slice per dispatch, and would need one descriptor set per dispatch too:
  // a set cannot be written twice in a frame.
  if(hasRepeats())
    return refuse(
        "REPEAT groups are not available to a shader that declares "
        "ACCELERATION_STRUCTURES");

  // The structures, by the name the shader gives them, among what the
  // geometry inputs carry (the Scene Preprocessor's `scene_tlas`).
  const auto& structures = n.descriptor().raytrace.acceleration_structures;
  ossia::small_vector<const RtPublishedTlas*, 2> published;
  for(const auto& as : structures)
  {
    const RtPublishedTlas* pub = nullptr;
    for(const auto& [key, spec] : m_portGeometries)
    {
      if(!spec.meshes || spec.meshes->meshes.empty())
        continue;
      const auto* found
          = spec.meshes->meshes[0].find_auxiliary_acceleration_structure(as.name, 0);
      if(!found || !found->handle)
        continue;
      pub = static_cast<const RtPublishedTlas*>(found->handle.get());
      // Its producer makes it usable frame by frame, earlier in this frame's
      // commands; when it has not, the pass is skipped for this frame.
      if(pub->handle == VK_NULL_HANDLE || pub->usableFrame != renderer.frame)
        return false;
      break;
    }
    if(!pub)
      return refuse(
          "no geometry input carries the acceleration structure \"" + as.name + "\"");
    published.push_back(pub);
  }

  // The native side of these bindings. The address of bindings that were
  // destroyed may be that of others by now.
  RayQueryState::Pass* found = nullptr;
  for(auto it = state.passes.begin(); it != state.passes.end();)
  {
    RayQueryState::Pass& p = **it;
    if(p.srb == pass.srb)
    {
      found = &p;
      ++it;
    }
    else if(renderer.frame - p.usedFrame > RayQueryState::unusedFrames)
    {
      RayQueryState::retire(*shared, p);
      it = state.passes.erase(it);
    }
    else
      ++it;
  }
  if(!found)
  {
    state.passes.push_back(std::make_unique<RayQueryState::Pass>());
    found = state.passes.back().get();
    found->srb = pass.srb;
    found->srbId = pass.srb->globalResourceId();
  }
  RayQueryState::Pass& native = *found;
  if(native.srbId != pass.srb->globalResourceId())
  {
    RayQueryState::retire(*shared, native);
    native.srbId = pass.srb->globalResourceId();
  }
  native.usedFrame = renderer.frame;

  std::string error;
  // What the bindings bind: described when they were last set to something
  // else, not in every frame.
  if(!native.describedKnown || pass.srbBindingsHash == 0
     || native.describedHash != pass.srbBindingsHash)
  {
    native.describedKnown = false;
    if(!rtDescribeBindings(
           std::span<const QRhiShaderResourceBinding>(
               pass.srb->cbeginBindings(), pass.srb->cendBindings()),
           native.described, &error))
      return refuse(error);

    // What the layout is: the QRhi resources and the structures.
    auto& shape = native.bound;
    shape.clear();
    shape.reserve(native.described.size() + structures.size());
    for(const auto& b : native.described)
    {
      RtBinding s;
      s.binding = b.binding;
      s.kind = b.kind;
      s.arrayElement = b.arrayElement;
      shape.push_back(s);
    }
    for(const auto& as : structures)
      shape.push_back(RtBinding::tlas(uint32_t(as.binding), VK_NULL_HANDLE));

    if(native.sets && !native.sets.compatible(shape))
      RayQueryState::retire(*shared, native);
    if(!native.sets)
    {
      native.sets = RtDescriptorSets::create(
          dev, shape, rhi.resourceLimit(QRhi::FramesInFlight), &error);
      if(!native.sets)
        return refuse(error);
    }
    native.describedHash = pass.srbBindingsHash;
    native.describedKnown = true;
  }

  // The pipeline of the SPIR-V this pass runs now: the shader of a pass is
  // compiled again when the columns of its geometry change.
  if(native.pipeline
     && (native.source != pass.pipeline
         || native.sourceId != pass.pipeline->globalResourceId()))
    shared->retire.retire(native.pipeline, native.pipeline.lastUsedSlot);
  if(!native.pipeline)
  {
    const QByteArray spirv
        = pass.pipeline->shaderStage()
              .shader()
              .shader(QShaderKey(QShader::SpirvShader, QShaderVersion(100)))
              .shader();
    if(spirv.isEmpty() || spirv.size() % 4 != 0)
      return refuse("the shader has no SPIR-V");
    std::vector<uint32_t> words(spirv.size() / 4);
    std::memcpy(words.data(), spirv.constData(), spirv.size());
    native.pipeline = RtComputePipeline::create(
        dev, words, native.sets.layout, &error, shared->pipelineCache.cache);
    if(!native.pipeline)
      return refuse(error);
    native.source = pass.pipeline;
    native.sourceId = pass.pipeline->globalResourceId();
  }

  if(res)
  {
    commands.resourceUpdate(res);
    res = nullptr;
  }
  const RtFrameCommands cmd = rtBeginNative(rhi, commands);
  if(!cmd)
    return refuse("the frame has no native command buffer");
  auto& bound = native.bound;
  bound.clear();
  bool ok = rtUseBindings(
      dev, cmd, native.described, bound, &error, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
  if(ok)
  {
    for(std::size_t i = 0; i < structures.size(); i++)
      bound.push_back(RtBinding::tlas(
          uint32_t(structures[i].binding), published[i]->handle,
          published[i]->identity));
    ok = native.sets.write(dev, cmd.slot, bound, &error);
  }
  if(ok)
    native.pipeline.dispatch(
        dev, cmd, native.sets.set(cmd.slot), uint32_t(x), uint32_t(y), uint32_t(z));
  rtEndNative(commands);
  return ok ? true : refuse(error);
}

void RenderedCSFNode::releaseRayQueries(RenderList& renderer)
{
  if(!m_rayQuery)
    return;
  if(auto* shared = renderer.rayTracingIfCreated())
    for(auto& native : m_rayQuery->passes)
      RayQueryState::retire(*shared, *native);
  m_rayQuery.reset();
}
#else
struct RenderedCSFNode::RayQueryState
{
};
void RenderedCSFNode::RayQueryStateDeleter::operator()(RayQueryState* state) const noexcept
{
  delete state;
}
bool RenderedCSFNode::dispatchRayQueryPass(
    RenderList&, QRhiCommandBuffer&, QRhiResourceUpdateBatch*&, const ComputePass&, int,
    int, int)
{
  return false;
}
void RenderedCSFNode::releaseRayQueries(RenderList&) { }
#endif

bool RenderedCSFNode::followsRenderSize() const noexcept
{
  // A writable storage image on a geometry input without a WIDTH or HEIGHT is
  // allocated at the render size, once, by initState. Top-level storage images
  // are checked against the render size on every frame by
  // buildComputeSrbBindings.
  for(const auto& input : n.descriptor().inputs)
    if(auto* geo = ossia::get_if<isf::geometry_input>(&input.data))
      for(const auto& atx : geo->auxiliary_textures)
        if(atx.is_storage && atx.access != "read_only"
           && (atx.width_expression.empty() || atx.height_expression.empty()))
          return true;
  return false;
}

void RenderedCSFNode::runRenderPass(
    RenderList& renderer, QRhiCommandBuffer& commands, Edge& edge)
{
  // Find the graphics pass for this edge
  auto pass_it = ossia::find_if(
      m_graphicsPasses, [&](const auto& p) { return p.first == &edge; });
  
  if(pass_it == m_graphicsPasses.end())
    return;
    
  const auto& graphicsPass = pass_it->second;
  
  // Get the render target for this edge
  auto rt = renderer.renderTargetForOutput(edge);
  if(!rt.renderTarget)
    return;
    
  // Render the fullscreen quad with our compute result
  commands.setGraphicsPipeline(graphicsPass.pipeline.pipeline);
  commands.setShaderResources(graphicsPass.pipeline.srb);
  commands.setViewport(QRhiViewport(0, 0, rt.texture->pixelSize().width(), rt.texture->pixelSize().height()));
  
  const auto& mesh = renderer.defaultTriangle();
  mesh.draw(graphicsPass.meshBuffers, commands);
}


const ossia::geometry* RenderedCSFNode::upstreamMesh(int port) const noexcept
{
  if(port < 0)
    return nullptr;
  auto* geo = findGeometryByPort(port);
  if(!geo || !geo->meshes || geo->meshes->meshes.empty())
    return nullptr;
  const auto& meshes = geo->meshes->meshes;
  return &meshes[std::min<std::size_t>(m_meshIndex, meshes.size() - 1)];
}

RenderedCSFNode::MeshLayerScope::MeshLayerScope(RenderedCSFNode& s, MeshLayer& l) noexcept
    : self{s}
    , layer{l}
{
  self.swapMeshLayer(layer);
}

RenderedCSFNode::MeshLayerScope::~MeshLayerScope()
{
  self.swapMeshLayer(layer);
}

void RenderedCSFNode::swapMeshLayer(MeshLayer& layer) noexcept
{
  std::swap(m_geometryBindings, layer.bindings);
  for(std::size_t i = 0; i < layer.passes.size() && i < m_computePasses.size(); i++)
  {
    auto& mine = m_computePasses[i].second;
    auto& theirs = layer.passes[i];
    std::swap(mine.srb, theirs.srb);
    std::swap(mine.processUBO, theirs.processUBO);
    std::swap(mine.srbBindingsHash, theirs.srbBindingsHash);
    std::swap(mine.uboSlices, theirs.uboSlices);
  }
  std::swap(m_auxSizeUnresolved, layer.auxSizeUnresolved);
  std::swap(m_meshIndex, layer.meshIndex);
}

// Every mesh of the input geometry runs the passes, one dispatch per mesh over
// its own buffers, so length() and $VERTEX_COUNT are the mesh's own and its
// index, auxiliaries and textures stay with it. State shared between the
// meshes would be overwritten by each of them in turn: generators, feedback
// loops, indirect commands and writable storage keep reading the first mesh.
int RenderedCSFNode::processedMeshCount() const
{
  for(const auto& sb : m_storageBuffers)
    if(sb.access != "read_only")
      return 1;
  for(const auto& si : m_storageImages)
    if(si.access != "read_only")
      return 1;

  const GeometryBinding* primary = nullptr;
  for(const auto& b : m_geometryBindings)
  {
    if(b.has_vertex_count_spec || b.uses_indirect_draw || b.is_feedback_receiver)
      return 1;
    for(const auto& at : b.auxiliary_textures)
      if(at.owned)
        return 1;
    if(!primary && b.input_port_index >= 0 && b.outlet_index >= 0)
      primary = &b;
  }
  if(!primary)
    return 1;
  auto* geo = findGeometryByPort(primary->input_port_index);
  if(!geo || !geo->meshes)
    return 1;
  return std::max<int>(1, (int)geo->meshes->meshes.size());
}

void RenderedCSFNode::updateMeshLayers(RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  const int count = processedMeshCount();
  while((int)m_meshLayers.size() > count - 1)
  {
    releaseMeshLayer(renderer, m_meshLayers.back());
    m_meshLayers.pop_back();
  }
  while((int)m_meshLayers.size() < count - 1)
  {
    MeshLayer layer;
    layer.meshIndex = (int)m_meshLayers.size() + 1;
    for(const auto& b : m_geometryBindings)
    {
      auto& c = layer.bindings.emplace_back();
      for(const auto& a : b.attribute_ssbos)
      {
        auto& x = c.attribute_ssbos.emplace_back();
        x.name = a.name;
        x.access = a.access;
        x.per_instance = a.per_instance;
      }
      for(const auto& a : b.auxiliary_ssbos)
      {
        auto& x = c.auxiliary_ssbos.emplace_back();
        x.name = a.name;
        x.access = a.access;
        x.is_uniform = a.is_uniform;
        x.layout = a.layout;
        x.size_expr = a.size_expr;
        x.column_block = a.column_block;
      }
      // Sampled or read-only: the samplers stay the first mesh's.
      c.auxiliary_textures = b.auxiliary_textures;
      c.input_name = b.input_name;
      c.input_port_index = b.input_port_index;
      c.outlet_index = b.outlet_index;
      c.has_output = b.has_output;
      c.runtime = b.runtime;
    }
    for(auto& [e, pass] : m_computePasses)
    {
      ComputePass p{.pipeline = pass.pipeline};
      p.processUBO = renderer.state.rhi->newBuffer(
          QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(ProcessUBO));
      p.processUBO->setName("RenderedCSFNode::mesh::processUBO");
      if(!p.processUBO->create())
      {
        delete p.processUBO;
        p.processUBO = nullptr;
      }
      layer.passes.push_back(p);
    }
    m_meshLayers.push_back(std::move(layer));
  }
  if(m_meshLayers.empty())
    return;

  // An INSTANCE_COUNT is the one of the first mesh.
  const bool firstOnly = ossia::any_of(
      m_geometryBindings, [](const auto& b) { return b.has_instance_count_spec; });

  for(auto& layer : m_meshLayers)
  {
    MeshLayerScope scope{*this, layer};
    layer.passthrough = firstOnly || missesAuxiliary();
    int idx = 0;
    for(const auto& input : n.m_descriptor.inputs)
    {
      auto* geo_input = ossia::get_if<isf::geometry_input>(&input.data);
      if(!geo_input || idx >= (int)m_geometryBindings.size())
        continue;
      if(auto* mesh = upstreamMesh(m_geometryBindings[idx++].input_port_index))
        for(const auto& req : geo_input->attributes)
          if(req.required && (req.access == "read_only" || req.access == "read_write")
             && !score::gfx::findGeometryAttribute(*mesh, req.name, req.semantic))
            layer.passthrough = true;
    }
    if(layer.passthrough)
      continue;
    updateGeometryBindings(renderer, res);
    ensureProcessUBOSlices(renderer);
    recreateShaderResourceBindings(renderer, res);
  }
  if(!m_computePasses.empty() && m_computePasses[0].second.srb)
    m_computePipeline->setShaderResourceBindings(m_computePasses[0].second.srb);
}

void RenderedCSFNode::releaseMeshLayer(RenderList& r, MeshLayer& layer)
{
  for(auto& binding : layer.bindings)
  {
    for(auto& ssbo : binding.attribute_ssbos)
    {
      if(ssbo.read_buffer)
        r.releaseBuffer(ssbo.read_buffer);
      ssbo.read_buffer = nullptr;
      releaseSlot(r, ssbo);
      dropRestoreSource(r, ssbo);
      dropScatterSource(r, ssbo);
      delete ssbo.scatterStaging;
      ssbo.scatterStaging = nullptr;
      delete ssbo.scatterOp.srb;
      ssbo.scatterOp.srb = nullptr;
      delete ssbo.scatterOp.paramsUBO;
      ssbo.scatterOp.paramsUBO = nullptr;
    }
    for(auto& aux : binding.auxiliary_ssbos)
    {
      releaseSlot(r, aux);
      dropRestoreSource(r, aux);
    }
    releaseRuntime(r, binding);
    for(auto* buf : binding.copyFromBuffers)
      r.releaseBuffer(buf);
    binding.copyFromBuffers.clear();
  }
  layer.bindings.clear();
  for(auto& pass : layer.passes)
  {
    delete pass.srb;
    if(pass.processUBO)
      pass.processUBO->deleteLater();
  }
  layer.passes.clear();
}

void RenderedCSFNode::runGeometryPasses(
    RenderList& renderer, QRhiCommandBuffer& commands, QRhiResourceUpdateBatch*& res,
    Edge& edge, bool firstMesh)
{
  // Dispatch pending GPU scatter operations (format conversion) before user passes.
  // These convert raw CPU data (e.g. float3) uploaded to staging SSBOs into the
  // format expected by the CSF shader (e.g. vec4), entirely on the GPU.
  {
    // Step 1: update all scatter params UBOs and SRBs (needs live res batch)
    bool anyScatter = false;
    for(auto& binding : m_geometryBindings)
      for(auto& ssbo : binding.attribute_ssbos)
        if(ssbo.scatterPending)
        {
          anyScatter = true;
          // The previous mesh's passes consumed the batch.
          if(!res)
            res = renderer.state.rhi->nextResourceUpdateBatch();
          if(res)
            m_gpuScatter.updateParams(*res, ssbo.scatterOp, ssbo.scatterParams);
        }

    // Step 2: dispatch all scatters inside a single compute pass
    if(anyScatter)
    {
      commands.beginComputePass(res, QRhiCommandBuffer::BeginPassFlag::ExternalContent);
      res = nullptr;

      for(auto& binding : m_geometryBindings)
      {
        for(auto& ssbo : binding.attribute_ssbos)
        {
          if(ssbo.scatterPending)
          {
            m_gpuScatter.dispatch(commands, ssbo.scatterOp, ssbo.scatterParams);

            // Barrier so writes are visible to subsequent dispatches
            commands.beginExternal();
            insertComputeBarrier(*renderer.state.rhi, commands);
            commands.endExternal();

            ssbo.scatterPending = false;
          }
        }
      }

      commands.endComputePass();
      res = renderer.state.rhi->nextResourceUpdateBatch();
    }
  }

  {
    bool anyRestore = false;
    for(auto& binding : m_geometryBindings)
    {
      for(auto& ssbo : binding.attribute_ssbos)
        if(ssbo.restore_source && ssbo.owned && ssbo.buffer && ssbo.restore_size > 0)
          anyRestore = true;
      for(auto& aux : binding.auxiliary_ssbos)
        if(aux.restore_source && aux.owned && aux.buffer && aux.restore_size > 0)
          anyRestore = true;
      if(binding.runtime && binding.runtime_info.buffer
         && (binding.runtime_draw_source || binding.runtime_count_source
             || binding.runtime_index.restore_source))
        anyRestore = true;
    }

    if(anyRestore)
    {
      if(res)
      {
        commands.resourceUpdate(res);
        res = renderer.state.rhi->nextResourceUpdateBatch();
      }
      commands.beginExternal();
      beginBufferCopyBarrier(*renderer.state.rhi, commands);
      auto restore = [&](auto& slot) {
        if(!slot.restore_source || !slot.owned || !slot.buffer)
          return;
        const int64_t sz = std::min<int64_t>(slot.restore_size, slot.buffer->size());
        if(sz > 0)
          copyBuffer(
              *renderer.state.rhi, commands, slot.restore_source, slot.buffer, (int)sz,
              (int)slot.restore_offset, 0, BufferCopyBarrier::None);
      };
      for(auto& binding : m_geometryBindings)
      {
        for(auto& ssbo : binding.attribute_ssbos)
          restore(ssbo);
        for(auto& aux : binding.auxiliary_ssbos)
          restore(aux);
        if(!binding.runtime)
          continue;
        restore(binding.runtime_index);
        // What the upstream's GPU wrote this frame: its draw records and its
        // live draw count, into the RUNTIME words.
        auto* info = binding.runtime_info.buffer;
        if(!info)
          continue;
        const int64_t capacity = binding.runtime_info.size - binding.runtime_draw_offset;
        const int64_t records = std::min(binding.runtime_draw_bytes, capacity);
        if(binding.runtime_draw_source && records > 0)
          copyBuffer(
              *renderer.state.rhi, commands, binding.runtime_draw_source, info,
              (int)records, 0, (int)binding.runtime_draw_offset, BufferCopyBarrier::None);
        if(binding.runtime_count_source)
          copyBuffer(
              *renderer.state.rhi, commands, binding.runtime_count_source, info, 4,
              (int)binding.runtime_count_offset, 20, BufferCopyBarrier::None);
      }
      endBufferCopyBarrier(*renderer.state.rhi, commands);
      commands.endExternal();
    }
  }

  // D3D11 never binds one resource as both halves of a read_write attribute
  // or of a persistent image's first frame (see the SRB code). These are the
  // pairs every other backend binds in place; refreshing the read half from
  // the write half before a pass reproduces what in place reads.
  const bool d3d11 = renderer.state.rhi->backend() == QRhi::D3D11;
  auto d3d11InPlaceBuffers = [&] {
    std::vector<std::pair<QRhiBuffer*, QRhiBuffer*>> pairs;
    int gb_idx = 0;
    for(const auto& input : n.m_descriptor.inputs)
    {
      auto* geo_input = ossia::get_if<isf::geometry_input>(&input.data);
      if(!geo_input)
        continue;
      if(gb_idx >= (int)m_geometryBindings.size())
        break;
      const auto& gb = m_geometryBindings[gb_idx++];
      if(gb.is_feedback_receiver && !gb.pending_initial_copy)
        continue;
      for(int ai = 0; ai < (int)geo_input->attributes.size()
                      && ai < (int)gb.attribute_ssbos.size();
          ai++)
      {
        const auto& req = geo_input->attributes[ai];
        const auto& ssbo = gb.attribute_ssbos[ai];
        if(req.access == "read_write" && (!req.gathers || gb.is_feedback_receiver)
           && ssbo.read_buffer && ssbo.buffer && ssbo.read_buffer != ssbo.buffer)
          pairs.push_back({ssbo.buffer, ssbo.read_buffer});
      }
    }
    return pairs;
  };
  auto copyBuffers = [&](const std::vector<std::pair<QRhiBuffer*, QRhiBuffer*>>& pairs) {
    if(pairs.empty())
      return;
    if(res)
    {
      commands.resourceUpdate(res);
      res = renderer.state.rhi->nextResourceUpdateBatch();
    }
    commands.beginExternal();
    beginBufferCopyBarrier(*renderer.state.rhi, commands);
    for(auto& [src, dst] : pairs)
    {
      const int sz = (int)std::min(src->size(), dst->size());
      if(sz > 0)
        copyBuffer(
            *renderer.state.rhi, commands, src, dst, sz, 0, 0,
            BufferCopyBarrier::None);
    }
    endBufferCopyBarrier(*renderer.state.rhi, commands);
    commands.endExternal();
  };

  {
    std::vector<std::pair<QRhiBuffer*, QRhiBuffer*>> snaps;
    for(auto& binding : m_geometryBindings)
    {
      // A receiver's read half is last frame's output, except on its first
      // frame, which D3D11 seeds from the buffer instead of aliasing it.
      if(binding.is_feedback_receiver && !(d3d11 && binding.pending_initial_copy))
        continue;
      for(auto& ssbo : binding.attribute_ssbos)
        if(ssbo.read_buffer && ssbo.buffer && ssbo.read_buffer != ssbo.buffer)
          snaps.push_back({ssbo.buffer, ssbo.read_buffer});
    }

    if(!snaps.empty())
    {
      commands.beginExternal();
      beginBufferCopyBarrier(*renderer.state.rhi, commands);
      for(auto& [src, dst] : snaps)
      {
        const int sz = (int)std::min(src->size(), dst->size());
        if(sz > 0)
          copyBuffer(
              *renderer.state.rhi, commands, src, dst, sz, 0, 0,
              BufferCopyBarrier::None);
      }
      endBufferCopyBarrier(*renderer.state.rhi, commands);
      commands.endExternal();
    }
  }


  if(firstMesh && (!m_selfFeedbackInputs.empty() || !m_storageImages.empty()))
  {
    if(!res)
      res = renderer.state.rhi->nextResourceUpdateBatch();
    if(res)
      prepareSelfFeedbackInputs(renderer, *res);
  }

  // Run all passes sequentially: with REPEAT groups, the frame's schedule.
  const bool repeats = hasRepeats();
  const std::size_t dispatchCount
      = !repeats ? n.m_descriptor.csf_passes.size()
                 : m_scheduleRefused ? 0 : m_schedule.size();
  for(std::size_t dispatchIndex = 0; dispatchIndex < dispatchCount; dispatchIndex++)
  {
    const std::size_t passIndex = repeats ? m_schedule[dispatchIndex].pass : dispatchIndex;
    const auto& passDesc = n.m_descriptor.csf_passes[passIndex];

    // Find the compute pass for this specific CSF pass index
    // Since we created one ComputePass per CSF pass, we can index directly
    if(passIndex >= m_computePasses.size())
    {
      qWarning() << "CSF pass index" << passIndex << "exceeds available compute passes" << m_computePasses.size();
      continue;
    }
    
    const auto& pass = m_computePasses[passIndex].second;
    // The slice of the pass's ProcessUBO this dispatch reads.
    const uint32_t slice = repeats ? m_schedule[dispatchIndex].slice : 0;
    if(slice >= pass.uboSlices)
      continue;
    const quint32 uboOffset = slice * m_uboStride;

    // D3D11: what this pass reads in place on other backends is what the
    // previous passes wrote. The first dispatch was seeded above.
    if(d3d11 && dispatchIndex > 0 && pass.pipeline && pass.srb)
      copyBuffers(d3d11InPlaceBuffers());
    if(pass.pipeline && pass.srb)
    {
      // First frame of a persistent image: _prev is what this frame's earlier
      // passes wrote (see buildComputeSrbBindings).
      for(const auto& si : m_storageImages)
      {
        if(!si.persistent || !si.pending_initial_copy || !si.texture
           || !si.read_texture || si.texture == si.read_texture)
          continue;
        if(!res)
          res = renderer.state.rhi->nextResourceUpdateBatch();
        copyWholeTexture(*res, si.read_texture, si.texture);
      }
    }

    // A pass whose SRB failed to (re)create must be skipped, not recorded:
    // setShaderResources on a null / half-built SRB is a crash, and the
    // failure was already reported by recreateShaderResourceBindings.
    if(!pass.pipeline || !pass.srb)
      continue;

    // Use pass-specific local sizes
    int localX = passDesc.local_size[0];
    int localY = passDesc.local_size[1];
    int localZ = passDesc.local_size[2];

    int dispatchX{}, dispatchY{}, dispatchZ{};

    // EXECUTION_MODEL TYPE "INDIRECT": the workgroup counts are read by the
    // device from this storage buffer at execution time (a u32 {x,y,z}
    // triplet at indirect_byte_offset). dispatchX/Y/Z then carry the
    // MANDATORY worst-case ceiling (WORKGROUPS), used verbatim when the
    // backend cannot dispatch indirectly — the shader must bound itself by
    // reading its own arguments, so both paths execute the same work.
    QRhiBuffer* indirectDispatchArgs = nullptr;
    quint32 indirectDispatchArgsOffset = 0;
    const bool readsDispatchedCount
        = m_dispatchedCount && passIndex < m_dispatchedCountPasses.size()
          && m_dispatchedCountPasses[passIndex];

    // Resolve per-axis stride expressions
    const int strideX = resolveDispatchExpression(passDesc.stride[0]);
    const int strideY = resolveDispatchExpression(passDesc.stride[1]);
    const int strideZ = resolveDispatchExpression(passDesc.stride[2]);

    // Resolve the texture that drives 2D_IMAGE / 3D_IMAGE dispatch sizing.
    // Priority: pass's explicit TARGET (matches by name against both storage
    // images and input samplers) → m_outputTexture fallback.
    auto resolveDispatchTexture
        = [&]() -> QRhiTexture* {
      const auto& target = passDesc.target_resource;
      if(!target.empty())
      {
        const QString qtarget = QString::fromStdString(target);
        for(const auto& si : m_storageImages)
          if(si.name == qtarget && si.texture)
            return si.texture;

        // A storage image declared as an AUXILIARY of a geometry input
        // (e.g. a voxel grid carried on the scene cable).
        for(const auto& gb : m_geometryBindings)
          for(const auto& at : gb.auxiliary_textures)
            if(at.is_storage && at.name == target && at.texture)
              return at.texture;

        // INPUTS entry: walk descriptor.inputs looking for a named image/texture
        // input and map it to the corresponding sampled texture.
        const auto& desc = n.descriptor();
        int input_image_index = 0;
        for(const auto& inp : desc.inputs)
        {
          const bool is_texture = ossia::get_if<isf::texture_input>(&inp.data);
          const auto* ci = ossia::get_if<isf::csf_image_input>(&inp.data);
          const bool is_img_sampled = ci && ci->access == "read_only";
          if(is_texture || is_img_sampled)
          {
            if(inp.name == target
               && input_image_index < (int)m_inputSamplers.size()
               && m_inputSamplers[input_image_index].texture)
              return m_inputSamplers[input_image_index].texture;
            input_image_index++;
          }
          else if(ossia::get_if<isf::image_input>(&inp.data))
          {
            // ISF image_input is also bound as a sampler
            input_image_index++;
          }
        }
      }
      return m_outputTexture;
    };

    // Calculate dispatch size based on execution model
    if(passDesc.execution_type == "2D_IMAGE")
    {
      QRhiTexture* tex = resolveDispatchTexture();
      QSize textureSize = tex ? tex->pixelSize() : QSize(1280, 720);
      dispatchX = workgroupsFor(textureSize.width(), localX, strideX);
      dispatchY = workgroupsFor(textureSize.height(), localY, strideY);
      dispatchZ = 1;
    }
    else if(passDesc.execution_type == "3D_IMAGE")
    {
      QRhiTexture* tex = resolveDispatchTexture();
      if(tex)
      {
        QSize sz = tex->pixelSize();
        int depth = std::max(1, tex->depth());
        dispatchX = workgroupsFor(sz.width(), localX, strideX);
        dispatchY = workgroupsFor(sz.height(), localY, strideY);
        dispatchZ = workgroupsFor(depth, localZ, strideZ);
      }
      else
      {
        dispatchX = 1;
        dispatchY = 1;
        dispatchZ = 1;
      }
    }
    else if(passDesc.execution_type == "MANUAL")
    {
      // For manual execution, use specified workgroups
      dispatchX = passDesc.workgroups[0];
      dispatchY = passDesc.workgroups[1];
      dispatchZ = passDesc.workgroups[2];
    }
    else if(passDesc.execution_type == "INDIRECT")
    {
      // Fallback ceiling first (also the numbers stamped into NUMWORKGROUPS_
      // below — under a GPU indirect dispatch the true count is unknowable on
      // the CPU, so INDIRECT passes must not read isf_NumWorkGroups).
      dispatchX = std::max(1, passDesc.workgroups[0]);
      dispatchY = std::max(1, passDesc.workgroups[1]);
      dispatchZ = std::max(1, passDesc.workgroups[2]);
      bool targetFound = false;
      for(auto& sb : m_storageBuffers)
      {
        if(sb.buffer && sb.name.toStdString() == passDesc.target_resource)
        {
          targetFound = true;
          // The device reads 12 bytes at a 4-byte aligned offset; anything
          // else is an out-of-bounds read (a device fault) or, on Qt's side, an
          // assert. OFFSET is relative to the region the shader sees.
          const int64_t base = sb.owned ? 0 : sb.offset;
          const int64_t region
              = sb.owned || sb.size <= 0 ? sb.buffer->size() - base : sb.size;
          const int64_t off = passDesc.indirect_byte_offset;
          if(off >= 0 && off % 4 == 0 && off + 12 <= region)
          {
            indirectDispatchArgs = sb.buffer;
            indirectDispatchArgsOffset = (quint32)(base + off);
          }
          else if(!std::exchange(m_warnedIndirectArgs, true))
          {
            qWarning().noquote()
                << "CSF: INDIRECT dispatch arguments of" << sb.name << "at OFFSET"
                << off << "do not fit:" << region
                << "bytes, and the {x, y, z} triplet needs 12 at a multiple of 4. "
                   "Running the pass with its WORKGROUPS ceiling.";
          }
          break;
        }
      }
      if(!targetFound)
      {
        qWarning() << "CSF: INDIRECT dispatch target not found:"
                   << QString::fromStdString(passDesc.target_resource);
      }
      // Where gl_NumWorkGroups is the NUMWORKGROUPS_ uniform (D3D), it holds
      // the ceiling stamped below, not the count the GPU dispatches.
      if(indirectDispatchArgs && m_numWorkGroupsUniform
         && n.m_descriptor.csf_reads_num_workgroups && !readsDispatchedCount
         && !std::exchange(m_warnedIndirectNumWorkGroups, true))
        qWarning().noquote()
            << "CSF: on this backend gl_NumWorkGroups in an INDIRECT pass reads its"
               " WORKGROUPS ceiling, not the dispatched count. Pass the count in a"
               " buffer instead.";
    }
    else if(passDesc.execution_type == "USER")
    {
      // For user-controlled execution, read dispatch counts from UI ports
      int* dispatch[3] = {&dispatchX, &dispatchY, &dispatchZ};
      for(int axis = 0; axis < 3; axis++)
      {
        int port_idx = passDesc.user_dispatch_ports[axis];
        if(port_idx >= 0 && port_idx < (int)n.input.size())
        {
          auto port = n.input[port_idx];
          *dispatch[axis] = (port && port->value) ? std::max(1, *(int*)port->value) : 1;
        }
        else
        {
          *dispatch[axis] = 1;
        }
      }
    }
    else if(
        passDesc.execution_type == "1D_BUFFER"
        || passDesc.execution_type == "PER_VERTEX"
        || passDesc.execution_type == "PER_INSTANCE")
    {
      int n = 1;

      if(passDesc.execution_type == "PER_VERTEX"
         || passDesc.execution_type == "PER_INSTANCE")
      {
        const bool per_instance = (passDesc.execution_type == "PER_INSTANCE");
        const std::string& tgt = passDesc.target_resource;
        auto count_of = [per_instance](const auto& b) {
          return per_instance ? b.instance_count : b.vertex_count;
        };
        // An input no geometry has reached yet has one instance by default,
        // which is one instance of nothing.
        auto elements_of = [&](const auto& b) {
          const bool nothing = per_instance && b.vertex_count <= 0 && b.instance_count <= 1
                               && !b.has_vertex_count_spec && !b.has_instance_count_spec
                               && !upstreamMesh(b.input_port_index);
          return nothing ? 0 : std::max(0, count_of(b));
        };
        n = 0;

        // Recommended: TARGET names the geometry resource explicitly.
        // Order-independent and self-documenting; should be set on every
        // bundled preset (presets without it fall through to the legacy
        // first-binding-with-positive-count form below).
        bool resolved = false;
        if(!tgt.empty())
        {
          for(const auto& geo_bind : m_geometryBindings)
          {
            if(geo_bind.input_name == tgt)
            {
              n = elements_of(geo_bind);
              resolved = true;
              break;
            }
          }
          if(!resolved)
          {
            qWarning() << "CSF" << passDesc.execution_type.c_str()
                       << "TARGET" << tgt.c_str()
                       << "not found among geometry bindings";
          }
        }

        // Legacy / TARGET-less fallback: first binding with elements.
        if(!resolved)
        {
          for(const auto& geo_bind : m_geometryBindings)
          {
            n = elements_of(geo_bind);
            if(n > 0)
              break;
          }
        }

        // One run over a geometry without elements would read an element that
        // is not there.
        if(n <= 0)
          continue;
      }
      else
      {
        // 1D_BUFFER resolution takes three forms, chosen by what TARGET holds:
        //
        //   an expression ("$expr", "literal * literal", "literal"): evaluated through
        //   the common resolver, with the same variables as SIZE / WIDTH / HEIGHT /
        //   STRIDE_*, and the result is the total thread count spread across x/y/z
        //   workgroups below -- MANUAL without picking an axis split by hand.
        //
        //   a bare identifier ("bufferName"): dispatch over that buffer's element
        //   count, shorthand for "$COUNT_bufferName".
        //
        //   empty: the element count of the output storage buffer matching the
        //   current edge ($COUNT_ of it, as a TARGET naming it would give), then
        //   the first geometry's vertex_count. It was the buffer's byte size:
        //   16 times too many threads for a vec4 buffer (shader board C26).
        const std::string& target = passDesc.target_resource;

        auto looks_like_expression = [&]() -> bool {
          if(target.empty())
            return false;
          for(char c : target)
          {
            if(c == '$' || c == '+' || c == '-' || c == '*' || c == '/'
               || c == '%' || c == '(' || c == ')')
              return true;
          }
          // Pure integer literal counts as an expression (evaluator's
          // fast-path handles it). Anything else that's a valid identifier
          // character stream is treated as a bare buffer name.
          bool all_numeric = !target.empty();
          for(char c : target)
          {
            if(!std::isdigit((unsigned char)c)
               && !std::isspace((unsigned char)c))
            {
              all_numeric = false;
              break;
            }
          }
          return all_numeric;
        };

        if(looks_like_expression())
        {
          n = resolveDispatchExpression(target);
        }
        else if(!target.empty())
        {
          // Bare buffer name → resolve as "$COUNT_<name>". The common
          // resolver will look it up in m_storageBuffers / auxiliary_ssbos
          // and return the element count. Falls back to 1 on miss.
          const std::string count_expr = "$COUNT_" + target;
          n = resolveDispatchExpression(count_expr);
        }
        else
        {
          for(auto& [port, index] : this->m_outStorageBuffers)
          {
            if(port == edge.source)
            {
              n = resolveDispatchExpression(
                  "$COUNT_" + this->m_storageBuffers[index].name.toStdString());
              break;
            }
          }

          if(n <= 1)
          {
            for(const auto& geo_bind : m_geometryBindings)
            {
              if(geo_bind.vertex_count > 0)
              {
                n = geo_bind.vertex_count;
                break;
              }
            }
          }
        }
      }

      // 64-bit throughout: LOCAL_SIZE 1024 times a STRIDE_X of 2^22 is 2^32.
      const int64_t requiredInvocations = n;
      const int64_t itemsPerWorkgroup = std::max<int64_t>(
          1, int64_t(localX) * localY * localZ * std::max(1, strideX));
      const int64_t totalWorkgroups
          = (requiredInvocations + itemsPerWorkgroup - 1) / itemsPerWorkgroup;
      // The device's limit per dimension; 65535 is the minimum every API
      // guarantees, and D3D's and Metal's actual value.
      const int limit = renderer.state.rhi->resourceLimit(QRhi::MaxThreadGroupsPerDimension);
      const int64_t maxWorkgroups = limit > 0 ? limit : 65535;

      const int64_t maxWorkgroupsPerSlice = maxWorkgroups * maxWorkgroups;
      const int64_t slices
          = totalWorkgroups / maxWorkgroupsPerSlice
            + (totalWorkgroups % maxWorkgroupsPerSlice != 0 ? 1 : 0);
      if(slices > maxWorkgroups)
      {
        // Workgroup count overflow: skip this pass only. No compute pass is open at
        // this point -- the begin/end is hoisted after the size calculation -- so there
        // is nothing to close, and `return` would desync the ping-pong swaps.
        if(!std::exchange(m_warnedDispatchTooLarge, true))
          qWarning() << "CSF: pass" << passIndex << "needs" << totalWorkgroups
                     << "workgroups, more than the device dispatches"
                     << "(" << maxWorkgroups << "per dimension); skipped.";
        continue;
      }
      if(totalWorkgroups > maxWorkgroupsPerSlice)
      {
        dispatchX = maxWorkgroups;
        int64_t remaining = (totalWorkgroups + maxWorkgroups - 1) / maxWorkgroups;
        dispatchY = std::min(remaining, maxWorkgroups);
        dispatchZ = (remaining + maxWorkgroups - 1) / maxWorkgroups;
      }
      else if(totalWorkgroups > maxWorkgroups)
      {
        dispatchX = std::min(totalWorkgroups, maxWorkgroups);
        dispatchY = (totalWorkgroups + maxWorkgroups - 1) / maxWorkgroups;
        dispatchZ = 1;
      }
      else if(totalWorkgroups > 0)
      {
        dispatchX = totalWorkgroups;
        dispatchY = 1;
        dispatchZ = 1;
      }
    }
    else
    {
      // Default fallback (same as 2D_IMAGE with strides)
      QSize textureSize = m_outputTexture ? m_outputTexture->pixelSize() : QSize(1280, 720);
      dispatchX = workgroupsFor(textureSize.width(), localX, strideX);
      dispatchY = workgroupsFor(textureSize.height(), localY, strideY);
      dispatchZ = 1;
    }

    // Guard against dispatch(0,0,0) which is invalid per Vulkan spec.
    // Pass not yet opened, so we just skip without closing anything.
    if(dispatchX <= 0 || dispatchY <= 0 || dispatchZ <= 0 || m_auxSizeUnresolved
       || m_storageUnallocated)
      continue;

    // Publish the workgroup count to the per-pass ProcessUBO so the shader can read
    // gl_NumWorkGroups through the libisf-injected alias: SPIRV-Cross's HLSL backend
    // cannot emit the GLSL built-in, and the D3D11/D3D12 bake fails outright.
    //
    // Must happen before beginComputePass: updateDynamicBuffer is applied as part of
    // the resource-update batch that beginComputePass consumes.
    if(pass.processUBO)
    {
      if(!res)
        res = renderer.state.rhi->nextResourceUpdateBatch();
      n.standardUBO.passIndex = static_cast<int32_t>(passIndex);
      n.standardUBO.numWorkgroups[0] = static_cast<uint32_t>(dispatchX);
      n.standardUBO.numWorkgroups[1] = static_cast<uint32_t>(dispatchY);
      n.standardUBO.numWorkgroups[2] = static_cast<uint32_t>(dispatchZ);
      if(repeats)
        n.standardUBO.viewIndex = m_schedule[dispatchIndex].iteration;
      res->updateDynamicBuffer(
          pass.processUBO, uboOffset, sizeof(ProcessUBO), &n.standardUBO);
    }

    const bool gpuIndirect = indirectDispatchArgs && renderer.state.caps.dispatchIndirect;
    if(readsDispatchedCount && !gpuIndirect)
    {
      if(!res)
        res = renderer.state.rhi->nextResourceUpdateBatch();
      const quint32 ceiling[4]{quint32(dispatchX), quint32(dispatchY), quint32(dispatchZ), 0};
      res->uploadStaticBuffer(m_dispatchedCount, 0, sizeof(ceiling), ceiling);
    }

    // QRhi inserts no compute-to-compute barrier across pass boundaries on the
    // OpenGL backend, so a node reading an SSBO a previous node wrote this
    // frame gets the pre-dispatch contents. Every other backend orders it
    // itself, and ExternalContent is not free there: on Vulkan it puts the pass
    // in secondary command buffers.
    if(readsAccelerationStructures())
    {
      if(indirectDispatchArgs && !m_loggedIndirectDispatch)
      {
        m_loggedIndirectDispatch = true;
        qWarning("CSF: a pass with ray queries dispatches its declared size, not "
                 "its INDIRECT buffer");
      }
      dispatchRayQueryPass(renderer, commands, res, pass, dispatchX, dispatchY, dispatchZ);
      continue;
    }

    const bool needsComputeBarrier
        = renderer.state.rhi->backend() == QRhi::OpenGLES2;
    if(needsComputeBarrier)
      commands.beginComputePass(
          res, QRhiCommandBuffer::BeginPassFlag::ExternalContent);
    else
      commands.beginComputePass(res);
    res = nullptr;

    commands.setComputePipeline(pass.pipeline);
    // A binding may name a buffer this node adopted with owned=false and the
    // producer has since retired: the SRB rebuild is gated on a hash of the
    // pointers, and a pointer that goes dead hashes the same. Qt cannot see it
    // either, because its generation check reads m_id off the resource.
    // Warn always; throw only under SCORE_GFX_STRICT_BINDINGS, so the check
    // diagnoses without changing control flow in a render loop. Tests set it
    // to turn the intermittent segfault into a deterministic failure.
    //
    // Skipping the dispatch here instead was tried and is worse: dropping the
    // pass costs the frame outright, and volumetric-lights-june-2026 went from
    // 5 frames in 8 to 1 in 5. The repair has to happen before the bindings
    // are submitted, not at the point of submission.
    if(m_liveCheckLabel.isEmpty())
      m_liveCheckLabel = "CSF compute pass ["
                         + QByteArray::fromStdString(n.m_descriptor.description)
                               .left(48)
                         + "]";
    if(!renderer.checkBindingsLive(*pass.srb, m_liveCheckLabel.constData())
       && RenderList::strictBindingsEnabled())
      throw std::runtime_error("CSF compute pass binds a retired buffer");
    const auto setShaderResources = [&] {
      if(repeats)
      {
        const QRhiCommandBuffer::DynamicOffset offset{m_uboBinding + 1, uboOffset};
        commands.setShaderResources(pass.srb, 1, &offset);
      }
      else
      {
        commands.setShaderResources(pass.srb);
      }
    };
    setShaderResources();
    if(readsDispatchedCount && gpuIndirect)
    {
      commands.beginExternal();
      copyBuffer(
          *renderer.state.rhi, commands, indirectDispatchArgs, m_dispatchedCount,
          3 * sizeof(quint32), int(indirectDispatchArgsOffset), 0);
      commands.endExternal();
      commands.setComputePipeline(pass.pipeline);
      setShaderResources();
    }
    // Qt's GL backend binds layered (3D / cube / array) storage images non-layered,
    // so an image3D / imageCube / image2DArray imageStore would only write slice 0.
    // When a pass writes such an image on GL, dispatchComputeLayeredImages rebinds
    // it layered and issues the dispatch; it returns false on every other backend
    // and for the 2D path.
    bool dispatchedIndirect = false;
    if(gpuIndirect)
    {
      dispatchedIndirect = score::gfx::dispatchIndirectCompat(
          commands, indirectDispatchArgs, indirectDispatchArgsOffset);
    }
    if(indirectDispatchArgs && !m_loggedIndirectDispatch)
    {
      // One line per node instance; GfxIndirectFallbackLadder.cpp captures it
      // as the positive control that the INDIRECT pass took the path the
      // session expected (GPU vs. forced/absent-feature CPU ceiling), since
      // both paths are required to paint identical pixels.
      m_loggedIndirectDispatch = true;
      if(dispatchedIndirect)
        qDebug("score.gfx: CSF indirect dispatch: gpu");
      else
        qDebug(
            "score.gfx: CSF indirect dispatch: cpu-fallback ceiling=%dx%dx%d",
            dispatchX, dispatchY, dispatchZ);
    }
    if(!dispatchedIndirect
       && !score::gfx::dispatchComputeLayeredImages(
           *renderer.state.rhi, commands, *pass.srb, dispatchX, dispatchY,
           dispatchZ))
    {
      commands.dispatch(dispatchX, dispatchY, dispatchZ);
    }

    if(needsComputeBarrier)
    {
      commands.beginExternal();
      insertComputeBarrier(*renderer.state.rhi, commands);
      commands.endExternal();
    }

    commands.endComputePass();
  }
}

void RenderedCSFNode::followRunOnceGeometry()
{
  uint64_t seen = 0;
  bool cpuDirty = false;
  for(const auto& [key, spec] : m_portGeometries)
  {
    const auto buffers = geometryBuffers(spec);
    ossia::hash_combine(seen, uint64_t(uintptr_t(spec.meshes.get())));
    ossia::hash_combine(seen, uint64_t(uintptr_t(spec.filters.get())));
    ossia::hash_combine(seen, buffers.identity);
    cpuDirty |= buffers.cpuDirty;
  }
  if(cpuDirty || seen != m_runOnceGeometry)
  {
    m_runOnceGeometry = seen;
    m_runOnceFrames = 0;
  }
}

uint64_t RenderedCSFNode::runOnceInputsSeen(RenderList& renderer) const
{
  uint64_t seen = 0xcbf29ce484222325ull;
  const auto mix = [&seen](uint64_t v) { seen = (seen ^ v) * 0x100000001b3ull; };
  const auto mixBuffer = [&](const QRhiBuffer* b, int64_t offset, int64_t size) {
    if(!b)
      return;
    mix(uint64_t(reinterpret_cast<uintptr_t>(b)));
    mix(uint64_t(offset));
    mix(uint64_t(size));
    mix(renderer.bufferContentStamp(b));
  };

  // A buffer of another producer replaced by another one, or written since
  // when its writers say so. The buffers the passes may write themselves are
  // left out: their own writes would start them again.
  for(const auto& [name, src] : m_portBlockSources)
    if(src.port_index < (int)node.input.size())
      if(const auto* port = node.input[src.port_index]; !port->edges.empty())
        if(const auto in = renderer.bufferForInput(*port->edges.front()))
          mixBuffer(in.handle, in.byte_offset, in.byte_size);
  // The same for the streams and blocks of the geometry inputs, and for what
  // a slot of the node's own is filled from before the passes. A geometry
  // that comes back around a loop is written by what these passes write.
  const auto mixGeometry = [&](const std::vector<GeometryBinding>& bindings) {
    for(const auto& gb : bindings)
    {
      if(gb.closesCycle)
        continue;
      for(const auto& ssbo : gb.attribute_ssbos)
      {
        if(!ssbo.owned && ssbo.access == "read_only")
          mixBuffer(ssbo.buffer, ssbo.offset, ssbo.size);
        mixBuffer(ssbo.restore_source, ssbo.restore_offset, ssbo.restore_size);
        mixBuffer(ssbo.scatter_source, 0, 0);
      }
      for(const auto& aux : gb.auxiliary_ssbos)
      {
        if(!aux.owned && aux.access == "read_only")
          mixBuffer(aux.buffer, aux.offset, aux.size);
        mixBuffer(aux.restore_source, aux.restore_offset, aux.restore_size);
      }
      if(gb.runtime)
      {
        if(!gb.runtime_index.owned)
          mixBuffer(gb.runtime_index.buffer, 0, gb.runtime_index.size);
        mixBuffer(
            gb.runtime_index.restore_source, gb.runtime_index.restore_offset,
            gb.runtime_index.restore_size);
        mixBuffer(gb.runtime_draw_source, gb.runtime_draw_offset, gb.runtime_draw_bytes);
        mixBuffer(gb.runtime_count_source, gb.runtime_count_offset, 4);
      }
    }
  };
  mixGeometry(m_geometryBindings);
  // An input texture drawn again where it is, by a shader that does not do so
  // in every frame or by a video.
  mix(inputPictureVersions(renderer));
  // The passes are skipped while a buffer they write has no size or no
  // memory: those frames are not runs.
  mix(m_auxSizeUnresolved);
  mix(m_storageUnallocated);
  for(const auto& layer : m_meshLayers)
  {
    mixGeometry(layer.bindings);
    mix(layer.auxSizeUnresolved);
  }

#if defined(SCORE_CSF_RAY_QUERIES)
  // The structures rays are traced against: built again behind the same
  // geometry when an instance moves or a mesh deforms, and over several
  // frames when the scene is large. The passes do not run in a frame in which
  // one cannot be traced.
  for(const auto& as : n.descriptor().raytrace.acceleration_structures)
    for(const auto& [key, spec] : m_portGeometries)
    {
      if(!spec.meshes || spec.meshes->meshes.empty())
        continue;
      const auto* found
          = spec.meshes->meshes[0].find_auxiliary_acceleration_structure(as.name, 0);
      if(!found || !found->handle)
        continue;
      const auto& pub = *static_cast<const RtPublishedTlas*>(found->handle.get());
      mix(pub.identity);
      mix(pub.builds);
      mix(pub.handle != VK_NULL_HANDLE && pub.usableFrame == renderer.frame);
      break;
    }
#endif

  // The sinks of the outputs: one connected after the passes stopped has not
  // been given their geometry.
  for(auto* out : n.output)
    for(auto* out_edge : out->edges)
    {
      mix(uint64_t(reinterpret_cast<uintptr_t>(out_edge)));
      const NodeRenderer* sink = nullptr;
      if(out_edge->sink && out_edge->sink->node)
        if(auto it = out_edge->sink->node->renderedNodes.find(&renderer);
           it != out_edge->sink->node->renderedNodes.end())
          sink = it->second;
      mix(uint64_t(reinterpret_cast<uintptr_t>(sink)));
    }
  return seen;
}

void RenderedCSFNode::runInitialPasses(
    RenderList& renderer, QRhiCommandBuffer& commands, QRhiResourceUpdateBatch*& res,
    Edge& edge)
{
  // Dispatch the compute passes and perform the ping-pong swaps once per frame
  // even when several downstream sinks trigger us: RenderList calls
  // runInitialPasses() once per incoming edge, so a CSF feeding N sinks would
  // otherwise advance its simulation N times. Keyed on the monotonic frame
  // counter; `res` is left untouched for the remaining nodes. Reset in release().
  if(m_lastRunFrame == renderer.frame)
    return;
  m_lastRunFrame = renderer.frame;

  // The geometry may have come after update().
  if(m_switchedOff || missesAuxiliary())
  {
    m_switchedOff = true;
    if(!res)
      res = renderer.state.rhi->nextResourceUpdateBatch();
    pushOutputGeometry(renderer, *res, edge);
    return;
  }

  // "RUN_ONCE": the passes write something that does not depend on the
  // frame. They run for the first frames (twice: the first frame's uploads
  // may not all be there for the first run), and again after a control or
  // an input texture changes; otherwise what they wrote is still there.
  if(n.descriptor().run_once)
  {
    if(n.hasMaterialChanged(m_runOnceMaterialIndex))
      m_runOnceFrames = 0;
    if(const uint64_t seen = runOnceInputsSeen(renderer); seen != m_runOnceSeen)
    {
      m_runOnceSeen = seen;
      m_runOnceFrames = 0;
    }
    if(m_runOnceFrames >= kRunOnceFrames)
    {
      m_runOnceSkipped++;
      return;
    }
    m_runOnceFrames++;
    m_runOnceRuns++;
  }


  // Debug marker for capture-tool readability.
  commands.debugMarkBegin(QByteArrayLiteral("CSF"));
  struct MarkEnd
  {
    QRhiCommandBuffer* c;
    ~MarkEnd() { c->debugMarkEnd(); }
  } _me{&commands};

  // PERSISTENT storage: `<name>_prev` gets what the buffer holds at the end of
  // the previous frame, before any pass of this frame writes it.
  {
    bool anyPersistent = false;
    for(const auto& sb : m_storageBuffers)
      if(sb.persistent && sb.buffer && sb.prev)
        anyPersistent = true;
    if(anyPersistent)
    {
      if(res)
      {
        commands.resourceUpdate(res);
        res = renderer.state.rhi->nextResourceUpdateBatch();
      }
      commands.beginExternal();
      beginBufferCopyBarrier(*renderer.state.rhi, commands);
      for(const auto& sb : m_storageBuffers)
      {
        if(!sb.persistent || !sb.buffer || !sb.prev)
          continue;
        const int64_t size = std::min<int64_t>(
            sb.owned ? (int64_t)sb.buffer->size() : sb.size, sb.prev->size());
        if(size > 0)
          copyBuffer(
              *renderer.state.rhi, commands, sb.buffer, sb.prev, (int)size,
              sb.owned ? 0 : (int)sb.offset, 0, BufferCopyBarrier::None);
      }
      endBufferCopyBarrier(*renderer.state.rhi, commands);
      commands.endExternal();
    }
  }

  runGeometryPasses(renderer, commands, res, edge, true);
  for(auto& layer : m_meshLayers)
  {
    if(layer.passthrough)
      continue;
    MeshLayerScope scope{*this, layer};
    runGeometryPasses(renderer, commands, res, edge, false);
  }

  for(auto& fb : m_selfFeedbackInputs)
    if(fb.snapshot)
      fb.filled = true;

  // The passes of this frame wrote, or may have written, every buffer they
  // bind for writing: what mirrors one of them downstream (the Scene
  // Preprocessor copies GPU-resident meshes into its arena) copies it again.
  // A buffer of another producer written in place only moves if that producer
  // vouches for it; one bound read_only is not written here at all, and
  // moving its version would have its other readers copy it in every frame.
  {
    const auto note = [&](const QRhiBuffer* buf, bool owned, bool written) {
      if(owned)
        RenderList::noteBufferContent(buf);
      else if(written)
      {
        RenderList::noteBufferWritten(buf);
        renderer.registry().forgetSlotUploads(buf);
      }
    };
    for(const auto& gb : m_geometryBindings)
    {
      for(const auto& ssbo : gb.attribute_ssbos)
      {
        note(ssbo.buffer, ssbo.owned, ssbo.access != "read_only");
        note(ssbo.read_buffer, true, true);
      }
      for(const auto& aux : gb.auxiliary_ssbos)
        note(aux.buffer, aux.owned, aux.access != "read_only");
    }
    for(const auto& layer : m_meshLayers)
      for(const auto& gb : layer.bindings)
      {
        for(const auto& ssbo : gb.attribute_ssbos)
        {
          note(ssbo.buffer, ssbo.owned, ssbo.access != "read_only");
          note(ssbo.read_buffer, true, true);
        }
        for(const auto& aux : gb.auxiliary_ssbos)
          note(aux.buffer, aux.owned, aux.access != "read_only");
      }
    for(const auto& sb : m_storageBuffers)
      note(sb.buffer, sb.owned, sb.access != QLatin1String("read_only"));
  }

  // After all compute passes: push output geometry to downstream nodes
  if(!m_geometryBindings.empty())
  {
    if(!res)
      res = renderer.state.rhi->nextResourceUpdateBatch();
    for(auto& layer : m_meshLayers)
    {
      if(layer.passthrough)
        continue;
      MeshLayerScope scope{*this, layer};
      pushOutputGeometry(renderer, *res, edge);
    }
    pushOutputGeometry(renderer, *res, edge);
  }

  // Ping-pong swap for feedback receivers: after pushing output,
  // swap so that next frame reads from what was just written.
  // Also clear pending_initial_copy: on the first frame, same-buffer mode
  // was used (_in == _out == buffer) so init+simulate worked in-place.
  // The swap puts that buffer into read_buffer, seeding the ping-pong
  // for frame 2+ without needing an explicit GPU copy.
  {
    int gb_idx = 0;
    for(const auto& input : n.m_descriptor.inputs)
    {
      auto* geo_input = ossia::get_if<isf::geometry_input>(&input.data);
      if(!geo_input)
        continue;
      if(gb_idx >= (int)m_geometryBindings.size())
        break;
      auto& gb = m_geometryBindings[gb_idx];
      if(gb.is_feedback_receiver)
      {
        gb.pending_initial_copy = false;
        for(int ai = 0; ai < (int)geo_input->attributes.size(); ai++)
        {
          if(ai >= (int)gb.attribute_ssbos.size())
            break;
          auto& ssbo = gb.attribute_ssbos[ai];
          if(geo_input->attributes[ai].access == "read_write" && ssbo.read_buffer
             && ssbo.owned)
            std::swap(ssbo.buffer, ssbo.read_buffer);
        }
      }
      gb_idx++;
    }
  }

  // Ping-pong swap for persistent storage images: the primary binding
  // holds the current-frame target, the `_prev` binding reads the
  // previous frame's data. After the frame renders, swap pointers so the
  // next frame reads what we just wrote, and patch every compute SRB
  // that holds these bindings via the indices recorded at build time.
  //
  // From the swap on, what this frame wrote is `read_texture`: that is what
  // the outputs show (textureForOutput, the graphics passes, m_outputTexture).
  // `texture` is now the slot the next frame overwrites, a frame old.
  {
    bool any_swap = false;
    // The image each swapped pair just wrote, by either of its two textures.
    ossia::small_flat_map<QRhiTexture*, QRhiTexture*, 4> written;
    for(auto& si : m_storageImages)
    {
      if(!si.persistent || !si.texture || !si.read_texture)
        continue;
      std::swap(si.texture, si.read_texture);
      si.pending_initial_copy = false;
      written[si.texture] = si.read_texture;
      written[si.read_texture] = si.read_texture;
      any_swap = true;
    }
    if(any_swap)
    {
      for(auto& [e, cp] : m_computePasses)
      {
        if(!cp.srb)
          continue;
        for(const auto& si : m_storageImages)
        {
          if(!si.persistent)
            continue;
          if(si.binding >= 0 && si.texture)
            score::gfx::replaceTexture(*cp.srb, si.binding, si.texture);
          if(si.prev_binding >= 0 && si.read_texture)
            score::gfx::replaceTexture(*cp.srb, si.prev_binding, si.read_texture);
        }
        // No trailing create() — replaceTexture's updateResources() fast
        // path already refreshes the backend descriptor state.
      }

      // Graphics passes that visualize the persistent image sample one of the
      // pair: patch every graphics SRB to sample the image just written.
      for(auto& [e, gp] : m_graphicsPasses)
      {
        if(!gp.pipeline.srb || !gp.outputSampler)
          continue;
        QRhiTexture* newTex = nullptr;
        bool ownImage = false;
        for(const auto& [port, index] : m_outStorageImages)
        {
          if(port == e->source && index < (int)m_storageImages.size())
          {
            const auto& si = m_storageImages[index];
            if(si.persistent)
              newTex = si.read_texture;
            ownImage = true;
            break;
          }
        }
        if(!ownImage)
        {
          // Fallback path — graphics pass uses m_outputTexture, one of a pair.
          if(auto it = written.find(m_outputTexture); it != written.end())
            newTex = it->second;
        }
        if(newTex)
          score::gfx::replaceTexture(*gp.pipeline.srb, gp.outputSampler, newTex);
      }

      // m_outputTexture is the fallback returned by textureForOutput() for
      // default-port queries, captured from the first persistent storage image's
      // primary texture at build time: follow its pair to the image just written.
      if(auto it = written.find(m_outputTexture); it != written.end())
        m_outputTexture = it->second;
    }
  }

  // GENERATE_MIPS: regenerate the mip chain so downstream samplers with a mipmap
  // filter see a valid level > 0, queued on the same per-frame resource-update
  // batch as the rest of update().
  //
  // Gated on FRAMEINDEX > 0: textures are created PREINITIALIZED and Qt RHI's
  // GenMips path transitions from a transfer layout back to whatever the texture
  // was stored as, which trips VUID-VkImageMemoryBarrier-newLayout-01198 until the
  // compute dispatch has moved the image to GENERAL.
  if(n.standardUBO.frameIndex > 0u)
  {
    for(const auto& si : m_storageImages)
    {
      if(!si.generate_mips || !si.texture)
        continue;
      if(!(si.texture->flags() & QRhiTexture::MipMapped))
        continue;
      // res is nulled by the preceding beginComputePass and only
      // re-acquired when geometry bindings run; an image-only CSF gets
      // here with res == nullptr. Acquire one so generateMips has a batch.
      if(!res)
        res = renderer.state.rhi->nextResourceUpdateBatch();
      if(res)
        generateMipsIfAny(*res, si.texture);
    }
  }
}
}
