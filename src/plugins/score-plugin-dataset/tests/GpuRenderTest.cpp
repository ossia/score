// The GPU node of a Dataset in a render graph, on every RHI backend there is:
// - what a consumer reads of its buffer and its geometry, byte for byte, read
//   back from the GPU; each payload uploaded once, the playhead moving only
//   the range drawn or, for a buffer window, uploading the rows of the window;
// - a cloud of coloured points drawn by a raster pipeline: the pixels at the
//   projected positions have the colours of the rows, and a trail draws the
//   rows played only.
//
// With DATASET_SCREEN_DIR set, the drawn images are saved there as PNG.

#include <score_test/Gfx.hpp>
#include <score_test/GfxBufferSink.hpp>

#include <QDir>
#include <QImage>

#include <Dataset/GpuNode.hpp>
#include <Dataset/GpuOutputs.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <climits>
#include <cmath>
#include <cstring>
#include <numbers>

using namespace score::test::gfx;
using namespace Dataset;

namespace
{
//! Rows of x y z r g b
TablePtr cloud(const std::vector<std::array<float, 6>>& rows)
{
  TableBuilder b{6};
  const char* names[]{"x", "y", "z", "r", "g", "b"};
  for(int c = 0; c < 6; c++)
    b.setName(c, names[c]);
  int64_t t = 0;
  for(const auto& row : rows)
  {
    b.time(t);
    t += 10'000'000;
    for(int c = 0; c < 6; c++)
      b.number(c, row[c], false);
    b.endRow();
  }
  return b.finalize();
}

GpuPayloadPtr payloadOf(const Table& t, const GpuOutputs& outputs, uint64_t version)
{
  const auto rows = PackRows::of(t);
  std::vector<ResolvedOutput> resolved;
  for(const auto& o : outputs)
    resolved.push_back(resolveOutput(o, rows));
  auto p = packPayload(rows, {0, t.rows}, resolved);
  p.version = version;
  // A serial per pack, as the feeder gives them
  static uint64_t serial = 0;
  for(auto& o : p.outputs)
    if(o)
      const_cast<PackedOutput&>(*o).serial = ++serial;
  return std::make_shared<const GpuPayload>(std::move(p));
}

GpuSource column(std::string name)
{
  return {GpuSource::Column, std::move(name), -1, 0, 0.f};
}

//! A buffer of x y z as one field, packed tight: 12 bytes a row
GpuOutput xyzBuffer()
{
  GpuOutput o;
  o.kind = GpuOutputKind::Buffer;
  o.key = 0;
  o.name = "Buffer";
  o.packing = GpuPacking::Tight;
  o.fields.push_back({"xyz", GpuSemantic::Custom, {column("x"), column("y"), column("z")},
                      GpuScalar::F32, 0});
  return o;
}

//! Points at x y z, coloured r g b when asked; the colour in a binding of
//! its own when planar
GpuOutput points(bool colour, bool planar = false)
{
  GpuOutput o;
  o.kind = GpuOutputKind::Geometry;
  o.key = 1;
  o.name = "Geometry";
  o.packing = GpuPacking::Tight;
  o.fields.push_back({"", GpuSemantic::Position, {column("x"), column("y"), column("z")},
                      GpuScalar::F32, 0});
  if(colour)
    o.fields.push_back({"", GpuSemantic::Color, {column("r"), column("g"), column("b")},
                        GpuScalar::F32, planar ? 1 : 0});
  return o;
}

std::vector<float> floats(const QByteArray& b, std::size_t n = SIZE_MAX)
{
  std::vector<float> v(std::min(n, std::size_t(b.size()) / 4));
  std::memcpy(v.data(), b.constData(), v.size() * 4);
  return v;
}

void save(const ReadbackImage& img, const QString& name)
{
  const QByteArray dir = qgetenv("DATASET_SCREEN_DIR");
  if(dir.isEmpty() || !img.valid())
    return;
  QDir{}.mkpath(QString::fromUtf8(dir));
  QImage im(
      reinterpret_cast<const uchar*>(img.bytes.constData()), img.width, img.height,
      img.width * 4, QImage::Format_RGBA8888);
  im.copy().save(QString::fromUtf8(dir) + "/" + name + ".png");
}

//! The colour within 2 pixels of (x, y) closest to @p want
std::array<uint8_t, 4> near(const ReadbackImage& img, int x, int y, std::array<uint8_t, 4> want)
{
  std::array<uint8_t, 4> best{};
  int bestd = INT_MAX;
  for(int dy = -2; dy <= 2; dy++)
    for(int dx = -2; dx <= 2; dx++)
    {
      const int px = std::clamp(x + dx, 0, img.width - 1);
      const int py = std::clamp(y + dy, 0, img.height - 1);
      const auto c = img.at(px, py);
      int d = 0;
      for(int k = 0; k < 3; k++)
        d += std::abs(int(c[k]) - int(want[k]));
      if(d < bestd)
      {
        bestd = d;
        best = c;
      }
    }
  return best;
}

int lit(const ReadbackImage& img)
{
  int n = 0;
  for(int y = 0; y < img.height; y++)
    for(int x = 0; x < img.width; x++)
    {
      const auto c = img.at(x, y);
      n += (int(c[0]) + c[1] + c[2]) > 30;
    }
  return n;
}

struct Frame
{
  QByteArray storage;
  int vertices{-1};
  QByteArray position;
  int64_t bufferUploads{}, windowUploads{}, geometryUploads{}, ranges{};
};
}

