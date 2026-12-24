#include <Gfx/Graph/RawPipelineAuxBuffers.hpp>

#include <Gfx/Graph/CameraMath.hpp>
#include <Gfx/Graph/CommonUBOs.hpp>
#include <Gfx/Graph/RhiClearBuffer.hpp>
#include <Gfx/Graph/SSBO.hpp>
#include <Gfx/Graph/SceneGPUState.hpp>

#include <ossia/detail/hash.hpp>
#include <ossia/detail/math.hpp>

#include <QDebug>

#include <algorithm>
#include <limits>
#include <vector>

namespace score::gfx
{
// Diagnostic escape hatch, mirroring SCORE_GFX_NO_GPU_INDIRECT: set
// SCORE_GFX_NO_AUX_PLACEHOLDER_ZERO=1 to leave an unbound AUXILIARY placeholder
// created and never written. It exists so the resulting crash can be A/B'd on
// the machine that reproduces it without a second build; nothing in score sets
// it.
static bool auxPlaceholderZeroFillDisabled() noexcept
{
  static const bool off
      = qEnvironmentVariableIntValue("SCORE_GFX_NO_AUX_PLACEHOLDER_ZERO") > 0;
  return off;
}

// The extent a producer publishes in its GPU buffer: a size of 0 is the rest
// of the buffer from the published offset.
static int64_t publishedExtent(
    const ossia::geometry::auxiliary_buffer& geo_aux,
    const ossia::geometry::gpu_buffer& gpu) noexcept
{
  return geo_aux.byte_size > 0
             ? geo_aux.byte_size
             : std::max<int64_t>(0, gpu.byte_size - geo_aux.byte_offset);
}

// The buffer `aux` borrows, published again at `geo_aux`'s range, of
// `published` bytes. Returns true when the passes have to be rebuilt; a range
// the SRBs only have to bind is appended to `rangeChanged`.
static bool followBorrowedRange(
    QRhi& rhi, RawPipelineAuxBuffer& aux, int auxIndex,
    const ossia::geometry::auxiliary_buffer& geo_aux, int64_t published,
    bool sizeFeedsOutputs, std::vector<int>& rangeChanged)
{
  if(aux.offset == geo_aux.byte_offset && aux.size == published)
    return false;
  if(refusesAux(aux, aux.buffer, geo_aux.byte_offset, geo_aux.byte_size))
  {
    // Stop borrowing it: the binding pass re-creates the placeholder for a
    // null buffer.
    RenderList::dropAdoptedBuffer(rhi, aux.buffer);
    aux.buffer = nullptr;
    aux.offset = 0;
    aux.cpu_source = nullptr;
    return true;
  }
  if(aux.offset != geo_aux.byte_offset)
  {
    // The same buffer, a new range: rebind it (U42).
    aux.offset = geo_aux.byte_offset;
    aux.size = published;
    return true;
  }
  // The same buffer, more or less of it: the block's range is the published
  // extent, in every SRB that holds it, and $BYTESIZE_ / $COUNT_ follow it.
  aux.size = published;
  if(sizeFeedsOutputs)
    return true;
  if(aux.binding >= 0)
    rangeChanged.push_back(auxIndex);
  return false;
}

// The buffer an entry is given for `sz` bytes its geometry carries on the CPU,
// of the kind the shader declares, with the bytes in it. A uniform buffer
// binding has to cover the block the stages declare: published short, the
// block is completed with zeros. nullptr when the device refuses the buffer.
static QRhiBuffer* uploadCpuAuxiliary(
    QRhi& rhi, QRhiResourceUpdateBatch& res, const RawPipelineAuxBuffer& aux,
    QRhiBuffer* reuse, const char* src, int64_t sz)
{
  // Usage flag must match the aux kind — binding a StorageBuffer-only buffer
  // as a uniform block (or vice versa) is rejected by the Vulkan validation
  // layer.
  const auto usage = aux.is_uniform ? QRhiBuffer::UniformBuffer : QRhiBuffer::StorageBuffer;
  const auto type = bufferTypeFor(usage);
  const int64_t whole = aux.is_uniform ? std::max(sz, aux.min_size) : sz;
  auto* buf = reuse;
  if(!buf)
  {
    buf = rhi.newBuffer(type, usage, whole);
    buf->setName(QByteArray("RRP_aux_") + aux.name.c_str());
    if(!buf->create())
    {
      qWarning() << "RawRaster: could not create the auxiliary buffer for"
                 << aux.name.c_str();
      delete buf;
      return nullptr;
    }
    if(whole > sz)
      RhiClearBuffer::clearBuffer(rhi, res, buf, 0, (quint32)whole);
  }
  // uploadStaticBuffer is only defined for non-Dynamic buffers, and a uniform
  // block is Dynamic everywhere -- see bufferTypeFor.
  if(type == QRhiBuffer::Dynamic)
    res.updateDynamicBuffer(buf, 0, (quint32)sz, src);
  else
    res.uploadStaticBuffer(buf, 0, sz, src);
  return buf;
}

// A placeholder for an AUXILIARY buffer nothing publishes, so the SRB stays
// valid. Sized from the LAYOUT (declared_size), rounded up to the 4 bytes
// RhiClearBuffer (vkCmdFillBuffer) needs.
//
// Zero-filled because Vulkan does not initialise VkBuffer memory, and shaders
// read these as sentinels: classic_pbr_openpbr gates its clustered-lighting and
// volumetric paths on `cluster_config.cluster_x == 0u`, then indexes
// cluster_light_counts / cluster_light_lists / vol_integrated with an id
// derived from that grid, so recycled memory there turns a 16-byte placeholder
// into a multi-gigabyte out-of-bounds read (same as the INPUTS-side
// placeholders in IsfBindingsBuilder::ensureStorageResources).
//
// The `camera` block is the exception: a shader reads it as a transform, and an
// all-zero viewProjection collapses every vertex to the origin, so it is seeded
// with identities, and with the render size shaders divide gl_FragCoord by.
void RawPipelineAuxBuffers::createPlaceholder(
    QRhi& rhi, QRhiResourceUpdateBatch& res, RawPipelineAuxBuffer& aux, QSize renderSize)
{
  const auto usage = aux.is_uniform ? QRhiBuffer::UniformBuffer : QRhiBuffer::StorageBuffer;
  const int64_t size
      = (std::max<int64_t>(aux.declared_size, aux.is_uniform ? 256 : 16) + 3) & ~int64_t(3);
  auto* dummy = rhi.newBuffer(bufferTypeFor(usage), usage, size);
  dummy->setName(aux.is_uniform ? "RRP_ubo_dummy" : "RRP_aux_dummy");
  aux.owned = true;
  aux.cpu_source = nullptr;
  // The entry stays without a buffer: an uncreated one is nothing to bind.
  if(!dummy->create())
  {
    qWarning() << "RawRaster: could not create the placeholder buffer for"
               << aux.name.c_str();
    delete dummy;
    return;
  }
  aux.buffer = dummy;
  aux.size = size;

  if(!auxPlaceholderZeroFillDisabled())
    RhiClearBuffer::clearBuffer(rhi, res, dummy, 0, (quint32)size);

  if(aux.name == "camera" && aux.is_uniform)
  {
    const int slots = (int)(size / (int64_t)sizeof(CameraUBOData));
    if(slots <= 0)
      return;
    std::vector<CameraUBOData> seed(slots);
    for(auto& c : seed)
      for(int i = 0; i < 4; i++)
      {
        c.view[i * 5] = 1.f;
        c.projection[i * 5] = 1.f;
        c.viewProjection[i * 5] = 1.f;
      }
    for(auto& c : seed)
    {
      c.renderSize[0] = float(renderSize.width());
      c.renderSize[1] = float(renderSize.height());
    }
    res.updateDynamicBuffer(dummy, 0, slots * (int)sizeof(CameraUBOData), seed.data());
  }
}

void RawPipelineAuxBuffers::init(
    const isf::descriptor& desc, QRhi& rhi, QRhiResourceUpdateBatch& res,
    const ossia::geometry_spec& geometry, const SizeResolver& resolveSize,
    int64_t maxStorageBufferSize)
{
  unallocated = false;
  // Resolve a buffer for `ssbo` by looking up its name in the first
  // incoming geometry's auxiliary_buffer list. Used for the scene-aware
  // wiring where the upstream ScenePreprocessor publishes scene_lights /
  // scene_materials / per_draws as named aux buffers travelling with the
  // geometry edge.
  auto try_bind_from_geometry = [&](RawPipelineAuxBuffer& ssbo) {
    if(!geometry.meshes || geometry.meshes->meshes.empty())
      return;
    const auto& mesh = geometry.meshes->meshes[0];
    auto* geo_aux = mesh.find_auxiliary(ssbo.name);
    if(!geo_aux || geo_aux->buffer < 0
       || geo_aux->buffer >= (int)mesh.buffers.size())
      return;
    const auto& geo_buf = mesh.buffers[geo_aux->buffer];
    if(auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&geo_buf.data))
    {
      if(!gpu->handle
         || refusesAux(
             ssbo, static_cast<QRhiBuffer*>(gpu->handle), geo_aux->byte_offset,
             geo_aux->byte_size))
        return;
      ssbo.buffer = static_cast<QRhiBuffer*>(gpu->handle);
      // Borrowed, so take the reference update() and the teardown both
      // assume: releaseState() drops one for every non-owned slot.
      RenderList::adoptBuffer(ssbo.buffer);
      // As follow(): 0 is the rest of the buffer, so the first frame does not
      // see a change.
      ssbo.size = publishedExtent(*geo_aux, *gpu);
      ssbo.offset = geo_aux->byte_offset;
      ssbo.owned = false;
    }
    else if(auto* cpu = ossia::get_if<ossia::geometry::cpu_buffer>(&geo_buf.data))
    {
      // The published range is what gets uploaded (U42).
      const int64_t off = std::max<int64_t>(0, geo_aux->byte_offset);
      if(!cpu->raw_data || cpu->byte_size <= off)
        return;
      int64_t sz = geo_aux->byte_size > 0
                       ? std::min<int64_t>(geo_aux->byte_size, cpu->byte_size - off)
                       : cpu->byte_size - off;
      const auto* src = static_cast<const char*>(cpu->raw_data.get()) + off;
      auto* buf = uploadCpuAuxiliary(rhi, res, ssbo, nullptr, src, sz);
      if(!buf)
        return;
      ssbo.buffer = buf;
      ssbo.size = buf->size();
      ssbo.offset = 0;
      ssbo.owned = true;
      ssbo.cpu_source = src;
      ssbo.cpu_size = sz;
      ssbo.cpu_hash = ossia::hash_bytes(src, std::size_t(sz));
    }
  };

