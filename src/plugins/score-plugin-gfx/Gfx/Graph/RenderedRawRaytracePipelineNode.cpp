#include <Gfx/Graph/RenderedRawRaytracePipelineNode.hpp>

#include <Gfx/Graph/GeometryTopology.hpp>
#include <Gfx/Graph/ISFVisitors.hpp>
#include <Gfx/Graph/PipelineStateHelpers.hpp>
#include <Gfx/Graph/RenderedISFSamplerUtils.hpp>
#include <Gfx/Graph/Utils.hpp>
#include <Gfx/Graph/rt/RtRenderList.hpp>

#include <score/tools/Debug.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/hash.hpp>
#include <ossia/detail/math.hpp>

#include <boost/algorithm/string/predicate.hpp>

#include <QDebug>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QScopeGuard>

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)
#include <Gfx/Graph/rt/RtAccelerationStructure.hpp>
#include <Gfx/Graph/rt/RtDescriptors.hpp>
#include <Gfx/Graph/rt/RtGpuTimer.hpp>
#include <Gfx/Graph/rt/RtPipeline.hpp>
#include <Gfx/Graph/rt/RtQRhi.hpp>
#include <Gfx/Graph/rt/RtSceneAccel.hpp>
#include <Gfx/Graph/rt/RtShaderCompiler.hpp>
#define SCORE_RT_NODE 1
#endif

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

namespace score::gfx
{
namespace
{
const ossia::geometry* firstMesh(const ossia::geometry_spec& g) noexcept
{
  return g.meshes && !g.meshes->meshes.empty() ? &g.meshes->meshes[0] : nullptr;
}

// What publishes nothing: the blocks borrowed from a geometry that is gone
// stop reading its buffers.
const ossia::geometry noGeometry{};

// A storage image the stages declare and that could not be created. It would
// be left out of the bindings: every one after it would be another resource's.
const GraphicsStorageImage*
missingStorageImage(const GraphicsStorageResources& storage) noexcept
{
  for(const auto& image : storage.images)
    if((!image.texture || (image.owned && image.persistent && !image.prev))
       && image.binding >= 0
       && image.stages != QRhiShaderResourceBinding::StageFlags{})
      return &image;
  return nullptr;
}

}

#if defined(SCORE_RT_NODE)
namespace
{
// A buffer of the geometry, wherever it lives.
struct SourceBuffer
{
  const void* cpu{};
  QRhiBuffer* gpu{};
  int64_t size{};
  bool dirty{};

  const void* identity() const noexcept { return cpu ? cpu : gpu; }
  explicit operator bool() const noexcept { return identity() != nullptr; }
};

SourceBuffer sourceBuffer(const ossia::geometry& g, int index)
{
  SourceBuffer b;
  if(!ossia::valid_index(index, g.buffers))
    return b;
  const auto& buf = g.buffers[index];
  b.dirty = buf.dirty;
  if(auto* c = ossia::get_if<ossia::geometry::cpu_buffer>(&buf.data))
  {
    b.cpu = c->raw_data.get();
    b.size = c->byte_size;
  }
  else if(auto* gp = ossia::get_if<ossia::geometry::gpu_buffer>(&buf.data))
  {
    b.gpu = static_cast<QRhiBuffer*>(gp->handle);
    if(b.gpu)
      b.size = gp->byte_size > 0 ? std::min<int64_t>(gp->byte_size, b.gpu->size())
                                 : int64_t(b.gpu->size());
  }
  return b;
}

// What identifies the triangles of a mesh: when it changes, the buffers are
// copied again and the bottom levels are made again.
struct MeshKey
{
  const void* vertices{};
  int64_t vertexOffset{};
  uint32_t vertexStride{};
  uint32_t vertexCount{};
  const void* indices{};
  int64_t indexOffset{};
  uint32_t indexCount{};
  int indexFormat{};
  int64_t vertexBytes{};
  int64_t indexBytes{};
  // CPU buffers only: the mesh list's own change counter.
  int64_t dirtyIndex{};
  std::size_t draws{};
  uint64_t drawsHash{};
  bool gpu{};
  bool opaque{};
  // Boxes, not triangles: `vertices` is the buffer of the boxes, vertexCount
  // how many, vertexStride the 24 bytes of one. hitGroup: the hit group whose
  // intersection stage decides what is in them.
  bool procedural{};
  int hitGroup{};

  bool valid() const noexcept { return vertices != nullptr; }
  bool operator==(const MeshKey&) const noexcept = default;
};

// The triangles of a mesh as the acceleration structure build wants them.
struct MeshSource
{
  MeshKey key;
  SourceBuffer vertices;
  SourceBuffer indices;
  // Why the mesh cannot be traced; empty when it can.
  const char* refusal{};
};

MeshSource describeMesh(const ossia::geometry& g, int64_t listDirtyIndex)
{
  MeshSource s;
  // Strips and fans share vertices between triangles: read as a list they
  // are other triangles. Points and lines are read as a triangle list, which
  // is what a raw raster draws them as by default (its MODE 0), and what a
  // compute shader's geometry is when it leaves TOPOLOGY out. The points and
  // lines of a scene, which are commands of a batch of triangles
  // (drawTopologies), are not traced.
  if(g.topology == ossia::geometry::triangle_strip
     || g.topology == ossia::geometry::triangle_fan)
  {
    s.refusal = "its topology is a triangle strip or fan, not a triangle list";
    return s;
  }
  const auto* pos = g.find(ossia::attribute_semantic::position);
  if(!pos)
  {
    s.refusal = "it has no position attribute";
    return s;
  }
  using A = ossia::geometry::attribute;
  if(pos->format != A::float3 && pos->format != A::float4)
  {
    s.refusal = "its positions are not vec3 or vec4 of 32-bit floats";
    return s;
  }
  int bufferIndex = pos->binding;
  int64_t offset = pos->byte_offset;
  if(ossia::valid_index(pos->binding, g.input))
  {
    bufferIndex = g.input[pos->binding].buffer;
    offset += g.input[pos->binding].byte_offset;
  }
  uint32_t stride = pos->format == A::float3 ? 12u : 16u;
  if(ossia::valid_index(pos->binding, g.bindings)
     && g.bindings[pos->binding].byte_stride > 0)
    stride = g.bindings[pos->binding].byte_stride;

  s.vertices = sourceBuffer(g, bufferIndex);
  if(!s.vertices)
  {
    s.refusal = "its position buffer is missing";
    return s;
  }
  // Before the buffer: nothing there is the mesh's.
  if(offset < 0)
  {
    s.refusal = "its position offset is negative";
    return s;
  }
  // The device reads three floats at each vertex, and takes strides that are
  // multiples of four.
  if(stride < 12 || stride % 4 != 0 || offset % 4 != 0)
  {
    s.refusal = "its position stride or offset is not a multiple of four bytes";
    return s;
  }
  const int64_t available = s.vertices.size - offset;
  if(g.vertices <= 0 || available < int64_t(g.vertices - 1) * stride + 12)
  {
    s.refusal = "its position buffer is smaller than its vertex count";
    return s;
  }

  MeshKey& k = s.key;
  k.vertexOffset = offset;
  k.vertexStride = stride;
  k.vertexCount = uint32_t(g.vertices);
  k.vertexBytes = std::min<int64_t>(available, int64_t(g.vertices) * stride);

  if(g.index.buffer >= 0 && g.indices > 0)
  {
    s.indices = sourceBuffer(g, g.index.buffer);
    const int64_t size = g.index.format == decltype(g.index)::uint16 ? 2 : 4;
    if(g.index.byte_offset < 0)
    {
      s.refusal = "its index offset is negative";
      return s;
    }
    if(!s.indices || s.indices.size - g.index.byte_offset < int64_t(g.indices) * size
       || g.index.byte_offset % size != 0)
    {
      s.refusal = "its index buffer is missing or smaller than its index count";
      return s;
    }
    if(bool(s.indices.gpu) != bool(s.vertices.gpu))
    {
      s.refusal = "its positions and indices are not both on the CPU or both on the GPU";
      return s;
    }
    k.indices = s.indices.identity();
    k.indexOffset = g.index.byte_offset;
    k.indexCount = uint32_t(g.indices);
    k.indexFormat = int(g.index.format);
    k.indexBytes = int64_t(g.indices) * size;
  }

  k.gpu = s.vertices.gpu != nullptr;
  k.opaque = g.blend == ossia::geometry::blend_opaque;
  if(!k.gpu)
    k.dirtyIndex = listDirtyIndex;
  k.draws = g.cpu_draw_commands.size();
  for(const auto& c : g.cpu_draw_commands)
  {
    ossia::hash_combine(k.drawsHash, uint64_t(c.index_or_vertex_count));
    ossia::hash_combine(k.drawsHash, uint64_t(c.instance_count));
    ossia::hash_combine(k.drawsHash, uint64_t(c.first_index_or_vertex));
    ossia::hash_combine(k.drawsHash, uint64_t(uint32_t(c.base_vertex)));
  }
  for(const uint32_t t : drawTopologies(g))
    ossia::hash_combine(k.drawsHash, uint64_t(t));
  // Last: a key with vertices is a mesh that can be traced.
  k.vertices = s.vertices.identity();
  return s;
}

// Procedural geometry: a hit group of the shader names the auxiliary buffer
// that holds its boxes (BOXES). A mesh that carries a buffer of that name is
// boxes: six floats each (minimum x, y, z, then maximum), in the space of the
// mesh. Its vertices are not traced. What a ray meets inside a box is decided
// by the intersection stage of that hit group. gl_PrimitiveID is the box.
struct BoxesOfMesh
{
  const ossia::geometry::auxiliary_buffer* buffer{};
  int group{-1};
};

BoxesOfMesh boxesOfMesh(
    const ossia::geometry& g, const isf::raytrace_pipeline& rt, bool anyBoxGroup) noexcept
{
  // Most shaders have no procedural hit group: no name to look for.
  if(!anyBoxGroup)
    return {};
  for(const auto& aux : g.auxiliary)
    for(std::size_t i = 0; i < rt.hit_groups.size(); i++)
      if(!rt.hit_groups[i].boxes.empty() && rt.hit_groups[i].boxes == aux.name)
        return {&aux, int(i)};
  return {};
}

MeshSource describeBoxes(
    const ossia::geometry& g, const ossia::geometry::auxiliary_buffer& aux,
    int64_t listDirtyIndex, int group)
{
  MeshSource s;

  s.vertices = sourceBuffer(g, aux.buffer);
  if(!s.vertices)
  {
    s.refusal = "its box buffer is missing";
    return s;
  }
  const int64_t available = s.vertices.size - aux.byte_offset;
  const int64_t bytes
      = aux.byte_size > 0 ? std::min<int64_t>(aux.byte_size, available) : available;
  if(aux.byte_offset < 0 || aux.byte_offset % 4 != 0 || bytes < 24)
  {
    s.refusal = "its box buffer holds no box (six floats each)";
    return s;
  }

  MeshKey& k = s.key;
  k.procedural = true;
  k.hitGroup = group;
  k.vertexOffset = aux.byte_offset;
  k.vertexStride = 24;
  k.vertexCount = uint32_t(bytes / 24);
  k.vertexBytes = int64_t(k.vertexCount) * 24;
  k.gpu = s.vertices.gpu != nullptr;
  k.opaque = g.blend == ossia::geometry::blend_opaque;
  if(!k.gpu)
    k.dirtyIndex = listDirtyIndex;
  k.vertices = s.vertices.identity();
  return s;
}

// A hash of the bytes a CPU mesh is built from.
uint64_t contentHash(const MeshSource& s) noexcept
{
  const auto bytes = [](uint64_t h, const void* data, int64_t size) {
    const auto* p = static_cast<const unsigned char*>(data);
    // Eight bytes at a time, then the rest: FNV-1a over words.
    int64_t i = 0;
    for(; i + 8 <= size; i += 8)
    {
      uint64_t w;
      std::memcpy(&w, p + i, 8);
      h = (h ^ w) * 0x100000001b3ull;
    }
    for(; i < size; i++)
      h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
  };
  uint64_t h = 0xcbf29ce484222325ull;
  if(s.vertices.cpu)
    h = bytes(
        h, static_cast<const char*>(s.vertices.cpu) + s.key.vertexOffset,
        s.key.vertexBytes);
  if(s.indices.cpu)
    h = bytes(
        h, static_cast<const char*>(s.indices.cpu) + s.key.indexOffset, s.key.indexBytes);
  return h;
}

}

struct RenderedRawRaytracePipelineNode::Native
{
  RenderListRayTracing* shared{};

  isf::raytrace_pipeline rt;
  // A hash of the shader text the stages were made from.
  uint64_t source{0};
  // A hit group of the shader names a buffer of boxes.
  bool anyBoxGroup{false};
  // How the stages were obtained, for the Stats of a renderer that keeps
  // them across initState().
  int precompiledStages{0};
  int compiledStages{0};
  int cachedStages{0};
  double spirvMs{0.};
  double pipelineMs{0.};
  RtPipeline pipeline;
  // The kinds at each binding: what the sets and the pipeline were made for.
  std::vector<RtBinding> layout;
  // One per invocation of the execution model, each with a set per frame
  // slot: an invocation has its own process block.
  std::vector<RtDescriptorSets> sets;

