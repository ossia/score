#include "GpuNode.hpp"

#include <Gfx/GfxExecNode.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/Utils.hpp>

#include <ossia/dataflow/geometry_port.hpp>

namespace Dataset
{
namespace
{
ossia::attribute_semantic ossiaSemantic(GpuSemantic s) noexcept
{
  switch(s)
  {
    case GpuSemantic::Position:
      return ossia::attribute_semantic::position;
    case GpuSemantic::Color:
      return ossia::attribute_semantic::color0;
    case GpuSemantic::Normal:
      return ossia::attribute_semantic::normal;
    case GpuSemantic::UV:
      return ossia::attribute_semantic::texcoord0;
    case GpuSemantic::Size:
      return ossia::attribute_semantic::uniform_scale;
    case GpuSemantic::Custom:
      return ossia::attribute_semantic::custom;
  }
  return ossia::attribute_semantic::custom;
}

auto topology(GpuPrimitive p) noexcept
{
  switch(p)
  {
    case GpuPrimitive::Points:
      return ossia::geometry::points;
    case GpuPrimitive::Lines:
      return ossia::geometry::lines;
    case GpuPrimitive::LineStrip:
      return ossia::geometry::line_strip;
    case GpuPrimitive::Triangles:
      return ossia::geometry::triangles;
  }
  return ossia::geometry::points;
}

//! The strides of the planes of @p o
int strides(const PackedOutput& o, uint32_t (&out)[maxGpuBindings]) noexcept
{
  const int n = std::min<int>(int(o.planes.size()), maxGpuBindings);
  for(int b = 0; b < n; b++)
    out[b] = o.planes[b].stride;
  return n;
}

//! A buffer that holds a window of the rows of its payload, moved with the
//! playhead
bool windowed(const PackedOutput& o) noexcept
{
  return o.extent == GpuExtent::Window || o.extent == GpuExtent::From;
}

//! Bytes of the buffer an output holds: all its rows, or a window of them
int64_t heldBytes(const PackedOutput& o) noexcept
{
  if(!windowed(o))
    return o.bytes.size();
  uint32_t s[maxGpuBindings]{};
  const int n = strides(o, s);
  return planeOffsets({s, std::size_t(n)}, std::min(o.windowRows, o.rows), {});
}

class GpuRenderer final : public score::gfx::NodeRenderer
{
public:
  explicit GpuRenderer(const GpuNode& n)
      : score::gfx::NodeRenderer{n}
  {
    // One slot per output, made once: nothing is allocated per frame
    m_slots.resize(n.kinds.size());
    for(std::size_t i = 0; i < m_slots.size(); i++)
    {
      m_slots[i].kind = n.kinds[i];
      m_slots[i].port = i < n.output.size() ? n.output[i] : nullptr;
    }
  }

  const GpuNode& node() const noexcept
  {
    return static_cast<const GpuNode&>(score::gfx::NodeRenderer::node);
  }

  score::gfx::TextureRenderTarget renderTargetForInput(const score::gfx::Port&) override
  {
    return {};
  }

  score::gfx::BufferView bufferForOutput(const score::gfx::Port& p) override
  {
    score::gfx::BufferView v;
    if(auto* s = slotOf(&p); s && s->kind == GpuOutputKind::Buffer && s->buffer)
    {
      v.handle = s->buffer;
      v.byte_offset = 0;
      v.byte_size = s->bytes;
    }
    return v;
  }

  void init(score::gfx::RenderList& r, QRhiResourceUpdateBatch& res) override
  {
    initState(r, res);
  }
  void initState(score::gfx::RenderList&, QRhiResourceUpdateBatch&) override
  {
    m_initialized = true;
  }

  void update(
      score::gfx::RenderList& r, QRhiResourceUpdateBatch& res,
      score::gfx::Edge*) override
  {
    const auto& n = node();
    // Only GpuNode::current keeps the payload alive: what it replaces is
    // freed by the GUI thread, never here
    const GpuPayload* p = n.current.get();
    const uint64_t version = p ? p->version : 0;
    // Each edge updates the node: once per frame is enough
    if(m_frame == r.frame && m_version == version)
      return;
    m_frame = r.frame;
    m_version = version;
    if(!p)
      return;
    for(std::size_t i = 0; i < m_slots.size(); i++)
    {
      auto& slot = m_slots[i];
      const PackedOutput* o = i < p->outputs.size() ? p->outputs[i].get() : nullptr;
      // A payload packed for other outputs, before a rebuilt node gets its own
      if(o && o->kind != slot.kind)
        o = nullptr;
      if(slot.kind == GpuOutputKind::Buffer)
        updateBuffer(r, res, slot, o, *p, n.playhead);
      else
        updateGeometry(r, res, slot, o, *p, n.playhead);
    }
  }

