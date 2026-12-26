// Previews of textures whose values are not colours: one float channel, as a
// depth estimator outputs, and a depth buffer. Read as colour they were red
// and clamped, flat: a tap reads them back as one float channel, which the
// views show as a grey spanning the values (Gfx::previewImage).
//
//     ctest -R gfx_preview_tap_values --output-on-failure

#include <Gfx/Graph/PreviewTap.hpp>
#include <Gfx/Widgets/TexturePreview.hpp>

#include <QImage>
#include <QtGui/qtguiglobal.h>

#if QT_CONFIG(opengl)
#include <score/gfx/QRhiGles2.hpp>

#include <QOpenGLContext>
#endif

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <score_test/Gfx.hpp>

namespace
{
QString corpus(const char* file)
{
  return QString{GFX_TEST_CORPUS_DIR "/"} + file;
}

//! Not on GLES, which only has to read RGBA back, nor on OpenGL before Qt 6.8
bool floatReadback(QRhi& rhi)
{
#if QT_CONFIG(opengl)
  if(rhi.backend() == QRhi::OpenGLES2)
  {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    auto native = static_cast<const QRhiGles2NativeHandles*>(rhi.nativeHandles());
    return !native->context->isOpenGLES();
#else
    return false;
#endif
  }
#endif
  return true;
}

struct TapRun
{
  bool skipped{};
  std::string skip_reason;
  std::string error;
  QRhiTexture::Format format{};
  //! Whether one float channel can be read back, else it is clamped to 8 bits
  bool float_readback{};
  QImage shown;
};

// The shader `shader` renders, the patch's output drawing its first image
// output, while a tap reads back its image output `tapped`.
TapRun run(score::gfx::GraphicsApi api, const char* shader, int tapped)
{
  TapRun r;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    if(api == score::gfx::Null)
    {
      r.skipped = true;
      r.skip_reason = score::test::gfx::null_backend_skip_reason();
      return;
    }
    if(QString{shader}.endsWith(".cs"))
      if(const char* why = score::test::gfx::compute_shader_skip_reason(api))
      {
        r.skipped = true;
        r.skip_reason = why;
        return;
      }
    std::string probed;
    if(!score::test::gfx::probe_api(api, probed))
    {
      r.skipped = true;
      r.skip_reason = std::string(score::test::gfx::backend_name(api)) + " unavailable";
      return;
    }

    auto built = score::test::gfx::make_isf_node(corpus(shader));
    if(!built.node)
    {
      r.error = built.error;
      return;
    }
    auto& node = *built.node;
    auto* drawn = score::test::gfx::nth_image_output(node, 0);
    auto* image = score::test::gfx::nth_image_output(node, tapped);
    if(!drawn || !image)
    {
      r.error = "missing image output";
      return;
    }
    const int port = int(
        std::find(node.output.begin(), node.output.end(), image) - node.output.begin());

    auto out = std::make_unique<score::gfx::BackgroundNode>();
    out->shared_readback = std::make_shared<QRhiReadbackResult>();
    out->setSize({64, 64});

    auto tap = std::make_shared<score::gfx::PreviewTap>();
    tap->port = port;
    tap->size = {256, 256};
    tap->active = true;
    tap->readback = std::make_shared<QRhiReadbackResult>();
    node.previewTaps.push_back(tap);

    {
      score::gfx::Graph graph;
      node.nodeId = 1;
      out->nodeId = 2;
      graph.addNode(&node);
      graph.addNode(out.get());
      graph.addEdge(drawn, out->input[0], Process::CableType::ImmediateGlutton);
      graph.createAllRenderLists(api);
      if(!out->renderState())
      {
        r.skipped = true;
        r.skip_reason = "no offscreen render state";
        return;
      }
      for(int f = 0; f < 4; f++)
      {
        // As a view does when it takes the image
        tap->wanted = true;
        score::test::gfx::pump_frame({&node}, {out.get()}, f, 4);
      }
      out->renderState()->rhi->finish();

      r.float_readback = floatReadback(*out->renderState()->rhi);
      r.format = tap->readback->format;
      // Copied: the readback goes with the graph
      r.shown = Gfx::previewImage(*tap->readback).copy();
    }
    node.previewTaps.clear();
  });
  return r;
}

//! Grey at the middle row, `u` across: -1 if the pixel is not a grey
int greyAt(const QImage& img, double u)
{
  const QColor c = img.pixelColor(
      std::clamp(int(u * img.width()), 0, img.width() - 1), img.height() / 2);
  if(std::abs(c.red() - c.green()) > 2 || std::abs(c.red() - c.blue()) > 2)
    return -1;
  return c.red();
}

#define SKIP_OR_REQUIRE(r)    \
  if(r.skipped)               \
    SKIP(r.skip_reason);      \
  INFO("error: " << r.error); \
  REQUIRE(r.error.empty());   \
  REQUIRE(!r.shown.isNull())

//! A grey ramp over the whole range, dark on the left, light on the right
void checkRamp(const QImage& img)
{
  int previous = -1;
  for(double u : {0.02, 0.25, 0.5, 0.75, 0.98})
  {
    CAPTURE(u);
    const int g = greyAt(img, u);
    CHECK(g >= 0);
    CHECK(g > previous);
    previous = g;
  }
  CHECK(greyAt(img, 0.) <= 16);
  CHECK(greyAt(img, 1.) >= 239);
}

