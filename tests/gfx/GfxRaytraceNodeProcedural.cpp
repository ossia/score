// RenderedRawRaytracePipelineNode: procedural geometry.
//
// A hit group of the shader names the auxiliary buffer that holds its boxes
// (BOXES). A mesh of the geometry that carries a buffer of that name is boxes,
// six floats each, and the hit group's intersection stage decides what a ray
// meets inside a box. rtn-spheres.rt
// puts a sphere in each box, read from another auxiliary of the geometry.
//
//   - the picture of three spheres and a triangle mesh behind them: inside a
//     sphere's disc the normal the intersection stage computed, checked
//     against the sphere's equation at points of the disc; outside it, inside
//     its box, what is behind (the box is not what is hit); the edge of each
//     disc within a pixel of where it is computed to be;
//   - the triangles of the same geometry run the hit group that has no
//     intersection stage, the boxes the one that has one;
//   - boxes in a GPU buffer; boxes rewritten in place;
//   - a buffer no hit group declares is not boxes, whatever its name;
//   - a structure whose CONTENT is "boxes" holds the boxes and not the
//     triangles of the same geometry.
//
// Vulkan with ray tracing only; a SKIP anywhere else that says why.
#include "GfxRaytraceNode.hpp"

#include <Gfx/Graph/BufferWriteSerial.hpp>

#include <ossia/detail/flat_map.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace score::test::gfx;
using namespace score::test::gfx::rtn;
using Stats = score::gfx::RenderedRawRaytracePipelineNode::Stats;

namespace
{
constexpr int W = 128;
constexpr int H = 128;

struct Sphere
{
  float x, y, z, r;
};

// Mesh 0: the boxes (and the spheres, as an auxiliary the shader reads).
// Mesh 1: triangles.
struct BoxesNode final : score::gfx::ProcessNode
{
  std::vector<Sphere> spheres;
  // The box of each sphere is the sphere's, grown by this much.
  float margin{0.f};
  std::string boxesName{"sphere_boxes"};
  std::vector<float> triangles; // x, y, z per vertex, three per triangle
  bool gpu{};
  bool inPlace{};
  bool vouches{};
  int64_t version{1};

  BoxesNode()
  {
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Geometry, {}});
  }
  void changed() { version++; }

  std::vector<float> boxes() const
  {
    std::vector<float> b;
    for(const auto& s : spheres)
    {
      const float e = s.r + margin;
      b.insert(b.end(), {s.x - e, s.y - e, s.z - e, s.x + e, s.y + e, s.z + e});
    }
    return b;
  }
  std::vector<float> sphereData() const
  {
    std::vector<float> d;
    for(const auto& s : spheres)
      d.insert(d.end(), {s.x, s.y, s.z, s.r});
    return d;
  }

  score::gfx::NodeRenderer*
  createRenderer(score::gfx::RenderList&) const noexcept override;
};

struct BoxesRenderer final : score::gfx::NodeRenderer
{
  const BoxesNode& src;
  std::vector<QRhiBuffer*> owned;
  QRhiBuffer* boxBuffer{};
  QRhiBuffer* sphereBuffer{};
  ossia::geometry_spec m_spec;
  int64_t built{-1};

  explicit BoxesRenderer(const BoxesNode& n)
      : NodeRenderer{n}
      , src{n}
  {
  }

  ossia::geometry::buffer buffer(
      score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res,
      const std::vector<float>& data, bool onGpu, QRhiBuffer** keep = nullptr)
  {
    const int64_t size = int64_t(data.size() * sizeof(float));
    if(!onGpu)
    {
      std::shared_ptr<void> copy(new char[size], std::default_delete<char[]>());
      std::memcpy(copy.get(), data.data(), size);
      return {.data = ossia::geometry::cpu_buffer{std::move(copy), size}};
    }
    auto* b = renderer.state.rhi->newBuffer(
        QRhiBuffer::Static, QRhiBuffer::StorageBuffer, quint32(size));
    b->setName("BoxesNode");
    b->create();
    res.uploadStaticBuffer(b, 0, quint32(size), data.data());
    if(src.vouches)
      score::gfx::RenderList::noteBufferContent(b);
    owned.push_back(b);
    if(keep)
      *keep = b;
    return {.data = ossia::geometry::gpu_buffer{b, size}};
  }