  void runInitialPasses(
      score::gfx::RenderList& r, QRhiCommandBuffer&, QRhiResourceUpdateBatch*&,
      score::gfx::Edge& edge) override
  {
    auto* slot = slotOf(edge.source);
    // Without meshes: only in the frame it was cleared, for its consumers to
    // drop what they drew
    if(!slot || slot->kind != GpuOutputKind::Geometry
       || (!slot->spec.meshes && slot->clearedFrame != r.frame))
      return;
    auto* sink = edge.sink;
    if(!sink || !sink->node)
      return;
    auto rendered = sink->node->renderedNodes.find(&r);
    if(rendered == sink->node->renderedNodes.end())
      return;
    const auto& inputs = sink->node->input;
    auto it = std::find(inputs.begin(), inputs.end(), sink);
    if(it == inputs.end())
      return;
    // The first consumer that takes the mesh clears its mark: each one is
    // told that the range moved this frame.
    if(slot->spec.meshes && slot->rangeFrame == r.frame)
      slot->spec.meshes->meshes[0].buffers[0].dirty = true;
    rendered->second->process(int32_t(it - inputs.begin()), slot->spec, edge.source);
  }

  void runRenderPass(score::gfx::RenderList&, QRhiCommandBuffer&, score::gfx::Edge&) override
  {
  }

  void removeOutputPass(score::gfx::RenderList&, score::gfx::Edge&) override { }

  void release(score::gfx::RenderList& r) override { releaseState(r); }
  void releaseState(score::gfx::RenderList& r) override
  {
    for(auto& s : m_slots)
    {
      if(s.buffer)
        r.releaseBuffer(s.buffer);
      s.buffer = nullptr;
      s.bytes = 0;
      s.serial = 0;
      s.windowFirst = -1;
      s.spec = {};
      s.range = {};
      s.rangeValid = false;
      s.rangeFrame = -1;
      s.clearedFrame = -1;
    }
    m_version = 0;
    m_frame = -1;
    m_initialized = false;
  }

private:
  struct Slot
  {
    GpuOutputKind kind{};
    const score::gfx::Port* port{};
    QRhiBuffer* buffer{};
    //! Bytes of the buffer bound
    int64_t bytes{};
    //! Of the output uploaded; 0: none
    uint64_t serial{};
    int64_t windowFirst{-1};
    ossia::geometry_spec spec;
    //! The frame its geometry went away in; -1: none
    int64_t clearedFrame{-1};
    DrawRange range;
    DrawRange nextRange;
    bool rangeValid{};
    int64_t rangeFrame{-1};
  };

  Slot* slotOf(const score::gfx::Port* p) noexcept
  {
    for(auto& s : m_slots)
      if(s.port == p)
        return &s;
    return nullptr;
  }

  static QRhiBuffer* make(QRhi& rhi, int64_t bytes, const char* name)
  {
    auto* b = rhi.newBuffer(
        QRhiBuffer::Static,
        score::gfx::compatibleBufferUsage(
            rhi, QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer),
        quint32(std::max<int64_t>(bytes, 16)));
    b->setName(name);
    if(!b->create())
    {
      delete b;
      return nullptr;
    }
    return b;
  }

  //! A buffer of at least @p bytes: the one there, or a new one
  static void
  ensure(score::gfx::RenderList& r, QRhiBuffer*& b, int64_t bytes, const char* name)
  {
    const auto size = quint32(std::max<int64_t>(bytes, 16));
    if(b && b->size() == size)
      return;
    if(b)
      r.releaseBuffer(b);
    b = make(*r.state.rhi, bytes, name);
  }