  RtAccelerationStructureBuilder builder;
  // The node's own structures. `tlas`: every mesh of the geometry, for the
  // structures the geometry does not publish. `boxTlas`: the boxes the hit
  // groups declare and nothing else, for the structures whose CONTENT is
  // "boxes"; it sits next to a published scene.
  RtTlas tlas;
  bool tlasBuilt{false};
  RtTlas boxTlas;
  bool boxTlasBuilt{false};
  std::vector<RtInstance> boxInstances;

  // GPU time of the frame's acceleration structure work (scope 0) and of
  // its traces (scope 1).
  RtGpuTimer timer;
  // SCORE_RT_GPU_TIMING=N: a line every N frames with the means since the
  // last one. `frame` is QRhi's time of the whole command buffer.
  int timingEvery{0};
  int timingFrames{0};
  double timingAccel{0.}, timingTrace{0.}, timingFrame{0.};
  int timingAccelN{0}, timingTraceN{0}, timingFrameN{0};

  // Which of the scene's top levels this pipeline traces: the one built for
  // its hit groups (SceneTlasRequest.hpp).
  uint64_t profile{0};
  // Per acceleration structure of the shader, the structure the geometry
  // publishes under that name; null: the node's own, made from the geometry.
  std::vector<std::shared_ptr<RtPublishedTlas>> published;

  // The binding list as rtUseBindings takes it, for the resources it was
  // described from: describing it again is only needed when one of them is
  // another object. Two, because the buffers of a persistent pair change
  // places every frame.
  struct Described
  {
    bool valid{false};
    const QRhiBuffer* renderer{};
    QRhiBuffer* process{};
    QRhiBuffer* material{};
    std::vector<Sampler> samplers;
    RawPipelineBindingList additional;
    std::vector<RtQRhiBinding> bindings;
    // The process block among `bindings`: each invocation has its own.
    int processIndex{-1};
  };
  std::array<Described, 2> described;
  int describedNext{0};
  // The native bindings of one invocation, built every frame into the same
  // storage.
  std::vector<RtBinding> bound;
  // The (buffer, offset) of the boxes already built in this frame.
  ossia::small_vector<std::pair<const void*, int64_t>, 8> boxesSeen;

  // ISF_RT_HIT_STAGES / ISF_RT_HIT_STAGE_SHARE of the structure traced, and
  // what they were computed from: a published structure and its build
  // count, or the node's own instances (null).
  RtHitStageUse hitUse;
  bool hitUseKnown{false};
  const RtPublishedTlas* hitUseOf{};
  uint64_t hitUseBuilds{0};

  struct Mesh
  {
    MeshKey key;
    // Copies of the positions and indices in buffers with a device address.
    RtBuffer vertices;
    RtBuffer indices;
    QRhiBuffer* sourceVertices{};
    QRhiBuffer* sourceIndices{};
    // One per mesh, or one per draw command. Filled in one go (makeMesh):
    // the builder keeps their addresses from addBlas to record() only.
    std::vector<RtAccelerationStructure> blas;
    std::vector<RtBlasGeometry> geometries;
    // The draw command each bottom level is; empty without draw commands.
    std::vector<uint32_t> draw;
    VkGeometryInstanceFlagsKHR instanceFlags{0};
    // The hit group its instances run: the first one for triangles, the
    // procedural one its boxes name.
    int hitGroup{0};
    // Hash of the bytes copied from CPU buffers.
    uint64_t content{};
    // RenderList::bufferContentVersion of the GPU buffers when they were
    // last copied. Not known for one of them: copied every frame.
    uint64_t vertexContent{};
    uint64_t indexContent{};
    bool contentKnown{false};
    bool build{false};
    // The build queued is an update in place: only the positions can have
    // moved since the last one. How many were made since the last build in
    // full: an updated structure keeps the tree of that build, which fits
    // the triangles less and less well as they move.
    bool refit{false};
    uint32_t refits{0};
    // The source the device refused to make structures for: not asked again
    // until it is another.
    MeshKey failed;
    const char* warned{};
    bool topologyNoted{false};
  };
  std::vector<Mesh> meshes;
  std::vector<RtInstance> instances;
  std::array<float, 16> appliedModel{};

  RtDevice& dev() noexcept { return shared->dev; }
  RtRetireQueue& retire() noexcept { return shared->retire; }

  // The hit group of a mesh of triangles: a plain geometry carries none, so
  // the first of the shader that is not procedural.
  int triangleGroup() const noexcept
  {
    for(std::size_t i = 0; i < rt.hit_groups.size(); i++)
      if(rt.hit_groups[i].intersection.empty())
        return int(i);
    return 0;
  }

  void retireMesh(Mesh& m)
  {
    // The bottom levels were referenced by top levels of earlier frames, and
    // the buffers read by their builds: every slot has to come round.
    for(auto& as : m.blas)
      retire().retire(as, RtRetireQueue::AllSlots);
    m.blas.clear();
    m.geometries.clear();
    m.draw.clear();
    retire().retire(m.vertices, RtRetireQueue::AllSlots);
    retire().retire(m.indices, RtRetireQueue::AllSlots);
    m.sourceVertices = nullptr;
    m.sourceIndices = nullptr;
    m.key = {};
    m.build = false;
    m.refit = false;
    m.refits = 0;
  }

  RtBuffer inputBuffer(const void* cpu, int64_t bytes)
  {
    constexpr auto usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    if(cpu)
    {
      RtBuffer b = RtBuffer::create(
          dev(), VkDeviceSize(bytes), usage,
          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 16);
      if(b && b.mapped)
        std::memcpy(b.mapped, cpu, std::size_t(bytes));
      return b;
    }
    return RtBuffer::create(
        dev(), VkDeviceSize(bytes), usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 16);
  }