  void rebuild(score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res)
  {
    built = src.version;
    if(src.inPlace && src.gpu && boxBuffer && sphereBuffer)
    {
      const auto b = src.boxes();
      const auto s = src.sphereData();
      res.uploadStaticBuffer(boxBuffer, 0, quint32(b.size() * sizeof(float)), b.data());
      res.uploadStaticBuffer(sphereBuffer, 0, quint32(s.size() * sizeof(float)), s.data());
      if(src.vouches)
      {
        score::gfx::RenderList::noteBufferContent(boxBuffer);
        score::gfx::RenderList::noteBufferContent(sphereBuffer);
      }
      return;
    }
    for(auto* b : owned)
      renderer.releaseBuffer(b);
    owned.clear();
    boxBuffer = sphereBuffer = nullptr;

    auto list = std::make_shared<ossia::mesh_list>();
    {
      ossia::geometry g;
      g.topology = ossia::geometry::points;
      g.vertices = 0;
      const auto boxes = src.boxes();
      const auto spheres = src.sphereData();
      g.buffers.push_back(buffer(renderer, res, boxes, src.gpu, &boxBuffer));
      g.buffers.push_back(buffer(renderer, res, spheres, src.gpu, &sphereBuffer));
      g.auxiliary.push_back(
          {.name = src.boxesName, .buffer = 0, .byte_offset = 0,
           .byte_size = int64_t(boxes.size() * sizeof(float))});
      g.auxiliary.push_back(
          {.name = "spheres", .buffer = 1, .byte_offset = 0,
           .byte_size = int64_t(spheres.size() * sizeof(float))});
      list->meshes.push_back(std::move(g));
    }
    if(!src.triangles.empty())
    {
      ossia::geometry g;
      g.vertices = int(src.triangles.size() / 3);
      g.topology = ossia::geometry::triangles;
      g.cull_mode = ossia::geometry::none;
      g.buffers.push_back(buffer(renderer, res, src.triangles, false));
      g.bindings.push_back({.byte_stride = 12});
      g.input.push_back({.buffer = 0, .byte_offset = 0});
      ossia::geometry::attribute attr;
      attr.binding = 0;
      attr.location = 0;
      attr.format = ossia::geometry::attribute::float3;
      attr.semantic = ossia::attribute_semantic::position;
      g.attributes.push_back(attr);
      list->meshes.push_back(std::move(g));
    }
    list->dirty_index = src.version;
    m_spec.meshes = std::move(list);
    if(!m_spec.filters)
      m_spec.filters = std::make_shared<ossia::geometry_filter_list>();
  }

  void initState(score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res) override
  {
    rebuild(renderer, res);
    m_initialized = true;
  }
  void init(score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res) override
  {
    initState(renderer, res);
  }
  void update(
      score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res,
      score::gfx::Edge*) override
  {
    if(built != src.version)
      rebuild(renderer, res);
  }
  void runInitialPasses(
      score::gfx::RenderList& renderer, QRhiCommandBuffer&, QRhiResourceUpdateBatch*&,
      score::gfx::Edge& edge) override
  {
    auto* sink = edge.sink;
    if(!m_spec.meshes || !sink || !sink->node)
      return;
    auto rn_it = sink->node->renderedNodes.find(&renderer);
    if(rn_it == sink->node->renderedNodes.end())
      return;
    auto it = std::find(sink->node->input.begin(), sink->node->input.end(), sink);
    if(it == sink->node->input.end())
      return;
    rn_it->second->process(int(it - sink->node->input.begin()), m_spec, edge.source);
  }
  void
  runRenderPass(score::gfx::RenderList&, QRhiCommandBuffer&, score::gfx::Edge&) override
  {
  }
  void removeOutputPass(score::gfx::RenderList&, score::gfx::Edge&) override { }
  void releaseState(score::gfx::RenderList& r) override
  {
    for(auto* b : owned)
      r.releaseBuffer(b);
    owned.clear();
    boxBuffer = sphereBuffer = nullptr;
    m_spec = {};
    built = -1;
    m_initialized = false;
  }
  void release(score::gfx::RenderList& r) override { releaseState(r); }
};

