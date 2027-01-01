
#include <atomic>
#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/flat_map.hpp>
#include <ossia/detail/small_vector.hpp>
#include <mutex>
#include <Gfx/Graph/BufferWriteSerial.hpp>
#include <Gfx/Graph/CustomMesh.hpp>
#include <Gfx/Graph/GpuResourceRegistry.hpp>
#include <Gfx/Graph/Mesh.hpp>
#include <Gfx/Graph/MipGeneration.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/OutputNode.hpp>
#include <Gfx/Graph/PipelineStateHelpers.hpp>
#include <Gfx/Graph/PreviewTap.hpp>
#include <Gfx/Graph/RenderList.hpp>

#include <cctype>
#include <cstdlib>
#include <string>
#include <typeinfo>
#include <unordered_map>
#include <vector>

#include <Gfx/Graph/RhiIndirectCompat.hpp>
#include <Gfx/Graph/rt/RtGpuProfile.hpp>
#include <Gfx/Graph/rt/RtRenderList.hpp>
#include <Gfx/Graph/rt/RtSceneAccel.hpp>
#include <Gfx/Graph/Utils.hpp>
#include <Gfx/Graph/VertexFallbackPool.hpp>
#include <Gfx/Settings/Model.hpp>

#include <score/tools/Debug.hpp>

#include <QVarLengthArray>
#include <QtGui/qtguiglobal.h>

#if QT_CONFIG(opengl)
#include <score/gfx/QRhiGles2.hpp>

#include <QOpenGLContext>
#endif

#include <algorithm>
#include <array>
#include <chrono>

//#define RENDERDOC_PROFILING 0
#if defined(RENDERDOC_PROFILING)
#include "renderdoc_app.h"

#include <dlfcn.h>
#endif

#include <iostream>
#include <exception>

namespace score::gfx
{
#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)
// SCORE_GFX_GPU_PROFILE=N: GPU time of each node's passes (RtGpuProfile,
// RenderList::m_gpuProfile): a diagnostic that is off unless asked for.
namespace
{
std::string gpuProfileName(const RenderList& list, const NodeRenderer* r)
{
  if(!r)
    return "?";
  std::string n = typeid(*r).name();
  // Itanium names: keep the last identifier ("...21RenderedCSFNodeE").
  if(auto pos = n.find_last_of("0123456789"); pos != std::string::npos)
  {
    auto start = pos;
    while(start > 0 && std::isdigit(static_cast<unsigned char>(n[start - 1])))
      start--;
    const int len = std::atoi(n.substr(start, pos - start + 1).c_str());
    if(len > 0 && pos + 1 + std::size_t(len) <= n.size())
      n = n.substr(pos + 1, std::size_t(len));
  }
  int ordinal = 0;
  for(const NodeRenderer* o : list.renderers)
  {
    if(o == r)
      break;
    ordinal++;
  }
  return n + " #" + std::to_string(ordinal);
}
}
#define SCORE_GPU_PROFILE_MARK(label)                                            \
  do                                                                             \
  {                                                                              \
    if(RtGpuProfile::requestedPeriod() > 0 && m_rayTracing && m_gpuProfile       \
       && state.rhi)                                                             \
      m_gpuProfile->mark(m_rayTracing->dev, *state.rhi, commands, (label));      \
  } while(0)
#else
#define SCORE_GPU_PROFILE_MARK(label) do { } while(0)
#endif


#if defined(RENDERDOC_PROFILING)
auto renderdoc_api = [] {
  RENDERDOC_API_1_6_0* rdoc_api{};
  void* mod = dlopen("/usr/lib/librenderdoc.so", RTLD_NOW | RTLD_LOCAL);
  assert(mod);
  {
    auto RENDERDOC_GetAPI = (pRENDERDOC_GetAPI)dlsym(mod, "RENDERDOC_GetAPI");
    assert(RENDERDOC_GetAPI);
    int ret = RENDERDOC_GetAPI(eRENDERDOC_API_Version_1_6_0, (void**)&rdoc_api);
    assert(ret == 1);
    assert(rdoc_api != nullptr);
  }
  return rdoc_api;
}();
#endif

MeshBuffers RenderList::initMeshBuffer(const Mesh& mesh, QRhiResourceUpdateBatch& res)
{
  if(auto it = m_vertexBuffers.find(&mesh); it != m_vertexBuffers.end())
    return it->second;

  auto& rhi = *state.rhi;
  MeshBuffers ret = mesh.init(rhi);
  mesh.update(rhi, ret, res);
  m_vertexBuffers.insert({const_cast<Mesh*>(&mesh), ret});

  return ret;
}

RenderList::RenderList(OutputNode& output, const std::shared_ptr<RenderState>& state)
    : m_state{state}
    , output{output}
    , state{*m_state}
    , m_samples{state->samples}
{
  if(state->rhi)
    m_quirks.populate(*state->rhi);
}

void RenderList::releaseUnrequestedSceneStructures(bool listIsNew)
{
#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)
  if(!m_registry || !m_registry->rtBlasCache())
    return;
  if(listIsNew)
  {
    for(auto* node : nodes)
      if(node && node->sceneTlasRequest())
        return;
  }
  else if(m_registry->rtBlasCache()->users > 0)
  {
    return;
  }
  if(auto* rt = rayTracing())
    m_registry->rtDropBlasCache(rt->retire);
#else
  (void)listIsNew;
#endif
}

RenderListRayTracing* RenderList::rayTracing()
{
#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)
  if(!m_rayTracingProbed)
  {
    m_rayTracingProbed = true;
    if(state.rhi && state.rhi->backend() == QRhi::Vulkan
       && state.caps.rayTracing.available)
    {
      auto* rt = new RenderListRayTracing{*state.rhi, state.caps.rayTracing};
      if(rt->dev)
        m_rayTracing = rt;
      else
        delete rt;
    }
  }
  return m_rayTracing;
#else
  return nullptr;
#endif
}

void RenderList::isolateFollowingPasses() noexcept
{
  if(m_samples > 1 && m_quirks.emptyPassSampleDescentLosesDevice && state.rhi)
    state.rhi->finish();
}

RenderList::~RenderList()
{
  // release() is idempotent, and running it here covers the shutdown race where a
  // late onResize spawns a new RenderList through Graph::recreateOutputRenderList
  // after ~Graph has passed its release loop. That RL would otherwise reach
  // ~RenderList with its QRhi resources unfreed, and destroyOutput()'s
  // RenderState::destroy() would call vkDestroyDevice on a device that still owns
  // them.
  release();
  for(auto node : this->nodes)
  {
    node->renderedNodes.erase(this);
    node->renderedNodesChanged();
  }
  for(auto node : renderers)
  {
    delete node;
  }
  renderers.clear();
}

void RenderList::init()
{
  m_ready = false;
  if(!state.rhi)
    return;
  auto& rhi = *state.rhi;

  m_minTexSize = state.rhi->resourceLimit(QRhi::ResourceLimit::TextureSizeMin);
  m_maxTexSize = state.rhi->resourceLimit(QRhi::ResourceLimit::TextureSizeMax);

  m_outputUBO
      = rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(OutputUBO));
  m_outputUBO->setName("RenderList::m_outputUBO");
  SCORE_ASSERT(m_outputUBO->create());
  for(int count : rhi.supportedSampleCounts())
  {
    if(count == m_samples)
      continue;
    auto* ubo
        = rhi.newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(OutputUBO));
    ubo->setName(QByteArray("RenderList::m_outputUBO/") + QByteArray::number(count));
    SCORE_ASSERT(ubo->create());
    m_outputUBOBySamples.emplace_back(count, ubo);
  }

  // Typed placeholders so a shader declaring sampler3D / samplerCube /
  // sampler2DArray / sampler2D can be bound to a matching view before any upstream
  // edge delivers a real texture; otherwise VUID-vkCmdDraw-viewType-07752 fires
  // every frame.
  //
  // create() must succeed: a null handle reaches vkUpdateDescriptorSets as
  // VK_NULL_HANDLE and the NVIDIA driver segfaults dereferencing it in a later
  // vkCmdPipelineBarrier.
  //
  // UsedWithLoadStore on every placeholder: an unconnected input can be a
  // STORAGE IMAGE as easily as a sampled texture -- a CSF declaring
  // `TYPE: image, VISIBILITY: compute` binds one through the same fallback --
  // and Qt asserts when a texture reaches a storage-image binding without the
  // flag:
  //     ASSERT: texD->m_flags.testFlag(QRhiTexture::UsedWithLoadStore)
  //     qrhivulkan.cpp:6336, from QRhiVulkan::setShaderResources
  // The flag only widens the usage bits the backend requests at creation, so it
  // costs nothing when the texture is merely sampled.
  // Image load/store comes with compute: a backend without it cannot create a
  // texture asking for it.
  const QRhiTexture::Flags emptyFlags = rhi.isFeatureSupported(QRhi::Compute)
                                            ? QRhiTexture::UsedWithLoadStore
                                            : QRhiTexture::Flags{};

  m_emptyTexture = rhi.newTexture(QRhiTexture::RGBA8, QSize{1, 1}, 1, emptyFlags);
  m_emptyTexture->setName("RenderList::m_emptyTexture");
  SCORE_ASSERT(m_emptyTexture->create());

  // A placeholder the backend cannot create (no 3D textures or texture arrays
  // on OpenGL ES 2 or on the context of the offscreen platform) is the 2D one:
  // no shader declaring that kind of sampler runs there, and a binding still
  // never gets a null texture.
  auto createdOr2D = [&](QRhiTexture* tex) -> QRhiTexture* {
    if(tex->create())
      return tex;
    delete tex;
    return m_emptyTexture;
  };

  m_emptyTexture3D = rhi.newTexture(
      QRhiTexture::RGBA8, 1, 1, 1, 1,
      QRhiTexture::ThreeDimensional | emptyFlags);
  m_emptyTexture3D->setName("RenderList::m_emptyTexture3D");
  m_emptyTexture3D = createdOr2D(m_emptyTexture3D);

  m_emptyTextureCube = rhi.newTexture(
      QRhiTexture::RGBA8, QSize{1, 1}, 1, QRhiTexture::CubeMap | emptyFlags);
  m_emptyTextureCube->setName("RenderList::m_emptyTextureCube");
  m_emptyTextureCube = createdOr2D(m_emptyTextureCube);

  // Must use newTextureArray — the 6-arg newTexture() overload is for 3D
  // textures (depth > 1 is a volume slice count, not an array layer count),
  // and QRhi rejects any texture with both ThreeDimensional and TextureArray
  // flags.
  m_emptyTextureArray = rhi.newTextureArray(
      QRhiTexture::RGBA8, /*arraySize*/ 1, QSize(1, 1), 1, emptyFlags);
  m_emptyTextureArray->setName("RenderList::m_emptyTextureArray");
  m_emptyTextureArray = createdOr2D(m_emptyTextureArray);

  m_whiteTexture = rhi.newTexture(QRhiTexture::RGBA8, QSize{1, 1}, 1, emptyFlags);
  m_whiteTexture->setName("RenderList::m_whiteTexture");
  SCORE_ASSERT(m_whiteTexture->create());

  // Allocate the initial resource-update batch before the registry init would, so
  // the empty-texture zero-fills queue into the same batch. Vulkan does not
  // zero-initialise new VkImage memory, and a consumer with no upstream producer
  // for a cubemap or LUT input samples these placeholders directly -- e.g.
  // classic_pbr_openpbr's irradiance_map, prefiltered_map, skybox and brdf_lut.
  //
  // 1x1 RGBA8, 4 bytes per face, ~16 bytes per RL init.
  SCORE_ASSERT(!m_initialBatch);
  m_initialBatch = state.rhi->nextResourceUpdateBatch();
  SCORE_ASSERT(m_initialBatch);
  {
    static const std::array<char, 4> blackPixel{0, 0, 0, 0};
    QRhiTextureSubresourceUploadDescription src(blackPixel.data(), 4);
    src.setSourceSize(QSize{1, 1});
    // 2D
    {
      QRhiTextureUploadEntry e(0, 0, src);
      m_initialBatch->uploadTexture(m_emptyTexture, {e});
    }
    // 3D — one slice
    if(m_emptyTexture3D != m_emptyTexture)
    {
      QRhiTextureUploadEntry e(0, 0, src);
      m_initialBatch->uploadTexture(m_emptyTexture3D, {e});
    }
    // 2D Array — one layer
    if(m_emptyTextureArray != m_emptyTexture)
    {
      QRhiTextureUploadEntry e(0, 0, src);
      m_initialBatch->uploadTexture(m_emptyTextureArray, {e});
    }
    // Cube — six faces
    if(m_emptyTextureCube != m_emptyTexture)
    {
      QRhiTextureUploadDescription cubeDesc;
      QVarLengthArray<QRhiTextureUploadEntry, 6> entries;
      for(int face = 0; face < 6; ++face)
        entries.append(QRhiTextureUploadEntry(face, 0, src));
      cubeDesc.setEntries(entries.cbegin(), entries.cend());
      m_initialBatch->uploadTexture(m_emptyTextureCube, cubeDesc);
    }
    {
      static const std::array<char, 4> whitePixel{
          char(0xff), char(0xff), char(0xff), char(0xff)};
      QRhiTextureSubresourceUploadDescription white(whitePixel.data(), 4);
      white.setSourceSize(QSize{1, 1});
      m_initialBatch->uploadTexture(m_whiteTexture, {QRhiTextureUploadEntry(0, 0, white)});
    }
  }

  // Scene-graph arena store (camera / light / material / per_draws
  // buffers). Source nodes grab slots from it at construction and
  // write their own packed bytes at their own update(), so
  // ScenePreprocessor never CPU-touches this data in the render path.
  //
  // Persist-across-rebuild contract: the registry is OWNED by the
  // OutputNode (OutputNode::m_registry). On the first RL for this
  // output it is freshly allocated + init()'d; on every subsequent
  // RL rebuild (viewport resize / fallback rebuild path) we adopt
  // the populated state as-is. Skipping the re-init() preserves
  // ~100 MiB of texture-array layers, ~70 K-vertex mesh slabs, every
  // arena buffer (no zero-fill), and all producer slot indices —
  // none of that scene-content data depends on framebuffer size.
  m_registry = &output.acquireRegistry();
  if(!m_registry->isInitialized())
  {
    m_registry->init(rhi, *m_initialBatch);
    // Seed reserved arena slots (e.g. Material slot 0 = default white
    // dielectric). Runs after registry init so the seed lands AFTER the
    // arena zero-fill (uploadStaticBuffer ordering is preserved within
    // the same batch). Idempotent on repeat calls but we gate it here
    // anyway so the explicit upload only happens when the arena was
    // actually re-initialised this RL cycle.
    m_registry->seedDefaults(*m_initialBatch);
  }
  else
  {
    // Reuse path. Arena buffers, texture arrays, mesh slabs and slot
    // generations all carry over from the previous RL on this output.
    // Producers' raw_*_slot members survive (the renderers themselves
    // are recreated on RL rebuild — they re-allocate fresh slots — but
    // the slot-stride / generation-table / free-list state is intact).
    // ScenePreprocessor::init() compares against this same pointer to
    // decide whether to wipe its m_loaderMaterialSlots / m_envSlot
    // bookkeeping; matching pointer → no wipe → no re-allocation churn.
    SCORE_ASSERT(m_registry->boundRhi() == &rhi);
  }

  // Fallback vertex-buffer pool for "REQUIRED: false" VERTEX_INPUTS.
  // Lazy-allocates on first use (remapPipelineVertexInputs side), so
  // zero cost when no shader opts in.
  m_vertexFallbackPool = std::make_unique<VertexFallbackPool>();

  m_lastSize = state.renderSize;
}

QRhiResourceUpdateBatch* RenderList::initialBatch() const noexcept
{
  return m_initialBatch;
}

void RenderList::flushInitialBatch()
{
  if(!m_initialBatch)
    return;

  auto* rhi = state.rhi;
  if(!rhi)
  {
    m_initialBatch = nullptr;
    return;
  }

  if(OffscreenFrame frame{*rhi})
  {
    frame.commands().resourceUpdate(m_initialBatch);
    retireResourcesReleasedOutsideFrame();
    frame.end();
  }
  else
  {
    m_initialBatch->release();
    if(m_registry)
      m_registry->forgetSlotUploads();
    retireResourcesReleasedOutsideFrame();
  }
  m_initialBatch = nullptr;
}

static bool isInletRenderTarget(const Port& p) noexcept
{
  return p.type == Types::Image
         && (p.flags & Flag::GrabsFromSource) != Flag::GrabsFromSource;
}

