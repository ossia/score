#pragma once
// What the tests of RenderedRawRaytracePipelineNode share: a geometry
// producer whose triangles the test decides and changes between frames, the
// fixtures of tests/gfx/raytrace/, and where a point of the world lands in a
// read-back image.
//
// The fixtures rtn-basic.rt, rtn-outputs.rt, rtn-manual.rt and
// rtn-accumulate.rt trace orthographic rays along +z over the square
// [-2, 2]^2: launch pixel (x, y) of a W x H image starts at
// ((x + 0.5) / W * 4 - 2, (y + 0.5) / H * 4 - 2). The node's output image is
// copied to a sink without a flip (RawPipelineOutputBlit on Vulkan), and a
// read-back has its origin at the top left: world y = -2 is the top row.
#include <score_test/Gfx.hpp>

#include <Gfx/Graph/CameraMath.hpp>
#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/RenderState.hpp>
#include <Gfx/Graph/RenderedRawRaytracePipelineNode.hpp>
#include <Gfx/Graph/rt/RetireQueue.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <catch2/catch_test_macros.hpp>

#include <QMatrix4x4>

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace score::test::gfx::rtn
{
using RGBA = std::array<int, 4>;

// What the fixtures write.
inline constexpr RGBA kMiss{0, 0, 128, 255};
inline constexpr RGBA kWhite{255, 255, 255, 255};
inline constexpr RGBA kRed{255, 0, 0, 255};
inline constexpr RGBA kGreen{0, 255, 0, 255};
inline constexpr RGBA kBlue{0, 0, 255, 255};

inline QString fixture(const char* file)
{
  return QStringLiteral(GFX_TEST_RAYTRACE_DIR) + QStringLiteral("/") + file;
}
inline QString corpus(const char* file)
{
  return QStringLiteral(GFX_TEST_CORPUS_DIR) + QStringLiteral("/") + file;
}

inline std::string str(const RGBA& c)
{
  return "(" + std::to_string(c[0]) + ", " + std::to_string(c[1]) + ", "
         + std::to_string(c[2]) + ", " + std::to_string(c[3]) + ")";
}

inline bool close(const RGBA& a, const RGBA& b, int tol = 2)
{
  for(int i = 0; i < 4; i++)
    if(std::abs(a[i] - b[i]) > tol)
      return false;
  return true;
}

inline RGBA pixel(const ReadbackImage& img, int x, int y)
{
  if(!img.valid() || x < 0 || y < 0 || x >= img.width || y >= img.height)
    return {-1, -1, -1, -1};
  const auto p = img.at(x, y);
  return {p[0], p[1], p[2], p[3]};
}

/// The pixel whose ray starts closest to (x, y) of the orthographic view
/// [-extent, extent]^2.
inline RGBA world(const ReadbackImage& img, double x, double y, double extent = 2.)
{
  return pixel(
      img, int(std::floor((x + extent) / (2. * extent) * img.width)),
      int(std::floor((y + extent) / (2. * extent) * img.height)));
}

inline void check(
    const ReadbackImage& img, double x, double y, const RGBA& expected, int tol = 2)
{
  const RGBA got = world(img, x, y);
  INFO("at (" << x << ", " << y << "): got " << str(got) << ", expected " << str(expected));
  CHECK(close(got, expected, tol));
}

// -----------------------------------------------------------------------------
// Triangles.

struct TriMesh
{
  std::vector<float> positions; // x, y, z per vertex
  std::vector<uint32_t> indices; // empty: every three vertices are a triangle
  // What the geometry declares of its faces: none are culled and the front
  // ones are counter-clockwise, unless said otherwise.
  bool cullBack{false};
  bool clockwiseFront{false};
  // A mesh the ray tracing node cannot trace, and has to leave out without
  // harm to the others: declared as a strip; without a position attribute;
  // positions declared as two floats; a position stride that is not a
  // multiple of four bytes; an index count larger than the index buffer;
  // indices in a QRhi buffer next to positions on the CPU; positions, or
  // indices, said to start before their buffer does.
  enum Defect
  {
    Sound,
    Strip,
    NoPosition,
    Vec2Positions,
    OddStride,
    ShortIndexBuffer,
    IndicesOnGpu,
    NegativePositionOffset,
    NegativeIndexOffset
  };
  Defect defect{Sound};
};

/// An axis-aligned rectangle of the plane z, two triangles, indexed.
inline TriMesh rect(float cx, float cy, float hw, float hh, float z = 0.f)
{
  TriMesh m;
  m.positions = {cx - hw, cy - hh, z, cx + hw, cy - hh, z,
                 cx + hw, cy + hh, z, cx - hw, cy + hh, z};
  m.indices = {0, 1, 2, 0, 2, 3};
  return m;
}

/// The same rectangle as six vertices, without indices.
inline TriMesh rectSoup(float cx, float cy, float hw, float hh, float z = 0.f)
{
  const TriMesh r = rect(cx, cy, hw, hh, z);
  TriMesh m;
  for(uint32_t i : r.indices)
    m.positions.insert(
        m.positions.end(), r.positions.begin() + i * 3, r.positions.begin() + i * 3 + 3);
  return m;
}

// -----------------------------------------------------------------------------
// A geometry producer: one ossia::geometry per TriMesh, in CPU buffers or in
// QRhi buffers. The test changes `meshes` and calls changed() between
// frames: the next frame publishes a new mesh list with new buffers, or, with
// `inPlace`, rewrites the buffers already published (a CPU buffer is marked
// dirty; a QRhi buffer is uploaded again, which nothing downstream is told).
// The marks stay until a reader takes them, or, with `marksOneFrame`, until
// the producer's next frame: what the producers built on avendish do.

struct GeometrySourceNode final : score::gfx::ProcessNode
{
  std::vector<TriMesh> meshes;
  bool gpu{};
  bool inPlace{};
  // With inPlace: the indices are written again too. false: a producer that
  // deforms a surface, and leaves its triangles what they are.
  bool rewriteIndices{true};
  // Says when it writes its QRhi buffers (RenderList::noteBufferContent). Off:
  // a producer that writes through QRhi and tells nothing.
  bool vouches{};
  // The marks of the CPU buffers are for the frame in which they were made
  // or rewritten: the producer clears them in its next frame.
  bool marksOneFrame{};
  // With inPlace: a rewrite also moves the mesh list's change counter, as
  // the producers built on avendish do (geometry_outputs_storage::upload).
  // The marks are cleared by whichever rasterizer uploads the mesh first;
  // the counter is what every other reader of the frame can still see.
  bool countsWrites{};
  int64_t version{1};

  // Published on the first mesh as an auxiliary storage buffer.
  std::string auxName;
  std::vector<float> aux;
  // Published on the first mesh as the `camera` auxiliary: CameraUBOData.
  std::vector<score::gfx::CameraUBOData> cameras;
  // Published on the first mesh as auxiliaries, each in a QRhi buffer of this
  // node's renderer that goes on after what is published. `offset` and `size`
  // (0: the rest of the buffer) are published again in every frame, in the
  // same mesh list and without a word: a producer that changes the extent of
  // what it publishes, and nothing else.
  struct Block
  {
    std::string name;
    std::vector<float> data;
    int64_t offset{};
    int64_t size{};
  };
  std::vector<Block> blocks;
  // Published on the first mesh as an auxiliary texture of that name: 4 x 4
  // texels of textureColor, in a texture this node's renderer owns and
  // releases with its state.
  std::string textureName;
  std::array<uint8_t, 4> textureColor{0, 255, 0, 255};

  // The first mesh as draw commands, one per topology, that share its indices
  // out evenly: a batch as the Scene Preprocessor publishes it.
  std::vector<uint32_t> commandTopologies;

  explicit GeometrySourceNode(std::vector<TriMesh> m = {}, bool on_gpu = false)
      : meshes{std::move(m)}
      , gpu{on_gpu}
  {
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Geometry, {}});
  }

  void changed() { version++; }

  score::gfx::NodeRenderer*
  createRenderer(score::gfx::RenderList&) const noexcept override;
};

