#include <Gfx/Graph/CustomMesh.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/PipelineStateHelpers.hpp>
#include <Gfx/Graph/RenderList.hpp>

#include <score/tools/Debug.hpp>

#include <QDebug>
#include <QMatrix4x4>
#include <QQuaternion>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/hash.hpp>

namespace
{
// The pipeline may have compacted the geometry's vertex bindings down to the
// streams the shader reads (see remapPipelineVertexInputs). When it did, the
// draw has to bind the same subset in the same order, which only CustomMesh
// knows how to do; everything else binds one-to-one.
inline void drawWithPlan(
    const score::gfx::Mesh& mesh, const score::gfx::MeshBuffers& bufs,
    QRhiCommandBuffer& cb, const score::gfx::FallbackBindingPlan& plan) noexcept
{
  if(plan.compacted)
  {
    if(auto* cm = dynamic_cast<const score::gfx::CustomMesh*>(&mesh))
    {
      cm->drawWithFallbackBindings(bufs, cb, plan);
      return;
    }
  }
  mesh.draw(bufs, cb);
}
}

namespace score::gfx
{
GeometryBuffers geometryBuffers(const ossia::geometry_spec& spec) noexcept
{
  GeometryBuffers ret;
  if(!spec.meshes)
    return ret;
  ossia::hash_combine(ret.identity, uint64_t(spec.meshes->dirty_index));
  for(const auto& mesh : spec.meshes->meshes)
  {
    ossia::hash_combine(ret.identity, uint64_t(mesh.vertices));
    ossia::hash_combine(ret.identity, uint64_t(mesh.indices));
    ossia::hash_combine(ret.identity, uint64_t(mesh.instances));
    for(const auto& buf : mesh.buffers)
    {
      if(const auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&buf.data))
      {
        ossia::hash_combine(ret.identity, uint64_t(uintptr_t(gpu->handle)));
        ossia::hash_combine(ret.identity, uint64_t(gpu->byte_size));
        ossia::hash_combine(ret.identity, uint64_t(buf.active_element_count));
      }
      else
      {
        ret.cpuDirty |= buf.dirty;
      }
    }
  }
  return ret;
}

void drawMeshWithPlan(
    const Mesh& mesh, const MeshBuffers& bufs, QRhiCommandBuffer& cb,
    const FallbackBindingPlan& plan) noexcept
{
  drawWithPlan(mesh, bufs, cb, plan);
}

TextureRenderTarget NodeRenderer::renderTargetForInput(const Port& p)
{
  return {};
}

void NodeRenderer::initState(RenderList&, QRhiResourceUpdateBatch&) { }

void NodeRenderer::releaseState(RenderList&) { }

uint64_t NodeRenderer::inputPictureVersions(const RenderList& renderer) const noexcept
{
  uint64_t seen = 0xcbf29ce484222325ull;
  const auto mix = [&seen](uint64_t v) { seen = (seen ^ v) * 0x100000001b3ull; };
  for(const auto* in : node.input)
  {
    if(in->type == Types::Audio && in->value)
    {
      const auto& audio = *static_cast<const AudioTexture*>(in->value);
      mix(audio.channels);
      if(!audio.data.empty())
      {
        mix(ossia::hash_bytes(audio.data.data(), audio.data.size() * sizeof(float)));
        // Scrolls in every frame, whatever the samples.
        if(audio.mode == AudioTexture::Histogram)
          mix(renderer.frame);
      }
      continue;
    }
    if(in->type != Types::Image)
      continue;
    for(const auto* edge : in->edges)
    {
      if(!edge->source || !edge->source->node || edge->source->node == &node)
        continue;
      const auto& rendered = edge->source->node->renderedNodes;
      if(auto it = rendered.find(const_cast<RenderList*>(&renderer)); it != rendered.end())
        mix(it->second->pictureVersion());
    }
  }
  return seen;
}

void NodeRenderer::addOutputPass(RenderList&, Edge&, QRhiResourceUpdateBatch&) { }

void NodeRenderer::updateInputSamplerFilter(
    const Port& input, const RenderTargetSpecs& spec)
{
  // Default: no-op. Renderers that cache samplers should override.
}

void NodeRenderer::addInputEdge(RenderList&, Edge&, QRhiResourceUpdateBatch&) { }

