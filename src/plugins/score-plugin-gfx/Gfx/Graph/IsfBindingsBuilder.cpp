#include "IsfBindingsBuilder.hpp"

#include <Gfx/Graph/ISFVisitors.hpp>
#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/RhiClearBuffer.hpp>
#include <Gfx/Graph/SSBO.hpp>

#include <score/tools/Debug.hpp>

#include <ossia/detail/small_vector.hpp>

#include <algorithm>
#include <limits>
#include <set>

namespace score::gfx
{

// Centralized GLSL type → size table; see header comment for conventions.
int64_t glslTypeSizeBytes(std::string_view type) noexcept
{
  if(type == "float" || type == "int" || type == "uint" || type == "bool")
    return 4;
  if(type == "vec2" || type == "ivec2" || type == "uvec2")
    return 8;
  if(type == "vec3" || type == "ivec3" || type == "uvec3")
    return 12;
  if(type == "vec4" || type == "ivec4" || type == "uvec4")
    return 16;
  if(type == "mat2")
    return 16;
  if(type == "mat3")
    return 48;
  if(type == "mat4")
    return 64;
  return 16;
}

int64_t std430ArrayStride(std::string_view type) noexcept
{
  // std430 keeps the vec4-aligned base alignment for vec3 array elements,
  // so the per-element stride is 16 (4 bytes of trailing padding). Every
  // other primitive shrinks to its packed size in std430.
  if(type == "vec3" || type == "ivec3" || type == "uvec3")
    return 16;
  return glslTypeSizeBytes(type);
}

}

namespace score::gfx
{

int64_t std430LayoutSize(
    const std::vector<isf::storage_input::layout_field>& layout) noexcept
{
  int64_t sz = 0;
  for(const auto& f : layout)
  {
    // Every extent counts, an array of arrays being one array; an empty '[]'
    // means runtime-length and counts as 1 element for sizing the fixed part
    // of the struct, the renderer sizes the buffer based on actual data.
    const auto parsed = isf::parse_array_type(f.type);
    int64_t count = 1;
    for(auto e : parsed.extents)
      count *= std::max<int64_t>(1, e);
    int64_t element = glslTypeSizeBytes(parsed.base);
    // std430: elements align to 16 bytes for vec3/mat arrays; keep it simple
    // and align each field to 16 bytes to match the CSF renderer's convention.
    element = (element + 15) & ~15;
    sz += element * count;
  }
  if(sz == 0)
    sz = 16;
  return sz;
}

int64_t glslTypeSizeBytes(std::string_view type, const isf::descriptor& d) noexcept
{
  // Built-in primitives go through the authoritative size table.
  if(type == "float" || type == "int" || type == "uint" || type == "bool")
    return 4;
  if(type == "vec2" || type == "ivec2" || type == "uvec2")
    return 8;
  if(type == "vec3" || type == "ivec3" || type == "uvec3")
    return 12;
  if(type == "vec4" || type == "ivec4" || type == "uvec4")
    return 16;
  if(type == "mat2") return 16;
  if(type == "mat3") return 48;
  if(type == "mat4") return 64;

  // User-defined struct from the descriptor's TYPES section.
  //
  // Summing the field sizes is not the std430 size: std430 aligns each field to
  // its own alignment and then rounds the STRUCT size up to its largest member
  // alignment (OpenGL 4.6 core, 7.6.2.2 rule 9), so `struct { vec4 a; float b; }`
  // sums to 20 and lays out as 32.
  //
  // The number is not advisory -- `std430ArrayStride` feeds it to the CSF SoA
  // output buffer sizing in RenderedCSFNode, so an under-estimate under-
  // allocates the buffer and every element after the first is read at the wrong
  // offset. SSBO.hpp implements the real rules, recursively and including
  // nested structs and array strides, so defer to them rather than keeping a
  // second copy here.
  for(const auto& tdef : d.types)
  {
    if(tdef.name != type)
      continue;
    const LayoutResult layout = calculateStructLayout(tdef.layout, d.types);
    return layout.isValid() ? (int64_t)layout.size : 16;
  }

  // Unknown — match the lenient default of the no-descriptor overload.
  return 16;
}

int64_t std430ArrayStride(std::string_view type, const isf::descriptor& d) noexcept
{
  // Only built-in vec3 needs the std430 padding promotion; user-defined
  // structs already pad their fields at declaration time and their array
  // stride is just the struct's std430 size.
  if(type == "vec3" || type == "ivec3" || type == "uvec3")
    return 16;
  return glslTypeSizeBytes(type, d);
}

}


