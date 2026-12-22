// Exercise the real Javascript execution factory and GPU renderer, with an
// offscreen RHI output as in ShaderSweep. No transport clock runs: ticks are
// stepped explicitly so a late renderer cannot accidentally receive a fresh
// control update instead of restoring the retained snapshot.
#include <Process/Dataflow/Port.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/Graph/BackgroundNode.hpp>
#include <Gfx/Settings/Model.hpp>
#include <JS/Commands/EditScript.hpp>

#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>

#include <core/command/CommandStack.hpp>

#include <ossia/audio/audio_tick.hpp>
#include <ossia/dataflow/execution_state.hpp>

#include <QImage>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/JsGpu.hpp>

#include <memory>
#include <thread>
#include <vector>

namespace
{
using score::test::scoped_env;

void deliverUiMessages()
{
  QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
}

Process::ControlInlet& control(JS::ProcessModel& process, const QString& name)
{
  for(auto* inlet : process.inlets())
    if(inlet->name() == name)
      if(auto* result = qobject_cast<Process::ControlInlet*>(inlet))
        return *result;
  FAIL("Javascript control was not created: " << name.toStdString());
  throw std::runtime_error{"missing control"};
}

void checkFrame(const QRhiReadbackResult& readback, const QColor& expected)
{
  REQUIRE(readback.pixelSize == QSize{64, 64});
  REQUIRE(readback.data.size() == 64 * 64 * 4);
  const QImage image{
      reinterpret_cast<const unsigned char*>(readback.data.constData()), 64, 64, 64 * 4,
      QImage::Format_RGBA8888};
  // The rendered colour encodes both the retained control and impulse count;
  // no font, OCR or cross-library signal-pointer comparison is involved.
  for(const QPoint point : {QPoint{8, 8}, QPoint{32, 32}, QPoint{55, 55}})
  {
    const auto pixel = image.pixelColor(point);
    CAPTURE(pixel.red(), pixel.green(), pixel.blue(), pixel.alpha());
    CHECK(pixel.red() == expected.red());
    CHECK(pixel.green() == expected.green());
    CHECK(pixel.blue() == expected.blue());
    CHECK(pixel.alpha() == 255);
  }
}
}