TEST_CASE("Dataset GPU node: what its consumers read back", "[dataset][gpu][gfx]")
{
  const auto backend = GENERATE(from_range(platform_backends()));
  std::string skip, error, backendName;
  std::vector<Frame> frames;

  // x = 1..8, y = 10 + x, z = 20 + x
  std::vector<std::array<float, 6>> rows;
  for(int r = 0; r < 8; r++)
    rows.push_back({float(r + 1), float(11 + r), float(21 + r), 0.f, 0.f, 0.f});
  const auto t1 = cloud(rows);
  for(auto& r : rows)
    r[0] += 100.f;
  const auto t2 = cloud(rows);

  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    GfxPipeline p;
    auto feed = std::make_shared<GpuFeed>();
    const int gi = p.addNode(std::make_unique<GpuNode>(
        feed, std::vector{GpuOutputKind::Buffer, GpuOutputKind::Geometry}));
    auto* node = static_cast<GpuNode*>(p.node(gi));
    auto sink = attach_buffer_sink(p);
    if(!sink.node)
    {
      error = "no sink";
      return;
    }
    p.wire(node->output[0], sink.node->input[0]);
    p.wire(node->output[1], sink.node->input[0]);
    sink.node->setSize({16, 16});
    if(!p.create(backend))
    {
      skip = p.skipReason();
      error = p.error();
      return;
    }
    auto state = sink.node->renderState();
    if(!state || !state->rhi)
    {
      skip = "no render state";
      return;
    }
    backendName = state->rhi->backendName();
    if(!state->rhi->isFeatureSupported(QRhi::ReadBackNonUniformBuffer))
    {
      skip = "no readback of static buffers";
      return;
    }

    const auto frame = [&] {
      node->update();
      render_with_buffer_sink(p, *sink.node, 1);
      Frame f;
      const auto& h = *sink.node->harvest;
      for(const auto& s : h.storage)
        f.storage = s.rb.data;
      if(!h.meshes.empty())
      {
        f.vertices = h.meshes[0].vertices;
        for(const auto& a : h.meshes[0].attributes)
          if(a.name == "position")
            f.position = a.rb.data;
      }
      f.bufferUploads = feed->bufferUploads;
      f.windowUploads = feed->bufferWindowUploads;
      f.geometryUploads = feed->geometryUploads;
      f.ranges = feed->geometryRanges;
      frames.push_back(std::move(f));
    };

    auto b = xyzBuffer();
    auto g = points(false);
    g.extent = GpuExtent::Trail;
    g.windowRows = 0;
    feed->publish(payloadOf(*t1, {b, g}, 1));
    // 0, 1, 2: nothing played yet
    frame();
    frame();
    frame();
    // 3, 4: rows played
    feed->playhead = 2;
    frame();
    feed->playhead = 7;
    frame();
    // 5: another table
    feed->publish(payloadOf(*t2, {b, g}, 2));
    frame();
    // 6, 7, 8, 9: a window of 3 rows of the buffer
    b.extent = GpuExtent::Window;
    b.windowRows = 3;
    feed->publish(payloadOf(*t2, {b, g}, 3));
    feed->playhead = 5;
    frame();
    frame();
    feed->playhead = 6;
    frame();
    feed->playhead = 7;
    frame();
  });

  if(!skip.empty())
    SKIP(backendName << ": " << skip);
  REQUIRE(error.empty());
  REQUIRE(frames.size() == 10);
  INFO(backendName);

  // The buffer: the columns of the rows, as packed
  REQUIRE(frames[0].storage.size() == 8 * 3 * 4);
  CHECK(floats(frames[0].storage)[0] == 1.f);
  CHECK(floats(frames[0].storage)[1] == 11.f);
  CHECK(floats(frames[0].storage)[23] == 28.f);

  // Nothing played: no vertex of the trail
  CHECK(frames[0].vertices == 0);
  CHECK(frames[2].vertices == 0);
  // Rows 0 to 2, then all
  CHECK(frames[3].vertices == 3);
  CHECK(frames[4].vertices == 8);
  // The vertices are read from row 0 of the buffer uploaded
  REQUIRE(frames[4].position.size() >= 8 * 12);
  CHECK(floats(frames[4].position, 3) == std::vector<float>{1.f, 11.f, 21.f});

  // Uploaded once; playing only moved the range drawn
  CHECK(frames[0].bufferUploads == 1);
  CHECK(frames[0].geometryUploads == 1);
  CHECK(frames[4].bufferUploads == 1);
  CHECK(frames[4].geometryUploads == 1);
  CHECK(frames[2].ranges == frames[0].ranges);
  CHECK(frames[4].ranges == frames[0].ranges + 2);

  // Another table: one upload each, the trail kept
  CHECK(frames[5].bufferUploads == 2);
  CHECK(frames[5].geometryUploads == 2);
  CHECK(floats(frames[5].storage)[0] == 101.f);
  CHECK(frames[5].vertices == 8);
  CHECK(floats(frames[5].position, 1)[0] == 101.f);

  // The buffer as a window of 3 rows around row 5: rows 4 to 6, uploaded when
  // it moves only; the geometry of the new payload, once
  REQUIRE(frames[6].storage.size() == 3 * 3 * 4);
  CHECK(floats(frames[6].storage)[0] == 105.f);
  CHECK(frames[6].windowUploads == 1);
  CHECK(frames[7].windowUploads == 1);
  CHECK(frames[6].geometryUploads == 3);
  CHECK(floats(frames[8].storage)[0] == 106.f);
  CHECK(frames[8].windowUploads == 2);
  // At the end the window stops at the last row: rows 5 to 7 still, not
  // uploaded again
  CHECK(floats(frames[9].storage)[0] == 106.f);
  CHECK(floats(frames[9].storage)[3] == 107.f);
  CHECK(frames[9].windowUploads == 2);
  CHECK(frames[9].bufferUploads == 2);
}

