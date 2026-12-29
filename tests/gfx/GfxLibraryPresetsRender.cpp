// Library presets render what they claim to, on every backend.
//
// Drives the shipped presets from the user library through the real chain --
// a scene with a lit quad, ScenePreprocessor, the preset -- and reads pixels
// back:
//  * blinn_phong reads scene_lights in the current RawLight layout: a
//    directional light facing the quad brightens it.
//  * Each shading tier (unlit, blinn_phong, pbr_fast, classic_pbr) draws a
//    textured material's own texture with its array input left unwired, and
//    an untextured one in its base colour.
//  * The lit tiers shade a lit quad instead of drawing it black, and a
//    shadow-casting light with no cascades wired leaves it unshadowed.
//  * A normal map, and classic_pbr's clear coat normal map, are scaled by the
//    material's normal scale.
//  * In the Points Mode each tier draws its vertices point_size pixels wide.
//  * cubemap_orbit.fs shows +Y at the top of the view, as cubemap_view.fs.
//  * The stock compute presets use a workgroup of at most 256 invocations,
//    and Game of Life seeds a board and advances it by exact Conway
//    generations, identically across runs.
//
// The presets come from the library at SCORE_TEST_LIBRARY_ROOT; without it
// the cases skip.
#include "GfxLibraryPresetScene.hpp"

namespace
{
const QString kComputeShaders = QStringLiteral("Presets/Compute Shader");
}

TEST_CASE("blinn_phong is lit by a scene light", "[gfx][presets]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  if(!haveRasterPresets())
    SKIP(noRasterPresets());

  SceneOpts dark;
  SceneOpts lit;
  lit.light = true;
  const auto a = renderScene(api, "blinn_phong.vert", "blinn_phong.frag", dark);
  if(a.skipped)
    SKIP("backend unavailable");
  const auto b = renderScene(api, "blinn_phong.vert", "blinn_phong.frag", lit);
  INFO("unlit " << rgba_string(a.center) << " lit " << rgba_string(b.center));
  REQUIRE(a.err.empty());
  REQUIRE(b.err.empty());
  // No environment, so no ambient without a light. With one, the normalised
  // Lambert lobe: 0.5 base colour / pi x N.L = 1, plus a negligible specular.
  CHECK(a.center[0] < 8);
  CHECK(std::abs(int(b.center[0]) - int(255 * 0.5 / std::numbers::pi)) <= 8);
}

TEST_CASE(
    "Each shading tier draws the material's own colour without a wired array",
    "[gfx][presets]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const std::string tier
      = GENERATE(as<std::string>{}, "unlit", "blinn_phong", "pbr_fast", "classic_pbr");
  CAPTURE(backend_name(api), tier);
  if(!haveRasterPresets())
    SKIP(noRasterPresets());

  SceneOpts textured;
  textured.base = {1.f, 1.f, 1.f, 1.f};
  textured.redTexture = true;
  textured.light = true;
  textured.intensity = 3.f;
  SceneOpts plain = textured;
  plain.base = {0.f, 1.f, 0.f, 1.f};
  plain.redTexture = false;
  const auto t = renderTier(api, tier, textured);
  if(t.skipped)
    SKIP("backend unavailable");
  const auto g = renderTier(api, tier, plain);
  INFO("textured " << rgba_string(t.center) << " plain " << rgba_string(g.center));
  REQUIRE(t.err.empty());
  REQUIRE(g.err.empty());
  // The lit tiers scale the base colour by their diffuse lobe (the scene has
  // no environment, hence no ambient term); unlit ignores the light. Only the
  // hue is asserted, and full coverage.
  CHECK(t.center[0] > 8);
  CHECK(t.center[0] > 3 * std::max<int>(t.center[1], t.center[2]));
  CHECK(t.center[3] == 255);
  CHECK(g.center[1] > 8);
  CHECK(g.center[1] > 3 * std::max<int>(g.center[0], g.center[2]));
  CHECK(g.center[3] == 255);
}

