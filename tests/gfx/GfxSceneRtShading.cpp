// What a hit shader knows of the surface it hit: interpolated normal, texture
// coordinates and the material's base colour (factor and texture), through
// the helpers "SCENE_GEOMETRY": true generates and the material texture arrays
// the Scene Preprocessor publishes (`materialArray<k>`, bound as an array of
// textures and a sampler).
//
// The same scene is drawn twice: ray traced by rts-shade.rt, and rasterized by
// the corpus shader rr-scene-attributes, which reads the same data the way a
// rasterizer does (vertex inputs, per_draws' matrices, implicit derivatives).
// The two pictures are compared pixel by pixel inside the surfaces, within
// kTolerance; a few values are also compared with what the scene says they
// are. Then with the library's classic_pbr preset, when a library is given.
#include "GfxSceneRt.hpp"
#include "GfxUserLibrary.hpp"

#include <ossia/detail/flat_map.hpp>

#include <catch2/catch_test_macros.hpp>

using namespace score::test::gfx;
using namespace score::test::gfx::srt;
using NodeStats = score::gfx::RenderedRawRaytracePipelineNode::Stats;

namespace
{
constexpr int W = 128;
constexpr int H = 128;
// Per channel, of 255. The two renderers interpolate the same attributes at
// the same points of the same triangles, and sample the same texels away
// from the borders between two colours of a texture.
constexpr int kTolerance = 3;

bool vulkanRun()
{
  const auto backends = platform_backends();
  return std::find(backends.begin(), backends.end(), score::gfx::Vulkan) != backends.end();
}

// Four blocks: red and green above blue and white.
QImage blocks()
{
  QImage img(64, 64, QImage::Format_RGBA8888);
  for(int y = 0; y < 64; y++)
    for(int x = 0; x < 64; x++)
      img.setPixelColor(
          x, y,
          y < 32 ? (x < 32 ? QColor(255, 0, 0) : QColor(0, 255, 0))
                 : (x < 32 ? QColor(0, 0, 255) : QColor(255, 255, 255)));
  return img;
}

QImage plain(QColor c)
{
  QImage img(16, 16, QImage::Format_RGBA8888);
  img.fill(c);
  return img;
}

struct World
{
  std::shared_ptr<ossia::material_component> textured = makeMaterial(0x54AD01);
  std::shared_ptr<ossia::material_component> flat = makeMaterial(0x54AD02);
  std::shared_ptr<ossia::material_component> cyan = makeMaterial(0x54AD03);
  ossia::mesh_component_ptr square, squareFlat, tri;

  World()
  {
    // A square whose normals lean outwards at its corners, so that the
    // interpolated normal changes across it.
    MeshData sq = quad(0.6f, 0.6f);
    sq.normals.clear();
    for(const auto& [sx, sy] :
        {std::pair{-1.f, -1.f}, std::pair{1.f, -1.f}, std::pair{1.f, 1.f},
         std::pair{-1.f, 1.f}})
    {
      const float len = std::sqrt(0.25f + 0.25f + 1.f);
      sq.normals.insert(sq.normals.end(), {sx * 0.5f / len, sy * 0.5f / len, 1.f / len});
    }
    // A triangle without normals: the stream holds zeros for it.
    MeshData t = triangle(0.5f);
    t.normals.clear();

    textured->base_color_factor[0] = 0.8f;
    textured->base_color_factor[1] = 0.4f;
    textured->base_color_factor[2] = 0.2f;
    textured->base_color_texture.source = scene::png_source(blocks());
    flat->base_color_factor[0] = 0.2f;
    flat->base_color_factor[1] = 0.9f;
    flat->base_color_factor[2] = 0.5f;
    cyan->base_color_texture.source = scene::png_source(plain(QColor(0, 255, 255)));
    // For the library preset: the colour itself, no lighting.
    for(auto* m : {textured.get(), flat.get(), cyan.get()})
      m->unlit = true;

    square = makeMesh(sq, 0x54AD11, textured);
    squareFlat = makeMesh(sq, 0x54AD11, flat);
    tri = makeMesh(t, 0x54AD12, cyan);
  }

  std::vector<ossia::material_component_ptr> materials() const
  {
    return {textured, flat, cyan};
  }

