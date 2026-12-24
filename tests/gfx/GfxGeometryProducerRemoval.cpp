// =============================================================================
// Removing a geometry producer mid-render leaves the consumer alive.
//
// Registration:
//   score_add_gfx_test(geometry_producer_removal GfxGeometryProducerRemoval.cpp)
//
//   DISPLAY=:0 SCORE_TEST_API=opengl ctest -R gfx_geometry_producer_removal
//   DISPLAY=:0 SCORE_TEST_API=vulkan ctest -R gfx_geometry_producer_removal
//
// TOPOLOGY (A -> geometry filter -> raster -> sink, geometry edges):
//   A  = syn-geo-producer.cs        CSF geometry producer (fullscreen triangle,
//                                   solid green vertex colour -- see the shader
//                                   and SyntheticFeatures.cpp, which pins the
//                                   green readback for this exact chain)
//   F  = syn-passthrough-filter.cs  CSF geometry filter (geometry in + out; used
//                                   as a mid geometry stage by
//                                   SyntheticFeatures.cpp)
//   R  = syn-raster-single.{vs,fs}  RAW_RASTER_PIPELINE consumer
//   S  = BackgroundNode offscreen readback sink
//
// LEVEL DRIVEN -- Graph, not GfxContext, and why:
//   This file follows tests/gfx/GfxNodeRemoval.cpp, the proven removal pattern.
//   That fixture (tests/fixtures/score_test/Gfx.hpp) drives score::gfx::Graph
//   directly: GfxPipeline::removeNodeIncremental == Graph::removeNodeAndEdges +
//   Graph::removeNode. removeNodeAndEdges is the engine path that
//   GfxContext::remove_node-driven removals ultimately rely on for renderer
//   cleanup: it notifies render lists (onEdgeRemoved), deletes the edges,
//   releases the removed node's own renderers (removeNodeFromRenderLists) and
//   then reconcileAllRenderLists releases every renderer of a node the removal
//   made transitively unreachable and erases its node->renderedNodes entry
//   (flushInitialBatch / releaseState / delete / erase / renderedNodesChanged).
//
//   GfxContext's nursery is NOT in this loop: GfxContext::remove_node parks the
//   removed Node object in a nursery which run_commands flushes via
//   QTimer::singleShot(100, ...), so the Node OBJECT outlives its graph
//   membership by ~100 ms. The fixture reproduces that window
//   DETERMINISTICALLY instead: the removed node object stays alive for the rest
//   of the run (owned by GfxPipeline, still receiving per-frame Messages from
//   render()) while it is out of the graph -- exactly the state the nursery
//   keeps a node in until the timer fires. We still pump 12 frames
//   (>= 10) after the removal, so any deferred or queued destruction that
//   renders interleave with has fired before the post-removal frames are
//   asserted.
//
// CONTRACT ASSERTED (read from the engine source):
//   (a) No crash across removal + 12 further frames + a second removal +
//       teardown; the pipeline error string stays empty.
//   (b) The consumer's post-removal frames must be UNIFORM and either the
//       clear colour or the last valid geometry's green -- never garbage from a
//       freed buffer. The raw-raster pass clears its target to Qt::transparent
//       (cb.beginPass(rtForPass, Qt::transparent, ...) in
//       RenderedRawRasterPipelineNode.cpp), and a mesh whose geometry went away
//       drops the pass until geometry comes back -- a dropped pass leaves the
//       last valid frame in the target, a running pass with no draw leaves the
//       clear. Both are legitimate; both are uniform and stable, so the
//       post-removal frames must also be identical to each other. A draw from a
//       freed geometry buffer is ASan's to catch; a garbage frame (non-uniform
//       or off-colour) is this test's to catch.
//   (c) The structural invariant GfxNodeRemoval.cpp pins for image nodes,
//       applied to this geometry chain: renderedNodes.size() == 0 for every
//       node the removal made transitively unreachable, while the
//       still-reachable consumers keep their renderers. Removing the TOP
//       producer A orphans exactly {A} (F stays reachable through its F->R
//       edge); the follow-up removal of F then orphans {F}, mirroring
//       GfxNodeRemoval.cpp's staged removals.
//
// NEGATIVE CONTROL (product-side):
//   1. Neuter the unreachable-renderer release in
//      Graph::reconcileAllRenderLists -- comment out its
//      renderer->releaseState(*rl) / delete renderer /
//      node->renderedNodes.erase(rn_it) block. A's renderedNodes stays at 1
//      after the removal -> the CHECK(aRenderersAfterRemoveA == 0) below goes
//      red, and the leaked renderer's GPU buffers dangle for ASan.
//   2. Destroy the node immediately instead of via
//      the deferred path: in GfxContext::remove_node replace
//      nursery.push_back(std::move(node_it->second)) with
//      node_it->second.reset(), or drop the QTimer::singleShot and clear the
//      nursery synchronously inside run_commands -> use-after-free on the
//      app-level removal path.
// =============================================================================
#include "GfxIncrementalCommon.hpp"

