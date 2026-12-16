// An input that takes its source's texture as it is (a STATIC image, a
// cubemap, a 3D texture, an array: Flag::GrabsFromSource) whose source stops
// publishing its texture while the cable stays: textureForOutput returns
// null, then the texture is deleted.
//
// The render list pointed such an input at its source's texture only when
// there was one, so the consumer kept the withdrawn texture in its shader
// resource bindings, a deleted one after the source released it (the Cubemap
// Composer, when it cannot make its cube again): a crash on Vulkan in
// QRhiVulkan::setShaderResources.
//
// A source that publishes nothing is the unconnected input: the placeholder
// of the input's kind for a shader, a null handle for an avnd texture inlet.
// The same once the cable is removed, which releases the source's renderer
// and its texture: the avnd inlet kept the handle.
//
// Registration:
//   score_add_gfx_plugin_test(grab_source_withdrawn
//     SOURCES GfxGrabSourceWithdrawn.cpp PLUGINS score_plugin_avnd)
#include "GfxHalpNodes.hpp"
#include "IsfTestCommon.hpp"

#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>

#include <score_test/Document.hpp>

#include <Crousti/CpuAnalysisNode.hpp>
#include <Crousti/CpuFilterNode.hpp>
#include <Crousti/GfxNode.hpp>
#include <Crousti/ProcessModel.hpp>

#include <halp/meta.hpp>
#include <halp/texture.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <array>
#include <memory>
#include <string>
#include <vector>

using namespace score::test;
using namespace score::test::gfx;
using score::test::gfx::isf::corpus;

namespace
{
enum class Kind
{
  Flat,
  Cube,
  Volume,
  Array
};

// Publishes a magenta texture of `kind`. `withdrawn`: publishes nothing, and
// keeps the texture. `destroyed`: deletes it.
struct SourceNode final : score::gfx::ProcessNode
{
  Kind kind{};
  bool withdrawn{};
  bool destroyed{};
  mutable QRhiTexture* live{};

  explicit SourceNode(Kind k)
      : kind{k}
  {
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Image, {}});
  }
  score::gfx::NodeRenderer*
  createRenderer(score::gfx::RenderList&) const noexcept override;
};

struct SourceRenderer final : score::gfx::NodeRenderer
{
  const SourceNode& self;
  QRhiTexture* m_tex{};

  explicit SourceRenderer(const SourceNode& n)
      : NodeRenderer{n}
      , self{n}
  {
  }

  void init(score::gfx::RenderList&, QRhiResourceUpdateBatch&) override
  {
    m_initialized = true;
  }

  void create(QRhi& rhi, QRhiResourceUpdateBatch& res)
  {
    constexpr int n = 4;
    int layers = 1;
    switch(self.kind)
    {
      case Kind::Flat:
        m_tex = rhi.newTexture(QRhiTexture::RGBA8, QSize{n, n});
        break;
      case Kind::Cube:
        m_tex = rhi.newTexture(QRhiTexture::RGBA8, QSize{n, n}, 1, QRhiTexture::CubeMap);
        layers = 6;
        break;
      case Kind::Volume:
        m_tex = rhi.newTexture(
            QRhiTexture::RGBA8, n, n, n, 1, QRhiTexture::ThreeDimensional);
        layers = n;
        break;
      case Kind::Array:
        m_tex = rhi.newTextureArray(QRhiTexture::RGBA8, n, QSize{n, n});
        layers = n;
        break;
    }
    m_tex->setName("GfxGrabSourceWithdrawn::source");
    REQUIRE(m_tex->create());

    QByteArray px(n * n * 4, char(255));
    for(int i = 0; i < n * n; i++)
      px[i * 4 + 1] = 0;
    std::vector<QRhiTextureUploadEntry> entries;
    for(int l = 0; l < layers; l++)
      entries.push_back({l, 0, QRhiTextureSubresourceUploadDescription(px)});
    QRhiTextureUploadDescription desc;
    desc.setEntries(entries.begin(), entries.end());
    res.uploadTexture(m_tex, desc);
  }

  void update(score::gfx::RenderList& r, QRhiResourceUpdateBatch& res, score::gfx::Edge*)
      override
  {
    if(self.destroyed && m_tex)
    {
      m_tex->deleteLater();
      m_tex = nullptr;
    }
    if(!self.withdrawn && !self.destroyed && !m_tex)
      create(*r.state.rhi, res);
    self.live = m_tex;
  }