  // Compute the byte size required by a LAYOUT. Used when we need to
  // own the buffer (persistent aux). Flexible array members use `size`
  // as the element count (falls back to 1 if unspecified).
  auto aux_owned_size = [&](const isf::geometry_input::auxiliary_request& aux) -> int64_t {
    int64_t total = 0;
    int64_t arr_elem_bytes = 0;
    for(const auto& f : aux.layout)
    {
      auto bracket = f.type.find('[');
      std::string base = (bracket == std::string::npos) ? f.type : f.type.substr(0, bracket);
      int64_t sz = 0;
      if(base == "float" || base == "int" || base == "uint") sz = 4;
      else if(base == "vec2" || base == "ivec2" || base == "uvec2") sz = 8;
      else if(base == "vec3" || base == "ivec3" || base == "uvec3") sz = 16; // std430 pads
      else if(base == "vec4" || base == "ivec4" || base == "uvec4") sz = 16;
      else if(base == "mat4") sz = 64;
      else if(base == "mat3") sz = 48;
      else sz = 16; // conservative default for unknown types / structs
      if(bracket != std::string::npos)
      {
        // Flexible array (`name[]`) — size comes from SIZE expression.
        arr_elem_bytes = sz;
      }
      else
      {
        total += sz;
      }
    }
    int64_t count = 1;
    if(!aux.size.empty())
    {
      // A SIZE naming no input, or failing to parse, keeps 1024 elements.
      count = resolveSize(aux.size, 1024);
    }
    else if(arr_elem_bytes > 0)
    {
      qWarning() << "RenderedRawRasterPipelineNode: aux SSBO has element size but no count;"
                    " falling back to 1024.";
      count = 1024;
    }
    // The table above takes any type it does not know, a struct of TYPES
    // among them, for 16 bytes: the size the block really has is the floor.
    return std::max<int64_t>(
        total + arr_elem_bytes * count,
        score::gfx::calculateStorageBufferSize(aux.layout, (int)count, desc));
  };