#include <QFile>
#include <QTemporaryDir>

#include <span>
#include <utility>

using namespace score::test::gfx;
using namespace score::test::gfx::isf;
using namespace score::test::gfx::incremental;

namespace
{
// All sampled pixels within `tol` of the first sampled pixel (frame is one
// solid colour, whatever it is). Same coarse grid as incremental::solid.
bool uniform_frame(const ReadbackImage& img, int tol = 6)
{
  if(!img.valid())
    return false;
  const auto first = img.at(2, 2);
  for(int y = 2; y < img.height - 2; y += 6)
    for(int x = 2; x < img.width - 2; x += 6)
      if(!near(img.at(x, y), first, tol))
        return false;
  return true;
}

// The last-valid-geometry colour: syn-raster-single.fs paints
// (PASSINDEX/255, 1, 0, 1) over the fullscreen triangle from
// syn-geo-producer.cs -> green. Bounds match SyntheticFeatures.cpp.
bool greenish(std::array<uint8_t, 4> px)
{
  return px[1] >= 128 && px[0] <= 32 && px[2] <= 32;
}

bool solid_green(const ReadbackImage& img)
{
  if(!img.valid())
    return false;
  for(int y = 2; y < img.height - 2; y += 6)
    for(int x = 2; x < img.width - 2; x += 6)
      if(!greenish(img.at(x, y)))
        return false;
  return true;
}

// The clear colour: the raster pass clears to Qt::transparent
// (RenderedRawRasterPipelineNode.cpp), i.e. near-black RGB. Alpha is
// left free — the sink's blit of a transparent texture is backend-composited.
bool solid_clear(const ReadbackImage& img)
{
  if(!img.valid())
    return false;
  for(int y = 2; y < img.height - 2; y += 6)
    for(int x = 2; x < img.width - 2; x += 6)
    {
      const auto px = img.at(x, y);
      if(px[0] > 8 || px[1] > 8 || px[2] > 8)
        return false;
    }
  return true;
}

// Forwards its geometry, and publishes it again when it loses its input, as
// the scene preprocessor does to take back the textures it had borrowed.
struct RelayNode final : score::gfx::ProcessNode
{
  bool emptied{}; // publishes a geometry without meshes
  RelayNode()
  {
    input.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Geometry, {}});
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Geometry, {}});
  }
  score::gfx::NodeRenderer* createRenderer(score::gfx::RenderList&) const
      noexcept override;
};

struct RelayRenderer final : score::gfx::NodeRenderer
{
  using NodeRenderer::NodeRenderer;
  ossia::geometry_spec last;

  void publish(score::gfx::RenderList& rl)
  {
    for(auto* e : node.output[0]->edges)
      if(auto it = e->sink->node->renderedNodes.find(&rl);
         it != e->sink->node->renderedNodes.end())
        it->second->process(
            int(ossia::index_in_container(e->sink->node->input, e->sink)), last,
            e->source);
  }
  void init(score::gfx::RenderList&, QRhiResourceUpdateBatch&) override
  {
    m_initialized = true;
  }
  void update(score::gfx::RenderList&, QRhiResourceUpdateBatch&, score::gfx::Edge*)
      override
  {
  }
  void runInitialPasses(
      score::gfx::RenderList& rl, QRhiCommandBuffer&, QRhiResourceUpdateBatch*&,
      score::gfx::Edge&) override
  {
    last = this->geometry;
    const bool emptied = static_cast<const RelayNode&>(node).emptied;
    if(emptied)
      last = {};
    if(last.meshes || emptied)
      publish(rl);
  }
  void removeInputEdge(score::gfx::RenderList& rl, score::gfx::Edge& e) override
  {
    NodeRenderer::removeInputEdge(rl, e);
    publish(rl);
  }
  void removeOutputPass(score::gfx::RenderList&, score::gfx::Edge&) override { }
  void runRenderPass(score::gfx::RenderList&, QRhiCommandBuffer&, score::gfx::Edge&)
      override
  {
  }
  void release(score::gfx::RenderList&) override
  {
    last = {};
    m_initialized = false;
  }
};