// When an upstream edge is removed (e.g. the user inserts a Transform3D in
// the middle of an existing glTF → ScenePreprocessor wire), drop the cached
// per-(port, source) entry this edge was populating. Without this, the
// last scene/geometry pushed by the now-disconnected producer lingers in
// m_portScenes / m_portGeometries and rebuildMergedScene keeps merging it in.
// Also wipe the merge cache so the next merge runs fresh.
void NodeRenderer::removeInputEdge(RenderList&, Edge& edge)
{
  if(!edge.sink || !edge.sink->node)
    return;

  // Figure out which input port of the sink this edge was landing on.
  const auto& inputs = edge.sink->node->input;
  int32_t port = -1;
  for(std::size_t i = 0; i < inputs.size(); ++i)
  {
    if(inputs[i] == edge.sink)
    {
      port = (int32_t)i;
      break;
    }
  }
  if(port < 0)
    return;

  forgetSource(port, edge.source);
}

void NodeRenderer::forgetSource(int32_t port, const void* source_key)
{
  const PortSourceKey key{port, source_key};

  m_portGeometries.erase(key);
  m_portScenes.erase(key);
  m_portExtracted.erase(key);
  m_wrapCache.erase(key);

  // Also drop the legacy nullptr-keyed slot in case this source was the sole
  // contributor via the 2-arg process() path.
  const PortSourceKey legacyKey{port, nullptr};
  m_portGeometries.erase(legacyKey);
  m_portScenes.erase(legacyKey);
  m_portExtracted.erase(legacyKey);
  m_wrapCache.erase(legacyKey);

  // Force rebuildMergedScene to recompute from scratch next time.
  m_mergeCacheInputs.clear();
  m_mergeCacheOutput = {};

  // The single `geometry` field still points at what the source published
  // last: its GPU buffers, which a live graph edit frees right after this
  // (outside a frame). Fall back to another producer on the same port, or to
  // nothing, and let the next update rebuild against that.
  if(node.input[port]->type == Types::Geometry)
  {
    ossia::geometry_spec next{};
    for(const auto& [k, g] : m_portGeometries)
    {
      if(k.first == port)
      {
        next = g;
        break;
      }
    }
    if(this->geometry != next)
    {
      this->geometry = std::move(next);
      geometryChanged = true;
    }
  }

  // Same for the `scene` field, read by single-scene-input nodes (oscr
  // scene_inputs_storage, e.g. Threedim::Instancer), whatever the type of the
  // port: the inlets of those are Types::Geometry, which carries both. What
  // remains is merged, as when a producer publishes.
  sceneChanged = true;
  rebuildMergedScene();
}

void NodeRenderer::withdrawScene(int32_t port, const void* source_key)
{
  const auto it = m_portScenes.find(PortSourceKey{port, source_key});
  if(it != m_portScenes.end() && it->second.state)
    forgetSource(port, source_key);
}

bool NodeRenderer::hasOutputPassForEdge(Edge& edge) const { return false; }

void NodeRenderer::seedInitialOutputs(RenderList&) { }

void defaultPassesInit(
    PassMap& passes, const std::vector<Edge*>& edges, RenderList& renderer,
    const Mesh& mesh, const QShader& v, const QShader& f, QRhiBuffer* processUBO,
    QRhiBuffer* matUBO, std::span<const Sampler> samplers,
    std::span<QRhiShaderResourceBinding> additionalBindings)
{
  defaultPassesInit(
      passes, edges, renderer, mesh, v, f, processUBO, matUBO, samplers,
      straightOverBlend(), additionalBindings);
}

void defaultPassesInit(
    PassMap& passes, const std::vector<Edge*>& edges, RenderList& renderer,
    const Mesh& mesh, const QShader& v, const QShader& f, QRhiBuffer* processUBO,
    QRhiBuffer* matUBO, std::span<const Sampler> samplers,
    const QRhiGraphicsPipeline::TargetBlend& blend,
    std::span<QRhiShaderResourceBinding> additionalBindings)
{
  SCORE_ASSERT(passes.empty());
  for(Edge* edge : edges)
  {
    auto rt = renderer.renderTargetForOutput(*edge);
    if(rt.renderTarget)
    {
      auto pip = score::gfx::buildPipeline(
          renderer, mesh, v, f, rt, processUBO, matUBO, samplers, blend,
          additionalBindings);
      if(pip.pipeline)
        passes.emplace_back(edge, Pass{rt, pip, nullptr});
    }
  }
}

void defaultRenderPass(
    RenderList& renderer, const Mesh& mesh, const MeshBuffers& bufs,
    QRhiCommandBuffer& cb, Edge& edge, PassMap& passes)
{
  auto it
      = ossia::find_if(passes, [ptr = &edge](const auto& p) { return p.first == ptr; });
  if(it != passes.end())
  {
    const auto sz = renderer.renderSize(&edge);
    cb.setGraphicsPipeline(it->second.p.pipeline);
    cb.setShaderResources(it->second.p.srb);
    cb.setViewport(QRhiViewport(0, 0, sz.width(), sz.height()));

    drawWithPlan(mesh, bufs, cb, it->second.p.plan);
  }
  else
  {
    qDebug() << "Could not find matching pipeline for draw";
  }
}