  // aux_declared_size is the byte size the shader's own LAYOUT implies, so an
  // unresolved aux still gets a placeholder covering every member it reads.
  auto aux_declared_size
      = [&](const isf::geometry_input::auxiliary_request& aux) -> int64_t {
    int64_t count = 0;
    if(!aux.is_uniform && !aux.size.empty())
    {
      count = resolveSize(aux.size, 1024);
    }
    return aux.is_uniform
               ? score::gfx::calculateUniformBlockSize(aux.layout, (int)count, desc)
               : score::gfx::calculateStorageBufferSize(aux.layout, (int)count, desc);
  };

  for(const auto& aux : desc.auxiliary)
  {
    RawPipelineAuxBuffer ssbo;
    ssbo.name = aux.name;
    ssbo.access = aux.access;
    if(desc.mode == isf::descriptor::RawRaster)
      ssbo.visibility = aux.visibility;
    ssbo.persistent = aux.persistent && !aux.is_uniform;
    ssbo.is_uniform = aux.is_uniform;
    ssbo.declared_size = aux_declared_size(aux);
    if(aux.is_uniform)
      ssbo.min_size = score::gfx::minimumUniformBlockSize(aux.layout, desc);

    if(ssbo.persistent)
    {
      // SIZE is the shader's, and can ask for anything: what the device
      // binds, and what a QRhi buffer size counts, bound it.
      const int64_t wanted = std::max<int64_t>(16, aux_owned_size(aux));
      const int64_t most = std::max<int64_t>(
          16, std::min<int64_t>(
                  maxStorageBufferSize, std::numeric_limits<quint32>::max())
                  & ~int64_t(3));
      // Both halves or none. Cleared once both exist: the batch must not name
      // a buffer that is given up because the other one was refused.
      const auto allocatePair = [&](quint32 bytes) {
        const auto make = [&](const char* suffix) -> QRhiBuffer* {
          auto* b
              = rhi.newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer, bytes);
          b->setName(QByteArray("RRP_persistent_aux_") + aux.name.c_str() + suffix);
          if(createBuffer(*b))
            return b;
          delete b;
          return nullptr;
        };
        auto* const current = make("");
        auto* const previous = current ? make("_prev") : nullptr;
        if(!previous)
        {
          delete current;
          return false;
        }
        // Zeroed: the first frame reads <name>_prev before anything wrote it.
        for(auto* b : {current, previous})
          RhiClearBuffer::clearBuffer(rhi, res, b, 0, bytes);
        ssbo.buffer = current;
        ssbo.prev_buffer = previous;
        return true;
      };
      int64_t sz = wanted;
      if(wanted > most || !allocatePair((quint32)wanted))
      {
        // Not the size the shader counts on: its passes would read and write
        // past the end. Both halves are still bound to something, the least
        // there is, so that the bindings are those the stages declare.
        unallocated = true;
        qWarning() << "RawRaster: the persistent auxiliary buffer" << aux.name.c_str()
                   << "needs" << wanted
                   << "bytes and cannot be allocated (this device binds at most"
                   << most << "bytes, and may refuse less). The shader's passes are"
                   << "skipped until its size is reduced.";
        sz = 16;
        (void)allocatePair((quint32)sz);
      }
      ssbo.size = sz;
      ssbo.owned = true;
    }
    else
    {
      try_bind_from_geometry(ssbo);
    }