score::gfx::NodeRenderer* BoxesNode::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new BoxesRenderer{*this};
}

// What the node says about meshes it does not trace.
struct NodeWarnings
{
  static inline std::mutex mutex;
  static inline std::vector<std::string> messages;
  static inline QtMessageHandler previous{};
  static void handler(QtMsgType t, const QMessageLogContext& c, const QString& m)
  {
    if(m.contains(QLatin1String("ray tracing pipeline")))
    {
      std::lock_guard lock{mutex};
      messages.push_back(m.toStdString());
    }
    if(previous)
      previous(t, c, m);
  }
};

struct Step
{
  ReadbackImage img;
  Stats stats;
};

struct Out
{
  bool skipped{};
  std::string skipReason;
  std::string err;
  ossia::flat_map<std::string, Step> step;
  std::vector<std::string> validation;
  std::vector<std::string> warnings;
};

// The three spheres of the picture, and a rectangle behind the first two.
const std::vector<Sphere> kSpheres{
    {-1.f, -0.75f, 0.f, 0.6f}, {0.9f, 0.5f, 1.f, 0.8f}, {-0.9f, 1.2f, -1.f, 0.35f}};

std::vector<float> backdrop()
{
  // [-1.8, 0.2] x [-1.6, 0.2] at z = 3: behind the first sphere and its box.
  const float x0 = -1.8f, x1 = 0.2f, y0 = -1.6f, y1 = 0.2f, z = 3.f;
  return {x0, y0, z, x1, y0, z, x1, y1, z, x0, y0, z, x1, y1, z, x0, y1, z};
}

template <typename Scenario>
Out run(const char* shader, Scenario&& scenario)
{
  Out out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext&) {
    struct Listen
    {
      Listen()
      {
        MessageCapture::start();
        {
          std::lock_guard lock{NodeWarnings::mutex};
          NodeWarnings::messages.clear();
        }
        NodeWarnings::previous = qInstallMessageHandler(&NodeWarnings::handler);
      }
      ~Listen()
      {
        qInstallMessageHandler(NodeWarnings::previous);
        MessageCapture::stop();
      }
    } listen;

    GfxPipeline p;
    auto source = std::make_unique<BoxesNode>();
    auto* boxes = source.get();
    boxes->spheres = kSpheres;
    boxes->margin = 0.25f;
    boxes->triangles = backdrop();
    const bool wantGpu = scenario(*boxes, p, -1, -1, out, 0);
    boxes->gpu = wantGpu;
    const int sourceIdx = p.addNode(std::move(source));
    const int node = p.addRaytrace(fixture(shader));
    if(sourceIdx < 0 || node < 0)
    {
      out.err = "node build failed: " + p.error();
      return;
    }
    p.wire(p.nodeGeometryOut(sourceIdx, 0), p.geometryIn(node, 0));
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
    if(const auto why = rtUnavailable(p); !why.empty())
    {
      out.skipped = true;
      out.skipReason = why;
      return;
    }
    scenario(*boxes, p, node, sink, out, 1);
    out.validation = MessageCapture::validationMessages();
    std::lock_guard lock{NodeWarnings::mutex};
    out.warnings = NodeWarnings::messages;
  });
  return out;
}

void grab(GfxPipeline& p, int node, int sink, Out& out, const std::string& name)
{
  Step s;
  s.img = p.readback(sink);
  s.stats = rtStats(*p.isf(node));
  out.step[name] = std::move(s);
}