static int32_t inputIndex(const Node& node, const Port& p) noexcept
{
  for(std::size_t i = 0; i < node.input.size(); ++i)
    if(node.input[i] == &p)
      return int32_t(i);
  return -1;
}

QSize RenderList::resolveInletSize(
    const Port& in,
    const ossia::small_flat_map<const Port*, RenderTargetSpecs, 16>& resolvedSpecs,
    ossia::flat_set<const Node*>& visiting) const noexcept
{
  if(auto it = resolvedSpecs.find(&in); it != resolvedSpecs.end())
    return it->second.size;

  const Node* node = in.node;
  if(!node || node == &output)
    return state.renderSize;

  const int32_t port = inputIndex(*node, in);
  if(auto it = node->renderTargetSpecs.find(port);
     it != node->renderTargetSpecs.end() && it->second.size)
    return QSize{it->second.size->width, it->second.size->height};

  if(!visiting.insert(node).second)
    return {};
  const QSize downstream = resolveDownstreamSize(node, resolvedSpecs, visiting);
  visiting.erase(node);
  return downstream.isEmpty() ? state.renderSize : downstream;
}

QSize RenderList::resolveDownstreamSize(
    const Node* node,
    const ossia::small_flat_map<const Port*, RenderTargetSpecs, 16>& resolvedSpecs,
    ossia::flat_set<const Node*>& visiting) const noexcept
{
  QSize best{0, 0};

  for(const auto* out_port : node->output)
  {
    for(const auto* edge : out_port->edges)
    {
      const Port* sink = edge->sink;
      if(!sink || !sink->node)
        continue;

      QSize sz;
      if(sink->node == &output)
      {
        sz = state.renderSize;
      }
      else
      {
        if(!isInletRenderTarget(*sink))
          continue;
        if(std::find(nodes.begin(), nodes.end(), sink->node) == nodes.end()
           && sink->node->renderedNodes.find(this) == sink->node->renderedNodes.end())
          continue;
        sz = resolveInletSize(*sink, resolvedSpecs, visiting);
      }

      best = QSize(std::max(best.width(), sz.width()), std::max(best.height(), sz.height()));
    }
  }

  return best;
}

QSize RenderList::resolveDownstreamSize(
    const Node* node,
    const ossia::small_flat_map<const Port*, RenderTargetSpecs, 16>& resolvedSpecs)
    const noexcept
{
  ossia::flat_set<const Node*> visiting;
  visiting.insert(node);
  return resolveDownstreamSize(node, resolvedSpecs, visiting);
}

RenderTargetSpecs
RenderList::resolveInputRenderTargetSpecs(const Node& node, int32_t port) noexcept
{
  return resolveInputRenderTargetSpecs(node, port, {});
}

RenderTargetSpecs RenderList::resolveInputRenderTargetSpecs(
    const Node& node, int32_t port,
    const ossia::small_flat_map<const Port*, RenderTargetSpecs, 16>& resolvedSpecs) noexcept
{
  auto spec = node.resolveRenderTargetSpecs(port, *this);
  if(&node != &output && !node.hasExplicitRenderTargetSize(port))
  {
    const QSize downstream = resolveDownstreamSize(&node, resolvedSpecs);
    if(!downstream.isEmpty())
      spec.size = downstream;
  }
  return spec;
}

static QRhiTexture::Flags inputRenderTargetFlags(const RenderTargetSpecs& spec) noexcept
{
  QRhiTexture::Flags flags{};
  if(spec.mipmap_mode != QRhiSampler::None)
    flags |= QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips;
  return flags;
}

void RenderList::resolveAllInletSpecs(
    ossia::small_flat_map<const Port*, RenderTargetSpecs, 16>& resolvedSpecs) noexcept
{
  // Sinks first: `nodes` is in rendering order, so every inlet a node renders
  // into is resolved before the node's own inlets are.
  for(auto it = nodes.rbegin(); it != nodes.rend(); ++it)
  {
    auto* node = *it;
    if(node == &output)
      continue;

    int cur_port = 0;
    for(auto* in : node->input)
    {
      if(isInletRenderTarget(*in))
        resolvedSpecs[in] = resolveInputRenderTargetSpecs(*node, cur_port, resolvedSpecs);
      cur_port++;
    }
  }
}

void RenderList::createAllInputRenderTargets()
{
  ossia::small_flat_map<const Port*, RenderTargetSpecs, 16> resolvedSpecs;
  resolveAllInletSpecs(resolvedSpecs);

  // Step 2: create render targets using resolved specs.
  for(auto& [port, spec] : resolvedSpecs)
  {
    bool wantsDepth = requiresDepth(*port);
    bool wantsSamplableDepth
        = (port->flags & Flag::SamplableDepth) == Flag::SamplableDepth;
    // A mip chain is only worth allocating when the consuming sampler
    // filters across levels; otherwise levels > 0 are storage nothing
    // writes and nothing reads.
    auto rt = score::gfx::createRenderTarget(
        state, spec.format, spec.size, samples(),
        wantsDepth || wantsSamplableDepth, wantsSamplableDepth,
        inputRenderTargetFlags(spec));
    clearOnFirstUse(rt);
    m_inputRenderTargets[port] = std::move(rt);
  }

  ensureSelfFeedbackTargets();
}

void RenderList::onEdgeRemoved(
    Edge& edge, const ossia::hash_set<const Port*>* preserveSinks)
{
  // removeOutputPass / removeInputRenderTarget below destroy resources that a
  // still-pending initial batch may name (e.g. a processUBO uploaded by
  // addOutputPass in this same inter-frame window).
  flushInitialBatch();

  // Notify source renderer
  if(auto src_it = edge.source->node->renderedNodes.find(this);
     src_it != edge.source->node->renderedNodes.end())
  {
    src_it->second->removeOutputPass(*this, edge);
  }

  // Notify sink renderer
  if(auto sink_it = edge.sink->node->renderedNodes.find(this);
     sink_it != edge.sink->node->renderedNodes.end())
  {
    sink_it->second->removeInputEdge(*this, edge);
  }

  // If the sink port has no more edges after this one is removed
  // (called before actual edge destruction, so the edge is still in the list),
  // release the render target — unless the caller has told us a new feed
  // is coming in the same batch. The caller is responsible for only marking
  // sinks whose RT specs will remain valid; a mismatch is picked up later by
  // the rt_changed surgical path in render().
  if(edge.sink->edges.size() <= 1)
  {
    if(!preserveSinks || !preserveSinks->contains(edge.sink))
    {
      // The sink node may stay reachable through other edges: its renderer
      // is kept, and its SRB would keep sampling the RT texture released
      // below (a full rebuild re-binds every SRB; this incremental path
      // must rebind explicitly). Point the sampler back at the empty
      // texture first — including the depth slot for SamplableDepth ports,
      // whose depth texture is released together with the RT.
      if(!((edge.sink->flags & Flag::GrabsFromSource) == Flag::GrabsFromSource))
      {
        if(auto sink_it = edge.sink->node->renderedNodes.find(this);
           sink_it != edge.sink->node->renderedNodes.end())
        {
          const bool samplableDepth
              = (edge.sink->flags & Flag::SamplableDepth) == Flag::SamplableDepth;
          sink_it->second->updateInputTexture(
              *edge.sink, &emptyTextureFor(*edge.sink),
              samplableDepth ? &emptyTexture() : nullptr);
        }
      }
      removeInputRenderTarget(edge.sink);
    }

    // An input that takes its source's texture as it is holds a texture of
    // the source, whose renderer may be released right after: not every
    // renderer lets go of it in removeInputEdge (an avnd texture inlet).
    if(edge.sink->type == Types::Image
       && (edge.sink->flags & Flag::GrabsFromSource) == Flag::GrabsFromSource)
    {
      if(auto sink_it = edge.sink->node->renderedNodes.find(this);
         sink_it != edge.sink->node->renderedNodes.end())
        sink_it->second->clearInputTexture(*this, *edge.sink);
    }
  }
}

static bool isSelfFed(const Port& p) noexcept
{
  for(auto* edge : p.edges)
    if(edge->sink == &p && edge->source && edge->source->node == p.node)
      return true;
  return false;
}

void RenderList::releaseOwnedTarget(TextureRenderTarget& rt)
{
  if(m_registry)
    m_registry->forgetDynamicTexture(rt.texture);
  rt.release();
}

void RenderList::releaseRendererState(NodeRenderer& r)
{
  if(m_registry)
  {
    for(auto* in : r.node.input)
      if(auto* tex = r.renderTargetForInput(*in).texture)
        m_registry->forgetDynamicTexture(tex);
    for(auto* out : r.node.output)
      if(auto* tex = r.textureForOutput(*out))
        m_registry->forgetDynamicTexture(tex);
  }
  r.releaseState(*this);
}

void RenderList::removeSelfFeedbackTarget(const Port* port)
{
  auto it = m_selfFeedbackTargets.find(port);
  if(it != m_selfFeedbackTargets.end())
  {
    releaseOwnedTarget(it->second.back);
    m_selfFeedbackTargets.erase(it);
  }
}

bool RenderList::ensureSelfFeedbackTarget(const Port& in)
{
  if(in.type != Types::Image
     || (in.flags & Flag::GrabsFromSource) == Flag::GrabsFromSource)
    return false;
  if(!in.node || in.node == &output || !isSelfFed(in))
    return false;
  if(m_selfFeedbackTargets.find(&in) != m_selfFeedbackTargets.end())
    return false;
  if(auto rn = in.node->renderedNodes.find(this); rn != in.node->renderedNodes.end())
    if(rn->second->renderTargetForInput(in))
      return false;
  auto front = m_inputRenderTargets.find(&in);
  if(front == m_inputRenderTargets.end() || !front->second.texture)
    return false;

  auto* tex = front->second.texture;
  const bool wantsSamplableDepth
      = (in.flags & Flag::SamplableDepth) == Flag::SamplableDepth;
  auto back = score::gfx::createRenderTarget(
      state, tex->format(), tex->pixelSize(), samples(),
      requiresDepth(in) || wantsSamplableDepth, wantsSamplableDepth, tex->flags());
  if(!back.renderTarget)
  {
    back.release();
    return false;
  }
  m_selfFeedbackTargets[&in] = {std::move(back), false};
  return true;
}

void RenderList::clearOnFirstUse(const TextureRenderTarget& rt)
{
  if(rt.texture && rt.renderTarget)
    m_targetsToClear.insert(rt.texture);
}

ossia::flat_set<const Node*> RenderList::nodesReadEarly() const
{
  // nodes starts with the output: the greater the index, the sooner the node's
  // inputs are drawn.
  ossia::flat_map<const Node*, std::ptrdiff_t> order;
  for(std::size_t i = 0; i < nodes.size(); i++)
    order[nodes[i]] = std::ptrdiff_t(i);
  const auto rank = [&](const Node* n) {
    const auto it = order.find(n);
    return it != order.end() ? it->second : -1;
  };

  ossia::flat_set<const Node*> early;
  for(const Node* sink : nodes)
  {
    const auto when = rank(sink);
    for(const Port* in : sink->input)
      for(const Edge* e : in->edges)
      {
        // What the source draws or publishes for this cable can come from any
        // node upstream of it.
        const auto src = rank(e->source->node);
        if(src < 0 || src >= when)
          continue;
        ossia::flat_set<const Node*> seen;
        std::vector<const Node*> todo{e->source->node};
        while(!todo.empty())
        {
          const Node* n = todo.back();
          todo.pop_back();
          if(!seen.insert(n).second)
            continue;
          if(rank(n) <= when)
            early.insert(n);
          for(const Port* p : n->input)
            for(const Edge* up : p->edges)
              todo.push_back(up->source->node);
        }
      }
  }
  return early;
}

void RenderList::clearNewTargets(QRhiCommandBuffer& commands, QRhiResourceUpdateBatch& res)
{
  if(m_targetsToClear.empty())
    return;

  // The far value of the compare the port's producers draw with, as the
  // per-frame passes clear it: a depth read through a delayed cable on the
  // first frame then sees an empty scene, not one touching the camera.
  const auto clearDepth = [&](const Port* port) {
    auto compare = QRhiGraphicsPipeline::Greater;
    bool seen = false;
    for(auto* edge : port->edges)
    {
      auto src = edge->source->node->renderedNodes.find(this);
      if(src == edge->source->node->renderedNodes.end())
        continue;
      const auto c = src->second->depthCompare();
      if(!seen)
      {
        compare = c;
        seen = true;
      }
      else if(c != compare)
      {
        compare = QRhiGraphicsPipeline::Greater;
        break;
      }
    }
    return depthClearForCompare(compare);
  };

  // The pass into the target clears it before anything reads it. A node draws
  // the inputs it feeds itself after its others.
  const auto early = nodesReadEarly();
  const auto drawnFirst = [&](const Port* port) {
    if(early.contains(port->node) || isSelfFed(*port))
      return false;
    const auto it = port->node->renderedNodes.find(this);
    return it != port->node->renderedNodes.end()
           && !it->second->renderTargetForInput(*port);
  };

  // Only the targets this list still holds: one released before its first
  // frame is gone, and its address may since name another texture.
  const auto clear = [&](const Port* port, const TextureRenderTarget& rt) {
    if(!rt.texture || !rt.renderTarget || !m_targetsToClear.contains(rt.texture))
      return;
    m_targetsToClear.erase(rt.texture);
    if(drawnFirst(port))
      return;
    commands.beginPass(rt.renderTarget, Qt::transparent, {clearDepth(port), 0});
    commands.endPass();
    // The pass writes level 0 only; generateMips fills the others from it.
    if(rt.texture->flags().testFlag(QRhiTexture::UsedWithGenerateMips))
      res.generateMips(rt.texture);
  };
  for(auto& [port, rt] : m_inputRenderTargets)
    clear(port, rt);
  m_targetsToClear.clear();
}

static int copyLayerCount(const QRhiTexture& tex, int level) noexcept
{
  const auto flags = tex.flags();
  if(flags.testFlag(QRhiTexture::CubeMap))
    return 6;
  if(flags.testFlag(QRhiTexture::TextureArray))
    return std::max(1, tex.arraySize());
  if(flags.testFlag(QRhiTexture::ThreeDimensional))
    return std::max(1, tex.depth() >> level);
  return 1;
}

static void copyTextureLevels(
    QRhi& rhi, QRhiResourceUpdateBatch& res, QRhiTexture* dst, QRhiTexture* src)
{
  const int levels = src->flags().testFlag(QRhiTexture::MipMapped)
                         ? rhi.mipLevelsForSize(src->pixelSize())
                         : 1;
  for(int level = 0; level < levels; ++level)
  {
    const QSize size = rhi.sizeForMipLevel(level, src->pixelSize());
    const int layers = copyLayerCount(*src, level);
    for(int layer = 0; layer < layers; ++layer)
    {
      QRhiTextureCopyDescription desc;
      desc.setPixelSize(size);
      desc.setSourceLevel(level);
      desc.setDestinationLevel(level);
      desc.setSourceLayer(layer);
      desc.setDestinationLayer(layer);
      res.copyTexture(dst, src, desc);
    }
  }
}

static bool isDepthFormat(QRhiTexture::Format fmt) noexcept
{
  switch(fmt)
  {
    case QRhiTexture::D16:
    case QRhiTexture::D24:
    case QRhiTexture::D24S8:
    case QRhiTexture::D32F:
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    case QRhiTexture::D32FS8:
#endif
      return true;
    default:
      return false;
  }
}

static bool sameTextureShape(const QRhiTexture& a, const QRhiTexture& b) noexcept
{
  return a.format() == b.format() && a.pixelSize() == b.pixelSize()
         && a.flags() == b.flags() && a.arraySize() == b.arraySize()
         && a.depth() == b.depth() && a.sampleCount() == b.sampleCount();
}

static QRhiTexture* newTextureLike(QRhi& rhi, const QRhiTexture& tex)
{
  QRhiTexture* ret{};
  if(tex.flags().testFlag(QRhiTexture::ThreeDimensional))
    ret = rhi.newTexture(
        tex.format(), tex.pixelSize().width(), tex.pixelSize().height(), tex.depth(),
        1, tex.flags());
  else if(tex.flags().testFlag(QRhiTexture::TextureArray))
    ret = rhi.newTextureArray(
        tex.format(), tex.arraySize(), tex.pixelSize(), 1, tex.flags());
  else
    ret = rhi.newTexture(tex.format(), tex.pixelSize(), 1, tex.flags());
  if(!ret)
    return nullptr;
  ret->setName("RenderList::selfFeedbackGrab");
  if(!ret->create())
  {
    delete ret;
    return nullptr;
  }
  return ret;
}