namespace score::gfx
{

QRhiShaderResourceBinding::StageFlags visibilityToStages(std::string_view v) noexcept
{
  using Stage = QRhiShaderResourceBinding;
  if(v == "fragment")
    return Stage::FragmentStage;
  if(v == "vertex")
    return Stage::VertexStage;
  if(v == "vertex+fragment" || v == "both" || v == "graphics" || v == "all")
    return Stage::VertexStage | Stage::FragmentStage;
  if(v == "compute")
    return Stage::ComputeStage;
  if(v == "none")
    return {};
  // Default fallback: fragment visibility (matches the default in isf.hpp).
  return Stage::FragmentStage;
}

// Whether an INPUTS storage/uniform entry consumes a GRAPHICS-pipeline binding.
// Must match libisf's is_graphics_visibility() verbatim: the GLSL codegen emits
// a layout(binding=N) declaration, and advances its counter, only for these
// visibility strings. A value the codegen skips must not consume a runtime
// binding, or every subsequent storage resource drifts one slot from the binding
// the shader was compiled with -- and on Vulkan and D3D12 the SRB is the
// pipeline layout. Deliberately not visibilityToStages(), whose lenient
// "all"/unknown -> fragment mapping is a different set.
static bool isGraphicsVisibility(std::string_view v) noexcept
{
  return v == "fragment" || v == "vertex" || v == "vertex+fragment"
         || v == "both" || v == "graphics";
}

int graphicsStorageImageBindingCount(
    const isf::descriptor& desc, IsfVisibilityPredicate visible) noexcept
{
  if(!visible)
    visible = isGraphicsVisibility;
  int count = 0;
  for(const auto& inp : desc.inputs)
    if(auto* img = ossia::get_if<isf::csf_image_input>(&inp.data))
      if(visible(img->visibility))
        count += img->persistent ? 2 : 1;
  return count;
}

std::vector<int> storageImageInputSamplers(
    const isf::descriptor& desc, const std::vector<Port*>& ports, int firstInlet)
{
  // Ascending: the walk visits the inputs in port order.
  ossia::small_vector<int, 8> imagePorts;
  walk_descriptor_inputs(
      desc, port_counts{firstInlet, 0, 0},
      [&](const isf::input& inp, const port_counts& cur, const port_counts&) {
        if(auto* img = ossia::get_if<isf::csf_image_input>(&inp.data))
          if(img->access == "read_only")
            imagePorts.push_back(cur.inlets);
      });

  std::vector<int> out;
  int sampler = 0;
  for(int i = 0; i < (int)ports.size(); i++)
  {
    const Port& p = *ports[i];
    if(p.type != Types::Image)
      continue;
    if(std::binary_search(imagePorts.begin(), imagePorts.end(), i))
      out.push_back(sampler);
    sampler++;
    if((p.flags & Flag::GrabsFromSource) != Flag::GrabsFromSource
       && (p.flags & Flag::SamplableDepth) == Flag::SamplableDepth)
      sampler++;
  }
  return out;
}

void collectGraphicsStorageResources(
    const isf::descriptor& desc, int firstBinding, GraphicsStorageResources& out,
    int firstInlet, int firstImageBinding, IsfVisibilityPredicate visible)
{
  if(!visible)
    visible = isGraphicsVisibility;
  out.ssbos.clear();
  out.images.clear();
  out.ubos.clear();
  out.indirectDrawBuffer = nullptr;
  out.indirectDrawIndexed = false;
  out.indirectDrawSsboIndex = -1;

  int binding = firstBinding;
  int imageBinding = firstImageBinding;
  auto nextImageBinding = [&] {
    return firstImageBinding >= 0 ? imageBinding++ : binding++;
  };

  // walk_descriptor_inputs() advances port_idx in lockstep with
  // isf_input_port_vis (ISFNode.cpp / ISFVisitors.hpp), so port_idx ==
  // cur.inlets matches the ports ISFNode actually creates. Counting one port
  // per desc.inputs entry instead would be wrong for write-only storage_input
  // (no input port unless flex-array sizing) and for write-only
  // csf_image_input (no input port at all).
  walk_descriptor_inputs(
      desc, port_counts{firstInlet, 0, 0},
      [&](const isf::input& inp, const port_counts& cur, const port_counts&) {
        const int port_idx = cur.inlets;
        if(auto* s = ossia::get_if<isf::storage_input>(&inp.data))
        {
          // Indirect-draw argument buffers don't need a shader-visible binding
          // (the GPU reads them via cb.drawIndirect), but we still track them to
          // refresh pointers from upstream ports.
          if(!s->buffer_usage.empty())
          {
            GraphicsSSBO e;
            e.name = inp.name;
            e.access = s->access;
            e.buffer_usage = s->buffer_usage;
            e.persistent = false;
            e.owned = false; // Pointer comes from upstream
            e.layout = s->layout;
            e.stages = QRhiShaderResourceBinding::StageFlags{}; // No shader binding
            e.binding = -1;
            // Only read-only indirect-draw buffers come from an upstream
            // input port; write variants are produced by an output port.
            e.input_port_index = (s->access == "read_only") ? port_idx : -1;
            out.ssbos.push_back(std::move(e));
            out.indirectDrawSsboIndex = (int)out.ssbos.size() - 1;
            out.indirectDrawIndexed = (s->buffer_usage == "indirect_draw_indexed");
            return;
          }
          // Gate on the SAME predicate the GLSL codegen uses
          // (isf_emit_graphics_storage, isf.cpp). Gating on an empty stage set
          // instead would not do: visibilityToStages() maps "all"/unknown to a
          // non-empty (fragment) stage set, so those would consume a runtime
          // binding the codegen never emitted, shifting every later storage
          // binding.
          if(!visible(s->visibility))
            return;
          auto stages = visibilityToStages(s->visibility);
          GraphicsSSBO e;
          e.name = inp.name;
          e.access = s->access;
          e.persistent = s->persistent;
          e.owned = true;
          e.layout = s->layout;
          e.stages = stages;
          e.binding = binding++;
          // Only read-only storage_inputs have a matching input port; write
          // variants put the buffer on an OUTPUT port (no upstream rebind).
          e.input_port_index = (s->access == "read_only") ? port_idx : -1;
          // A written buffer ending in a flexible array has a size control at
          // this port instead (ISFProcess.hpp, isf_input_port_vis): it holds
          // that many elements, its DEFAULT (1024) until the control says otherwise. It was
          // allocated as one element (shader board U44).
          const bool flexible = !s->layout.empty()
                                && s->layout.back().type.find("[]") != std::string::npos;
          if(s->access != "read_only" && flexible)
          {
            e.size_port_index = port_idx;
            e.count = s->default_count;
          }
          // At least one element of a flexible array even when nothing is
          // bound: Metal's API validation aborts a draw whose shader reads a
          // `mat4[]` from a 16-byte placeholder ("has space for 16 bytes, but
          // argument has a length(64)").
          e.size = std::max<int64_t>(
              16, calculateStorageBufferSize(s->layout, std::max(e.count, 1), desc));
          if(s->persistent)
            e.prev_binding = binding++;
          out.ssbos.push_back(std::move(e));
        }
        else if(auto* img = ossia::get_if<isf::csf_image_input>(&inp.data))
        {
          // Match isf_emit_graphics_storage (isf.cpp): only the graphics
          // visibility set gets a binding, which also excludes compute.
          if(!visible(img->visibility))
            return;
          auto stages = visibilityToStages(img->visibility);
          GraphicsStorageImage e;
          e.name = inp.name;
          e.access = img->access;
          e.format = img->format;
          e.is3D = img->is3D();
          // Cubemap / array shape flags must propagate from the parser to
          // the runtime allocator AND to the GLSL emit; otherwise the
          // descriptor type bound at SRB-create disagrees with the GLSL
          // declaration, triggering Vulkan
          // VUID-VkGraphicsPipelineCreateInfo-layout-07990 at pipeline build.
          e.cubemap = img->isCube();
          e.is_array = img->is_array;
          e.persistent = img->persistent;
          e.width_expression = img->width_expression;
          e.height_expression = img->height_expression;
          if(e.is3D && !img->depth_expression.empty())
          {
            try
            {
              e.depth = std::stoi(img->depth_expression);
            }
            catch(...)
            {
              // Non-literal expression (e.g. "$DEPTH"): leave 0, use default at alloc time
            }
          }
          if(e.is_array && !img->layers_expression.empty())
          {
            try
            {
              e.layers = std::stoi(img->layers_expression);
            }
            catch(...)
            {
              // Non-literal expression (e.g. "$LAYERS"): leave 0; allocator picks default
            }
          }
          e.owned = true;
          e.stages = stages;
          e.binding = nextImageBinding();
          // Only read-only csf_image_inputs have a matching input port.
          e.input_port_index = (img->access == "read_only") ? port_idx : -1;
          if(img->persistent)
            e.prev_binding = nextImageBinding();
          out.images.push_back(std::move(e));
        }
        else if(auto* uni = ossia::get_if<isf::uniform_input>(&inp.data))
        {
          // Match isf_emit_graphics_storage (isf.cpp): only the graphics
          // visibility set gets a binding (compute UBOs are handled by the
          // compute path, unknown/"all" are skipped by the codegen too).
          if(!visible(uni->visibility))
            return;
          auto stages = visibilityToStages(uni->visibility);
          GraphicsUBO e;
          e.name = inp.name;
          e.declared_size = score::gfx::calculateUniformBlockSize(uni->layout, 0, desc);
          e.min_size = score::gfx::minimumUniformBlockSize(uni->layout, desc);
          e.owned = false; // sourced from upstream port each frame
          e.stages = stages;
          e.binding = binding++;
          e.input_port_index = port_idx;
          out.ubos.push_back(std::move(e));
        }
      });

  // Record the next free binding after all graphics-visible storage. Because
  // the walk above assigns bindings from a single counter across SSBOs,
  // uniform_input UBOs and, without firstImageBinding, images in declaration
  // order — exactly as isf_emit_graphics_storage() does — `binding` equals that function's
  // return value. Callers append the multiview UBO at this slot, where isf.cpp
  // emits it, so they reuse this rather than re-deriving a max that would
  // forget the UBOs.
  out.nextBinding = binding;
}

// --- SSBO allocation ------------------------------------------------------

static QRhiBuffer* allocateSsbo(
    QRhi& rhi, const std::string& name, const std::string& buffer_usage,
    int64_t size)
{
  QRhiBuffer::UsageFlags flags = QRhiBuffer::StorageBuffer;
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
  if(buffer_usage == "indirect_draw" || buffer_usage == "indirect_draw_indexed")
    flags |= QRhiBuffer::IndirectBuffer;
#else
  (void)buffer_usage;
#endif
  auto* buf = rhi.newBuffer(QRhiBuffer::Static, flags, size);
  buf->setName(QByteArray("ISF_SSBO_") + name.c_str());
  if(!buf->create())
  {
    qWarning() << "Failed to create SSBO" << name.c_str();
    delete buf;
    return nullptr;
  }
  return buf;
}

static QRhiTexture::Format parseImageFormat(const std::string& fmt)
{
  std::string f = fmt;
  for(auto& c : f) c = (char)std::tolower((unsigned char)c);
  if(f == "rgba8")   return QRhiTexture::RGBA8;
  if(f == "bgra8")   return QRhiTexture::BGRA8;
  if(f == "r8")      return QRhiTexture::R8;
  if(f == "rg8")     return QRhiTexture::RG8;
  if(f == "r16")     return QRhiTexture::R16;
  if(f == "rg16")    return QRhiTexture::RG16;
  if(f == "rgb10_a2" || f == "rgb10a2") return QRhiTexture::RGB10A2;
  if(f == "r16f")    return QRhiTexture::R16F;
  if(f == "r32f")    return QRhiTexture::R32F;
//  if(f == "rg16f")   return QRhiTexture::RG16F;
//  if(f == "rg32f")   return QRhiTexture::RG32F;
  if(f == "rgba16f") return QRhiTexture::RGBA16F;
  if(f == "rgba32f") return QRhiTexture::RGBA32F;

  // Integer storage image formats, required for atomic image ops. Aliasing an
  // integer SPIR-V OpTypeImage Format operand onto a float QRhiTexture::Format
  // violates VUID-RuntimeSpirv-OpTypeImage-07752 and
  // VUID-RuntimeSpirv-OpImageWrite-04469. Gated on Qt 6.10+, when QRhiTexture
  // exposed the R{8,32}{UI,SI} and {RG,RGBA}32{UI,SI} formats.
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  if(f == "r8ui")                   return QRhiTexture::R8UI;
  if(f == "r32ui")                  return QRhiTexture::R32UI;
  if(f == "rg32ui")                 return QRhiTexture::RG32UI;
  if(f == "rgba32ui")               return QRhiTexture::RGBA32UI;
  if(f == "r8si" || f == "r8i")     return QRhiTexture::R8SI;
  if(f == "r32si" || f == "r32i")   return QRhiTexture::R32SI;
  if(f == "rg32si" || f == "rg32i") return QRhiTexture::RG32SI;
  if(f == "rgba32si" || f == "rgba32i") return QRhiTexture::RGBA32SI;
#endif
  // r16ui / r16si / r16i are not exposed by QRhiTexture::Format at all,
  // and on older Qt the wider integer formats are also absent. Refuse
  // the binding rather than silently aliasing onto a float/UNORM format
  // — atomics and integer image ops have undefined behaviour otherwise.
  if(f == "r8ui"   || f == "r8si"  || f == "r8i"
     || f == "r16ui" || f == "r16si" || f == "r16i"
     || f == "r32ui" || f == "r32si" || f == "r32i"
     || f == "rg32ui" || f == "rg32si" || f == "rg32i"
     || f == "rgba32ui" || f == "rgba32si" || f == "rgba32i")
  {
    qWarning() << "ISF storage image format" << fmt.c_str()
               << "requires Qt 6.10+ integer formats; refusing binding "
                  "(VUID-RuntimeSpirv-OpTypeImage-07752).";
    return QRhiTexture::UnknownFormat;
  }
  return QRhiTexture::RGBA8;
}

// Sentinel zero-buffer for an upstream SSBO/UBO port that disconnects
// mid-session: Vulkan requires every SRB binding to point at a valid resource,
// and a disconnect would otherwise leave it on the prior upstream's
// deleteLater'd QRhiBuffer.
//
// 64 KiB covers any realistic layout a graphics shader reads; the fallback
// returns zeros regardless of size, only descriptor validity matters.
//
// One storage buffer and one uniform buffer, not one buffer with both usages:
// QGles2Buffer::create() refuses a UniformBuffer combined with any other usage,
// so on GL a shared sentinel would silently not exist. Vulkan, D3D11, D3D12 and
// Metal have no such restriction.
static constexpr uint32_t kSentinelBufferSize = 64u * 1024u;

// Floor for a disconnected uniform_input placeholder. The real size comes
// from the shader's LAYOUT (GraphicsUBO::declared_size); this only guards
// the case where the LAYOUT could not be measured.
static constexpr int64_t kUboPlaceholderMinSize = 256;

// Allocate (and zero-fill) the sentinel disconnect-fallback buffers.
// Called from ensureStorageResources so the resource-update batch is in
// hand. Idempotent — the pointers are non-null after the first call.
static void ensureSentinelBuffer(
    QRhi& rhi, QRhiResourceUpdateBatch& res, GraphicsStorageResources& store)
{
  static const std::vector<char> zeros(kSentinelBufferSize, 0);

  const auto make = [&](QRhiBuffer::UsageFlags usage,
                        const char* name) -> QRhiBuffer* {
    const auto type = bufferTypeFor(usage, QRhiBuffer::Static);
    auto* buf = rhi.newBuffer(type, usage, kSentinelBufferSize);
    buf->setName(name);
    if(!buf->create())
    {
      qWarning() << "Failed to create sentinel disconnect buffer" << name;
      delete buf;
      return nullptr;
    }
    // Zero-fill so disconnected SSBO/UBO reads return predictable zeros
    // rather than uninitialised memory.
    if(type == QRhiBuffer::Dynamic)
      res.updateDynamicBuffer(buf, 0, kSentinelBufferSize, zeros.data());
    else
      res.uploadStaticBuffer(buf, 0, kSentinelBufferSize, zeros.data());
    return buf;
  };

  if(!store.sentinelBuffer)
    store.sentinelBuffer = make(QRhiBuffer::StorageBuffer,
                                "ISF_SentinelDisconnectBuffer_SSBO");
  if(!store.sentinelUniformBuffer)
    store.sentinelUniformBuffer = make(QRhiBuffer::UniformBuffer,
                                       "ISF_SentinelDisconnectBuffer_UBO");
  store.sentinelSize = kSentinelBufferSize;
}

void ensureStorageResources(
    QRhi& rhi, QRhiResourceUpdateBatch& res, const RenderList& renderer,
    const isf::descriptor& /*desc*/, GraphicsStorageResources& store,
    QSize renderSize,
    const std::function<QSize(const GraphicsStorageImage&, QSize)>& imageSize)
{
  // Sentinel disconnect-fallback buffer: only allocate when the node has
  // at least one upstream-bound SSBO or UBO. ensureSentinelBuffer is
  // idempotent, so subsequent calls (per-frame ensure passes) are
  // no-ops once the sentinel exists. Allocating here (rather than
  // lazily inside bindUpstreamBuffers) lets us fold the zero-fill upload
  // into the same resource-update batch as the rest of the storage
  // initialisation, instead of needing a per-call res in the bind path.
  bool needsSentinel = false;
  for(const auto& s : store.ssbos)
    if(s.input_port_index >= 0) { needsSentinel = true; break; }
  if(!needsSentinel)
    for(const auto& u : store.ubos)
      if(u.input_port_index >= 0) { needsSentinel = true; break; }
  if(needsSentinel)
    ensureSentinelBuffer(rhi, res, store);
  // SSBOs
  for(auto& e : store.ssbos)
  {
    // owned==false: buffer comes from upstream, nothing to allocate here.
    // size derived from layout when persistent; otherwise the user sets
    // it externally (typically matching upstream geometry).
    if(!e.owned)
      continue;
    int64_t target_size = e.size > 0 ? e.size : 16;
    if(!e.buffer)
    {
      e.buffer = allocateSsbo(rhi, e.name, e.buffer_usage, target_size);
      // Zero-fill the placeholder. Vulkan does NOT initialise VkBuffer
      // memory; on a fresh RenderList the new placeholder lands on a
      // device-memory page with whatever the previous owner left there.
      // For shader inputs that have no producer in the user's graph
      // (e.g. cluster_light_counts / cluster_light_lists when no
      // clustered-lighting compute pass is wired) this placeholder IS
      // the buffer the shader reads from — and the read returns
      // device-memory garbage (e.g. a huge cluster_light_count value
      // makes openpbr's light loop iterate thousands of slots, each
      // returning garbage indices into scene_lights → wildly different
      // colours per resize). Mirrors the zero-fill in ensureSentinelBuffer.
      if(e.buffer)
        RhiClearBuffer::clearBuffer(
            rhi, res, e.buffer, 0, (quint32)target_size);
    }
    if(e.persistent && !e.prev)
    {
      e.prev = allocateSsbo(rhi, e.name + "_prev", "", target_size);
      if(e.prev)
        RhiClearBuffer::clearBuffer(
            rhi, res, e.prev, 0, (quint32)target_size);
    }
  }

  // Uniform buffers (UBOs sourced from upstream Buffer ports). The upstream's
  // real buffer is swapped in at runtime by bindUpstreamBuffers — but we need
  // a valid placeholder allocated here so the SRB binding slot exists at
  // pipeline-build time. Without it, Vulkan complains about an invalid
  // descriptor for binding N when the shader reads `camera`.
  for(auto& e : store.ubos)
  {
    if(e.buffer)  // already borrowed from upstream, or previously allocated
      continue;
    // Size from the shader's own LAYOUT, not a fixed guess: a block bigger
    // than the placeholder makes every member past the end an out-of-bounds
    // read for the whole time the input stays disconnected. 256 is only the
    // floor (it covers the camera UBO at 240 B); if the upstream provides a
    // larger buffer we replace this at bind time anyway.
    const quint32 placeholderSize
        = (quint32)std::max<int64_t>(e.declared_size, kUboPlaceholderMinSize);
    auto* buf = rhi.newBuffer(
        QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, placeholderSize);
    buf->setName(QByteArray("ISF_UBO_placeholder_") + e.name.c_str());
    if(!buf->create())
    {
      qWarning() << "Failed to create placeholder UBO" << e.name.c_str();
      delete buf;
      continue;
    }
    // Zero-fill the placeholder. Same Vulkan-doesn't-zero-VkBuffers
    // rationale as the SSBO placeholder above.
    RhiClearBuffer::clearBuffer(rhi, res, buf, 0, placeholderSize);
    e.buffer = buf;
    e.owned = true;  // we own this placeholder; bindUpstreamBuffers drops ownership when it swaps.
  }

  // Storage images. Allocator must honor every shape flag the parser
  // captured (is3D / cubemap / is_array) so the bound texture matches the
  // GLSL declaration emitted by isf_emit_image_decl. Cube + array combos
  // are rejected at parse time; this code therefore picks one shape via
  // priority order: cubemap > 3D > array > 2D.
  for(auto& e : store.images)
  {
    if(!e.owned)
      continue;

    QSize sz = renderSize.isValid() ? renderSize : QSize(256, 256);
    // WIDTH / HEIGHT are honoured (shader board U45: an owned graphics
    // storage image was always the render size).
    if(imageSize && (!e.width_expression.empty() || !e.height_expression.empty()))
    {
      const QSize declared = imageSize(e, sz);
      if(declared.width() > 0 && declared.height() > 0)
        sz = declared;
    }
    // Whatever the node's kind: a side past the device's limit fails to
    // allocate, and the shader then has no image at all.
    if(const int maxSize = std::max(1, rhi.resourceLimit(QRhi::TextureSizeMax));
       sz.width() > maxSize || sz.height() > maxSize)
    {
      qWarning() << "Storage image" << e.name.c_str() << ":" << sz
                 << "exceeds the device limit" << maxSize
                 << "; clamped, the shader sees the smaller image";
      sz = sz.boundedTo(QSize(maxSize, maxSize));
    }
    QRhiTexture::Format fmt = parseImageFormat(e.format);
    if(fmt == QRhiTexture::UnknownFormat)
      continue; // parseImageFormat already warned
    QRhiTexture::Flags flags = QRhiTexture::UsedWithLoadStore;
    if(e.is3D)
      flags |= QRhiTexture::ThreeDimensional;
    if(e.cubemap)
      flags |= QRhiTexture::CubeMap;
    if(e.is_array)
      flags |= QRhiTexture::TextureArray;

    // Cubes use the size-only newTexture overload; QRhi infers face_count=6
    // from the CubeMap flag. width must equal height (cube face is square)
    // — we size both axes to the smaller of renderSize for safety.
    if(e.cubemap)
    {
      const int edge = std::min(sz.width(), sz.height());
      sz = QSize(edge, edge);
    }
    const int arrayLayers = std::clamp(
        e.layers > 0 ? e.layers : 4, 1,
        std::max(1, rhi.resourceLimit(QRhi::TextureArraySizeMax)));
    const int depth = std::clamp(
        e.depth > 0 ? e.depth : 16, 1, std::max(1, rhi.resourceLimit(QRhi::TextureSizeMax)));
    if((e.is_array && e.layers > arrayLayers) || (e.is3D && e.depth > depth))
      qWarning() << "Storage image" << e.name.c_str()
                 << (e.is3D ? ": more depth" : ": more layers")
                 << "than the device allows, clamped to"
                 << (e.is3D ? depth : arrayLayers) << "(the shader sees the smaller image)";

    auto make_tex = [&](const char* suffix) -> QRhiTexture* {
      QRhiTexture* t = nullptr;
      if(e.cubemap)
        t = rhi.newTexture(fmt, sz, 1, flags);
      else if(e.is3D)
        t = rhi.newTexture(fmt, sz.width(), sz.height(), depth, 1, flags);
      else if(e.is_array)
        t = rhi.newTextureArray(fmt, arrayLayers, sz, 1, flags);
      else
        t = rhi.newTexture(fmt, sz, 1, flags);
      t->setName(
          QByteArray("ISF_StorageImage_") + e.name.c_str() + suffix);
      if(!t->create())
      {
        qWarning() << "Failed to create storage image" << e.name.c_str() << suffix;
        delete t;
        return nullptr;
      }
      // The shader may read what it has not written: `_prev` in the first frame.
      if(e.persistent || e.access != "write_only")
        zeroTexture(rhi, res, *t);
      return t;
    };

    // A size change (an expression's input, the render size) re-allocates;
    // the caller's pass rebuild binds the new textures.
    if(e.texture && e.texture->pixelSize() != sz)
    {
      e.texture->deleteLater();
      e.texture = nullptr;
      if(e.prev)
        e.prev->deleteLater();
      e.prev = nullptr;
    }
    if(!e.texture)
      e.texture = make_tex("");
    if(e.persistent && !e.prev)
      e.prev = make_tex("_prev");
  }
}

namespace
{
// `append(binding)` for each binding of `store`, in the order the shaders
// declare them.
template <typename Append>
void forEachExtraBinding(const GraphicsStorageResources& store, Append&& append)
{
  struct
  {
    Append& f;
    void append(const QRhiShaderResourceBinding& b) { f(b); }
  } out{append};

  for(const auto& e : store.ssbos)
  {
    if(!e.buffer || e.binding < 0)
      continue;

    const auto stages = e.stages;
    if(stages == QRhiShaderResourceBinding::StageFlags{})
      continue;

    // A borrowed buffer is bound at the range its producer published (U42).
    const auto r = e.owned ? BufferRange{}
                           : bindableRange(e.buffer, e.offset, e.size, e.name.c_str());
    if(r.size > 0)
    {
      if(e.access == "read_only")
        out.append(QRhiShaderResourceBinding::bufferLoad(
            e.binding, stages, e.buffer, r.offset, r.size));
      else if(e.access == "write_only")
        out.append(QRhiShaderResourceBinding::bufferStore(
            e.binding, stages, e.buffer, r.offset, r.size));
      else
        out.append(QRhiShaderResourceBinding::bufferLoadStore(
            e.binding, stages, e.buffer, r.offset, r.size));
    }
    else if(e.access == "read_only")
      out.append(QRhiShaderResourceBinding::bufferLoad(e.binding, stages, e.buffer));
    else if(e.access == "write_only")
      out.append(QRhiShaderResourceBinding::bufferStore(e.binding, stages, e.buffer));
    else
      out.append(QRhiShaderResourceBinding::bufferLoadStore(e.binding, stages, e.buffer));

    if(e.persistent && e.prev && e.prev_binding >= 0)
    {
      out.append(
          QRhiShaderResourceBinding::bufferLoad(e.prev_binding, stages, e.prev));
    }
  }

  for(const auto& e : store.images)
  {
    if(!e.texture || e.binding < 0)
      continue;
    const auto stages = e.stages;
    if(stages == QRhiShaderResourceBinding::StageFlags{})
      continue;

    if(e.access == "read_only")
      out.append(QRhiShaderResourceBinding::imageLoad(e.binding, stages, e.texture, 0));
    else if(e.access == "write_only")
      out.append(QRhiShaderResourceBinding::imageStore(e.binding, stages, e.texture, 0));
    else
      out.append(QRhiShaderResourceBinding::imageLoadStore(e.binding, stages, e.texture, 0));

    if(e.persistent && e.prev && e.prev_binding >= 0)
    {
      out.append(
          QRhiShaderResourceBinding::imageLoad(e.prev_binding, stages, e.prev, 0));
    }
  }

  for(const auto& e : store.ubos)
  {
    if(!e.buffer || e.binding < 0)
      continue;
    const auto stages = e.stages;
    if(stages == QRhiShaderResourceBinding::StageFlags{})
      continue;
    const auto r = e.owned ? BufferRange{}
                           : bindableRange(e.buffer, e.offset, e.size, e.name.c_str(), true);
    if(r.size > 0)
      out.append(QRhiShaderResourceBinding::uniformBuffer(
          e.binding, stages, e.buffer, r.offset, r.size));
    else
      out.append(QRhiShaderResourceBinding::uniformBuffer(e.binding, stages, e.buffer));
  }

}
}

QVarLengthArray<QRhiShaderResourceBinding, 8> buildExtraBindings(
    const GraphicsStorageResources& store)
{
  QVarLengthArray<QRhiShaderResourceBinding, 8> out;
  forEachExtraBinding(store, [&](const QRhiShaderResourceBinding& b) { out.append(b); });
  return out;
}

void appendExtraBindings(
    const GraphicsStorageResources& store,
    ossia::small_vector<QRhiShaderResourceBinding, 4>& out)
{
  forEachExtraBinding(
      store, [&](const QRhiShaderResourceBinding& b) { out.push_back(b); });
}


namespace
{
// Whether `buf` is refused for entry `e` (U42, plan step 3), warning once per
// change of reason.
template <typename Entry>
bool refuses(
    Entry& e, const QRhiBuffer* buf, bool uniform, int64_t offset, int64_t range,
    int64_t declared)
{
  const QString why = blockRefusal(buf, uniform, offset, range, declared);
  if(why.isEmpty())
  {
    e.refused.clear();
    return false;
  }
  if(why != e.refused)
  {
    qWarning().noquote() << "score.gfx:" << QString::fromStdString(e.name) << why;
    e.refused = why;
  }
  return true;
}

// Every handle a storage entry borrows is adopted, and every handle it lets go
// of is dropped only if it was adopted: a drop the entry never took would
// release another consumer's reference.
template <typename Entry>
void letGoOf(QRhi& rhi, Entry& e)
{
  if(e.owned && e.buffer)
    RenderList::releaseResource(rhi, e.buffer);
  else if(e.adopted)
    RenderList::dropAdoptedBuffer(rhi, e.buffer);
  e.adopted = false;
  e.owned = false;
  e.from_port = false;
}

template <typename Entry>
void borrow(QRhi& rhi, Entry& e, QRhiBuffer* buf)
{
  letGoOf(rhi, e);
  RenderList::adoptBuffer(buf);
  e.buffer = buf;
  e.adopted = true;
}

template <typename Entry>
void bindSentinel(QRhi& rhi, Entry& e, QRhiBuffer* sentinel)
{
  letGoOf(rhi, e);
  e.buffer = sentinel;
}

QRhiBuffer* boundBuffer(const QRhiShaderResourceBindings& srb, int binding)
{
  for(auto it = srb.cbeginBindings(); it != srb.cendBindings(); ++it)
  {
    const auto* d = reinterpret_cast<const QRhiShaderResourceBinding::Data*>(&*it);
    if(d->binding != binding)
      continue;
    switch(d->type)
    {
      case QRhiShaderResourceBinding::Type::UniformBuffer:
        return d->u.ubuf.buf;
      case QRhiShaderResourceBinding::Type::BufferLoad:
      case QRhiShaderResourceBinding::Type::BufferStore:
      case QRhiShaderResourceBinding::Type::BufferLoadStore:
        return d->u.sbuf.buf;
      default:
        return nullptr;
    }
  }
  return nullptr;
}

bool syncBinding(QRhiShaderResourceBindings* srb, int binding, QRhiBuffer* buf)
{
  if(!srb || binding < 0 || !buf || boundBuffer(*srb, binding) == buf)
    return false;
  replaceBuffer(*srb, binding, buf);
  return true;
}

// Whether `binding` holds `buf` at `range` in `srb`.
bool bindsRange(
    const QRhiShaderResourceBindings& srb, int binding, const QRhiBuffer* buf,
    BufferRange range)
{
  for(auto it = srb.cbeginBindings(); it != srb.cendBindings(); ++it)
  {
    const auto* d = reinterpret_cast<const QRhiShaderResourceBinding::Data*>(&*it);
    if(d->binding != binding)
      continue;
    switch(d->type)
    {
      case QRhiShaderResourceBinding::Type::UniformBuffer:
        return d->u.ubuf.buf == buf && quint32(d->u.ubuf.offset) == range.offset
               && quint32(d->u.ubuf.maybeSize) == range.size;
      case QRhiShaderResourceBinding::Type::BufferLoad:
      case QRhiShaderResourceBinding::Type::BufferStore:
      case QRhiShaderResourceBinding::Type::BufferLoadStore:
        return d->u.sbuf.buf == buf && quint32(d->u.sbuf.offset) == range.offset
               && quint32(d->u.sbuf.maybeSize) == range.size;
      default:
        return false;
    }
  }
  return false;
}

// The range a borrowed entry is bound at, as the bindings are first built
// with: a producer that publishes more or fewer bytes of the buffer it
// published before changes the range, not the buffer.
template <typename Entry>
BufferRange rangeOf(const Entry& e, bool uniform)
{
  return e.owned ? BufferRange{}
                 : bindableRange(e.buffer, e.offset, e.size, e.name.c_str(), uniform);
}

// A block borrowed from the geometry's auxiliaries whose name the geometry no
// longer publishes (an InjectBuffer unwired, a producer gone): it reads the
// zero-filled sentinel, as a block whose Buffer port is disconnected does,
// instead of the last buffer it was given. Once only: the sentinel stays bound
// until the name is published again. Blocks the port feeds are the port's.
template <typename Entry>
bool stopsBorrowingFromGeometry(QRhi& rhi, Entry& e, QRhiBuffer* sentinel)
{
  if(e.owned || e.from_port || !e.adopted || !sentinel || e.buffer == sentinel)
    return false;
  bindSentinel(rhi, e, sentinel);
  e.offset = 0;
  e.size = 0;
  return true;
}

// As syncBinding, for an entry borrowed from a producer: also when the buffer
// is the one bound and its published range is another.
template <typename Entry>
bool syncBorrowedBinding(QRhiShaderResourceBindings* srb, const Entry& e, bool uniform)
{
  if(!srb || e.binding < 0 || !e.buffer)
    return false;
  const auto range = rangeOf(e, uniform);
  if(bindsRange(*srb, e.binding, e.buffer, range))
    return false;
  replaceBuffer(*srb, e.binding, e.buffer, range);
  return true;
}
}

void GraphicsStorageResources::release(RenderList& renderer)
{
  for(auto& s : ssbos)
  {
    if(s.owned)
    {
      renderer.releaseBuffer(s.buffer);
      renderer.releaseBuffer(s.prev);
    }
    else if(s.adopted)
      RenderList::dropAdoptedBuffer(*renderer.state.rhi, s.buffer);
    s.adopted = false;
    s.buffer = nullptr;
    s.prev = nullptr;
  }
  ssbos.clear();

  for(auto& i : images)
  {
    if(i.owned)
    {
      if(i.texture) i.texture->deleteLater();
      if(i.prev) i.prev->deleteLater();
    }
    i.texture = nullptr;
    i.prev = nullptr;
  }
  images.clear();

  for(auto& u : ubos)
  {
    if(u.owned && u.buffer)
      u.buffer->deleteLater();
    else if(u.adopted)
      RenderList::dropAdoptedBuffer(*renderer.state.rhi, u.buffer);
    u.adopted = false;
    u.buffer = nullptr;
  }
  ubos.clear();

  if(sentinelBuffer)
  {
    sentinelBuffer->deleteLater();
    sentinelBuffer = nullptr;
  }
  if(sentinelUniformBuffer)
  {
    sentinelUniformBuffer->deleteLater();
    sentinelUniformBuffer = nullptr;
  }
  sentinelSize = 0;

  indirectDrawBuffer = nullptr;
  indirectDrawSsboIndex = -1;
  nextBinding = -1;
}

bool resizeCountedStorage(
    QRhi& rhi, QRhiResourceUpdateBatch& res, const std::vector<Port*>& inputPorts,
    const isf::descriptor& desc, GraphicsStorageResources& store)
{
  bool resized = false;
  for(auto& e : store.ssbos)
  {
    if(e.size_port_index < 0 || e.size_port_index >= (int)inputPorts.size() || !e.owned)
      continue;
    const Port* port = inputPorts[e.size_port_index];
    if(!port || !port->value || port->type != Types::Int)
      continue;
    const int count = std::max(1, *static_cast<const int*>(port->value));
    if(count == e.count)
      continue;
    const int64_t size
        = std::max<int64_t>(16, calculateStorageBufferSize(e.layout, count, desc));
    if(size > std::numeric_limits<quint32>::max())
    {
      qWarning() << "ISF storage" << e.name.c_str() << ":" << count
                 << "elements do not fit in a buffer; keeping" << e.count;
      continue;
    }
    e.count = count;
    if(size == e.size)
      continue;
    e.size = size;
    for(QRhiBuffer* b : {e.buffer, e.prev})
    {
      if(!b)
        continue;
      b->setSize(quint32(size));
      if(b->create())
        RhiClearBuffer::clearBuffer(rhi, res, b, 0, quint32(size));
      else
        qWarning() << "ISF storage" << e.name.c_str() << ": could not allocate"
                   << size << "bytes";
    }
    resized = true;
  }
  return resized;
}

void bindUpstreamBuffers(
    RenderList& renderer, const std::vector<Port*>& inputPorts,
    GraphicsStorageResources& store,
    QRhiShaderResourceBindings* srb)
{
  QRhi& rhi = *renderer.state.rhi;

  // Upstream renderers (halp-based nodes like ExtractBuffer2, RenderedCSFNode,
  // ScenePreprocessorNode aux extractors, ...) publish their output buffer via
  // the virtual NodeRenderer::bufferForOutput() — never by writing
  // Port::value. RenderList::bufferForInput(edge) is the right lookup: it
  // resolves the source node's renderer and calls bufferForOutput on it.
  auto fetchUpstreamView = [&](Port* port) -> BufferView {
    for(Edge* edge : port->edges)
    {
      if(!edge || !edge->source)
        continue;
      if(edge->source->type != Types::Buffer)
        continue;
      if(auto view = renderer.bufferForInput(*edge); view.handle)
        return view;
    }
    return {};
  };
  // For each SSBO that has an input_port_index and is either read-only or an
  // indirect-draw buffer, try to fetch the buffer from the upstream port.
  for(auto& e : store.ssbos)
  {
    if(e.input_port_index < 0)
      continue;
    if(e.input_port_index >= (int)inputPorts.size())
      continue;

    Port* port = inputPorts[e.input_port_index];
    if(!port)
      continue;

    // Only ports of Type::Buffer carry SSBO pointers.
    if(port->type != Types::Buffer)
      continue;

    auto view = fetchUpstreamView(port);
    if(view.handle
       && refuses(e, view.handle, false, view.byte_offset, view.byte_size, 0))
      view = {};
    if(auto* buf = view.handle)
    {
      if(buf == e.buffer && (int64_t)view.byte_offset == e.offset)
      {
        // A size of 0 is taken too: it means to the end of the buffer, so a
        // producer that goes from a range to the whole buffer is followed.
        if(!e.owned && e.from_port)
          e.size = view.byte_size;
        syncBorrowedBinding(srb, e, false);
        continue;
      }

      if(!e.owned || e.access == "read_only")
      {
        borrow(rhi, e, buf);
        e.from_port = true;
        e.size = view.byte_size;
        e.offset = view.byte_offset;
        if(srb && e.binding >= 0)
          replaceBuffer(
              *srb, e.binding, buf,
              bindableRange(buf, e.offset, e.size, e.name.c_str()));
      }
    }
    else if(
        !e.owned && store.sentinelBuffer && (!port->edges.empty() || e.from_port))
    {
      // Disconnect: we were borrowing an upstream buffer (!e.owned), the
      // user had wired the port (port->edges non-empty), and the upstream
      // is now gone (fetchUpstream returned nullptr). The prior upstream's
      // QRhiBuffer was deleteLater'd when its node tore down, so the SRB
      // binding now points at a dangling pointer. Adopt the sentinel
      // zero-buffer so reads return zeros and the descriptor remains
      // valid (Vulkan validation requires a live resource at every
      // binding slot). Stays !owned — sentinel lifetime is owned by
      // GraphicsStorageResources::release().
      //
      // The port->edges.empty() guard is critical for entries that are
      // bound from the upstream geometry's auxiliary_buffers list (the
      // pattern ScenePreprocessor uses for scene_lights / world_transforms
      // / per_draws / scene_materials / scene_counts / scene_light_indices
      // / camera UBO / env UBO into flattened-scene shaders). Those have
      // input_port_index >= 0 but no port edges — bindUpstreamBuffersFrom-
      // Geometry restores the binding immediately after this function.
      // Without the guard the sentinel clobbers them and leaves their
      // state wrong for the frames that follow.
      if(e.buffer != store.sentinelBuffer)
      {
        bindSentinel(rhi, e, store.sentinelBuffer);
        e.offset = 0;
        if(srb && e.binding >= 0)
          replaceBuffer(*srb, e.binding, store.sentinelBuffer, BufferRange{});
      }
      else
        syncBinding(srb, e.binding, e.buffer);
    }
  }

  // UBOs: borrow the upstream buffer when one is published on the Buffer port.
  // If the SRB is provided, patch its binding to point at the new buffer so
  // the draw call binds the right descriptor. A per-frame "placeholder" UBO
  // was allocated in ensureStorageResources so the binding slot exists even
  // when no upstream is connected.
  bool ubo_srb_changed = false;
  for(auto& e : store.ubos)
  {
    if(e.input_port_index < 0)
      continue;
    if(e.input_port_index >= (int)inputPorts.size())
      continue;
    Port* port = inputPorts[e.input_port_index];
    if(!port || port->type != Types::Buffer)
      continue;
    const auto view = fetchUpstreamView(port);
    QRhiBuffer* found = view.handle;

    // A uniform_input descriptor is VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, so the buffer
    // behind it must carry UniformBuffer usage. An upstream publishing a storage
    // buffer is a graph the user can build, but binding it here writes a descriptor
    // vkUpdateDescriptorSets rejects with
    // VUID-VkWriteDescriptorSet-descriptorType-00330. Keep the zero-filled
    // placeholder instead of handing the backend an invalid descriptor.
    if(found
       && refuses(e, found, true, view.byte_offset, view.byte_size, e.min_size))
      found = nullptr;

    if(found == e.buffer && (int64_t)view.byte_offset == e.offset)
    {
      // As for the storage blocks: 0, to the end of the buffer, is taken too.
      if(found && !e.owned && e.from_port)
        e.size = view.byte_size;
      if(found && syncBorrowedBinding(srb, e, true))
        ubo_srb_changed = true;
      continue;
    }

    if(found)
    {
      // An upstream is now providing a different buffer than what's currently
      // bound. Drop any placeholder we owned and retarget the binding.
      borrow(rhi, e, found);
      e.from_port = true;
      e.offset = view.byte_offset;
      e.size = view.byte_size;

      if(srb && e.binding >= 0)
      {
        replaceBuffer(
            *srb, e.binding, found,
            bindableRange(found, e.offset, e.size, e.name.c_str(), true));
        ubo_srb_changed = true;
      }
    }
    else if(
        !e.owned && store.sentinelUniformBuffer
        && (!port->edges.empty() || e.from_port))
    {
      // Disconnect path mirroring the SSBO loop above: the upstream UBO
      // went away (e.g. its producer node was deleted), and we were
      // borrowing its buffer. Bind the sentinel so the SRB descriptor
      // stays valid; reads return predictable zeros.
      //
      // The port->edges.empty() guard mirrors the SSBO branch above:
      // entries bound via the geometry name-match path (the camera UBO
      // and env UBO from ScenePreprocessor) have no port edges; the
      // sentinel must not fire for them — bindUpstreamBuffersFrom-
      // Geometry restores them immediately after this function returns.
      if(e.buffer != store.sentinelUniformBuffer)
      {
        bindSentinel(rhi, e, store.sentinelUniformBuffer);
        e.offset = 0;
        if(srb && e.binding >= 0)
        {
          replaceBuffer(*srb, e.binding, store.sentinelUniformBuffer, BufferRange{});
          ubo_srb_changed = true;
        }
      }
      else if(syncBinding(srb, e.binding, e.buffer))
        ubo_srb_changed = true;
    }
  }
  // No trailing srb->create() — replaceBuffer() uses the
  // updateResources() fast path, which already rebuilds the backend
  // descriptor set. Re-creating here would tear down the pool slot
  // we just refreshed.
  (void)ubo_srb_changed;
}

// The bindings may be those of a pass that copies an output to its consumer,
// which samples a texture where the shader has its storage image.
static void replaceStorageImage(
    QRhiShaderResourceBindings& srb, int binding, QRhiTexture* texture)
{
  const auto isImage = [&](const QRhiShaderResourceBinding& b) {
    const auto& d = *reinterpret_cast<const QRhiShaderResourceBinding::Data*>(&b);
    return d.binding == binding
           && (d.type == QRhiShaderResourceBinding::ImageLoad
               || d.type == QRhiShaderResourceBinding::ImageStore
               || d.type == QRhiShaderResourceBinding::ImageLoadStore);
  };
  if(std::any_of(srb.cbeginBindings(), srb.cendBindings(), isImage))
    replaceTexture(srb, binding, texture);
}

void bindUpstreamImagesFromGeometry(
    GraphicsStorageResources& store, const ossia::geometry& geometry,
    QRhiShaderResourceBindings* srb)
{
  // Symmetric to bindUpstreamBuffers' read-only SSBO branch, but for
  // storage images. When a downstream csf_image_input is read_only and the
  // upstream geometry publishes a storage image with the same name on its
  // auxiliary_textures list (e.g. an upstream CSF or RawRaster wrote to it
  // via csf_image_input ACCESS:write_only / read_write), swap our
  // texture pointer to the upstream's published handle and free the
  // auto-allocated placeholder.
  for(auto& e : store.images)
  {
    // Only read_only entries can adopt an upstream texture. write_only and
    // read_write own their textures (the CSF / RawRaster IS the producer).
    if(e.access != "read_only")
      continue;
    if(e.binding < 0)
      continue;

    const auto* aux = geometry.find_auxiliary_texture(e.name);
    if(!aux)
      continue; // No upstream publishing this name — keep placeholder.
    auto* upstream_tex = static_cast<QRhiTexture*>(aux->native_handle);
    if(!upstream_tex)
      continue;

    // Swap the underlying texture pointer when it actually changed —
    // first time the upstream connects, or whenever the producer
    // reallocates (resize, format change, …). Drop the auto-allocated
    // placeholder we owned, adopt the upstream handle. Mark non-owned
    // so later release() / persistent swap don't touch the upstream's
    // lifetime.
    if(upstream_tex != e.texture)
    {
      if(e.owned && e.texture)
        e.texture->deleteLater();
      e.owned = false;
      e.texture = upstream_tex;
    }

    // Patch the SRB unconditionally when provided. Lets a multi-pass /
    // multi-SRB caller invoke this helper once per SRB without
    // re-running the upstream lookup (the early-out above guarantees
    // idempotence). Pairs with the m_passes-per-pass loop in
    // RenderedRawRasterPipelineNode::update.
    if(srb)
      replaceStorageImage(*srb, e.binding, e.texture);
  }
}

bool forgetUpstreamImages(
    GraphicsStorageResources& store, const ossia::geometry* geometry) noexcept
{
  bool forgot = false;
  for(auto& e : store.images)
  {
    // Only what bindUpstreamImagesFromGeometry adopted.
    if(e.owned || !e.texture || e.access != "read_only")
      continue;
    if(geometry)
      if(const auto* aux = geometry->find_auxiliary_texture(e.name);
         aux && aux->native_handle)
        continue;
    e.texture = nullptr;
    e.owned = true;
    forgot = true;
  }
  return forgot;
}

void bindUpstreamBuffersFromGeometry(
    QRhi& rhi, QRhiResourceUpdateBatch& res,
    GraphicsStorageResources& store, const ossia::geometry& geometry,
    QRhiShaderResourceBindings* srb)
{
  // SSBO/UBO sibling of bindUpstreamImagesFromGeometry. An INPUTS-declared
  // storage_input / uniform_input may carry its upstream buffer either through a
  // dedicated Buffer port edge, handled by bindUpstreamBuffers, or name-matched
  // against the upstream geometry's auxiliary_buffers -- the pattern
  // ScenePreprocessor uses to publish scene_lights, world_transforms, per_draws,
  // scene_materials, scene_counts, camera and env into a flattened-scene shader.
  //
  // `geometry` is a single ossia::geometry: the caller unwraps from
  // geometry.meshes->meshes[0], same convention as bindUpstreamImagesFromGeometry.
  const auto& mesh = geometry;

  // Look up the GPU/CPU buffer behind a named aux on the geometry.
  // Returns {handle, byte_size, owned?} — owned means we just allocated +
  // uploaded a CPU buffer (caller must release the prior owned handle).
  struct ResolvedBuffer
  {
    QRhiBuffer* handle{};
    int64_t byte_size{0};
    bool owned{false};
    int64_t byte_offset{0}; //!< Of the published range in `handle` (U42).
  };
  // `refuse(handle, offset, size)` says whether the consumer refuses a
  // producer's buffer (U42): checked before a CPU upload, which is made with
  // the right usage and so is never refused.
  auto resolve_aux = [&](const std::string& name, bool is_uniform,
                         const auto& refuse) -> ResolvedBuffer {
    auto* geo_aux = mesh.find_auxiliary(name);
    if(!geo_aux || geo_aux->buffer < 0
       || geo_aux->buffer >= (int)mesh.buffers.size())
      return {};
    const auto& geo_buf = mesh.buffers[geo_aux->buffer];
    if(auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&geo_buf.data))
    {
      if(!gpu->handle)
        return {};
      auto* handle = static_cast<QRhiBuffer*>(gpu->handle);
      if(refuse(handle, geo_aux->byte_offset, geo_aux->byte_size))
        return {};
      // A size of 0 is the rest of the buffer from the published offset.
      return {handle,
              geo_aux->byte_size > 0
                  ? geo_aux->byte_size
                  : std::max<int64_t>(0, gpu->byte_size - geo_aux->byte_offset),
              false, geo_aux->byte_offset};
    }
    else if(auto* cpu = ossia::get_if<ossia::geometry::cpu_buffer>(&geo_buf.data))
    {
      // The published range is what gets uploaded (U42: it was uploaded from
      // the first byte whatever the offset).
      const int64_t off = std::max<int64_t>(0, geo_aux->byte_offset);
      if(!cpu->raw_data || cpu->byte_size <= off)
        return {};
      const int64_t sz = geo_aux->byte_size > 0
                             ? std::min<int64_t>(geo_aux->byte_size, cpu->byte_size - off)
                             : cpu->byte_size - off;
      const auto usage
          = is_uniform ? QRhiBuffer::UniformBuffer : QRhiBuffer::StorageBuffer;
      const auto type = bufferTypeFor(usage);
      auto* buf = rhi.newBuffer(type, usage, sz);
      buf->setName(QByteArray("ISF_aux_geom_") + name.c_str());
      if(!buf->create())
      {
        delete buf;
        return {};
      }
      const auto* src = static_cast<const char*>(cpu->raw_data.get()) + off;
      if(type == QRhiBuffer::Dynamic)
        res.updateDynamicBuffer(buf, 0, (quint32)sz, src);
      else
        res.uploadStaticBuffer(buf, 0, sz, src);
      return {buf, sz, true};
    }
    return {};
  };

