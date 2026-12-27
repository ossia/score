// An effect sequencer of textures and geometries in a document that plays, up to the
// pixels: each buffer of the engine publishes its edges and messages to the
// document's renderer, which draws a frame when the test asks for one.

#include "GfxEffectLaneRig.hpp"

#include <Process/Commands/SetControlValue.hpp>
#include <Process/Commands/Properties.hpp>

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Dataflow/Commands/EditConnection.hpp>

#include <Gfx/Filter/Process.hpp>
#include <Gfx/GeometryFilter/Process.hpp>
#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/GfxExecNode.hpp>
#include <Gfx/Graph/BackgroundNode.hpp>
#include <Gfx/Graph/EffectLaneNode.hpp>
#include <Gfx/Graph/GeometryFilterNode.hpp>
#include <Gfx/Settings/Model.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <EffectSequencer/LaneSeam.hpp>
#include <Nodal/Process.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <score_test/App.hpp>
#include <score_test/EffectSequencer.hpp>
#include <score_test/Gfx.hpp>
#include <score_test/GfxBufferSink.hpp>

using namespace score::test::gfx;
using namespace score::test::effects;
using RGBA = std::array<uint8_t, 4>;

namespace
{
constexpr const char* half_shader = R"_(/*{ "ISFVSN": "2",
  "INPUTS": [ { "NAME": "inputImage", "TYPE": "image" } ] }*/
void main() { vec4 c = IMG_THIS_NORM_PIXEL(inputImage); gl_FragColor = vec4(c.rgb * 0.5, 1.); }
)_";
constexpr const char* invert_shader = R"_(/*{ "ISFVSN": "2",
  "INPUTS": [ { "NAME": "inputImage", "TYPE": "image" } ] }*/
void main() { vec4 c = IMG_THIS_NORM_PIXEL(inputImage); gl_FragColor = vec4(1. - c.rgb, 1.); }
)_";
constexpr const char* black_shader = R"_(/*{ "ISFVSN": "2", "INPUTS": [ ] }*/
void main() { gl_FragColor = vec4(0., 0., 0., 1.); }
)_";
constexpr const char* level_shader = R"_(/*{ "ISFVSN": "2",
  "INPUTS": [ { "NAME": "inputImage", "TYPE": "image" },
              { "NAME": "level", "TYPE": "float", "DEFAULT": 0.0, "MIN": 0.0, "MAX": 1.0 } ] }*/
void main() { gl_FragColor = vec4(vec3(level), 1.); }
)_";
//! Covers the left half only.
constexpr const char* left_shader = R"_(/*{ "ISFVSN": "2", "INPUTS": [ ] }*/
void main() { gl_FragColor = isf_FragNormCoord.x < 0.5 ? vec4(1., 0., 0., 1.) : vec4(0.); }
)_";
//! The same, in place of what it takes.
constexpr const char* left_of_shader = R"_(/*{ "ISFVSN": "2",
  "INPUTS": [ { "NAME": "inputImage", "TYPE": "image" } ] }*/
void main() {
  gl_FragColor = isf_FragNormCoord.x < 0.5 ? vec4(1., 0., 0., 1.) : 0. * IMG_THIS_NORM_PIXEL(inputImage);
}
)_";
//! Not opaque, and not the same everywhere.
constexpr const char* source_shader = R"_(/*{ "ISFVSN": "2", "ALPHA": "premultiplied", "INPUTS": [ ] }*/
void main() { gl_FragColor = vec4(0.2, 0.4 * isf_FragNormCoord.x, 0.6 * isf_FragNormCoord.y, 1.) * (0.5 + 0.5 * isf_FragNormCoord.x); }
)_";
constexpr const char* plain_shader = R"_(/*{ "ISFVSN": "2", "INPUTS": [ ] }*/
void main() { gl_FragColor = vec4(0.2, 0.4, 0.8, 1.); }
)_";

class exec_node final : public Gfx::gfx_exec_node
{
public:
  exec_node(Gfx::GfxExecutionAction& ctx, std::unique_ptr<score::gfx::Node> n)
      : gfx_exec_node{ctx}
  {
    id = ctx.ui->register_node(std::move(n));
  }
  ~exec_node() { exec_context->ui->unregister_node(id); }
  std::string label() const noexcept override { return "test"; }
};