score::gfx::NodeRenderer* RelayNode::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new RelayRenderer{*this};
}
}

TEST_CASE(
    "a node that publishes again when it loses an input leaves nothing behind",
    "[gfx][l3][incremental][removal][raster]")
{
  // The shadow maps of a deleted Scene Preprocessor: the pipeline was told
  // that the preprocessor leaves, then the preprocessor that its textures do,
  // and published once more. The pipeline went on drawing from freed buffers
  // (tiers/variants-shadows-alpha-mask.score, SIGSEGV in the driver).
  const auto backend = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(backend));
  const bool outputFirst = GENERATE(true, false);
  CAPTURE(outputFirst);

  Shot out;
  bool ran = false, hadGeometry = false, keepsGeometry = true;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int a = p.addIsf(corpus("syn-geo-producer.cs"));
    const int m = p.addNode(std::make_unique<RelayNode>());
    const int r
        = p.addRaster(corpus("syn-raster-single.vs"), corpus("syn-raster-single.fs"));
    const int s0 = p.addSink({64, 64});
    // Edges are visited in the order they are made
    if(outputFirst)
      p.wire(p.nodeGeometryOut(m), p.geometryIn(r, 0));
    p.wire(p.geometryOut(a, 0), p.nodeGeometryIn(m));
    if(!outputFirst)
      p.wire(p.nodeGeometryOut(m), p.geometryIn(r, 0));
    p.wire(p.imageOut(r, 0), p.sinkInput(s0));
    if(!p.create(backend))
    {
      out.skipped = p.skipped();
      out.skip_reason = p.skipReason();
      out.error = p.error();
      return;
    }
    p.render(4);
    out.a = p.readback(s0);

    const auto geometry = [&] {
      const auto& rn = p.isf(r)->renderedNodes;
      return !rn.empty() && bool(rn.begin()->second->geometry.meshes);
    };
    hadGeometry = geometry();
    p.graph().removeNodeAndEdges(p.node(m));
    p.graph().removeNode(p.node(m));
    keepsGeometry = geometry();
    p.render(8);
    out.b = p.readback(s0);
    out.error = p.error();
    ran = true;
  });

  if(out.skipped)
    SKIP(out.skip_reason);
  if(const char* why = compute_shader_skip_reason(backend))
    SKIP(why);
  REQUIRE(out.error.empty());
  REQUIRE(ran);
  CHECK(solid_green(out.a));
  CHECK(hadGeometry);
  CHECK_FALSE(keepsGeometry);
  REQUIRE(out.b.valid());
  CHECK(uniform_frame(out.b));
}

TEST_CASE(
    "a geometry without meshes draws nothing",
    "[gfx][l3][incremental][raster]")
{
  const auto backend = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(backend));

  Shot out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int a = p.addIsf(corpus("syn-geo-producer.cs"));
    auto relay = std::make_unique<RelayNode>();
    auto& emptied = relay->emptied;
    const int m = p.addNode(std::move(relay));
    const int r
        = p.addRaster(corpus("syn-raster-single.vs"), corpus("syn-raster-single.fs"));
    const int s0 = p.addSink({64, 64});
    p.wire(p.geometryOut(a, 0), p.nodeGeometryIn(m));
    p.wire(p.nodeGeometryOut(m), p.geometryIn(r, 0));
    p.wire(p.imageOut(r, 0), p.sinkInput(s0));
    if(!p.create(backend))
    {
      out.skipped = p.skipped();
      out.skip_reason = p.skipReason();
      out.error = p.error();
      return;
    }
    p.render(4);
    out.a = p.readback(s0);
    emptied = true;
    p.render(4);
    out.b = p.readback(s0);
    emptied = false;
    p.render(4);
    out.c = p.readback(s0);
    out.error = p.error();
  });

  if(out.skipped)
    SKIP(out.skip_reason);
  if(const char* why = compute_shader_skip_reason(backend))
    SKIP(why);
  INFO(out.error);
  REQUIRE(out.error.empty());
  CHECK(solid_green(out.a));
  CHECK(solid_clear(out.b));
  CHECK(solid_green(out.c));
}