void quadRenderPass(
    RenderList& renderer, const MeshBuffers& bufs, QRhiCommandBuffer& cb, Edge& edge,
    PassMap& passes)
{
  auto it
      = ossia::find_if(passes, [ptr = &edge](const auto& p) { return p.first == ptr; });
  if(it == passes.end())
    return;
  {
    const auto sz = renderer.renderSize(&edge);
    cb.setGraphicsPipeline(it->second.p.pipeline);
    cb.setShaderResources(it->second.p.srb);
    cb.setViewport(QRhiViewport(0, 0, sz.width(), sz.height()));

    const auto& mesh = renderer.defaultQuad();
    drawWithPlan(mesh, bufs, cb, it->second.p.plan);
  }
}

void GenericNodeRenderer::defaultMeshInit(
    RenderList& renderer, const Mesh& mesh, QRhiResourceUpdateBatch& res)
{
  m_mesh = &mesh;
  m_initMesh = &mesh;
  if(m_meshbufs.buffers.empty())
  {
    m_meshbufs = renderer.initMeshBuffer(mesh, res);
  }
}

void GenericNodeRenderer::processUBOInit(RenderList& renderer)
{
  auto& rhi = *renderer.state.rhi;
  m_processUBO = rhi.newBuffer(
      QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(ProcessUBO));
  m_processUBO->setName("GenericNodeRenderer::m_processUBO");
  m_processUBO->create();
}

void GenericNodeRenderer::defaultPassesInit(RenderList& renderer, const Mesh& mesh)
{
  defaultPassesInit(renderer, mesh, m_vertexS, m_fragmentS);
}

void GenericNodeRenderer::defaultPassesInit(
    RenderList& renderer, const Mesh& mesh, const QShader& v, const QShader& f,
    std::span<QRhiShaderResourceBinding> additionalBindings)
{
  if(this->node.output[0]->type != score::gfx::Types::Image)
    return;

  // Same as the free defaultPassesInit, except that the samplers are chosen
  // per edge (see samplersForOutputEdge).
  SCORE_ASSERT(m_p.empty());
  for(Edge* edge : this->node.output[0]->edges)
  {
    auto rt = renderer.renderTargetForOutput(*edge);
    if(!rt.renderTarget)
      continue;
    auto pip = score::gfx::buildPipeline(
        renderer, mesh, v, f, rt, m_processUBO, m_material.buffer,
        samplersForOutputEdge(*edge),
        m_outputPremultiplied ? premultipliedOverBlend() : straightOverBlend(),
        additionalBindings);
    if(pip.pipeline)
      m_p.emplace_back(edge, Pass{rt, pip, nullptr});
  }
}

// The rendered image belongs to the node's first Image outlet, which is not
// necessarily outlet zero: a Javascript Script declaring a value outlet before
// its texture outlet publishes the texture as outlet 1. Keying the render pass
// off output[0] would leave such a node with no pass at all: defaultRenderPass
// finds nothing for the edge and the target stays black.
score::gfx::Port* GenericNodeRenderer::imageOutlet() const noexcept
{
  for(auto* port : this->node.output)
    if(port && port->type == score::gfx::Types::Image)
      return port;
  return nullptr;
}

void GenericNodeRenderer::init(RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  initState(renderer, res);

  if(auto* out = imageOutlet())
    for(Edge* edge : out->edges)
      addOutputPass(renderer, *edge, res);
}

void GenericNodeRenderer::initState(RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  m_mesh = &renderer.defaultTriangle();
  auto& mesh = *m_mesh;
  defaultMeshInit(renderer, mesh, res);
  processUBOInit(renderer);

  m_material.init(renderer, node.input, m_samplers);
  // Upload initial material data
  if(m_material.buffer && m_material.size > 0)
  {
    auto& n = static_cast<const score::gfx::NodeModel&>(this->node);
    if(n.m_materialData)
      res.updateDynamicBuffer(m_material.buffer, 0, m_material.size, n.m_materialData.get());
  }

  m_initialized = true;
}