  //! Uploaded from the payload's bytes when the batch is submitted, in this
  //! frame, while GpuNode::current holds it
  static void
  upload(QRhiResourceUpdateBatch& res, QRhiBuffer* b, int64_t at, int64_t size, const char* data)
  {
    score::gfx::uploadStaticBufferWithStoredData(&res, b, int(at), size, data);
  }

  void updateBuffer(
      score::gfx::RenderList& r, QRhiResourceUpdateBatch& res, Slot& slot,
      const PackedOutput* o, const GpuPayload& p, int64_t playhead)
  {
    const bool window = o && windowed(*o);
    const uint64_t serial = o ? o->serial : 0;
    if(serial != slot.serial || !slot.buffer)
    {
      slot.serial = serial;
      slot.windowFirst = -1;
      slot.bytes = o ? heldBytes(*o) : 0;
      ensure(r, slot.buffer, slot.bytes, "Dataset::buffer");
      if(o && slot.buffer && !window && !o->bytes.isEmpty())
      {
        upload(res, slot.buffer, 0, o->bytes.size(), o->bytes.constData());
        node().feed->bufferUploads.fetch_add(1, std::memory_order_relaxed);
      }
    }
    if(!o || !slot.buffer || !window || o->rows <= 0)
      return;

    // The elements of the window that the payload holds: its rows, and for
    // From, the missing ones after the last row of the table
    const auto span = extentRows(o->extent, playhead, o->windowRows, p.tableRows);
    const int64_t n = std::min<int64_t>(o->windowRows, o->rows);
    const int64_t first
        = std::clamp<int64_t>(span.first, o->firstRow, o->firstRow + o->elements - n);
    if(first == slot.windowFirst)
      return;
    slot.windowFirst = first;
    const int64_t at = first - o->firstRow;
    uint32_t s[maxGpuBindings]{};
    int64_t dst[maxGpuBindings]{};
    const int planes = strides(*o, s);
    planeOffsets({s, std::size_t(planes)}, n, {dst, std::size_t(planes)});
    const char* data = o->bytes.constData();
    for(int b = 0; b < planes; b++)
      upload(res, slot.buffer, dst[b], n * s[b], data + o->planes[b].offset + at * s[b]);
    node().feed->bufferWindowUploads.fetch_add(1, std::memory_order_relaxed);
  }