TEST_CASE(
    "a stream copied from another geometry follows its producer",
    "[gfx][l3][incremental][removal][raster]")
{
  // A compute shader that publishes a stream of its input as it is (COPY_FROM)
  // next to its own: the producer is replaced by one with the same counts,
  // which is what an undone deletion does. The consumer went on drawing from
  // the buffers of the first one, freed since
  // (_engine-repros/custom-semantic-face-mask.score, SIGSEGV in the driver).
  const auto backend = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(backend));

  Shot out;
  bool ran = false, namesReplaced = true, namesRemoved = true;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int a = p.addCsf(corpus("csf-copyfrom-colour-source.cs"));
    const int b = p.addCsf(corpus("csf-copyfrom-colour-source.cs"));
    const int c = p.addCsf(corpus("csf-copyfrom-colour.cs"));
    const int r
        = p.addRaster(corpus("raw-raster-basic.vs"), corpus("raw-raster-basic.fs"));
    const int s0 = p.addSink({64, 64});
    if(a < 0 || b < 0 || c < 0 || r < 0)
    {
      out.error = p.error();
      return;
    }
    p.wire(p.geometryOut(a, 0), p.geometryIn(c, 0));
    p.wire(p.geometryOut(c, 0), p.geometryIn(r, 0));
    p.wire(p.imageOut(r, 0), p.sinkInput(s0));
    if(!p.create(backend))
    {
      out.skipped = p.skipped();
      out.skip_reason = p.skipReason();
      out.error = p.error();
      return;
    }
    setControl(*p.isf(b), nth_control_input(*p.isf(b), 0), 1.f);

    const auto buffers = [](const ossia::geometry_spec& spec) {
      std::vector<void*> res;
      if(spec.meshes)
        for(const auto& mesh : spec.meshes->meshes)
          for(const auto& buf : mesh.buffers)
            if(auto* gpu = ossia::get_if<ossia::geometry::gpu_buffer>(&buf.data))
              if(gpu->handle)
                res.push_back(gpu->handle);
      return res;
    };
    const auto names = [&](int node, const std::vector<void*>& freed) {
      const auto& rn = p.isf(node)->renderedNodes;
      if(rn.empty())
        return false;
      for(auto* handle : buffers(rn.begin()->second->geometry))
        if(ossia::contains(freed, handle))
          return true;
      return false;
    };
    const auto received = [&](int node) {
      const auto& rn = p.isf(node)->renderedNodes;
      return rn.empty() ? std::vector<void*>{} : buffers(rn.begin()->second->geometry);
    };

    p.render(4);
    out.a = p.readback(s0);

    const auto ofA = received(c);
    p.removeNodeIncremental(a);
    p.addEdgeIncremental(
        p.geometryOut(b, 0), p.geometryIn(c, 0), Process::CableType::ImmediateGlutton);
    p.render(1);
    // Allocated while those of A wait to be freed: at other addresses
    namesReplaced = ofA.empty() || names(r, ofA);
    p.render(8);
    out.b = p.readback(s0);

    const auto ofB = received(c);
    p.removeNodeIncremental(b);
    p.render(1);
    namesRemoved = ofB.empty() || names(r, ofB);
    p.render(8);
    out.c = p.readback(s0);
    out.error = p.error();
    ran = true;
  });

  if(out.skipped)
    SKIP(out.skip_reason);
  if(const char* why = compute_shader_skip_reason(backend))
    SKIP(why);
  INFO(out.error);
  REQUIRE(out.error.empty());
  REQUIRE(ran);
  CHECK(solid_green(out.a));
  CHECK_FALSE(namesReplaced);
  REQUIRE(out.b.valid());
  CHECK(near(out.b.at(32, 32), {0, 0, 255, 255}, 6));
  CHECK(uniform_frame(out.b));
  CHECK_FALSE(namesRemoved);
  REQUIRE(out.c.valid());
  CHECK(uniform_frame(out.c));
}

