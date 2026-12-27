// Render-level tests for the Images process (score::gfx::ImagesNode).
//
// GfxImagesProcess.cpp covers the model, not the pixels, and the failure this
// process is prone to is a pixel-level one: hit play and the image does not
// come up, then clicking a preview viewport -- which rebuilds the render lists
// -- makes it appear on the main output. That is the incremental path: the
// renderer is initialized before the exec thread has delivered the image list,
// so texture creation, upload and SRB rewrite all happen through
// update()/Message processing on a live renderer, and a full rebuild hides any
// mistake there because initState() then runs with the images already present.
//
// So every scenario here permutes when the image list reaches the node relative
// to renderer creation and rendering, and asserts the readback on every
// available RHI backend.

#include "GfxProcessDoc.hpp"

#include <score_test/Gfx.hpp>

#include <Gfx/Graph/HandOverNode.hpp>
#include <Gfx/Graph/ImageNode.hpp>
#include <Gfx/ShaderProgram.hpp>

#include <QFile>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

using namespace score::test;
using namespace score::test::gfx;

namespace
{
QString write_png(const QString& dir, const char* name, QRgb color, QSize sz = {16, 16})
{
  QImage img{sz, QImage::Format_ARGB32};
  img.fill(color);
  const QString path = dir + "/" + QString::fromUtf8(name);
  REQUIRE(img.save(path, "PNG"));
  return path;
}

ossia::value paths_value(const std::vector<QString>& paths)
{
  std::vector<ossia::value> v;
  for(auto& p : paths)
    v.push_back(p.toStdString());
  return v;
}

// The Message layout the Images executor produces: one slot per inlet, in
// inlet order. Slots left as monostate are ignored by ImagesNode::process.
enum ImagesPort
{
  PortIndex = 0,
  PortOpacity = 1,
  PortPosition = 2,
  PortScaleX = 3,
  PortScaleY = 4,
  PortImages = 5,
  PortTile = 6,
  PortScaleMode = 7,
  ImagesPortCount = 8
};

score::gfx::Message make_msg(int32_t node_id)
{
  score::gfx::Message m;
  m.node_id = node_id;
  m.input.resize(ImagesPortCount);
  return m;
}

// What the executor delivers on the first tick of playback: every control's
// current value. Position (0,0) is the centered default the inlet carries;
// the UBO's own default is an off-center (0.5, 0.5) until this arrives.
score::gfx::Message initial_controls(int32_t node_id, const ossia::value& images)
{
  auto m = make_msg(node_id);
  m.input[PortIndex] = ossia::value{0};
  m.input[PortOpacity] = ossia::value{1.f};
  m.input[PortPosition] = ossia::value{ossia::vec2f{0.f, 0.f}};
  m.input[PortScaleX] = ossia::value{1.f};
  m.input[PortScaleY] = ossia::value{1.f};
  m.input[PortImages] = images;
  m.input[PortTile] = ossia::value{0};
  m.input[PortScaleMode] = ossia::value{(int)score::gfx::ScaleMode::Original};
  return m;
}

bool is_color(std::array<uint8_t, 4> px, QRgb color, int tol = 8)
{
  return near(
      px, {uint8_t(qRed(color)), uint8_t(qGreen(color)), uint8_t(qBlue(color)), 255},
      tol);
}

//! What is between a clip and where its picture goes
struct ThroughNode final : score::gfx::HandOverNode
{
  using HandOverNode::HandOverNode;
  std::array<int, 2> seenInputs() const noexcept override { return {0, -1}; }
};

std::unique_ptr<score::gfx::Node> through()
{
  const auto& [program, error]
      = Gfx::ProgramCache::instance().get(Gfx::programFromISFFragmentShaderPath({}, R"(/*{
  "ISFVSN": "2",
  "INPUTS": [ { "NAME": "inputImage", "TYPE": "image" } ]
}*/
void main() { gl_FragColor = IMG_THIS_NORM_PIXEL(inputImage); }
)"));
  REQUIRE(program);
  return std::make_unique<ThroughNode>(
      program->descriptor, program->vertex, program->fragment);
}

struct Colors
{
  static constexpr QRgb red = qRgb(255, 0, 0);
  static constexpr QRgb green = qRgb(0, 255, 0);
  static constexpr QRgb blue = qRgb(0, 0, 255);
};
}