struct Files
{
  QTemporaryDir dir;
  int count{};
  QString operator()(const char* text)
  {
    const QString path = dir.filePath(QString("s%1.fs").arg(count++));
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(text);
    return path;
  }
};

//! Where the document renders: its context, and the actions of each tick.
struct Renderer
{
  Gfx::DocumentPlugin& plug;
  Gfx::GfxContext& g = plug.context;
  Gfx::GfxExecutionAction& exec = plug.exec;
  score::gfx::BackgroundNode* window{};
  score::gfx::BackgroundNode* reference{};

  explicit Renderer(score::Document& doc)
      : plug{doc.context().plugin<Gfx::DocumentPlugin>()}
  {
  }

  std::shared_ptr<exec_node>
  output(score::gfx::BackgroundNode*& ptr)
  {
    auto n = std::make_unique<score::gfx::BackgroundNode>();
    n->shared_readback = std::make_shared<QRhiReadbackResult>();
    n->setSize(QSize{64, 64});
    ptr = n.get();
    auto res = std::make_shared<exec_node>(exec, std::move(n));
    res->add_texture();
    return res;
  }
  static ReadbackImage image(const score::gfx::BackgroundNode& n)
  {
    const auto& rb = *n.shared_readback;
    ReadbackImage img;
    img.width = rb.pixelSize.width();
    img.height = rb.pixelSize.height();
    img.bytes = rb.data;
    return img;
  }

  void follow(player_base& p)
  {
    p.before = [this] { exec.startTick({}); };
    p.after = [this] { exec.endTick({}); };
  }
};

//! The largest of all channels.
int difference(const ReadbackImage& a, const ReadbackImage& b)
{
  if(a.bytes.size() != b.bytes.size() || !a.valid())
    return 256;
  int res = 0;
  for(qsizetype i = 0; i < a.bytes.size(); i++)
    res = std::max(
        res, std::abs(int(uint8_t(a.bytes[i])) - int(uint8_t(b.bytes[i]))));
  return res;
}

//! Up to a little before a step, then a little after it.
struct Clock
{
  player_base& p;
  void before(double s) { p.run((s * step * p.st.sampleRate - 600. - p.frames) / p.st.sampleRate); }
  void after(double s) { p.run((s * step * p.st.sampleRate + 300. - p.frames) / p.st.sampleRate); }
};

template <typename F>
void on_backends(F&& f)
{
  const auto api = GENERATE(from_range(platform_backends()));
  if(api == score::gfx::Null)
    SKIP("draws nothing");
  std::string skip;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& app) {
    const Gfx::Settings::GraphicsApis apis{};
    auto& settings = app.settings<Gfx::Settings::Model>();
    settings.setVSync(false);
    settings.setGraphicsApi(
        api == score::gfx::Vulkan  ? apis.Vulkan
        : api == score::gfx::Metal ? apis.Metal
        : api == score::gfx::D3D11 ? apis.D3D11
        : api == score::gfx::D3D12 ? apis.D3D12
                                   : apis.OpenGL);
    std::string probed;
    if(!probe_api(api, probed))
    {
      skip = std::string(backend_name(api)) + " unavailable";
      return;
    }
    INFO(backend_name(api));
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    f(*doc);
  });
  if(!skip.empty())
    SKIP(skip);
}

const auto filter_key = Metadata<ConcreteKey_k, Gfx::Filter::Model>::get();
}