TEST_CASE(
    "a vertex attribute that arrives with a later geometry is drawn",
    "[gfx][l3][incremental][raster]")
{
  // Played without its producer, a compute shader that modifies a geometry
  // publishes what it writes itself. The producer brought back adds a colour,
  // which the shader forwards: the consumer, for which the colour is
  // optional, went on drawing in white
  // (points/superformula-points.score, deleted, played, undone).
  const auto backend = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(backend));

  Shot out;
  bool ran = false, colourPublished = false;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int a = p.addCsf(corpus("csf-copyfrom-colour-source.cs"));
    const int c = p.addCsf(corpus("csf-position-modifier.cs"));
    const int r = p.addRaster(
        corpus("raw-raster-optional-colour.vs"), corpus("raw-raster-optional-colour.fs"));
    const int s0 = p.addSink({64, 64});
    if(a < 0 || c < 0 || r < 0)
    {
      out.error = p.error();
      return;
    }
    p.wire(p.geometryOut(c, 0), p.geometryIn(r, 0));
    p.wire(p.imageOut(r, 0), p.sinkInput(s0));
    if(!p.create(backend))
    {
      out.skipped = p.skipped();
      out.skip_reason = p.skipReason();
      out.error = p.error();
      return;
    }
    p.render(4);
    out.a = p.readback(s0);
    p.addEdgeIncremental(
        p.geometryOut(a, 0), p.geometryIn(c, 0), Process::CableType::ImmediateGlutton);
    p.render(6);
    out.b = p.readback(s0);
    if(const auto& rn = p.isf(r)->renderedNodes; !rn.empty())
      if(const auto& g = rn.begin()->second->geometry.meshes; g && !g->meshes.empty())
        colourPublished = g->meshes[0].find(ossia::attribute_semantic::color0) != nullptr;
    out.error = p.error();
    ran = true;
  });

  if(out.skipped)
    SKIP(out.skip_reason);
  if(const char* why = compute_shader_skip_reason(backend))
    SKIP(why);
  INFO(out.error);
  REQUIRE(out.error.empty());
  REQUIRE(ran);
  REQUIRE(out.a.valid());
  CHECK(near(out.a.at(32, 32), {255, 255, 255, 255}, 6));
  CHECK(colourPublished);
  CHECK(solid_green(out.b));
}

TEST_CASE(
    "a modifier that writes its input is empty while its producer is away",
    "[gfx][l3][incremental][removal][raster]")
{
  // The modifier halves the positions it is given. It works on a copy that is
  // taken again from the producer every frame: without a producer it halved
  // its own result, frame after frame, for as many vertices as there were.
  const auto backend = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(backend));
  const bool wholeNode = GENERATE(false, true);
  CAPTURE(wholeNode);

  QTemporaryDir dir;
  const QString modifier = dir.filePath("halve.cs");
  {
    QFile f{modifier};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(R"_(/*{
  "ISFVSN": "2.0",
  "MODE": "COMPUTE_SHADER",
  "RESOURCES": [
    { "NAME": "geo", "TYPE": "geometry",
      "ATTRIBUTES": [
        { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "read_write" },
        { "NAME": "color", "SEMANTIC": "color", "TYPE": "vec4", "ACCESS": "read_write" }
      ] }
  ],
  "PASSES": [ { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "PER_VERTEX" } } ]
}*/
void main()
{
  uint i = gl_GlobalInvocationID.x;
  ISF_WRITE(geo, position)[i] = vec4(ISF_READ(geo, position)[i].xyz * 0.5, 1.0);
}
)_");
  }

  Shot out;
  ReadbackImage back;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    const int a = p.addIsf(corpus("syn-geo-producer.cs"));
    const int m = p.addIsf(modifier);
    const int r
        = p.addRaster(corpus("syn-raster-single.vs"), corpus("syn-raster-single.fs"));
    const int s0 = p.addSink({64, 64});
    p.wire(p.geometryOut(a, 0), p.geometryIn(m, 0));
    p.wire(p.geometryOut(m, 0), p.geometryIn(r, 0));
    p.wire(p.imageOut(r, 0), p.sinkInput(s0));
    if(!p.create(backend))
    {
      out.skipped = p.skipped();
      out.skip_reason = p.skipReason();
      out.error = p.error();
      return;
    }
    p.render(4);
    out.a = p.readback(s0);

    if(wholeNode)
      p.removeNodeIncremental(a);
    else
      p.removeEdgeIncremental(p.geometryOut(a, 0), p.geometryIn(m, 0));
    p.render(1);
    out.b = p.readback(s0);
    p.render(8);
    out.c = p.readback(s0);

    if(!wholeNode)
    {
      p.addEdgeIncremental(p.geometryOut(a, 0), p.geometryIn(m, 0));
      p.render(4);
      back = p.readback(s0);
    }
    out.error = p.error();
  });

  if(out.skipped)
    SKIP(out.skip_reason);
  if(const char* why = compute_shader_skip_reason(backend))
    SKIP(why);
  REQUIRE(out.error.empty());

  // Halved once: the middle is covered, the border is not.
  REQUIRE(out.a.valid());
  CHECK(greenish(out.a.center()));
  CHECK_FALSE(greenish(out.a.at(2, 2)));
  CHECK(solid_clear(out.b));
  CHECK(solid_clear(out.c));
  if(!wholeNode)
  {
    REQUIRE(back.valid());
    CHECK(max_channel_diff(out.a, back) <= 2);
  }
}