  for(auto& e : store.ssbos)
  {
    if(e.binding < 0)
      continue;
    // Indirect-draw SSBOs carry no shader binding; handled elsewhere.
    if(!e.buffer_usage.empty())
      continue;
    auto resolved = resolve_aux(
        e.name, /*is_uniform=*/false,
        [&](const QRhiBuffer* b, int64_t off, int64_t sz) {
      return refuses(e, b, false, off, sz, 0);
    });
    if(!resolved.handle)
    {
      // Read-only blocks only: the sentinel is shared, a block that writes
      // into it would hand its data to every other disconnected block.
      if(e.access == "read_only" && stopsBorrowingFromGeometry(rhi, e, store.sentinelBuffer))
      {
        if(srb && e.binding >= 0)
          replaceBuffer(*srb, e.binding, e.buffer, BufferRange{});
      }
      else if(!e.owned && !e.from_port && e.buffer == store.sentinelBuffer)
        syncBinding(srb, e.binding, e.buffer);
      continue;
    }
    if(resolved.handle == e.buffer && resolved.byte_offset == e.offset)
    {
      // The same buffer, published with another extent: the Scene
      // Preprocessor's per_draws when a draw comes or goes within its
      // capacity. The block's range is that extent, unless the Buffer port
      // feeds the block: the port's extent wins, else each frame would
      // switch the range between the two and patch every SRB twice.
      if(!e.owned && !e.from_port)
        e.size = resolved.byte_size;
      syncBorrowedBinding(srb, e, false);
      continue;
    }
    if(resolved.owned)
    {
      letGoOf(rhi, e);
      e.buffer = resolved.handle;
      e.owned = true;
    }
    else
      borrow(rhi, e, resolved.handle);
    e.size = resolved.byte_size;
    e.offset = resolved.byte_offset;
    if(srb)
      replaceBuffer(
          *srb, e.binding, e.buffer,
          bindableRange(e.buffer, e.offset, e.size, e.name.c_str()));
  }