  // Draw 0: the textured square at (-1, 0.9).
  // Draw 1: the square again, half as wide and turned a quarter turn about z,
  //         at (1, 0.9): it covers x in [0.4, 1.6], y in [0.6, 1.2].
  // Draw 2: the triangle at (0, -1).
  // Draw 3, in the second scene: the square at (0, 0.1), half its size.
  std::shared_ptr<ossia::scene_state> scene(bool fourth, int64_t version) const
  {
    const float h = std::sqrt(0.5f);
    std::vector<Placement> pl{
        {square, {-1.f, 0.9f, 0.f}},
        {squareFlat, {1.f, 0.9f, 0.f}, {0.5f, 1.f, 1.f}, {0.f, 0.f, h, h}},
        {tri, {0.f, -1.f, 0.f}}};
    if(fourth)
      pl.push_back({squareFlat, {0.f, 0.1f, 0.f}, {0.5f, 0.5f, 1.f}});
    return makeScene(pl, materials(), version);
  }
};

// Points of the plane z = 0 well inside a draw.
struct Sample
{
  int draw;
  double x, y;
  // On a border between two blocks of the texture: left out of the base
  // colour comparison.
  bool textureBorder{};
};
const Sample kSamples[] = {
    {0, -1.3, 0.6},  {0, -0.7, 0.6},  {0, -0.7, 1.2},  {0, -1.3, 1.2},  {0, -1.15, 1.05},
    {0, -1., 0.9, true}, {0, -1.4, 0.9, true}, {0, -1., 0.5, true},
    {1, 1., 0.9},    {1, 1.3, 0.75},  {1, 0.7, 1.05},  {1, 1.45, 1.1},  {1, 0.55, 0.7},
    {2, 0., -1.1},   {2, -0.15, -1.3}, {2, 0.15, -1.3}, {2, 0., -0.8},
};

struct Pictures
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  std::string refusal;
  ossia::flat_map<int, ReadbackImage> img; // by `what`
  // The scene with a fourth draw, ray traced only.
  ossia::flat_map<int, ReadbackImage> grown;
  NodeStats node;
  std::vector<std::string> validation;
};

// scene -> preprocessor -> the ray tracing shader or the raster one -> sink.
Pictures render(bool traced, QString vs = {}, QString fs = {}, bool library = false)
{
  Pictures out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    const Capturing<MessageCapture> capture;
    std::optional<library::RootGuard> root;
    if(library)
      root.emplace(ctx);
    GfxPipeline p;
    const World world;
    auto scene = std::make_unique<scene::StaticSceneNode>(world.scene(false, 1));
    auto* sceneNode = scene.get();
    const int sceneIdx = p.addNode(std::move(scene));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int node = traced ? p.addRaytrace(fixture("rts-shade.rt")) : p.addRaster(vs, fs);
    if(sceneIdx < 0 || flat < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(sceneIdx, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(node, 0));
    const int sink = p.addSink({W, H});
    p.wire(p.imageOut(node, 0), p.sinkInput(sink));
    if(!p.error().empty())
    {
      out.err = p.error();
      return;
    }
    if(!p.create(score::gfx::Vulkan))
    {
      out.skipped = p.skipped();
      out.skipReason = p.skipReason();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    if(traced)
      if(const auto why = rtUnavailable(p); !why.empty())
      {
        out.skipped = true;
        out.skipReason = why;
        return;
      }

    auto& isf = *p.isf(node);
    const int whats = library ? 1 : (traced ? 4 : 3);
    // `what` is the shader's only control, hence the node's last: a raw
    // raster node has controls of its own before the shader's (Mode, and its
    // blending).
    int whatPort = -1;
    for(int k = 0, port = 0; (port = nth_control_input(isf, k)) >= 0; ++k)
      whatPort = port;
    for(int what = 0; what < whats; what++)
    {
      if(!library)
        setControl(isf, whatPort, ossia::value{what});
      p.render(what == 0 ? 5 : 2);
      out.img[what] = p.readback(sink);
      dump(
          out.img[what], std::string{library ? "library" : (traced ? "traced" : "raster")}
                             + "-" + std::to_string(what));
    }
    if(traced)
    {
      // One more draw: the per-draw table and per_draws grow.
      sceneNode->state = world.scene(true, 2);
      for(int what : {0, 2})
      {
        setControl(isf, whatPort, ossia::value{what});
        p.render(3);
        out.grown[what] = p.readback(sink);
      }
      out.node = rtStats(isf);
      out.refusal = out.node.refusal;
    }
  });
  out.validation = MessageCapture::validationMessages();
  return out;
}