struct GeometrySourceRenderer final : score::gfx::NodeRenderer
{
  const GeometrySourceNode& src;
  std::vector<QRhiBuffer*> owned;
  QRhiTexture* texture{};
  ossia::geometry_spec m_spec;
  int64_t built{-1};
  int64_t writtenFrame{-1};

  explicit GeometrySourceRenderer(const GeometrySourceNode& n)
      : NodeRenderer{n}
      , src{n}
  {
  }

  ossia::geometry::buffer makeBuffer(
      score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res, const void* data,
      int64_t size, QRhiBuffer::UsageFlags usage)
  {
    if(!src.gpu)
    {
      std::shared_ptr<void> copy(new char[size], std::default_delete<char[]>());
      std::memcpy(copy.get(), data, size);
      return {.data = ossia::geometry::cpu_buffer{std::move(copy), size},
              .dirty = src.marksOneFrame};
    }
    auto* b = renderer.state.rhi->newBuffer(
        QRhiBuffer::Static, usage | QRhiBuffer::StorageBuffer, quint32(size));
    b->setName("GeometrySourceNode");
    b->create();
    res.uploadStaticBuffer(b, 0, quint32(size), data);
    if(src.vouches)
      score::gfx::RenderList::noteBufferContent(b);
    owned.push_back(b);
    return {.data = ossia::geometry::gpu_buffer{b, size}};
  }