TEST_CASE("Effect sequencer with images: series", "[gfx][effects]")
{
  on_backends([](score::Document& doc) {
    auto& dc = doc.context();
    Files file;
    auto& m = make(doc);
    REQUIRE(addLane(m, -1, filter_key, file(half_shader), dc));
    REQUIRE(addLane(m, -1, filter_key, file(invert_shader), dc));
    setPattern(m, dc, pattern(m, {"-11-", "--1-"}));

    Renderer r{doc};
    auto shader = make_isf_node(file(source_shader));
    REQUIRE(shader.node);
    auto source = std::make_shared<exec_node>(r.exec, std::move(shader.node));
    source->add_texture_out();
    {
      player_base p{doc, m, source, r.output(r.window)};
      r.follow(p);
      // The input, as it would be without the sequencer.
      auto ref = r.output(r.reference);
      ref->prepare(p.st);
      p.g->add_node(ref);
      p.g->connect(p.g->allocate_edge(
          ossia::immediate_glutton_connection{}, source->root_outputs()[0],
          ref->root_inputs()[0], source, ref));
      const auto run = p.before;
      p.before = [&, run] {
        ossia::token_request tk;
        tk.prev_date = ossia::time_value{p.frames};
        tk.date = ossia::time_value{p.frames + p.buffer};
        ref->request(tk);
        run();
      };
      Clock clock{p};

      clock.before(1);
      r.g.renderFrames(3);
      const auto input = r.image(*r.reference);
      REQUIRE(input.valid());
      CHECK(input.at(50, 40)[0] > 20);
      CHECK(difference(r.image(*r.window), input) == 0);

      // The frame drawn after the buffer in which the step falls.
      const auto edges = r.exec.prev_edges;
      clock.after(1);
      r.g.renderFrames(1);
      // The shaders read colors without their alpha.
      const auto c = input.at(50, 40);
      const double alpha = 0.5 + 0.5 * 50.5 / 64.;
      const auto opaque = [&](auto f) {
        RGBA res{0, 0, 0, 255};
        for(int i = 0; i < 3; i++)
          res[i] = uint8_t(std::lround(f(c[i], c[i] / alpha)));
        return res;
      };
      const auto halved = opaque([](double, double s) { return s / 2.; });
      CHECK(near(r.image(*r.window).at(50, 40), halved, 2));

      clock.after(2);
      r.g.renderFrames(1);
      const auto inverted = opaque([](double, double s) { return 255. - s / 2.; });
      CHECK(near(r.image(*r.window).at(50, 40), inverted, 2));

      clock.after(3);
      r.g.renderFrames(1);
      CHECK(difference(r.image(*r.window), r.image(*r.reference)) == 0);
      CHECK(r.exec.prev_edges == edges);

      // Mixed, while it plays.
      auto lanes = m.lanes();
      lanes[0].mix = 0.5f;
      CommandDispatcher<>{dc.commandStack}.submit(new EditLanes{m, lanes});
      p.sync();
      clock.after(5);
      r.g.renderFrames(1);
      CHECK(near(
          r.image(*r.window).at(50, 40),
          opaque([](double c, double s) { return c / 2. + s / 4.; }), 2));

      // One lane less, one more.
      doc.commandStack().undo();
      removeLane(m, m.lanes()[0].id, dc);
      setPattern(m, dc, pattern(m, {"1111"}));
      p.sync();
      clock.after(6);
      r.g.renderFrames(1);
      CHECK(near(
          r.image(*r.window).at(50, 40),
          opaque([](double, double s) { return 255. - s; }), 2));
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      p.g->remove_node(ref);
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    }
    r.g.renderFrames(1);
  });
}

TEST_CASE("Effect sequencer with images: an empty lane shows its input", "[gfx][effects]")
{
  on_backends([](score::Document& doc) {
    auto& dc = doc.context();
    Files file;
    auto& m = make(doc);
    REQUIRE(addLane(m, -1, laneGraphKey(), {}, dc));
    REQUIRE(addLane(m, -1, filter_key, file(half_shader), dc));
    setPattern(m, dc, pattern(m, {"1111", "----"}));
    Renderer r{doc};
    auto shader = make_isf_node(file(plain_shader));
    REQUIRE(shader.node);
    auto source = std::make_shared<exec_node>(r.exec, std::move(shader.node));
    source->add_texture_out();
    {
      player_base p{doc, m, source, r.output(r.window)};
      r.follow(p);
      Clock clock{p};
      clock.after(1);
      r.g.renderFrames(3);
      CHECK(near(r.image(*r.window).at(32, 32), RGBA{51, 102, 204, 255}, 1));

      auto fx = insertEffect(
          *m.graph(m.lanes()[0]), filter_key, file(invert_shader), dc);
      REQUIRE(fx);
      p.sync();
      clock.after(2);
      r.g.renderFrames(2);
      CHECK(near(r.image(*r.window).at(32, 32), RGBA{204, 153, 51, 255}, 1));

      doc.commandStack().undo();
      p.sync();
      clock.after(3);
      r.g.renderFrames(2);
      CHECK(near(r.image(*r.window).at(32, 32), RGBA{51, 102, 204, 255}, 1));
    }
    r.g.renderFrames(1);
  });
}