const Pictures& traced()
{
  static const Pictures out = render(true);
  return out;
}

const Pictures& rasterized()
{
  static const Pictures out
      = render(false, corpus("rr-scene-attributes.vs"), corpus("rr-scene-attributes.fs"));
  return out;
}

const Pictures& usable(const Pictures& out)
{
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
  INFO("refusal: " << out.refusal);
  REQUIRE(out.refusal.empty());
  return out;
}

const ReadbackImage& picture(const ossia::flat_map<int, ReadbackImage>& of, int what)
{
  const auto it = of.find(what);
  REQUIRE(it != of.end());
  REQUIRE(it->second.valid());
  REQUIRE(it->second.width == W);
  REQUIRE(it->second.height == H);
  return it->second;
}

void requireVulkan()
{
  if(!vulkanRun())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
}

// Where a value changes across a surface (texture coordinates: 212 per unit
// of length for the square; a pixel is 0.032 units wide, and the one a point
// falls in has its centre up to half of that away), the tolerance of a
// comparison with a number computed for the point itself is wider.
constexpr int kGradientTolerance = 6;

void expect(const ReadbackImage& img, double x, double y, const RGBA& colour, int tol = kTolerance)
{
  const RGBA got = at(img, x, y);
  INFO("at (" << x << ", " << y << "): got " << str(got) << ", expected " << str(colour));
  CHECK(close(got, colour, tol));
}

int difference(const RGBA& a, const RGBA& b)
{
  int d = 0;
  for(int i = 0; i < 3; i++)
    d = std::max(d, std::abs(a[i] - b[i]));
  return d;
}

// The two pictures at the sample points, and over the whole picture: how
// many pixels differ by more than the tolerance (edges of the surfaces, and
// of the texture's blocks).
void compare(const ReadbackImage& rt, const ReadbackImage& raster, bool baseColour)
{
  for(const Sample& s : kSamples)
  {
    if(baseColour && s.textureBorder)
      continue;
    const RGBA a = at(rt, s.x, s.y);
    const RGBA b = at(raster, s.x, s.y);
    INFO("draw " << s.draw << " at (" << s.x << ", " << s.y << "): ray traced " << str(a)
                 << ", rasterized " << str(b));
    CHECK(difference(a, b) <= kTolerance);
    // And it is a surface, in both.
    CHECK_FALSE(close(a, kMiss));
  }

  // Where nothing is, the ray tracer shows its miss colour and the
  // rasterizer its clear colour: a pixel is compared when either drew a
  // surface there.
  const RGBA cleared = pixel(raster, 0, 0);
  int differing = 0, surface = 0;
  for(int y = 0; y < H; y++)
    for(int x = 0; x < W; x++)
    {
      const RGBA a = pixel(rt, x, y);
      const RGBA b = pixel(raster, x, y);
      const bool traced = !close(a, kMiss);
      const bool drawn = b != cleared;
      if(traced)
        surface++;
      if((traced || drawn) && (traced != drawn || difference(a, b) > kTolerance))
        differing++;
    }
  INFO(differing << " of the " << surface << " pixels on a surface differ by more than "
                 << kTolerance);
  if(qEnvironmentVariableIsSet("SCORE_RTS_DUMP"))
    WARN(differing << " of " << surface << " surface pixels differ by more than "
                   << kTolerance << (baseColour ? " (base colour)" : " (other)"));
  CHECK(surface > 2000);
  // The outlines of three surfaces and the cross inside one of them.
  CHECK(differing < surface * 8 / 100);
}
}