// SCORE_GFX_CLEAR_UNWIRED_INPUTS in the environment: the targets of
// unconnected image inputs are cleared in every frame, as they used to be.
static bool noSkippedInputClears() noexcept
{
  static const bool v = qEnvironmentVariableIsSet("SCORE_GFX_CLEAR_UNWIRED_INPUTS");
  return v;
}

static void generateInputMips(
    QRhi& rhi, const TextureRenderTarget& rt, QRhiResourceUpdateBatch*& res)
{
  if(!rt.texture || !rt.texture->flags().testFlag(QRhiTexture::UsedWithGenerateMips))
    return;
  if(!res)
    res = rhi.nextResourceUpdateBatch();
  if(res)
    generateMipsIfAny(*res, rt.texture);
}

QRhiTexture* RenderList::selfFeedbackGrab(const Port& in) const noexcept
{
  if(auto it = m_selfFeedbackGrabs.find(&in); it != m_selfFeedbackGrabs.end())
    return it->second;
  if(auto it = m_selfFeedbackPlaceholders.find(&in);
     it != m_selfFeedbackPlaceholders.end())
    return it->second;
  return nullptr;
}

QRhiTexture& RenderList::emptyTextureFor(const Port& in) const noexcept
{
  if((in.flags & Flag::Cubemap) == Flag::Cubemap)
    return emptyTextureCube();
  if((in.flags & Flag::ThreeDimensional) == Flag::ThreeDimensional)
    return emptyTexture3D();
  if((in.flags & Flag::TextureArray) == Flag::TextureArray)
    return emptyTextureArray();
  return emptyTexture();
}

void RenderList::updateSelfFeedbackGrabs(QRhiResourceUpdateBatch& res)
{
  for(auto it = m_selfFeedbackGrabs.begin(); it != m_selfFeedbackGrabs.end();)
  {
    if(isSelfFed(*it->first))
    {
      ++it;
      continue;
    }
    it->second->deleteLater();
    it = m_selfFeedbackGrabs.erase(it);
  }
  for(auto it = m_selfFeedbackPlaceholders.begin();
      it != m_selfFeedbackPlaceholders.end();)
  {
    if(isSelfFed(*it->first))
      ++it;
    else
      it = m_selfFeedbackPlaceholders.erase(it);
  }

  for(auto* node : nodes)
  {
    if(node == &output)
      continue;
    for(auto* in : node->input)
    {
      if(in->type != Types::Image
         || (in->flags & Flag::GrabsFromSource) != Flag::GrabsFromSource)
        continue;
      const Port* source{};
      for(auto* edge : in->edges)
      {
        if(edge->sink == in && edge->source && edge->source->node == node)
        {
          source = edge->source;
          break;
        }
      }
      if(!source)
        continue;
      auto rn = node->renderedNodes.find(this);
      if(rn == node->renderedNodes.end())
        continue;
      auto* tex = rn->second->textureForOutput(*source);
      if(!tex)
        continue;
      if(tex->sampleCount() > 1 || isDepthFormat(tex->format()))
      {
        if(auto g = m_selfFeedbackGrabs.find(in); g != m_selfFeedbackGrabs.end())
        {
          g->second->deleteLater();
          m_selfFeedbackGrabs.erase(g);
        }
        if(m_selfFeedbackWarned.insert(in).second)
          qWarning() << "RenderList: a node samples its own"
                     << (isDepthFormat(tex->format()) ? "depth" : "multisampled")
                     << "output (format" << int(tex->format()) << ","
                     << tex->sampleCount()
                     << "samples) through a grabbing input; it reads an empty texture";
        auto* empty = &emptyTextureFor(*in);
        auto ph = m_selfFeedbackPlaceholders.find(in);
        if(ph == m_selfFeedbackPlaceholders.end() || ph->second != empty)
        {
          m_selfFeedbackPlaceholders[in] = empty;
          rn->second->updateInputTexture(
              *in, empty, renderTargetForInputPort(*in).depthTexture);
        }
        continue;
      }
      m_selfFeedbackPlaceholders.erase(in);
      if(!tex->flags().testFlag(QRhiTexture::RenderTarget))
        continue;

      auto* snapshot = selfFeedbackGrab(*in);
      if(!snapshot || !sameTextureShape(*snapshot, *tex))
      {
        auto* fresh = newTextureLike(*state.rhi, *tex);
        if(!fresh)
          continue;
        rn->second->updateInputTexture(
            *in, fresh, renderTargetForInputPort(*in).depthTexture);
        if(snapshot)
          snapshot->deleteLater();
        m_selfFeedbackGrabs[in] = fresh;
        // The node has not rendered into an output of this shape yet: its
        // previous frame is black, not whatever the new output's memory holds.
        if(score::gfx::zeroTexture(*state.rhi, res, *fresh))
          continue;
        snapshot = fresh;
      }
      copyTextureLevels(*state.rhi, res, snapshot, tex);
    }
  }
}

void RenderList::ensureSelfFeedbackTargets()
{
  for(auto* node : nodes)
    for(auto* in : node->input)
      ensureSelfFeedbackTarget(*in);
}

void RenderList::updateSelfFeedbackTargets(QRhiResourceUpdateBatch& res)
{
  for(auto it = m_selfFeedbackTargets.begin(); it != m_selfFeedbackTargets.end();)
  {
    auto front = m_inputRenderTargets.find(it->first);
    const auto* back = it->second.back.texture;
    const bool keep = front != m_inputRenderTargets.end() && front->second.texture
                      && back && isSelfFed(*it->first)
                      && front->second.texture->format() == back->format()
                      && front->second.texture->pixelSize() == back->pixelSize()
                      && front->second.texture->sampleCount() == back->sampleCount();
    if(!keep)
    {
      releaseOwnedTarget(it->second.back);
      it = m_selfFeedbackTargets.erase(it);
      continue;
    }
    if(std::exchange(it->second.written, false))
    {
      auto& back = it->second.back;
      const Port& port = *it->first;
      if((port.flags & Flag::SamplableDepth) == Flag::SamplableDepth
         && front->second.depthTexture && back.depthTexture)
      {
        std::swap(front->second, back);
        if(auto rn = port.node->renderedNodes.find(this);
           rn != port.node->renderedNodes.end())
          rn->second->updateInputTexture(
              port, front->second.texture, front->second.depthTexture);
      }
      else
      {
        copyTextureLevels(*state.rhi, res, front->second.texture, back.texture);
      }
    }
    ++it;
  }

  for(auto* node : nodes)
  {
    for(auto* in : node->input)
    {
      if(!ensureSelfFeedbackTarget(*in))
        continue;
      auto rn = node->renderedNodes.find(this);
      if(rn == node->renderedNodes.end())
        continue;
      for(auto* edge : in->edges)
      {
        if(edge->source->node != node)
          continue;
        rn->second->removeOutputPass(*this, *edge);
        rn->second->addOutputPass(*this, *edge, res);
      }
    }
  }

  updateSelfFeedbackGrabs(res);
}

void RenderList::removeInputRenderTarget(const Port* port)
{
  removeSelfFeedbackTarget(port);
  auto it = m_inputRenderTargets.find(port);
  if(it != m_inputRenderTargets.end())
  {
    releaseOwnedTarget(it->second);
    m_inputRenderTargets.erase(it);
  }
  m_keptInputTargets.erase(port);
}

TextureRenderTarget RenderList::renderTargetForInputPort(const Port& p) const noexcept
{
  auto it = m_inputRenderTargets.find(&p);
  if(it != m_inputRenderTargets.end())
    return it->second;
  return {};
}

void RenderList::release()
{
  releasePreviewTaps();
  for(auto node : renderers)
  {
    node->release(*this);
  }

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)
  // What the renderers retired waits for frames that will not come: with the
  // queue idle nothing submitted refers to it any more, nor to the query pool
  // of the GPU profile.
  if(m_rayTracing)
  {
    if(m_gpuProfile || !m_rayTracing->retire.empty())
    {
      if(state.rhi)
        state.rhi->finish();
      m_rayTracing->retire.drain(m_rayTracing->dev);
    }
    if(m_gpuProfile)
    {
      m_gpuProfile->destroy(m_rayTracing->dev);
      delete m_gpuProfile;
      m_gpuProfile = nullptr;
    }
    delete m_rayTracing;
    m_rayTracing = nullptr;
  }
  m_rayTracingProbed = false;
#endif

  for(auto& [port, rt] : m_inputRenderTargets)
  {
    releaseOwnedTarget(rt);
  }
  m_inputRenderTargets.clear();

  for(auto& [port, fb] : m_selfFeedbackTargets)
  {
    releaseOwnedTarget(fb.back);
  }
  m_selfFeedbackTargets.clear();
  m_keptInputTargets.clear();
  m_clearedInputTargets.clear();

  for(auto& [port, tex] : m_selfFeedbackGrabs)
  {
    tex->deleteLater();
  }
  m_selfFeedbackGrabs.clear();
  m_selfFeedbackPlaceholders.clear();
  m_selfFeedbackWarned.clear();
  m_targetsToClear.clear();

  for(auto& bufs : m_vertexBuffers)
  {
    for(auto& b : bufs.second.buffers)
    {
      // Only delete buffers this RenderList owns. Borrowed gpu_buffer
      // handles (e.g., the scene preprocessor's MDI arena buffers, the
      // GpuResourceRegistry's arena buffers wrapped as gpu_buffer in the
      // emitted geometry) are destroyed by their original producer and
      // must NOT be raw-deleted here — otherwise the later
      // registry->destroy() hits a freed pointer in
      // QRhiResource::deleteLater.
      if(b.owned && b.handle)
        delete b.handle;
    }
  }

  m_vertexBuffers.clear();
  for(auto& [k, v] : m_customMeshCache)
  {
    delete v;
  }
  m_customMeshCache.clear();

  delete m_outputUBO;
  m_outputUBO = nullptr;
  for(auto& [count, ubo] : m_outputUBOBySamples)
    delete ubo;
  m_outputUBOBySamples.clear();

  // Placeholders the backend could not create are the 2D one
  for(QRhiTexture** tex : {&m_emptyTexture3D, &m_emptyTextureCube, &m_emptyTextureArray})
  {
    if(*tex != m_emptyTexture)
      delete *tex;
    *tex = nullptr;
  }

  delete m_emptyTexture;
  m_emptyTexture = nullptr;

  delete m_whiteTexture;
  m_whiteTexture = nullptr;

  // Persist-across-rebuild contract: do NOT destroy the registry here.
  // It is owned by the OutputNode and survives RL rebuild — the next
  // createRenderList for this output will re-adopt the same instance
  // and skip the (expensive) init() path. The actual QRhi-resource
  // teardown lives in OutputNode::releaseRegistry() which the concrete
  // sink (ScreenNode / BackgroundNode / MultiWindowNode / ...) calls
  // from destroyOutput() before the QRhi itself is freed. Just clear
  // our non-owning pointer so a stale dereference after release() is
  // a clean nullptr crash, not a use-after-free.
  // The initial batch dropped below may hold uploads into its slots.
  if(m_registry && m_initialBatch)
    m_registry->forgetSlotUploads();
  m_registry = nullptr;

  if(m_vertexFallbackPool)
  {
    m_vertexFallbackPool->release();
    m_vertexFallbackPool.reset();
  }

  // If nothing happened
  if(m_initialBatch)
  {
    m_initialBatch->release();
    m_initialBatch = nullptr;
  }
  retireResourcesReleasedOutsideFrame();

  m_requiresDepth = false;
  m_ready = false;
  m_built = false;
  m_outputTargetsStale = false;
  m_renderSizeChanged = false;
}

// Process-wide tables keyed by the buffer pointer, which is unique across
// every QRhi. A producer and the consumers that adopt its buffers are
// renderers of the same render list (one per output, one QRhi each).
//
// Two tables, one lock:
//
//  * g_adopted holds the buffers some consumer borrowed with owned=false, with
//    a reference count. An owner's releaseBuffer() on a buffer that is still
//    adopted does not free it: it marks the entry orphaned, and the free
//    happens on the last dropAdoptedBuffer(). This is the invariant the
//    liveness check below verifies -- a bound handle names a live object --
//    made true by construction for every consumer that registers.
//
//  * g_retired holds the buffers actually handed to deleteLater(), stamped
//    with a global frame sequence advanced by every render list that
//    completes a frame. A buffer is "retired" -- actually freed -- only once
//    that sequence has moved past its stamp, since deleteLater() holds the
//    object to the end of the frame that released it.
//
//  * A buffer retired through releaseBuffer() or dropAdoptedBuffer() stays an
//    object as long as its entry: the entry owns it (`rhi`) and hands it to
//    deleteLater() when it ages out. Freed earlier, its address could go to a
//    new buffer the entry would then name, and every check on that buffer
//    would read it as retiring: CustomMesh skipped its draws for five frames.
namespace
{
struct RetiredBuffer
{
  QByteArray name;
  uint64_t seq{};
  QRhi* rhi{}; // set when the entry owns the object
};
struct AdoptedBuffer
{
  int refs{};
  // The owner released it while it was adopted: the last drop frees it.
  bool orphaned{};
};
std::mutex g_retiredMutex;
ossia::flat_map<const QRhiBuffer*, RetiredBuffer> g_retired;
std::atomic_bool g_anyRetired{false};
ossia::flat_map<const QRhiBuffer*, AdoptedBuffer> g_adopted;
std::atomic<uint64_t> g_frameSeq{0};
// Content versions of the buffers whose writers note their writes
// (RenderList::noteBufferContent). Under g_retiredMutex.
//
// Only for the buffers QRhi does not track by itself (BufferWriteSerial.hpp):
// with a Qt that has QRhiBuffer::writeSerial() on a backend that maintains
// it, nothing is ever stored here.
//
// An entry is for one object, not for whatever lives at its address: a buffer
// freed without going through recordRetirement() or forgetBufferContent()
// leaves its entry behind, and the allocator gives the address to a new one.
struct BufferContent
{
  uint64_t version{};
  quint64 resource{}; // QRhiResource::globalResourceId()
};
ossia::flat_map<const QRhiBuffer*, BufferContent> g_bufferContent;
uint64_t g_bufferContentCounter{0};

// Under g_retiredMutex. The version of @p buf if it has one; an entry left by
// an earlier object at that address is dropped.
uint64_t* bufferContentOf(const QRhiBuffer* buf)
{
  auto it = g_bufferContent.find(buf);
  if(it == g_bufferContent.end())
    return nullptr;
  if(it->second.resource != buf->globalResourceId())
  {
    g_bufferContent.erase(it);
    return nullptr;
  }
  return &it->second.version;
}
// RenderList::setExplicitBufferReports. SCORE_GFX_NO_BUFFER_REPORTS in the
// environment starts a process with the reports off: a whole test run can then
// show what QRhi's tracking does by itself.
std::atomic_bool g_explicitBufferReports{
    !qEnvironmentVariableIsSet("SCORE_GFX_NO_BUFFER_REPORTS")};

// RenderList::setBufferWriteTracking.
std::atomic_bool g_bufferWriteTracking{
    !qEnvironmentVariableIsSet("SCORE_GFX_NO_BUFFER_TRACKING")};
uint64_t writeSerialOf(const QRhiBuffer* buf) noexcept
{
  return g_bufferWriteTracking.load(std::memory_order_relaxed) ? bufferWriteSerial(buf) : 0;
}

// Under g_retiredMutex. The name is read here, while the object is alive:
// it is what the liveness warning prints after the object is gone.
// With `owner`, the entry keeps the object until it ages out.
void recordRetirement(QRhiBuffer* buf, QRhi* owner = nullptr)
{
  g_retired.insert_or_assign(
      buf,
      RetiredBuffer{buf->name(), g_frameSeq.load(std::memory_order_relaxed), owner});
  // Its address may go to another buffer, whose content nobody may note.
  g_bufferContent.erase(buf);
  g_anyRetired.store(true, std::memory_order_relaxed);
}

void releaseResourceOn(QRhi* rhi, QRhiResource* res);
void freeParkedWhenDestroyed(QRhi& rhi);
}