  // The copies and the bottom levels of `m` for `src`. False with `error`
  // set when the device refuses.
  bool makeMesh(
      Mesh& m, const MeshSource& src, const ossia::geometry& g, Stats& stats,
      std::string& error)
  {
    const MeshKey& k = src.key;
    m.key = k;
    m.vertices = inputBuffer(
        src.vertices.cpu ? static_cast<const char*>(src.vertices.cpu) + k.vertexOffset
                         : nullptr,
        k.vertexBytes);
    if(!m.vertices)
    {
      error = "no memory for a copy of the vertex positions";
      return false;
    }
    if(k.indices)
    {
      m.indices = inputBuffer(
          src.indices.cpu ? static_cast<const char*>(src.indices.cpu) + k.indexOffset
                          : nullptr,
          k.indexBytes);
      if(!m.indices)
      {
        error = "no memory for a copy of the indices";
        return false;
      }
    }
    m.sourceVertices = src.vertices.gpu;
    m.sourceIndices = src.indices.gpu;
    if(!k.gpu)
      stats.cpuUploads++;

    if(k.procedural)
    {
      RtAabbs boxes;
      boxes.data = m.vertices.address;
      boxes.stride = 24;
      boxes.count = k.vertexCount;
      boxes.opaque = k.opaque;
      RtBlasGeometry geo;
      geo.aabbs = {boxes};
      // No triangle to fetch the positions of.
      const RtBlasOptions options{.dynamic = k.gpu, .positionFetch = false};
      auto as = RtAccelerationStructure::createBlas(dev(), geo, options, &error);
      if(!as)
        return false;
      m.blas.push_back(std::move(as));
      m.geometries.push_back(std::move(geo));
      m.instanceFlags = 0;
      m.hitGroup = k.hitGroup;
      m.build = true;
      return true;
    }
    m.hitGroup = triangleGroup();

    const VkIndexType indexType
        = !k.indices ? VK_INDEX_TYPE_NONE_KHR
                     : (k.indexFormat == int(decltype(g.index)::uint16)
                            ? VK_INDEX_TYPE_UINT16
                            : VK_INDEX_TYPE_UINT32);
    const VkDeviceSize indexSize = indexType == VK_INDEX_TYPE_UINT16 ? 2 : 4;

    const auto triangles = [&](uint32_t first, uint32_t count, int64_t baseVertex)
        -> std::optional<RtTriangles> {
      RtTriangles t;
      t.vertexStride = k.vertexStride;
      t.opaque = k.opaque;
      if(baseVertex < 0 || baseVertex >= int64_t(k.vertexCount) || count < 3)
        return std::nullopt;
      if(k.indices)
      {
        if(uint64_t(first) + count > k.indexCount)
          return std::nullopt;
        t.vertices = m.vertices.address + VkDeviceSize(baseVertex) * k.vertexStride;
        t.vertexCount = k.vertexCount - uint32_t(baseVertex);
        t.indices = m.indices.address + VkDeviceSize(first) * indexSize;
        t.indexType = indexType;
      }
      else
      {
        const uint64_t start = uint64_t(first) + uint64_t(baseVertex);
        if(start + count > k.vertexCount)
          return std::nullopt;
        t.vertices = m.vertices.address + VkDeviceSize(start) * k.vertexStride;
        t.vertexCount = count;
      }
      t.triangleCount = count / 3;
      return t;
    };

    // A rebuilt-every-frame bottom level is built fast; one built once is
    // built to be traced fast. Both let the hit stages read the positions of
    // the triangle they hit.
    const RtBlasOptions options{.dynamic = k.gpu, .positionFetch = true};
    const auto add = [&](const RtTriangles& t, std::optional<uint32_t> draw) {
      RtBlasGeometry geo;
      geo.triangles = {t};
      auto as = RtAccelerationStructure::createBlas(dev(), geo, options, &error);
      if(!as)
        return false;
      m.blas.push_back(std::move(as));
      m.geometries.push_back(std::move(geo));
      if(draw)
        m.draw.push_back(*draw);
      return true;
    };

    if(g.cpu_draw_commands.empty())
    {
      const auto t = triangles(0, k.indices ? k.indexCount : k.vertexCount, 0);
      if(!t)
      {
        error = "a mesh has fewer than three vertices";
        return false;
      }
      if(!add(*t, std::nullopt))
        return false;
    }
    else
    {
      const auto topologies = drawTopologies(g);
      for(std::size_t c = 0; c < g.cpu_draw_commands.size(); c++)
      {
        const auto& cmd = g.cpu_draw_commands[c];
        if(cmd.instance_count == 0)
          continue;
        if(c < topologies.size() && topologies[c] != ossia::geometry::triangles)
          continue;
        // A command outside its buffers, or without a triangle, draws
        // nothing here either.
        const auto t = triangles(
            cmd.first_index_or_vertex, cmd.index_or_vertex_count, cmd.base_vertex);
        if(!t)
          continue;
        if(!add(*t, uint32_t(c)))
          return false;
      }
    }

    // Winding and culling as the mesh declares them: the facing a hit stage
    // sees (gl_HitKindEXT) and the ray's cull flags then mean what they mean
    // for the rasterizer. A ray sees as front facing a triangle whose
    // vertices turn counter-clockwise from its origin, in a right-handed
    // space: nothing to say for a mesh whose front faces are that, the
    // facing is flipped for one that declares them clockwise.
    // (TRIANGLE_FRONT_COUNTERCLOCKWISE is another name of that flip, after
    // the left-handed convention it comes from.)
    m.instanceFlags = 0;
    if(g.front_face == ossia::geometry::clockwise)
      m.instanceFlags |= VK_GEOMETRY_INSTANCE_TRIANGLE_FLIP_FACING_BIT_KHR;
    if(g.cull_mode == ossia::geometry::none)
      m.instanceFlags |= VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    m.build = true;
    return true;
  }
};
#else
struct RenderedRawRaytracePipelineNode::Native
{
};
#endif

RenderedRawRaytracePipelineNode::RenderedRawRaytracePipelineNode(
    const ISFNode& node) noexcept
    : score::gfx::NodeRenderer{node}
    , n{const_cast<ISFNode&>(node)}
{
}

RenderedRawRaytracePipelineNode::~RenderedRawRaytracePipelineNode()
{
  // A renderer that leaves a running render list is released through
  // releaseState() and deleted: what releaseState() kept goes now, to the
  // retire queue of that list.
  releaseNative();
}

void RenderedRawRaytracePipelineNode::refuse(std::string why)
{
  if(m_stats.refusal.empty())
    m_stats.refusal = std::move(why);
  // The same reason again (the node is set up again at each resize) is not
  // news; another one is.
  if(m_stats.refusal != m_loggedRefusal)
  {
    m_loggedRefusal = m_stats.refusal;
    qWarning().noquote() << QStringLiteral("score.gfx: ray tracing pipeline: %1 The "
                                           "node renders nothing.")
                                .arg(QString::fromStdString(m_stats.refusal));
  }
  n.reportRefusal(m_stats.refusal);
}

void RenderedRawRaytracePipelineNode::skipFrame(std::string why)
{
  m_stats.skippedTraces++;
  if(why != m_skipCause)
  {
    m_skipCause = std::move(why);
    qWarning().noquote() << QStringLiteral("score.gfx: ray tracing pipeline: a frame "
                                           "is not traced: %1.")
                                .arg(QString::fromStdString(m_skipCause));
  }
}

RawPipelineExpressionInputs RenderedRawRaytracePipelineNode::expressionInputs() const
{
  return RawPipelineExpressionInputs{
      .descriptor = n.descriptor(),
      .inputs = n.input,
      // Port 0 is the Geometry input.
      .firstPorts = port_counts{1, 0, 0},
      .inputSamplers = m_tex.inputSamplers,
      .bufferByteSize = [this](std::string_view name) -> int64_t {
        for(const auto& aux : m_aux.buffers)
          if(aux.name == name)
            return aux.size;
        for(const auto& s : m_storage.ssbos)
          if(s.name == name && s.buffer && s.buffer != m_storage.sentinelBuffer)
            return s.owned ? (int64_t)s.buffer->size() : borrowedBlockSize(s);
        for(const auto& u : m_storage.ubos)
          if(u.name == name && u.buffer && !u.owned
             && u.buffer != m_storage.sentinelUniformBuffer)
            return borrowedBlockSize(u);
        return 0;
      },
      .outputSize = m_expressionOutputSize,
      .renderSize = m_renderSize,
      .context = "RawRaytrace:",
      .cache = &m_expressionCache};
}

int RenderedRawRaytracePipelineNode::resolveIntExpression(
    const std::string& expr, int fallback) const
{
  if(expr.empty())
    return fallback;
  return resolveRawPipelineIntExpression(expressionInputs(), expr, fallback);
}

QSize RenderedRawRaytracePipelineNode::wantedOutputSize(const RenderList& renderer) const
{
  m_renderSize = QSize{
      std::max(1, renderer.state.renderSize.width()),
      std::max(1, renderer.state.renderSize.height())};
  const QSize declared = rawPipelineDeclaredOutputSize(expressionInputs());
  // Brought down to what the device allows: an image it refuses leaves the
  // node without outputs. Said once, where the images are made.
  if(declared.isValid() && !declared.isEmpty())
  {
    const int maxSize = std::max(1, renderer.state.rhi->resourceLimit(QRhi::TextureSizeMax));
    return declared.boundedTo(QSize{maxSize, maxSize});
  }
  const QSize rs = renderer.state.renderSize;
  return QSize{std::max(1, rs.width()), std::max(1, rs.height())};
}

void RenderedRawRaytracePipelineNode::updateInputSamplerFilter(
    const Port& input, const RenderTargetSpecs& spec)
{
  if(!active())
    return;
  score::gfx::updateInputSamplerFilter(m_tex.inputSamplers, node, input, spec);
}

void RenderedRawRaytracePipelineNode::updateInputTexture(
    const Port& input, QRhiTexture* tex, QRhiTexture* depthTex)
{
  if(!active())
    return;
  // Which image-type sampler this port corresponds to. Nothing to patch
  // afterwards: the descriptor set is written from these every frame.
  const int sampler_idx = RawPipelineInputTextures::samplerIndexOfPort(node, input);
  if(sampler_idx >= (int)m_tex.inputSamplers.size())
  {
    m_accumulationRestart = true;
    return;
  }

  // Another texture is another picture, for ACCUMULATION_INDEX. The same one
  // is not: an input that takes its source's texture as it is (STATIC, 3D,
  // array: Flag::GrabsFromSource) is pointed at it again by the render list
  // in every frame, and a shader with such an input (a lookup table) would
  // never accumulate. A texture created again under the same object (its
  // source resized) has another native handle.
  const auto identity = [](QRhiTexture* t) -> std::pair<QRhiTexture*, quint64> {
    return {t, t ? t->nativeTexture().object : 0};
  };
  if(m_inputTextureIdentity.size() < m_tex.inputSamplers.size())
    m_inputTextureIdentity.resize(m_tex.inputSamplers.size());
  if(m_inputTextureIdentity[sampler_idx] != identity(tex))
  {
    m_inputTextureIdentity[sampler_idx] = identity(tex);
    m_accumulationRestart = true;
  }

  score::gfx::retargetSampler(m_tex.inputSamplers[sampler_idx], tex);
  if(depthTex && RawPipelineInputTextures::samplerSlotsOfPort(input) == 2
     && sampler_idx + 1 < (int)m_tex.inputSamplers.size())
  {
    if(m_inputTextureIdentity[sampler_idx + 1] != identity(depthTex))
    {
      m_inputTextureIdentity[sampler_idx + 1] = identity(depthTex);
      m_accumulationRestart = true;
    }
    m_tex.inputSamplers[sampler_idx + 1].texture = depthTex;
  }
}

QRhiTexture* RenderedRawRaytracePipelineNode::textureForOutput(const Port& output)
{
  if(!active() || m_outputs.size() > n.output.size())
    return nullptr;
  // The OUTPUTS ports are the node's last ones: an INPUT the shader writes (a
  // storage buffer, a storage image) has an output port of its own, created
  // before them (isf_input_port_vis).
  const std::size_t first = n.output.size() - m_outputs.size();
  for(std::size_t i = 0; i < m_outputs.size(); i++)
    if(n.output[first + i] == &output)
      return m_outputs[i];
  return nullptr;
}

void RenderedRawRaytracePipelineNode::process(int32_t port, const ossia::transform3d& v)
{
  if(std::memcmp(m_uniforms.modelTransform.matrix, v.matrix, sizeof(v.matrix)) != 0)
  {
    m_uniforms.modelTransform = v;
    m_transformDirty = true;
  }
}

bool RenderedRawRaytracePipelineNode::initNative(
    RenderList& renderer, QRhiResourceUpdateBatch& res)
{
#if defined(SCORE_RT_NODE)
  QRhi& rhi = *renderer.state.rhi;
  auto* shared = renderer.rayTracing();
  SCORE_ASSERT(shared);

  // The layout: what the binding list holds now, the acceleration
  // structures, the outputs. The resources behind the bindings change from
  // frame to frame, their kinds do not.
  const auto layoutNow = [&](const isf::raytrace_pipeline& rt,
                             std::vector<RtBinding>& layout, std::string& error) {
    const auto& samplers = allSamplers();
    buildRawPipelineBindings(
        rhi, res, renderer.state.renderSize, m_slots, (int)samplers.size(), m_storage,
        m_aux, m_tex, nullptr, QRhiShaderResourceBinding::ComputeStage, m_additional);
    const auto bindings = defaultBindingList(
        renderer, TextureRenderTarget{}, m_processUBO, m_uniforms.material, samplers,
        std::span<QRhiShaderResourceBinding>(m_additional.data(), m_additional.size()),
        m_slots.firstSampler, 1);
    const auto described = rtDescribeBindings(
        std::span<const QRhiShaderResourceBinding>(bindings.data(), bindings.size()),
        &error);
    if(described.empty())
      return false;
    layout.clear();
    for(const auto& b : described)
    {
      RtBinding lb;
      lb.binding = b.binding;
      lb.kind = b.kind;
      lb.arrayElement = b.arrayElement;
      layout.push_back(lb);
    }
    for(const auto& as : rt.acceleration_structures)
      layout.push_back(RtBinding::tlas(uint32_t(as.binding), VK_NULL_HANDLE));
    for(int binding : rt.output_bindings)
      layout.push_back(RtBinding::storageImage(uint32_t(binding), VK_NULL_HANDLE));
    return true;
  };

  // What releaseState() kept. The stages, the pipeline, the descriptor sets
  // and the bottom levels do not depend on the size the node draws at: they
  // are the same after a resize, which is what leads here most often. Kept
  // when they were made for this device, from this text, and for the
  // bindings the new resources give.
  const uint64_t source = uint64_t(qHash(n.m_fragmentS));
  if(m_native && (m_native->shared != shared || m_native->source != source))
    releaseNative();
  if(m_native)
  {
    Native& nat = *m_native;
    std::vector<RtBinding> layout;
    std::string error;
    const bool same
        = layoutNow(nat.rt, layout, error) && layout.size() == nat.layout.size()
          && std::equal(
              layout.begin(), layout.end(), nat.layout.begin(),
              [](const RtBinding& a, const RtBinding& b) {
      return a.binding == b.binding && a.kind == b.kind
             && a.arrayElement == b.arrayElement;
    });
    if(same)
    {
      m_stats.precompiledStages = nat.precompiledStages;
      m_stats.compiledStages = nat.compiledStages;
      m_stats.cachedStages = nat.cachedStages;
      m_stats.spirvMs = nat.spirvMs;
      m_stats.pipelineMs = nat.pipelineMs;
      m_stats.nativeKept = true;
      return true;
    }
    releaseNative();
  }

  m_native = std::make_unique<Native>();
  Native& nat = *m_native;
  nat.shared = shared;
  nat.source = source;
  RtDevice& dev = nat.dev();
  nat.timer = RtGpuTimer::create(dev, rhi.resourceLimit(QRhi::FramesInFlight), 2);
  nat.timingEvery = qEnvironmentVariableIntValue("SCORE_RT_GPU_TIMING");

  // --- The stages: parsed again for their text, compiled for this device.
  std::vector<std::string> glsl;
  try
  {
    isf::parser p{
        n.m_fragmentS.toStdString(), isf::parser::ShaderType::RawRaytracePipeline};
    nat.rt = p.data().raytrace;
    glsl = p.raytrace_stages();
  }
  catch(const std::exception& e)
  {
    refuse(std::string{"the shader does not parse: "} + e.what() + ".");
    return false;
  }
  if(glsl.size() != nat.rt.stages.size() || glsl.empty())
  {
    refuse("the shader has no stage to compile.");
    return false;
  }
  nat.anyBoxGroup = ossia::any_of(
      nat.rt.hit_groups, [](const auto& group) { return !group.boxes.empty(); });

  const std::string preamble = isf::raytrace_capability_defines(
      {.invocation_reorder = dev.caps.invocationReorder,
       .opacity_micromap = dev.caps.opacityMicromap,
       .max_recursion_depth = int(dev.caps.maxRayRecursionDepth)});
  // The modules next to the shader file first; the stages that have none
  // are compiled, all at once.
  std::vector<std::vector<uint32_t>> spirv;
  QElapsedTimer initTimer;
  initTimer.start();
  {
    std::vector<RtStageRequest> requests(nat.rt.stages.size());
    for(std::size_t i = 0; i < nat.rt.stages.size(); i++)
    {
      RtStageRequest& req = requests[i];
      req.shaderFile = n.m_shaderFile;
      req.kind = nat.rt.stages[i].kind;
      req.name = nat.rt.stages[i].name;
      req.glsl = glsl[i];
      req.preamble = preamble;
      req.targetEnv = std::string{rtTargetEnv(dev.caps)};
    }
    auto results = rtAcquireSpirvAll(requests);
    for(std::size_t i = 0; i < results.size(); i++)
    {
      RtSpirvResult& result = results[i];
      if(!result)
      {
        // A compiler's messages end with a line break.
        std::string why = result.error;
        while(!why.empty() && (why.back() == '\n' || why.back() == '\r' || why.back() == ' '))
          why.pop_back();
        refuse(
            "no SPIR-V for stage '" + rtStageFileTag(requests[i].kind, requests[i].name)
            + "': " + why + ".");
        return false;
      }
      switch(result.origin)
      {
        case RtSpirvResult::Precompiled:
          m_stats.precompiledStages++;
          break;
        case RtSpirvResult::Cache:
          m_stats.cachedStages++;
          m_stats.compiledStages++;
          break;
        default:
          m_stats.compiledStages++;
          break;
      }
      spirv.push_back(std::move(result.spirv));
    }
  }
  m_stats.spirvMs = double(initTimer.nsecsElapsed()) * 1e-6;

  // The pipeline is created with the depth the shader declares or, when the
  // device traces less deep, with the device's (rtRecursionDepth); tracing
  // deeper than a pipeline was created for is undefined. The stages compiled
  // here have the lower of the two as their MAX_RECURSION_DEPTH (the
  // preamble); precompiled modules are compiled without it, and have the
  // declared one.
  if(const uint32_t depth = rtRecursionDepth(nat.rt, dev.caps);
     nat.rt.max_recursion_depth > 0 && depth < uint32_t(nat.rt.max_recursion_depth))
  {
    const std::string declared = std::to_string(nat.rt.max_recursion_depth);
    if(m_stats.precompiledStages > 0)
    {
      refuse(
          "the shader declares MAX_RECURSION_DEPTH " + declared
          + " and this device traces " + std::to_string(depth)
          + " rays deep at most: its precompiled stages (the .spv files next to it) "
            "trace as deep as the shader declares, which the pipeline this device can "
            "create does not allow. Without those files the stages are compiled for "
            "this device.");
      return false;
    }
    qWarning().noquote()
        << QStringLiteral(
               "score.gfx: ray tracing pipeline: %1 declares MAX_RECURSION_DEPTH %2 and "
               "this device traces %3 rays deep at most: the pipeline is created for %3, "
               "which is the value of MAX_RECURSION_DEPTH in its stages. A stage that "
               "nests traceRayEXT deeper than MAX_RECURSION_DEPTH is not valid.")
               .arg(QFileInfo(n.m_shaderFile).fileName())
               .arg(nat.rt.max_recursion_depth)
               .arg(depth);
  }

  std::string error;
  if(!layoutNow(nat.rt, nat.layout, error))
  {
    refuse("a resource of the shader cannot be bound natively: " + error + ".");
    return false;
  }

  nat.sets.push_back(RtDescriptorSets::create(
      dev, nat.layout, rhi.resourceLimit(QRhi::FramesInFlight), &error));
  if(!nat.sets.back())
  {
    nat.sets.clear();
    refuse("the descriptor sets could not be created: " + error + ".");
    return false;
  }

  if(n.sceneTlasRequest())
    nat.profile = sceneTlasProfile(*n.sceneTlasRequest());

  initTimer.restart();
  nat.pipeline = RtPipeline::create(
      dev, nat.rt, spirv, nat.sets[0].layout, &error, shared->pipelineCache.cache);
  if(!nat.pipeline)
  {
    refuse("the ray tracing pipeline could not be created: " + error + ".");
    return false;
  }
  m_stats.pipelineMs = double(initTimer.nsecsElapsed()) * 1e-6;
  nat.precompiledStages = m_stats.precompiledStages;
  nat.compiledStages = m_stats.compiledStages;
  nat.cachedStages = m_stats.cachedStages;
  nat.spirvMs = m_stats.spirvMs;
  nat.pipelineMs = m_stats.pipelineMs;
  // What the driver compiled goes to the disk now, not when the list ends.
  shared->pipelineCache.storeInBackground(dev);
  if(nat.timingEvery > 0)
    qInfo().noquote().nospace()
        << "[rt-init] " << QFileInfo(n.m_shaderFile).fileName()
        << " stages=" << nat.rt.stages.size() << " precompiled="
        << m_stats.precompiledStages << " cached=" << m_stats.cachedStages
        << " compiled=" << (m_stats.compiledStages - m_stats.cachedStages)
        << " spirv_ms=" << QString::number(m_stats.spirvMs, 'f', 1)
        << " pipeline_ms=" << QString::number(m_stats.pipelineMs, 'f', 1)
        << " pipeline_cache_loaded_bytes=" << shared->pipelineCache.loadedSize;
  return true;
#else
  (void)renderer;
  (void)res;
  return false;
#endif
}

void RenderedRawRaytracePipelineNode::releaseNative()
{
#if defined(SCORE_RT_NODE)
  if(!m_native)
    return;
  Native& nat = *m_native;
  if(nat.shared)
  {
    auto& retire = nat.retire();
    retire.retire(nat.pipeline, nat.pipeline.lastUsedSlot);
    retire.retire(nat.timer, nat.timer.lastUsedSlot);
    for(auto& sets : nat.sets)
      retire.retire(sets, sets.lastUsedSlot);
    nat.tlas.release(retire);
    nat.boxTlas.release(retire);
    nat.builder.release(retire);
    for(auto& m : nat.meshes)
      nat.retireMesh(m);
  }
  m_native.reset();
#else
  m_native.reset();
#endif
}

void RenderedRawRaytracePipelineNode::initState(
    RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  QRhi& rhi = *renderer.state.rhi;
  m_stats = {};
  m_tracedFrame = -1;
  m_outputsWritten = false;
  m_transformDirty = true;
  m_accumulationRestart = true;
  m_accumulationIndex = 0;
  m_accumulationBuffers = 0;
  m_outputSizesKnown = false;
  m_launchesKnown = false;
  m_failedOutputSize = {};
  m_expressionCache.clear();
  m_skipCause.clear();
  m_cpuGeometryTouched = false;
  m_initialized = true;

  // A renderer that ends up refusing keeps nothing of what a previous
  // initState() made.
  const auto dropUnused = qScopeGuard([this] {
    if(!active())
      releaseNative();
    else
      n.reportRefusal({});
  });

  // Where this cannot run at all: nothing is allocated, nothing is drawn.
#if !defined(SCORE_RT_NODE)
  refuse("this build of score has no ray tracing support (it needs Qt 6.6 and Vulkan "
         "headers 1.4.304, or newer, at build time).");
  return;
#else
  if(rhi.backend() != QRhi::Vulkan)
  {
    refuse(
        std::string{"ray tracing pipelines need the Vulkan backend, and this output "
                    "renders with "}
        + rhi.backendName() + ".");
    return;
  }
  if(!renderer.state.caps.rayTracing.available || !renderer.rayTracing())
  {
    refuse("the Vulkan device was not created with the ray tracing extensions (a GPU "
           "or driver without them, no shared device, or SCORE_GFX_NO_RAYTRACING).");
    return;
  }
#endif

  const auto& desc = n.descriptor();
  m_executionMode = parseRawPipelineExecutionMode(desc);
  if(m_executionMode != RawPipelineExecutionMode::Single
     && m_executionMode != RawPipelineExecutionMode::Manual)
  {
    refuse(
        "EXECUTION_MODEL " + desc.execution_model.type
        + " iterates the mips, faces or layers of a render target, which a trace does "
          "not have; use MANUAL with a COUNT and branch on PASSINDEX.");
    return;
  }
  RawPipelineCameraInlet::dropGeometryOfPort(*this, n.cameraInput());

  // The order below is RenderedRawRasterPipelineNode::initState's: the slot
  // numbering needs every sampler, and the AUXILIARY buffers come after the
  // INPUTS storage.
  m_processUBO
      = rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(ProcessUBO));
  m_processUBO->setName("RenderedRawRaytracePipelineNode::m_processUBO");
  // initState runs again when the output is resized: a device short of
  // memory then makes a node that renders nothing, as for its outputs.
  if(!m_uniforms.init(
         rhi, res, n.m_materialSize, n.m_material_data.get(),
         "RenderedRawRaytracePipelineNode::m_materialUBO", nullptr)
     || !m_processUBO->create())
  {
    refuse("a uniform buffer of the node could not be created.");
    return;
  }