TEST_CASE("Images render when the list is set before render-list creation", "[gfx][images][render][gui]")
{
  const auto backend = GENERATE(from_range(platform_backends()));
  run_in_gui_app([backend](const score::GUIApplicationContext& ctx) {
    score::Document* doc = new_document(ctx);
    REQUIRE(doc);
    const QString dir = gfxproc::scratch_dir("images-render-early");
    const auto red = write_png(dir, "red.png", Colors::red);

    GfxPipeline p;
    const int img = p.addNode(std::make_unique<score::gfx::ImagesNode>(doc->context()));
    const int sink = p.addSink({64, 64});
    p.wire(p.nodeImageOut(img), p.sinkInput(sink));

    // Delivered before create(): initState sees the images.
    p.node(img)->process(initial_controls(p.node(img)->nodeId, paths_value({red})));

    if(!p.create(backend))
    {
      WARN(p.backend() << ": " << p.skipReason());
      return;
    }
    REQUIRE(p.error().empty());
    p.render(3);

    const auto rb = p.readback(sink);
    REQUIRE(rb.valid());
    INFO("center: " << (int)rb.center()[0] << "," << (int)rb.center()[1] << ","
                    << (int)rb.center()[2]);
    CHECK(is_color(rb.center(), Colors::red));
  });
}

TEST_CASE("Images render when the list arrives only after the first frames", "[gfx][images][render][gui]")
{
  // The play-button scenario: the renderer is created and renders a few
  // frames before the exec thread's first Message lands. The image must
  // still come up without any render-list rebuild.
  const auto backend = GENERATE(from_range(platform_backends()));
  run_in_gui_app([backend](const score::GUIApplicationContext& ctx) {
    score::Document* doc = new_document(ctx);
    REQUIRE(doc);
    const QString dir = gfxproc::scratch_dir("images-render-late");
    const auto red = write_png(dir, "red.png", Colors::red);

    GfxPipeline p;
    const int img = p.addNode(std::make_unique<score::gfx::ImagesNode>(doc->context()));
    const int sink = p.addSink({64, 64});
    p.wire(p.nodeImageOut(img), p.sinkInput(sink));

    if(!p.create(backend))
    {
      WARN(p.backend() << ": " << p.skipReason());
      return;
    }
    REQUIRE(p.error().empty());

    // Frames with no image at all: must render, and render nothing.
    p.render(2);
    {
      const auto rb = p.readback(sink);
      REQUIRE(rb.valid());
      CHECK_FALSE(is_color(rb.center(), Colors::red));
    }

    // Now the exec thread catches up.
    p.node(img)->process(initial_controls(p.node(img)->nodeId, paths_value({red})));
    p.render(3);

    const auto rb = p.readback(sink);
    REQUIRE(rb.valid());
    INFO("center: " << (int)rb.center()[0] << "," << (int)rb.center()[1] << ","
                    << (int)rb.center()[2]);
    CHECK(is_color(rb.center(), Colors::red));
  });
}

TEST_CASE("A sink added after a late image list shows the image too", "[gfx][images][render][gui]")
{
  // The "clicking the preview viewport makes it appear" path, as a positive
  // requirement: adding a second output must show the image on both.
  const auto backend = GENERATE(from_range(platform_backends()));
  run_in_gui_app([backend](const score::GUIApplicationContext& ctx) {
    score::Document* doc = new_document(ctx);
    REQUIRE(doc);
    const QString dir = gfxproc::scratch_dir("images-render-preview");
    const auto red = write_png(dir, "red.png", Colors::red);

    GfxPipeline p;
    const int img = p.addNode(std::make_unique<score::gfx::ImagesNode>(doc->context()));
    const int sink = p.addSink({64, 64});
    const int preview = p.addSink({64, 64});
    p.wire(p.nodeImageOut(img), p.sinkInput(sink));

    if(!p.create(backend))
    {
      WARN(p.backend() << ": " << p.skipReason());
      return;
    }
    REQUIRE(p.error().empty());
    p.render(2);

    p.node(img)->process(initial_controls(p.node(img)->nodeId, paths_value({red})));
    p.render(2);

    // "Click on the preview": wire the second output through the same
    // incremental path the app uses for a new cable.
    p.addEdgeIncremental(p.nodeImageOut(img), p.sinkInput(preview));
    p.render(3);

    const auto main_rb = p.readback(sink);
    const auto prev_rb = p.readback(preview);
    REQUIRE(main_rb.valid());
    REQUIRE(prev_rb.valid());
    CHECK(is_color(main_rb.center(), Colors::red));
    CHECK(is_color(prev_rb.center(), Colors::red));
  });
}