TEST_CASE(
    "The lit tiers shade a lit quad, unshadowed without cascades", "[gfx][presets]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const std::string tier
      = GENERATE(as<std::string>{}, "blinn_phong", "pbr_fast", "classic_pbr");
  CAPTURE(backend_name(api), tier);
  if(!haveRasterPresets())
    SKIP(noRasterPresets());

  SceneOpts lit;
  lit.light = true;
  lit.intensity = 3.f;
  const auto s = renderTier(api, tier, lit);
  if(s.skipped)
    SKIP("backend unavailable");
  const auto f = renderTier(api, "classic_pbr", lit);
  SceneOpts casting = lit;
  casting.castShadow = true;
  const auto c = renderTier(api, tier, casting);
  INFO(
      "lit " << rgba_string(s.center) << " casting, no cascades "
             << rgba_string(c.center) << " classic_pbr " << rgba_string(f.center));
  REQUIRE(s.err.empty());
  REQUIRE(c.err.empty());
  REQUIRE(f.err.empty());
  CHECK(s.center[0] > 100);
  // Same direct lighting, different BRDFs and ambient terms: the tiers agree
  // with classic_pbr to a quarter of the range, not exactly.
  CHECK(std::abs(int(s.center[0]) - int(f.center[0])) < 64);
  // A shadow-casting light with no cascades wired is unshadowed.
  CHECK(std::abs(int(c.center[0]) - int(s.center[0])) <= 2);
}

TEST_CASE(
    "The lit tiers scale a normal map by the material's normal scale",
    "[gfx][presets][material]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const std::string tier
      = GENERATE(as<std::string>{}, "blinn_phong", "pbr_fast", "classic_pbr");
  CAPTURE(backend_name(api), tier);
  if(!haveRasterPresets())
    SKIP(noRasterPresets());

  SceneOpts flat;
  flat.light = true;
  flat.intensity = 3.f;
  SceneOpts full = flat;
  full.normalScale = 1.f;
  SceneOpts none = flat;
  none.normalScale = 0.f;
  const auto f = renderTier(api, tier, flat);
  if(f.skipped)
    SKIP("backend unavailable");
  const auto a = renderTier(api, tier, full);
  const auto z = renderTier(api, tier, none);
  INFO(
      "no map " << rgba_string(f.center) << " scale 1 " << rgba_string(a.center)
                << " scale 0 " << rgba_string(z.center));
  REQUIRE(f.err.empty());
  REQUIRE(a.err.empty());
  REQUIRE(z.err.empty());
  // The light faces the quad: the tilted normal takes N.L from 1 to 0.6, and
  // a scale of 0 flattens it back to the face normal.
  CHECK(int(f.center[0]) - int(a.center[0]) > 20);
  CHECK(std::abs(int(z.center[0]) - int(f.center[0])) <= 2);
}

TEST_CASE(
    "classic_pbr scales the clear coat normal map by its normal scale",
    "[gfx][presets][material]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  if(!haveRasterPresets())
    SKIP(noRasterPresets());

  SceneOpts full;
  full.light = true;
  full.intensity = 3.f;
  full.coatNormalScale = 1.f;
  SceneOpts none = full;
  none.coatNormalScale = 0.f;
  const auto a = renderTier(api, "classic_pbr", full);
  if(a.skipped)
    SKIP("backend unavailable");
  const auto z = renderTier(api, "classic_pbr", none);
  INFO("scale 1 " << rgba_string(a.center) << " scale 0 " << rgba_string(z.center));
  REQUIRE(a.err.empty());
  REQUIRE(z.err.empty());
  // Light and view face the quad: the coat's highlight is at its peak with
  // the coat normal on the face normal, and far off it 53 degrees away.
  CHECK(int(z.center[0]) - int(a.center[0]) > 10);
}

TEST_CASE(
    "Each shading tier draws points of its point_size in the Points Mode",
    "[gfx][presets][points]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  const std::string tier
      = GENERATE(as<std::string>{}, "unlit", "blinn_phong", "pbr_fast", "classic_pbr");
  CAPTURE(backend_name(api), tier);
  if(!haveRasterPresets())
    SKIP(noRasterPresets());

  SceneOpts one;
  one.light = true;
  one.intensity = 3.f;
  one.pointSize = 1.f;
  SceneOpts six = one;
  six.pointSize = 6.f;
  const auto a = renderTier(api, tier, one);
  if(a.skipped)
    SKIP("backend unavailable");
  const auto b = renderTier(api, tier, six);
  INFO("lit pixels: size 1 " << a.lit << ", size 6 " << b.lit);
  REQUIRE(a.err.empty());
  REQUIRE(b.err.empty());
  // The quad's six vertices land on its four corners, inside the frame.
  CHECK(a.lit >= 1);
  CHECK(a.lit <= 4);
  CHECK(b.lit >= 4 * 30);
  CHECK(b.lit <= 4 * 36);
}