TEST_CASE(
    "Javascript GPU renderers restore controls and deliver their snapshot once",
    "[integration][js][gpu][gui]")
{
#if !defined(SCORE_HAS_GPU_JS) || defined(QT_NO_OPENGL)
  SKIP("Javascript GPU execution and Qt OpenGL support are required");
#else
  if(qEnvironmentVariable("QT_QUICK_BACKEND") == QStringLiteral("software")
     || qEnvironmentVariable("QSG_RHI_BACKEND") == QStringLiteral("software"))
    SKIP("The software Qt Quick renderer cannot exercise Javascript GPU rendering");

  bool lateRenderer = false;
  SECTION("renderer created before the first execution tick") { }
  SECTION("renderer created after controls ran while playback is stopped")
  {
    lateRenderer = true;
  }

  QTemporaryDir settings;
  REQUIRE(settings.isValid());
  scoped_env config{"XDG_CONFIG_HOME", settings.path().toUtf8()};
  scoped_env backend{"QSG_RHI_BACKEND", "opengl"};

  scoped_env renderLoop{"QSG_RENDER_LOOP", "basic"};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    // A capability failure is a skip; a blank/missing frame after this probe is
    // a regression, not an excuse to silently pass a software renderer.
    QOpenGLContext probe;
    if(!probe.create())
      SKIP("A working OpenGL context is required (use Xvfb with GLX or a display)");
    QOffscreenSurface surface;
    surface.setFormat(probe.format());
    surface.create();
    if(!surface.isValid() || !probe.makeCurrent(&surface))
      SKIP("The display cannot make an offscreen OpenGL surface current");
    probe.doneCurrent();

    ctx.settings<Gfx::Settings::Model>().setGraphicsApi(QStringLiteral("OpenGL"));
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto* process = &score::test::add_js_process(ctx, *doc, QStringLiteral(R"QML(
import QtQuick
import Score
Script {
  id: root
  property int deliveries: 0
  Impulse {
    objectName: "Pulse"
    onImpulse: {
      root.deliveries++;
    }
  }
  FloatSlider { id: level; objectName: "Level"; init: 0.25 }
  ValueOutlet { objectName: "Events" }
  TextureOutlet {
    objectName: "Output"
    item: Rectangle {
      anchors.fill: parent
      color: root.deliveries === 1 && level.value === 0.75 ? "#00ff00"
           : root.deliveries === 2 && level.value === 0.5 ? "#ff0000" : "#ff00ff"
    }
  }
}
)QML"));
    auto& pulse = control(*process, QStringLiteral("Pulse"));
    auto& level = control(*process, QStringLiteral("Level"));
    pulse.setValue(1);
    if(!lateRenderer)
      level.setValue(0.75f);

    auto& execution = doc->context().plugin<Execution::DocumentPlugin>();
    auto& graphics = doc->context().plugin<Gfx::DocumentPlugin>();
    REQUIRE_FALSE(execution.isPlaying());
    score::test::js_gpu_executor exec{ctx, *doc, *process};
    auto* node = exec.node;
    REQUIRE(node != nullptr);
    REQUIRE(node->id != score::gfx::invalid_node_index);

    ossia::token_request token;
    token.date = ossia::time_value{940800};
    token.parent_duration = ossia::time_value{705600000};
    token.speed = 1.;
    token.tempo = 120.;
    token.signature = ossia::time_signature{4, 4};
    token.length_sample = 64;
    auto tick = [&] {
      exec.tick(token);
      graphics.context.updateGraph();
    };

    if(lateRenderer)
    {
      tick();
      level.setValue(0.75f);
      tick();
      // The impulse is retained even though the last tick only changed Level.
      // No tick will be executed between creating the output and first paint.
    }
    deliverUiMessages();
    REQUIRE_FALSE(execution.isPlaying());

    auto output = std::make_unique<score::gfx::BackgroundNode>();
    auto readback = std::make_shared<QRhiReadbackResult>();
    output->shared_readback = readback;
    output->setRenderSize(QSize{64, 64});
    const int outputId = graphics.context.register_node(std::move(output));
    graphics.exec.setEdge(
        {node->id, 1}, {outputId, 0}, Process::CableType::ImmediateGlutton);
    graphics.exec.endTick(ossia::audio_tick_state{});
    graphics.context.renderFrames(4);
    deliverUiMessages();
    checkFrame(*readback, QColor{Qt::green});
    REQUIRE_FALSE(execution.isPlaying());

    // More paints are not more deliveries of the retained impulse.
    graphics.context.renderFrames(4);
    deliverUiMessages();
    checkFrame(*readback, QColor{Qt::green});

    // A new control change is one new delivery, not another snapshot replay.
    level.setValue(0.5f);
    pulse.setValue(2);
    tick();
    graphics.context.renderFrames(4);
    deliverUiMessages();
    checkFrame(*readback, QColor{Qt::red});
    graphics.context.renderFrames(4);
    deliverUiMessages();
    checkFrame(*readback, QColor{Qt::red});
    CHECK_FALSE(execution.isPlaying());
  });
#endif
}