void RenderList::noteFrameCompleted() noexcept
{
  const auto seq = g_frameSeq.fetch_add(1, std::memory_order_relaxed) + 1;
  // Bound the registry, and free the objects of the entries that age out:
  // only from then on can the allocator hand their address to a new buffer.
  std::vector<std::pair<QRhi*, QRhiBuffer*>> expired;
  {
    std::lock_guard lck{g_retiredMutex};
    for(auto it = g_retired.begin(); it != g_retired.end();)
    {
      if(it->second.seq + 4 < seq)
      {
        if(it->second.rhi)
          expired.emplace_back(it->second.rhi, const_cast<QRhiBuffer*>(it->first));
        it = g_retired.erase(it);
      }
      else
        ++it;
    }
    g_anyRetired.store(!g_retired.empty(), std::memory_order_relaxed);
  }
  for(auto [rhi, buf] : expired)
    releaseResourceOn(rhi, buf);
}

bool RenderList::isRetiredBuffer(const QRhiBuffer* buf) noexcept
{
  if(!buf)
    return false;
  std::lock_guard lck{g_retiredMutex};
  auto it = g_retired.find(buf);
  return it != g_retired.end()
         && it->second.seq < g_frameSeq.load(std::memory_order_relaxed);
}

bool RenderList::isRetiringBuffer(const QRhiBuffer* buf) noexcept
{
  if(!buf || !g_anyRetired.load(std::memory_order_relaxed))
    return false;
  std::lock_guard lck{g_retiredMutex};
  return g_retired.find(buf) != g_retired.end();
}

QByteArray RenderList::retiredBufferName(const QRhiBuffer* buf)
{
  std::lock_guard lck{g_retiredMutex};
  auto it = g_retired.find(buf);
  return it != g_retired.end() ? it->second.name : QByteArray{};
}

int RenderList::retiredBufferCount() noexcept
{
  std::lock_guard lck{g_retiredMutex};
  return (int)g_retired.size();
}

void RenderList::noteBufferLive(const QRhiBuffer* buf) noexcept
{
  if(!buf)
    return;
  std::lock_guard lck{g_retiredMutex};
  // An entry that owns its object holds the address: nothing else lives there.
  if(auto it = g_retired.find(buf); it != g_retired.end() && !it->second.rhi)
    g_retired.erase(it);
}

void RenderList::noteBufferContent(const QRhiBuffer* buf) noexcept
{
  if(!buf || !g_explicitBufferReports.load(std::memory_order_relaxed))
    return;
  // QRhi saw the write itself.
  if(writeSerialOf(buf) != 0)
    return;
  std::lock_guard lck{g_retiredMutex};
  g_bufferContent[buf] = {++g_bufferContentCounter, buf->globalResourceId()};
}

void RenderList::noteBufferWritten(const QRhiBuffer* buf) noexcept
{
  if(!buf || !g_explicitBufferReports.load(std::memory_order_relaxed))
    return;
  if(writeSerialOf(buf) != 0)
    return;
  std::lock_guard lck{g_retiredMutex};
  if(auto* version = bufferContentOf(buf))
    *version = ++g_bufferContentCounter;
}

void RenderList::noteNativeBufferWrite(QRhiBuffer* buf) noexcept
{
  if(!buf)
    return;
  if(writeSerialOf(buf) != 0)
  {
    noteExternalWriteOf(*buf);
    return;
  }
  std::lock_guard lck{g_retiredMutex};
  if(auto* version = bufferContentOf(buf))
    *version = ++g_bufferContentCounter;
}

bool RenderList::bufferWritesTracked(const QRhiBuffer* buf) noexcept
{
  return buf && !isRetiringBuffer(buf) && writeSerialOf(buf) != 0;
}

uint64_t RenderList::bufferContentVersion(const QRhiBuffer* buf) noexcept
{
  if(!buf)
    return 0;
  if constexpr(qrhiHasBufferWriteSerial<>)
  {
    // A retired buffer is not read: its object may be gone. Nothing is known
    // of it any more.
    if(isRetiringBuffer(buf))
      return 0;
    if(const uint64_t serial = writeSerialOf(buf))
      return serial;
  }
  std::lock_guard lck{g_retiredMutex};
  const auto* version = bufferContentOf(buf);
  return version ? *version : 0;
}

void RenderList::setExplicitBufferReports(bool enabled) noexcept
{
  g_explicitBufferReports = enabled;
}

void RenderList::setBufferWriteTracking(bool enabled) noexcept
{
  g_bufferWriteTracking = enabled;
}

void noteBufferContent(const QRhiBuffer* buf) noexcept
{
  RenderList::noteBufferContent(buf);
}

void noteNativeBufferWrite(QRhiBuffer* buf) noexcept
{
  RenderList::noteNativeBufferWrite(buf);
}

void RenderList::forgetBufferContent(const QRhiBuffer* buf) noexcept
{
  std::lock_guard lck{g_retiredMutex};
  g_bufferContent.erase(buf);
}

void RenderList::adoptBuffer(QRhiBuffer* buf)
{
  if(!buf)
    return;
  std::lock_guard lck{g_retiredMutex};
  auto& entry = g_adopted[buf];
  // A retirement at this address is either an earlier object the allocator
  // recycled -- harmless -- or a handle read from geometry whose producer has
  // already freed it, which no reference can save. Say so, but do not count
  // it as a stale binding: the counter is for bindings, and this one may well
  // be a valid handle at a reused address.
  if(entry.refs == 0)
  {
    if(auto it = g_retired.find(buf); it != g_retired.end()
       && it->second.seq < g_frameSeq.load(std::memory_order_relaxed))
      qWarning(
          "score.gfx: adopting buffer %p at an address retired as \"%s\": "
          "either the allocator recycled it or the producer freed it before "
          "this consumer read the handle",
          (const void*)buf, it->second.name.constData());
    entry.orphaned = false;
  }
  entry.refs++;
}

void RenderList::dropAdoptedBuffer(QRhi& rhi, QRhiBuffer* buf)
{
  if(!buf)
    return;
  bool free = false;
  {
    std::lock_guard lck{g_retiredMutex};
    auto it = g_adopted.find(buf);
    if(it == g_adopted.end())
      return;
    if(--it->second.refs > 0)
      return;
    free = it->second.orphaned;
    g_adopted.erase(it);
    // The consumer's QRhi becomes the owner of the producer's buffer: they
    // must be the same one (producer and consumers share the render list's
    // QRhi), as the direct release path asserts.
    if(free)
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
      SCORE_ASSERT(buf->rhi() == &rhi);
#endif
      recordRetirement(buf, &rhi);
    }
  }
  if(free)
    freeParkedWhenDestroyed(rhi);
}

int RenderList::adoptedBufferCount() noexcept
{
  std::lock_guard lck{g_retiredMutex};
  return (int)g_adopted.size();
}

namespace
{
void releaseResourceOn(QRhi* rhi, QRhiResource* res);
}

void RenderList::releaseBuffer(QRhiBuffer* buf)
{
  if(!buf)
    return;

  for(auto& vb : m_vertexBuffers)
  {
    for(auto& stored_buffer : vb.second.buffers)
    {
      if(stored_buffer.handle != buf)
        continue;

      // Owned entries are deleted by release().
      if(stored_buffer.owned)
        return;

      // Borrowed entry: the producer is releasing the handle right now, so the
      // pool must stop pointing at it. update_vbo reallocates a null slot.
      stored_buffer.handle = nullptr;
    }
  }

  {
    std::lock_guard lck{g_retiredMutex};
    // Still adopted somewhere: the owner is done with it, the consumer is
    // not. The last drop frees it; until then it stays a live object holding
    // the last contents its owner wrote.
    if(auto it = g_adopted.find(buf); it != g_adopted.end() && it->second.refs > 0)
    {
      it->second.orphaned = true;
      return;
    }
    recordRetirement(buf, state.rhi);
  }
  // Don't call destroy() immediately — the buffer may still be referenced
  // by pending uploadStaticBuffer operations in the current frame's batch.
  // The registry entry hands it to deleteLater() once it ages out, and frees
  // it with the QRhi if that goes first.
  if(state.rhi)
    freeParkedWhenDestroyed(*state.rhi);
  else
    releaseResourceOn(nullptr, buf);
}

namespace
{
std::mutex g_parkedMutex;
std::vector<std::pair<QRhi*, QRhiResource*>> g_parked;

std::vector<QRhiResource*> takeParked(const QRhi* rhi)
{
  std::vector<QRhiResource*> out;
  std::lock_guard lck{g_parkedMutex};
  for(auto it = g_parked.begin(); it != g_parked.end();)
  {
    if(it->first == rhi)
    {
      out.push_back(it->second);
      it = g_parked.erase(it);
    }
    else
      ++it;
  }
  return out;
}

void freeParked(QRhi* rhi)
{
  for(auto* r : takeParked(rhi))
    delete r;

  // The retired buffers this QRhi's entries still own; the entries go with
  // them, since the addresses are free again.
  std::vector<QRhiBuffer*> owned;
  {
    std::lock_guard lck{g_retiredMutex};
    for(auto it = g_retired.begin(); it != g_retired.end();)
    {
      if(it->second.rhi == rhi)
      {
        owned.push_back(const_cast<QRhiBuffer*>(it->first));
        it = g_retired.erase(it);
      }
      else
        ++it;
    }
    g_anyRetired.store(!g_retired.empty(), std::memory_order_relaxed);
  }
  for(auto* b : owned)
    delete b;
}

#if QT_VERSION < QT_VERSION_CHECK(6, 7, 0)
// Without the keyed addCleanupCallback, each call would add one more callback.
std::vector<QRhi*> g_watchedRhis;
#endif

void freeParkedWhenDestroyed(QRhi& rhi)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
  rhi.addCleanupCallback(&g_parked, freeParked);
#else
  {
    std::lock_guard lck{g_parkedMutex};
    if(std::find(g_watchedRhis.begin(), g_watchedRhis.end(), &rhi)
       != g_watchedRhis.end())
      return;
    g_watchedRhis.push_back(&rhi);
  }
  rhi.addCleanupCallback([](QRhi* rhi) {
    {
      std::lock_guard lck{g_parkedMutex};
      std::erase(g_watchedRhis, rhi);
    }
    freeParked(rhi);
  });
#endif
}

void releaseResourceOn(QRhi* rhi, QRhiResource* res)
{
  if(!rhi || rhi->isRecordingFrame())
  {
    res->deleteLater();
    return;
  }
  {
    std::lock_guard lck{g_parkedMutex};
    g_parked.emplace_back(rhi, res);
  }
  freeParkedWhenDestroyed(*rhi);
}
}

void RenderList::releaseResource(QRhi& rhi, QRhiResource* res)
{
  if(!res)
    return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
  SCORE_ASSERT(res->rhi() == &rhi);
#endif
  releaseResourceOn(&rhi, res);
}

void RenderList::retireResourcesReleasedOutsideFrame() noexcept
{
  if(!state.rhi)
    return;
  for(auto* r : takeParked(state.rhi))
    r->deleteLater();
}

static std::atomic_int g_staleBindings{0};

int RenderList::staleBindingCount() noexcept
{
  return g_staleBindings.load(std::memory_order_relaxed);
}
void RenderList::resetStaleBindingCount() noexcept
{
  g_staleBindings.store(0, std::memory_order_relaxed);
}

bool RenderList::strictBindingsEnabled() noexcept
{
  static const bool on = qEnvironmentVariableIsSet("SCORE_GFX_STRICT_BINDINGS");
  return on;
}

bool RenderList::hasRetiredBinding(const QRhiShaderResourceBindings& srb) noexcept
{
  for(auto it = srb.cbeginBindings(); it != srb.cendBindings(); ++it)
  {
    const auto& d
        = *reinterpret_cast<const QRhiShaderResourceBinding::Data*>(&(*it));
    const QRhiBuffer* b = nullptr;
    switch(d.type)
    {
      case QRhiShaderResourceBinding::UniformBuffer:
        b = d.u.ubuf.buf;
        break;
      case QRhiShaderResourceBinding::BufferLoad:
      case QRhiShaderResourceBinding::BufferStore:
      case QRhiShaderResourceBinding::BufferLoadStore:
        b = d.u.sbuf.buf;
        break;
      default:
        continue;
    }
    if(isRetiringBuffer(b))
      return true;
  }
  return false;
}

bool RenderList::checkBindingsLive(
    const QRhiShaderResourceBindings& srb, const char* where) const noexcept
{
  bool ok = true;
  for(auto it = srb.cbeginBindings(); it != srb.cendBindings(); ++it)
  {
    // Same access pattern as replaceBuffer() in Utils.cpp: QRhi exposes no
    // public reader for a binding's payload.
    const auto& d
        = *reinterpret_cast<const QRhiShaderResourceBinding::Data*>(&(*it));
    const QRhiBuffer* b = nullptr;
    switch(d.type)
    {
      case QRhiShaderResourceBinding::UniformBuffer:
        b = d.u.ubuf.buf;
        break;
      case QRhiShaderResourceBinding::BufferLoad:
      case QRhiShaderResourceBinding::BufferStore:
      case QRhiShaderResourceBinding::BufferLoadStore:
        b = d.u.sbuf.buf;
        break;
      default:
        continue;
    }
    if(isRetiredBuffer(b))
    {
      ok = false;
      g_staleBindings.fetch_add(1, std::memory_order_relaxed);
      qWarning(
          "score.gfx: %s binds buffer %p \"%s\" at binding %d, which was "
          "retired: the producer released it and this consumer never re-read "
          "the handle",
          where ? where : "(unknown)", (const void*)b,
          retiredBufferName(b).constData(), d.binding);
    }
  }
  return ok;
}

bool RenderList::maybeRebuild(bool force)
{
  bool rebuilt = false;
  const QSize outputSize = state.renderSize;
  if(outputSize != m_lastSize || !m_built || force)
  {
    // Drain the in-flight command buffer before the mid-frame release()+init().
    //
    // maybeRebuild runs from renderInternal, inside Window::render's
    // beginFrame/endFrame brackets. release() deletes SRBs, samplers and UBOs that
    // the resource-update batch already queued into cbD->commands may reference, as
    // may ScenePreprocessor's beginExternal/copyBuffer/endExternal block, which
    // flushes cbD->commands into the VkCommandBuffer synchronously.
    //
    // finish() mid-frame is documented and supported: it submits the partial CB,
    // waits on the queue, then restarts a fresh CB on the same slot, leaving the
    // queue empty and the resources safe to tear down.
    //
    // Triggers only on the first frame after a resize or forced rebuild.
    //
    // Unconditional, not gated on isRecordingFrame(): a surface resize goes
    // exposeEvent() -> resizeSwapChain() -> onResize() and rebuilds from
    // OUTSIDE a frame, where skipping the drain releases nodes while already
    // submitted frames are still executing, so a descriptor set outlives the
    // texture it points at -- an MMU fault on a GPU read from an unmapped
    // address in a fragment shader.
    //
    // QRhi::finish() is documented as callable "inside and outside of a frame,
    // but not inside a pass", and outside one it both waits on the queue and
    // "executes all deferred operations, like ... resource releases" -- which
    // is precisely what has to happen before release() runs.
    if(state.rhi)
      state.rhi->finish();

    m_built = false;
    release();

    // Now we have the nodes in the order in which they are going to
    // be processed

    init();

    m_requiresDepth = false;
    for(auto node : nodes)
      m_requiresDepth |= node->requiresDepth;

    // Create all input render targets centrally before any node init().
    // This ensures RTs are available regardless of init order,
    // which is required for delayed (feedback) edges.
    createAllInputRenderTargets();

    for(auto node : renderers)
    {
      node->init(*this, *m_initialBatch);
      node->materialChanged = true;
      node->geometryChanged = true;
      node->renderTargetSpecsChanged = true;
    }

    m_lastSize = outputSize;
    m_built = true;
    m_outputTargetsStale = false;
    m_renderSizeChanged = false;
    rebuilt = true;
  }
  return rebuilt;
}

void RenderList::rebuildOutputTargets(QRhiResourceUpdateBatch& res)
{
  m_outputTargetsStale = false;

  auto out_it = output.renderedNodes.find(this);
  if(out_it == output.renderedNodes.end())
    return;
  auto* outRenderer = out_it->second;

  // The output renderer's targets are the ones that follow the output size and
  // the depth requirement; its init() reads both. Passes drawing into them are
  // built against their render pass, so they are rebuilt around it. Upstream
  // renderers keep everything else.
  //
  // Drained first for the same reason as maybeRebuild: this runs inside the
  // frame, and the output renderer's resources may still be referenced by work
  // in flight.
  if(state.rhi)
    state.rhi->finish();

  for(auto* in : output.input)
    for(auto* edge : in->edges)
      if(auto src_it = edge->source->node->renderedNodes.find(this);
         src_it != edge->source->node->renderedNodes.end())
        src_it->second->removeOutputPass(*this, *edge);

  outRenderer->release(*this);
  outRenderer->init(*this, res);
  outRenderer->checkForChanges();
  outRenderer->materialChanged = true;
  outRenderer->geometryChanged = true;
  outRenderer->renderTargetSpecsChanged = false;

  for(auto* in : output.input)
    for(auto* edge : in->edges)
      if(auto src_it = edge->source->node->renderedNodes.find(this);
         src_it != edge->source->node->renderedNodes.end())
        src_it->second->addOutputPass(*this, *edge, res);

  // update() uploads the output UBO, render size included, when not ready.
  m_ready = false;
}