namespace
{
// A fullscreen triangle whose colours are in a buffer with green in the even
// and blue in the odd elements: how they are read is all that changes.
struct StridedColourNode final : score::gfx::ProcessNode
{
  uint32_t stride{16};
  uint32_t attributeOffset{0};
  int64_t inputOffset{0};

  StridedColourNode()
  {
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Geometry, {}});
  }
  score::gfx::NodeRenderer* createRenderer(score::gfx::RenderList&) const
      noexcept override;
};

struct StridedColourRenderer final : score::gfx::NodeRenderer
{
  const StridedColourNode& node;
  QRhiBuffer* position{};
  QRhiBuffer* colour{};

  explicit StridedColourRenderer(const StridedColourNode& n)
      : NodeRenderer{n}
      , node{n}
  {
  }

  void init(score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res) override
  {
    const auto make = [&](std::span<const float> data) {
      auto* buf = renderer.state.rhi->newBuffer(
          QRhiBuffer::Static, QRhiBuffer::StorageBuffer | QRhiBuffer::VertexBuffer,
          data.size_bytes());
      buf->create();
      res.uploadStaticBuffer(buf, 0, data.size_bytes(), data.data());
      return buf;
    };
    static constexpr float tri[]{-1, -1, 0, 1, 3, -1, 0, 1, -1, 3, 0, 1};
    static constexpr float colours[]{0, 1, 0, 1, 0, 0, 1, 1, 0, 1, 0, 1,
                                     0, 0, 1, 1, 0, 1, 0, 1, 0, 0, 1, 1};
    position = make(tri);
    colour = make(colours);
    m_initialized = true;
  }
  void update(score::gfx::RenderList&, QRhiResourceUpdateBatch&, score::gfx::Edge*)
      override
  {
  }
  void runInitialPasses(
      score::gfx::RenderList& rl, QRhiCommandBuffer&, QRhiResourceUpdateBatch*&,
      score::gfx::Edge& edge) override
  {
    ossia::geometry g;
    g.vertices = 3;
    g.topology = ossia::geometry::triangles;
    g.cull_mode = ossia::geometry::none;
    g.front_face = ossia::geometry::counter_clockwise;
    g.buffers.push_back({.data = ossia::geometry::gpu_buffer{position, 48}});
    g.buffers.push_back({.data = ossia::geometry::gpu_buffer{colour, 96}});
    g.bindings.push_back({.byte_stride = 16});
    g.bindings.push_back({.byte_stride = node.stride});
    g.input.push_back({.buffer = 0, .byte_offset = 0});
    g.input.push_back({.buffer = 1, .byte_offset = node.inputOffset});
    for(int i = 0; i < 2; i++)
    {
      ossia::geometry::attribute attr;
      attr.binding = i;
      attr.location = i;
      attr.format = ossia::geometry::attribute::float4;
      attr.semantic = i == 0 ? ossia::attribute_semantic::position
                             : ossia::attribute_semantic::color0;
      attr.byte_offset = i == 0 ? 0 : node.attributeOffset;
      g.attributes.push_back(attr);
    }
    ossia::geometry_spec spec;
    spec.meshes = std::make_shared<ossia::mesh_list>();
    spec.meshes->meshes.push_back(std::move(g));

    auto* sink = edge.sink;
    if(auto it = sink->node->renderedNodes.find(&rl);
       it != sink->node->renderedNodes.end())
      it->second->process(
          int(ossia::index_in_container(sink->node->input, sink)), spec, edge.source);
  }
  void removeOutputPass(score::gfx::RenderList&, score::gfx::Edge&) override { }
  void runRenderPass(score::gfx::RenderList&, QRhiCommandBuffer&, score::gfx::Edge&)
      override
  {
  }
  void release(score::gfx::RenderList& rl) override
  {
    for(auto** buf : {&position, &colour})
      if(auto* b = std::exchange(*buf, nullptr))
        rl.releaseBuffer(b);
    m_initialized = false;
  }
};

score::gfx::NodeRenderer*
StridedColourNode::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new StridedColourRenderer{*this};
}
}

