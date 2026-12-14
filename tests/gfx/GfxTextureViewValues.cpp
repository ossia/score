// The Texture view node shows one float channel, as a depth estimator
// outputs, and a depth buffer as a grey spanning their values. Read as
// colour they were red, clamped to [0, 1]: flat.
//
//     ctest -R gfx_texture_view_values --output-on-failure

#include <QApplication>

#include <score_test/Gfx.hpp>
#include <score_test/Document.hpp>

#include <Crousti/CpuFilterNode.hpp>
#include <Crousti/GfxNode.hpp>
#include <Crousti/ProcessModel.hpp>


#include <Ui/TextureView.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

using namespace score::test;
using namespace score::test::gfx;

namespace
{
QString corpus(const char* f)
{
  return QStringLiteral(GFX_TEST_CORPUS_DIR "/") + QString::fromUtf8(f);
}

struct ViewRun
{
  IsfResult r;
};

// `shader`'s image output `k` goes into a Texture view in View mode, whose
// output a sink reads back.
ViewRun run(score::gfx::GraphicsApi api, const char* shader, int k)
{
  ViewRun out;
  run_in_gui_app([&](const score::GUIApplicationContext& app) {
    // The Texture view is a compute pass, whatever its input
    if(const char* why = compute_shader_skip_reason(api))
    {
      out.r.skipped = true;
      out.r.skip_reason = why;
      return;
    }
    auto* document = score::test::new_document(app);
    if(!document)
    {
      out.r.error = "could not create a document (ProcessModel needs one)";
      return;
    }
    const score::DocumentContext& ctx = document->context();

    // Outlives the pipeline, whose node refers to it
    auto model = std::make_unique<oscr::ProcessModel<Ui::TextureView::Node>>(
        TimeVal::fromMsecs(1000), Id<Process::ProcessModel>{1}, ctx, nullptr);
    GfxPipeline p;
    const int src = p.addIsf(corpus(shader));
    if(src < 0)
    {
      out.r.error = "shader build failed: " + p.error();
      return;
    }
    const int view = p.addNode(std::unique_ptr<score::gfx::Node>{
        new oscr::GfxNode<Ui::TextureView::Node>{
            *model, {}, Gfx::exec_controls{}, 2, ctx}});
    const int sink = p.addSink({64, 32});
    p.wire(p.imageOut(src, k), p.node(view)->input[0]);
    p.wire(p.nodeImageOut(view, 0), p.sinkInput(sink));

    if(!p.create(api))
    {
      out.r.backend = p.backend();
      out.r.skipped = p.skipped();
      out.r.skip_reason = p.skipReason();
      out.r.error = p.error();
      return;
    }
    out.r.backend = p.backend();
    p.render(4);
    out.r.outputs.push_back(p.readback(sink));
  });
  return out;
}

//! The grey at the middle row, `u` across; -1 if the pixel is not a grey
int greyAt(const ReadbackImage& img, double u)
{
  const auto px = img.at(std::clamp(int(u * img.width), 0, img.width - 1), img.height / 2);
  if(std::abs(px[0] - px[1]) > 2 || std::abs(px[0] - px[2]) > 2)
    return -1;
  return px[0];
}

void checkRamp(const ViewRun& v)
{
  if(v.r.skipped)
    SKIP(v.r.skip_reason);
  INFO("error: " << v.r.error);
  REQUIRE(v.r.error.empty());
  REQUIRE(v.r.outputs.size() == 1);
  const auto& img = v.r.outputs[0];
  REQUIRE(img.valid());
  int previous = -1;
  for(double u : {0.03, 0.25, 0.5, 0.75, 0.97})
  {
    CAPTURE(u);
    const int g = greyAt(img, u);
    CHECK(g >= 0);
    CHECK(g > previous);
    previous = g;
  }
  CHECK(greyAt(img, 0.) <= 24);
  CHECK(greyAt(img, 1.) >= 231);
}
}

TEST_CASE(
    "the Texture view shows a float channel far outside [0, 1] over its range",
    "[gfx][texture_view][values]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  // From 2 to 10, left to right
  checkRamp(run(api, "csf-image-r32f-ramp.cs", 0));
}

TEST_CASE("the Texture view shows depth over its range", "[gfx][texture_view][values]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  // From 0.95 to 1, left to right
  checkRamp(run(api, "depth-ramp.fs", 1));
}
