// A pad of the note rack that has an instrument, a shader, a geometry and a
// value process at once, played by notes up to what is heard and the pixels.

#include "GfxEffectLaneRig.hpp"

#include <Gfx/Filter/Process.hpp>
#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/GfxExecNode.hpp>
#include <Gfx/Graph/BackgroundNode.hpp>
#include <Gfx/Settings/Model.hpp>
#include <Gfx/TexturePort.hpp>
#include <Gfx/Video/Process.hpp>
#include <Gfx/Widgets/TexturePreview.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <EffectSequencer/LaneChain.hpp>
#include <Nodal/Process.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QThread>

#include <NoteRack/PadEvents.hpp>
#include <NoteRack/PadPorts.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <score_test/App.hpp>
#include <score_test/Gfx.hpp>
#include <score_test/GfxBufferSink.hpp>
#include <score_test/NoteRack.hpp>

using namespace score::test::gfx;
using namespace score::test::rack;
using namespace NoteRack;
using Catch::Approx;
using RGBA = std::array<uint8_t, 4>;

namespace
{
const Key isf_key = Metadata<ConcreteKey_k, Gfx::Filter::Model>::get();
#if defined(SCORE_TEST_THREEDIM)
const Key cube = Key::fromString(QString{"1e923d52-3494-49e8-8698-b001405000da"});
#endif

QString solid(const char* color)
{
  return QStringLiteral(R"_(/*{ "ISFVSN": "2", "INPUTS": [] }*/
void main() { gl_FragColor = vec4(%1, 1.); }
)_")
      .arg(QString::fromUtf8(color));
}
constexpr RGBA red{255, 0, 0, 255}, green{0, 255, 0, 255}, nothing{0, 0, 0, 255};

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

struct Window
{
  score::gfx::BackgroundNode* node{};
  std::shared_ptr<exec_node> exec;

  explicit Window(Gfx::DocumentPlugin& plug)
  {
    auto n = std::make_unique<score::gfx::BackgroundNode>();
    n->shared_readback = std::make_shared<QRhiReadbackResult>();
    n->setSize(QSize{64, 64});
    node = n.get();
    exec = std::make_shared<exec_node>(plug.exec, std::move(n));
    exec->add_texture();
  }
  RGBA color() const
  {
    const auto& rb = *node->shared_readback;
    ReadbackImage img;
    img.width = rb.pixelSize.width();
    img.height = rb.pixelSize.height();
    img.bytes = rb.data;
    REQUIRE(img.valid());
    return img.at(32, 32);
  }
};

struct gfx_player
{
  Gfx::DocumentPlugin& plug;
  Gfx::GfxContext& g = plug.context;
  player r;

  gfx_player(score::Document& doc, Model& m)
      : plug{doc.context().plugin<Gfx::DocumentPlugin>()}
      , r{doc, m}
  {
    r.before = [this] { plug.exec.startTick({}); };
    r.after = [this] { plug.exec.endTick({}); };
  }