// A message from the process's UI reaches the script with its lists as arrays:
// scripts test Array.isArray on them (rect-mapper drops its shapes otherwise).
TEST_CASE(
    "Javascript GPU scripts receive UI messages with arrays",
    "[integration][js][gpu][gui]")
{
#if !defined(SCORE_HAS_GPU_JS) || defined(QT_NO_OPENGL)
  SKIP("Javascript GPU execution and Qt OpenGL support are required");
#else
  if(qEnvironmentVariable("QT_QUICK_BACKEND") == QStringLiteral("software")
     || qEnvironmentVariable("QSG_RHI_BACKEND") == QStringLiteral("software"))
    SKIP("The software Qt Quick renderer cannot exercise Javascript GPU rendering");

  QTemporaryDir settings;
  REQUIRE(settings.isValid());
  scoped_env config{"XDG_CONFIG_HOME", settings.path().toUtf8()};
  scoped_env backend{"QSG_RHI_BACKEND", "opengl"};
  scoped_env renderLoop{"QSG_RENDER_LOOP", "basic"};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    QOpenGLContext probe;
    if(!probe.create())
      SKIP("A working OpenGL context is required (use Xvfb with GLX or a display)");

    ctx.settings<Gfx::Settings::Model>().setGraphicsApi(QStringLiteral("OpenGL"));
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto* process = &score::test::add_js_process(ctx, *doc, QStringLiteral(R"QML(
import QtQuick
import Score
Script {
  id: root
  property int verdict: 0
  uiEvent: function(m) {
    root.verdict = (Array.isArray(m.rects) && Array.isArray(m.rects[0].v)
                    && m.rects[0].v[1] === 2) ? 1 : 2;
  }
  TextureOutlet {
    objectName: "Output"
    item: Rectangle {
      anchors.fill: parent
      color: root.verdict === 1 ? "#00ff00" : root.verdict === 2 ? "#ff0000" : "#0000ff"
    }
  }
}
)QML"));

    auto& graphics = doc->context().plugin<Gfx::DocumentPlugin>();
    score::test::js_gpu_executor exec{ctx, *doc, *process};
    auto* node = exec.node;
    REQUIRE(node != nullptr);

    auto output = std::make_unique<score::gfx::BackgroundNode>();
    auto readback = std::make_shared<QRhiReadbackResult>();
    output->shared_readback = readback;
    output->setRenderSize(QSize{64, 64});
    const int outputId = graphics.context.register_node(std::move(output));
    graphics.exec.setEdge({node->id, 0}, {outputId, 0}, Process::CableType::ImmediateGlutton);
    graphics.exec.endTick(ossia::audio_tick_state{});
    graphics.context.updateGraph();
    graphics.context.renderFrames(4);
    deliverUiMessages();
    checkFrame(*readback, QColor{Qt::blue});

    // What a custom UI's executionSend delivers: a map holding lists.
    QVariantMap shape{{"v", QVariantList{1, 2}}};
    process->uiToExecution(QVariantMap{{"rects", QVariantList{shape}}});
    graphics.context.renderFrames(4);
    deliverUiMessages();
    checkFrame(*readback, QColor{Qt::green});
  });
#endif
}