  for(auto& e : store.ubos)
  {
    if(e.binding < 0)
      continue;
    auto resolved = resolve_aux(
        e.name, /*is_uniform=*/true,
        [&](const QRhiBuffer* b, int64_t off, int64_t sz) {
      return refuses(e, b, true, off, sz, e.min_size);
    });
    if(!resolved.handle)
    {
      if(stopsBorrowingFromGeometry(rhi, e, store.sentinelUniformBuffer))
      {
        if(srb && e.binding >= 0)
          replaceBuffer(*srb, e.binding, e.buffer, BufferRange{});
      }
      else if(!e.owned && !e.from_port && e.buffer == store.sentinelUniformBuffer)
        syncBinding(srb, e.binding, e.buffer);
      continue;
    }
    if(resolved.handle == e.buffer && resolved.byte_offset == e.offset)
    {
      // As for the storage blocks: the Buffer port's extent wins.
      if(!e.owned && !e.from_port)
        e.size = resolved.byte_size;
      syncBorrowedBinding(srb, e, true);
      continue;
    }
    if(resolved.owned)
    {
      letGoOf(rhi, e);
      e.buffer = resolved.handle;
      e.owned = true;
    }
    else
      borrow(rhi, e, resolved.handle);
    e.size = resolved.byte_size;
    e.offset = resolved.byte_offset;
    if(srb)
      replaceBuffer(
          *srb, e.binding, e.buffer,
          bindableRange(e.buffer, e.offset, e.size, e.name.c_str(), true));
  }
}