TextureRenderTarget RenderList::renderTargetForOutput(const Edge& edge) const noexcept
{
  if((edge.sink->flags & Flag::SingleCable) == Flag::SingleCable && edge.source
     && edge.source->node)
    if(auto it = edge.source->node->renderedNodes.find(this);
       it != edge.source->node->renderedNodes.end() && it->second
       && it->second->textureForOutput(*edge.source))
      return {};

  // Check renderer's own override first (output nodes, Crousti/halp renderers
  // that manage their own render targets)
  if(auto sink_node = edge.sink->node)
    if(auto it = sink_node->renderedNodes.find(this);
       it != sink_node->renderedNodes.end())
    {
      auto renderer = it->second;
      auto tex = renderer->renderTargetForInput(*edge.sink);
      if(tex.renderTarget && tex.renderPass)
        return tex;
    }

  if(edge.source && edge.source->node == edge.sink->node)
    if(auto it = m_selfFeedbackTargets.find(edge.sink); it != m_selfFeedbackTargets.end())
      if(it->second.back.renderTarget && it->second.back.renderPass)
        return it->second.back;

  // Fall through to centralized render target map.
  // This covers nodes whose renderers don't manage their own RTs
  // (ISF, CSF, etc.) and delayed (feedback) edges where the sink
  // renderer may not have been init'd yet.
  if(auto it = m_inputRenderTargets.find(edge.sink); it != m_inputRenderTargets.end())
    if(it->second.renderTarget && it->second.renderPass)
      return it->second;

  return {};
}

QRhiTexture* RenderList::previewSource(const Node& node, int port) const noexcept
{
  if(port < 0 || port >= int(node.output.size()))
    return nullptr;
  // Not only image ports: what an edge of the port draws into is what the
  // preview shows, as it would in an output of its own
  const Port& out = *node.output[port];
  auto rn = node.renderedNodes.find(const_cast<RenderList*>(this));
  if(rn == node.renderedNodes.end() || !rn->second)
    return nullptr;
  if(auto* tex = rn->second->textureForOutput(out))
    return tex;

  // A target the node renders into alone shows only it; one it shares with
  // other cables into the same inlet shows what that inlet receives
  QRhiTexture* shared{};
  for(Edge* edge : out.edges)
  {
    if(!edge || !edge->sink || !edge->sink->node || edge->sink->node == &node)
      continue;
    if(edge->sink->node->renderedNodes.find(const_cast<RenderList*>(this))
       == edge->sink->node->renderedNodes.end())
      continue;
    const auto rt = renderTargetForOutput(*edge);
    if(!rt.texture || rt.arrayLayers > 1 || rt.multiViewCount > 1)
      continue;
    if(edge->sink->edges.size() == 1)
      return rt.texture;
    if(!shared)
      shared = rt.texture;
  }
  return shared;
}

bool RenderList::rendersLive() const noexcept
{
  using namespace std::chrono_literals;
  return std::chrono::steady_clock::now() - m_lastRender < 1s;
}

const RenderList* RenderList::previewHost(const Node& node, int port) noexcept
{
  const RenderList* hub{};
  for(const auto& [rl, rn] : node.renderedNodes)
  {
    if(!rl || !rn)
      continue;
    if(!rl->output.preview)
    {
      if(rl->rendersLive() && rl->previewSource(node, port))
        return rl;
    }
    else if(rl->output.previewHub && !hub)
      hub = rl;
  }
  return hub;
}

void RenderList::PreviewTapTarget::release()
{
  pipeline.release();
  if(sampler)
    sampler->deleteLater();
  sampler = nullptr;
  rt.release();
  source = nullptr;
  readback.reset();
}

void RenderList::retirePreviewTap(PreviewTapTarget& t)
{
  if(t.readback && state.rhi)
    m_retiredPreviewReadbacks.push_back(
        {t.readback, frame + state.rhi->resourceLimit(QRhi::FramesInFlight) + 1});
  t.release();
}

void RenderList::releasePreviewTaps()
{
  // A readback recorded in a frame still in flight writes its result when that
  // frame completes, whoever else still holds the result
  const bool pending
      = !m_retiredPreviewReadbacks.empty()
        || std::any_of(m_previewTaps.begin(), m_previewTaps.end(), [](const auto& t) {
             return t.readback != nullptr;
           });
  if(pending && state.rhi)
    state.rhi->finish();
  for(auto& t : m_previewTaps)
    t.release();
  m_previewTaps.clear();
  m_retiredPreviewReadbacks.clear();
}

namespace
{
//! What a preview tap draws its texture with, in the orientation of the
//! preview outputs (InvertYRenderer). `grey`: the first channel, of one
//! channel or depth, on all three.
QString previewTapShader(TextureKind kind, bool grey, const QRhi& rhi)
{
  const QString shown = grey ? QStringLiteral("vec4(c.rrr, 1.0)") : QStringLiteral("c");
  if(kind == TextureKind::Texture2D)
    return QStringLiteral(R"_(#version 450
          layout(location = 0) in vec2 v_texcoord;
          layout(location = 0) out vec4 fragColor;
          layout(binding = 3) uniform sampler2D tex;
          void main()
          {
#if defined(QSHADER_MSL) || defined(QSHADER_HLSL)
            vec4 c = texture(tex, v_texcoord);
#else
            vec4 c = texture(tex, vec2(v_texcoord.x, 1. - v_texcoord.y));
#endif
            fragColor = %1;
          }
          )_")
        .arg(shown);

  // Everything it holds, tiled: see ShownTexture
  QString s = QStringLiteral(R"_(#version 450
layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;
)_");
  s += shownTextureGlsl(kind, 3, "tex");
  s += QStringLiteral(R"_(
void main()
{
#if defined(QSHADER_MSL) || defined(QSHADER_HLSL)
  vec2 uv = v_texcoord;
#else
  vec2 uv = vec2(v_texcoord.x, 1. - v_texcoord.y);
#endif
  bool inside;
  vec4 c = shownSample(uv, 1, 0, %1, inside);
  fragColor = inside ? %2 : vec4(0.12, 0.12, 0.12, 1.0);
}
)_")
           .arg(rhi.isYUpInNDC() ? QStringLiteral("true") : QStringLiteral("false"))
           .arg(shown);
  return s;
}

//! Whether a texture of one float channel can be read back
bool readsBackFloat(QRhi& rhi)
{
  if(rhi.isFeatureSupported(QRhi::ReadBackAnyTextureFormat))
    return true;
#if QT_CONFIG(opengl) && QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
  // QRhi never reports the feature on OpenGL, as GLES only has to read RGBA
  // back: glReadPixels of a desktop OpenGL reads any colour format. Before Qt
  // 6.8, QRhi read R16F and R32F as RGBA8, whatever the OpenGL.
  if(rhi.backend() == QRhi::OpenGLES2)
  {
    const auto* native = static_cast<const QRhiGles2NativeHandles*>(rhi.nativeHandles());
    return native && native->context && !native->context->isOpenGLES();
  }
#endif
  return false;
}

//! What a tap draws a texture of these values into. Values outside of
//! [0, 1] are kept in a float target, for the consumer to show over their
//! range (Gfx::previewImage); the others fit 8 bits.
QRhiTexture::Format previewTapFormat(QRhi& rhi, TextureValues values)
{
  // Where it cannot be read back: grey in 8 bits, clamped
  if(values == TextureValues::Ranged && readsBackFloat(rhi))
    for(auto fmt : {QRhiTexture::R32F, QRhiTexture::R16F})
      if(rhi.isTextureFormatSupported(fmt))
        return fmt;
  return QRhiTexture::RGBA8;
}
}

void RenderList::renderPreviewTaps(QRhiCommandBuffer& commands, QRhiResourceUpdateBatch*& res)
{
  // Of the editor's own outputs, only the hub hosts taps: for the nodes no
  // output of the patch renders
  if(output.preview && !output.previewHub)
  {
    if(!m_previewTaps.empty() || !m_retiredPreviewReadbacks.empty())
      releasePreviewTaps();
    return;
  }

  std::erase_if(m_retiredPreviewReadbacks, [this](const auto& r) { return r.until <= frame; });

  bool tapsTookBatch = false;

  for(Node* node : nodes)
  {
    for(const auto& tap : node->previewTaps)
    {
      // Several lists may render the node: exactly one reads each tap back
      if(previewHost(*node, tap->port) != this)
        continue;
      QRhiTexture* src = previewSource(*node, tap->port);
      tap->readable = src != nullptr;
      if(!src || !tap->active || !tap->readback)
        continue;

      auto it = std::find_if(m_previewTaps.begin(), m_previewTaps.end(), [&](const auto& t) {
        return t.tap.lock() == tap;
      });
      if(it == m_previewTaps.end())
      {
        m_previewTaps.push_back({});
        it = m_previewTaps.end() - 1;
        it->tap = tap;
      }
      auto& t = *it;
      t.visited = frame;

      // Read back only once the consumer took the previous image
      if(!tap->wanted.load(std::memory_order_relaxed))
        continue;

      // As large as asked, with the aspect of the texture; a texture of
      // several images shows them all, tiled as the views' Overview does
      const TextureShape shape = TextureShape::of(*src);
      const TextureValues values = textureValues(*src);
      const QSize in
          = shape.kind == TextureKind::Texture2D
                ? src->pixelSize()
                : ShownTexture::of(shape, TextureLayout::Overview, 0., 0).size(4096);
      QSize sz = in.scaled(tap->size, Qt::KeepAspectRatio);
      sz = sz.expandedTo({1, 1}).boundedTo(in.expandedTo({1, 1}));

      if(!res)
        res = state.rhi->nextResourceUpdateBatch();
      if(!res)
        break;

      // The pipeline is built once per kind of texture and of values: a
      // target of another size has the same format, so its render pass is
      // compatible with it
      if(t.pipeline.pipeline && (t.kind != shape.kind || t.values != values))
        t.pipeline.release();
      // Depth and float textures are not filterable everywhere
      const auto filter
          = values == TextureValues::Ranged ? QRhiSampler::Nearest : QRhiSampler::Linear;
      if(t.sampler && t.sampler->magFilter() != filter)
      {
        t.pipeline.release();
        t.sampler->deleteLater();
        t.sampler = nullptr;
      }
      const auto format = previewTapFormat(*state.rhi, values);
      if(!t.rt.texture || t.rt.texture->pixelSize() != sz || t.rt.texture->format() != format)
      {
        if(t.rt.texture && t.rt.texture->format() != format)
          t.pipeline.release();
        t.rt.release();
        t.rt = createRenderTarget(state, format, sz, 1, false);
        if(!t.rt.texture)
          continue;
      }
      if(!t.pipeline.pipeline)
      {
        const auto& mesh = defaultTriangle();
        t.mesh = initMeshBuffer(mesh, *res);
        try
        {
          const bool grey = values != TextureValues::Color;
          auto& shaders = m_previewShaders[int(shape.kind)][grey];
          if(!shaders.first.isValid() || !shaders.second.isValid())
            shaders = makeShaders(
                state, mesh.defaultVertexShader(),
                previewTapShader(shape.kind, grey, *state.rhi));
          if(!t.sampler)
          {
            t.sampler = state.rhi->newSampler(
                filter, filter, QRhiSampler::None,
                QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge,
                QRhiSampler::ClampToEdge);
            t.sampler->setName("RenderList::previewTap");
            t.sampler->create();
          }
          const Sampler samplers[]{{t.sampler, src}};
          // Opaque colour is written as it is, so that no float target needs
          // blending, which is optional for them
          t.pipeline
              = grey ? buildPipeline(
                           *this, mesh, shaders.first, shaders.second, t.rt, nullptr,
                           nullptr, samplers, QRhiGraphicsPipeline::TargetBlend{})
                     : buildPipeline(
                           *this, mesh, shaders.first, shaders.second, t.rt, nullptr,
                           nullptr, samplers);
        }
        catch(...)
        {
        }
        t.source = src;
        t.kind = shape.kind;
        t.values = values;
        if(!t.pipeline.pipeline)
          continue;
      }
      else if(t.source != src)
      {
        replaceTexture(*t.pipeline.srb, t.sampler, src);
        t.source = src;
      }

      commands.beginPass(t.rt.renderTarget, Qt::black, {1.0f, 0}, res);
      res = nullptr;
      tapsTookBatch = true;
      commands.setGraphicsPipeline(t.pipeline.pipeline);
      commands.setShaderResources(t.pipeline.srb);
      commands.setViewport(QRhiViewport(0, 0, sz.width(), sz.height()));
      defaultTriangle().draw(t.mesh, commands);
      auto* rb = state.rhi->nextResourceUpdateBatch();
      if(rb)
      {
        rb->readBackTexture(QRhiReadbackDescription{t.rt.texture}, tap->readback.get());
        // Kept alive until the frame completes the readback
        if(t.readback != tap->readback)
        {
          if(t.readback)
            m_retiredPreviewReadbacks.push_back(
                {std::move(t.readback),
                 frame + state.rhi->resourceLimit(QRhi::FramesInFlight) + 1});
          t.readback = tap->readback;
        }
        tap->wanted.store(false, std::memory_order_relaxed);
        tap->frames++;
      }
      commands.endPass(rb);
    }
  }

  // The taps that went away, went inactive or moved to another list
  for(auto it = m_previewTaps.begin(); it != m_previewTaps.end();)
  {
    if(it->visited != frame || it->tap.expired())
    {
      retirePreviewTap(*it);
      it = m_previewTaps.erase(it);
    }
    else
      ++it;
  }

  // The output records into the batch it was handed, if any: the taps took
  // it. Null when the pool is exhausted, which the output's own pass handles.
  if(!res && tapsTookBatch)
    res = state.rhi->nextResourceUpdateBatch();
}

BufferView RenderList::bufferForInput(const Edge& edge) const noexcept
{
  if(auto source_node = edge.source->node)
    if(auto source_it = source_node->renderedNodes.find(this);
       source_it != source_node->renderedNodes.end())
      if(auto source_renderer = source_it->second)
        return source_renderer->bufferForOutput(*edge.source);

  return {};
}
bool RenderList::isEarlyRequest(const Edge& edge) const noexcept
{
  if(!edge.source || !edge.sink)
    return false;
  const Node* source = edge.source->node;
  // nodes starts with the output: what comes before the source is rendered
  // after it.
  bool later = false;
  for(const Node* node : nodes)
  {
    if(node == source)
      return later;
    if(node == edge.sink->node)
      return false;
    later = later || ossia::any_of(source->output, [node](const Port* out) {
              return ossia::any_of(
                  out->edges, [node](const Edge* e) { return e->sink->node == node; });
            });
  }
  return false;
}

BufferView RenderList::bufferForOutput(const Edge& edge) const noexcept
{
  if(auto sink_node = edge.sink->node)
    if(auto sink_it = sink_node->renderedNodes.find(this);
       sink_it != sink_node->renderedNodes.end())
      if(auto sink_renderer = sink_it->second)
        return sink_renderer->bufferForInput(*edge.source);

  return {};
}

QRhiTexture::Format imageTextureFormat(const QRhi& rhi) noexcept
{
  return rhi.isTextureFormatSupported(QRhiTexture::BGRA8) ? QRhiTexture::BGRA8
                                                          : QRhiTexture::RGBA8;
}

QImage adaptImageFormat(QImage img, QRhiTexture::Format fmt)
{
  const bool premultiplied = img.format() == QImage::Format_ARGB32_Premultiplied
                             || img.format() == QImage::Format_RGBA8888_Premultiplied;

  QImage::Format wanted{};
  if(fmt == QRhiTexture::BGRA8)
    wanted = premultiplied ? QImage::Format_ARGB32_Premultiplied : QImage::Format_ARGB32;
  else
    wanted = premultiplied ? QImage::Format_RGBA8888_Premultiplied
                           : QImage::Format_RGBA8888;

  if(img.format() != wanted)
    img.convertTo(wanted);
  return img;
}