    buffers.push_back(std::move(ssbo));
  }
}

bool RawPipelineAuxBuffers::rematch(
    RenderList& renderer, QRhiResourceUpdateBatch& res, const ossia::geometry& mesh,
    bool sizeFeedsOutputs)
{
  bool recreate = false;
  contentChanged = false;
  rangeChanged.clear();
  for(std::size_t auxIndex = 0; auxIndex < buffers.size(); auxIndex++)
  {
    auto& aux = buffers[auxIndex];
    // A PERSISTENT pair is the node's own, as in init(): a buffer of that
    // name in the geometry does not take the place of one half of it.
    if(aux.persistent)
      continue;
    if(auto* geo_aux = mesh.find_auxiliary(aux.name))
    {
      if(ossia::valid_index(geo_aux->buffer, mesh.buffers))
      {
        const auto& geo_buf = mesh.buffers[geo_aux->buffer];
        if(auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&geo_buf.data))
        {
          if(!gpu->handle)
            continue;
          auto* new_buf = static_cast<QRhiBuffer*>(gpu->handle);
          const int64_t published = publishedExtent(*geo_aux, *gpu);
          if(aux.buffer == new_buf && !aux.owned)
          {
            if(followBorrowedRange(
                   *renderer.state.rhi, aux, int(auxIndex), *geo_aux, published,
                   sizeFeedsOutputs, rangeChanged))
              recreate = true;
            continue;
          }
          const bool refused = refusesAux(
              aux, new_buf, geo_aux->byte_offset, geo_aux->byte_size);
          if(refused && aux.buffer && !aux.owned)
          {
            // Stop borrowing the previous producer buffer: the binding
            // pass re-creates the placeholder for a null buffer.
            RenderList::dropAdoptedBuffer(*renderer.state.rhi, aux.buffer);
            aux.buffer = nullptr;
            aux.offset = 0;
            aux.cpu_source = nullptr;
            recreate = true;
          }
          else if(!refused && aux.buffer != new_buf)
          {
            if(aux.owned && aux.buffer)
              aux.buffer->deleteLater();
            else if(aux.buffer)
              RenderList::dropAdoptedBuffer(*renderer.state.rhi, aux.buffer);
            // Borrowed: a reference in RenderList's adoption registry,
            // so the producer's release defers to the drop above.
            RenderList::adoptBuffer(new_buf);
            aux.buffer = new_buf;
            aux.size = published;
            aux.offset = geo_aux->byte_offset;
            aux.owned = false;
            aux.cpu_source = nullptr;
            recreate = true;
          }
        }
        else if(auto* cpu = ossia::get_if<ossia::geometry::cpu_buffer>(&geo_buf.data))
        {
          // CPU buffer: upload its published range to the GPU (U42), in
          // a buffer of the kind the shader declares, as the first bind
          // does: a uniform block got a storage buffer here.
          const int64_t off = std::max<int64_t>(0, geo_aux->byte_offset);
          if(cpu->raw_data && cpu->byte_size > off)
          {
            auto& rhi = *renderer.state.rhi;
            const int64_t sz
                = geo_aux->byte_size > 0
                      ? std::min<int64_t>(geo_aux->byte_size, cpu->byte_size - off)
                      : cpu->byte_size - off;
            const auto* src = static_cast<const char*>(cpu->raw_data.get()) + off;

            // The geometry is said to have changed for as long as one of its
            // buffers stays marked dirty, and by a change of anything else in
            // it: the bytes say whether this buffer did.
            const uint64_t hash = ossia::hash_bytes(src, std::size_t(sz));
            const bool uploaded
                = aux.owned && aux.buffer && aux.cpu_source && aux.cpu_size == sz;
            if(uploaded && aux.cpu_source == src && aux.cpu_hash == hash)
              continue;

            if(!uploaded)
            {
              if(aux.owned && aux.buffer)
                renderer.releaseBuffer(aux.buffer);
              else if(aux.buffer)
                RenderList::dropAdoptedBuffer(rhi, aux.buffer);
              aux.buffer = nullptr;
              aux.cpu_source = nullptr;
              aux.owned = true;
              recreate = true;
            }
            auto* buf = uploadCpuAuxiliary(rhi, res, aux, aux.buffer, src, sz);
            contentChanged = true;
            // Refused by the device: the binding pass makes the placeholder
            // of an entry without a buffer.
            if(!buf)
              continue;

            aux.buffer = buf;
            aux.size = buf->size();
            aux.offset = 0;
            aux.owned = true;
            aux.cpu_source = src;
            aux.cpu_size = sz;
            aux.cpu_hash = hash;
            contentChanged = true;
          }
        }
      }
    }
  }
  contentChanged = contentChanged || recreate;
  return recreate;
}