void swapPersistentSSBOsState(GraphicsStorageResources& store)
{
  for(auto& e : store.ssbos)
    // A buffer borrowed from a producer is no half of a pair of this node's.
    if(e.persistent && e.owned && e.buffer && e.prev)
      std::swap(e.buffer, e.prev);
  for(auto& e : store.images)
    if(e.persistent && e.texture && e.prev)
      std::swap(e.texture, e.prev);
}

void reapplyStorageBindings(
    const GraphicsStorageResources& store, QRhiShaderResourceBindings& srb)
{
  for(const auto& e : store.ssbos)
  {
    if(!e.persistent || !e.buffer || !e.prev)
      continue;
    replaceBuffer(srb, e.binding, e.buffer);
    replaceBuffer(srb, e.prev_binding, e.prev);
  }
  for(const auto& e : store.images)
  {
    if(!e.persistent || !e.texture || !e.prev)
      continue;
    replaceStorageImage(srb, e.binding, e.texture);
    replaceStorageImage(srb, e.prev_binding, e.prev);
  }
  // No trailing srb.create() — the replace*() helpers use updateResources()
  // which already refreshes the backend descriptor state. A create() here
  // would re-allocate the descriptor set pool slot and defeat the
  // fast-path swap (QRhi's updateResources).
}

void swapPersistentSSBOs(
    GraphicsStorageResources& store, QRhiShaderResourceBindings& srb)
{
  swapPersistentSSBOsState(store);
  reapplyStorageBindings(store, srb);
}

}
