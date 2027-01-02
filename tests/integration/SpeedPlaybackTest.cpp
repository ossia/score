// A document whose speeds are written from another thread, through their
// addresses, at any moment and with any value.

#include <Process/Dataflow/Port.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Audio/Settings/Model.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <JS/Qml/EditContext.hpp>
#include <Midi/MidiProcess.hpp>
#include <Patternist/PatternModel.hpp>

#include <core/document/Document.hpp>

#include <ossia/math/safe_math.hpp>
#include <ossia/network/base/parameter.hpp>

#include <QJSEngine>
#include <QJsonDocument>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/OfflinePlayback.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Recording.hpp>
#include <score_test/Scriptable.hpp>

#include <atomic>
#include <chrono>
#include <limits>
#include <random>
#include <thread>

namespace
{
struct Piece
{
  score::Document* doc{};
  QTemporaryDir dir;
  QJSEngine engine;
  JS::EditJsContext* api = new JS::EditJsContext;
  std::vector<ossia::net::parameter_base*> speeds;

  explicit Piece(const score::GUIApplicationContext& ctx)
  {
    auto& set = ctx.settings<Audio::Settings::Model>();
    set.setRate(48000);
    set.setBufferSize(512);
    set.changed();
    doc = score::test::new_document(ctx);
    REQUIRE(doc);
    score::test::write_ramp_wav(dir.filePath("ramp.wav"), 48000, 48000);
    engine.globalObject().setProperty("Score", engine.newQObject(api));
    engine.globalObject().setProperty("file", dir.filePath("ramp.wav"));
    const auto id = [&]<typename T>(const char* name, T*) {
      engine.globalObject().setProperty(
          name, QString::fromUtf8(
                    score::uuids::toByteArray(Metadata<ConcreteKey_k, T>::get().impl())));
    };
    id("notes", (Midi::ProcessModel*)nullptr);
    id("pattern", (Patternist::ProcessModel*)nullptr);
    run(R"JS(
var root = Score.rootInterval();
var sound = "63174570-d608-44bf-a9cb-e6f5a11f73cc";
var curve = "d2a67bd8-5d3f-404e-b6e9-e350cf2a833f";
['A', 'B', 'C'].forEach(s => Score.addScene(root, s));
for(let i = 0; i < 6; i++)
  Score.addSceneMarker(root, i % 3, 700 + 1300 * i);

function fill(itv, i) {
  Score.createProcess(itv, sound, file);
  if(i % 2) Score.createProcess(itv, curve, "");
  if(i % 3 == 0) Score.createProcess(itv, notes, "");
  if(i % 4 == 0) Score.createProcess(itv, pattern, "");
}

var track = Score.createTrack(root);
for(let i = 0; i < 8; i++) {
  const c = Score.createClip(track, i * 1100, 1000 + 200 * (i % 2));
  fill(Score.content(c), i);
  Score.set(c, {fadeIn: 100 * (i % 3), fadeOut: 80 * (i % 2), end: ['stop', 'loop', 'hold'][i % 3]});
}

var launcher = Score.createLauncher(root);
Score.addLane(launcher, 'one'); Score.addLane(launcher, 'two');
var cells = [];
for(let l = 0; l < 2; l++)
  for(let s = 0; s < 3; s++) {
    const c = Score.createClip(launcher, l, s, 300 + 250 * s);
    fill(Score.content(c), l + s);
    Score.set(c, {quantize: [0, 1, 4][s], legato: s == 1});
    cells.push(c);
  }

var sequencer = Score.createProcess(root, 'Effect sequencer', '');
Score.addLane(sequencer, {process: 'Smooth'});
Score.addLane(sequencer, {process: 'Smooth'});
Score.createProcess(root, pattern, '');
var rack = Score.createProcess(root, 'Note rack', '');
Score.addPad(rack, {process: 'Smooth', note: 60});
Score.createProcess(root, 'Messages', '');

var box = Score.createBox(root, 500, 4000, 0.3);
var inner = Score.createTrack(box);
for(let i = 0; i < 3; i++)
  fill(Score.content(Score.createClip(inner, i * 900, 800)), i);
)JS");
    auto& root = score::test::base_interval(*doc);
    add_speed(root);
    for(auto* itv : root.findChildren<Scenario::IntervalModel*>())
      add_speed(*itv);
    REQUIRE(speeds.size() > 1);
  }