TEST_CASE(
    "a stream published as it is follows the stride and the offsets of its producer",
    "[gfx][l3][geometry][raster]")
{
  // The "Attr stride" of a Buffers to Geometry changed on the same buffer.
  const auto backend = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(backend));
  const std::string shader = GENERATE(
      as<std::string>{}, "csf-copyfrom-colour.cs", "csf-position-modifier.cs");
  CAPTURE(shader);

  Shot out;
  ReadbackImage offsetInBuffer;
  bool ran = false;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto producer = std::make_unique<StridedColourNode>();
    auto& layout = *producer;
    const int a = p.addNode(std::move(producer));
    const int c = p.addCsf(corpus(shader.c_str()));
    const int r
        = p.addRaster(corpus("raw-raster-basic.vs"), corpus("raw-raster-basic.fs"));
    const int s0 = p.addSink({64, 64});
    if(c < 0 || r < 0)
    {
      out.error = p.error();
      return;
    }
    p.wire(p.nodeGeometryOut(a), p.geometryIn(c, 0));
    p.wire(p.geometryOut(c, 0), p.geometryIn(r, 0));
    p.wire(p.imageOut(r, 0), p.sinkInput(s0));
    if(!p.create(backend))
    {
      out.skipped = p.skipped();
      out.skip_reason = p.skipReason();
      out.error = p.error();
      return;
    }
    const auto show = [&](uint32_t stride, uint32_t attribute, int64_t input) {
      layout.stride = stride;
      layout.attributeOffset = attribute;
      layout.inputOffset = input;
      p.render(4);
      return p.readback(s0);
    };
    out.a = show(16, 0, 0);
    out.b = show(32, 0, 0);
    out.c = show(32, 16, 0);
    show(32, 0, 0);
    offsetInBuffer = show(32, 0, 16);
    out.error = p.error();
    ran = true;
  });

  if(out.skipped)
    SKIP(out.skip_reason);
  if(const char* why = compute_shader_skip_reason(backend))
    SKIP(why);
  INFO(out.error);
  REQUIRE(out.error.empty());
  REQUIRE(ran);
  // Green, blue, green: a gradient.
  REQUIRE(out.a.valid());
  CHECK_FALSE(uniform_frame(out.a));
  CHECK(solid(out.b, {0, 255, 0, 255}, 6));
  CHECK(solid(out.c, {0, 0, 255, 255}, 6));
  CHECK(solid(offsetInBuffer, {0, 0, 255, 255}, 6));
}