void require(const Out& out)
{
  const auto backends = platform_backends();
  if(std::find(backends.begin(), backends.end(), score::gfx::Vulkan) == backends.end())
    SKIP("ray tracing pipelines are Vulkan only, and this run is for another backend "
         "(SCORE_TEST_API)");
  if(out.skipped)
    SKIP(out.skipReason);
  INFO("error: " << out.err);
  REQUIRE(out.err.empty());
}

const Step& step(const Out& out, const char* name)
{
  INFO("step: " << name);
  const auto it = out.step.find(name);
  REQUIRE(it != out.step.end());
  INFO("refusal: " << it->second.stats.refusal);
  REQUIRE(it->second.stats.refusal.empty());
  REQUIRE(it->second.img.valid());
  return it->second;
}

// World x of the centre of pixel column px, and the other way round.
double worldOf(int px, int size)
{
  return (px + 0.5) / size * 4. - 2.;
}

// What rtn-spheres.rt writes where the ray through (x, y) enters sphere
// `index` of `spheres`: the normal there, and the index.
RGBA sphereColour(const Sphere& s, int index, double x, double y)
{
  const double dx = x - s.x, dy = y - s.y;
  const auto byte = [](double v) { return int(std::lround(std::clamp(v, 0., 1.) * 255.)); };
  return {byte(dx / s.r * 0.5 + 0.5), byte(dy / s.r * 0.5 + 0.5), byte(index / 4.), 255};
}

// The disc of sphere `index`: its normals at the pixels well inside it, and
// its edge along the row and the column through its centre.
void checkSphere(const ReadbackImage& img, const std::vector<Sphere>& spheres, int index)
{
  const Sphere& s = spheres[index];
  INFO("sphere " << index << " at (" << s.x << ", " << s.y << "), radius " << s.r);

  // Normals: at the pixel centres within 0.9 r of the axis.
  int compared = 0, wrong = 0;
  for(int py = 0; py < img.height; py++)
    for(int px = 0; px < img.width; px++)
    {
      const double x = worldOf(px, img.width), y = worldOf(py, img.height);
      const double d = std::hypot(x - s.x, y - s.y);
      if(d > 0.9 * s.r)
        continue;
      compared++;
      // The normal changes by 1 / r over a pixel of 4 / W: two units of 255
      // are the rounding, not the slope (the pixel's own centre is used).
      if(!close(pixel(img, px, py), sphereColour(s, index, x, y), 2))
      {
        wrong++;
        if(wrong <= 3)
          UNSCOPED_INFO(
              "pixel (" << px << ", " << py << "): got " << str(pixel(img, px, py))
                        << ", expected " << str(sphereColour(s, index, x, y)));
      }
    }
  CHECK(compared > 50);
  CHECK(wrong == 0);

  // The edge: along the row through the centre, the first and the last pixel
  // that show the sphere (blue is its index over 4, which nothing else has
  // unless the index is 2: the miss is 128 and so is 2 / 4; red tells them
  // apart there, a miss having none).
  const auto shows = [&](int px, int py) {
    const RGBA c = pixel(img, px, py);
    return std::abs(c[2] - int(std::lround(index / 4. * 255.))) <= 2 && c[3] == 255
           && (c[0] > 0 || c[1] > 0) && !close(c, kWhite, 2);
  };
  const int row = int(std::floor((s.y + 2.) / 4. * img.height));
  const int column = int(std::floor((s.x + 2.) / 4. * img.width));
  // The chord of the disc along that row / column: the pixel centre is not
  // exactly on the diameter.
  const double offRow = worldOf(row, img.height) - s.y;
  const double offColumn = worldOf(column, img.width) - s.x;
  const double halfRow = std::sqrt(s.r * s.r - offRow * offRow);
  const double halfColumn = std::sqrt(s.r * s.r - offColumn * offColumn);
  int first = -1, last = -1;
  for(int px = 0; px < img.width; px++)
    if(shows(px, row))
    {
      if(first < 0)
        first = px;
      last = px;
    }
  // A pixel shows the sphere when its centre is inside the disc: the first
  // is the one whose centre is the first past the left end of the chord.
  const double pixelsPerUnit = img.width / 4.;
  const double expectedFirst = (s.x - halfRow + 2.) * pixelsPerUnit - 0.5;
  const double expectedLast = (s.x + halfRow + 2.) * pixelsPerUnit - 0.5;
  INFO("row " << row << ": shown from " << first << " to " << last << ", computed from "
              << expectedFirst << " to " << expectedLast);
  CHECK(first == int(std::ceil(expectedFirst)));
  CHECK(last == int(std::floor(expectedLast)));

  first = last = -1;
  for(int py = 0; py < img.height; py++)
    if(shows(column, py))
    {
      if(first < 0)
        first = py;
      last = py;
    }
  const double expectedTop = (s.y - halfColumn + 2.) * (img.height / 4.) - 0.5;
  const double expectedBottom = (s.y + halfColumn + 2.) * (img.height / 4.) - 0.5;
  INFO("column " << column << ": shown from " << first << " to " << last
                 << ", computed from " << expectedTop << " to " << expectedBottom);
  CHECK(first == int(std::ceil(expectedTop)));
  CHECK(last == int(std::floor(expectedBottom)));
}