  Window window(const Process::Outlet* o)
  {
    REQUIRE(o);
    Window w{plug};
    r.connect(*o, w.exec, w.exec->root_inputs()[0]);
    r.output_of(o->id().val()).node = w.exec;
    return w;
  }
  void draw(int buffers, int frames = 1)
  {
    r.run(buffers);
    g.renderFrames(frames);
  }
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
}

TEST_CASE("Note rack: one pad makes sound, values and images", "[gfx][noterack]")
{
  on_backends([](score::Document& doc) {
    auto& dc = doc.context();
    auto& m = make_rack(doc);
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    REQUIRE(insertInPad(m, a, isf_key, solid("1., 0., 0."), dc));
    const auto b = addPad(m, -1, 38, isf_key, solid("0., 1., 0."), dc);
    REQUIRE(b != 0);

    const auto ports = padPorts(*m.graph(*m.pad(a)));
    CHECK(ports.of(PortType::Audio).size() == 1);
    CHECK(ports.of(PortType::Message).size() == 1);
    CHECK(ports.of(PortType::Texture).size() == 1);
    REQUIRE(m.outletList().main(PortType::Texture));
    CHECK(m.outlets().size() == 3);
    {
      gfx_player p{doc, m};
      auto& r = p.r;
      auto w = p.window(m.outletList().main(PortType::Texture));
      p.draw(2, 3);
      CHECK(near(w.color(), nothing, 1));

      const auto hit = r.frames + 100;
      r.on(36, 100, 90);
      p.draw(2);
      CHECK(near(w.color(), red, 1));
      auto& audio = r.main(PortType::Audio).audio;
      CHECK(audio[hit - 1] == 0.);
      CHECK(audio[hit] == Approx(0.5));
      REQUIRE(!r.main(PortType::Message).values.empty());
      CHECK(ossia::convert<int>(r.main(PortType::Message).values.back().second) == 90);

      // The image goes with the note, the sound goes on.
      const auto edges = p.plug.exec.prev_edges;
      r.off(36);
      p.draw(2);
      CHECK(near(w.color(), nothing, 1));
      CHECK(audio.back() == Approx(0.5));
      CHECK(p.plug.exec.prev_edges == edges);

      // Later pads are over the ones before.
      r.on(36);
      r.on(38);
      p.draw(2);
      CHECK(near(w.color(), green, 1));
      r.off(38);
      p.draw(2);
      CHECK(near(w.color(), red, 1));

      // The image of a pad leaves for its own outlet, alone.
      addPadOutlet(m, a, PortType::Texture, dc);
      r.sync();
      auto own = p.window(m.outletList().own(a, PortType::Texture));
      p.draw(2, 3);
      CHECK(near(w.color(), nothing, 1));
      CHECK(near(own.color(), red, 1));
      CHECK(audio.back() == Approx(0.5));
    }
  });
}

namespace
{
void cable(score::Document& doc, const Process::Outlet& from, const Process::Inlet& to)
{
  auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
  CommandDispatcher<>{doc.context().commandStack}.submit(new Dataflow::CreateCable{
      model, getStrongId(model.cables), Process::CableType::ImmediateGlutton, from, to});
}

//! From an event of the pad to a control of a process in it.
void cable(
    score::Document& doc, const Model& m, int32_t pad, ossia::rack_event kind,
    const Process::Inlet& to)
{
  const auto graph = qobject_cast<const Nodal::Model*>(m.graph(*m.pad(pad)));
  REQUIRE(graph);
  const auto from = qobject_cast<const Process::Outlet*>(
      graph->innerPort(*eventPorts(*graph)[int(kind)]));
  REQUIRE(from);
  cable(doc, *from, to);
}

const Process::ProcessModel* child(const Model& m, int32_t pad, const Key& key)
{
  for(auto& p : m.graph(*m.pad(pad))->asHost()->childProcesses())
    if(p.concreteKey() == key)
      return &p;
  return nullptr;
}
}

TEST_CASE("Note rack: one note for a sound and an image", "[gfx][noterack]")
{
  on_backends([](score::Document& doc) {
    auto& dc = doc.context();
    auto& m = make_rack(doc);
    const auto a = addPad(m, -1, 36, js_key, bell(0.5), dc);
    const auto source = m.pad(a)->source;
    const auto level = QStringLiteral(R"_(/*{ "ISFVSN": "2", "INPUTS": [
  { "NAME": "level", "TYPE": "float", "DEFAULT": 0.0, "MIN": 0.0, "MAX": 1.0 } ] }*/
void main() { gl_FragColor = vec4(%1, 0., 1.); }
)_");
    REQUIRE(placeInPad(m, a, {isf_key, level.arg("level, 0.")}, dc));
    REQUIRE(m.graph(*m.pad(a))->asHost()->childProcesses().size() == 4);
    CHECK(m.pad(a)->source == source);
    // Another image takes the place of the image, which something controls
    cable(doc, *child(m, a, js_key)->outlets().at(1), *child(m, a, isf_key)->inlets().front());
    REQUIRE(placeInPad(m, a, {isf_key, level.arg("0., level")}, dc));
    REQUIRE(m.graph(*m.pad(a))->asHost()->childProcesses().size() == 4);
    CHECK(m.pad(a)->source == source);
    const auto shader = child(m, a, isf_key);
    REQUIRE(shader);
    cable(doc, m, a, ossia::rack_event::velocity, *shader->inlets().front());
    {
      gfx_player p{doc, m};
      auto& r = p.r;
      auto w = p.window(m.outletList().main(PortType::Texture));
      p.draw(2, 3);
      CHECK(near(w.color(), nothing, 1));
      // In the frame that follows the buffer of the hit
      for(const int v : {127, 64, 100})
      {
        r.on(36, 10, v);
        p.draw(1, 1);
        CHECK(near(w.color(), RGBA{0, uint8_t(std::lround(v * 255 / 127.)), 0, 255}, 1));
        CHECK(r.main(PortType::Audio).audio.back() == Approx(0.5));
        r.off(36);
        p.draw(2, 2);
        CHECK(near(w.color(), nothing, 1));
      }
    }
  });
}