  SCORE_ASSERT(m_passes.empty());
  SCORE_ASSERT(m_tex.inputSamplers.empty());
  SCORE_ASSERT(m_tex.audioSamplers.empty());

  m_tex.inputSamplers = initInputSamplers(this->n, renderer, n.input, &desc);
  m_tex.storageImageSamplers = storageImageInputSamplers(desc, n.input, 1);
  m_tex.initGeometryBindings(desc);
  m_tex.rebindFromGeometry(renderer, node, firstMesh(geometry));
  m_tex.audioSamplers = initAudioTextures(renderer, n.m_audio_textures);

  // Emptied here and filled further down (m_aux.init): the expressions
  // evaluated in between see no auxiliary buffer.
  m_aux.buffers.clear();
  m_aux.buffers.reserve(desc.auxiliary.size() + desc.inputs.size());

  m_tex.initAuxiliaryTextures(
      desc, renderer, res,
      [this](const std::string& expr, int fallback) {
        return resolveIntExpression(expr, fallback);
      },
      "RRT_aux_tex_sampler::");

  if(m_slots.firstStorage < 0)
  {
    // With the predicate the stages were generated with: a resource counted
    // on one side only shifts every binding after it.
    m_slots = computeRawPipelineSlots(
        desc, (int)allSamplers().size(), isf::raytrace_visibility);
    collectGraphicsStorageResources(
        desc, m_slots.firstStorage, m_storage, 1, RawPipelineSlots::firstImage,
        isf::raytrace_visibility);
  }
  // A storage image may be sized from the outputs' ($OUTPUT_WIDTH: a
  // quarter-size working image), which do not exist yet.
  m_expressionOutputSize = {};
  m_expressionOutputSize = wantedOutputSize(renderer);
  ensureStorage(renderer, res);
  bindUpstreamBuffers(renderer, n.input, m_storage);
  if(const auto* mesh = firstMesh(geometry))
  {
    bindUpstreamImagesFromGeometry(m_storage, *mesh);
    bindUpstreamBuffersFromGeometry(rhi, res, m_storage, *mesh);
  }
  // Here, a FORMAT this device or this Qt does not have.
  if(const auto* image = missingStorageImage(m_storage))
  {
    refuse(
        "the storage image '" + image->name + "' could not be created (FORMAT '"
        + image->format + "').");
    return;
  }

  m_aux.init(
      desc, rhi, res, geometry,
      [this](const std::string& expr, int fallback) {
        return resolveIntExpression(expr, fallback);
      },
      renderer.state.caps.maxStorageBufferSize);
  if(m_aux.unallocated)
  {
    refuse("a PERSISTENT auxiliary buffer could not be allocated at its SIZE.");
    return;
  }
  m_cameraAux = -1;
  for(std::size_t i = 0; i < m_aux.buffers.size(); i++)
    if(m_aux.buffers[i].is_uniform && m_aux.buffers[i].name == "camera")
    {
      m_cameraAux = int(i);
      break;
    }

  // Which expressions read the size of a buffer ($COUNT_ / $BYTESIZE_): they
  // are evaluated again when one changes size.
  {
    const auto reads_buffers = [](const std::string& e) {
      return e.find("$COUNT_") != std::string::npos
             || e.find("$BYTESIZE_") != std::string::npos;
    };
    m_outputSizeReadsBuffers = rawPipelineOutputSizeReadsBufferSizes(desc);
    m_storageSizesRead = false;
    m_storageSizesReadBuffers = false;
    for(const auto& image : m_storage.images)
      for(const auto& e : {image.width_expression, image.height_expression})
      {
        m_storageSizesRead = m_storageSizesRead || e.find('$') != std::string::npos;
        m_storageSizesReadBuffers = m_storageSizesReadBuffers || reads_buffers(e);
      }
    const auto& model = desc.execution_model;
    m_launchesReadBuffers = reads_buffers(model.count_expression);
    for(const auto& [w, h] : model.launch_sizes)
      m_launchesReadBuffers = m_launchesReadBuffers || reads_buffers(w) || reads_buffers(h);
  }

  if(!initNative(renderer, res))
    return;
  if(!ensureOutputs(renderer, res) && m_outputs.empty())
    return;

  m_blit.init(renderer, res);
}

void RenderedRawRaytracePipelineNode::init(
    RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  initState(renderer, res);
  if(!active())
    return;
  for(auto* out_port : n.output)
    for(auto* edge : out_port->edges)
      addOutputPass(renderer, *edge, res);
}

uint64_t RenderedRawRaytracePipelineNode::expressionKey(
    const RenderList& renderer, bool bufferSizes) const
{
  // Without the size of the outputs, which the expressions this is asked for
  // either give, or read as the size the caller mixes in.
  auto in = expressionInputs();
  in.outputSize = {};
  in.renderSize = renderer.state.renderSize;
  return rawPipelineExpressionKey(in, bufferSizes);
}

namespace
{
#if defined(SCORE_RT_NODE)
// The texture format of an output: RGBA8 for one that declares none, nothing
// for a name this Qt has no format for (the integer ones, before 6.10).
std::optional<QRhiTexture::Format> outputFormat(std::string_view declared)
{
  const auto format = imageFormatFromQualifier(declared);
  if(format == QRhiTexture::RGBA8 && !declared.empty()
     && !boost::algorithm::iequals(declared, "rgba8"))
    return std::nullopt;
  return format;
}
#endif

bool isIntegerFormat(QRhiTexture::Format format) noexcept
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  switch(format)
  {
    case QRhiTexture::R8UI:
    case QRhiTexture::R32UI:
    case QRhiTexture::RG32UI:
    case QRhiTexture::RGBA32UI:
    case QRhiTexture::R8SI:
    case QRhiTexture::R32SI:
    case QRhiTexture::RG32SI:
    case QRhiTexture::RGBA32SI:
      return true;
    default:
      break;
  }
#else
  (void)format;
#endif
  return false;
}
}