TEST_CASE("Dataset GPU node: a cloud of coloured points drawn", "[dataset][gpu][gfx]")
{
  const auto backend = GENERATE(from_range(platform_backends()));
  std::string skip, error, backendName;
  ReadbackImage all, planar, trail, spiral;

  // Four points in clip space, each its colour
  const auto t = cloud({
      {-0.5f, 0.5f, 0.5f, 1.f, 0.f, 0.f},
      {0.5f, 0.5f, 0.5f, 0.f, 1.f, 0.f},
      {-0.5f, -0.5f, 0.5f, 0.f, 0.f, 1.f},
      {0.5f, -0.5f, 0.5f, 1.f, 1.f, 1.f},
  });
  std::vector<std::array<float, 6>> spiralRows;
  for(int i = 0; i < 2000; i++)
  {
    const float u = float(i) / 2000.f;
    const float a = u * 12.f * std::numbers::pi_v<float>;
    spiralRows.push_back(
        {0.9f * u * std::cos(a), 0.9f * u * std::sin(a), 0.5f, u, 1.f - u,
         0.5f + 0.5f * std::sin(a)});
  }
  const auto s = cloud(spiralRows);

  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    const QString corpus = QStringLiteral(DATASET_GPU_SHADERS);
    const auto draw = [&](const Table& table, GpuExtent extent, int64_t playhead,
                          QSize size, ReadbackImage& out, bool planes = false) {
      GfxPipeline p;
      auto feed = std::make_shared<GpuFeed>();
      const int gi = p.addNode(
          std::make_unique<GpuNode>(feed, std::vector{GpuOutputKind::Geometry}));
      auto* node = static_cast<GpuNode*>(p.node(gi));
      const int raster = p.addRaster(corpus + "/points.vs", corpus + "/points.fs");
      if(raster < 0)
      {
        error = p.error();
        return false;
      }
      p.wire(node->output[0], p.geometryIn(raster, 0));
      const int sink = p.addSink(size);
      p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
      if(!p.create(backend))
      {
        skip = p.skipReason();
        error = p.error();
        return false;
      }
      backendName = p.backend();
      auto g = points(true, planes);
      g.extent = extent;
      g.windowRows = 0;
      feed->publish(payloadOf(table, {g}, 1));
      feed->playhead = playhead;
      for(int f = 0; f < 3; f++)
      {
        node->update();
        p.render(1);
      }
      out = p.readback(sink);
      return true;
    };
    if(!draw(*t, GpuExtent::All, -1, {64, 64}, all))
      return;
    // The colour in a binding of its own: a plane of the buffer
    if(!draw(*t, GpuExtent::All, -1, {64, 64}, planar, true))
      return;
    if(!draw(*t, GpuExtent::Trail, 1, {64, 64}, trail))
      return;
    draw(*s, GpuExtent::All, -1, {256, 256}, spiral);
  });

  if(!skip.empty())
    SKIP(backendName << ": " << skip);
  REQUIRE(error.empty());
  REQUIRE(all.valid());
  REQUIRE(planar.valid());
  REQUIRE(trail.valid());
  INFO(backendName);
  save(all, QStringLiteral("pointcloud-4-%1").arg(QString::fromStdString(backendName)));
  save(trail, QStringLiteral("pointcloud-trail-%1").arg(QString::fromStdString(backendName)));
  save(spiral, QStringLiteral("pointcloud-spiral-%1").arg(QString::fromStdString(backendName)));

  // Clip (x, y) at pixel ((x + 1) / 2 × 64, (1 - y) / 2 × 64)
  constexpr std::array<uint8_t, 4> red{255, 0, 0, 255}, green{0, 255, 0, 255},
      blue{0, 0, 255, 255}, white{255, 255, 255, 255}, black{0, 0, 0, 255};
  CHECK(near(near(all, 16, 16, red), red, 8));
  CHECK(near(near(all, 48, 16, green), green, 8));
  CHECK(near(near(all, 16, 48, blue), blue, 8));
  CHECK(near(near(all, 48, 48, white), white, 8));
  // Nothing else
  CHECK(near(all.at(32, 32), black, 8));
  CHECK(lit(all) <= 4 * 9);

  // The same drawn from two planes
  CHECK(planar.bytes == all.bytes);
  CHECK(near(near(planar, 48, 16, green), green, 8));

  // The trail at row 1: the first two only
  CHECK(near(near(trail, 16, 16, red), red, 8));
  CHECK(near(near(trail, 48, 16, green), green, 8));
  CHECK(near(near(trail, 16, 48, blue), black, 8));
  CHECK(near(near(trail, 48, 48, white), black, 8));

  // The spiral: many points lit, its centre green-ish
  CHECK(lit(spiral) > 1000);
}