  void run(const QString& code)
  {
    const auto res = engine.evaluate(code);
    INFO(
        res.property("lineNumber").toInt() << ": " << res.toString().toStdString());
    REQUIRE(!res.isError());
  }

  void add_speed(const Scenario::IntervalModel& itv)
  {
    auto& tree = doc->context().plugin<LocalTree::DocumentPlugin>().device();
    const auto visit = [&](auto& self, const ossia::net::node_base& n) -> void {
      if(n.get_name() == "speed" && n.get_parameter()
         && !ossia::contains(speeds, n.get_parameter()))
        speeds.push_back(n.get_parameter());
      for(auto& c : n.children())
        self(self, *c);
    };
    visit(visit, tree.get_root_node());
  }

  static float any(std::mt19937_64& rng)
  {
    static constexpr float limit = std::numeric_limits<float>::infinity();
    static constexpr float all[]{
        0.f,  1.f,   1.f,    1.f,     -1.f,  -1.f,  0.5f,  -0.5f, 0.001f, 5.f,
        20.f, -20.f, 1000.f, -1000.f, 1e-40f, 1e30f, -1e30f, limit, -limit,
        std::numeric_limits<float>::quiet_NaN()};
    return all[rng() % std::size(all)];
  }
};
}

TEST_CASE("Speeds written through their addresses", "[integration][speed]")
{
  const int seed = GENERATE(range(0, 6));
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    std::mt19937_64 rng{unsigned(seed)};
    score::test::OfflinePlayback play{*p.doc};
    double max = 0.;
    bool finite = true;
    const auto run = [&](int buffers) {
      for(int i = 0; i < buffers; i++)
      {
        play.asAudio([&] { play.tick(); });
        for(float x : play.last())
        {
          finite &= ossia::safe_isfinite(x);
          max = std::max(max, double(std::abs(x)));
        }
        QApplication::processEvents();
      }
    };
    for(int i = 0; i < 300; i++)
    {
      if(rng() % 2)
      {
        auto& s = *p.speeds[rng() % p.speeds.size()];
        const float v = Piece::any(rng);
        std::thread{[&] { s.push_value(v); }}.join();
      }
      if(rng() % 6 == 0)
        p.run(QStringLiteral("Score.launch(cells[%1])").arg(rng() % 6));
      if(rng() % 12 == 0)
        p.run(QStringLiteral("Score.launchScene(root, %1)").arg(rng() % 3));
      if(rng() % 40 == 0)
        p.run(QStringLiteral("Score.stop(cells[%1])").arg(rng() % 6));
      run(1 + rng() % 3);
    }
    CHECK(finite);
    CHECK(max > 0.);
    CHECK(max < 0.5);
    for(auto s : p.speeds)
      std::thread{[&] { s->push_value(1.f); }}.join();
    QApplication::processEvents();
    const auto before = play.interval().get_date();
    run(20);
    CHECK(play.interval().get_date() > before);
  });
}

TEST_CASE("Speeds written all along while a document plays", "[integration][speed]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    Piece p{ctx};
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    for(int pass = 0; pass < 2; pass++)
    {
      p.run("Score.play()");
      REQUIRE(score::test::spin_until([&] { return exec.has_execution(); }));
      std::atomic_bool go{true};
      std::thread remote{[&] {
        std::mt19937_64 rng{unsigned(pass)};
        while(go)
        {
          p.speeds[rng() % p.speeds.size()]->push_value(Piece::any(rng));
          std::this_thread::sleep_for(std::chrono::microseconds(200 + rng() % 3000));
        }
      }};
      for(int i = 0; i < 30; i++)
      {
        p.run(QStringLiteral("Score.launch(cells[%1])").arg(i % 6));
        score::test::spin(100);
      }
      p.run("Score.stop()");
      score::test::spin(200);
      go = false;
      remote.join();
      CHECK(score::test::spin_until([&] { return !exec.has_execution(); }));
    }
    CHECK(score::test::save_as_json(*p.doc).size() > 100);
    CHECK(!QJsonDocument::fromJson(score::test::save_as_json(*p.doc)).isNull());
  });
}