TEST_CASE("Note rack: a hit shorter than a frame shows one", "[gfx][noterack]")
{
  on_backends([](score::Document& doc) {
    auto& dc = doc.context();
    auto& m = make_rack(doc);
    const auto a = addPad(m, -1, 36, isf_key, solid("1., 0., 0."), dc);
    {
      gfx_player p{doc, m};
      auto& r = p.r;
      auto w = p.window(m.outletList().main(PortType::Texture));
      p.draw(2, 3);
      CHECK(near(w.color(), nothing, 1));

      // Several buffers pass before the frame.
      r.on(36, 10);
      r.off(36, 20);
      p.draw(6);
      CHECK(near(w.color(), red, 1));
      p.draw(1);
      CHECK(near(w.color(), nothing, 1));

      r.on(36, 10);
      r.off(36, 10);
      p.draw(1);
      CHECK(near(w.color(), red, 1));
      p.draw(1);
      CHECK(near(w.color(), nothing, 1));

      auto pad = *m.pad(a);
      pad.gate = Gate::Toggle;
      setPad(m, pad, dc);
      r.sync();
      r.on(36, 10);
      r.off(36, 20);
      p.draw(2);
      CHECK(near(w.color(), red, 1));
      p.draw(3);
      CHECK(near(w.color(), red, 1));
      // The hit that closes shows nothing more.
      r.on(36, 10);
      r.off(36, 20);
      p.draw(2);
      CHECK(near(w.color(), nothing, 1));
    }
  });
}

TEST_CASE("Note rack: an image starts at each hit", "[gfx][noterack][time]")
{
  on_backends([](score::Document& doc) {
    auto& dc = doc.context();
    auto& m = make_rack(doc);
    // One is one second
    const auto a = addPad(m, -1, 36, isf_key, solid("TIME / 4., 0., 0."), dc);
    {
      gfx_player p{doc, m};
      p.g.setStepRate(0.);
      auto& r = p.r;
      auto w = p.window(m.outletList().main(PortType::Texture));
      const auto buffers = [&](double s) { return int(s * r.st.sampleRate / r.buffer); };
      const auto shown = [&] { return w.color()[0] * 4. / 255.; };
      p.draw(buffers(1.), 3);
      r.on(36, 10);
      p.draw(1);
      CHECK(shown() == Approx(0.).margin(0.02));
      p.draw(buffers(0.5));
      CHECK(shown() == Approx(0.5).margin(0.03));
      // Again, while it is there
      r.on(36, 10);
      p.draw(2);
      CHECK(shown() == Approx(0.).margin(0.03));
      p.draw(buffers(1.));
      CHECK(shown() == Approx(1.).margin(0.03));
      // Moving the score does not move it
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      r.plug.baseScenario()->baseInterval().OSSIAInterval()->transport(
          ossia::time_value{int64_t(20 * ossia::flicks_per_second<double>)});
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
      p.draw(buffers(0.5));
      CHECK(shown() == Approx(1.5).margin(0.03));
      r.off(36);
      r.off(36);
      p.draw(buffers(0.5));
      CHECK(near(w.color(), nothing, 1));
      r.on(36, 10);
      p.draw(1);
      CHECK(shown() == Approx(0.).margin(0.02));
      p.draw(buffers(0.25));
      CHECK(shown() == Approx(0.25).margin(0.03));
    }
    auto pad = *m.pad(a);
    pad.runsFreely = true;
    setPad(m, pad, dc);
    {
      gfx_player p{doc, m};
      p.g.setStepRate(0.);
      auto& r = p.r;
      auto w = p.window(m.outletList().main(PortType::Texture));
      const auto buffers = [&](double s) { return int(s * r.st.sampleRate / r.buffer); };
      const auto shown = [&] { return w.color()[0] * 4. / 255.; };
      p.draw(buffers(1.), 3);
      r.on(36, 10);
      p.draw(1);
      CHECK(shown() == Approx(1.).margin(0.03));
      // While it plays
      pad.runsFreely = false;
      setPad(m, pad, dc);
      r.sync();
      p.draw(2);
      CHECK(shown() == Approx(0.).margin(0.03));
      p.draw(buffers(0.5));
      CHECK(shown() == Approx(0.5).margin(0.03));
      pad.runsFreely = true;
      setPad(m, pad, dc);
      r.sync();
      p.draw(2);
      CHECK(shown() == Approx(1.5).margin(0.05));
    }
  });
}