void GenericNodeRenderer::addOutputPass(
    RenderList& renderer, Edge& edge, QRhiResourceUpdateBatch& res)
{
  if(!m_mesh)
    return;
  if(!imageOutlet())
    return;

  auto rt = renderer.renderTargetForOutput(edge);
  if(!rt.renderTarget)
    return;

  // Every edge gets its own SRB. Layout is identical across edges
  // (same node, same sampler count, same UBOs) so the SRBs are all
  // layout-compatible -- a requirement for sharing a pipeline built
  // against any one of them.
  auto* srb = score::gfx::createDefaultBindings(
      renderer, rt, m_processUBO, m_material.buffer, samplersForOutputEdge(edge));
  if(!srb)
    return;

  // Reuse an existing pipeline when this renderer already has one built
  // against a compatible render target. serializedFormat() is QRhi's
  // documented in-memory compatibility key (identical ⇔ isCompatible),
  // which avoids the pointer-ABA hazard of keying on the rp-desc address.
  // But serializedFormat omits the sample count on Metal/D3D and is empty
  // on GL, while the pipeline bakes in per-RT sample and multiview counts
  // -- so fold those into the key too, or two out-edges at differing
  // sample counts would share a wrongly-multisampled pipeline.
  QVector<quint32> rpFormat = rt.renderPass->serializedFormat();
  rpFormat.push_back(quint32(rt.sampleCount()));
  rpFormat.push_back(quint32(rt.multiViewCount));
  QRhiGraphicsPipeline* pipeline = nullptr;
  for(auto& [desc, pipe] : m_pipelineCache)
  {
    if(desc == rpFormat && pipe)
    {
      pipeline = pipe;
      break;
    }
  }

  if(!pipeline)
  {
    auto pip = score::gfx::buildPipeline(
        renderer, *m_mesh, m_vertexS, m_fragmentS, rt, srb,
        m_outputPremultiplied ? premultipliedOverBlend() : straightOverBlend());
    if(!pip.pipeline)
    {
      srb->deleteLater();
      return;
    }
    pipeline = pip.pipeline;
    m_pipelineCache.emplace_back(rpFormat, pipeline);
    // The plan is a property of the mesh and the vertex shader, not of the
    // render target, so it is the same for every cache entry -- and a cache
    // hit has no Pipeline to read it back off.
    m_pipelinePlan = std::move(pip.plan);
  }

  // Pass::p.pipeline is non-owning here -- the cache owns it. removeOutputPass
  // and releaseState null-out pipeline before Pipeline::release() so the
  // Pass release path only destroys the SRB.
  m_p.emplace_back(&edge, Pass{rt, Pipeline{pipeline, srb, m_pipelinePlan}, nullptr});
}

void GenericNodeRenderer::removeOutputPass(RenderList& renderer, Edge& edge)
{
  auto it
      = ossia::find_if(m_p, [&](const auto& p) { return p.first == &edge; });
  if(it == m_p.end())
    return;

  QRhiGraphicsPipeline* pipeline = it->second.p.pipeline;

  // Determine ownership: the pipeline is cache-owned iff an m_pipelineCache
  // entry still points to it. Passes produced by addOutputPass share
  // cache-owned pipelines; Passes produced by defaultPassesInit (ImageNode
  // and the like, which pre-date this cache) own their own pipeline.
  auto cacheIt = ossia::find_if(
      m_pipelineCache, [&](const auto& e) { return e.second == pipeline; });
  const bool cacheOwned = (cacheIt != m_pipelineCache.end());

  if(cacheOwned)
  {
    // Detach so Pipeline::release() won't deleteLater() the cached
    // pipeline. The SRB is still per-edge and gets dropped normally.
    it->second.p.pipeline = nullptr;
  }
  it->second.release();
  m_p.erase(it);

  if(!cacheOwned || !pipeline)
    return;

  // If no other Pass still references this cached pipeline, evict it.
  // Otherwise long-lived renderers would accumulate one cache entry per
  // historical rp-desc pointer until releaseState.
  for(const auto& entry : m_p)
  {
    if(entry.second.p.pipeline == pipeline)
      return; // still in use -- leave the cache entry alone
  }
  pipeline->deleteLater();
  m_pipelineCache.erase(cacheIt);
}

bool GenericNodeRenderer::hasOutputPassForEdge(Edge& edge) const
{
  return ossia::find_if(m_p, [&](const auto& p) { return p.first == &edge; })
         != m_p.end();
}

void GenericNodeRenderer::releaseState(RenderList& renderer)
{
  if(!m_initialized)
    return;

  // Release any remaining passes. Pipelines stored in m_pipelineCache
  // are owned by the renderer itself and must NOT be deleteLater'd via
  // Pipeline::release(); any Pass whose p.pipeline is cache-owned gets
  // its pipeline zeroed out first so the Pass only drops its SRB.
  // Passes whose pipeline is NOT in the cache (produced by
  // defaultPassesInit -- see ImageNode::PreloadedRenderer) retain the
  // original owning release semantics.
  for(auto& pass : m_p)
  {
    auto* pipeline = pass.second.p.pipeline;
    if(pipeline)
    {
      const bool cacheOwned = ossia::any_of(
          m_pipelineCache, [&](const auto& e) { return e.second == pipeline; });
      if(cacheOwned)
        pass.second.p.pipeline = nullptr;
    }
    pass.second.release();
  }
  m_p.clear();

  // Now destroy the cached pipelines.
  for(auto& [desc, pipeline] : m_pipelineCache)
  {
    if(pipeline)
      pipeline->deleteLater();
  }
  m_pipelineCache.clear();
  m_pipelinePlan.clear();

  for(auto sampler : m_samplers)
  {
    delete sampler.sampler;
    // texture is deleted elsewhere
  }
  m_samplers.clear();

  delete m_processUBO;
  m_processUBO = nullptr;

  delete m_material.buffer;
  m_material.buffer = nullptr;

  // FIXME Check that they get released?
  // We should have a refcount for this
  m_meshbufs = {};

  m_initialized = false;
}