QImage RenderList::adaptImage(const QImage& frame)
{
  auto res = resizeTexture(frame, m_minTexSize, m_maxTexSize);
  return adaptImageFormat(std::move(res), imageTextureFormat(*state.rhi));
  //if(m_flip)
  //  res = std::move(res).mirrored();
  //return res;
}

RenderList::Buffers RenderList::acquireMesh(
    const ossia::geometry_spec& spec, QRhiResourceUpdateBatch& res, const Mesh* current,
    MeshBuffers currentbufs) noexcept
{
  auto& rhi = *state.rhi;
  // 1. Try to find mesh from the exact same geometry
  const auto& [p, f] = spec;

  if(auto it = m_customMeshCache.find(spec); it != m_customMeshCache.end())
  {
    if(auto m = const_cast<CustomMesh*>(safe_cast<const CustomMesh*>(it->second)))
    {
      auto meshbufs_it = this->m_vertexBuffers.find(m);
      SCORE_ASSERT(meshbufs_it != this->m_vertexBuffers.end());
      auto& mb = meshbufs_it->second;

      if(auto cur_idx = p->dirty_index; m->dirtyGeometryIndex != cur_idx)
      {
        m->reload(*p, f);
        m->update(rhi, mb, res);
        for(auto& mesh: p->meshes) {
          for(auto& buf : mesh.buffers) {
            buf.dirty = false;
          }
        }

        // FIXME atomic !!
        m->dirtyGeometryIndex = cur_idx;
      }
      else
      {
        bool dirty = false;
        for(auto& mesh: p->meshes) {
          for(auto& buf : mesh.buffers) {
            dirty |= buf.dirty;
          }
        }

        if(dirty)
        {
          m->reload(*p, f);
          m->update(rhi, mb, res);
          for(auto& mesh: p->meshes) {
            for(auto& buf : mesh.buffers) {
              buf.dirty = false;
            }
          }
        }
      }

      return {m, mb};
    }
  }

  // 2. If not found try to see if the mesh is already used
  for(auto it = m_customMeshCache.begin(); it != m_customMeshCache.end(); ++it)
  {
    if(it->second == current)
    {
      if(auto m = const_cast<CustomMesh*>(safe_cast<const CustomMesh*>(current)))
      {
        auto meshbufs_it = this->m_vertexBuffers.find(m);
        SCORE_ASSERT(meshbufs_it != this->m_vertexBuffers.end());
        auto& mb = currentbufs;
        auto cur_idx = p->dirty_index;

        m->reload(*p, f);
        m->update(rhi, mb, res);

        for(auto& mesh: p->meshes) {
          for(auto& buf : mesh.buffers) {
            buf.dirty = false;
          }
        }

        m->dirtyGeometryIndex = cur_idx;

        // Sync the vertex buffer cache so that path 1 on subsequent frames
        // picks up the updated handles (especially gpu_buffer pointers that
        // were replaced rather than resized in-place).
        meshbufs_it->second = mb;

        // Re-key: erase stale entry and insert under the new geometry_spec
        // to prevent cache growth from feedback loops creating new shared_ptrs each frame.
        m_customMeshCache.erase(it);
        m_customMeshCache[spec] = m;

        return {m, mb};
      }
    }
  }

  // 3. Really not found, we allocate a new mesh for good.
  // A producer re-created by a graph edit publishes a new geometry_spec, so
  // first free the meshes (and their vertex buffers) that the previous ones
  // left behind.
  sweepMeshCache();
  auto m = new CustomMesh{*p, f};
  auto meshbufs = initMeshBuffer(*m, res);

#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
  // Well-known _indirect_draw / _indirect_draw_indexed auxiliary buffer
  // convention.
  //
  // Both auxiliaries carry 5-word records at a uniform stride of 20, but the
  // word ORDER is the GPU ABI and differs between them, because
  // QRhiDrawIndirectCommand is 4 u32 and QRhiDrawIndexedIndirectCommand is 5:
  //
  //   _indirect_draw_indexed  { indexCount, instanceCount, firstIndex,
  //                             baseVertex, firstInstance }
  //                           == QRhiDrawIndexedIndirectCommand
  //
  //   _indirect_draw          { vertexCount, instanceCount, firstVertex,
  //                             firstInstance, baseVertex (unused) }
  //                           words 0..3 == QRhiDrawIndirectCommand
  //
  // The producer picks the shape (libisf emits the matching GLSL struct for a
  // geometry resource's INDIRECT block; ScenePreprocessor writes it directly),
  // so both are GPU-safe here. Feeding the indexed order to drawIndirect()
  // makes the GPU read firstInstance out of word 3 while the CPU readback path
  // reads word 4.
  if(!meshbufs.useIndirectDraw && !p->meshes.empty())
  {
    const auto& mesh = p->meshes[0];
    if(auto* aux_idx = mesh.find_auxiliary("_indirect_draw_indexed"))
    {
      if(aux_idx->buffer >= 0 && aux_idx->buffer < (int)mesh.buffers.size())
      {
        const auto& buf_data = mesh.buffers[aux_idx->buffer].data;
        if(auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&buf_data))
        {
          if(gpu->handle)
          {
            // Derive the command count from the aux region size; without it
            // the count defaults to 1 and only the first command is drawn.
            // enableIndirectDraw() supplies the stride, which must never be
            // omitted -- see its comment.
            const int64_t off = std::max<int64_t>(0, aux_idx->byte_offset);
            const int64_t avail = (aux_idx->byte_size > 0)
                ? aux_idx->byte_size
                : (int64_t)gpu->byte_size - off;
            meshbufs.enableIndirectDraw(
                static_cast<QRhiBuffer*>(gpu->handle), true, avail,
                (quint32)off);
          }
        }
      }
    }
    else if(auto* aux_nonidx = mesh.find_auxiliary("_indirect_draw"))
    {
      // Non-indexed: words 0..3 of each record are a native
      // QRhiDrawIndirectCommand, so drawIndirect() at stride 20 reads
      // firstInstance from the right word.
      if(aux_nonidx->buffer >= 0 && aux_nonidx->buffer < (int)mesh.buffers.size())
      {
        const auto& buf_data = mesh.buffers[aux_nonidx->buffer].data;
        if(auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&buf_data))
        {
          if(gpu->handle)
          {
            const int64_t off = std::max<int64_t>(0, aux_nonidx->byte_offset);
            const int64_t avail = (aux_nonidx->byte_size > 0)
                ? aux_nonidx->byte_size
                : (int64_t)gpu->byte_size - off;
            meshbufs.enableIndirectDraw(
                static_cast<QRhiBuffer*>(gpu->handle), false, avail,
                (quint32)off);
            if(meshbufs.indirectDrawCount == 0)
              meshbufs.indirectDrawCount = 1;
          }
        }
      }
    }
  }
#endif

  this->m_customMeshCache[{p, f}] = m;
  return {m, meshbufs};
}

void RenderList::sweepMeshCache() noexcept
{
  for(auto it = m_customMeshCache.begin(); it != m_customMeshCache.end();)
  {
    const auto& [spec, mesh] = *it;
    const bool orphan = spec.meshes.use_count() == 1
                        && std::none_of(renderers.begin(), renderers.end(), [m = mesh](NodeRenderer* r) {
      return r && r->currentMesh() == m;
    });
    if(!orphan)
    {
      ++it;
      continue;
    }

    if(auto vb = m_vertexBuffers.find(mesh); vb != m_vertexBuffers.end())
    {
      // Same ownership rule as release(): borrowed gpu_buffer handles belong
      // to their producer.
      for(auto& b : vb->second.buffers)
        if(b.owned && b.handle)
          b.handle->deleteLater();
      m_vertexBuffers.erase(vb);
    }
    delete mesh;
    it = m_customMeshCache.erase(it);
  }
}

void RenderList::clearRenderers()
{
  renderers.clear();

  // Necessary so that we re-go through init() on the next frame
  m_built = false;
}

bool RenderList::resizeSwapchainSizedTargets(QSize newOutputSize, QSize newRenderSize)
{
  // Bail to fallback if there's nothing to resize. The fallback
  // (recreateOutputRenderList) handles initial output setup.
  if(newOutputSize.width() <= 0 || newOutputSize.height() <= 0)
    return false;
  if(newRenderSize.width() <= 0 || newRenderSize.height() <= 0)
    return false;
  if(renderers.empty())
    return false;

  // Already at the right size — no-op success. Avoids a wasted
  // round-trip through maybeRebuild when Qt fires multiple onResize
  // callbacks for the same final size. m_lastSize tracks state.renderSize
  // (see markBuilt / maybeRebuild), so it is the render size that has to
  // match it, not the swapchain size.
  if(newRenderSize == m_lastSize && newOutputSize == state.outputSize)
    return true;

  state.renderSize = newRenderSize;
  state.outputSize = newOutputSize;
  if(newRenderSize != m_lastSize)
    m_renderSizeChanged = true;
  m_lastSize = newRenderSize;
  m_outputTargetsStale = true;

  return true;
}

bool RenderList::requiresDepth(const Port& p) const noexcept
{
  for(auto& edge : p.edges)
    if(edge->source->node->requiresDepth)
      return true;

  return false;
}

QSize RenderList::renderSize(const Edge* e) const noexcept
{
  if(!e)
    return this->m_state->renderSize;

  auto rt = this->renderTargetForOutput(*e);
  if(!rt.texture)
    return this->m_state->renderSize;

  return rt.texture->pixelSize();
}

const Mesh& RenderList::defaultQuad() const noexcept
{
  static const TexturedQuad m{true};
  return m;
  /*
  if(!m_flip)
  {
    static const TexturedQuad m{true};
    return m;
  }
  else
  {
    static const TexturedQuad m{true};
    return m;
  }
  */
}

const Mesh& RenderList::defaultTriangle() const noexcept
{
  static const TexturedTriangle m{false};
  return m;
  /*
  if(!m_flip)
  {
    static const TexturedTriangle m{true};
    return m;
  }
  else
  {
    static const TexturedTriangle m{true};
    return m;
  }
  */
}

static void update_date_for_shaders(float (&date)[4]) noexcept {
  using namespace std::chrono;
  const auto now = system_clock::now();
  const auto sys_days_tp = floor<days>(now);
  const year_month_day ymd{sys_days_tp};
  const auto time_of_day = duration_cast<seconds>(now - sys_days_tp);

  date[0] = (int32_t)ymd.year();
  date[1] = (uint32_t)ymd.month();
  date[2] = (uint32_t)ymd.day();
  date[3] = (uint32_t)time_of_day.count();
}

void RenderList::render(QRhiCommandBuffer& commands, bool force) noexcept
{
  m_lastRender = std::chrono::steady_clock::now();
  if(m_rendering)
  {
    if((m_nestedRenders++ % 600) == 0)
      qWarning().nospace().noquote()
          << "score.gfx: RenderList::render refused: this list is already rendering, "
             "so the nested render was skipped. It was reached from inside that frame: "
             "a node's renderer or a readback callback rendered the list again. Call "
             "renderFrames/grab outside a node's tick() or a readback callback. "
             "(occurrence "
          << m_nestedRenders << ")";
    return;
  }
  m_rendering = true;

  try
  {
    renderImpl(commands, force);
  }
  catch(const std::exception& e)
  {
    if((m_renderFailures++ % 600) == 0)
      qWarning() << "RenderList::render: aborted this frame:" << e.what()
                 << "(occurrence" << m_renderFailures << ")";
  }
  catch(...)
  {
    if((m_renderFailures++ % 600) == 0)
      qWarning() << "RenderList::render: aborted this frame: unknown exception"
                 << "(occurrence" << m_renderFailures << ")";
  }

  // Outside the try: every once-per-frame gate in the graph keys on this
  // counter, so a frame that aborts must still advance it or those nodes
  // never run again.
  frame++;
  noteFrameCompleted();
  m_rendering = false;
}

void RenderList::renderImpl(QRhiCommandBuffer& commands, bool force)
{
  if(!dateFromStepClock)
    update_date_for_shaders(this->currentDate);

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)
  // The QRhi frame this render is recorded in has begun in this slot: the
  // frame that last used the slot has completed, and what the ray tracing
  // nodes retired with it can go. `frame` changes on every render.
  if(m_rayTracing && state.rhi)
    m_rayTracing->retire.beginFrame(
        m_rayTracing->dev, state.rhi->currentFrameSlot(), uint64_t(frame));
#endif

  if(renderers.size() <= 1 && !force)
    return;

  // Cleared on every exit path so currentCommandBuffer() can never hand a
  // stale pointer to a strategy recording outside a frame.
  struct CommandScope
  {
    QRhiCommandBuffer*& slot;
    ~CommandScope() { slot = nullptr; }
  } commandScope{m_currentCommands};
  m_currentCommands = &commands;

  // Frame counter and wall-clock timer: the frame header carries the time since
  // the previous render() entry, covering CPU record plus any synchronous GPU
  // waits inside setShaderResources / beginPass.
  //
  // The GPU time is read CB-wide and attributed to the "frame" label; QRhi only
  // exposes CB-scoped timings, and lastCompletedGpuTime() returns the PREVIOUS
  // frame's elapsed time, which the panel reports as such.
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
  // Diagnostic frame number: the per-instance `frame` member (incremented at
  // the end of render()), so it is attributed to THIS RenderList rather than
  // to a process- or thread-global counter.
  const int64_t frameNumber = this->frame;
  static const bool no_ts = qEnvironmentVariableIsSet("SCORE_NO_GPU_TIMESTAMPS");
  if(state.caps.timestamps && !no_ts)
  {
    const double last_ms = commands.lastCompletedGpuTime();
    if(last_ms > 0.0)
      m_gpuTimings.record("frame", last_ms);
  }
  // PSO stall telemetry: sample totalPipelineCreationTime, compute the
  // delta since last frame. A spike > 10 ms means a new PSO compiled
  // on the hot path — usually a cold cache or new preset variant.
  if(state.rhi)
  {
    static thread_local qint64 s_lastPsoCreationNs = 0;
    static thread_local int s_flushCoolDown = 0;
    const auto stats = state.rhi->statistics();
    const qint64 delta_ns = stats.totalPipelineCreationTime - s_lastPsoCreationNs;
    s_lastPsoCreationNs = stats.totalPipelineCreationTime;
    const double delta_ms = double(delta_ns) / 1'000'000.0;

    // Tick the cooldown every frame, not only inside the stall branch: it must
    // count frames rather than stalls for the ~5s throttle to elapse in wall
    // time.
    if(s_flushCoolDown > 0)
      --s_flushCoolDown;

    if(delta_ms > 10.0)
    {
      qWarning().noquote().nospace()
          << "[GPU] PSO compile stall on frame " << frameNumber
          << ": " << delta_ms << " ms — consider prewarming preset pipelines.";

      // Mid-session pipeline-cache flush: a stall means fresh PSOs were just
      // compiled, so persist the cache and spare the next launch the same
      // compilation even if score crashes. Throttled to once per ~5s (300
      // frames at 60 Hz) so compile-heavy scenes do not churn the cache file.
      if(s_flushCoolDown <= 0 && state.savePipelineCache)
      {
        state.savePipelineCache();
        s_flushCoolDown = 300;
      }
    }
    // Also record into the timings panel so it shows up next to frame
    // time. Zero deltas are filtered out by GpuTimings::record.
    m_gpuTimings.record("pso_compile", delta_ms);
  }
#endif
  m_gpuTimings.tickFrame();

#if QT_HAS_VULKAN && defined(SCORE_HAS_VULKAN_RAYTRACING)
  // rayTracing() probes the device helper the timestamps need: a scene
  // without a ray tracing node gets its profile too.
  if(RtGpuProfile::requestedPeriod() > 0 && state.rhi && rayTracing())
  {
    if(!m_gpuProfile)
      m_gpuProfile = new RtGpuProfile;
    auto& prof = *m_gpuProfile;
    if(!prof.valid())
      prof.create(m_rayTracing->dev, state.rhi->resourceLimit(QRhi::FramesInFlight));
    prof.beginFrame(m_rayTracing->dev, *state.rhi, commands);
  }