TEST_CASE("The index control switches between images", "[gfx][images][render][gui]")
{
  const auto backend = GENERATE(from_range(platform_backends()));
  run_in_gui_app([backend](const score::GUIApplicationContext& ctx) {
    score::Document* doc = new_document(ctx);
    REQUIRE(doc);
    const QString dir = gfxproc::scratch_dir("images-render-index");
    const auto red = write_png(dir, "red.png", Colors::red);
    const auto green = write_png(dir, "green.png", Colors::green);

    GfxPipeline p;
    const int img = p.addNode(std::make_unique<score::gfx::ImagesNode>(doc->context()));
    const int sink = p.addSink({64, 64});
    p.wire(p.nodeImageOut(img), p.sinkInput(sink));

    p.node(img)->process(
        initial_controls(p.node(img)->nodeId, paths_value({red, green})));

    if(!p.create(backend))
    {
      WARN(p.backend() << ": " << p.skipReason());
      return;
    }
    REQUIRE(p.error().empty());
    p.render(3);
    CHECK(is_color(p.readback(sink).center(), Colors::red));

    auto m = make_msg(p.node(img)->nodeId);
    m.input[PortIndex] = ossia::value{1};
    p.node(img)->process(std::move(m));
    p.render(2);
    CHECK(is_color(p.readback(sink).center(), Colors::green));

    // Out-of-range indices wrap rather than go blank.
    auto m2 = make_msg(p.node(img)->nodeId);
    m2.input[PortIndex] = ossia::value{2};
    p.node(img)->process(std::move(m2));
    p.render(2);
    CHECK(is_color(p.readback(sink).center(), Colors::red));

    auto m3 = make_msg(p.node(img)->nodeId);
    m3.input[PortIndex] = ossia::value{-1};
    p.node(img)->process(std::move(m3));
    p.render(2);
    CHECK(is_color(p.readback(sink).center(), Colors::green));
  });
}

TEST_CASE("Replacing the list mid-playback switches content and survives resize", "[gfx][images][render][gui]")
{
  const auto backend = GENERATE(from_range(platform_backends()));
  run_in_gui_app([backend](const score::GUIApplicationContext& ctx) {
    score::Document* doc = new_document(ctx);
    REQUIRE(doc);
    const QString dir = gfxproc::scratch_dir("images-render-replace");
    const auto red = write_png(dir, "red.png", Colors::red, {16, 16});
    // Different size on purpose: exercises the texture-resize branch of
    // recreateTextures on a live renderer.
    const auto blue = write_png(dir, "blue.png", Colors::blue, {48, 24});

    GfxPipeline p;
    const int img = p.addNode(std::make_unique<score::gfx::ImagesNode>(doc->context()));
    const int sink = p.addSink({64, 64});
    p.wire(p.nodeImageOut(img), p.sinkInput(sink));

    p.node(img)->process(initial_controls(p.node(img)->nodeId, paths_value({red})));
    if(!p.create(backend))
    {
      WARN(p.backend() << ": " << p.skipReason());
      return;
    }
    REQUIRE(p.error().empty());
    p.render(3);
    CHECK(is_color(p.readback(sink).center(), Colors::red));

    auto m = make_msg(p.node(img)->nodeId);
    m.input[PortImages] = paths_value({blue});
    p.node(img)->process(std::move(m));
    p.render(3);
    CHECK(is_color(p.readback(sink).center(), Colors::blue));

    // Emptying the list must go back to showing nothing, not keep a stale
    // texture and not crash.
    auto m2 = make_msg(p.node(img)->nodeId);
    m2.input[PortImages] = paths_value({});
    p.node(img)->process(std::move(m2));
    p.render(3);
    CHECK_FALSE(is_color(p.readback(sink).center(), Colors::blue));
    CHECK_FALSE(is_color(p.readback(sink).center(), Colors::red));
  });
}

TEST_CASE("Opacity and tile-mode changes keep the image visible", "[gfx][images][render][gui]")
{
  const auto backend = GENERATE(from_range(platform_backends()));
  run_in_gui_app([backend](const score::GUIApplicationContext& ctx) {
    score::Document* doc = new_document(ctx);
    REQUIRE(doc);
    const QString dir = gfxproc::scratch_dir("images-render-modes");
    const auto red = write_png(dir, "red.png", Colors::red);

    GfxPipeline p;
    const int img = p.addNode(std::make_unique<score::gfx::ImagesNode>(doc->context()));
    const int sink = p.addSink({64, 64});
    p.wire(p.nodeImageOut(img), p.sinkInput(sink));

    p.node(img)->process(initial_controls(p.node(img)->nodeId, paths_value({red})));
    if(!p.create(backend))
    {
      WARN(p.backend() << ": " << p.skipReason());
      return;
    }
    REQUIRE(p.error().empty());
    p.render(3);
    REQUIRE(is_color(p.readback(sink).center(), Colors::red));

    // Opacity 0: image contributes nothing.
    {
      auto m = make_msg(p.node(img)->nodeId);
      m.input[PortOpacity] = ossia::value{0.f};
      p.node(img)->process(std::move(m));
      p.render(2);
      CHECK_FALSE(is_color(p.readback(sink).center(), Colors::red));
    }
    // And back.
    {
      auto m = make_msg(p.node(img)->nodeId);
      m.input[PortOpacity] = ossia::value{1.f};
      p.node(img)->process(std::move(m));
      p.render(2);
      CHECK(is_color(p.readback(sink).center(), Colors::red));
    }

    // Tile-mode change swaps the sampler on a live renderer; the texture
    // binding must survive it. (Tiled mode fills the target, so the center
    // stays red.)
    {
      auto m = make_msg(p.node(img)->nodeId);
      m.input[PortTile] = ossia::value{(int)score::gfx::Tiled};
      p.node(img)->process(std::move(m));
      p.render(3);
      CHECK(is_color(p.readback(sink).center(), Colors::red));
    }
    // And back to single.
    {
      auto m = make_msg(p.node(img)->nodeId);
      m.input[PortTile] = ossia::value{(int)score::gfx::Single};
      p.node(img)->process(std::move(m));
      p.render(3);
      CHECK(is_color(p.readback(sink).center(), Colors::red));
    }
  });
}