namespace
{
struct ViewProbe
{
  bool skipped = false;
  std::string err;
  ReadbackImage img;
};

// A corpus CSF feeding one image into a preset viewer, read back at 64x64.
ViewProbe renderViewer(
    score::gfx::GraphicsApi api, const char* producer, const QString& viewerVs,
    const QString& viewer, const char* inlet,
    std::vector<std::pair<const char*, float>> floats)
{
  ViewProbe out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    if(const char* why = compute_shader_skip_reason(api))
    {
      out.skipped = true;
      out.err = why;
      return;
    }
    GfxPipeline p;
    const int src = p.addCsf(corpus(producer));
    const int view = !viewerVs.isEmpty() ? p.addRaster(viewerVs, viewer)
                     : viewer.endsWith(QStringLiteral(".csf")) ? p.addCsf(viewer)
                                                               : p.addIsf(viewer);
    if(src < 0 || view < 0)
    {
      out.err = "chain build failed: " + p.error();
      return;
    }
    auto* in = imageInputByName(*p.isf(view), inlet);
    if(!in)
    {
      out.err = std::string("no inlet ") + inlet;
      return;
    }
    p.wire(p.imageOut(src, 0), in);
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(view, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    applyZeroDefaults(*p.isf(view));
    for(auto& [name, v] : floats)
      setFloat(*p.isf(view), name, v);
    p.render(3);
    out.img = p.readback(sink);
    if(!out.img.valid())
      out.err = "readback failed";
  });
  return out;
}
}

TEST_CASE(
    "cubemap_orbit.fs shows +Y at the top like cubemap_view.fs",
    "[gfx][presets][cubemap]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const QString orbitFs = preset("cubemap_orbit.fs");
  const QString viewFs = preset("cubemap_view.fs");
  if(orbitFs.isEmpty() || viewFs.isEmpty())
    SKIP(library::skip_reason(kRasterizers + QStringLiteral("cubemap_orbit.fs")));
  // The corpus cube writer paints +Y (0.25, 0.85, 0.25) and -Y
  // (0.85, 0.85, 0.25): red tells the two poles apart. At a 140 degree fov
  // the top and bottom rows look past the horizon into the poles.
  const auto orbit = renderViewer(
      api, "csf-cube-image-write.cs", {}, orbitFs, "skybox", {{"fov", 140.f}});
  if(orbit.skipped)
    SKIP("backend unavailable: " + orbit.err);
  const auto view
      = renderViewer(api, "csf-cube-image-write.cs", {}, viewFs, "skybox", {});
  REQUIRE(orbit.err.empty());
  REQUIRE(view.err.empty());

  const auto oTop = orbit.img.at(kSize / 2, 1);
  const auto oBot = orbit.img.at(kSize / 2, kSize - 2);
  const auto vTop = view.img.at(kSize / 2, 1);
  const auto vBot = view.img.at(kSize / 2, kSize - 2);
  INFO(
      "orbit top " << rgba_string(oTop) << " bottom " << rgba_string(oBot)
                   << " | view top " << rgba_string(vTop) << " bottom "
                   << rgba_string(vBot));
  const auto plusY = [](auto c) { return c[1] > 180 && c[0] < 110; };
  const auto minusY = [](auto c) { return c[1] > 180 && c[0] > 180; };
  CHECK(plusY(vTop));
  CHECK(minusY(vBot));
  CHECK(plusY(oTop));
  CHECK(minusY(oBot));
}

TEST_CASE(
    "the stock compute presets fit a 256-invocation workgroup",
    "[gfx][presets][compute]")
{
  const QDir dir(library::find(kComputeShaders));
  const auto files = dir.entryList({QStringLiteral("*.cs")}, QDir::Files);
  if(library::find(kComputeShaders).isEmpty() || files.isEmpty())
    SKIP(library::skip_reason(kComputeShaders));
  struct Sizes
  {
    std::string file, err;
    std::vector<std::array<int, 3>> local;
  };
  std::vector<Sizes> all;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    for(const auto& f : files)
    {
      Sizes s{f.toStdString(), {}, {}};
      const auto built = make_csf_node(dir.filePath(f));
      if(!built.node)
        s.err = built.error.empty() ? "no node" : built.error;
      else
        for(const auto& pass : built.node->descriptor().csf_passes)
          s.local.push_back(pass.local_size);
      all.push_back(std::move(s));
    }
  });
  REQUIRE(all.size() == std::size_t(files.size()));
  for(const auto& s : all)
  {
    CAPTURE(s.file);
    INFO(s.err);
    REQUIRE(s.err.empty());
    REQUIRE(!s.local.empty());
    for(std::size_t i = 0; i < s.local.size(); ++i)
    {
      CAPTURE(i);
      const auto& ls = s.local[i];
      CHECK(ls[0] * ls[1] * ls[2] <= 256);
    }
  }
}