const Out& picture(bool gpu)
{
  const auto make = [](bool onGpu) {
    return run("rtn-spheres.rt", [onGpu](BoxesNode& boxes, GfxPipeline& p, int node, int sink,
                                         Out& out, int stage) {
      if(stage == 0)
      {
        boxes.inPlace = onGpu;
        return onGpu;
      }
      p.render(3);
      grab(p, node, sink, out, "first");
      p.render(4);
      grab(p, node, sink, out, "still");

      // The first sphere moves and shrinks.
      boxes.spheres[0] = {-0.2f, -1.1f, 0.f, 0.4f};
      boxes.changed();
      p.render(2);
      grab(p, node, sink, out, "moved");
      return onGpu;
    });
  };
  static const Out cpu = make(false);
  static const Out onGpu = make(true);
  return gpu ? onGpu : cpu;
}
}

TEST_CASE(
    "ray tracing node: spheres in the boxes of a geometry, hit where the intersection "
    "stage says",
    "[gfx][rt][node][procedural][vulkan]")
{
  const Out& out = picture(false);
  require(out);
  const Step& first = step(out, "first");

  for(int i = 0; i < int(kSpheres.size()); i++)
    checkSphere(first.img, kSpheres, i);

  // Inside the first sphere's box (its half side is 0.85), outside the
  // sphere (radius 0.6): the triangles behind, which run the other hit
  // group. The box itself is not hit.
  check(first.img, -1. - 0.75, -0.75 - 0.75, kWhite);
  check(first.img, -1. + 0.75, -0.75 + 0.75, kWhite);
  // The triangles where no box is in front of them.
  check(first.img, 0.1, 0.1, kWhite);
  // Inside the second sphere's box (half side 1.05), outside the sphere
  // (radius 0.8): nothing behind.
  check(first.img, 0.9 + 0.95, 0.5 + 0.95, kMiss);
  check(first.img, 0.9 - 0.95, 0.5 + 0.95, kMiss);
  // Away from everything.
  check(first.img, 1.8, -1.8, kMiss);

  // One bottom level of boxes, one of triangles, an instance each.
  CHECK(first.stats.blasCount == 2);
  CHECK(first.stats.instanceCount == 2);
  CHECK(first.stats.blasBuilds == 2);
  CHECK(first.stats.gpuCopies == 0);
  // Nothing is built again for a still picture.
  const Step& still = step(out, "still");
  CHECK(still.stats.blasBuilds == 2);
  CHECK(still.stats.tlasBuilds == first.stats.tlasBuilds);
  for(const auto& w : out.warnings)
    UNSCOPED_INFO(w);
  CHECK(out.warnings.empty());
}