bool RenderedRawRaytracePipelineNode::ensureOutputs(
    RenderList& renderer, QRhiResourceUpdateBatch& res)
{
#if defined(SCORE_RT_NODE)
  if(!m_native || !m_stats.refusal.empty())
    return false;

  const auto& outputs = n.descriptor().outputs;
  const std::size_t count = m_native->rt.output_bindings.size();

  // The size comes from expressions, which are parsed each time they are
  // evaluated: they are evaluated again only when something they can read
  // has changed (expressionKey), the sizes of the buffers included when one
  // of them reads those.
  const uint64_t key = expressionKey(renderer, m_outputSizeReadsBuffers) ^ count;
  const bool cached = m_outputSizesKnown && key == m_outputSizesKey;
  if(!cached)
  {
    m_expressionOutputSize = {};
    m_wantedSize = wantedOutputSize(renderer);
    m_outputSizesKey = key;
    m_outputSizesKnown = true;
  }
  const QSize want = m_wantedSize;
  m_expressionOutputSize = want;
  if(!m_outputs.empty() && want == m_outputSize)
    return false;
  // A size the device refused is not asked for again in every frame.
  if(want == m_failedOutputSize)
  {
    m_expressionOutputSize = m_outputSize;
    return false;
  }

  QRhi& rhi = *renderer.state.rhi;
  const QRhiTexture::Flags flags
      = QRhiTexture::UsedWithLoadStore | QRhiTexture::UsedAsTransferSource;
  // The stages declare their images with the FORMATs of the header: an image
  // of another format is not one they can write.
  ossia::small_vector<QRhiTexture::Format, 8> formats;
  for(std::size_t i = 0; i < count; i++)
  {
    const std::string declared = i < outputs.size() ? outputs[i].format : std::string{};
    const auto format = outputFormat(declared);
    if(!format || !rhi.isTextureFormatSupported(*format, flags))
    {
      refuse(
          "the output '" + (i < outputs.size() ? outputs[i].name : std::string{})
          + "' cannot have the FORMAT '" + declared
          + (format ? "': this device does not support it."
                    : "': this build of score has no such texture format (the integer "
                      "ones need Qt 6.10 or newer)."));
      return false;
    }
    formats.push_back(*format);
  }

  // The new images first: when one cannot be created, the node keeps the
  // ones it has, which downstream nodes hold and sample.
  if(const QSize declared = rawPipelineDeclaredOutputSize(expressionInputs());
     declared.isValid() && !declared.isEmpty())
    (void)clampToTextureSizeMax(rhi, declared, "output size");
  std::vector<QRhiTexture*> created;
  created.reserve(count);
  for(std::size_t i = 0; i < count; i++)
  {
    const auto format = formats[i];
    // A cube (CUBEMAP), a volume (DEPTH) or an array (LAYERS) as declared:
    // the stages write it whole, as an imageCube, image3D or image2DArray.
    // A cube's faces are squares, of the outputs' width.
    QRhiTexture* tex{};
    if(i < outputs.size() && outputs[i].is_cubemap)
      tex = rhi.newTexture(
          format, QSize{want.width(), want.width()}, 1, flags | QRhiTexture::CubeMap);
    else if(i < outputs.size() && outputs[i].depth > 1)
      tex = rhi.newTexture(
          format, want.width(), want.height(),
          clampToLimit(rhi, QRhi::TextureSizeMax, outputs[i].depth, "output depth"), 1,
          flags | QRhiTexture::ThreeDimensional);
    else if(i < outputs.size() && outputs[i].layers > 1)
      tex = rhi.newTextureArray(
          format,
          clampToLimit(rhi, QRhi::TextureArraySizeMax, outputs[i].layers, "output layers"),
          want, 1, flags);
    else
      tex = rhi.newTexture(format, want, 1, flags);
    tex->setName("RenderedRawRaytracePipelineNode::output");
    if(!tex->create())
    {
      delete tex;
      for(auto* made : created)
        delete made;
      m_failedOutputSize = want;
      m_expressionOutputSize = m_outputSize;
      const std::string size
          = std::to_string(want.width()) + " x " + std::to_string(want.height());
      if(m_outputs.empty())
        refuse("an output image of " + size + " could not be created.");
      else
        qWarning().noquote()
            << QStringLiteral(
                   "score.gfx: ray tracing pipeline: an output image of %1 could not be "
                   "created; the outputs keep their size of %2 x %3.")
                   .arg(QString::fromStdString(size))
                   .arg(m_outputSize.width())
                   .arg(m_outputSize.height());
      return false;
    }
    created.push_back(tex);
  }
  // Sampled by a node downstream even when the first frames are not traced.
  for(auto* tex : created)
    zeroTexture(rhi, res, *tex);
  releaseOutputs();
  m_outputs = std::move(created);
  m_failedOutputSize = {};
  m_accumulationRestart = true;
  m_outputSize = want;
  m_outputsWritten = false;
  return true;
#else
  (void)renderer;
  (void)res;
  return false;
#endif
}

void RenderedRawRaytracePipelineNode::releaseOutputs()
{
  // QRhi keeps a texture until the frame slot it was last used in comes
  // round: a trace that wrote it told QRhi so (rtUseTexture).
  for(auto* tex : m_outputs)
    tex->deleteLater();
  m_outputs.clear();
  m_outputSize = {};
  m_outputsWritten = false;
}

void RenderedRawRaytracePipelineNode::initBlitPass(RenderList& renderer, Edge& edge)
{
  QRhiTexture* src = textureForOutput(*edge.source);
  if(!src)
    return;
  // (No render target: the sink takes the texture itself.)
  auto rt = renderer.renderTargetForOutput(edge);
  if(!rt.renderTarget)
    return;
  // The copy samples a picture as floats: a volume is not a picture, and the
  // values of an integer format are not colours.
  const bool volume = src->flags() & QRhiTexture::ThreeDimensional;
  if(volume || isIntegerFormat(src->format()))
  {
    if(!ossia::contains(m_unshownOutputs, edge.source))
    {
      m_unshownOutputs.push_back(edge.source);
      const auto& outputs = n.descriptor().outputs;
      const std::size_t i = ossia::find(m_outputs, src) - m_outputs.begin();
      qWarning().noquote()
          << QStringLiteral(
                 "score.gfx: ray tracing pipeline: the output '%1' cannot be shown, or "
                 "read as a 2D picture: it is %2.")
                 .arg(QString::fromStdString(
                     i < outputs.size() ? outputs[i].name : std::string{}))
                 .arg(volume ? QStringLiteral("a 3D image (DEPTH), for an input that "
                                              "declares 3 dimensions")
                             : QStringLiteral("an image of integers (FORMAT %1)")
                                   .arg(QString::fromStdString(
                                       i < outputs.size() ? outputs[i].format
                                                          : std::string{})));
    }
    return;
  }

  QRhiGraphicsPipeline::TargetBlend blend = copyBlendFor(
      n.descriptor(), colorOutputDeclaration(n.descriptor(), n, *edge.source));
  if(rt.texture && !formatSupportsBlending(rt.texture->format()))
    blend = {};

  if(auto pip = m_blit.buildPipeline(renderer, edge, *src, rt, blend); pip.pipeline)
    m_passes.emplace_back(&edge, Pass{rt, pip, nullptr});
}

void RenderedRawRaytracePipelineNode::rebuildBlitPasses(RenderList& renderer)
{
  for(auto& [edge, pass] : m_passes)
    pass.p.release();
  m_passes.clear();
  m_blit.retireSamplers();
  for(auto* out_port : n.output)
    for(auto* edge : out_port->edges)
      initBlitPass(renderer, *edge);
}

void RenderedRawRaytracePipelineNode::addOutputPass(
    RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res)
{
  if(!active())
    return;
  if(ensureOutputs(renderer, res))
    rebuildBlitPasses(renderer);
  if(!hasOutputPassForEdge(edge))
    initBlitPass(renderer, edge);
}

void RenderedRawRaytracePipelineNode::removeOutputPass(RenderList& renderer, Edge& edge)
{
  auto it = ossia::find_if(m_passes, [&](auto& p) { return p.first == &edge; });
  if(it != m_passes.end())
  {
    it->second.p.release();
    m_passes.erase(it);
  }
  m_blit.removeEdge(edge);
}

bool RenderedRawRaytracePipelineNode::hasOutputPassForEdge(Edge& edge) const
{
  return ossia::find_if(m_passes, [&](const auto& p) { return p.first == &edge; })
         != m_passes.end();
}

void RenderedRawRaytracePipelineNode::addInputEdge(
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
}

bool RenderedRawRaytracePipelineNode::storageSizesChanged(const RenderList& renderer)
{
  if(!m_storageSizesRead)
    return false;
  const uint64_t key = expressionKey(renderer, m_storageSizesReadBuffers);
  return std::exchange(m_storageSizesKey, key) != key;
}

void RenderedRawRaytracePipelineNode::ensureStorage(
    RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  ensureStorageResources(
      *renderer.state.rhi, res, renderer, n.descriptor(), m_storage,
      renderer.state.renderSize, [this](const GraphicsStorageImage& e, QSize base) {
        return QSize{
            e.width_expression.empty()
                ? base.width()
                : resolveIntExpression(e.width_expression, base.width()),
            e.height_expression.empty()
                ? base.height()
                : resolveIntExpression(e.height_expression, base.height())};
      });
}

void RenderedRawRaytracePipelineNode::removeInputEdge(RenderList& renderer, Edge& edge)
{
  NodeRenderer::removeInputEdge(renderer, edge);
  if(edge.sink->type == Types::Image)
  {
    const bool hasDepthCompanion
        = (edge.sink->flags & Flag::SamplableDepth) == Flag::SamplableDepth;
    QRhiTexture* depthFallback = hasDepthCompanion ? &renderer.emptyTexture() : nullptr;
    updateInputTexture(*edge.sink, &renderer.emptyTextureFor(*edge.sink), depthFallback);
  }
  else if(edge.sink->type == Types::Geometry && edge.sink->edges.size() <= 1)
  {
    // The last geometry feed of this port is going away (the departing edge
    // is still in the list). The buffers of a GPU-produced mesh are owned by
    // the departing producer's renderer and die with it: forget the geometry,
    // so that the next frame traces an empty scene instead of copying from
    // freed buffers.
    if(edge.sink == n.input[0])
    {
      this->geometry = {};
      this->geometryChanged = true;
    }
  }
}

void RenderedRawRaytracePipelineNode::releaseState(RenderList& r)
{
  if(!m_initialized)
    return;

  // The native state is kept: what follows is initState() on the same list
  // (the size the node draws at changed), which takes it again when it still
  // fits (initNative), or the end of the renderer, which gives it up
  // (release(), the destructor). What it remembers of the resources released
  // below is forgotten.
#if defined(SCORE_RT_NODE)
  if(m_native)
  {
    for(auto& d : m_native->described)
      d.valid = false;
    m_native->published.clear();
    m_native->hitUseKnown = false;
  }
#endif

  releaseAudioTextures(r, n.m_audio_textures);
  for(auto& [edge, pass] : m_passes)
    pass.p.release();
  m_passes.clear();

  m_tex.releaseSamplers();
  m_blit.deleteSamplers();
  m_blit.meshbufs = {}; // Freed in RenderList
  m_blit.mesh = nullptr;

  m_uniforms.release();
  if(m_processUBO)
  {
    m_processUBO->deleteLater();
    m_processUBO = nullptr;
  }
  if(r.state.rhi)
    m_aux.release(*r.state.rhi);
  m_cameraInlet.release();
  m_storage.release(r);
  m_slots.firstStorage = -1;
  m_tex.releaseAuxiliaryTextures();
  m_invocations.release();
  releaseOutputs();
  m_audioTex.reset();
  m_expressionCache.clear();

  m_executionMode = RawPipelineExecutionMode::Single;
  m_initialized = false;
}

void RenderedRawRaytracePipelineNode::release(RenderList& r)
{
  releaseState(r);
  releaseNative();
}

bool RenderedRawRaytracePipelineNode::updateMaterials(
    RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  // The descriptor set is written from m_tex every frame: a changed audio
  // texture needs no patch.
  const bool audioChanged = m_tex.updateAudioTextures(
      m_audioTex, n.m_audio_textures, renderer, n.m_material_data.get(), res,
      [](QRhiSampler*, QRhiTexture*) {});
  if(m_uniforms.hasMaterial() && (materialChanged || audioChanged))
    m_uniforms.uploadMaterial(res, n.m_material_data.get());
  if(materialChanged && n.m_material_data && n.m_materialSize > 0)
  {
    // The controls as this frame's stages read them, for ACCUMULATION_INDEX.
    // Taken here: the pulse of an event input is cleared right after.
    uint64_t h = 0xcbf29ce484222325ull;
    const auto* p = reinterpret_cast<const unsigned char*>(n.m_material_data.get());
    for(int i = 0; i < n.m_materialSize; i++)
      h = (h ^ p[i]) * 0x100000001b3ull;
    m_accumulationControlsNow = h;
  }
  materialChanged = false;
  return audioChanged;
}

void RenderedRawRaytracePipelineNode::updateCameraInlet(
    RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  if(!ossia::valid_index(m_cameraAux, m_aux.buffers))
    return;
  m_cameraInlet.update(
      renderer, res, m_outputSize, m_aux.buffers[m_cameraAux].declared_size,
      "RRT_camera_inlet",
      [&](RawPipelineCameraInlet::Scenes& scenes) {
        if(const int port = n.cameraInput(); port >= 0)
          forEachSceneOnPort(
              port, [&](const ossia::scene_spec& s) { scenes.push_back(s); });
      });
}