TEST_CASE("Effect sequencer with images: parallel", "[gfx][effects]")
{
  on_backends([](score::Document& doc) {
    auto& dc = doc.context();
    Files file;
    auto& m = make(doc);
    REQUIRE(addLane(m, -1, filter_key, file(invert_shader), dc));
    REQUIRE(addLane(m, -1, filter_key, file(left_shader), dc));
    m.setRouting(Routing::Parallel);
    setPattern(m, dc, pattern(m, {"-1-1", "--11"}));

    Renderer r{doc};
    auto shader = make_isf_node(file(plain_shader));
    REQUIRE(shader.node);
    auto source = std::make_shared<exec_node>(r.exec, std::move(shader.node));
    source->add_texture_out();
    {
      player_base p{doc, m, source, r.output(r.window)};
      r.follow(p);
      Clock clock{p};
      const RGBA input{51, 102, 204, 255}, inverted{204, 153, 51, 255},
          red{255, 0, 0, 255};
      const auto check = [&](RGBA left, RGBA right) {
        r.g.renderFrames(1);
        const auto img = r.image(*r.window);
        REQUIRE(img.valid());
        INFO(int(img.at(10, 32)[0]) << " " << int(img.at(10, 32)[1]));
        CHECK(near(img.at(10, 32), left, 2));
        INFO(int(img.at(54, 32)[0]) << " " << int(img.at(54, 32)[1]));
        CHECK(near(img.at(54, 32), right, 2));
      };
      clock.before(1);
      r.g.renderFrames(2);
      check(input, input);
      clock.after(1);
      check(inverted, inverted);
      // One that takes no image goes over what is there.
      clock.after(2);
      check(red, input);
      clock.after(3);
      check(red, inverted);

      // One that takes no image leaves the input at its level.
      m.inputLevel->setValue(0.4f);
      p.sync();
      clock.after(4);
      r.g.renderFrames(2);
      check({20, 41, 82, 255}, {20, 41, 82, 255});
      clock.after(5);
      check(inverted, inverted);
      clock.after(6);
      check(red, {20, 41, 82, 255});
      clock.after(7);
      check(red, inverted);
    }
    r.g.renderFrames(1);
  });
}

TEST_CASE("Effect sequencer with images: when the input is seen", "[gfx][effects]")
{
  on_backends([](score::Document& doc) {
    auto& dc = doc.context();
    Files file;
    auto& m = make(doc);
    REQUIRE(addLane(m, -1, filter_key, file(left_of_shader), dc));
    REQUIRE(addLane(m, -1, filter_key, file(invert_shader), dc));
    setPattern(m, dc, pattern(m, {"-1--", "--1-"}));

    Renderer r{doc};
    auto shader = make_isf_node(file(plain_shader));
    REQUIRE(shader.node);
    auto source = std::make_shared<exec_node>(r.exec, std::move(shader.node));
    source->add_texture_out();
    {
      player_base p{doc, m, source, r.output(r.window)};
      r.follow(p);
      Clock clock{p};
      const RGBA input{51, 102, 204, 255}, inverted{204, 153, 51, 255},
          red{255, 0, 0, 255}, none{0, 0, 0, 255};
      double at = 0.;
      const auto check = [&](double step, RGBA left, RGBA right) {
        clock.after(at + step);
        r.g.renderFrames(3);
        const auto img = r.image(*r.window);
        REQUIRE(img.valid());
        INFO("step " << at + step);
        const auto same = [&](int x, RGBA c) {
          const auto seen = img.at(x, 32);
          INFO(x << ": " << int(seen[0]) << " " << int(seen[1]) << " " << int(seen[2]));
          CHECK(std::abs(seen[0] - c[0]) <= 2);
          CHECK(std::abs(seen[1] - c[1]) <= 2);
          CHECK(std::abs(seen[2] - c[2]) <= 2);
        };
        same(10, left);
        same(54, right);
      };
      for(auto routing : {Routing::Series, Routing::Parallel})
      {
        INFO(int(routing));
        m.setRouting(routing);
        const auto set = [&](float level) {
          CommandDispatcher<>{dc.commandStack}.submit(
              new Process::SetControlValue{*m.inputLevel, level});
          p.sync();
        };
        const RGBA faded{20, 41, 82, 255};
        set(0.f);
        check(0, none, none);
        check(1, red, none);
        check(2, inverted, inverted);
        check(3, none, none);
        at += 4.;
        set(0.4f);
        check(0, faded, faded);
        check(1, red, none);
        check(2, inverted, inverted);
        check(3, faded, faded);
        at += 4.;
        set(1.f);
        check(0, input, input);
        check(1, red, none);
        check(2, inverted, inverted);
        at += 4.;
      }
    }
    r.g.renderFrames(1);
  });
}

