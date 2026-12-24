#include "CustomMesh.hpp"
#include <Gfx/Graph/GeometryTopology.hpp>
#include <Gfx/Graph/PipelineStateHelpers.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/RhiIndirectCompat.hpp>
#include <score/tools/Debug.hpp>
#include <Gfx/Graph/Utils.hpp>

#include <QDebug>

#include <algorithm>
#include <utility>

#include <limits>

#include <cstdlib>

// TODO: extend MeshBufs to hold multiple buffers
// TODO: check that rendering e.g. sponza still works
namespace score::gfx{

namespace
{
void resolvePerViewIndirect(const ossia::geometry& mesh, MeshBuffers& bufs) noexcept
{
  bufs.perViewIndirectBuffer = nullptr;
  bufs.perViewIndirectOffset = 0;
  bufs.perViewIndirectBytes = 0;
  const auto* aux = mesh.find_auxiliary("indirect_draw_cmds_per_view");
  if(!aux || aux->buffer < 0 || aux->buffer >= (int)mesh.buffers.size())
    return;
  const auto* gpu
      = ossia::get_if<ossia::geometry::gpu_buffer>(&mesh.buffers[aux->buffer].data);
  if(!gpu || !gpu->handle)
    return;
  auto* buf = static_cast<QRhiBuffer*>(gpu->handle);
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
  if(!buf->usage().testFlag(QRhiBuffer::IndirectBuffer))
  {
    static bool warned = false;
    if(!std::exchange(warned, true))
      qWarning() << "indirect_draw_cmds_per_view is ignored: its buffer was not "
                    "created as an indirect one";
    return;
  }
#endif
  const int64_t size = buf->size();
  const int64_t offset = std::clamp<int64_t>(aux->byte_offset, 0, size);
  const int64_t bytes = aux->byte_size > 0 ? std::min(aux->byte_size, size - offset)
                                           : size - offset;
  bufs.perViewIndirectBuffer = buf;
  bufs.perViewIndirectOffset = quint32(offset);
  bufs.perViewIndirectBytes = quint32(bytes);
}
}

bool buftrace_enabled()
{
  static const bool on = [] {
    const char* v = std::getenv("SCORE_BUFTRACE");
    return v && v[0] && v[0] != '0';
  }();
  return on;
}

CustomMesh::CustomMesh(const ossia::mesh_list &g, const ossia::geometry_filter_list_ptr &f)
{
  reload(g, f);
}

QRhiBuffer *CustomMesh::init_vbo(const ossia::geometry::cpu_buffer &buf, QRhi &rhi) const noexcept
{
  static std::atomic_int idx = 0;
  const auto vtx_buf_size = buf.byte_size;

  // QRhiBuffer sizes are quint32 and geometry sizes are int64_t, so this is a
  // narrowing conversion and it is silent: 4 GiB + 4 KiB would become 4 KiB,
  // allocate happily, and be addressed afterwards as though it held the
  // original size. Refuse what cannot be expressed instead.
  if(!bufferSizeIsExpressible(vtx_buf_size))
  {
    qWarning() << "CustomMesh: vertex buffer of" << vtx_buf_size
               << "bytes exceeds what QRhi can address (max"
               << std::numeric_limits<quint32>::max() << "), refusing";
    return nullptr;
  }

  auto mesh_buf = rhi.newBuffer(
      QRhiBuffer::Static,
      compatibleBufferUsage(
          rhi, QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer),
      vtx_buf_size);
  mesh_buf->setName(
      QString("Mesh::vtx_buf.%1")
          .arg(idx.fetch_add(1, std::memory_order_relaxed))
          .toLatin1());
  // create() can fail -- a device out of memory, or a size the driver refuses
  // even though QRhi could express it. Ignoring the result leaves an unusable
  // buffer in circulation and the failure surfaces much later, somewhere else.
  if(!mesh_buf->create())
  {
    qWarning() << "CustomMesh: vertex buffer of" << vtx_buf_size
               << "bytes failed to allocate";
    delete mesh_buf;
    return nullptr;
  }

  return mesh_buf;
}

QRhiBuffer *CustomMesh::init_vbo(const ossia::geometry::gpu_buffer &buf, QRhi &rhi) const noexcept
{
  return static_cast<QRhiBuffer*>(buf.handle);
}

QRhiBuffer *CustomMesh::init_index(const ossia::geometry::cpu_buffer &buf, QRhi &rhi) const noexcept
{
  static std::atomic_int idx = 0;
  QRhiBuffer* idx_buf{};
  if(const auto idx_buf_size = buf.byte_size; idx_buf_size > 0)
  {
    idx_buf = rhi.newBuffer(QRhiBuffer::Static, QRhiBuffer::IndexBuffer, idx_buf_size);
    idx_buf->setName(
        QString("Mesh::idx_buf.%1")
            .arg(idx.fetch_add(1, std::memory_order_relaxed))
            .toLatin1());
    idx_buf->create();
  }

  return idx_buf;
}

QRhiBuffer *CustomMesh::init_index(const ossia::geometry::gpu_buffer &buf, QRhi &rhi) const noexcept
{
  return static_cast<QRhiBuffer*>(buf.handle);
}

MeshBuffers CustomMesh::init(QRhi &rhi) const noexcept
{
  if(geom.meshes.empty())
  {
    return {};
  }

  MeshBuffers ret;

  // Multi-mesh: concatenate every mesh's buffers into ret.buffers in order.
  // Each sub-mesh's local `input[].buffer` / `index.buffer` indices are
  // remapped at draw time by adding the sub-mesh's starting offset in
  // ret.buffers. The first sub-mesh's layout drives the pipeline
  // (vertex bindings / attributes) in reload() — sub-meshes with a
  // different layout are not supported today and will draw incorrectly.
  for(std::size_t mi = 0; mi < geom.meshes.size(); ++mi)
  {
    const auto& mesh = geom.meshes[mi];
    if(mesh.buffers.empty())
      continue;

    // Null check — skip a sub-mesh whose data isn't ready yet.
    bool any_is_null = false;
    for(const auto& buf : mesh.buffers)
    {
      any_is_null |= ossia::visit([&]<typename Buffer>(Buffer& buf) {
        if constexpr(std::is_same_v<Buffer, ossia::geometry::cpu_buffer>)
          return buf.byte_size == 0 || buf.data == nullptr;
        else if constexpr(std::is_same_v<Buffer, ossia::geometry::gpu_buffer>)
          return buf.handle == nullptr;
        return false;
      }, buf.data);
    }
    if(any_is_null)
    {
      // Emit null placeholders so indexing stays aligned with geom.meshes.
      for(std::size_t k = 0; k < mesh.buffers.size(); ++k)
        ret.buffers.emplace_back(nullptr, 0, 0);
      continue;
    }

    int i = 0;
    const int index_i = mesh.index.buffer;
    for(const auto& buf : mesh.buffers)
    {
      QRhiBuffer* rhi_buf = (i != index_i)
          ? ossia::visit([&](auto& b) { return init_vbo(b, rhi); }, buf.data)
          : ossia::visit([&](auto& b) { return init_index(b, rhi); }, buf.data);
      // Ownership follows the source variant: cpu_buffer paths allocate
      // fresh QRhiBuffers (owned), gpu_buffer paths borrow an upstream
      // handle (unowned — the original producer still owns it).
      const bool owned = ossia::visit(
          []<typename Buffer>(const Buffer&) {
            return std::is_same_v<Buffer, ossia::geometry::cpu_buffer>;
          }, buf.data);
      BufferView bv{};
      bv.handle = rhi_buf;
      bv.owned = owned;
      ret.buffers.emplace_back(bv);
      i++;
    }
  }

  if(ret.buffers.empty())
    return {};

  // Indirect draw / cpu_draw_commands: only meaningful when a single output
  // mesh carries them (ScenePreprocessor's MDI mode). Pick them up from mesh[0].
  const auto& first_mesh = geom.meshes[0];
  if(first_mesh.indirect_count.handle)
  {
    ret.enableIndirectDraw(
        static_cast<QRhiBuffer*>(first_mesh.indirect_count.handle),
        first_mesh.index.buffer >= 0, first_mesh.indirect_count.byte_size);
  }

  // GPU-written draw count: the "_indirect_draw_count" auxiliary names a
  // buffer holding the u32 command count the GPU decided on. Consumed by the
  // drawIndexedIndirectCount rung; the capacity above stays the maxDrawCount
  // clamp. Same single-mesh scoping as the indirect buffer itself.

  if(const auto* cnt_aux = first_mesh.find_auxiliary("_indirect_draw_count");
     cnt_aux && ret.indirectDrawBuffer && cnt_aux->buffer >= 0
     && cnt_aux->buffer < (int)first_mesh.buffers.size())
  {
    if(const auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(
           &first_mesh.buffers[cnt_aux->buffer].data);
       gpu && gpu->handle)
    {
      ret.indirectCountBuffer = static_cast<QRhiBuffer*>(gpu->handle);
      ret.indirectCountOffset
          = (quint32)std::max<int64_t>(0, cnt_aux->byte_offset);
    }
  }
  resolvePerViewIndirect(first_mesh, ret);
  if(!first_mesh.cpu_draw_commands.empty())
    ret.cpuDrawCommands.assign(
        first_mesh.cpu_draw_commands.begin(), first_mesh.cpu_draw_commands.end());

  return ret;
}

void CustomMesh::update_vbo(
    int buffer_index, const ossia::geometry::cpu_buffer& vtx_buf, MeshBuffers& meshbuf,
    QRhi& rhi, QRhiResourceUpdateBatch& rb) const noexcept
{
  if(meshbuf.buffers.size() <= buffer_index)
    return;

  auto& slot = meshbuf.buffers[buffer_index];
  // Guard against a use-after-free when a cpu buffer lands on an unowned
  // slot: the slot was last populated by an upstream gpu_buffer producer
  // (owned=false). Calling
  // setSize/create on the upstream's QRhiBuffer destroys the underlying
  // VkBuffer through QRhi's deferred-release queue and bumps the
  // generation, silently clobbering every downstream consumer of that
  // upstream handle. Allocate a fresh owned buffer instead — leave the
  // upstream wrapper untouched.
  if(!slot.handle || !slot.owned)
  {
    static std::atomic_int idx = 0;
    auto* fresh = rhi.newBuffer(
        QRhiBuffer::Static,
        compatibleBufferUsage(
            rhi, QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer),
        vtx_buf.byte_size);
    fresh->setName(
        QString("Mesh::vtx_buf.%1")
            .arg(idx.fetch_add(1, std::memory_order_relaxed))
            .toLatin1());
    if(!fresh->create())
    {
      qWarning() << "CustomMesh::update_vbo: fresh buffer->create() FAILED";
      delete fresh;
      return;
    }
    slot.handle = fresh;
    slot.owned = true;
  }
  else if(auto sz = vtx_buf.byte_size; sz != slot.handle->size())
  {
    qDebug() << "CustomMesh::update_vbo: resizing buffer from"
             << slot.handle->size() << "to" << sz
             << "buffer=" << (void*)slot.handle;
    slot.handle->setSize(sz);
    if(!slot.handle->create())
      qWarning() << "CustomMesh::update_vbo: buffer->create() FAILED after resize!";
  }
  // FIXME support offset
  uploadStaticBufferWithStoredData(
      &rb, slot.handle, 0, slot.handle->size(), (const char*)vtx_buf.raw_data.get());
}

void CustomMesh::update_vbo(
    int buffer_index, const ossia::geometry::gpu_buffer& vtx_buf, MeshBuffers& meshbuf,
    QRhi& rhi, QRhiResourceUpdateBatch& rb) const noexcept
{
  if(meshbuf.buffers.size() <= buffer_index)
    return;

  // FIXME offset, size ?
  auto& slot = meshbuf.buffers[buffer_index];
  auto* old_buf = slot.handle;
  auto* new_buf = static_cast<QRhiBuffer*>(vtx_buf.handle);
  if(old_buf != new_buf)
  {
    // When the slot holds an owned cpu-fed buffer, route it through
    // deleteLater so QRhi's release queue tears it down, and any SRBs rebind
    // through m_id generation tracking on their next setShaderResources.
    if(slot.owned && old_buf)
      old_buf->deleteLater();
  }
  // Replacement entry must carry owned=false: the handle belongs to the
  // upstream gpu_buffer producer. Default-constructed BufferView has
  // owned=true → RenderList::release would `delete` a borrowed handle.
  BufferView bv{};
  bv.handle = new_buf;
  bv.owned = false;
  slot = bv;
}

void CustomMesh::update_index(
    int buffer_index, const ossia::geometry::cpu_buffer& idx_buf, MeshBuffers& meshbuf,
    QRhi& rhi, QRhiResourceUpdateBatch& rb) const noexcept
{
  if(meshbuf.buffers.size() <= buffer_index)
    return;

  auto& slot = meshbuf.buffers[buffer_index];
  void* idx_buf_data = nullptr;
  if(geom.meshes[0].buffers.size() > 1)
  {
    if(const auto idx_buf_size = idx_buf.byte_size; idx_buf_size > 0)
    {
      idx_buf_data = idx_buf.raw_data.get();
      // Same use-after-free guard as update_vbo(cpu): if the slot is
      // empty or holds an upstream-owned (unowned) handle, do NOT
      // setSize/create on it; allocate a fresh owned index buffer.
      if(!slot.handle || !slot.owned)
      {
        static std::atomic_int idx = 0;
        auto* fresh = rhi.newBuffer(
            QRhiBuffer::Static, QRhiBuffer::IndexBuffer, idx_buf_size);
        fresh->setName(
            QString("Mesh::idx_buf.%1")
                .arg(idx.fetch_add(1, std::memory_order_relaxed))
                .toLatin1());
        if(!fresh->create())
        {
          qWarning() << "CustomMesh::update_index: fresh buffer->create() FAILED";
          delete fresh;
          return;
        }
        slot.handle = fresh;
        slot.owned = true;
      }
      else if(auto sz = idx_buf.byte_size; sz != slot.handle->size())
      {
        slot.handle->setSize(sz);
        slot.handle->create();
      }
    }
  }
  else
  {
    // FIXME what if index appears
  }

  if(slot.handle && idx_buf_data)
  {
    // FIXME support offset
    uploadStaticBufferWithStoredData(
        &rb, slot.handle, 0, slot.handle->size(), (const char*)idx_buf_data);
  }
}

void CustomMesh::update_index(
    int buffer_index, const ossia::geometry::gpu_buffer& idx_buf, MeshBuffers& meshbuf,
    QRhi& rhi, QRhiResourceUpdateBatch& rb) const noexcept
{
  SCORE_ASSERT(meshbuf.buffers.size() > buffer_index);
  auto& slot = meshbuf.buffers[buffer_index];
  auto* old_buf = slot.handle;
  auto* new_buf = static_cast<QRhiBuffer*>(idx_buf.handle);
  if(old_buf != new_buf)
  {
    // Route an owned handle through QRhi's release queue so the wrapper is not
    // dropped on the floor when this slot transitions cpu -> gpu.
    if(slot.owned && old_buf)
      old_buf->deleteLater();
    BufferView bv{};
    bv.handle = new_buf;
    bv.owned = false;
    slot = bv;
  }
}

void CustomMesh::update(
    QRhi& rhi, MeshBuffers& output_meshbuf, QRhiResourceUpdateBatch& rb) const noexcept
{
  if(geom.meshes.empty())
    return;

  // Grow output_meshbuf.buffers when the geometry has added more
  // buffers than mb has slots for (e.g. a model swap from Box.gltf →
  // Duck.gltf where Duck has more vertex buffers, or
  // ScenePreprocessor appending instance + scene-aux entries beyond
  // the existing slot count). Without this, update_vbo's
  // `if(meshbuf.buffers.size() <= buffer_index) return;` silently
  // drops writes for new high-index buffers, stale handles persist,
  // and the next setVertexInput binds them as vertex inputs —
  // validation flags `pBuffers[N] is INDEX_BUFFER / STORAGE_BUFFER,
  // requires VERTEX_BUFFER`.
  //
  // Grow rather than re-init: re-initialising forces init()
  // through its any-buffer-null bail-out (which emits null placeholders
  // for the WHOLE sub-mesh whenever any single buffer is null), which
  // breaks scenes where a conditional aux buffer transiently goes
  // null. Growing preserves the live handles already bound to
  // populated slots; new slots get null placeholders and the
  // update_vbo / update_index loop below fills them in.
  //
  // Shrinking is intentionally not done: extra trailing slots beyond
  // what g.input / g.index reference are harmless (the draw path
  // never indexes into them), and shrinking would require explicit
  // release of the truncated owned buffers.
  std::size_t total_geom_buffers = 0;
  for(const auto& m : geom.meshes)
    total_geom_buffers += m.buffers.size();
  if(output_meshbuf.buffers.size() < total_geom_buffers)
  {
    output_meshbuf.buffers.resize(
        total_geom_buffers, BufferView{nullptr, 0, 0});
  }

  if(output_meshbuf.buffers.empty())
    output_meshbuf = init(rhi);
  if(output_meshbuf.buffers.empty())
    return;

  // Upload each sub-mesh's buffers, remapping local indices to the flat
  // offset in output_meshbuf.buffers built by init().
  std::size_t base = 0;
  for(const auto& input_mesh : geom.meshes)
  {
    if(input_mesh.buffers.empty())
      continue;
    if(base + input_mesh.buffers.size() > output_meshbuf.buffers.size())
      break;

    int i = 0;
    const int index_i = input_mesh.index.buffer;
    for(const auto& buf : input_mesh.buffers)
    {
      const int flat = int(base) + i;
      if(i != index_i)
      {
        ossia::visit(
            [&](auto& buf) { return update_vbo(flat, buf, output_meshbuf, rhi, rb); },
            buf.data);
      }
      else
      {
        ossia::visit(
            [&](auto& buf) { return update_index(flat, buf, output_meshbuf, rhi, rb); },
            buf.data);
      }
      i++;
    }
    base += input_mesh.buffers.size();
  }

  // Indirect draw / cpu_draw_commands: same single-mesh scoping as init().
  const auto& first_mesh = geom.meshes[0];
  if(first_mesh.indirect_count.handle)
  {
    output_meshbuf.enableIndirectDraw(
        static_cast<QRhiBuffer*>(first_mesh.indirect_count.handle),
        first_mesh.index.buffer >= 0, first_mesh.indirect_count.byte_size);
    // Count AND STRIDE, exactly as init() above computes them: leaving them
    // out aborts rather than degrades, since MeshBuffers::indirectDrawStride
    // defaults to 0 and QRhi asserts `stride >= sizeof(QRhi[Indexed]
    // IndirectDrawCommand)` inside drawIndirect / drawIndexedIndirect.
    //
    // Only an ASYNCHRONOUS geometry producer reaches this. A producer that has
    // its mesh when the node is built goes through init(), which sets both. One
    // that publishes later -- Structure Synth, whose EisenScript is parsed on a
    // halp worker thread -- is built with an empty geometry (no indirect handle,
    // so init() leaves useIndirectDraw false and the stride at 0) and adopts the
    // indirect buffer here, on the reload path, when the mesh finally lands.
  }
  else
  {
    output_meshbuf.indirectDrawBuffer = nullptr;
    output_meshbuf.useIndirectDraw = false;
    output_meshbuf.indirectDrawIndexed = false;
  }

  // GPU-written draw count: the "_indirect_draw_count" auxiliary names a
  // buffer holding the u32 command count the GPU decided on. Consumed by the
  // drawIndexedIndirectCount rung; the capacity above stays the maxDrawCount
  // clamp. Same single-mesh scoping as the indirect buffer itself.
  output_meshbuf.indirectCountBuffer = nullptr;
  output_meshbuf.indirectCountOffset = 0;
  if(const auto* cnt_aux = first_mesh.find_auxiliary("_indirect_draw_count");
     cnt_aux && output_meshbuf.indirectDrawBuffer && cnt_aux->buffer >= 0
     && cnt_aux->buffer < (int)first_mesh.buffers.size())
  {
    if(const auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(
           &first_mesh.buffers[cnt_aux->buffer].data);
       gpu && gpu->handle)
    {
      output_meshbuf.indirectCountBuffer = static_cast<QRhiBuffer*>(gpu->handle);
      output_meshbuf.indirectCountOffset
          = (quint32)std::max<int64_t>(0, cnt_aux->byte_offset);
    }
  }

  resolvePerViewIndirect(first_mesh, output_meshbuf);
  if(!first_mesh.cpu_draw_commands.empty())
  {
    output_meshbuf.cpuDrawCommands.assign(
        first_mesh.cpu_draw_commands.begin(), first_mesh.cpu_draw_commands.end());
  }

  // GPU readback for the indirect draw fallback is handled synchronously in
  // RenderedRawRasterPipelineNode::runInitialPasses, which has access to both
  // the command buffer and QRhi::finish().
}

Mesh::Flags CustomMesh::flags() const noexcept
{
  Flags f{};
  for(auto sem : attributeSemantics)
  {
    switch(sem)
    {
      case ossia::attribute_semantic::position:
        f |= HasPosition;
        break;
      case ossia::attribute_semantic::texcoord0:
        f |= HasTexCoord;
        break;
      case ossia::attribute_semantic::color0:
        f |= HasColor;
        break;
      case ossia::attribute_semantic::normal:
        f |= HasNormals;
        break;
      case ossia::attribute_semantic::tangent:
        f |= HasTangents;
        break;
      default:
        break;
    }
  }
  return f;
}

void CustomMesh::clear()
{
  vertexBindings.clear();
  vertexAttributes.clear();
  attributeSemantics.clear();
}

bool CustomMesh::hasGeometry() const noexcept
{
  return !this->geom.meshes.empty();
}

void CustomMesh::preparePipeline(QRhiGraphicsPipeline &pip) const noexcept
{
  if(cullMode == QRhiGraphicsPipeline::None)
  {
    pip.setDepthTest(false);
    pip.setDepthWrite(false);
  }
  else
  {
    pip.setDepthTest(true);
    pip.setDepthWrite(true);
    // Reverse-Z project rule.
    pip.setDepthOp(QRhiGraphicsPipeline::Greater);
  }

  setSupportedTopology(pip, this->topology);
  pip.setCullMode(this->cullMode);
  pip.setFrontFace(this->frontFace);

  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings(this->vertexBindings.begin(), this->vertexBindings.end());
  inputLayout.setAttributes(
      this->vertexAttributes.begin(), this->vertexAttributes.end());
  warnOrphanVertexBindings(inputLayout, "CustomMesh::preparePipeline");
  pip.setVertexInputLayout(inputLayout);
}

void CustomMesh::reload(const ossia::mesh_list &ml, const ossia::geometry_filter_list_ptr &f)
{
  BUFTRACE() << "CustomMesh::reload mesh=" << (void*)this
             << " meshes=" << (qsizetype)ml.meshes.size()
             << " first_buf_count="
             << (ml.meshes.empty() ? (qsizetype)-1
                                    : (qsizetype)ml.meshes[0].buffers.size());
  this->geom = ml;
  this->filters = f;
  // D3D and Metal have no triangle fans; drawing every fan whose order the CPU
  // can see as a triangle list keeps one path on all backends.
  for(auto& mesh : this->geom.meshes)
    lowerTriangleFan(mesh);

  if(this->geom.meshes.size() == 0)
  {
    //  clear();
    return;
  }

  auto& g = this->geom.meshes[0];

  vertexBindings.clear();
  for(auto& binding : g.bindings)
  {
    const auto classification
        = (QRhiVertexInputBinding::Classification)binding.classification;
    // Metal asserts that a per-vertex binding steps exactly once
    // ("stepRate(0) must be one if stepFunction is MTLVertexStepFunctionPerVertex"),
    // and geometry_port's step_rate is zero-initialised, so it only carries a
    // meaningful value for instanced bindings.
    const quint32 step_rate
        = (classification == QRhiVertexInputBinding::PerInstance
           && binding.step_rate > 0)
              ? quint32(binding.step_rate)
              : 1;
    vertexBindings.emplace_back(binding.byte_stride, classification, step_rate);
  }

  vertexAttributes.clear();
  attributeSemantics.clear();

  // Assign linear locations (0, 1, 2, ...) in order of appearance.
  // The actual semantic-to-shader-location mapping is done at pipeline
  // creation time by remapPipelineVertexInputs(), which matches shader
  // input variable names to geometry attribute semantics.
  int location = 0;
  for(auto& attr : g.attributes)
  {
    vertexAttributes.emplace_back(
        attr.binding, location++, (QRhiVertexInputAttribute::Format)attr.format,
        attr.byte_offset);
    attributeSemantics.push_back(attr.semantic);
  }

  if(g.buffers.empty())
  {
    qDebug() << "Error: empty buffer !";
    clear();
  }

  topology = (QRhiGraphicsPipeline::Topology)g.topology;
  cullMode = (QRhiGraphicsPipeline::CullMode)g.cull_mode;
  frontFace = (QRhiGraphicsPipeline::FrontFace)g.front_face;
}

std::optional<CustomMesh::CommandRange> CustomMesh::blendCommandRange() const noexcept
{
  if(geom.meshes.size() != 1)
    return std::nullopt;
  const auto* aux = geom.meshes[0].find_auxiliary("_blend_draw_cmds");
  constexpr int64_t stride = 5 * sizeof(uint32_t);
  if(!aux || aux->byte_size < stride)
    return std::nullopt;
  return CommandRange{uint32_t(aux->byte_offset / stride), uint32_t(aux->byte_size / stride)};
}

bool CustomMesh::drawSingleMesh(
    std::size_t mesh_index, std::size_t base, const MeshBuffers& bufs,
    QRhiCommandBuffer& cb, const FallbackBindingPlan& plan,
    CommandRange range) const noexcept
{
  if(mesh_index >= geom.meshes.size())
    return false;
  const auto& g = geom.meshes[mesh_index];

  // Total vertex-input count = the mesh bindings the pipeline kept, plus
  // the fallback bindings. A compacted plan lists the kept ones by their
  // index into g.input; without one, every input is bound in order --
  // binding k has always been g.input[k], which is the invariant
  // preparePipeline builds the layout on.
  const auto& kept = plan.mesh_bindings;
  const auto mesh_input_count
      = plan.compacted ? kept.size() : g.input.size();
  const auto total = mesh_input_count + plan.slots.size();
  QVarLengthArray<QRhiCommandBuffer::VertexInput> draw_inputs(total);

  for(std::size_t i = 0; i < mesh_input_count; ++i)
  {
    const std::size_t input_index = plan.compacted ? (std::size_t)kept[i] : i;
    if(input_index >= g.input.size())
      return false;
    const auto& in = g.input[input_index];
    const std::size_t flat = base + (std::size_t)in.buffer;
    if(flat >= bufs.buffers.size())
      return false;
    auto buf = bufs.buffers[flat].handle;
    // A borrowed handle can outlive its producer by a frame across a rebuild.
    if(!buf || RenderList::isRetiringBuffer(buf))
      return false;
    draw_inputs[i] = {buf, in.byte_offset};
  }

  // Fallback slots. Each Slot::binding_index is expressed in the global
  // binding-index space; for a single-sub-mesh raw-raster draw it is
  // always `mesh_input_count + k` for the k'th slot, so the buffers are
  // placed by index.
  for(const auto& slot : plan.slots)
  {
    if(slot.binding_index < 0 || !slot.buffer)
      continue;   // defensive: skip malformed plans rather than dropping the draw
    const std::size_t idx = (std::size_t)slot.binding_index;
    if(idx >= total)
      continue;
    draw_inputs[idx] = {slot.buffer, 0};
  }

  QRhiBuffer* idxBuf{};
  quint32 idxOffset{};
  auto idxFmt = QRhiCommandBuffer::IndexUInt32;
  if(g.index.buffer >= 0)
  {
    const std::size_t flat_idx = base + (std::size_t)g.index.buffer;
    if(flat_idx >= bufs.buffers.size())
      return false;
    auto buf = bufs.buffers[flat_idx].handle;
    if(RenderList::isRetiringBuffer(buf))
      return false;
    idxBuf = buf;
    idxOffset = g.index.byte_offset;
    if(g.index.format == decltype(g.index)::uint16)
      idxFmt = QRhiCommandBuffer::IndexUInt16;
    cb.setVertexInput(
        0, (int)total, draw_inputs.data(), buf, g.index.byte_offset, idxFmt);
  }
  else
  {
    cb.setVertexInput(0, (int)total, draw_inputs.data());
  }

  // Points drawn as quads: one instance of 6 vertices per point. The
  // pipeline was only built that way for a plain vertex list
  // (drawsAsPlainVertexList); anything else would be read as garbage.
  if(plan.point_quads)
  {
    if(g.index.buffer >= 0 || g.instances != 1 || g.indirect_count.handle
       || !g.cpu_draw_commands.empty() || bufs.useIndirectDraw)
      return false;
    if(g.vertices > 0)
      cb.draw(6, (quint32)g.vertices, 0, 0);
    return true;
  }

  // INSTANCE_COUNT on a mesh draw (shader board R21), unless the mesh has
  // per-instance attributes: they hold data for its own instances only.
  quint32 instanceMul = 1;
  if(bufs.instanceMultiplier > 1)
  {
    bool perInstance = false;
    for(const auto& b : g.bindings)
      perInstance |= b.classification == std::decay_t<decltype(b)>::per_instance;
    if(!perInstance)
      instanceMul = bufs.instanceMultiplier;
    else if(static bool warned = false; !std::exchange(warned, true))
      qWarning() << "Raw raster: INSTANCE_COUNT is not applied to a mesh with "
                    "per-instance attributes";
  }

  // Per-mesh indirect override: when THIS submesh carries its own
  // `indirect_count` handle (different from bufs.indirectDrawBuffer),
  // use it instead. Required for multi-batch MDI (opaque + transparent
  // split emitted by ScenePreprocessor) where each sub-mesh drives a
  // separate indirect-cmd list. Same rule for `cpu_draw_commands`.
  QRhiBuffer* effIndirectBuf = bufs.indirectDrawBuffer;
  quint32     effIndirectCount = bufs.indirectDrawCount;
  const auto* effCpuCmds = &bufs.cpuDrawCommands;
  std::decay_t<decltype(bufs.cpuDrawCommands)> perMeshCmds;
  if(auto* h = static_cast<QRhiBuffer*>(g.indirect_count.handle))
  {
    effIndirectBuf = h;
    effIndirectCount
        = (quint32)(g.indirect_count.byte_size / (5 * sizeof(uint32_t)));
    if(effIndirectCount == 0)
      effIndirectCount = 1;
  }
  if(!g.cpu_draw_commands.empty())
  {
    perMeshCmds.assign(g.cpu_draw_commands.begin(), g.cpu_draw_commands.end());
    effCpuCmds = &perMeshCmds;
  }

  bool perView = false;
  quint32 perViewOffset = 0;
  if(bufs.activeView >= 0 && bufs.perViewIndirectBuffer
     && effIndirectBuf == bufs.indirectDrawBuffer)
  {
    const quint64 block = quint64(effIndirectCount) * bufs.indirectDrawStride;
    if(block > 0 && quint64(bufs.activeView + 1) * block <= bufs.perViewIndirectBytes)
    {
      effIndirectBuf = bufs.perViewIndirectBuffer;
      perViewOffset = bufs.perViewIndirectOffset + quint32(bufs.activeView * block);
      perView = true;
    }
    else if(block > 0)
    {
      static bool warned = false;
      if(!std::exchange(warned, true))
        qWarning() << "indirect_draw_cmds_per_view holds" << bufs.perViewIndirectBytes
                   << "bytes, less than view" << bufs.activeView
                   << "needs: its pass draws the shared command list";
    }
  }

  // Multi-draw indirect: runtime capability check, not compile-time.
  // Only meaningful for single-sub-mesh MDI-mode geometries.
  // A mesh carrying its own CPU commands draws them even without an indirect
  // buffer: a Flattened Scene Filter keeps a subset of a merged batch that way
  // (shader board P05). Without this the whole index range was drawn at
  // base vertex 0.
  const bool gpuCommands = bufs.useIndirectDraw && effIndirectBuf;
  if(gpuCommands || !g.cpu_draw_commands.empty())
  {
    if(gpuCommands)
    {
      const bool ranged = range.first != 0 || range.count != 0xFFFFFFFFu;
      const quint32 cmdFirst = std::min<quint32>(range.first, effIndirectCount);
      const quint32 cmdCount
          = std::min<quint32>(range.count, effIndirectCount - cmdFirst);
      if(ranged && cmdCount == 0)
        return false;
      // Fallback ladder — same rung order and producer contract as
      // BasicMesh::draw; see the RenderState::Caps declaration. The count
      // buffer is scoped to the single-mesh MDI path exactly like the
      // indirect buffer itself (picked up from mesh[0]), so it pairs with
      // bufs.indirectDrawBuffer; a per-mesh override buffer keeps the plain
      // rungs.
      if(!ranged && bufs.gpuIndirectCountSupported && bufs.indirectCountBuffer
         && bufs.gpuIndirectSupported && effIndirectBuf == bufs.indirectDrawBuffer)
      {
        if(score::gfx::drawIndirectCountCompat(
               cb, bufs.indirectDrawIndexed, effIndirectBuf,
               bufs.indirectDrawOffset, bufs.indirectCountBuffer,
               bufs.indirectCountOffset, effIndirectCount,
               bufs.indirectDrawStride))
          return true;
        // API missing in this Qt: fall through to the plain indirect rungs.
      }
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
      if(bufs.gpuIndirectSupported)
      {
        // The clamped copy stands for the single-mesh MDI buffer only, like the
        // count buffer it was clamped with.
        const bool clamped = bufs.clampedIndirectBuffer
                             && effIndirectBuf == bufs.indirectDrawBuffer;
        const quint32 cmdOffset
            = perView ? perViewOffset : (clamped ? 0 : bufs.indirectDrawOffset);
        if(clamped)
          effIndirectBuf = bufs.clampedIndirectBuffer;
        if(!bufs.gpuIndirectMultiSupported && cmdCount > 1)
        {
          // Single-indirect rung: one drawCount=1 call per command slot (see
          // BasicMesh::draw for why the loop lives here and not in Qt).
          for(quint32 i = cmdFirst; i < cmdFirst + cmdCount; i++)
          {
            const quint32 off = cmdOffset + i * bufs.indirectDrawStride;
            if(bufs.indirectDrawIndexed)
              cb.drawIndexedIndirect(
                  effIndirectBuf, off, 1, bufs.indirectDrawStride);
            else
              cb.drawIndirect(
                  effIndirectBuf, off, 1, bufs.indirectDrawStride);
          }
          return true;
        }
        const quint32 firstOff = cmdOffset + cmdFirst * bufs.indirectDrawStride;
        if(bufs.indirectDrawIndexed)
          cb.drawIndexedIndirect(
              effIndirectBuf, firstOff, cmdCount, bufs.indirectDrawStride);
        else
          cb.drawIndirect(
              effIndirectBuf, firstOff, cmdCount, bufs.indirectDrawStride);
        return true;
      }
#endif
    }

    // CPU fallback: iterate draw commands with correct firstInstance /
    // baseVertex so each sub-draw gets its own per-draw data via
    // gl_BaseInstance. Commands come from either the producer
    // (ScenePreprocessor) or GPU readback (CSF).
    if(!effCpuCmds->empty())
    {
      const bool indexed = (g.index.buffer >= 0);

      // Without QRhi::BaseInstance the backend ignores firstInstance: the
      // per-instance inputs are bound at that instance instead.
      struct InstanceInput
      {
        std::size_t input;
        quint32 stride;
        quint32 stepRate;
      };
      QVarLengthArray<InstanceInput> instanceInputs;
      if(!bufs.baseInstanceSupported)
      {
        for(std::size_t i = 0; i < mesh_input_count; ++i)
        {
          const std::size_t input_index = plan.compacted ? (std::size_t)kept[i] : i;
          if(input_index >= g.bindings.size())
            continue;
          const auto& b = g.bindings[input_index];
          if(b.classification == std::decay_t<decltype(b)>::per_instance)
            instanceInputs.push_back(
                {i, b.byte_stride, (quint32)std::max(1, b.step_rate)});
        }
      }
      QVarLengthArray<QRhiCommandBuffer::VertexInput> shifted;
      bool rebound = false;

      int skipped = 0;
      const std::size_t cpuFirst = std::min<std::size_t>(range.first, effCpuCmds->size());
      const std::size_t cpuEnd
          = cpuFirst + std::min<std::size_t>(range.count, effCpuCmds->size() - cpuFirst);
      for(std::size_t c = cpuFirst; c < cpuEnd; ++c)
      {
        const auto& cmd = (*effCpuCmds)[c];
        if(!drawCommandPaints(cmd))
        {
          ++skipped; // dead slot; see drawCommandPaints
          continue;
        }
        quint32 firstInstance = cmd.first_instance;
        if(!instanceInputs.empty() && (firstInstance != 0 || rebound))
        {
          shifted = draw_inputs;
          for(const auto& ii : instanceInputs)
            shifted[ii.input].second
                += quint32(firstInstance / ii.stepRate) * ii.stride;
          if(indexed)
            cb.setVertexInput(
                0, (int)total, shifted.data(), idxBuf, idxOffset, idxFmt);
          else
            cb.setVertexInput(0, (int)total, shifted.data());
          rebound = firstInstance != 0;
          firstInstance = 0;
        }
        if(indexed)
          cb.drawIndexed(
              cmd.index_or_vertex_count, cmd.instance_count * instanceMul,
              cmd.first_index_or_vertex, cmd.base_vertex, firstInstance);
        else
          cb.draw(
              cmd.index_or_vertex_count, cmd.instance_count * instanceMul,
              cmd.first_index_or_vertex, firstInstance);
      }
      noteZeroCountSlotsSkipped(skipped);
      return true;
    }
    // No CPU commands yet (readback pending or first frame) — skip.
    return false;
  }

  if(g.index.buffer > -1)
  {
    if(g.indices > 0 && g.instances > 0)
      cb.drawIndexed(g.indices, g.instances * instanceMul);
  }
  else if(g.vertices > 0 && g.instances > 0)
  {
    cb.draw(g.vertices, g.instances * instanceMul);
  }
  return true;
}

// The pipeline's vertex layout is derived from meshes[0] only (see
// init/reload); a sub-mesh whose bindings or attributes differ would be
// fetched through the wrong strides/offsets — garbled geometry or an
// out-of-bounds attribute fetch. Skip those instead of drawing them.
bool CustomMesh::subMeshLayoutMatchesFirst(std::size_t i) const noexcept
{
  if(i == 0)
    return true;
  const auto& a = geom.meshes[0];
  const auto& b = geom.meshes[i];
  if(a.topology != b.topology)
    return false;
  if(a.bindings.size() != b.bindings.size()
     || a.attributes.size() != b.attributes.size())
    return false;
  for(std::size_t k = 0; k < a.bindings.size(); ++k)
  {
    const auto& x = a.bindings[k];
    const auto& y = b.bindings[k];
    if(x.byte_stride != y.byte_stride || x.classification != y.classification
       || x.step_rate != y.step_rate)
      return false;
  }
  for(std::size_t k = 0; k < a.attributes.size(); ++k)
  {
    const auto& x = a.attributes[k];
    const auto& y = b.attributes[k];
    if(x.binding != y.binding || x.location != y.location
       || x.format != y.format || x.byte_offset != y.byte_offset
       || x.element_byte_size != y.element_byte_size)
      return false;
  }
  return true;
}

bool CustomMesh::drawsAsPlainVertexList() const noexcept
{
  if(geom.meshes.empty())
    return false;
  for(const auto& g : geom.meshes)
  {
    if(g.index.buffer >= 0 || g.instances != 1 || g.indirect_count.handle
       || !g.cpu_draw_commands.empty())
      return false;
  }
  return true;
}

void CustomMesh::draw(const MeshBuffers &bufs, QRhiCommandBuffer &cb) const noexcept
{
  // Default draw path: iterate sub-meshes without any per-mesh state swap.
  // Works for single-mesh geometries and for MDI mode (one sub-mesh with an
  // indirect buffer). For multi-sub-mesh + per-mesh SRB auxes (classic
  // per-mesh ScenePreprocessor output), the caller should instead iterate
  // drawSingleMesh() itself and rebind the SRB between sub-meshes.
  std::size_t base = 0;
  for(std::size_t i = 0; i < geom.meshes.size(); ++i)
  {
    if(subMeshLayoutMatchesFirst(i))
      drawSingleMesh(i, base, bufs, cb);
    base += geom.meshes[i].buffers.size();
  }
}

void CustomMesh::drawWithFallbackBindings(
    const MeshBuffers& bufs, QRhiCommandBuffer& cb,
    const FallbackBindingPlan& plan) const noexcept
{
  // Same as draw() but with the caller's binding plan threaded down to
  // drawSingleMesh, so the draw binds exactly the streams the pipeline
  // was built for and the extra PerInstance identity buffers land in the
  // vertex-input array at the indices the pipeline allocated for them.
  std::size_t base = 0;
  for(std::size_t i = 0; i < geom.meshes.size(); ++i)
  {
    if(subMeshLayoutMatchesFirst(i))
      drawSingleMesh(i, base, bufs, cb, plan);
    base += geom.meshes[i].buffers.size();
  }
}

const char *CustomMesh::defaultVertexShader() const noexcept
{
  return "";
}

}