  void rebuild(score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res)
  {
    built = src.version;

    // Same shape as what is published: rewrite it where it is.
    if(src.inPlace && m_spec.meshes && m_spec.meshes->meshes.size() == src.meshes.size())
    {
      bool same = true;
      for(std::size_t i = 0; same && i < src.meshes.size(); i++)
      {
        const auto& g = m_spec.meshes->meshes[i];
        same = g.vertices == int(src.meshes[i].positions.size() / 3)
               && g.indices == int(src.meshes[i].indices.size());
      }
      if(same)
      {
        for(std::size_t i = 0; i < src.meshes.size(); i++)
        {
          auto& g = m_spec.meshes->meshes[i];
          const auto& sm = src.meshes[i];
          const auto write = [&](ossia::geometry::buffer& b, const void* data, int64_t n) {
            if(auto* c = ossia::get_if<ossia::geometry::cpu_buffer>(&b.data))
            {
              std::memcpy(c->raw_data.get(), data, n);
              b.dirty = true;
            }
            else if(auto* gp = ossia::get_if<ossia::geometry::gpu_buffer>(&b.data))
            {
              res.uploadStaticBuffer(
                  static_cast<QRhiBuffer*>(gp->handle), 0, quint32(n), data);
              if(src.vouches)
                score::gfx::RenderList::noteBufferContent(
                    static_cast<QRhiBuffer*>(gp->handle));
            }
          };
          write(g.buffers[0], sm.positions.data(), int64_t(sm.positions.size() * 4));
          if(!sm.indices.empty() && src.rewriteIndices)
            write(g.buffers[1], sm.indices.data(), int64_t(sm.indices.size() * 4));
        }
        // The auxiliaries of the first mesh, where they are too, when they
        // have the size they had: marked dirty only when their bytes differ.
        if(!m_spec.meshes->meshes.empty())
        {
          auto& g = m_spec.meshes->meshes[0];
          const auto rewrite = [&](std::string_view name, const void* data, int64_t size) {
            const auto* aux = g.find_auxiliary(name);
            if(!aux || aux->buffer < 0 || aux->buffer >= int(g.buffers.size()))
              return;
            auto& b = g.buffers[aux->buffer];
            auto* c = ossia::get_if<ossia::geometry::cpu_buffer>(&b.data);
            if(!c || c->byte_size != size || std::memcmp(c->raw_data.get(), data, size) == 0)
              return;
            std::memcpy(c->raw_data.get(), data, size);
            b.dirty = true;
          };
          if(!src.auxName.empty() && !src.aux.empty())
            rewrite(src.auxName, src.aux.data(), int64_t(src.aux.size() * sizeof(float)));
          if(!src.cameras.empty())
            rewrite(
                "camera", src.cameras.data(),
                int64_t(src.cameras.size() * sizeof(score::gfx::CameraUBOData)));
        }
        if(src.countsWrites)
          m_spec.meshes->dirty_index++;
        return;
      }
    }

    for(auto* b : owned)
      renderer.releaseBuffer(b);
    owned.clear();

    auto list = std::make_shared<ossia::mesh_list>();
    for(const auto& sm : src.meshes)
    {
      ossia::geometry g;
      g.vertices = int(sm.positions.size() / 3);
      g.topology = ossia::geometry::triangles;
      g.cull_mode = sm.cullBack ? ossia::geometry::back : ossia::geometry::none;
      g.front_face = sm.clockwiseFront ? ossia::geometry::clockwise
                                       : ossia::geometry::counter_clockwise;
      g.buffers.push_back(makeBuffer(
          renderer, res, sm.positions.data(), int64_t(sm.positions.size() * 4),
          QRhiBuffer::VertexBuffer));
      g.bindings.push_back({.byte_stride = 12});
      g.input.push_back({.buffer = 0, .byte_offset = 0});
      ossia::geometry::attribute attr;
      attr.binding = 0;
      attr.location = 0;
      attr.format = ossia::geometry::attribute::float3;
      attr.semantic = ossia::attribute_semantic::position;
      g.attributes.push_back(attr);
      if(!sm.indices.empty())
      {
        if(sm.defect == TriMesh::IndicesOnGpu && !src.gpu)
        {
          auto* b = renderer.state.rhi->newBuffer(
              QRhiBuffer::Static, QRhiBuffer::IndexBuffer | QRhiBuffer::StorageBuffer,
              quint32(sm.indices.size() * 4));
          b->setName("GeometrySourceNode::indices");
          b->create();
          res.uploadStaticBuffer(b, 0, quint32(sm.indices.size() * 4), sm.indices.data());
          owned.push_back(b);
          g.buffers.push_back(
              {.data = ossia::geometry::gpu_buffer{b, int64_t(sm.indices.size() * 4)}});
        }
        else
        {
          g.buffers.push_back(makeBuffer(
              renderer, res, sm.indices.data(), int64_t(sm.indices.size() * 4),
              QRhiBuffer::IndexBuffer));
        }
        g.index.buffer = 1;
        g.index.format = decltype(g.index)::uint32;
        g.indices = int(sm.indices.size());
      }
      switch(sm.defect)
      {
        case TriMesh::Strip:
          g.topology = ossia::geometry::triangle_strip;
          break;
        case TriMesh::NoPosition:
          g.attributes[0].semantic = ossia::attribute_semantic::normal;
          break;
        case TriMesh::Vec2Positions:
          g.attributes[0].format = ossia::geometry::attribute::float2;
          break;
        case TriMesh::OddStride:
          g.bindings[0].byte_stride = 14;
          break;
        case TriMesh::ShortIndexBuffer:
          g.indices = int(sm.indices.size()) + 3;
          break;
        case TriMesh::NegativePositionOffset:
          g.input[0].byte_offset = -12;
          break;
        case TriMesh::NegativeIndexOffset:
          g.index.byte_offset = -4;
          break;
        default:
          break;
      }
      list->meshes.push_back(std::move(g));
    }

    // The auxiliaries travel on the first mesh, always in CPU buffers: the
    // consumer uploads them.
    if(!list->meshes.empty())
    {
      auto& g = list->meshes[0];
      const auto cpu = [&](const void* data, int64_t size) {
        std::shared_ptr<void> copy(new char[size], std::default_delete<char[]>());
        std::memcpy(copy.get(), data, size);
        g.buffers.push_back({.data = ossia::geometry::cpu_buffer{std::move(copy), size}});
        return int(g.buffers.size()) - 1;
      };
      if(const auto n = uint32_t(src.commandTopologies.size()))
      {
        const uint32_t each = uint32_t(g.indices) / n;
        for(uint32_t c = 0; c < n; c++)
          g.cpu_draw_commands.push_back(
              {.index_or_vertex_count = each, .instance_count = 1,
               .first_index_or_vertex = c * each, .base_vertex = 0, .first_instance = c});
        const int64_t size = int64_t(n * sizeof(uint32_t));
        g.auxiliary.push_back(
            {.name = "draw_topologies", .buffer = cpu(src.commandTopologies.data(), size),
             .byte_offset = 0, .byte_size = size});
      }
      if(!src.auxName.empty() && !src.aux.empty())
      {
        const int64_t size = int64_t(src.aux.size() * sizeof(float));
        g.auxiliary.push_back(
            {.name = src.auxName, .buffer = cpu(src.aux.data(), size), .byte_offset = 0,
             .byte_size = size});
      }
      if(!src.cameras.empty())
      {
        const int64_t size = int64_t(src.cameras.size() * sizeof(score::gfx::CameraUBOData));
        g.auxiliary.push_back(
            {.name = "camera", .buffer = cpu(src.cameras.data(), size), .byte_offset = 0,
             .byte_size = size});
      }
      for(const auto& block : src.blocks)
      {
        const auto size = quint32(block.data.size() * sizeof(float));
        auto* b = renderer.state.rhi->newBuffer(
            QRhiBuffer::Static, QRhiBuffer::StorageBuffer | QRhiBuffer::UniformBuffer,
            size);
        b->setName("GeometrySourceNode::block");
        b->create();
        res.uploadStaticBuffer(b, 0, size, block.data.data());
        owned.push_back(b);
        g.buffers.push_back({.data = ossia::geometry::gpu_buffer{b, size}});
        g.auxiliary.push_back(
            {.name = block.name, .buffer = int(g.buffers.size()) - 1,
             .byte_offset = block.offset, .byte_size = block.size});
      }
      if(!src.textureName.empty())
      {
        if(!texture)
        {
          texture = renderer.state.rhi->newTexture(QRhiTexture::RGBA8, QSize{4, 4}, 1, {});
          texture->setName("GeometrySourceNode::texture");
          texture->create();
          QByteArray texels(4 * 4 * 4, Qt::Uninitialized);
          for(int i = 0; i < 16; i++)
            std::memcpy(texels.data() + i * 4, src.textureColor.data(), 4);
          res.uploadTexture(
              texture, QRhiTextureUploadDescription{QRhiTextureUploadEntry{
                           0, 0, QRhiTextureSubresourceUploadDescription{texels}}});
        }
        g.auxiliary_textures.push_back({.name = src.textureName, .native_handle = texture});
      }
    }

    list->dirty_index = src.version;
    m_spec.meshes = std::move(list);
    if(!m_spec.filters)
      m_spec.filters = std::make_shared<ossia::geometry_filter_list>();
  }