TEST_CASE("Effect sequencer with images: what is in a lane goes on while it is off", "[gfx][effects]")
{
  on_backends([](score::Document& doc) {
    auto& dc = doc.context();
    auto& m = make(doc);
    REQUIRE(addLane(
        m, -1, filter_key,
        QStringLiteral(GFX_TEST_CORPUS_DIR "/isf-persistent-last-pass-accumulate.fs"),
        dc));
    setPattern(m, dc, pattern(m, {"-1-1"}));

    Renderer r{doc};
    Files file;
    auto shader = make_isf_node(file(plain_shader));
    REQUIRE(shader.node);
    auto source = std::make_shared<exec_node>(r.exec, std::move(shader.node));
    source->add_texture_out();
    {
      player_base p{doc, m, source, r.output(r.window)};
      r.follow(p);
      Clock clock{p};
      // 16 more in each frame since its renderer was made.
      const auto level = [&] { return int(r.image(*r.window).center()[0]); };
      clock.before(1);
      r.g.renderFrames(2);
      clock.after(1);
      r.g.renderFrames(1);
      CHECK(std::abs(level() - 48) <= 3);
      clock.after(2);
      r.g.renderFrames(3);
      CHECK(std::abs(level() - 51) <= 2);
      clock.after(3);
      r.g.renderFrames(1);
      CHECK(std::abs(level() - 112) <= 5);
    }
    r.g.renderFrames(1);
  });
}

TEST_CASE("Effect sequencer with geometries: the same geometry goes through", "[gfx][effects][geometry]")
{
  on_backends([](score::Document& doc) {
    auto& dc = doc.context();
    auto& m = make(doc);
    REQUIRE(addLane(
        m, -1, Metadata<ConcreteKey_k, Gfx::GeometryFilter::Model>::get(),
        QStringLiteral(GFX_TEST_CORPUS_DIR "/syn-geofilter-shift.glsl"), dc));
    setPattern(m, dc, pattern(m, {"-1--"}));

    Renderer r{doc};
    const auto g = square(0.f);
    auto producer = std::make_unique<ProducerNode>();
    producer->geometry = g;
    auto source = std::make_shared<exec_node>(r.exec, std::move(producer));
    source->add_geometry_out();
    auto recorder = std::make_unique<RecorderNode>();
    const auto seen = recorder->seen;
    auto sink = std::make_shared<exec_node>(r.exec, std::move(recorder));
    sink->add_geometry();
    const int32_t end = r.g.register_node(std::make_unique<BufferSinkNode>());
    {
      player_base p{doc, m, source, sink};
      p.before = [&] { r.exec.startTick({}); };
      p.after = [&] {
        r.exec.setEdge({sink->id, 0}, {end, 0}, Process::CableType::ImmediateGlutton);
        r.exec.endTick({});
      };
      Clock clock{p};
      clock.before(1);
      r.g.renderFrames(3);
      CHECK(seen->geometry == g);
      const int made = seen->renderers;

      clock.after(1);
      r.g.renderFrames(1);
      CHECK(seen->geometry.meshes == g.meshes);
      REQUIRE(seen->geometry.filters);
      CHECK(seen->geometry.filters->filters.size() == 1);

      clock.after(2);
      r.g.renderFrames(1);
      CHECK(seen->geometry == g);
      CHECK(seen->renderers == made);

      const auto meshes = [&] {
        return seen->geometry.meshes ? int(seen->geometry.meshes->meshes.size()) : 0;
      };
      const auto set = [&](float level, double at) {
        CommandDispatcher<>{dc.commandStack}.submit(
            new Process::SetControlValue{*m.inputLevel, level});
        p.sync();
        clock.after(at);
        r.g.renderFrames(3);
      };
      set(0.f, 4);
      CHECK(meshes() == 0);
      clock.after(5);
      r.g.renderFrames(1);
      CHECK(seen->geometry.meshes == g.meshes);
      set(0.4f, 8);
      CHECK(seen->geometry == g);
      set(1.f, 12);
      CHECK(seen->geometry == g);
    }
    r.g.unregister_node(end);
    r.g.renderFrames(1);
  });
}