// An ISF input declared STATIC samples the producer's own texture instead of
// having the image drawn into a render target of its own. Images now publishes
// the current image for it; it read black before. The image is red over blue,
// sized like the sink, and the STATIC read must match the drawn one, which pins
// orientation too: the image is uploaded in the row order of a rendered texture
// (Gfx/Graph/RowOrder.hpp), so IMG_NORM_PIXEL reads it upright on every backend.
TEST_CASE("A STATIC image input fed by Images reads the image", "[gfx][images][render][gui]")
{
  const auto backend = GENERATE(from_range(platform_backends()));
  const bool inClip = GENERATE(false, true);
  CAPTURE(inClip);
  run_in_gui_app([backend, inClip](const score::GUIApplicationContext& ctx) {
    score::Document* doc = new_document(ctx);
    REQUIRE(doc);
    const QString dir = gfxproc::scratch_dir("images-render-static");
    QImage img{QSize{64, 64}, QImage::Format_ARGB32};
    img.fill(Colors::blue);
    for(int y = 0; y < 32; y++)
      for(int x = 0; x < 64; x++)
        img.setPixel(x, y, Colors::red);
    const QString png = dir + "/red-over-blue.png";
    REQUIRE(img.save(png, "PNG"));

    const auto shader = [&](const char* name, bool is_static) {
      const QString path = dir + "/" + name;
      QFile f(path);
      REQUIRE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write(QByteArray(R"(/*{
  "ISFVSN": "2.0",
  "INPUTS": [ { "NAME": "tex", "TYPE": "image")")
              + (is_static ? R"(, "STATIC": true)" : "") + R"( } ]
}*/
void main() { gl_FragColor = IMG_NORM_PIXEL(tex, isf_FragNormCoord); }
)");
      return path;
    };

    GfxPipeline p;
    const int images = p.addNode(std::make_unique<score::gfx::ImagesNode>(doc->context()));
    const int drawn = p.addIsf(shader("drawn.fs", false));
    const int grabbed = p.addIsf(shader("static.fs", true));
    REQUIRE(drawn >= 0);
    REQUIRE(grabbed >= 0);
    const int drawnSink = p.addSink({64, 64});
    const int grabbedSink = p.addSink({64, 64});
    p.wire(p.nodeImageOut(images), p.imageIn(drawn, 0));
    if(inClip)
    {
      const int clip = p.addNode(through());
      p.wire(p.nodeImageOut(images), p.imageIn(clip, 0));
      p.wire(p.nodeImageOut(clip), p.imageIn(grabbed, 0));
    }
    else
    {
      p.wire(p.nodeImageOut(images), p.imageIn(grabbed, 0));
    }
    p.wire(p.imageOut(drawn, 0), p.sinkInput(drawnSink));
    p.wire(p.imageOut(grabbed, 0), p.sinkInput(grabbedSink));
    p.node(images)->process(initial_controls(p.node(images)->nodeId, paths_value({png})));

    if(!p.create(backend))
    {
      WARN(p.backend() << ": " << p.skipReason());
      return;
    }
    REQUIRE(p.error().empty());
    p.render(4);

    const auto ref = p.readback(drawnSink);
    const auto got = p.readback(grabbedSink);
    REQUIRE(ref.valid());
    REQUIRE(got.valid());
    for(int y : {16, 48})
    {
      const auto r = ref.at(32, y);
      const auto g = got.at(32, y);
      INFO(
          "y=" << y << " drawn " << (int)r[0] << "," << (int)r[1] << "," << (int)r[2]
               << " static " << (int)g[0] << "," << (int)g[1] << "," << (int)g[2]);
      CHECK((is_color(r, Colors::red) || is_color(r, Colors::blue)));
      CHECK(near(g, r, 8));
    }
  });
}