void GenericNodeRenderer::defaultUBOUpdate(
    RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  auto& n = static_cast<const score::gfx::NodeModel&>(this->node);

  auto process_ubo = n.standardUBO;
  std::copy_n(renderer.currentDate, 4, process_ubo.date);
  res.updateDynamicBuffer(m_processUBO, 0, sizeof(ProcessUBO), &process_ubo);

  if(m_material.buffer && m_material.size > 0)
  {
    if(materialChanged)
    {
      char* data = n.m_materialData.get();
      res.updateDynamicBuffer(m_material.buffer, 0, m_material.size, data);
    }
    materialChanged = false;
  }
}

void GenericNodeRenderer::defaultMeshUpdate(
    RenderList& renderer, QRhiResourceUpdateBatch& res)
{
  // 2 things to separate:
  // - A mesh's geometry can change because it's a kind of dynamic mesh
  //   which gets changed live
  // - The mesh did not change but we must update it here
  //   because e.g. the connected node changed
  // Uploaded meshes must be stored in the renderer.
  // We know they can be freed when shared_ptr of mesh goes to zero

  // Note: idea for maintaining consistency between engine and UI thread:
  // adding markers that indicate the messages for a frame.
  // e.g. special message "frame 2353 messages start .... 2353 end" and a variable that indicates
  // the last fully written frame so that wwith peek() we can check that we are going to get only
  // the messages relevant for a frame.
  // Or... just put all of one frame's message in one vector and push that one at the end of the audio frame.

  if(geometryChanged && geometry.meshes)
  {
    std::tie(m_mesh, m_meshbufs)
        = renderer.acquireMesh(geometry, res, m_mesh, m_meshbufs);
  }
  else if(geometryChanged && m_mesh != m_initMesh)
  {
    // The geometry input went away (removeInputEdge): m_mesh / m_meshbufs
    // still name the departed producer's mesh and borrowed buffers.
    m_mesh = m_initMesh ? m_initMesh : &renderer.defaultQuad();
    m_meshbufs = renderer.initMeshBuffer(*m_mesh, res);
  }
}

void GenericNodeRenderer::update(
    RenderList& renderer, QRhiResourceUpdateBatch& res, score::gfx::Edge* e)
{
  defaultMeshUpdate(renderer, res);
  defaultUBOUpdate(renderer, res);
}

void GenericNodeRenderer::defaultRelease(RenderList&)
{
  // Mirror the ownership handling in releaseState -- cache-owned pipelines
  // are destroyed by the cache, not by Pipeline::release().
  for(auto& pass : m_p)
  {
    auto* pipeline = pass.second.p.pipeline;
    if(pipeline)
    {
      const bool cacheOwned = ossia::any_of(
          m_pipelineCache, [&](const auto& e) { return e.second == pipeline; });
      if(cacheOwned)
        pass.second.p.pipeline = nullptr;
    }
    pass.second.release();
  }
  m_p.clear();

  for(auto& [desc, pipeline] : m_pipelineCache)
  {
    if(pipeline)
      pipeline->deleteLater();
  }
  m_pipelineCache.clear();
  m_pipelinePlan.clear();

  for(auto sampler : m_samplers)
  {
    delete sampler.sampler;
  }
  m_samplers.clear();

  delete m_processUBO;
  m_processUBO = nullptr;

  delete m_material.buffer;
  m_material.buffer = nullptr;

  m_meshbufs = {};

  m_initialized = false;
}

void NodeRenderer::runInitialPasses(
    RenderList&, QRhiCommandBuffer& commands, QRhiResourceUpdateBatch*& res, Edge& e)
{
}

void NodeRenderer::runRenderPass(RenderList&, QRhiCommandBuffer& commands, Edge& edge) {
}