  void updateGeometry(
      score::gfx::RenderList& r, QRhiResourceUpdateBatch& res, Slot& slot,
      const PackedOutput* o, const GpuPayload& p, int64_t playhead)
  {
    const uint64_t serial = o ? o->serial : 0;
    if(serial != slot.serial)
    {
      slot.serial = serial;
      slot.range = {};
      slot.rangeValid = false;
      const auto clear = [&] {
        if(slot.spec.meshes)
          slot.clearedFrame = r.frame;
        slot.spec = {};
      };
      if(!o)
      {
        clear();
        return;
      }
      ensure(r, slot.buffer, o->bytes.size(), "Dataset::vertices");
      if(!slot.buffer)
      {
        clear();
        return;
      }
      if(!o->bytes.isEmpty())
      {
        upload(res, slot.buffer, 0, o->bytes.size(), o->bytes.constData());
        node().feed->geometryUploads.fetch_add(1, std::memory_order_relaxed);
      }

      // A new mesh list for a new pack: its consumers bind the new buffer
      auto meshes = std::make_shared<ossia::mesh_list>();
      auto& mesh = meshes->meshes.emplace_back();
      mesh.buffers.push_back(ossia::geometry::buffer{
          .data = ossia::geometry::gpu_buffer{slot.buffer, int64_t(slot.buffer->size())},
          .dirty = true});
      // A binding per plane, each read from its offset in the one buffer
      for(const auto& plane : o->planes)
      {
        mesh.bindings.push_back({plane.stride, ossia::geometry::binding::per_vertex, 1});
        mesh.input.push_back({0, plane.offset});
      }
      int location = 0;
      for(const auto& a : o->attributes)
      {
        ossia::geometry::attribute attr;
        attr.binding = a.binding;
        attr.location = location++;
        attr.format = decltype(attr.format)(a.format);
        attr.byte_offset = a.offset;
        attr.semantic = ossiaSemantic(a.semantic);
        if(a.semantic == GpuSemantic::Custom)
          attr.name = a.name;
        mesh.attributes.push_back(std::move(attr));
      }
      mesh.topology = topology(o->primitive);
      mesh.cull_mode = ossia::geometry::none;
      mesh.front_face = ossia::geometry::counter_clockwise;
      for(int i = 0; i < 3; i++)
      {
        mesh.bounds.min[i] = o->boundsMin[i];
        mesh.bounds.max[i] = o->boundsMax[i];
      }
      mesh.vertices = 0;
      // Room for the runs of a broken strip: drawn without allocating
      mesh.cpu_draw_commands.reserve(o->runs.size());
      slot.spec.meshes = std::move(meshes);
      if(!slot.spec.filters)
        slot.spec.filters = std::make_shared<ossia::geometry_filter_list>();
    }
    if(!o || !slot.spec.meshes)
      return;

    // Into storage kept from frame to frame: a broken strip does not
    // allocate its runs each frame
    drawRange(
        *o, extentRows(o->extent, playhead, o->windowRows, p.tableRows), slot.nextRange);
    if(slot.rangeValid && slot.nextRange == slot.range)
      return;
    std::swap(slot.range, slot.nextRange);
    const auto& range = slot.range;
    slot.rangeValid = true;
    slot.rangeFrame = r.frame;

    auto& mesh = slot.spec.meshes->meshes[0];
    mesh.cpu_draw_commands.clear();
    const std::size_t planes = std::min(mesh.input.size(), o->planes.size());
    if(range.runs.empty())
    {
      // One range: drawn from an offset into each plane
      for(std::size_t b = 0; b < planes; b++)
        mesh.input[b].byte_offset
            = o->planes[b].offset + int64_t(range.first) * o->planes[b].stride;
      mesh.vertices = int(range.count);
    }
    else
    {
      for(std::size_t b = 0; b < planes; b++)
        mesh.input[b].byte_offset = o->planes[b].offset;
      mesh.vertices = int(range.first + range.count);
      for(auto [first, count] : range.runs)
        mesh.cpu_draw_commands.push_back({count, 1, first, 0, 0});
    }
    mesh.buffers[0].dirty = true;
    slot.spec.meshes->dirty_index++;
    node().feed->geometryRanges.fetch_add(1, std::memory_order_relaxed);
  }

  std::vector<Slot> m_slots;
  uint64_t m_version{};
  int64_t m_frame{-1};
};

class gpu_exec_node final : public Gfx::gfx_exec_node
{
public:
  gpu_exec_node(
      Gfx::GfxExecutionAction& ctx, std::shared_ptr<GpuFeed> feed,
      std::vector<GpuOutputKind> kinds)
      : gfx_exec_node{ctx}
  {
    id = exec_context->ui->register_node(std::make_unique<GpuNode>(std::move(feed), kinds));
    for(auto k : kinds)
    {
      if(k == GpuOutputKind::Buffer)
        add_texture_out();
      else
        add_geometry_out();
    }
  }

  ~gpu_exec_node() override { exec_context->ui->unregister_node(id); }

  std::string label() const noexcept override { return "Dataset GPU"; }
};
}

GpuNode::GpuNode(std::shared_ptr<GpuFeed> f, std::vector<GpuOutputKind> k)
    : feed{std::move(f)}
    , kinds{std::move(k)}
{
  output.reserve(kinds.size());
  for(auto kind : kinds)
    output.push_back(new score::gfx::Port{
        this, {},
        kind == GpuOutputKind::Buffer ? score::gfx::Types::Buffer
                                      : score::gfx::Types::Geometry,
        {}});
}

GpuNode::~GpuNode() = default;

score::gfx::NodeRenderer*
GpuNode::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new GpuRenderer{*this};
}

void GpuNode::update()
{
  // The payload replaced goes back into the buffer: the GUI thread frees it
  // when it publishes the next one.
  feed->payload.consume(current);
  playhead = feed->playhead.load(std::memory_order_relaxed);
}

std::shared_ptr<ossia::graph_node> makeGpuExecNode(
    Gfx::GfxExecutionAction& exec, std::shared_ptr<GpuFeed> feed,
    std::vector<GpuOutputKind> kinds, int32_t& gfxId)
{
  auto n = std::make_shared<gpu_exec_node>(exec, std::move(feed), std::move(kinds));
  gfxId = n->id;
  return n;
}
}