TEST_CASE("Note rack: the preview of its images is what is seen", "[gfx][noterack][preview]")
{
  const bool window = GENERATE(true, false);
  CAPTURE(window);
  on_backends([&](score::Document& doc) {
    auto& dc = doc.context();
    auto& m = make_rack(doc);
    addPad(m, -1, 36, isf_key, solid("1., 0., 0."), dc);
    addPad(m, -1, 38, isf_key, solid("0., 1., 0."), dc);
    addPad(m, -1, 40, isf_key, solid("1., 1., 0."), dc);
    const auto outlet
        = qobject_cast<const Gfx::TextureOutlet*>(m.outletList().main(PortType::Texture));
    REQUIRE(outlet);
    gfx_player p{doc, m};
    auto& r = p.r;
    std::optional<Window> w;
    if(window)
      w.emplace(p.window(outlet));
    p.draw(2, 3);

    Gfx::TexturePreview preview;
    preview.attach(&p.g, outlet->graphicsPort(), QSize{32, 32});
    const auto shown = [&] {
      QImage img;
      for(int i = 0; i < 6; i++)
      {
        p.draw(1);
        preview.setProducer(outlet->graphicsPort());
        p.g.renderFrames(1);
        img = preview.image();
      }
      const QColor c = img.isNull() ? QColor{Qt::black} : img.pixelColor(16, 16);
      return RGBA{uint8_t(c.red()), uint8_t(c.green()), uint8_t(c.blue()), 255};
    };
    CHECK(near(shown(), RGBA{0, 0, 0, 255}, 1));
    for(const auto& [note, color] : {std::pair{36, red}, std::pair{38, green}})
    {
      CAPTURE(note);
      r.on(note);
      CHECK(near(shown(), color, 1));
      if(w)
        CHECK(near(w->color(), color, 1));
      r.off(note);
      CHECK(near(shown(), RGBA{0, 0, 0, 255}, 1));
    }
    // The later pad is above
    r.on(36);
    r.on(38);
    CHECK(near(shown(), green, 1));
    r.off(38);
    CHECK(near(shown(), red, 1));
  });
}

namespace
{
constexpr int video_rate = 10;
//! Each frame is a grey, lighter than the one before by the same amount.
QString write_video(const QString& path, int frames)
{
  constexpr int size = 64;
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  f.write(QStringLiteral("YUV4MPEG2 W%1 H%1 F%2:1 Ip A1:1 C420jpeg\n")
              .arg(size)
              .arg(video_rate)
              .toLatin1());
  for(int i = 0; i < frames; i++)
  {
    f.write("FRAME\n");
    f.write(QByteArray(size * size, char(16 + 5 * i)));
    f.write(QByteArray(size * size / 2, char(128)));
  }
  return path;
}
}

TEST_CASE("Note rack: a video starts at each hit", "[gfx][noterack][time][video]")
{
  QTemporaryDir dir;
  const auto path = write_video(dir.filePath("steps.y4m"), 40);
  on_backends([&](score::Document& doc) {
    auto& dc = doc.context();
    auto& m = make_rack(doc);
    const auto a = addPad(
        m, -1, 36, Metadata<ConcreteKey_k, Gfx::Video::Model>::get(), path, dc);
    REQUIRE(a);
    gfx_player p{doc, m};
    p.g.setStepRate(0.);
    auto& r = p.r;
    auto w = p.window(m.outletList().main(PortType::Texture));
    const auto buffers = [&](double s) { return int(s * r.st.sampleRate / r.buffer); };
    const auto frame = [&] {
      return int(std::lround((w.color()[0] * 219. / 255.) / 5.));
    };
    // At the pace of the clock, which the video follows between two buffers. Returns
    // the earliest frame shown.
    const auto play = [&](double seconds) {
      QElapsedTimer t;
      t.start();
      int first = 1000;
      const int count = buffers(seconds);
      for(int i = 0; i < count; i++)
      {
        p.r.run(1);
        if(i % 4 == 3)
        {
          p.g.renderFrames(1);
          first = std::min(first, frame());
        }
        const auto next = qint64(1000. * (i + 1) * r.buffer / r.st.sampleRate);
        if(const auto now = t.elapsed(); now < next)
          QThread::msleep(next - now);
      }
      return first;
    };
    play(1.2);
    CHECK(near(w.color(), nothing, 1));
    for(int hit = 0; hit < 3; hit++)
    {
      CAPTURE(hit);
      r.on(36, 10);
      CHECK(play(0.4) <= 2);
      play(0.4);
      CHECK(frame() == Approx(8).margin(2));
      if(hit != 1)
      {
        r.off(36);
        play(0.5);
        CHECK(near(w.color(), nothing, 1));
      }
    }
  });
}