void RenderedRawRaytracePipelineNode::update(
    RenderList& renderer, QRhiResourceUpdateBatch& res, Edge* edge)
{
  if(!active())
    return;
  QRhi& rhi = *renderer.state.rhi;
  const auto& desc = n.descriptor();

  RawPipelineCameraInlet::dropGeometryOfPort(*this, n.cameraInput());
  updateMaterials(renderer, res);

  // The INPUTS storage that comes from the input ports and, by name, from
  // the geometry.
  resizeCountedStorage(rhi, res, n.input, desc, m_storage);
  bindUpstreamBuffers(renderer, n.input, m_storage);
  // A storage image adopted from the geometry belongs to its producer: once
  // the geometry is gone, or no longer publishes it, an image of this node
  // takes its place. This node goes on tracing without geometry, and would
  // bind a released texture.
  if(forgetUpstreamImages(m_storage, firstMesh(geometry)))
    ensureStorage(renderer, res);
  const auto* const mesh = firstMesh(geometry);
  if(mesh)
    bindUpstreamImagesFromGeometry(m_storage, *mesh);
  bindUpstreamBuffersFromGeometry(rhi, res, m_storage, mesh ? *mesh : noGeometry);

  if(this->geometryChanged)
  {
    // Only what is found by name is looked up again here. The triangles are
    // compared with what the acceleration structures were built from in
    // runInitialPasses, every frame: this flag is also raised by a buffer
    // that merely stays marked dirty.
    this->geometryChanged = false;

    // A mesh list said to have changed: one of its buffers was marked dirty
    // when it arrived, or it is another list than the last. Remembered for
    // runInitialPasses, which may find the mark gone: whoever uploads the
    // mesh for a rasterizer clears it. Another list may hold the buffers of
    // the last one, rewritten (Merge Geometries makes a list when its input
    // says it changed), with the same counts and the same change counter:
    // nothing else tells that case from an unchanged mesh.
    if(geometry.meshes)
      m_cpuGeometryTouched = true;

    // The textures and the AUXILIARY buffers the geometry publishes by name.
    // Another one of either is another picture, for ACCUMULATION_INDEX.
    const auto rebound = m_tex.rebindFromGeometry(renderer, node, mesh);
    if(rebound.changed || rebound.auxTexturesChanged)
      m_accumulationRestart = true;
    if(mesh)
    {
      m_aux.rematch(renderer, res, *mesh, m_outputSizeReadsBuffers);
      if(m_aux.contentChanged)
        m_accumulationRestart = true;
    }
  }
  // The range of a borrowed buffer, and a name no longer published: every
  // frame. The bindings are built from m_aux in every frame too, there is
  // nothing to patch.
  if(m_aux.follow(
         renderer, res, mesh, m_outputSizeReadsBuffers, renderer.state.renderSize)
     || !m_aux.rangeChanged.empty())
    m_accumulationRestart = true;
  m_aux.rangeChanged.clear();
  m_tex.auxSamplerChanged = false;

  // OUTPUTS.WIDTH / HEIGHT may read inputs: the images follow them, and so
  // do the storage images of this node whose size reads the outputs'.
  const bool outputsChanged = ensureOutputs(renderer, res);
  if(outputsChanged)
    rebuildBlitPasses(renderer);
  if(storageSizesChanged(renderer) || outputsChanged)
    ensureStorage(renderer, res);
  if(!active())
    return;

  updateCameraInlet(renderer, res);

  m_uniforms.beginFrame(n.standardUBO, renderer, m_outputSize);
  forgetSlotsWrittenByShader(renderer.registry(), m_storage, m_aux);

  // The pulse of an event input has been uploaded: the next frame uploads
  // its zero.
  if(n.resetEventPortsAfterFrame())
    this->materialChanged = true;

  // (The persistent pairs change places where the frame is traced,
  // runInitialPasses: a frame that is not traced leaves them as they are.)
}