  // A renderer enters and leaves a running render list through initState /
  // releaseState (Graph.cpp, the incremental paths), not init / release.
  void initState(score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res) override
  {
    rebuild(renderer, res);
    writtenFrame = renderer.frame;
    m_initialized = true;
  }
  void init(score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res) override
  {
    initState(renderer, res);
  }

  void update(
      score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res,
      score::gfx::Edge*) override
  {
    if(built != src.version)
    {
      rebuild(renderer, res);
      writtenFrame = renderer.frame;
    }
    else if(src.marksOneFrame && writtenFrame != renderer.frame && m_spec.meshes)
    {
      for(auto& g : m_spec.meshes->meshes)
        for(auto& b : g.buffers)
          b.dirty = false;
    }
    if(m_spec.meshes && !m_spec.meshes->meshes.empty())
      for(const auto& block : src.blocks)
        for(auto& aux : m_spec.meshes->meshes[0].auxiliary)
          if(aux.name == block.name)
          {
            aux.byte_offset = block.offset;
            aux.byte_size = block.size;
          }
  }

  void runInitialPasses(
      score::gfx::RenderList& renderer, QRhiCommandBuffer&, QRhiResourceUpdateBatch*&,
      score::gfx::Edge& edge) override
  {
    auto* sink = edge.sink;
    if(!m_spec.meshes || !sink || !sink->node)
      return;
    auto rn_it = sink->node->renderedNodes.find(&renderer);
    if(rn_it == sink->node->renderedNodes.end())
      return;
    auto it = std::find(sink->node->input.begin(), sink->node->input.end(), sink);
    if(it == sink->node->input.end())
      return;
    rn_it->second->process(int(it - sink->node->input.begin()), m_spec, edge.source);
  }