TEST_CASE("Effect sequencer with geometries: an empty lane passes its input", "[gfx][effects][geometry]")
{
  on_backends([](score::Document& doc) {
    auto& dc = doc.context();
    auto& m = make(doc);
    REQUIRE(addLane(m, -1, laneGraphKey(), {}, dc));
    REQUIRE(addLane(
        m, -1, Metadata<ConcreteKey_k, Gfx::GeometryFilter::Model>::get(),
        QStringLiteral(GFX_TEST_CORPUS_DIR "/syn-geofilter-shift.glsl"), dc));
    setPattern(m, dc, pattern(m, {"1111", "----"}));

    Renderer r{doc};
    const auto g = square(0.f);
    auto producer = std::make_unique<ProducerNode>();
    producer->geometry = g;
    auto source = std::make_shared<exec_node>(r.exec, std::move(producer));
    source->add_geometry_out();
    auto recorder = std::make_unique<RecorderNode>();
    const auto seen = recorder->seen;
    auto sink = std::make_shared<exec_node>(r.exec, std::move(recorder));
    sink->add_geometry();
    const int32_t end = r.g.register_node(std::make_unique<BufferSinkNode>());
    {
      player_base p{doc, m, source, sink};
      p.before = [&] { r.exec.startTick({}); };
      p.after = [&] {
        r.exec.setEdge({sink->id, 0}, {end, 0}, Process::CableType::ImmediateGlutton);
        r.exec.endTick({});
      };
      Clock clock{p};
      clock.after(1);
      r.g.renderFrames(3);
      CHECK(seen->geometry == g);
    }
    r.g.unregister_node(end);
    r.g.renderFrames(1);
  });
}