TEST_CASE(
    "hit shader: texture coordinates, as a rasterizer interpolates them",
    "[gfx][rt][scene][shading][vulkan]")
{
  requireVulkan();
  const Pictures& rt = usable(traced());
  const Pictures& ras = usable(rasterized());
  const auto& img = picture(rt.img, 2);
  compare(img, picture(ras.img, 2), false);

  // Draw 0: u follows x and v follows y over the square of side 1.2.
  expect(img, -1., 0.9, {128, 128, 0, 255}, kGradientTolerance);
  expect(img, -1.3, 0.6, {64, 64, 0, 255}, kGradientTolerance);
  expect(img, -0.7, 0.6, {191, 64, 0, 255}, kGradientTolerance);
  expect(img, -0.7, 1.2, {191, 191, 0, 255}, kGradientTolerance);
  expect(img, -1.3, 1.2, {64, 191, 0, 255}, kGradientTolerance);
  // Draw 1, a quarter turn: u follows y, v follows -x. World (1.3, 0.75) is
  // the square's own (-0.3, -0.3).
  expect(img, 1., 0.9, {128, 128, 0, 255}, kGradientTolerance);
  expect(img, 1.3, 0.75, {64, 64, 0, 255}, kGradientTolerance);
  // Draw 2: the triangle's own coordinates, (0.5, 0.875) at its apex.
  expect(img, 0., -1.5 + 1. / 3., {128, 96, 0, 255}, kGradientTolerance);
  expect(img, 0., 0., kMiss);
}

TEST_CASE(
    "hit shader: the interpolated normal, in world space",
    "[gfx][rt][scene][shading][vulkan]")
{
  requireVulkan();
  const Pictures& rt = usable(traced());
  const Pictures& ras = usable(rasterized());
  const auto& img = picture(rt.img, 1);

  // Against the rasterizer, where the mesh has normals: the triangle has
  // none, and the rasterizer normalizes a zero vector there.
  const auto& ref = picture(ras.img, 1);
  for(const Sample& s : kSamples)
  {
    if(s.draw == 2)
      continue;
    const RGBA a = at(img, s.x, s.y);
    const RGBA b = at(ref, s.x, s.y);
    INFO("draw " << s.draw << " at (" << s.x << ", " << s.y << "): ray traced " << str(a)
                 << ", rasterized " << str(b));
    CHECK(difference(a, b) <= kTolerance);
  }

  // Draw 0. At the centre the corner normals cancel: +z. At (-0.3, -0.3) of
  // the square, a quarter of the way from corner 0 to corner 2:
  // normalize(0.75 n0 + 0.25 n2) = (-0.2357, -0.2357, 0.9428).
  expect(img, -1., 0.9, {128, 128, 255, 255}, kGradientTolerance);
  expect(img, -1.3, 0.6, {97, 97, 248, 255}, kGradientTolerance);
  expect(img, -0.7, 1.2, {158, 158, 248, 255}, kGradientTolerance);
  // Draw 1: scaled by (0.5, 1, 1) then turned a quarter turn. The normal
  // goes through the inverse transpose: (-0.204, -0.204, 0.816) becomes
  // (-0.408, -0.204, 0.816), turned to (0.204, -0.408, 0.816), normalized to
  // (0.218, -0.436, 0.873). A shader that used the model matrix instead would
  // show (0.469, -0.235, 0.851) = (187, 98, 236).
  expect(img, 1., 0.9, {128, 128, 255, 255}, kGradientTolerance);
  expect(img, 1.3, 0.75, {155, 72, 239, 255}, kGradientTolerance);
  // Draw 2: no normals in the mesh; the helper falls back on the geometric
  // normal, +z for a triangle facing the camera.
  expect(img, 0., -1.1, {128, 128, 255, 255}, kGradientTolerance);
  expect(img, -0.15, -1.3, {128, 128, 255, 255}, kGradientTolerance);
}