auto NodeRenderer::portScenesInEdgeOrder() const
    -> ossia::small_vector<
        const std::pair<std::pair<int32_t, const void*>, ossia::scene_spec>*, 4>
{
  using entry = std::pair<std::pair<int32_t, const void*>, ossia::scene_spec>;
  ossia::small_vector<std::pair<std::pair<int32_t, std::size_t>, const entry*>, 4> ranked;
  for(const auto& kv : m_portScenes)
  {
    const auto [port, source] = kv.first;
    // A delivery without a source key (legacy single-slot callers) sorts
    // first; one whose edge is already gone sorts last.
    std::size_t rank = 0;
    if(source && port >= 0 && std::size_t(port) < node.input.size())
    {
      const auto& edges = node.input[port]->edges;
      const auto it = std::find_if(edges.begin(), edges.end(), [src = source](const Edge* e) {
        return e->source == src;
      });
      rank = 1 + std::size_t(std::distance(edges.begin(), it));
    }
    ranked.push_back({{port, rank}, &kv});
  }
  std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
    return a.first < b.first;
  });

  ossia::small_vector<const entry*, 4> ret;
  ret.reserve(ranked.size());
  for(const auto& r : ranked)
    ret.push_back(r.second);
  return ret;
}

// Rebuild `this->scene` as the merge of every m_portScenes entry,
// memoized on the set of input scene_state pointers. When unchanged, the
// previous merged scene_spec (and its scene_state shared_ptr) is reused
// verbatim -- which is what lets downstream consumers like
// ScenePreprocessorNode keep their version/pointer caches hot instead of
// re-decoding textures and re-uploading vertex/index buffers per frame.
void NodeRenderer::rebuildMergedScene()
{
  ossia::small_vector<MergeCacheKey, 4> sig;
  ossia::small_vector<const ossia::scene_spec*, 4> valid;
  for(const auto* kv : portScenesInEdgeOrder())
  {
    const auto& s = kv->second;
    // No `!s.state->empty()` filter here: env-only producers
    // (EnvironmentLoader, CubemapLoader, …) have an empty roots vector
    // but still contribute environment fields, and dropping them here
    // would make their skybox / ambient / fog updates invisible. The
    // downstream merge handles empty roots.
    if(s.state)
    {
      sig.push_back({s.state.get(), s.state->version});
      valid.push_back(&s);
    }
  }

  if(sig == m_mergeCacheInputs && m_mergeCacheOutput.state)
  {
    this->scene = m_mergeCacheOutput;
    return;
  }
  m_mergeCacheInputs.assign(sig.begin(), sig.end());

  if(valid.empty())
  {
    this->scene = {};
    m_mergeCacheOutput = {};
    return;
  }
  if(valid.size() == 1)
  {
    this->scene = *valid[0];
    m_mergeCacheOutput = this->scene;
    return;
  }

  ossia::small_vector<ossia::scene_spec, 4> input_copies;
  input_copies.reserve(valid.size());
  for(auto* s : valid)
    input_copies.push_back(*s);
  this->scene
      = ossia::merge_scenes(std::span<const ossia::scene_spec>{
          input_copies.data(), input_copies.size()});
  m_mergeCacheOutput = this->scene;
}

auto NodeRenderer::mergedSceneInputs() const
    -> ossia::small_vector<const ossia::scene_spec*, 4>
{
  ossia::small_vector<const ossia::scene_spec*, 4> inputs;
  if(!this->scene.state || this->scene.state != m_mergeCacheOutput.state)
    return inputs;

  for(const auto* kv : portScenesInEdgeOrder())
  {
    const auto& s = kv->second;
    if(!s.state)
      continue;
    const std::size_t i = inputs.size();
    if(i >= m_mergeCacheInputs.size()
       || m_mergeCacheInputs[i] != MergeCacheKey{s.state.get(), s.state->version})
      return {};
    inputs.push_back(&s);
  }
  if(inputs.size() != m_mergeCacheInputs.size())
    inputs.clear();
  return inputs;
}

void NodeRenderer::process(int32_t port, const ossia::geometry_spec& v)
{
  process(port, v, nullptr);
}