#endif

  // A resized output also moves every inlet whose size follows it.
  bool rt_changed = m_outputTargetsStale;
  for(auto* renderer : renderers)
  {
    renderer->checkForChanges();

    // If a render target changes most likely we have
    // to rebuild render passes as there's no way to simply
    // update a render target from e.g. a texture format to another
    rt_changed |= renderer->renderTargetSpecsChanged;
  }

  SCORE_ASSERT(m_outputUBO);
  SCORE_ASSERT(m_emptyTexture);

  bool rebuilt = maybeRebuild(false);

  // Commit the initial batch now rather than carrying it into this frame's
  // first pass. It holds every renderer's init()-time uploads, by raw pointer,
  // and this frame can release some of those resources before any pass
  // commits it: the surgical render-target update below re-inits renderers
  // whose inlet specs changed, and releaseState() deletes e.g. the material
  // UBO outright, so the batch would then name a freed buffer (OpenGL copies
  // into its CPU-side store in enqueueResourceUpdates). Same reason as the
  // flushInitialBatch() calls in onEdgeRemoved() and Graph::relinkGraph().
  if(m_initialBatch)
    commands.resourceUpdate(std::exchange(m_initialBatch, nullptr));

  QRhiResourceUpdateBatch* updateBatch = state.rhi->nextResourceUpdateBatch();
  if(!updateBatch)
  {
    qWarning("RenderList::render: resource update batch pool exhausted");
    return;
  }
  retireResourcesReleasedOutsideFrame();

  // Only on unwinding: the success path hands the batch to endPass() or to
  // finishFrame() and nulls it, so releasing unconditionally here would
  // double-release. The pool holds 64 slots and render() swallows, so a
  // throw that leaked one per frame would black the renderer out in a second.
  struct ReleaseBatchOnThrow
  {
    QRhiResourceUpdateBatch*& batch;
    GpuResourceRegistry* registry;
    int depth = std::uncaught_exceptions();
    ~ReleaseBatchOnThrow()
    {
      if(batch && std::uncaught_exceptions() > depth)
      {
        batch->release();
        batch = nullptr;
        if(registry)
          registry->forgetSlotUploads();
      }
    }
  } releaseBatchOnThrow{updateBatch, m_registry};

  if(rt_changed && !rebuilt)
  {
    // Surgical render target update: only recreate the specific RTs and
    // passes that actually changed, rather than destroying everything.
    //
    // Process output node first (its RT size/format determines upstream defaults),
    // then intermediate nodes.

    // Pass 1: output node
    if(m_outputTargetsStale)
    {
      rebuildOutputTargets(*updateBatch);
    }
    else if(auto out_it = output.renderedNodes.find(this);
            out_it != output.renderedNodes.end())
    {
      auto* outRenderer = out_it->second;
      if(outRenderer->renderTargetSpecsChanged)
      {
        // Output renderer owns its RT — re-init it.
        releaseRendererState(*outRenderer);
        outRenderer->initState(*this, *updateBatch);
        outRenderer->checkForChanges();
        outRenderer->materialChanged = true;
        outRenderer->geometryChanged = true;
        outRenderer->renderTargetSpecsChanged = false;

        // Recreate upstream passes that target the output's input ports.
        for(auto* in : output.input)
        {
          for(auto* edge : in->edges)
          {
            auto src_it = edge->source->node->renderedNodes.find(this);
            if(src_it != edge->source->node->renderedNodes.end())
            {
              src_it->second->removeOutputPass(*this, *edge);
              src_it->second->addOutputPass(*this, *edge, *updateBatch);
            }
          }
        }
      }
    }

    // Pass 2: intermediate nodes whose input render targets no longer match
    // their resolved specs (their own settings, or a downstream size change)
    ossia::small_flat_map<const Port*, RenderTargetSpecs, 16> resolvedSpecs;
    resolveAllInletSpecs(resolvedSpecs);
    for(auto* renderer : renderers)
    {
      // Skip output node (handled above)
      if(&renderer->node == &output)
        continue;
      const bool ownSpecsChanged = renderer->renderTargetSpecsChanged;
      const bool followsRenderSize
          = m_renderSizeChanged && renderer->followsRenderSize();

      // Phase A: scan ports, recreate input RTs whose specs changed,
      // and collect the changed-port set so phase C only re-adds
      // upstream passes for those.
      QVarLengthArray<Port*, 4> changedPorts;
      int cur_port = 0;
      for(auto* in : renderer->node.input)
      {
        if(in->type == Types::Image
           && (in->flags & Flag::GrabsFromSource) != Flag::GrabsFromSource)
        {
          const auto specIt = resolvedSpecs.find(in);
          const auto newSpec = specIt != resolvedSpecs.end()
                                   ? specIt->second
                                   : resolveInputRenderTargetSpecs(renderer->node, cur_port);
          auto oldIt = m_inputRenderTargets.find(in);

          const auto newFlags = inputRenderTargetFlags(newSpec);
          bool specChanged = false;
          if(oldIt != m_inputRenderTargets.end())
          {
            auto* oldTex = oldIt->second.texture;
            if(oldTex)
              specChanged = (oldTex->format() != newSpec.format)
                         || (oldTex->pixelSize() != newSpec.size)
                         || ((oldTex->flags()
                              & (QRhiTexture::MipMapped
                                 | QRhiTexture::UsedWithGenerateMips))
                             != newFlags);
          }

          // Always update sampler filter settings when specs changed
          // (filter/address changes don't require RT recreation)
          if(ownSpecsChanged)
            renderer->updateInputSamplerFilter(*in, newSpec);

          if(specChanged)
          {
            changedPorts.append(in);

            // Remove upstream passes that target this port
            for(auto* edge : in->edges)
            {
              auto src_it = edge->source->node->renderedNodes.find(this);
              if(src_it != edge->source->node->renderedNodes.end())
                src_it->second->removeOutputPass(*this, *edge);
            }

            // Recreate the render target
            removeSelfFeedbackTarget(in);
            releaseOwnedTarget(oldIt->second);
            bool wantsDepth = requiresDepth(*in);
            bool wantsSamplableDepth
                = (in->flags & Flag::SamplableDepth) == Flag::SamplableDepth;
            oldIt->second = score::gfx::createRenderTarget(
                state, newSpec.format, newSpec.size, samples(),
                wantsDepth || wantsSamplableDepth, wantsSamplableDepth, newFlags);
            clearOnFirstUse(oldIt->second);
            ensureSelfFeedbackTarget(*in);
          }
        }
        else if(in->type == Types::Image && ownSpecsChanged)
        {
          // A grabbed input has no render target of its own; the sampler
          // fields its inlet sets still apply (shader board U34).
          renderer->updateInputSamplerFilter(
              *in, renderer->node.resolveRenderTargetSpecs(cur_port, *this));
        }
        cur_port++;
      }

      // Phase B: if ANY input RT actually changed shape, the renderer's
      // INTERNAL size-dependent state (intermediate RTs, MRT,
      // persistent AUX, depth/MSAA attachments sized to output, etc.)
      // is stale and needs re-init: without it the input RT is recreated
      // at the new size while the renderer's own internal RTs stay at the
      // old one. The same holds on a resize of the output for a renderer
      // allocating at the render size (followsRenderSize), whatever its
      // inputs. initState wires up samplers against the current
      // m_inputRenderTargets, so no separate updateInputTexture pass is
      // needed.
      //
      // Phase C: re-add upstream passes ONLY for the ports whose RT
      // was recreated (others kept their existing passes intact in
      // phase A). Done after Phase B so the upstream's addOutputPass
      // sees this renderer's freshly-built per-pass state.
      if(!changedPorts.empty() || followsRenderSize)
      {
        releaseRendererState(*renderer);
        renderer->initState(*this, *updateBatch);
        renderer->checkForChanges();
        renderer->materialChanged = true;
        renderer->geometryChanged = true;

        // releaseState() cleared this renderer's OWN output passes (the
        // per-edge m_p / m_passes list) together with its input-dependent
        // state, but initState() deliberately does NOT recreate them — only
        // init() does, via addOutputPass. Rebuild them here exactly as
        // init() does, otherwise this intermediate node silently stops
        // producing into its (unchanged) downstream sinks after a runtime
        // render-target-spec change. Phase C below only re-adds the UPSTREAM
        // producers' passes that feed this node's changed input ports, which
        // is a disjoint set from this node's own output passes.
        for(auto* out : renderer->node.output)
        {
          if(out->type != Types::Image)
            continue;
          for(auto* edge : out->edges)
            renderer->addOutputPass(*this, *edge, *updateBatch);
        }

        for(auto* in : changedPorts)
        {
          for(auto* edge : in->edges)
          {
            auto src_it = edge->source->node->renderedNodes.find(this);
            if(src_it != edge->source->node->renderedNodes.end())
              src_it->second->addOutputPass(*this, *edge, *updateBatch);
          }
        }
      }

      renderer->renderTargetSpecsChanged = false;
    }
    m_renderSizeChanged = false;
  }
  // Check if the viewport has changed

  update(*updateBatch);

  updateSelfFeedbackTargets(*updateBatch);

  // Before any pass of the frame: the clears are recorded ahead of the uploads
  // and copies queued in updateBatch, which the first pass commits.
  clearNewTargets(commands, *updateBatch);

  // For each texture input port
  //  For all previous node
  //   Update
  //  Begin pass
  //   For all previous node
  //    Render
  //  End pass

  struct EdgePair
  {
    Edge* edge;
    NodeRenderer* node;
  };

#if defined(RENDERDOC_PROFILING)
  if(renderdoc_api)
    renderdoc_api->StartFrameCapture(NULL, NULL);
#endif

  ossia::small_pod_vector<EdgePair, 4> prevRenderers;
  static thread_local ossia::flat_set<const score::gfx::Node*> updated_nodes;
  updated_nodes.clear();

  const auto prepare_render
      = [this, &prevRenderers, &commands, &updateBatch](score::gfx::Port* input) {
    prevRenderers.clear();
    prevRenderers.reserve(input->edges.size());

    if(!updateBatch)
    {
      updateBatch = state.rhi->nextResourceUpdateBatch();
      if(!updateBatch)
      {
        qWarning("RenderList: resource update batch pool exhausted");
        return;
      }
    }

    // First update them all and store them in prevRenderers (saves a couple lookups)
    for(auto edge : input->edges)
    {
      auto src = edge->source;
      if(!src)
        continue;

      auto rn_it = src->node->renderedNodes.find(this);
      if(rn_it == src->node->renderedNodes.end())
        continue; // Source node has no renderer in this RL (transient during incremental update)

      NodeRenderer* prev_renderer = rn_it->second;

      prevRenderers.push_back({edge, prev_renderer});

      prev_renderer->update(*this, *updateBatch, edge);
      updated_nodes.insert(&prev_renderer->node);
    }

    if(prevRenderers.size() == 0)
    {
      if(updateBatch)
      {
        commands.resourceUpdate(updateBatch);
      }
      updateBatch = state.rhi->nextResourceUpdateBatch();
      if(!updateBatch)
      {
        qWarning("RenderList: resource update batch pool exhausted");
        return;
      }
    }
    else
    {
      // For nodes that perform multiple rendering passes,
      // pre-computations in compute shaders, etc... run them now.
      // Most nodes don't do anything there.
      for(auto [edge, prev_renderer] : prevRenderers)
      {
        if(updateBatch)
        {
          commands.resourceUpdate(updateBatch);
        }
        updateBatch = state.rhi->nextResourceUpdateBatch();
        if(!updateBatch)
        {
          qWarning("RenderList: resource update batch pool exhausted");
          return;
        }

        prev_renderer->runInitialPasses(*this, commands, updateBatch, *edge);
        SCORE_GPU_PROFILE_MARK("initial passes: " + gpuProfileName(*this, prev_renderer));
      }
    }
  };

  // We render each node for this frame in-order (first to last / source before sink)
  for(auto it = this->nodes.rbegin(); it != this->nodes.rend(); ++it)
  {
    auto node = *it;
    // The inputs a node feeds itself come last: this is where a node with
    // targets of its own draws, and it reads its other inputs.
    ossia::small_vector<Port*, 16> inputs(node->input.begin(), node->input.end());
    std::ranges::stable_partition(inputs, [](Port* in) { return !isSelfFed(*in); });
    for(auto input : inputs)
    {
      // For each edge incoming to each image input ports of this node,
      // we render the edge source's content.
      if(input->edges.empty())
      {
        // An image input with no incoming edge must still have its render
        // target cleared each frame; otherwise removing a cable while both
        // endpoints stay alive leaves the last frame stuck in the consumer
        // (e.g. a mixer keeps compositing a source that was disconnected).
        if(input->type == Types::Image
           && (input->flags & Flag::GrabsFromSource) != Flag::GrabsFromSource)
        {
          auto rendered = node->renderedNodes.find(this);
          SCORE_ASSERT(rendered != node->renderedNodes.end());
          NodeRenderer* renderer = rendered->second;

          auto rt = renderer->renderTargetForInput(*input);
          if(!rt)
            rt = renderTargetForInputPort(*input);
          // The picture a source left in the target is cleared below: a
          // source wired again draws it again.
          if(!m_keptInputTargets.empty())
            m_keptInputTargets.erase(input);
          if(rt)
          {
            // Nothing draws into the target of an unconnected input: once it
            // has been cleared (twice, for what a first frame may still do to
            // it), it stays cleared for as long as it is the same target. Not
            // for the output's own target, which may be a swapchain's.
            if(rt.texture && rt.renderTarget && node != &output)
            {
              const ClearedInputTarget now{
                  rt.renderTarget->globalResourceId(), rt.texture->globalResourceId(),
                  rt.texture->pixelSize(), int(rt.texture->format()),
                  rt.texture->sampleCount(), 0};
              auto& cleared = m_clearedInputTargets[input];
              if(!cleared.same(now))
                cleared = now;
              if(cleared.frames >= 2 && !noSkippedInputClears())
                continue;
              cleared.frames++;
            }
            QColor bg = (it + 1 == this->nodes.rend() ? Qt::black : Qt::transparent);
            commands.beginPass(
                rt.renderTarget, bg,
                {depthClearForCompare(QRhiGraphicsPipeline::Greater), 0},
                updateBatch);
            updateBatch = nullptr;
            generateInputMips(*state.rhi, rt, updateBatch);
            commands.endPass(updateBatch);
            updateBatch = nullptr;
            SCORE_GPU_PROFILE_MARK("clear of an unwired input: " + gpuProfileName(*this, renderer));

            if(node != &output)
            {
              updateBatch = state.rhi->nextResourceUpdateBatch();
              if(!updateBatch)
              {
                qWarning("RenderList: resource update batch pool exhausted");
                return;
              }
            }
          }
        }
        continue;
      }

      if(input->type == Types::Image)
      {
        const bool grabs = (input->flags & Flag::GrabsFromSource) == Flag::GrabsFromSource;
        if(!m_clearedInputTargets.empty())
          m_clearedInputTargets.erase(input);

        prepare_render(input);

        if(grabs)
        {
          // GrabsFromSource: upstream already produced the texture
          // in runInitialPasses. No render pass needed.
          // Update the downstream node's sampler to point to the
          // upstream's current texture (it may have changed since init).
          auto rendered = node->renderedNodes.find(this);
          if(rendered == node->renderedNodes.end())
            continue;
          NodeRenderer* sink_renderer = rendered->second;

          bool published = false;
          for(auto [edge, prev_renderer] : prevRenderers)
          {
            auto* srcTex = edge->source->node == node ? selfFeedbackGrab(*input)
                                                      : nullptr;
            if(!srcTex)
              srcTex = prev_renderer->textureForOutput(*edge->source);
            if(srcTex)
            {
              auto rt = renderTargetForInputPort(*input);
              sink_renderer->updateInputTexture(*input, srcTex, rt.depthTexture);
              published = true;
            }
          }
          // No source publishes a texture: the one this input was pointed at
          // in an earlier frame has been withdrawn, and its source may have
          // deleted it (a Cubemap Composer that cannot make its cube again).
          if(!published)
            sink_renderer->clearInputTexture(*this, *input);

          if(updateBatch)
          {
            commands.resourceUpdate(updateBatch);
            updateBatch = nullptr;
          }
        }
        else
        {
          // Then do the final render of each node on the edge sink's render target
          // We *have* to do that in a single beginPass / endPass as every beginPass
          // issues a clearBuffers command.
          {
            auto rendered = node->renderedNodes.find(this);
            if(rendered == node->renderedNodes.end())
            {
              if(updateBatch)
              {
                commands.resourceUpdate(updateBatch);
                updateBatch = nullptr;
              }
              updateBatch = state.rhi->nextResourceUpdateBatch();
              if(!updateBatch)
              {
                qWarning("RenderList::render: resource update batch pool "
                         "exhausted");
                return;
              }
              continue;
            }
            NodeRenderer* renderer = rendered->second;

            auto rt = renderer->renderTargetForInput(*input);
            if(!rt)
            {
              if(auto fb = m_selfFeedbackTargets.find(input);
                 fb != m_selfFeedbackTargets.end())
              {
                rt = fb->second.back;
                fb->second.written = true;
              }
              else
              {
                rt = renderTargetForInputPort(*input);
              }
            }
            if(rt)
            {
              // A target every source of which would draw what it drew a
              // frame ago ("RUN_ONCE" fragment shaders: a sky nobody moves) is
              // left as it is, when it is the very target that was drawn
              // into then, by the same sources. Not the output's own target:
              // it may be a swapchain's, or one of several buffers shown in
              // turn, which hold the picture of another frame.
              bool unchanged = !prevRenderers.empty() && node != &output
                               && rt.texture && rt.renderTarget
                               && m_selfFeedbackTargets.find(input)
                                      == m_selfFeedbackTargets.end();
              quint64 sources = 0xcbf29ce484222325ull;
              for(auto [edge, prev_renderer] : prevRenderers)
              {
                unchanged = unchanged && prev_renderer->renderPassUnchanged(*edge);
                sources = (sources ^ quint64(reinterpret_cast<quintptr>(edge)))
                          * 0x100000001b3ull;
                sources = (sources ^ quint64(reinterpret_cast<quintptr>(prev_renderer)))
                          * 0x100000001b3ull;
              }
              const KeptInputTarget drawn{
                  rt.renderTarget ? rt.renderTarget->globalResourceId() : 0,
                  rt.texture ? rt.texture->globalResourceId() : 0,
                  rt.texture ? rt.texture->pixelSize() : QSize{}, sources};
              auto& kept = m_keptInputTargets[input];
              if(unchanged && kept == drawn)
              {
                renderer->inputAboutToFinish(*this, *input, updateBatch);
                if(updateBatch)
                {
                  commands.resourceUpdate(updateBatch);
                  updateBatch = nullptr;
                }
                SCORE_GPU_PROFILE_MARK(
                    "kept input of " + gpuProfileName(*this, renderer));
                if(node != &output)
                {
                  updateBatch = state.rhi->nextResourceUpdateBatch();
                  if(!updateBatch)
                  {
                    qWarning("RenderList: resource update batch pool exhausted");
                    return;
                  }
                }
                continue;
              }
              kept = drawn;

              QColor bg = (it + 1 == this->nodes.rend() ? Qt::black : Qt::transparent);
              auto passCompare = QRhiGraphicsPipeline::Greater;
              bool compareSeen = false, compareMixed = false;
              for(auto [edge, prev_renderer] : prevRenderers)
              {
                const auto c = prev_renderer->depthCompare();
                if(!compareSeen)
                {
                  passCompare = c;
                  compareSeen = true;
                }
                else if(c != passCompare)
                {
                  compareMixed = true;
                }
              }
              if(compareMixed)
              {
                if(!m_warnedMixedDepthCompare)
                {
                  m_warnedMixedDepthCompare = true;
                  qWarning() << "RenderList: nodes drawing into one pass declare "
                                "different DEPTH_COMPARE; clearing depth for the "
                                "reverse-Z default";
                }
                passCompare = QRhiGraphicsPipeline::Greater;
              }
              commands.beginPass(
                  rt.renderTarget, bg, {depthClearForCompare(passCompare), 0},
                  updateBatch);
              updateBatch = nullptr;

              // FIXME z-sort
              for(auto [edge, prev_renderer] : prevRenderers)
              {
                prev_renderer->runRenderPass(*this, commands, *edge);
              }

              // Allow the node to do some actions, for instance if a readback
              // of a node's input is going to be needed.
              {
                renderer->inputAboutToFinish(*this, *input, updateBatch);
              }
              generateInputMips(*state.rhi, rt, updateBatch);
              commands.endPass(updateBatch);
              updateBatch = nullptr;
              SCORE_GPU_PROFILE_MARK(
                  "render pass into an input of " + gpuProfileName(*this, renderer) + " from "
                  + (prevRenderers.empty() ? std::string{"?"}
                                           : gpuProfileName(*this, prevRenderers[0].node)));
            }
            else
            {
              commands.resourceUpdate(updateBatch);
              updateBatch = nullptr;
            }
          }
        }

        if(node != &output)
        {
          SCORE_ASSERT(!updateBatch);
          updateBatch = state.rhi->nextResourceUpdateBatch();
          if(!updateBatch)
          {
            qWarning("RenderList: resource update batch pool exhausted");
            return;
          }
        }
      }
      else if(input->type == Types::Buffer || input->type == Types::Geometry || input->type == Types::Scene)
      {
        prepare_render(input);

        {
          auto rendered = node->renderedNodes.find(this);
          if(rendered == node->renderedNodes.end())
            continue;
          NodeRenderer* renderer = rendered->second;

          if(updateBatch)
          {
            commands.resourceUpdate(updateBatch);
            updateBatch = nullptr;
          }

          renderer->inputAboutToFinish(*this, *input, updateBatch);

          if(updateBatch)
          {
            commands.resourceUpdate(updateBatch);
            updateBatch = nullptr;
          }
        }

        if(node != &output)
        {
          SCORE_ASSERT(!updateBatch);
          updateBatch = state.rhi->nextResourceUpdateBatch();
          if(!updateBatch)
          {
            qWarning("RenderList: resource update batch pool exhausted");
            return;
          }
        }
      }
    }
  }

  renderPreviewTaps(commands, updateBatch);

  // A batch no pass took: what was recorded into it is not on the GPU.
  const auto dropUpdateBatch = [&] {
    if(!updateBatch)
      return;
    updateBatch->release();
    updateBatch = nullptr;
    if(m_registry)
      m_registry->forgetSlotUploads();
  };

  // Finally the output node may have some rendering to do too
  {
    if(this->output.renderedNodes.empty())
    {
      // updateBatch must be returned before bailing out — otherwise the
      // pool slot stays pinned until the QRhi is destroyed.
      dropUpdateBatch();
      return;
    }
    auto output_renderer
        = dynamic_cast<OutputNodeRenderer*>(this->output.renderedNodes.begin()->second);
    if(!output_renderer)
    {
      dropUpdateBatch();
      return;
    }

    if(this->output.configuration().outputNeedsRenderPass)
    {
      if(!updateBatch)
      {
        updateBatch = state.rhi->nextResourceUpdateBatch();
        if(!updateBatch)
        {
          qWarning("RenderList: resource update batch pool exhausted");
          return;
        }
      }

      // FIXME remove this hack
      score::gfx::Port p;
      score::gfx::Edge dummy{&p, &p, Process::CableType::ImmediateGlutton};
      output_renderer->update(*this, *updateBatch, nullptr);
      output_renderer->runInitialPasses(*this, commands, updateBatch, dummy);
      output_renderer->runRenderPass(*this, commands, dummy);
      SCORE_GPU_PROFILE_MARK("output: " + gpuProfileName(*this, output_renderer));
    }

    output_renderer->finishFrame(*this, commands, updateBatch);

    dropUpdateBatch();
  }