bool RawPipelineAuxBuffers::follow(
    RenderList& renderer, QRhiResourceUpdateBatch& res, const ossia::geometry* mesh,
    bool sizeFeedsOutputs, QSize renderSize)
{
  QRhi& rhi = *renderer.state.rhi;
  bool recreate = false;
  for(std::size_t auxIndex = 0; auxIndex < buffers.size(); auxIndex++)
  {
    auto& aux = buffers[auxIndex];
    // A PERSISTENT pair and a placeholder are the node's own. What is borrowed,
    // and the copy of a buffer the geometry carries on the CPU, follow their
    // producer here.
    const bool uploaded = aux.owned && aux.cpu_source;
    if(!aux.buffer || (aux.owned && !uploaded))
      continue;

    const auto* geo_aux = mesh ? mesh->find_auxiliary(aux.name) : nullptr;
    const auto* geo_buf
        = geo_aux && ossia::valid_index(geo_aux->buffer, mesh->buffers)
              ? &mesh->buffers[geo_aux->buffer]
              : nullptr;
    const auto* gpu
        = geo_buf ? ossia::get_if<ossia::geometry::gpu_buffer>(&geo_buf->data) : nullptr;

    if(gpu && gpu->handle)
    {
      // Another buffer waits for a geometry change (rematch).
      if(gpu->handle == aux.buffer
         && followBorrowedRange(
             rhi, aux, int(auxIndex), *geo_aux, publishedExtent(*geo_aux, *gpu),
             sizeFeedsOutputs, rangeChanged))
        recreate = true;
      continue;
    }
    // A CPU buffer under that name is rematch()'s to upload.
    if(geo_buf && ossia::get_if<ossia::geometry::cpu_buffer>(&geo_buf->data))
      continue;

    // No longer published (an InjectBuffer unwired, the producer gone): the
    // block reads a zero-filled placeholder again, as when the name was never
    // published, rather than the last buffer. Once: the placeholder is owned,
    // so the frames after it skip this.
    if(uploaded)
      renderer.releaseBuffer(aux.buffer);
    else
      RenderList::dropAdoptedBuffer(rhi, aux.buffer);
    aux.buffer = nullptr;
    aux.offset = 0;
    aux.cpu_source = nullptr;
    createPlaceholder(rhi, res, aux, renderSize);
    if(!aux.buffer)
      recreate = true; // The binding pass tries again, or marks it unallocated.
    else if(aux.binding >= 0)
      rangeChanged.push_back(int(auxIndex));
  }
  return recreate;
}

bool RawPipelineAuxBuffers::swapPersistent(
    bool firstUpdateOfFrame, uint32_t frameIndex) noexcept
{
  bool any = false;
  for(auto& aux : buffers)
  {
    if(!firstUpdateOfFrame || !aux.persistent || !aux.prev_buffer || frameIndex < 1u)
      continue;
    std::swap(aux.buffer, aux.prev_buffer);
    any = true;
  }
  return any;
}

void RawPipelineAuxBuffers::release(QRhi& rhi)
{
  for(auto& aux : buffers)
  {
    if(aux.owned && aux.buffer)
      aux.buffer->deleteLater();
    else if(aux.buffer)
      RenderList::dropAdoptedBuffer(rhi, aux.buffer);
    if(aux.owned && aux.prev_buffer)
      aux.prev_buffer->deleteLater();
  }
  buffers.clear();
}
}