void NodeRenderer::process(
    int32_t port, const ossia::geometry_spec& v, const void* source_key)
{
  const PortSourceKey key{port, source_key};

  // Store per-(port,source) for multi-geometry-port nodes (CSF) and for
  // multi-producer accumulation on the same port.
  m_portGeometries[key] = v;

  // Backward compat: keep the single geometry field updated
  // (used by GenericNodeRenderer, RenderedRawRasterPipelineNode, etc.)
  // A producer may keep its mesh_list and swap buffer handles in place,
  // flagging them dirty (the CSF fast path does).
  bool buffersDirty = false;
  if(v.meshes)
  {
    for(auto& mesh : v.meshes->meshes)
    {
      for(auto& buf : mesh.buffers)
      {
        if(buf.dirty)
        {
          buffersDirty = true;
          break;
        }
      }
      if(buffersDirty)
        break;
    }
  }

  if(this->geometry != v)
  {
    this->geometry = v;
    geometryChanged = true;
  }
  else if(buffersDirty)
  {
    geometryChanged = true;
  }

  // Auto-wrap into scene for scene-aware renderers. The wrap is cached
  // per (port,source) keyed on the geometry_spec identity: if the same
  // spec is re-pushed (common case -- glTF / FBX loaders re-publish every
  // frame even when nothing changed) the wrapper's scene_state shared_ptr
  // stays stable across frames, which is what the merge memoization
  // relies on.
  // Dirty buffers mean that the handles or the bytes under the same spec may
  // have changed: scene consumers cache their inputs by state and version, so
  // they must get a new state, or they would keep reading the released
  // buffers. A producer may leave its marks on for as long as it publishes the
  // mesh_list, though (the Scene Preprocessor): GPU buffers that are the same
  // ones as in the last wrapper do not make a new one. What is written into
  // them is followed through the buffer itself.
  auto& cache_entry = m_wrapCache[key];
  bool wrap = cache_entry.geometry != v || !cache_entry.scene.state;
  if(wrap || buffersDirty)
  {
    const auto [buffers, cpuDirty] = geometryBuffers(v);
    if(wrap || cpuDirty || buffers != cache_entry.buffers)
    {
      cache_entry.geometry = v;
      cache_entry.scene = ossia::wrap_geometry_as_scene(v);
      cache_entry.buffers = buffers;
    }
  }
  m_portScenes[key] = cache_entry.scene;
  sceneChanged = true;
  rebuildMergedScene();
}

void NodeRenderer::process(int32_t port, const ossia::scene_spec& v)
{
  process(port, v, nullptr);
}

void NodeRenderer::process(
    int32_t port, const ossia::scene_spec& v, const void* source_key)
{
  const PortSourceKey key{port, source_key};
  m_portScenes[key] = v;
  sceneChanged = true;
  rebuildMergedScene();

  // For backward compatibility: extract the first geometry from the scene
  // so that renderers that only understand geometry_spec still work.
  // Producers publish every frame; the walk is O(nodes), and finds nothing
  // in a scene whose meshes are all instanced, so only redo it when the
  // state or its version changed. Holding the state keeps its address from
  // being reused by a different scene.
  ossia::geometry_spec geom;
  auto& seen = m_portExtracted[key];
  if(v.state && seen.state == v.state && seen.version == v.state->version)
  {
    if(auto it = m_portGeometries.find(key); it != m_portGeometries.end())
      geom = it->second;
  }
  else
  {
    geom = ossia::extract_first_geometry(v);
    seen.state = v.state;
    seen.version = v.state ? v.state->version : 0;
    // A scene that no longer holds a mesh must not hand its previous one back
    // on the next cache hit.
    if(!geom)
      m_portGeometries.erase(key);
  }
  if(geom)
  {
    m_portGeometries[key] = geom;
    if(this->geometry != geom)
    {
      this->geometry = geom;
      geometryChanged = true;
    }
  }
}

void NodeRenderer::process(int32_t port, const ossia::transform3d& v)
{
  // Apply the matrix transform to the last root node in the scene.
  // Geometry is always pushed before transform for the same edge.
  // We wrap the last root's children under a scene_transform payload.
  if(!this->scene.state || this->scene.state->empty())
    return;

  // Convert matrix-based transform3d to TRS scene_transform.
  // The matrix is column-major (from QMatrix4x4::data()).
  QMatrix4x4 mat(v.matrix, 4, 4);
  QVector3D translation = mat.column(3).toVector3D();

  // Extract rotation (assumes no shear)
  QVector3D col0 = mat.column(0).toVector3D();
  QVector3D col1 = mat.column(1).toVector3D();
  QVector3D col2 = mat.column(2).toVector3D();
  QVector3D scale(col0.length(), col1.length(), col2.length());

  QMatrix3x3 rotMat;
  if(scale.x() > 0.f) col0 /= scale.x();
  if(scale.y() > 0.f) col1 /= scale.y();
  if(scale.z() > 0.f) col2 /= scale.z();
  float rot3x3[9] = {
      col0.x(), col1.x(), col2.x(),
      col0.y(), col1.y(), col2.y(),
      col0.z(), col1.z(), col2.z()};
  QQuaternion quat = QQuaternion::fromRotationMatrix(QMatrix3x3(rot3x3));

  ossia::scene_transform xform;
  xform.translation[0] = translation.x();
  xform.translation[1] = translation.y();
  xform.translation[2] = translation.z();
  xform.rotation[0] = quat.x();
  xform.rotation[1] = quat.y();
  xform.rotation[2] = quat.z();
  xform.rotation[3] = quat.scalar();
  xform.scale[0] = scale.x();
  xform.scale[1] = scale.y();
  xform.scale[2] = scale.z();

  // Rebuild: wrap the last root under a new parent with [transform, old_root]
  auto new_roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
  for(auto& root : *this->scene.state->roots)
    new_roots->push_back(root);

  if(!new_roots->empty())
  {
    auto& last_root = new_roots->back();
    if(last_root)
    {
      auto new_children = std::make_shared<std::vector<ossia::scene_payload>>();
      new_children->push_back(xform);
      // Carry over original children
      if(last_root->has_children())
        for(auto& child : *last_root->children)
          new_children->push_back(child);

      auto new_node = std::make_shared<ossia::scene_node>();
      new_node->id = last_root->id;
      new_node->children = std::move(new_children);
      new_roots->back() = std::move(new_node);
    }
  }

  auto new_state = std::make_shared<ossia::scene_state>();
  new_state->roots = std::move(new_roots);
  if(this->scene.state->materials)
    new_state->materials = this->scene.state->materials;
  if(this->scene.state->animations)
    new_state->animations = this->scene.state->animations;

  this->scene.state = std::move(new_state);
  // transform3d mutates the merged scene in place; republish it on the
  // (port, nullptr) slot since there's no single upstream producer identity
  // for the transformed result.
  m_portScenes[PortSourceKey{port, nullptr}] = this->scene;
  sceneChanged = true;
}