void RenderedRawRaytracePipelineNode::runInitialPasses(
    RenderList& renderer, QRhiCommandBuffer& cb, QRhiResourceUpdateBatch*& updateBatch,
    Edge& edge)
{
#if defined(SCORE_RT_NODE)
  if(!active() || !m_native || m_outputs.empty())
    return;
  // Once per frame, however many edges leave the node.
  if(m_tracedFrame == renderer.frame)
    return;
  m_tracedFrame = renderer.frame;

  Native& nat = *m_native;
  QRhi& rhi = *renderer.state.rhi;
  RtDevice& dev = nat.dev();
  RtRetireQueue& retire = nat.retire();
  std::string error;

  // --- The structures the geometry publishes, by the name the shader gives
  // them: the Scene Preprocessor's `scene_tlas`, built for this pipeline's
  // hit groups. The node then makes nothing of the geometry itself.
  // A structure of boxes only is always the node's own.
  bool ownGeometry = false;
  bool ownBoxes = false;
  nat.published.assign(nat.rt.acceleration_structures.size(), nullptr);
  {
    const ossia::geometry* first = firstMesh(geometry);
    for(std::size_t i = 0; i < nat.rt.acceleration_structures.size(); i++)
    {
      if(nat.rt.acceleration_structures[i].boxes_only)
      {
        ownBoxes = true;
        continue;
      }
      const auto* as
          = first ? first->find_auxiliary_acceleration_structure(
                        nat.rt.acceleration_structures[i].name, nat.profile)
                  : nullptr;
      if(as && as->handle)
        nat.published[i] = std::static_pointer_cast<RtPublishedTlas>(as->handle);
      else
        ownGeometry = true;
    }
  }
  const bool ownStructure = ownGeometry || ownBoxes;
  m_stats.publishedStructures = 0;
  const RtPublishedTlas* scene = nullptr;
  for(const auto& pub : nat.published)
  {
    if(!pub)
      continue;
    m_stats.publishedStructures++;
    if(!scene)
      scene = pub.get();
    // Its producer makes it usable frame by frame, earlier in this frame's
    // commands. When it has not (it could not build, or was not run), tracing
    // would read a structure nothing vouches for: the outputs keep the last
    // picture.
    if(pub->handle == VK_NULL_HANDLE || pub->usableFrame != renderer.frame)
    {
      m_stats.skippedTraces++;
      return;
    }
  }

  // --- Invocations: each has its own process block and descriptor sets.
  // (The launches' count and sizes are expressions too: evaluated when what
  // they can read has changed, the sizes of the buffers included when one of
  // them says $COUNT_ or $BYTESIZE_.)
  constexpr int maxInvocations = kRawPipelineMaxInvocations;
  int invocations = 1;
  if(m_executionMode == RawPipelineExecutionMode::Manual)
  {
    const uint64_t key
        = expressionKey(renderer, m_launchesReadBuffers)
          ^ (uint64_t(m_outputSize.width()) << 40 | uint64_t(m_outputSize.height()) << 8);
    if(!m_launchesKnown || key != m_launchesKey)
    {
      const auto in = expressionInputs();
      const int count = std::max(1, rawPipelineManualInvocationCount(in));
      bool changed = !m_launchesKnown || count != m_launchCount;
      m_launchCount = count;
      // The sizes of a count that is refused below are not asked for.
      const int sized = std::min(count, maxInvocations);
      if(int(m_launchSizes.size()) != sized)
      {
        m_launchSizes.resize(sized);
        changed = true;
      }
      for(int i = 0; i < sized; i++)
      {
        const QSize launch = rawPipelineManualLaunchSize(in, i, m_outputSize);
        changed = changed || launch != m_launchSizes[i];
        m_launchSizes[i] = launch;
      }
      // Other launches are another picture, for ACCUMULATION_INDEX.
      if(changed)
        m_accumulationRestart = true;
      m_launchesKey = key;
      m_launchesKnown = true;
    }
    invocations = m_launchCount;
    if(invocations > maxInvocations)
    {
      skipFrame(
          "EXECUTION_MODEL COUNT gives " + std::to_string(invocations)
          + " invocations, more than the " + std::to_string(maxInvocations)
          + " a frame runs");
      return;
    }
  }
  const auto launchOf = [&](int i) {
    return m_executionMode == RawPipelineExecutionMode::Manual
                   && std::size_t(i) < m_launchSizes.size()
               ? m_launchSizes[i]
               : m_outputSize;
  };
  for(int i = 0; i < invocations; i++)
  {
    const QSize launch = launchOf(i);
    if(const uint64_t rays = uint64_t(launch.width()) * uint64_t(launch.height());
       dev.caps.maxRayDispatchInvocationCount > 0
       && rays > dev.caps.maxRayDispatchInvocationCount)
    {
      skipFrame(
          "invocation " + std::to_string(i) + " launches "
          + std::to_string(launch.width()) + " x " + std::to_string(launch.height())
          + " rays, more than the device traces at once ("
          + std::to_string(dev.caps.maxRayDispatchInvocationCount) + ")");
      return;
    }
  }

  // Of a size the device has no memory for: tried again at the next size.
  if(const auto* image = missingStorageImage(m_storage))
  {
    skipFrame("the storage image '" + image->name + "' could not be created");
    return;
  }

  // Persistent pairs change places here, once per frame and not on the first
  // one: the trace of this frame reads what the previous trace wrote. A frame
  // that turns out not to be traced puts them back, and asks for what it
  // prepared to be prepared again.
  const bool swapped = n.standardUBO.frameIndex >= 1;
  const auto swapPersistentPairs = [&] {
    m_aux.swapPersistent(true, n.standardUBO.frameIndex);
    swapPersistentSSBOsState(m_storage);
  };
  if(swapped)
    swapPersistentPairs();
  const auto notTraced = [&](std::string why) {
    if(swapped)
      swapPersistentPairs();
    // The top level is made again in the next frame, and the accumulation
    // starts over with it.
    m_transformDirty = true;
    m_accumulationRestart = true;
    nat.hitUseKnown = false;
    skipFrame(std::move(why));
  };

  if(!m_invocations.grow(
         rhi, invocations, nullptr, "RenderedRawRaytracePipelineNode::invocationUBO::",
         "RenderedRawRaytracePipelineNode::invocationSRB::"))
  {
    notTraced("the uniform buffer of an invocation could not be created");
    return;
  }
  while(int(nat.sets.size()) < invocations)
  {
    auto sets = RtDescriptorSets::create(
        dev, nat.layout, rhi.resourceLimit(QRhi::FramesInFlight), &error);
    if(!sets)
    {
      notTraced("the descriptor sets of an invocation could not be created: " + error);
      return;
    }
    nat.sets.push_back(std::move(sets));
  }

  // The binding list of the raw pipelines, built before the native section:
  // an AUXILIARY buffer that lost its producer gets its placeholder here,
  // which is a QRhi upload. The Camera input's buffer takes the place of the
  // geometry's `camera`.
  const auto& samplers = allSamplers();
  {
    auto* batch = updateBatch ? updateBatch : rhi.nextResourceUpdateBatch();
    buildRawPipelineBindings(
        rhi, *batch, renderer.state.renderSize, m_slots, (int)samplers.size(), m_storage,
        m_aux, m_tex, nullptr, QRhiShaderResourceBinding::ComputeStage, m_additional);
    if(m_cameraInlet.active && m_cameraInlet.buffer && m_cameraAux >= 0
       && m_cameraAux < int(m_aux.buffers.size())
       && m_aux.buffers[m_cameraAux].binding >= 0)
    {
      const int binding = m_aux.buffers[m_cameraAux].binding;
      for(auto& b : m_additional)
      {
        auto* d = reinterpret_cast<QRhiShaderResourceBinding::Data*>(&b);
        if(d->binding == binding
           && d->type == QRhiShaderResourceBinding::Type::UniformBuffer)
          b = QRhiShaderResourceBinding::uniformBuffer(
              binding, QRhiShaderResourceBinding::ComputeStage, m_cameraInlet.buffer);
      }
    }

    cb.resourceUpdate(batch);
    updateBatch = nullptr;
  }
  // A placeholder the device refused: the list names no buffer for it.
  if(m_aux.unallocated)
  {
    notTraced("the placeholder of an AUXILIARY buffer could not be created");
    return;
  }

  // What the list binds, as the native side takes it: described again only
  // when a resource of it is another object than in one of the last two
  // descriptions.
  Native::Described* described = nullptr;
  {
    const QRhiBuffer* rendererUBO = &renderer.outputUBO(1);
    const auto sameSamplers = [](const std::vector<Sampler>& a,
                                 const std::vector<Sampler>& b) noexcept {
      if(a.size() != b.size())
        return false;
      for(std::size_t i = 0; i < a.size(); i++)
        if(a[i].sampler != b[i].sampler || a[i].texture != b[i].texture
           || a[i].fallback != b[i].fallback)
          return false;
      return true;
    };
    for(auto& d : nat.described)
      if(d.valid && d.renderer == rendererUBO && d.process == m_processUBO
         && d.material == m_uniforms.material && sameSamplers(d.samplers, samplers)
         && d.additional.size() == m_additional.size()
         && std::equal(d.additional.begin(), d.additional.end(), m_additional.begin()))
      {
        described = &d;
        break;
      }
    if(!described)
    {
      Native::Described& d = nat.described[nat.describedNext];
      nat.describedNext = (nat.describedNext + 1) % int(nat.described.size());
      d.valid = false;
      const auto bindings = defaultBindingList(
          renderer, TextureRenderTarget{}, m_processUBO, m_uniforms.material, samplers,
          std::span<QRhiShaderResourceBinding>(m_additional.data(), m_additional.size()),
          m_slots.firstSampler, 1);
      if(!rtDescribeBindings(
             std::span<const QRhiShaderResourceBinding>(bindings.data(), bindings.size()),
             d.bindings, &error))
      {
        notTraced("a resource of the shader cannot be bound natively: " + error);
        return;
      }
      d.renderer = rendererUBO;
      d.process = m_processUBO;
      d.material = m_uniforms.material;
      d.samplers = samplers;
      d.additional = m_additional;
      d.processIndex = -1;
      for(std::size_t k = 0; k < d.bindings.size(); k++)
        if(d.bindings[k].binding == 1 && d.bindings[k].kind == RtBindingKind::UniformBuffer)
          d.processIndex = int(k);
      d.valid = true;
      described = &d;
    }
    if(described->processIndex < 0)
    {
      notTraced("the process block is not among the bindings");
      return;
    }
  }

  // --- The geometry as acceleration structures: what changed is copied and
  // built again, the rest is kept.
  const auto* list = ownStructure ? geometry.meshes.get() : nullptr;
  const std::size_t meshCount = list ? list->meshes.size() : 0;
  bool tlasDirty = (ownGeometry && !nat.tlasBuilt) || (ownBoxes && !nat.boxTlasBuilt)
                   || (ownStructure && m_transformDirty);
  if(!ownGeometry && nat.tlasBuilt)
  {
    // The node's own structure, from before the geometry published one.
    nat.tlas.release(retire);
    nat.tlasBuilt = false;
  }
  if(!ownBoxes && nat.boxTlasBuilt)
  {
    nat.boxTlas.release(retire);
    nat.boxTlasBuilt = false;
  }
  if(!ownGeometry)
    nat.instances.clear();
  if(!ownBoxes)
    nat.boxInstances.clear();
  // Next to a published scene only the boxes are the node's to build; a
  // buffer of boxes that several meshes of the scene carry is built once.
  nat.boxesSeen.clear();
  while(nat.meshes.size() > meshCount)
  {
    nat.retireMesh(nat.meshes.back());
    nat.meshes.pop_back();
    tlasDirty = true;
  }
  nat.meshes.resize(meshCount);

  // An updated bottom level keeps the tree of its last build in full: after
  // this many updates it is built again.
  constexpr uint32_t refitsBeforeRebuild = 64;

  const int64_t listIndex = list ? list->dirty_index : 0;

  for(std::size_t i = 0; i < meshCount; i++)
  {
    const auto& g = list->meshes[i];
    auto& m = nat.meshes[i];
    const BoxesOfMesh boxesOf = boxesOfMesh(g, nat.rt, nat.anyBoxGroup);
    const auto* boxes = boxesOf.buffer;
    MeshSource src;
    if(boxes)
      src = describeBoxes(g, *boxes, listIndex, boxesOf.group);
    else if(ownGeometry)
      src = describeMesh(g, listIndex);
    bool skipped = !boxes && !ownGeometry;
    if(boxes && !ownGeometry && src.key.valid())
    {
      const std::pair<const void*, int64_t> seen{src.key.vertices, src.key.vertexOffset};
      if(std::find(nat.boxesSeen.begin(), nat.boxesSeen.end(), seen) != nat.boxesSeen.end())
      {
        src = {};
        skipped = true;
      }
      else
        nat.boxesSeen.push_back(seen);
    }
    if(skipped)
    {
      // Not this node's to trace: the scene's structure has it.
      if(m.key.valid())
      {
        nat.retireMesh(m);
        tlasDirty = true;
      }
      m.warned = nullptr;
      m.failed = {};
      continue;
    }
    if(!src.key.valid())
    {
      if(m.key.valid())
      {
        nat.retireMesh(m);
        tlasDirty = true;
      }
      m.failed = {};
      if(src.refusal != m.warned)
      {
        m.warned = src.refusal;
        qWarning().noquote() << "score.gfx: ray tracing pipeline: mesh" << i
                             << "is not traced:" << src.refusal;
      }
      continue;
    }
    m.warned = nullptr;
    if(!boxes && g.topology != ossia::geometry::triangles && !m.topologyNoted)
    {
      m.topologyNoted = true;
      qDebug().noquote() << "score.gfx: ray tracing pipeline: mesh" << i
                         << "declares points or lines; it is traced as a triangle list";
    }
    // What the device refused is not asked for again in every frame.
    if(!m.key.valid() && m.failed.valid() && src.key == m.failed)
      continue;

    // A CPU buffer changes when it is another buffer, or when it is marked
    // dirty and its bytes differ. The mark is raised by whoever rewrites the
    // buffer where it is, and stays until whoever uploads the mesh for a
    // rasterizer takes it (which may have, earlier in this frame:
    // m_cpuGeometryTouched). It is not this node's to take: the list is
    // shared, and a rasterizer after this one in the frame uploads what is
    // marked, and builds its pipelines again when the list's change counter
    // moves. What this node has seen is the hash it keeps: the bytes are
    // hashed in the frames where the geometry is marked (Stats::contentHashes).
    // A producer takes its mark back in the frame after the one it wrote in;
    // one that leaves it has every byte of the mesh read in every frame.
    // A GPU buffer may have been rewritten by its producer without a trace
    // of it here: it is copied and built again every frame, unless its
    // writers say when they write it (RenderList::bufferContentVersion), and
    // then in those frames only.
    const bool flagged
        = !src.key.gpu
          && (src.vertices.dirty || src.indices.dirty || m_cpuGeometryTouched);
    uint64_t vertexContent = 0;
    uint64_t indexContent = 0;
    bool contentKnown = false;
    if(src.key.gpu)
    {
      vertexContent = RenderList::bufferContentVersion(src.vertices.gpu);
      indexContent
          = src.indices.gpu ? RenderList::bufferContentVersion(src.indices.gpu) : 0;
      // Both known, or unknown.
      contentKnown = vertexContent != 0 && (!src.indices.gpu || indexContent != 0);
    }
    bool remake = !(src.key == m.key);
    uint64_t content = 0;
    if(!src.key.gpu && (remake || flagged))
    {
      content = contentHash(src);
      m_stats.contentHashes++;
      remake = remake || content != m.content;
    }
    if(remake)
    {
      nat.retireMesh(m);
      if(!nat.makeMesh(m, src, g, m_stats, error))
      {
        // The other meshes are traced without this one.
        nat.retireMesh(m);
        m.failed = src.key;
        tlasDirty = true;
        qWarning().noquote() << "score.gfx: ray tracing pipeline: mesh" << i
                             << "is not traced: its acceleration structure could not "
                                "be made:"
                             << error.c_str();
        continue;
      }
      m.failed = {};
      m.content = content;
      m.vertexContent = vertexContent;
      m.indexContent = indexContent;
      m.contentKnown = contentKnown;
      tlasDirty = true;
    }
    else if(m.key.gpu
            && (!contentKnown || !m.contentKnown || vertexContent != m.vertexContent
                || indexContent != m.indexContent))
    {
      // Same buffers, same counts, written since the last build. An indexed
      // mesh whose indices are known not to have been written is the same
      // surface, deformed: its structure, created to be updated, is updated in
      // place. Anything else is built in full: boxes and triangles without
      // indices are independent primitives (particles, a soup), which move
      // with no relation to where they were, and a structure updated over
      // such a motion keeps the layout of the first frame and is traversed
      // many times slower (40 times, measured on a flock of boxes).
      const bool sameTriangles
          = !src.key.procedural && src.indices.gpu && contentKnown && m.contentKnown
            && indexContent == m.indexContent;
      m.refit = sameTriangles && m.refits < refitsBeforeRebuild;
      m.refits = m.refit ? m.refits + 1 : 0;
      m.vertexContent = vertexContent;
      m.indexContent = indexContent;
      m.contentKnown = contentKnown;
      m.build = true;
      tlasDirty = true;
    }
  }

  m_cpuGeometryTouched = false;

  if(tlasDirty)
  {
    // One instance per bottom level, with the node's model transform. The
    // custom index is the draw command, or the mesh. (A geometry whose draws
    // have transforms of their own, the Scene Preprocessor's, publishes its
    // own structure, traced above instead of this one.)
    const float* model = m_uniforms.modelTransform.matrix;
    nat.instances.clear();
    nat.boxInstances.clear();
    for(std::size_t i = 0; i < nat.meshes.size(); i++)
    {
      auto& m = nat.meshes[i];
      std::size_t k = 0;
      for(auto& as : m.blas)
      {
        RtInstance inst;
        for(int r = 0; r < 3; r++)
          for(int c = 0; c < 4; c++)
            inst.transform[r][c] = model[c * 4 + r];
        inst.customIndex = (k < m.draw.size() ? m.draw[k] : uint32_t(i)) & 0x00FFFFFFu;
        inst.mask = 0xFF;
        // A plain geometry carries no hit group: its triangles run the first
        // one that takes triangles, its boxes the one they name.
        inst.sbtOffset
            = (uint32_t(m.hitGroup) * uint32_t(std::max(1, nat.rt.hit_record_stride())))
              & 0x00FFFFFFu;
        inst.flags = m.instanceFlags;
        inst.blas = as.address;
        if(ownGeometry)
          nat.instances.push_back(inst);
        if(ownBoxes && m.key.procedural)
          nat.boxInstances.push_back(inst);
        k++;
      }
    }
  }

  // --- ACCUMULATION_INDEX: 0 in a frame traced with something else than the
  // previous one, as far as the node can tell; one more otherwise.
  {
    const auto fnv = [](uint64_t h, const void* data, std::size_t size) {
      const auto* p = static_cast<const unsigned char*>(data);
      for(std::size_t i = 0; i < size; i++)
        h = (h ^ p[i]) * 0x100000001b3ull;
      return h;
    };
    constexpr uint64_t seed = 0xcbf29ce484222325ull;

    // The controls, as the shader reads them (updateMaterials): an event
    // INPUT is in there for the frame of its pulse.
    const uint64_t controls = m_accumulationControlsNow;
    // The cameras of the Camera input.
    const uint64_t camera = m_cameraInlet.active ? m_cameraInlet.contentHash : 0;
    // The structures the geometry publishes: which, of how many instances,
    // from a scene in which state. Not how many times they were built: a
    // scene with a mesh in GPU buffers (a primitive behind a PBR Mesh, a
    // compute-produced mesh) is refitted and built again every frame, since
    // nothing says whether such a mesh changed, and would never accumulate.
    uint64_t sceneState = seed;
    for(const auto& pub : nat.published)
    {
      const uint64_t words[3]{
          uint64_t(reinterpret_cast<uintptr_t>(pub.get())), pub ? pub->instanceCount : 0,
          pub ? pub->sceneSerial : 0};
      sceneState = fnv(sceneState, words, sizeof(words));
    }
    // The buffers the stages read that are not this node's: which they are,
    // and what was last written to them where their writers say (0: not
    // known, taken for unchanged). The buffers a traced scene's geometry
    // publishes are told apart by which they are only: the scene's serial
    // speaks for what is in them, and its producer writes some every frame.
    uint64_t buffers = seed;
    {
      const auto mix = [&](const QRhiBuffer* b, int64_t offset, int64_t size,
                           bool content) {
        const uint64_t words[4]{
            uint64_t(reinterpret_cast<uintptr_t>(b)), uint64_t(offset), uint64_t(size),
            content ? RenderList::bufferContentVersion(b) : 0};
        buffers = fnv(buffers, words, sizeof(words));
      };
      for(const auto& aux : m_aux.buffers)
        if(aux.buffer && !aux.owned)
          mix(aux.buffer, aux.offset, aux.size, !scene);
      for(const auto& ssbo : m_storage.ssbos)
        if(ssbo.buffer && !ssbo.owned && ssbo.buffer != m_storage.sentinelBuffer)
          mix(ssbo.buffer, ssbo.offset, ssbo.size, ssbo.from_port || !scene);
      for(const auto& ubo : m_storage.ubos)
        if(ubo.buffer && !ubo.owned && ubo.buffer != m_storage.sentinelUniformBuffer)
          mix(ubo.buffer, ubo.offset, ubo.size, ubo.from_port || !scene);
    }
    // The pictures of the image inputs, drawn anew in the texture they were in.
    const uint64_t pictures = inputPictureVersions(renderer);
    bool ownBuild = tlasDirty;
    for(const auto& m : nat.meshes)
      ownBuild = ownBuild || m.build;

    const bool restart = m_accumulationRestart || ownBuild
                         || controls != m_accumulationControls
                         || camera != m_accumulationCamera
                         || sceneState != m_accumulationScene
                         || buffers != m_accumulationBuffers
                         || pictures != m_accumulationPictures;
    // SCORE_RT_ACCUMULATION_DEBUG: why the accumulation starts over.
    static const bool debugRestart = qEnvironmentVariableIsSet("SCORE_RT_ACCUMULATION_DEBUG");
    if(debugRestart && restart)
      qInfo().noquote() << QStringLiteral(
                               "[rt-accum] frame %1 restart: input/rebuild=%2 own build=%3 "
                               "(tlas=%4) controls=%5 camera=%6 scene=%7 buffers=%8 "
                               "pictures=%9 (index was %10)")
                               .arg(renderer.frame)
                               .arg(m_accumulationRestart)
                               .arg(ownBuild)
                               .arg(tlasDirty)
                               .arg(controls != m_accumulationControls)
                               .arg(camera != m_accumulationCamera)
                               .arg(sceneState != m_accumulationScene)
                               .arg(buffers != m_accumulationBuffers)
                               .arg(pictures != m_accumulationPictures)
                               .arg(m_accumulationIndex);
    m_accumulationRestart = false;
    m_accumulationControls = controls;
    m_accumulationCamera = camera;
    m_accumulationScene = sceneState;
    m_accumulationBuffers = buffers;
    m_accumulationPictures = pictures;
    if(restart)
    {
      m_accumulationIndex = 0;
      m_stats.accumulationResets++;
    }
    else
    {
      m_accumulationIndex++;
    }
    m_stats.accumulationIndex = m_accumulationIndex;
  }

  // The process block of each invocation. Its work group counts mean nothing
  // to a trace: the first carries ACCUMULATION_INDEX (libisf declares the
  // name over it).
  {
    auto* batch = rhi.nextResourceUpdateBatch();
    n.standardUBO.numWorkgroups[0] = m_accumulationIndex;
    // The two others: which closest-hit stages the instances of the traced
    // structure run (ISF_RT_HIT_STAGES, ISF_RT_HIT_STAGE_SHARE). The scene's
    // structure when the shader traces one, else the node's own. Counted
    // again when the instances may be others: the scene's structure was
    // built, the node's own list was made again.
    {
      if(scene)
      {
        if(!nat.hitUseKnown || nat.hitUseOf != scene || nat.hitUseBuilds != scene->builds)
        {
          nat.hitUse = rtHitStageUse(nat.rt, scene->instancesPerSbtOffset);
          nat.hitUseOf = scene;
          nat.hitUseBuilds = scene->builds;
          nat.hitUseKnown = true;
        }
      }
      else if(!nat.hitUseKnown || nat.hitUseOf != nullptr || tlasDirty)
      {
        nat.hitUse = rtHitStageUse(
            nat.rt, rtInstancesPerSbtOffset(
                        nat.instances.empty() ? nat.boxInstances : nat.instances));
        nat.hitUseOf = nullptr;
        nat.hitUseKnown = true;
      }
      const RtHitStageUse& use = nat.hitUse;
      n.standardUBO.numWorkgroups[1] = use.stages;
      std::memcpy(&n.standardUBO.numWorkgroups[2], &use.share, sizeof(float));
      m_stats.hitStages = use.stages;
      m_stats.hitStageShare = use.share;
    }
    for(int i = 0; i < invocations; i++)
    {
      stampRawPipelineInvocation(n.standardUBO, m_executionMode, i, 1);
      batch->updateDynamicBuffer(
          m_invocations.ubo(i, m_processUBO), 0, sizeof(ProcessUBO), &n.standardUBO);
    }
    n.standardUBO.passIndex = 0;
    cb.resourceUpdate(batch);
  }

  // --- Native commands, outside any pass.
  const RtFrameCommands cmd = rtBeginNative(rhi, cb);
  if(!cmd)
  {
    notTraced("the frame has no native command buffer");
    return;
  }

  bool ok = true;

  // What the commands recorded in this frame slot the last time took on the
  // GPU: a few frames old, like QRhi's own time of the command buffer.
  nat.timer.beginFrame(dev, cmd);
  if(nat.timer)
  {
    m_stats.accelGpuMs = nat.timer.lastMs(0);
    m_stats.traceGpuMs = nat.timer.lastMs(1);
    m_stats.gpuTimedFrames = nat.timer.count[1];
    if(m_stats.accelGpuMs > 0.)
      renderer.gpuTimings().record("rt_accel", m_stats.accelGpuMs);
    if(m_stats.traceGpuMs > 0.)
      renderer.gpuTimings().record("rt_trace", m_stats.traceGpuMs);
    if(nat.timingEvery > 0)
    {
      if(m_stats.accelGpuMs > 0.)
      {
        nat.timingAccel += m_stats.accelGpuMs;
        nat.timingAccelN++;
      }
      if(m_stats.traceGpuMs > 0.)
      {
        nat.timingTrace += m_stats.traceGpuMs;
        nat.timingTraceN++;
      }
      // In seconds, of the last frame QRhi has the time of.
      if(const double whole = cb.lastCompletedGpuTime(); whole > 0.)
      {
        nat.timingFrame += whole * 1e3;
        nat.timingFrameN++;
      }
      if(++nat.timingFrames >= nat.timingEvery)
      {
        const auto mean = [](double sum, int count) { return count > 0 ? sum / count : 0.; };
        // The Scene Preprocessor's builds: its own rolling mean.
        double sceneAccel = 0.;
        for(const auto& e : renderer.gpuTimings().snapshot())
          if(e.name == "scene_accel")
            sceneAccel = e.mean_ms;
        qInfo().noquote().nospace()
            << "[rt-gpu] " << QFileInfo(n.m_shaderFile).fileName() << " "
            << m_outputSize.width() << "x" << m_outputSize.height() << " frames="
            << nat.timingFrames << " accel_ms="
            << QString::number(mean(nat.timingAccel, nat.timingAccelN), 'f', 3)
            << " trace_ms="
            << QString::number(mean(nat.timingTrace, nat.timingTraceN), 'f', 3)
            << " frame_ms="
            << QString::number(mean(nat.timingFrame, nat.timingFrameN), 'f', 3)
            << " scene_accel_ms=" << QString::number(sceneAccel, 'f', 3)
            << " hit_stages=" << m_stats.hitStages << " hit_stage_share="
            << QString::number(m_stats.hitStageShare, 'f', 3);
        nat.timingFrames = 0;
        nat.timingAccel = nat.timingTrace = nat.timingFrame = 0.;
        nat.timingAccelN = nat.timingTraceN = nat.timingFrameN = 0;
      }
    }
  }
  nat.timer.begin(dev, cmd, 0);

  // Positions and indices that live in QRhi buffers, which have no device
  // address: copied on the GPU into buffers that have one.
  {
    const auto memoryBarrier = [&](VkAccessFlags from, VkAccessFlags to,
                                   VkPipelineStageFlags fromStage,
                                   VkPipelineStageFlags toStage) {
      VkMemoryBarrier mb{};
      mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
      mb.srcAccessMask = from;
      mb.dstAccessMask = to;
      dev.vk.CmdPipelineBarrier(
          cmd.cb, fromStage, toStage, 0, 1, &mb, 0, nullptr, 0, nullptr);
    };
    bool copied = false;
    for(auto& m : nat.meshes)
    {
      if(!m.build || !m.key.gpu)
        continue;
      if(!copied)
      {
        // The copies overwrite what the builds of the previous frame read.
        memoryBarrier(
            VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
            VK_PIPELINE_STAGE_TRANSFER_BIT);
        copied = true;
      }
      const auto copy = [&](QRhiBuffer* from, int64_t offset, int64_t bytes,
                            const RtBuffer& to) {
        if(!from || !to)
          return true;
        const VkBuffer native = rtUseBuffer(
            dev, cmd, *from, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        if(native == VK_NULL_HANDLE)
          return false;
        VkBufferCopy region{};
        region.srcOffset = VkDeviceSize(offset);
        region.dstOffset = to.offset;
        region.size = VkDeviceSize(bytes);
        dev.vk.CmdCopyBuffer(cmd.cb, native, to.buffer, 1, &region);
        m_stats.gpuCopies++;
        return true;
      };
      ok = ok
           && copy(m.sourceVertices, m.key.vertexOffset, m.key.vertexBytes, m.vertices)
           && copy(m.sourceIndices, m.key.indexOffset, m.key.indexBytes, m.indices);
      if(!ok)
        error = "a geometry buffer has no native buffer";
    }
    if(copied)
      memoryBarrier(
          VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
          VK_PIPELINE_STAGE_TRANSFER_BIT,
          VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR);
  }

  for(auto& m : nat.meshes)
  {
    if(!m.build)
      continue;
    m.build = false;
    for(std::size_t k = 0; ok && k < m.blas.size(); k++)
    {
      // An update needs a structure that was built once.
      const bool update = m.refit && m.blas[k].built;
      ok = nat.builder.addBlas(m.blas[k], m.geometries[k], update, &error);
      if(ok)
      {
        m_stats.blasBuilds++;
        if(update)
          m_stats.blasRefits++;
      }
    }
    m.refit = false;
  }
  if(ok && tlasDirty && ownGeometry)
  {
    ok = nat.tlas.update(dev, cmd, nat.instances, nat.builder, retire, &error);
    if(ok)
    {
      nat.tlasBuilt = true;
      m_stats.tlasBuilds++;
    }
  }
  if(ok && tlasDirty && ownBoxes)
  {
    ok = nat.boxTlas.update(dev, cmd, nat.boxInstances, nat.builder, retire, &error);
    if(ok)
    {
      nat.boxTlasBuilt = true;
      m_stats.tlasBuilds++;
    }
  }
  ok = ok
       && nat.builder.record(
           dev, cmd, retire, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, &error);
  if(ok)
    m_transformDirty = false;
  nat.timer.end(dev, cmd, 0);

  // --- One trace per invocation.
  uint32_t blasCount = 0;
  for(const auto& m : nat.meshes)
    blasCount += uint32_t(m.blas.size());

  nat.timer.begin(dev, cmd, 1);
  RtQRhiBinding& processBlock = described->bindings[described->processIndex];
  for(int i = 0; ok && i < invocations; i++)
  {
    // With this invocation's process block.
    processBlock.buffer = m_invocations.ubo(i, m_processUBO);
    nat.bound.clear();
    ok = rtUseBindings(dev, cmd, described->bindings, nat.bound, &error);
    if(!ok)
      break;
    for(std::size_t k = 0; k < nat.rt.acceleration_structures.size(); k++)
    {
      const uint32_t binding = uint32_t(nat.rt.acceleration_structures[k].binding);
      // (A published structure says when its handle is another object; the
      // node's own are written every frame.)
      if(nat.rt.acceleration_structures[k].boxes_only)
        nat.bound.push_back(RtBinding::tlas(binding, nat.boxTlas.handle()));
      else if(nat.published[k])
        nat.bound.push_back(RtBinding::tlas(
            binding, nat.published[k]->handle, nat.published[k]->identity));
      else
        nat.bound.push_back(RtBinding::tlas(binding, nat.tlas.handle()));
    }
    for(std::size_t k = 0; k < m_outputs.size(); k++)
    {
      rtUseTexture(dev, cmd, *m_outputs[k], rtStorageImageUse);
      nat.bound.push_back(RtBinding::storageImage(
          uint32_t(nat.rt.output_bindings[k]), rtNativeImageView(*m_outputs[k]),
          rtTextureIdentity(*m_outputs[k])));
    }

    auto& sets = nat.sets[i];
    ok = sets.write(dev, cmd.slot, nat.bound, &error);
    if(!ok)
      break;
    const QSize launch = launchOf(i);
    nat.pipeline.trace(
        dev, cmd, sets.set(cmd.slot), uint32_t(launch.width()),
        uint32_t(launch.height()));
    m_stats.traces++;
  }
  processBlock.buffer = m_processUBO;
  nat.timer.end(dev, cmd, 1);
  rtEndNative(cb);

  if(!ok)
  {
    // What was queued and not recorded is queued again in the next frame:
    // every bottom level is built in full, then the top levels.
    nat.builder.discard();
    for(auto& m : nat.meshes)
      if(m.key.valid())
      {
        m.build = true;
        m.refit = false;
        m.refits = 0;
      }
    notTraced(error);
    return;
  }
  m_skipCause.clear();
  m_outputsWritten = true;
  m_stats.blasCount = blasCount;
  m_stats.instanceCount = uint32_t(nat.instances.size() + nat.boxInstances.size());
#else
  (void)renderer;
  (void)cb;
  (void)updateBatch;
  (void)edge;
#endif
}

void RenderedRawRaytracePipelineNode::runRenderPass(
    RenderList& renderer, QRhiCommandBuffer& cb, Edge& edge)
{
  if(!active() || !m_outputsWritten)
    return;
  auto it = ossia::find_if(m_passes, [&](auto& p) { return p.first == &edge; });
  if(it == m_passes.end())
    return;

  cb.debugMarkBegin(QByteArrayLiteral("RawRaytracePipeline"));
  auto& pass = it->second;
  SCORE_ASSERT(pass.p.pipeline);
  SCORE_ASSERT(pass.p.srb);

  cb.setGraphicsPipeline(pass.p.pipeline);
  cb.setShaderResources(pass.p.srb);
  const QSize sz = pass.renderTarget.texture ? pass.renderTarget.texture->pixelSize()
                                             : renderer.renderSize(&edge);
  cb.setViewport(QRhiViewport(0, 0, sz.width(), sz.height()));
  m_blit.draw(cb);
  cb.debugMarkEnd();
}
}