#if defined(RENDERDOC_PROFILING)
  if(renderdoc_api)
    renderdoc_api->EndFrameCapture(NULL, NULL);
#endif

}

void RenderList::update(QRhiResourceUpdateBatch& res)
{
  if(!m_ready)
  {
    m_ready = true;

    const auto proj = state.rhi->clipSpaceCorrMatrix();

    memcpy(&m_outputUBOData.clipSpaceCorrMatrix[0], proj.data(), sizeof(float) * 16);

    m_outputUBOData.renderSize[0] = this->m_lastSize.width();
    m_outputUBOData.renderSize[1] = this->m_lastSize.height();
    m_outputUBOData.sampleCount = m_samples;

    res.updateDynamicBuffer(m_outputUBO, 0, sizeof(OutputUBO), &m_outputUBOData);
    for(auto& [count, ubo] : m_outputUBOBySamples)
    {
      OutputUBO data = m_outputUBOData;
      data.sampleCount = count;
      res.updateDynamicBuffer(ubo, 0, sizeof(OutputUBO), &data);
    }
  }
}

QRhiBuffer& RenderList::outputUBO(int sampleCount) const noexcept
{
  if(sampleCount > 0 && sampleCount != m_samples)
    for(auto& [count, ubo] : m_outputUBOBySamples)
      if(count == sampleCount)
        return *ubo;
  return *m_outputUBO;
}

//! Backend + device identity, printed for EVERY backend.
//!
//! Qt's own qt.rhi.general output names the device on exactly one backend: the
//! OpenGL one, in qrhigles2.cpp's "OpenGL VENDOR: %s RENDERER: %s VERSION: %s".
//! Vulkan prints "Using imported physical device '<name>' ... vendor 0x.. device
//! 0x.. type N", D3D11 and D3D12 print adapter lines of their own shape, and
//! none of them contains the word RENDERER, so anything that identifies the GPU
//! by reading Qt's log gets an empty string off every backend but GL.
//!
//! QRhi::driverInfo() is the portable answer: deviceName, vendorId, deviceId and
//! deviceType are filled in by all of them (Qt >= 6.4). One line, one format,
//! every backend, so a frame can always be attributed to what produced it.
static void logDeviceIdentity(QRhi& rhi)
{
  const auto info = rhi.driverInfo();
  const char* type = "unknown";
  switch(info.deviceType)
  {
    case QRhiDriverInfo::UnknownDevice:
      type = "unknown";
      break;
    case QRhiDriverInfo::IntegratedDevice:
      type = "integrated";
      break;
    case QRhiDriverInfo::DiscreteDevice:
      type = "discrete";
      break;
    case QRhiDriverInfo::ExternalDevice:
      type = "external";
      break;
    case QRhiDriverInfo::VirtualDevice:
      type = "virtual";
      break;
    case QRhiDriverInfo::CpuDevice:
      type = "cpu";
      break;
  }

  qDebug().noquote().nospace()
      << "score.gfx: RHI device: backend=" << rhi.backendName() << " device=\""
      << QString::fromUtf8(info.deviceName) << "\" vendorId=0x"
      << QString::number(info.vendorId, 16) << " deviceId=0x"
      << QString::number(info.deviceId, 16) << " deviceType=" << type;
}

void RenderState::Caps::populate(QRhi& rhi)
{
  logDeviceIdentity(rhi);

#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
  drawIndirect = rhi.isFeatureSupported(QRhi::DrawIndirect);
  drawIndirectMulti = rhi.isFeatureSupported(QRhi::DrawIndirectMulti);
  // A GPU indirect draw reads its {indexCount, instanceCount, firstIndex,
  // baseVertex, firstInstance} words out of a buffer the CPU never inspects, so
  // a stale QRhiBuffer* recorded into drawIndexedIndirect() is not a wrong
  // picture: it is an out-of-bounds index fetch and a lost device. The CPU
  // fallback path in CustomMesh::draw() issues the same draws from
  // cpu_draw_commands, where the counts are visible and bounded.
  //
  // SCORE_GFX_NO_GPU_INDIRECT=1 forces that fallback on a backend that does
  // support DrawIndirect. It is how a VK_ERROR_DEVICE_LOST gets attributed:
  // if the loss survives the switch the indirect buffer was not the source.
  if(qEnvironmentVariableIntValue("SCORE_GFX_NO_GPU_INDIRECT") > 0)
  {
    drawIndirect = false;
    drawIndirectMulti = false;
  }
  // Finer-grained rung switches, same idea and same testing story as
  // SCORE_GFX_NO_GPU_INDIRECT above: each one forces the next rung of the
  // fallback ladder (see the Caps declaration) on hardware that supports the
  // better one, so the fallbacks stay exercisable instead of rotting until a
  // distro build hits them. NO_GPU_INDIRECT_MULTI declines the single-call
  // multi-draw, making the draw loop issue one drawCount=1 indirect draw per
  // command.
  if(qEnvironmentVariableIntValue("SCORE_GFX_NO_GPU_INDIRECT_MULTI") > 0)
    drawIndirectMulti = false;
#endif

  // 6.13-era API, detected rather than version-gated — the reference SDK
  // builds are Qt 6.12 + cherry-picked 6.13 RHI changes, so QT_VERSION lies
  // there (see RhiIndirectCompat.hpp). On Qt 6.4 and stock 6.12 these
  // evaluate to false at compile time.
  drawIndirectCount = score::gfx::rhiSupportsDrawIndirectCount(rhi);
  dispatchIndirect = score::gfx::rhiSupportsDispatchIndirect(rhi);
  if(qEnvironmentVariableIntValue("SCORE_GFX_NO_GPU_INDIRECT") > 0
     || qEnvironmentVariableIntValue("SCORE_GFX_NO_GPU_INDIRECT_COUNT") > 0)
    drawIndirectCount = false;
  if(qEnvironmentVariableIntValue("SCORE_GFX_NO_GPU_DISPATCH_INDIRECT") > 0)
    dispatchIndirect = false;
#if QT_VERSION >= QT_VERSION_CHECK(6, 11, 0)
  instanceIndexIncludesBaseInstance
      = rhi.isFeatureSupported(QRhi::InstanceIndexIncludesBaseInstance);
  depthClamp = rhi.isFeatureSupported(QRhi::DepthClamp);
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
  variableRateShading = rhi.isFeatureSupported(QRhi::VariableRateShading);
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
  textureViewFormat = rhi.isFeatureSupported(QRhi::TextureViewFormat);
  resolveDepthStencil = rhi.isFeatureSupported(QRhi::ResolveDepthStencil);
#endif
  multiview = multiviewSupported(rhi)
              && !qEnvironmentVariableIsSet("SCORE_GFX_DISABLE_MULTIVIEW");

  timestamps = rhi.isFeatureSupported(QRhi::Timestamps);
  tessellation = rhi.isFeatureSupported(QRhi::Tessellation);
  geometryShader = rhi.isFeatureSupported(QRhi::GeometryShader);
  baseInstance = rhi.isFeatureSupported(QRhi::BaseInstance);
  pipelineCacheDataLoadSave = rhi.isFeatureSupported(QRhi::PipelineCacheDataLoadSave);
  triangleFan = triangleFanSupported(rhi);
  multisampleTexture = multisampleTextureSupported(rhi);
  qDebug(
      "score.gfx: RHI topology caps: triangleFan=%d multiview=%d", int(triangleFan),
      int(multiview));

  maxStorageBufferSize = storageBufferSizeLimit(rhi);
  if(const auto cap = qEnvironmentVariable("SCORE_GFX_MAX_STORAGE_BUFFER_SIZE").toLongLong();
     cap > 0)
    maxStorageBufferSize = std::min<int64_t>(maxStorageBufferSize, cap);
  qDebug("score.gfx: RHI storage caps: maxStorageBufferSize=%lld",
         (long long)maxStorageBufferSize);

  // One greppable line with the final (post-kill-switch) indirect rung caps.
  // GfxIndirectFallbackLadder.cpp captures this through a message handler as
  // its positive control that each SCORE_GFX_NO_GPU_* switch actually
  // propagated into the caps a session renders with — without it a broken
  // switch would leave the better rung active and the fallback untested,
  // with identical (correct) pixels hiding the failure.
  qDebug("score.gfx: RHI indirect caps: drawIndirect=%d multi=%d count=%d "
         "dispatchIndirect=%d baseInstance=%d instIdxInclBase=%d",
         int(drawIndirect), int(drawIndirectMulti), int(drawIndirectCount),
         int(dispatchIndirect), int(baseInstance),
         int(instanceIndexIncludesBaseInstance));

  // Same shape for ray tracing, set by createRenderState before this runs.
  qDebug("score.gfx: RHI ray tracing caps: available=%d ser=%d serReorders=%d "
         "micromap=%d groupHandles=%d indirect=%d indirect2=%d "
         "primitiveCulling=%d vk=%u.%u/%u.%u handleSize=%u maxRecursion=%u",
         int(rayTracing.available), int(rayTracing.invocationReorder),
         int(rayTracing.invocationReorderReorders), int(rayTracing.opacityMicromap),
         int(rayTracing.pipelineLibraryGroupHandles),
         int(rayTracing.traceRaysIndirect), int(rayTracing.traceRaysIndirect2),
         int(rayTracing.primitiveCulling),
         (rayTracing.instanceApiVersion >> 22) & 0x7Fu,
         (rayTracing.instanceApiVersion >> 12) & 0x3FFu,
         (rayTracing.deviceApiVersion >> 22) & 0x7Fu,
         (rayTracing.deviceApiVersion >> 12) & 0x3FFu,
         rayTracing.shaderGroupHandleSize, rayTracing.maxRayRecursionDepth);
}
}