void GenericNodeRenderer::defaultRenderPass(
    RenderList& renderer, const Mesh& mesh, QRhiCommandBuffer& cb, Edge& edge)
{
  defaultRenderPass(renderer, mesh, cb, edge, m_p);
}

void GenericNodeRenderer::defaultRenderPass(
    RenderList& renderer, const Mesh& mesh, QRhiCommandBuffer& cb, Edge& edge,
    PassMap& passes)
{
  score::gfx::defaultRenderPass(renderer, mesh, m_meshbufs, cb, edge, passes);
}

void GenericNodeRenderer::runRenderPass(
    RenderList& renderer, QRhiCommandBuffer& cb, Edge& edge)
{
  const auto& mesh = renderer.defaultTriangle();
  defaultRenderPass(renderer, mesh, cb, edge);
}

void GenericNodeRenderer::updateInputTexture(const Port& input, QRhiTexture* tex, QRhiTexture* depthTex)
{
  int sampler_idx = 0;
  for(auto* p : node.input)
  {
    if(p == &input)
      break;
    if(p->type == Types::Image)
    {
      sampler_idx++;
      // Skip the depth sampler that follows ports with SamplableDepth
      if((p->flags & Flag::SamplableDepth) == Flag::SamplableDepth)
        sampler_idx++;
    }
  }

  if(sampler_idx < (int)m_samplers.size())
  {
    auto& sampl = m_samplers[sampler_idx];
    if(sampl.texture != tex)
    {
      sampl.texture = tex;
      for(auto& [e, pass] : m_p)
        if(pass.p.srb)
          score::gfx::replaceTexture(*pass.p.srb, sampl.sampler, tex);
    }

    // Update the depth sampler if the port has SamplableDepth
    if(depthTex
       && (input.flags & Flag::SamplableDepth) == Flag::SamplableDepth
       && sampler_idx + 1 < (int)m_samplers.size())
    {
      auto& depthSampl = m_samplers[sampler_idx + 1];
      if(depthSampl.texture != depthTex)
      {
        depthSampl.texture = depthTex;
        for(auto& [e, pass] : m_p)
          if(pass.p.srb)
            score::gfx::replaceTexture(*pass.p.srb, depthSampl.sampler, depthTex);
      }
    }
  }
}

void GenericNodeRenderer::release(RenderList& r)
{
  releaseState(r);
}

score::gfx::NodeRenderer::~NodeRenderer() { }

BufferView NodeRenderer::bufferForInput(const Port& input)
{
  return {};
}

BufferView NodeRenderer::bufferForOutput(const Port& output)
{
  return {};
}

QRhiTexture* NodeRenderer::textureForOutput(const Port& output)
{
  return nullptr;
}

void NodeRenderer::updateInputTexture(const Port& input, QRhiTexture* tex, QRhiTexture* depthTex)
{
}

void NodeRenderer::clearInputTexture(RenderList& renderer, const Port& input)
{
  updateInputTexture(input, &renderer.emptyTextureFor(input), nullptr);
}

void NodeRenderer::inputAboutToFinish(
    RenderList& renderer, const Port& p, QRhiResourceUpdateBatch*&)
{
}


}