#if defined(SCORE_TEST_THREEDIM)
TEST_CASE("Note rack: geometries go with the notes", "[gfx][noterack][geometry]")
{
  on_backends([](score::Document& doc) {
    auto& dc = doc.context();
    auto& m = make_rack(doc);
    REQUIRE(addPad(m, -1, 36, cube, {}, dc));
    const auto b = addPad(m, -1, 38, js_key, bell(0.5), dc);
    REQUIRE(insertInPad(m, b, cube, {}, dc));
    REQUIRE(m.outletList().main(PortType::Geometry));
    {
      gfx_player p{doc, m};
      auto& r = p.r;
      auto recorder = std::make_unique<RecorderNode>();
      const auto seen = recorder->seen;
      auto sink = std::make_shared<exec_node>(p.plug.exec, std::move(recorder));
      sink->add_geometry();
      auto& out = *m.outletList().main(PortType::Geometry);
      r.connect(out, sink, sink->root_inputs()[0]);
      r.output_of(out.id().val()).node = sink;
      const int32_t end = p.g.register_node(std::make_unique<BufferSinkNode>());
      r.after = [&] {
        p.plug.exec.setEdge(
            {sink->id, 0}, {end, 0}, Process::CableType::ImmediateGlutton);
        p.plug.exec.endTick({});
      };
      const auto shown = [&] {
        return (seen->geometry.meshes && !seen->geometry.meshes->meshes.empty())
               || seen->scene.state;
      };
      p.draw(2, 3);
      CHECK_FALSE(shown());
      r.on(38, 10);
      p.draw(2, 2);
      CHECK(shown());
      CHECK(r.main(PortType::Audio).audio.back() == Approx(0.5));
      r.off(38);
      p.draw(2, 2);
      CHECK_FALSE(shown());
      r.on(36, 10);
      r.off(36, 20);
      // A script that runs in this thread handles its events, the timer of the
      // renderer among them: the frame may be drawn before the last buffer.
      const int before = seen->frames;
      p.draw(4, 1);
      CHECK(seen->frames > before);
      p.draw(1, 1);
      CHECK_FALSE(shown());
      r.outputs.clear();
      p.g.unregister_node(end);
    }
  });
}

TEST_CASE("Note rack: an event controls a geometry", "[gfx][noterack][geometry]")
{
  on_backends([](score::Document& doc) {
    auto& dc = doc.context();
    auto& m = make_rack(doc);
    const auto a = addPad(m, -1, 36, cube, {}, dc);
    REQUIRE(a);
    cable(
        doc, m, a, ossia::rack_event::velocity, *child(m, a, cube)->inlets().at(2));
    {
      gfx_player p{doc, m};
      auto& r = p.r;
      auto recorder = std::make_unique<RecorderNode>();
      const auto seen = recorder->seen;
      auto sink = std::make_shared<exec_node>(p.plug.exec, std::move(recorder));
      sink->add_geometry();
      auto& out = *m.outletList().main(PortType::Geometry);
      r.connect(out, sink, sink->root_inputs()[0]);
      r.output_of(out.id().val()).node = sink;
      const int32_t end = p.g.register_node(std::make_unique<BufferSinkNode>());
      r.after = [&] {
        p.plug.exec.setEdge(
            {sink->id, 0}, {end, 0}, Process::CableType::ImmediateGlutton);
        p.plug.exec.endTick({});
      };
      p.draw(2, 3);
      for(const int v : {64, 127, 100})
      {
        seen->transform.reset();
        r.on(36, 10, v);
        p.draw(1, 1);
        REQUIRE(seen->geometry.meshes);
        CHECK(seen->geometry.meshes->meshes.size() == 1);
        REQUIRE(seen->transform);
        CHECK(seen->transform->matrix[0] == Approx(v / 127.).margin(1e-4));
        r.off(36);
        p.draw(2, 2);
      }
      r.outputs.clear();
      p.g.unregister_node(end);
    }
  });
}
#endif