TEST_CASE(
    "Effect sequencer with geometries: lanes and generators added while playing",
    "[gfx][effects][geometry][incremental]")
{
  on_backends([](score::Document& doc) {
    Renderer r{doc};
    using pi = Gfx::port_index;
    const auto cable = Process::CableType::ImmediateGlutton;
    const auto producer = [&](float x) {
      auto n = std::make_unique<ProducerNode>();
      n->geometry = square(x);
      return r.g.register_node(std::move(n));
    };
    const auto draw = [&](const std::vector<Gfx::EdgeSpec>& edges) {
      r.exec.startTick({});
      for(const auto& e : edges)
        r.exec.setEdge(e.first, e.second, e.type);
      r.exec.endTick({});
      r.g.renderFrames(2);
    };
    auto recorder = std::make_unique<RecorderNode>();
    const auto seen = recorder->seen;
    const auto meshes = [&] {
      return seen->geometry.meshes ? int(seen->geometry.meshes->meshes.size()) : 0;
    };

    const int32_t first = producer(-0.5f);
    const int32_t sink = r.g.register_node(std::move(recorder));
    const int32_t end = r.g.register_node(std::make_unique<BufferSinkNode>());
    const Gfx::EdgeSpec last{pi{sink, 0}, pi{end, 0}, cable};
    draw({{pi{first, 0}, pi{sink, 0}, cable}, last});
    CHECK(meshes() == 1);

    // A lane, then a generator in it, which the lane adds to what came in
    auto node = std::make_unique<score::gfx::EffectLaneNode>();
    node->selection = score::gfx::EffectLaneNode::Both;
    const int32_t lane = r.g.register_node(std::move(node));
    draw({{pi{first, 0}, pi{lane, 0}, cable}, {pi{lane, 0}, pi{sink, 0}, cable}, last});
    CHECK(meshes() == 1);

    const int32_t second = producer(0.5f);
    draw(
        {{pi{first, 0}, pi{lane, 0}, cable},
         {pi{second, 0}, pi{lane, 1}, cable},
         {pi{lane, 0}, pi{sink, 0}, cable},
         last});
    CHECK(meshes() == 2);

    // A second lane after the first one, and the first generator goes away
    node = std::make_unique<score::gfx::EffectLaneNode>();
    node->selection = score::gfx::EffectLaneNode::Both;
    const int32_t next = r.g.register_node(std::move(node));
    const int32_t third = producer(0.f);
    draw(
        {{pi{first, 0}, pi{lane, 0}, cable},
         {pi{second, 0}, pi{lane, 1}, cable},
         {pi{lane, 0}, pi{next, 0}, cable},
         {pi{third, 0}, pi{next, 1}, cable},
         {pi{next, 0}, pi{sink, 0}, cable},
         last});
    CHECK(meshes() == 3);

    draw(
        {{pi{second, 0}, pi{lane, 1}, cable},
         {pi{lane, 0}, pi{next, 0}, cable},
         {pi{third, 0}, pi{next, 1}, cable},
         {pi{next, 0}, pi{sink, 0}, cable},
         last});
    CHECK(meshes() == 2);

    draw({});
    for(const int32_t n : {first, second, third, lane, next, sink, end})
      r.g.unregister_node(n);
    r.g.renderFrames(1);
  });
}

TEST_CASE("A bypassed effect sequencer gives the picture it receives", "[gfx][effects][bypass]")
{
  using enum Process::NodeState;
  on_backends([](score::Document& doc) {
    auto& dc = doc.context();
    Files file;
    auto& m = make(doc);
    REQUIRE(addLane(m, -1, filter_key, file(invert_shader), dc));
    REQUIRE(addLane(m, -1, filter_key, file(half_shader), dc));
    setPattern(m, dc, pattern(m, {"1111", "1111"}));

    Renderer r{doc};
    auto shader = make_isf_node(file(plain_shader));
    REQUIRE(shader.node);
    auto source = std::make_shared<exec_node>(r.exec, std::move(shader.node));
    source->add_texture_out();
    {
      player_base p{doc, m, source, r.output(r.window)};
      r.follow(p);
      const RGBA input{51, 102, 204, 255}, played{102, 77, 26, 255};
      const auto check = [&](RGBA expected, const char* when) {
        INFO(when);
        p.sync();
        p.run(0.5 * step);
        r.g.renderFrames(3);
        const auto img = r.image(*r.window);
        REQUIRE(img.valid());
        const auto c = img.at(32, 32);
        INFO(int(c[0]) << " " << int(c[1]) << " " << int(c[2]));
        CHECK(near(c, expected, 2));
      };
      const auto set = [&](Process::ProcessModel& proc, Process::NodeState s) {
        CommandDispatcher<>{dc.commandStack}.submit(new Process::SetNodeState{proc, s});
      };
      check(played, "on");
      const auto edges = r.exec.prev_edges;
      for(auto routing : {Routing::Series, Routing::Parallel})
      {
        m.setRouting(routing);
        set(m, Bypassed);
        check(input, "bypassed");
        set(m, On);
        p.sync();
        p.run(0.5 * step);
      }
      m.setRouting(Routing::Series);
      check(played, "on again");
      CHECK(r.exec.prev_edges == edges);

      // One of its effects
      set(*m.graph(m.lanes()[0]), Bypassed);
      check({26, 51, 102, 255}, "one effect bypassed");
      set(*m.graph(m.lanes()[0]), On);
      check(played, "the effect on again");
      set(m, Muted);
      p.sync();
      p.run(0.5 * step);
      r.g.renderFrames(1);
      CHECK(r.window->input[0]->edges.empty());
    }
    r.g.renderFrames(1);
  });
}