  void
  runRenderPass(score::gfx::RenderList&, QRhiCommandBuffer&, score::gfx::Edge&) override
  {
  }
  void removeOutputPass(score::gfx::RenderList&, score::gfx::Edge&) override { }
  void releaseState(score::gfx::RenderList& r) override
  {
    for(auto* b : owned)
      r.releaseBuffer(b);
    owned.clear();
    if(texture)
    {
      texture->deleteLater();
      texture = nullptr;
    }
    m_spec = {};
    built = -1;
    m_initialized = false;
  }
  void release(score::gfx::RenderList& r) override { releaseState(r); }
};

inline score::gfx::NodeRenderer*
GeometrySourceNode::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new GeometrySourceRenderer{*this};
}

// -----------------------------------------------------------------------------
// The renderer of a ray tracing node in the (only) render list of sink 0, or
// in whichever render list has one.

inline score::gfx::RenderedRawRaytracePipelineNode* rtRenderer(score::gfx::Node& n)
{
  for(auto& [rl, r] : n.renderedNodes)
    if(auto* p = dynamic_cast<score::gfx::RenderedRawRaytracePipelineNode*>(r))
      return p;
  return nullptr;
}

inline score::gfx::RenderedRawRaytracePipelineNode::Stats rtStats(score::gfx::Node& n)
{
  if(auto* r = rtRenderer(n))
    return r->stats();
  score::gfx::RenderedRawRaytracePipelineNode::Stats none;
  none.refusal = "the node has no renderer";
  return none;
}