TEST_CASE(
    "removing a geometry producer mid-render leaves the consumer alive",
    "[gfx][l3][incremental][removal][raster]")
{
  const auto backend = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(backend));

  // Captured inside the app lambda (the RenderList / renderer pointers are
  // freed at teardown, so the structural checks must run there).
  Shot out; // a = pre-removal, b = +6 frames post-removal, c = +12 frames
  ReadbackImage afterFilterRemoval;
  bool ran = false;
  std::size_t aRenderersBefore = 0, fRenderersBefore = 0, rRenderersBefore = 0;
  std::size_t aRenderersAfterRemoveA = 0, fRenderersAfterRemoveA = 0,
              rRenderersAfterRemoveA = 0;
  std::size_t fRenderersAfterRemoveF = 0, rRenderersAfterRemoveF = 0;
  bool survivedFurtherRemoval = false;

  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    // addIsf dispatches on extension: a .cs file builds a CSF compute node
    // (Gfx.hpp make_csf_node), so A and F land in the same index space as the
    // raster node and removeNodeIncremental can address all three.
    const int a = p.addIsf(corpus("syn-geo-producer.cs"));       // producer
    const int f = p.addIsf(corpus("syn-passthrough-filter.cs")); // geo filter
    const int r
        = p.addRaster(corpus("syn-raster-single.vs"), corpus("syn-raster-single.fs"));
    const int s0 = p.addSink({64, 64});
    p.wire(p.geometryOut(a, 0), p.geometryIn(f, 0)); // A -> F (geometry)
    p.wire(p.geometryOut(f, 0), p.geometryIn(r, 0)); // F -> R (geometry)
    p.wire(p.imageOut(r, 0), p.sinkInput(s0));       // R -> sink (image)

    if(!p.create(backend))
    {
      out.skipped = p.skipped();
      out.skip_reason = p.skipReason();
      out.backend = p.backend();
      out.error = p.error();
      return;
    }
    out.backend = p.backend();

    p.render(3);
    out.a = p.readback(s0); // A's green triangle through F, rasterized by R

    aRenderersBefore = p.isf(a)->renderedNodes.size();
    fRenderersBefore = p.isf(f)->renderedNodes.size();
    rRenderersBefore = p.isf(r)->renderedNodes.size();

    // Remove the geometry PRODUCER A while the render loop is live. This is
    // Graph::removeNodeAndEdges + Graph::removeNode; the reconcile inside it
    // must release A's renderer and erase its renderedNodes entry. F stays
    // reachable (F->R edge intact) and must keep its renderer; so must R. The
    // A node OBJECT stays alive, owned by the fixture -- the deterministic
    // equivalent of GfxContext's nursery window.
    p.removeNodeIncremental(a);

    aRenderersAfterRemoveA = p.isf(a)->renderedNodes.size();
    fRenderersAfterRemoveA = p.isf(f)->renderedNodes.size();
    rRenderersAfterRemoveA = p.isf(r)->renderedNodes.size();

    // >= 10 frames after the removal, split so two independent
    // post-removal frames can be compared for stability.
    p.render(6);
    out.b = p.readback(s0);
    p.render(6);
    out.c = p.readback(s0);

    // Staged follow-up, mirroring GfxNodeRemoval.cpp: remove the now
    // geometry-starved filter F too. R keeps its renderer (still wired to the
    // sink); F's must be released. Keep rendering so a UAF in the
    // post-second-removal window would also fire under ASan.
    p.removeNodeIncremental(f);
    fRenderersAfterRemoveF = p.isf(f)->renderedNodes.size();
    rRenderersAfterRemoveF = p.isf(r)->renderedNodes.size();
    p.render(3);
    afterFilterRemoval = p.readback(s0);

    out.error = p.error();
    survivedFurtherRemoval = true;
    ran = true;
  });

  if(out.skipped)
    SKIP(out.backend + ": " + out.skip_reason);
  if(const char* why = compute_shader_skip_reason(backend))
    SKIP(why);
  INFO("backend=" << out.backend);
  REQUIRE(out.error.empty()); // (a) pipeline error string empty
  REQUIRE(ran);

  // Before the removal the chain rendered A's fullscreen green triangle.
  REQUIRE(out.a.valid());
  CHECK(uniform_frame(out.a));
  CHECK(solid_green(out.a));

  // Every stage had a live renderer before the removal — this is what proves
  // the CSF geometry producer/filter actually sat inside the RenderList
  // (graphwalk follows geometry edges), so the ==0 checks below have teeth.
  INFO("A renderers before=" << aRenderersBefore
                             << " after removeA=" << aRenderersAfterRemoveA);
  INFO("F renderers before=" << fRenderersBefore
                             << " after removeA=" << fRenderersAfterRemoveA
                             << " after removeF=" << fRenderersAfterRemoveF);
  INFO("R renderers before=" << rRenderersBefore
                             << " after removeA=" << rRenderersAfterRemoveA
                             << " after removeF=" << rRenderersAfterRemoveF);
  CHECK(aRenderersBefore >= 1);
  CHECK(fRenderersBefore >= 1);
  CHECK(rRenderersBefore >= 1);

  // (c) THE GUARD: removing A makes exactly {A} unreachable; its renderer must
  // be released and its renderedNodes entry erased. The still-reachable
  // consumers keep theirs.
  CHECK(aRenderersAfterRemoveA == 0);
  CHECK(fRenderersAfterRemoveA >= 1);
  CHECK(rRenderersAfterRemoveA >= 1);

  // (b) The consumer stayed alive: a non-empty readback on a supported backend
  // is REQUIRED (an empty one is a real failure, not a soft skip)...
  REQUIRE(out.b.valid());
  REQUIRE(out.c.valid());
  // ...and it shows either the clear colour or the last valid geometry —
  // uniform either way, never garbage from a freed buffer.
  CHECK(uniform_frame(out.b));
  CHECK((solid_clear(out.b) || solid_green(out.b)));
  CHECK(uniform_frame(out.c));
  CHECK((solid_clear(out.c) || solid_green(out.c)));
  // Stable across the post-removal renders: frame 6-after and frame 12-after
  // must be the same picture (both legitimate outcomes are deterministic).
  CHECK(max_channel_diff(out.b, out.c) <= 2);

  // Staged follow-up removal: F released, R still alive and still readable.
  CHECK(fRenderersAfterRemoveF == 0);
  CHECK(rRenderersAfterRemoveF >= 1);
  REQUIRE(afterFilterRemoval.valid());
  CHECK(uniform_frame(afterFilterRemoval));
  CHECK((solid_clear(afterFilterRemoval) || solid_green(afterFilterRemoval)));

  // No crash across both removals, 15 post-removal frames and teardown.
  CHECK(survivedFurtherRemoval);
}