namespace
{

QString computePreset(const char* name)
{
  return library::find(kComputeShaders + QLatin1Char('/') + QLatin1String(name));
}

struct LifeRun
{
  bool skipped = false;
  std::string err;
  std::vector<ReadbackImage> frames;
};

// Frames are pumped by hand so TIME advances one tenth of a second per frame,
// half-way between generation boundaries, at the default Speed of 10
// generations per second. The 256x256 board is drawn
// at Cell Size 4 into a 1024x1024 image, read back at 256x256: one texel per
// cell.
LifeRun runLife(score::gfx::GraphicsApi api, int frames)
{
  LifeRun out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    if(const char* why = compute_shader_skip_reason(api))
    {
      out.skipped = true;
      out.err = why;
      return;
    }
    GfxPipeline p;
    const int life = p.addCsf(computePreset("Game of Life.cs"));
    if(life < 0)
    {
      out.err = "build failed: " + p.error();
      return;
    }
    const int sink = p.addSink({256, 256});
    p.wire(p.imageOut(life, 0), p.sinkInput(sink));
    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    for(int f = 0; f < frames; ++f)
    {
      score::gfx::Timings tk{};
      tk.date = ossia::time_value{
          int64_t((f + 0.5) * (ossia::flicks_per_second<double> / 10.))};
      tk.parent_duration
          = ossia::time_value{int64_t(1000 * ossia::flicks_per_second<double>)};
      score::gfx::Message m;
      m.node_id = p.isf(life)->nodeId;
      m.token = tk;
      p.isf(life)->process(std::move(m));
      p.sink(sink)->render();
      out.frames.push_back(p.readback(sink));
    }
  });
  return out;
}

using Board = std::vector<uint8_t>;

Board board(const ReadbackImage& img)
{
  Board b(256 * 256);
  for(int y = 0; y < 256; ++y)
    for(int x = 0; x < 256; ++x)
      b[y * 256 + x] = img.at(x, y)[0] > 127;
  return b;
}

int alive(const Board& b)
{
  return int(std::count(b.begin(), b.end(), uint8_t(1)));
}

// Conway B3/S23 on the 256x256 torus.
//
// Written without `live ? (c == 2 || c == 3) : (c == 3)`: Apple clang 21
// (clang-2100.1.1.101, arm64) miscompiles that select when it vectorizes the
// x loop, at -O2 and above, and about 1.4% of the cells came out wrong; the
// GPU boards were right (byte-identical to OpenGL's).
Board conway(const Board& b)
{
  Board n(b.size());
  for(int y = 0; y < 256; ++y)
    for(int x = 0; x < 256; ++x)
    {
      int c = 0;
      for(int dy = -1; dy <= 1; ++dy)
        for(int dx = -1; dx <= 1; ++dx)
          if(dx || dy)
            c += b[((y + dy + 256) % 256) * 256 + (x + dx + 256) % 256];
      n[y * 256 + x] = uint8_t(c == 3 || (c == 2 && b[y * 256 + x] != 0));
    }
  return n;
}
}