/// Why a ray tracing test cannot run on the device behind `p`'s first sink;
/// empty when it can.
inline std::string rtUnavailable(GfxPipeline& p)
{
  auto st = p.sink(0)->renderState();
  if(!st || !st->rhi)
    return "the sink has no QRhi";
  if(st->rhi->backend() != QRhi::Vulkan)
    return "ray tracing pipelines are Vulkan only, and this run is for another backend "
           "(SCORE_TEST_API)";
#if !defined(SCORE_HAS_VULKAN_RAYTRACING)
  return "built without SCORE_HAS_VULKAN_RAYTRACING: Vulkan headers 1.4.304 or newer "
         "are needed (point Vulkan_INCLUDE_DIR at a Vulkan SDK)";
#else
  if(!st->caps.rayTracing.available)
    return "RenderState::caps.rayTracing.available is false: the device was not created "
           "with the ray tracing extensions (no such GPU, no shared VkDevice, or "
           "SCORE_GFX_NO_RAYTRACING)";
  return {};
#endif
}

// -----------------------------------------------------------------------------
// Objects a retire queue was destroyed with: every native object of the node
// goes through the render list's queue, which is drained when the list is
// released. Counted for the whole process; a test asserts it stayed at zero.

inline std::atomic<std::size_t>& leakedObjects()
{
  static std::atomic<std::size_t> n{0};
  return n;
}

inline void watchRetireQueues()
{
  score::gfx::RetireQueueLeak::handler = [](std::size_t pending) {
    leakedObjects() += pending;
  };
}

// -----------------------------------------------------------------------------
// Validation-layer messages, as QVulkanInstance logs them, between
// startCapture() and stopCapture(). The two messages every validated run with
// the 1.4.363 layer shows are left out (RT-NATIVE-SLICE-REPORT.md): QRhi
// creates its textures with initialLayout PREINITIALIZED and optimal tiling
// (qrhivulkan.cpp:8056), and the layer remarks on its own settings at level 2.

struct MessageCapture
{
  static inline std::mutex mutex;
  static inline std::vector<std::string> validation;
  static inline std::vector<std::string> node;
  static inline std::size_t allocationRemarks{};
  static inline QtMessageHandler previous{};

  static void handler(QtMsgType t, const QMessageLogContext& c, const QString& m)
  {
    const bool known = m.contains(QLatin1String("VUID-VkImageCreateInfo-initialLayout-12478"))
                       || m.contains(QLatin1String("VALIDATION-SETTINGS"))
                       || (m.contains(QLatin1String("VK_IMAGE_LAYOUT_PREINITIALIZED"))
                           && m.contains(QLatin1String("vkCreateImage")));
    // Not an error either: the best-practices remark that a small buffer has
    // an allocation of its own (RtBuffer does; pooling them is a known next
    // step), whose tenth occurrence comes with a notice that says "VUID".
    const bool allocationRemark = m.contains(QLatin1String("sub-allocated"));
    {
      std::lock_guard lock{mutex};
      if(allocationRemark)
        allocationRemarks++;
      else if(!known
              && (m.contains(QLatin1String("Validation"))
                  || m.contains(QLatin1String("VUID"))
                  || m.contains(QLatin1String("SYNC-HAZARD"))))
      {
        if(validation.size() < 64)
          validation.push_back(m.toStdString());
      }
      if(m.contains(QLatin1String("ray tracing pipeline")))
        node.push_back(m.toStdString());
    }
    if(previous)
      previous(t, c, m);
  }

  static void start()
  {
    {
      std::lock_guard lock{mutex};
      validation.clear();
      node.clear();
      allocationRemarks = 0;
    }
    previous = qInstallMessageHandler(&MessageCapture::handler);
  }
  static void stop() { qInstallMessageHandler(previous); }

  static std::vector<std::string> validationMessages()
  {
    std::lock_guard lock{mutex};
    return validation;
  }
  static std::size_t allocationRemarkCount()
  {
    std::lock_guard lock{mutex};
    return allocationRemarks;
  }
  static std::vector<std::string> nodeMessages()
  {
    std::lock_guard lock{mutex};
    return node;
  }
};
}