TEST_CASE(
    "hit shader: the material's base colour, factor and texture",
    "[gfx][rt][scene][shading][vulkan]")
{
  requireVulkan();
  const Pictures& rt = usable(traced());
  const Pictures& ras = usable(rasterized());
  const auto& img = picture(rt.img, 0);
  compare(img, picture(ras.img, 0), true);

  // Draw 1: the factor alone, (0.2, 0.9, 0.5).
  expect(img, 1., 0.9, {51, 230, 128, 255});
  expect(img, 1.3, 0.75, {51, 230, 128, 255});
  // Draw 2: a texture alone, cyan.
  expect(img, 0., -1.1, {0, 255, 255, 255});
  // Draw 0: the four blocks of its texture (red, green, blue, white) times
  // the factor (0.8, 0.4, 0.2): each of the four colours in one quarter.
  const RGBA quarters[] = {
      at(img, -1.3, 0.6), at(img, -0.7, 0.6), at(img, -0.7, 1.2), at(img, -1.3, 1.2)};
  for(const RGBA& expected :
      {RGBA{204, 0, 0, 255}, RGBA{0, 102, 0, 255}, RGBA{0, 0, 51, 255},
       RGBA{204, 102, 51, 255}})
  {
    int found = 0;
    for(const RGBA& q : quarters)
      found += close(q, expected, kTolerance);
    INFO("block " << str(expected) << " among " << str(quarters[0]) << " "
                  << str(quarters[1]) << " " << str(quarters[2]) << " "
                  << str(quarters[3]));
    CHECK(found == 1);
  }
  // Texture rows go down the image and v goes up the square... or not: what
  // matters is that the rasterizer agrees, which compare() checked. The red
  // block is where (u, v) is (0.25, 0.25), the image's top left.
  expect(img, -1.3, 0.6, {204, 0, 0, 255});
}

TEST_CASE(
    "hit shader: geometric normal and facing", "[gfx][rt][scene][shading][vulkan]")
{
  requireVulkan();
  const Pictures& rt = usable(traced());
  const auto& img = picture(rt.img, 3);
  // Every surface faces the camera: +z, front.
  for(const Sample& s : kSamples)
  {
    INFO("draw " << s.draw);
    expect(img, s.x, s.y, {128, 128, 255, 255});
  }
}

TEST_CASE(
    "hit shader: a scene that gains a draw", "[gfx][rt][scene][shading][vulkan]")
{
  requireVulkan();
  const Pictures& rt = usable(traced());
  // The fourth draw, the flat square at half its size around (0, 0.1): its
  // texture coordinates change twice as fast across the picture.
  const auto& uv = picture(rt.grown, 2);
  expect(uv, 0., 0.1, {128, 128, 0, 255}, 2 * kGradientTolerance);
  expect(uv, -0.15, -0.05, {64, 64, 0, 255}, 2 * kGradientTolerance);
  expect(uv, 0.15, 0.25, {191, 191, 0, 255}, 2 * kGradientTolerance);
  expect(uv, -1., 0.9, {128, 128, 0, 255}, kGradientTolerance);
  const auto& colour = picture(rt.grown, 0);
  expect(colour, 0., 0.1, {51, 230, 128, 255});
  expect(colour, 1., 0.9, {51, 230, 128, 255});
  expect(colour, 0., -1.1, {0, 255, 255, 255});
  expect(colour, -1.3, 0.6, {204, 0, 0, 255});
  expect(colour, 0.5, 0.1, kMiss);

  CHECK(rt.node.publishedStructures == 1);
  CHECK(rt.node.skippedTraces == 0);
}

TEST_CASE(
    "hit shader: no validation message", "[gfx][rt][scene][shading][vulkan]")
{
  requireVulkan();
  const Pictures& rt = usable(traced());
  requireValidationLayer();
  for(const auto& m : rt.validation)
    UNSCOPED_INFO(m);
  CHECK(rt.validation.empty());
}

TEST_CASE(
    "hit shader: the base colour the library's classic_pbr preset draws",
    "[gfx][rt][scene][shading][library][vulkan]")
{
  requireVulkan();
  const QString frag = QStringLiteral("presets/rasterizers/classic_pbr.frag");
  if(library::root().isEmpty() || library::find(frag).isEmpty())
    SKIP(library::skip_reason(frag));
  const Pictures& rt = usable(traced());
  const QString fs = library::find(frag);
  static const Pictures preset
      = render(false, fs.chopped(4) + QStringLiteral("vert"), fs, true);
  const Pictures& ras = usable(preset);
  const auto& a = picture(rt.img, 0);
  const auto& b = picture(ras.img, 0);
  // Unlit materials: the preset writes the base colour. Its output goes
  // through its own tone mapping and encoding, hence a wider tolerance than
  // against the reference shader.
  for(const Sample& s : kSamples)
  {
    if(s.textureBorder)
      continue;
    const RGBA x = at(a, s.x, s.y);
    const RGBA y = at(b, s.x, s.y);
    INFO("draw " << s.draw << " at (" << s.x << ", " << s.y << "): ray traced " << str(x)
                 << ", classic_pbr " << str(y));
    CHECK(difference(x, y) <= 8);
  }
}