TEST_CASE(
    "ray tracing node: boxes that change are built again",
    "[gfx][rt][node][procedural][vulkan]")
{
  const Out& out = picture(false);
  require(out);
  const Step& still = step(out, "still");
  const Step& moved = step(out, "moved");

  auto spheres = kSpheres;
  spheres[0] = {-0.2f, -1.1f, 0.f, 0.4f};
  for(int i = 0; i < int(spheres.size()); i++)
    checkSphere(moved.img, spheres, i);
  // Where the first sphere was: the triangles behind it.
  check(moved.img, -1., -0.75, kWhite);
  // A new mesh list: both bottom levels are made again.
  CHECK(moved.stats.blasBuilds == still.stats.blasBuilds + 2);
  CHECK(moved.stats.blasCount == 2);
}

TEST_CASE(
    "ray tracing node: boxes in a GPU buffer whose writer says when it writes",
    "[gfx][rt][node][procedural][vulkan]")
{
  static const Out out = run(
      "rtn-spheres.rt",
      [](BoxesNode& boxes, GfxPipeline& p, int node, int sink, Out& out, int stage) {
    if(stage == 0)
    {
      boxes.inPlace = true;
      boxes.vouches = true;
      return true;
    }
    p.render(3);
    grab(p, node, sink, out, "first");
    p.render(4);
    grab(p, node, sink, out, "still");
    boxes.spheres[0] = {-0.2f, -1.1f, 0.f, 0.4f};
    boxes.changed();
    p.render(3);
    grab(p, node, sink, out, "moved");
    return true;
  });
  require(out);
  const Step& first = step(out, "first");
  const Step& still = step(out, "still");
  const Step& moved = step(out, "moved");

  for(int i = 0; i < int(kSpheres.size()); i++)
    checkSphere(first.img, kSpheres, i);
  // Copied from the QRhi buffer once, built once (and the triangles once).
  CHECK(first.stats.gpuCopies == 1);
  CHECK(first.stats.blasBuilds == 2);
  CHECK(still.stats.gpuCopies == 1);
  CHECK(still.stats.blasBuilds == 2);
  CHECK(still.stats.tlasBuilds == first.stats.tlasBuilds);

  // Rewritten in place, and said: copied and built once more, in one of the
  // three frames.
  auto spheres = kSpheres;
  spheres[0] = {-0.2f, -1.1f, 0.f, 0.4f};
  for(int i = 0; i < int(spheres.size()); i++)
    checkSphere(moved.img, spheres, i);
  CHECK(moved.stats.gpuCopies == 2);
  CHECK(moved.stats.blasBuilds == 3);
  CHECK(moved.stats.tlasBuilds == still.stats.tlasBuilds + 1);
}

TEST_CASE(
    "ray tracing node: boxes in a GPU buffer nobody vouches for are built every frame",
    "[gfx][rt][node][procedural][vulkan]")
{
  const Out& out = picture(true);
  require(out);
  const Step& first = step(out, "first");
  const Step& still = step(out, "still");
  const Step& moved = step(out, "moved");

  for(int i = 0; i < int(kSpheres.size()); i++)
    checkSphere(first.img, kSpheres, i);
  if(score::gfx::qrhiHasBufferWriteSerial<>)
  {
    // QRhi tracks the writes of every buffer in this build: nothing was
    // written in those four frames, vouched for or not.
    CHECK(still.stats.gpuCopies == first.stats.gpuCopies);
    CHECK(still.stats.blasBuilds == first.stats.blasBuilds);
    CHECK(moved.stats.gpuCopies == still.stats.gpuCopies + 1);
    CHECK(moved.stats.blasBuilds == still.stats.blasBuilds + 1);
  }
  else
  {
    CHECK(still.stats.gpuCopies == first.stats.gpuCopies + 4);
    CHECK(still.stats.blasBuilds == first.stats.blasBuilds + 4);
  }

  auto spheres = kSpheres;
  spheres[0] = {-0.2f, -1.1f, 0.f, 0.4f};
  for(int i = 0; i < int(spheres.size()); i++)
    checkSphere(moved.img, spheres, i);

  // Boxes that moved are built, never updated in place: they are particles,
  // which go anywhere, and a structure updated over such a motion keeps the
  // layout of where they were (40 times slower to trace, on a flock).
  CHECK(first.stats.blasRefits == 0);
  CHECK(still.stats.blasRefits == 0);
  CHECK(moved.stats.blasRefits == 0);
}