// The gfx node of a Javascript process only comes through the UI thread, after
// those of the other processes: it is drawn in the place of its process all the
// same, whatever is done before it is there.
TEST_CASE(
    "a Javascript GPU process is drawn in its place among the others",
    "[integration][js][gpu][gui]")
{
#if !defined(SCORE_HAS_GPU_JS) || defined(QT_NO_OPENGL)
  SKIP("Javascript GPU execution and Qt OpenGL support are required");
#else
  if(qEnvironmentVariable("QT_QUICK_BACKEND") == QStringLiteral("software")
     || qEnvironmentVariable("QSG_RHI_BACKEND") == QStringLiteral("software"))
    SKIP("The software Qt Quick renderer cannot exercise Javascript GPU rendering");

  QTemporaryDir settings;
  REQUIRE(settings.isValid());
  scoped_env config{"XDG_CONFIG_HOME", settings.path().toUtf8()};
  scoped_env backend{"QSG_RHI_BACKEND", "opengl"};
  scoped_env renderLoop{"QSG_RENDER_LOOP", "basic"};
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    QOpenGLContext probe;
    if(!probe.create())
      SKIP("A working OpenGL context is required (use Xvfb with GLX or a display)");

    ctx.settings<Gfx::Settings::Model>().setGraphicsApi(QStringLiteral("OpenGL"));
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& itv = score::test::base_interval(*doc);
    auto& stack = doc->commandStack();

    using process_id = Id<Process::ProcessModel>;
    const auto script = [](const char* colour) {
      return QStringLiteral(R"QML(
import QtQuick
import Score
Script {
  TextureOutlet {
    objectName: "Output"
    item: Rectangle { anchors.fill: parent; color: "%1" }
  }
}
)QML").arg(QString::fromUtf8(colour));
    };
    const auto addIsf = [&] {
      const auto* p = score::test::add_process(
          *doc, QStringLiteral("74ca45ff-92c9-44a0-8f1a-754dea05ee1b"),
          QStringLiteral("/*{ \"ISFVSN\": \"2.0\" }*/\n"
                         "void main() { gl_FragColor = vec4(1.); }\n"));
      REQUIRE(p != nullptr);
      return p->id();
    };
    const auto addJs
        = [&] { return score::test::add_js_process(ctx, *doc, script("red")).id(); };
    const process_id first = addIsf(), js = addJs(), between = addIsf(),
                     js2 = addJs(), last = addIsf();
    const std::vector<process_id> processes{first, js, between, js2, last};

    auto& execution = doc->context().plugin<Execution::DocumentPlugin>();
    auto& graphics = doc->context().plugin<Gfx::DocumentPlugin>();
    auto& g = graphics.context;
    const auto runCommands = [&] {
      std::thread{[&] {
        ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
        execution.runAllCommands();
      }}.join();
    };
    // Until the nodes of the scripts are there.
    const auto settle = [&] {
      for(int i = 0; i < 3; i++)
      {
        runCommands();
        deliverUiMessages();
      }
      runCommands();
    };

    auto sinkNode = std::make_unique<score::gfx::BackgroundNode>();
    sinkNode->shared_readback = std::make_shared<QRhiReadbackResult>();
    auto* sink = sinkNode.get();
    const int32_t s = g.register_node(std::move(sinkNode));

    const auto nodes = [&] {
      std::vector<int32_t> ret;
      const auto& running = execution.baseScenario()->baseInterval().processes();
      for(const auto& id : processes)
      {
        auto it = running.find(id);
        REQUIRE(it != running.end());
        auto* node = dynamic_cast<Gfx::gfx_exec_node*>(it->second->node.get());
        REQUIRE(node);
        CHECK(node->id != score::gfx::invalid_node_index);
        ret.push_back(node->id);
      }
      return ret;
    };
    const auto drawn = [&] {
      ossia::audio_tick_state st{};
      graphics.exec.startTick(st);
      for(int32_t n : nodes())
        graphics.exec.setEdge(
            {n, 0}, {s, 0}, Process::CableType::ImmediateGlutton);
      graphics.exec.endTick(st);
      g.updateGraph();
      std::vector<int32_t> ret;
      for(auto* e : sink->input[0]->edges)
        ret.push_back(e->source->node->nodeId);
      return ret;
    };
    const auto edit = [&](const process_id& id, const char* colour) {
      auto& p = static_cast<JS::ProcessModel&>(itv.processes.at(id));
      CommandDispatcher<>{doc->context().commandStack}.submit(
          new JS::EditScript{p, JS::QmlSource{script(colour), {}}, doc->context()});
    };
    const auto remove = [&](const std::vector<process_id>& ids) {
      MacroCommandDispatcher<Scenario::Command::RemoveMultipleProcessesFromInterval> m{
          doc->context().commandStack};
      for(const auto& id : ids)
        m.submit(new Scenario::Command::RemoveProcessFromInterval{itv, id});
      m.commit();
    };

    execution.reload(true, itv);
    settle();
    {
      INFO("when the playback starts");
      CHECK(drawn() == nodes());
    }

    edit(js, "green");
    settle();
    {
      INFO("its script edited");
      CHECK(drawn() == nodes());
    }

    edit(js, "blue");
    runCommands();
    edit(js, "yellow");
    settle();
    {
      INFO("edited again before the node of the first edit is there");
      CHECK(drawn() == nodes());
    }

    for(const auto& ids : std::vector<std::vector<process_id>>{
            {js}, {js, between}, {between, js}, {js, js2}, {js2, between, js}})
    {
      CAPTURE(ids.size());
      remove(ids);
      settle();
      g.updateGraph();
      stack.undo();
      settle();
      INFO("brought back");
      CHECK(drawn() == nodes());
    }

    remove({between});
    edit(js2, "green");
    settle();
    g.updateGraph();
    stack.undo();
    runCommands();
    stack.undo();
    settle();
    {
      INFO("one brought back before it while the node of its script is not there");
      CHECK(drawn() == nodes());
    }

    execution.clear();
    g.unregister_node(s);
    g.updateGraph();
  });
#endif
}