TEST_CASE(
    "Rendered effect sequencers: a control of an effect follows the step velocity",
    "[gfx][effects]")
{
  on_backends([](score::Document& doc) {
    auto& dc = doc.context();
    Files file;
    const auto check = [&](Model& m, const UuidKey<Process::ProcessModel>& key,
                           const QString& path, const char* name, ossia::node_ptr source,
                           ossia::node_ptr sink, Renderer& r, auto&& seen) {
      REQUIRE(addLane(m, -1, key, path, dc));
      auto& nodal = safe_cast<Nodal::Model&>(*m.graph(m.lanes()[0]));
      const auto ports = stepPorts(nodal);
      REQUIRE(ports[3]);
      auto from = nodal.portsNode(true)->find(ports[3]->id());
      REQUIRE(from);
      auto& control = score::test::control_named(effect_in(m, m.lanes()[0]), name);
      auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
      CommandDispatcher<>{dc.commandStack}.submit(new Dataflow::CreateCable{
          model, getStrongId(model.cables), Process::CableType::ImmediateGlutton, *from,
          control});
      auto p0 = pattern(m, {"-1-1"});
      p0.lanes[0].trigs[1].velocity = 0.25f;
      p0.lanes[0].trigs[3].velocity = 0.75f;
      setPattern(m, dc, std::move(p0));

      player_base p{doc, m, std::move(source), std::move(sink)};
      r.follow(p);
      const int32_t end = r.g.register_node(std::make_unique<BufferSinkNode>());
      if(p.sink->root_inputs()[0]->which() == ossia::geometry_port::which)
        p.after = [&, id = static_cast<exec_node&>(*p.sink).id] {
          r.exec.setEdge({id, 0}, {end, 0}, Process::CableType::ImmediateGlutton);
          r.exec.endTick({});
        };
      Clock clock{p};
      clock.before(1);
      r.g.renderFrames(3);
      clock.after(1);
      r.g.renderFrames(2);
      CHECK(std::abs(seen() - 0.25f) < 0.01f);
      clock.after(3);
      r.g.renderFrames(2);
      CHECK(std::abs(seen() - 0.75f) < 0.01f);
      if(p.sink->root_inputs()[0]->which() == ossia::texture_port::which)
      {
        // Without its cable, the lane is seen in full
        const auto mix = nodal.innerPort(*mixPort(nodal));
        REQUIRE(mix->cables().size() == 1);
        CommandDispatcher<>{dc.commandStack}.submit(
            new Dataflow::RemoveCable{model, mix->cables()[0].find(dc)});
        p.sync();
        clock.after(7);
        r.g.renderFrames(2);
        CHECK(std::abs(seen() - std::sqrt(0.75f)) < 0.01f);
      }
      r.g.unregister_node(end);
    };

    Renderer r{doc};
    {
      auto shader = make_isf_node(file(black_shader));
      auto source = std::make_shared<exec_node>(r.exec, std::move(shader.node));
      source->add_texture_out();
      check(
          make(doc), filter_key, file(level_shader), "level", source,
          r.output(r.window), r,
          // Over black, and the velocity is the mix of the lane too.
          [&] { return std::sqrt(r.image(*r.window).at(50, 40)[0] / 255.f); });
    }
    {
      auto producer = std::make_unique<ProducerNode>();
      producer->geometry = square(0.f);
      auto source = std::make_shared<exec_node>(r.exec, std::move(producer));
      source->add_geometry_out();
      auto recorder = std::make_unique<RecorderNode>();
      const auto& rec = *recorder;
      auto sink = std::make_shared<exec_node>(r.exec, std::move(recorder));
      sink->add_geometry();
      check(
          make(doc),
          Metadata<ConcreteKey_k, Gfx::GeometryFilter::Model>::get(),
          QStringLiteral(GFX_TEST_CORPUS_DIR "/syn-geofilter-shift.glsl"), "shift", source,
          sink, r, [&] {
        REQUIRE(!rec.renderedNodes.empty());
        for(auto n : rec.renderedNodes.begin()->first->nodes)
          if(auto filter = dynamic_cast<score::gfx::GeometryFilterNode*>(n))
            return *static_cast<float*>(filter->input[1]->value);
        return -1.f;
      });
    }
    r.g.renderFrames(1);
  });
}