TEST_CASE(
    "the stock Game of Life preset seeds and steps deterministically",
    "[gfx][presets][compute]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  if(computePreset("Game of Life.cs").isEmpty())
    SKIP(library::skip_reason(kComputeShaders + QStringLiteral("/Game of Life.cs")));
  constexpr int kFrames = 8;
  const auto a = runLife(api, kFrames);
  if(a.skipped)
    SKIP("backend unavailable: " + a.err);
  const auto b = runLife(api, kFrames);
  REQUIRE(a.err.empty());
  REQUIRE(b.err.empty());
  REQUIRE(a.frames.size() == kFrames);
  REQUIRE(b.frames.size() == kFrames);
  for(auto& f : a.frames)
    REQUIRE(f.valid());
  for(auto& f : b.frames)
    REQUIRE(f.valid());

  std::vector<Board> boards;
  std::string counts;
  for(auto& f : a.frames)
  {
    boards.push_back(board(f));
    counts += std::to_string(alive(boards.back())) + " ";
  }
  INFO("alive per frame " << counts);
  // Random seed at density 0.3 over 65536 cells.
  const int seeded = alive(boards.front());
  CHECK(seeded > 15000);
  CHECK(seeded < 25000);
  // Every change of the board is exactly one Conway generation.
  int steps = 0;
  for(std::size_t i = 0; i + 1 < boards.size(); ++i)
  {
    if(boards[i + 1] == boards[i])
      continue;
    CAPTURE(i);
    const Board expected = conway(boards[i]);
    int wrong = 0;
    for(int c = 0; c < 256 * 256; ++c)
      wrong += boards[i + 1][c] != expected[c];
    INFO(wrong << " cells off one generation");
    CHECK(wrong == 0);
    ++steps;
  }
  CHECK(steps >= 2);
  // Two runs from the same seed agree on every generation.
  for(int i = 0; i < kFrames; ++i)
  {
    CAPTURE(i);
    CHECK(board(a.frames[i]) == boards[i]);
    CHECK(board(b.frames[i]) == boards[i]);
  }
}

TEST_CASE("cubemap_array_orbit.frag shows +Y at the top", "[gfx][presets][cubemap]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  if(preset("cubemap_array_orbit.frag").isEmpty())
    SKIP(
        library::skip_reason(kRasterizers + QStringLiteral("cubemap_array_orbit.frag")));

  // At a 140 degree fov the top and bottom rows look past the horizon into
  // the poles; the faces are flat tints, so only the direction matters.
  const auto r = renderViewer(
      api, "preset-cube-array-faces.cs", preset("cubemap_array_orbit.vert"),
      preset("cubemap_array_orbit.frag"), "cube_array",
      {{"fov", 140.f}, {"gamma", 1.f}});
  if(r.skipped)
    SKIP("backend unavailable: " + r.err);
  INFO(r.err);
  REQUIRE(r.err.empty());
  const auto top = r.img.at(kSize / 2, 1);
  const auto bottom = r.img.at(kSize / 2, kSize - 2);
  INFO("top " << rgba_string(top) << " bottom " << rgba_string(bottom));
  CHECK((top[1] > 180 && top[0] < 110));
  CHECK((bottom[1] > 180 && bottom[0] > 180));
}

TEST_CASE(
    "probe_voxel_orbit_view.csf shows +Y at the top and +X on the right",
    "[gfx][presets][voxel]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  CAPTURE(backend_name(api));
  const QString viewerRel
      = QStringLiteral("presets/lighting/probe_voxel_orbit_view.csf");
  const QString viewer = library::find(viewerRel);
  if(viewer.isEmpty())
    SKIP(library::skip_reason(viewerRel));

  // Yaw pi/2, pitch 0: the camera sits on +Z looking down -Z, so +X is on the
  // right. The grid is red above y = 0.15, green at x > 0.15 below it and
  // blue at x < -0.15 below it.
  const auto r = renderViewer(
      api, "preset-voxel-markers.cs", {}, viewer, "voxel_grid",
      {{"yaw", 1.5707963f}, {"pitch", 0.f}});
  if(r.skipped)
    SKIP("backend unavailable: " + r.err);
  INFO(r.err);
  REQUIRE(r.err.empty());
  const auto top = r.img.at(kSize / 2, 24);
  const auto right = r.img.at(37, kSize / 2);
  const auto left = r.img.at(26, kSize / 2);
  const auto bottom = r.img.at(kSize / 2, 40);
  INFO(
      "top " << rgba_string(top) << " right " << rgba_string(right) << " left "
             << rgba_string(left) << " bottom " << rgba_string(bottom));
  const auto dominant = [](auto c, int ch) {
    return c[ch] > 60 && c[ch] > 2 * c[(ch + 1) % 3] && c[ch] > 2 * c[(ch + 2) % 3];
  };
  CHECK(dominant(top, 0));
  CHECK(dominant(right, 1));
  CHECK(dominant(left, 2));
  CHECK(!dominant(bottom, 0));
}