  QRhiTexture* textureForOutput(const score::gfx::Port&) override
  {
    return self.withdrawn || self.destroyed ? nullptr : m_tex;
  }
  void runRenderPass(score::gfx::RenderList&, QRhiCommandBuffer&, score::gfx::Edge&)
      override
  {
  }
  void removeOutputPass(score::gfx::RenderList&, score::gfx::Edge&) override { }
  void release(score::gfx::RenderList&) override
  {
    if(m_tex)
      m_tex->deleteLater();
    m_tex = nullptr;
    self.live = nullptr;
    m_initialized = false;
  }
};

score::gfx::NodeRenderer*
SourceNode::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new SourceRenderer{*this};
}

// What an avnd node sees on its cube and 3D texture inlets.
struct AvndSeen
{
  int runs{};
  halp::gpu_texture cube, volume;
} g_seen;

struct AvndGrabProbe
{
  halp_meta(name, "Grab probe")
  halp_meta(c_name, "grab_source_withdrawn_probe")
  halp_meta(category, "Test")
  halp_meta(uuid, "5b0c6f0e-4e0f-4c56-9d0a-7a1de3c1f4a1")

  struct
  {
    halp::gpu_cubemap_input<"Cube"> cube;
    halp::gpu_texture_3d_input<"Volume"> volume;
  } inputs;

  struct
  {
    halp::gpu_texture_output<"Out"> out;
  } outputs;

  void operator()()
  {
    g_seen.runs++;
    g_seen.cube = inputs.cube.texture;
    g_seen.volume = inputs.volume.texture;
  }
};

struct Phase
{
  std::array<uint8_t, 4> px{};
  // The avnd inlets: the handle seen, and the texture the source had then.
  void* cube{};
  void* volume{};
  void* live_cube{};
  void* live_volume{};
};

struct Outcome
{
  bool skipped{};
  std::string error;
  // Published, withdrawn, deleted, published again, unplugged. Stops after
  // "withdrawn" when the consumer still reads the texture: deleting it then
  // is the use-after-free itself.
  std::vector<Phase> phases;
};

bool black(const Phase& p)
{
  return p.px[0] < 8 && p.px[1] < 8 && p.px[2] < 8;
}

Outcome run_shader(score::gfx::GraphicsApi api, Kind kind, const char* shader)
{
  Outcome out;
  run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto owned = std::make_unique<SourceNode>(kind);
    auto* source = owned.get();
    const int src = p.addNode(std::move(owned));
    const int view = p.addIsf(corpus(shader));
    if(src < 0 || view < 0)
    {
      out.error = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeImageOut(src, 0), p.imageIn(view, 0));
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(view, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.error = out.skipped ? std::string{} : p.error();
      return;
    }

    const auto record = [&] {
      p.render(4);
      const auto img = p.readback(sink);
      Phase ph;
      if(img.valid())
        ph.px = img.center();
      else
        out.error = "no readback";
      out.phases.push_back(ph);
    };

    record();
    source->withdrawn = true;
    record();
    if(!black(out.phases.back()))
      return;
    source->destroyed = true;
    record();
    source->withdrawn = false;
    source->destroyed = false;
    record();
    p.removeEdgeIncremental(p.nodeImageOut(src, 0), p.imageIn(view, 0));
    record();
  });
  return out;
}

// `unplug`: published, then both cables removed. Otherwise published,
// withdrawn, deleted, published again.
Outcome run_avnd(score::gfx::GraphicsApi api, bool unplug)
{
  Outcome out;
  g_seen = {};
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    auto* doc = new_document(app);
    if(!doc)
    {
      out.error = "no document";
      return;
    }
    const auto& ctx = doc->context();
    HalpProcesses procs;
    GfxPipeline p;
    auto ownedCube = std::make_unique<SourceNode>(Kind::Cube);
    auto ownedVolume = std::make_unique<SourceNode>(Kind::Volume);
    auto* cube = ownedCube.get();
    auto* volume = ownedVolume.get();
    const int c = p.addNode(std::move(ownedCube));
    const int v = p.addNode(std::move(ownedVolume));
    const int probe = p.addNode(procs.make<AvndGrabProbe>(ctx));
    const int pass = p.addIsf(corpus("isf-passthrough-plain.fs"));
    if(c < 0 || v < 0 || probe < 0 || pass < 0)
    {
      out.error = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeImageOut(c, 0), nth_image_input(*p.node(probe), 0));
    p.wire(p.nodeImageOut(v, 0), nth_image_input(*p.node(probe), 1));
    p.wire(p.nodeImageOut(probe, 0), p.imageIn(pass, 0));
    const int sink = p.addSink({16, 16});
    p.wire(p.imageOut(pass, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.error = out.skipped ? std::string{} : p.error();
      return;
    }

    const auto record = [&] {
      const int before = g_seen.runs;
      p.render(4);
      if(g_seen.runs == before)
        out.error = "the probe did not run";
      Phase ph;
      ph.cube = g_seen.cube.handle;
      ph.volume = g_seen.volume.handle;
      ph.live_cube = cube->live;
      ph.live_volume = volume->live;
      out.phases.push_back(ph);
    };
    const auto set = [&](bool withdrawn, bool destroyed) {
      cube->withdrawn = volume->withdrawn = withdrawn;
      cube->destroyed = volume->destroyed = destroyed;
    };

    record();
    if(unplug)
    {
      p.removeEdgeIncremental(p.nodeImageOut(c, 0), nth_image_input(*p.node(probe), 0));
      p.removeEdgeIncremental(p.nodeImageOut(v, 0), nth_image_input(*p.node(probe), 1));
      record();
      return;
    }
    set(true, false);
    record();
    if(out.phases.back().cube || out.phases.back().volume)
      return;
    set(true, true);
    record();
    set(false, false);
    record();
  });
  return out;
}