TEST_CASE(
    "ray tracing node: a buffer that no hit group declares is not boxes",
    "[gfx][rt][node][procedural][vulkan]")
{
  // The name the engine used to recognise by itself, and another one: the
  // shader declares `sphere_boxes`, so neither is boxes. The mesh that
  // carries them has no vertex: it is not traced, and the node says so once.
  for(const char* name : {"rt_aabbs", "rt_aabbs_balls", "other_boxes"})
  {
    INFO(name);
    const Out bad = run(
        "rtn-spheres.rt",
        [name](BoxesNode& boxes, GfxPipeline& p, int node, int sink, Out& out, int stage) {
      if(stage == 0)
      {
        boxes.boxesName = name;
        return false;
      }
      p.render(4);
      grab(p, node, sink, out, "first");
      return false;
    });
    require(bad);
    const Step& s = step(bad, "first");
    // No sphere: the triangles behind the first one, nothing at the second.
    check(s.img, -1., -0.75, kWhite);
    check(s.img, 0.9, 0.5, kMiss);
    CHECK(s.stats.blasCount == 1);
    int said = 0;
    for(const auto& w : bad.warnings)
      said += w.find("is not traced") != std::string::npos;
    CHECK(said == 1);
  }
}

TEST_CASE(
    "ray tracing node: a shader that declares no boxes traces none",
    "[gfx][rt][node][procedural][vulkan]")
{
  // rtn-basic.rt has one hit group, for triangles, and no BOXES.
  static const Out out = run(
      "rtn-basic.rt",
      [](BoxesNode&, GfxPipeline& p, int node, int sink, Out& out, int stage) {
    if(stage == 0)
      return false;
    p.render(4);
    grab(p, node, sink, out, "first");
    return false;
  });
  require(out);
  const Step& s = step(out, "first");
  // Only the triangles: one bottom level, and the picture is not a miss
  // where they are.
  CHECK(s.stats.blasCount == 1);
  CHECK(s.stats.instanceCount == 1);
  CHECK_FALSE(close(world(s.img, 0.1, 0.1), world(s.img, 1.8, -1.8)));
}

TEST_CASE(
    "ray tracing node: a structure of boxes only does not hold the triangles",
    "[gfx][rt][node][procedural][vulkan]")
{
  // rtn-spheres-only.rt traces `box_tlas`, declared with CONTENT "boxes",
  // over the same geometry: the spheres, and a miss where the triangles are.
  static const Out out = run(
      "rtn-spheres-only.rt",
      [](BoxesNode&, GfxPipeline& p, int node, int sink, Out& out, int stage) {
    if(stage == 0)
      return false;
    p.render(3);
    grab(p, node, sink, out, "first");
    return false;
  });
  require(out);
  const Step& first = step(out, "first");
  for(int i = 0; i < int(kSpheres.size()); i++)
    checkSphere(first.img, kSpheres, i);
  // Where rtn-spheres.rt shows the triangles behind: nothing.
  check(first.img, -1. - 0.75, -0.75 - 0.75, kMiss);
  check(first.img, 0.1, 0.1, kMiss);
  // The boxes' bottom level and its instance, nothing for the triangles.
  CHECK(first.stats.blasCount == 1);
  CHECK(first.stats.instanceCount == 1);
  for(const auto& w : out.warnings)
    UNSCOPED_INFO(w);
  CHECK(out.warnings.empty());
  for(const auto& m : out.validation)
    UNSCOPED_INFO(m);
  CHECK(out.validation.empty());
}

TEST_CASE("ray tracing node: procedural geometry, no validation message", "[gfx][rt][node][procedural][vulkan]")
{
  for(const bool gpu : {false, true})
  {
    const Out& out = picture(gpu);
    require(out);
    for(const auto& m : out.validation)
      UNSCOPED_INFO(m);
    CHECK(out.validation.empty());
  }
}