//! The values as they are, clamped to [0, 1]
void checkClamped(const TapRun& r, int left, int right)
{
  CHECK(r.format == QRhiTexture::RGBA8);
  CHECK(std::abs(greyAt(r.shown, 0.) - left) <= 2);
  CHECK(std::abs(greyAt(r.shown, 1.) - right) <= 2);
}
}

TEST_CASE(
    "a tap on a float channel far outside [0, 1] shows it over its range",
    "[gfx][preview_tap][values]")
{
  const auto api = GENERATE(from_range(score::test::gfx::platform_backends()));
  CAPTURE(score::test::gfx::backend_name(api));
  // From 2 to 10, left to right
  const auto r = run(api, "csf-image-r32f-ramp.cs", 0);
  SKIP_OR_REQUIRE(r);
  CHECK(r.shown.size() == QSize(64, 32));
  if(r.float_readback)
  {
    CHECK((r.format == QRhiTexture::R32F || r.format == QRhiTexture::R16F));
    checkRamp(r.shown);
  }
  else
  {
    checkClamped(r, 255, 255);
  }
}

TEST_CASE("a tap on a depth output shows it over its range", "[gfx][preview_tap][values]")
{
  const auto api = GENERATE(from_range(score::test::gfx::platform_backends()));
  CAPTURE(score::test::gfx::backend_name(api));
  // From 0.95 to 1, left to right
  const auto r = run(api, "depth-ramp.fs", 1);
  SKIP_OR_REQUIRE(r);
  if(r.float_readback)
  {
    CHECK((r.format == QRhiTexture::R32F || r.format == QRhiTexture::R16F));
    checkRamp(r.shown);
  }
  else
  {
    checkClamped(r, 242, 255);
  }
}

TEST_CASE("a tap on colour still reads back colour", "[gfx][preview_tap][values]")
{
  const auto api = GENERATE(from_range(score::test::gfx::platform_backends()));
  CAPTURE(score::test::gfx::backend_name(api));
  // The colour output of the same shader: red rising left to right
  const auto r = run(api, "depth-ramp.fs", 0);
  SKIP_OR_REQUIRE(r);
  CHECK(r.format == QRhiTexture::RGBA8);
  const QColor left = r.shown.pixelColor(1, r.shown.height() / 2);
  const QColor right = r.shown.pixelColor(r.shown.width() - 2, r.shown.height() / 2);
  CHECK(left.red() < 32);
  CHECK(right.red() > 223);
  CHECK(right.green() < 8);
  CHECK(right.blue() < 8);
}

TEST_CASE("a float readback of one value is shown as it is", "[gfx][preview_tap][values]")
{
  // Nothing to span: within [0, 1], as the value
  QRhiReadbackResult rb;
  rb.format = QRhiTexture::R32F;
  rb.pixelSize = {4, 2};
  const float values[8]{0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
  rb.data = QByteArray(reinterpret_cast<const char*>(values), sizeof(values));
  const QImage img = Gfx::previewImage(rb);
  REQUIRE(img.size() == QSize(4, 2));
  CHECK(std::abs(img.pixelColor(1, 1).red() - 128) <= 1);

  // A NaN or an infinity does not take the range away from the rest
  const float mixed[8]{
      1.f, 3.f, std::numeric_limits<float>::quiet_NaN(),
      std::numeric_limits<float>::infinity(), 1.f, 3.f, 2.f, 2.f};
  rb.data = QByteArray(reinterpret_cast<const char*>(mixed), sizeof(mixed));
  const QImage spread = Gfx::previewImage(rb);
  CHECK(spread.pixelColor(0, 0).red() == 0);
  CHECK(spread.pixelColor(1, 0).red() == 255);
  CHECK(std::abs(spread.pixelColor(2, 1).red() - 128) <= 1);
}

TEST_CASE("the grey of a preview is drawn in the same memory", "[gfx][preview_tap][values]")
{
  QRhiReadbackResult rb;
  rb.format = QRhiTexture::R32F;
  rb.pixelSize = {4, 1};
  const float up[4]{0.f, 1.f, 2.f, 3.f};
  rb.data = QByteArray(reinterpret_cast<const char*>(up), sizeof(up));

  QImage grey;
  const uchar* memory = Gfx::previewImage(rb, grey).constBits();
  const QImage held = Gfx::previewImage(rb, grey);
  CHECK(held.constBits() == memory);
  CHECK(held.pixelColor(0, 0).red() == 0);

  // Not over an image still in use
  const float down[4]{3.f, 2.f, 1.f, 0.f};
  rb.data = QByteArray(reinterpret_cast<const char*>(down), sizeof(down));
  CHECK(Gfx::previewImage(rb, grey).pixelColor(0, 0).red() == 255);
  CHECK(held.pixelColor(0, 0).red() == 0);

  rb.pixelSize = {2, 2};
  CHECK(Gfx::previewImage(rb, grey).size() == QSize(2, 2));
}