struct Reader
{
  Kind kind;
  const char* shader;
};
const Reader readers[] = {
    {Kind::Flat, "alpha-read-static-pass.fs"},
    {Kind::Cube, "cubemap-equirect-view.fs"},
    {Kind::Volume, "3d-slice-viewer.fs"},
    {Kind::Array, "csf-array-image-read.fs"},
};

void check_magenta(const Phase& p)
{
  CAPTURE(int(p.px[0]), int(p.px[1]), int(p.px[2]));
  CHECK(p.px[0] > 247);
  CHECK(p.px[1] < 8);
  CHECK(p.px[2] > 247);
}
void check_black(const Phase& p)
{
  CAPTURE(int(p.px[0]), int(p.px[1]), int(p.px[2]));
  CHECK(black(p));
}
}

TEST_CASE(
    "a shader input whose source withdraws its texture reads the placeholder",
    "[gfx][lifetime][grab]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const auto reader = GENERATE(from_range(readers));
  CAPTURE(backend_name(api), reader.shader);

  const Outcome out = run_shader(api, reader.kind, reader.shader);
  if(out.skipped)
    SKIP("backend unavailable");
  REQUIRE(out.error.empty());
  REQUIRE(out.phases.size() >= 2);

  {
    INFO("published");
    check_magenta(out.phases[0]);
  }
  {
    INFO("withdrawn, the texture still exists");
    check_black(out.phases[1]);
  }
  REQUIRE(out.phases.size() == 5);
  {
    INFO("withdrawn, the texture deleted");
    check_black(out.phases[2]);
  }
  {
    INFO("published again");
    check_magenta(out.phases[3]);
  }
  {
    INFO("unplugged");
    check_black(out.phases[4]);
  }
}

TEST_CASE(
    "an avnd texture inlet whose source withdraws its texture is null",
    "[gfx][lifetime][grab][avnd]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const Outcome out = run_avnd(api, false);
  if(out.skipped)
    SKIP("backend unavailable");
  REQUIRE(out.error.empty());
  REQUIRE(out.phases.size() >= 2);

  {
    INFO("published");
    const Phase& p = out.phases[0];
    REQUIRE(p.live_cube);
    REQUIRE(p.live_volume);
    CHECK(p.cube == p.live_cube);
    CHECK(p.volume == p.live_volume);
  }
  {
    INFO("withdrawn, the textures still exist");
    CHECK(out.phases[1].cube == nullptr);
    CHECK(out.phases[1].volume == nullptr);
  }
  REQUIRE(out.phases.size() == 4);
  {
    INFO("withdrawn, the textures deleted");
    CHECK(out.phases[2].cube == nullptr);
    CHECK(out.phases[2].volume == nullptr);
  }
  {
    INFO("published again");
    const Phase& p = out.phases[3];
    REQUIRE(p.live_cube);
    REQUIRE(p.live_volume);
    CHECK(p.cube == p.live_cube);
    CHECK(p.volume == p.live_volume);
  }
}

TEST_CASE(
    "an avnd texture inlet unplugged from its source is null",
    "[gfx][lifetime][grab][avnd]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));

  const Outcome out = run_avnd(api, true);
  if(out.skipped)
    SKIP("backend unavailable");
  REQUIRE(out.error.empty());
  REQUIRE(out.phases.size() == 2);

  {
    INFO("connected");
    const Phase& p = out.phases[0];
    REQUIRE(p.live_cube);
    REQUIRE(p.live_volume);
    CHECK(p.cube == p.live_cube);
    CHECK(p.volume == p.live_volume);
  }
  {
    INFO("unplugged");
    CHECK(out.phases[1].cube == nullptr);
    CHECK(out.phases[1].volume == nullptr);
  }
}
