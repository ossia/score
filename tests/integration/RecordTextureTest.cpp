// A texture outlet recorded to a video take: the frames of a shader, read back
// through the graphics context's preview path while the box plays, are
// encoded to a video file in Takes, which is placed in the box as a Video
// process starting where the recording started, in one undoable step.

#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Gfx/Filter/Process.hpp>
#include <Gfx/Video/Process.hpp>
#include <Recording/ApplicationPlugin.hpp>
#include <Recording/Session/RecordSession.hpp>
#include <Recording/Video/VideoEncoding.hpp>
#include <Recording/Settings/RecordingSettings.hpp>
#include <Process/Dataflow/PortContextMenu.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/DocumentPlugin.hpp>

#include <Scenario/Application/ScenarioActions.hpp>
#include <score/actions/ActionManager.hpp>
#include <QAction>
#include <QMenu>
#include <QToolButton>

#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <JS/Qml/EditContext.hpp>

#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node.hpp>

#include <QQmlEngine>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QEventLoop>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Recording.hpp>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

namespace
{
using score::test::spin;
using score::test::spin_until;
// A real event loop: the render loop posts events without end, which
// processEvents() alone may spend all its time on, starving the timers
//! Seconds of video in a file, and its frame size
struct VideoInfo
{
  double seconds{};
  int width{}, height{};
  std::string codec;
};
VideoInfo probe(const QString& file)
{
  VideoInfo r;
  AVFormatContext* fmt{};
  if(avformat_open_input(&fmt, file.toStdString().c_str(), nullptr, nullptr) != 0)
    return r;
  avformat_find_stream_info(fmt, nullptr);
  for(unsigned i = 0; i < fmt->nb_streams; i++)
  {
    auto* st = fmt->streams[i];
    if(st->codecpar->codec_type != AVMEDIA_TYPE_VIDEO)
      continue;
    r.width = st->codecpar->width;
    r.codec = avcodec_get_name(st->codecpar->codec_id);
    r.height = st->codecpar->height;
    if(fmt->duration > 0)
      r.seconds = double(fmt->duration) / AV_TIME_BASE;
  }
  avformat_close_input(&fmt);
  return r;
}
}

TEST_CASE("A texture outlet is recorded to a video take", "[recording][texture][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Scenario::IntervalModel* box{};
    Process::ProcessModel* shader{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      box = &m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(20000), 0.1});
      shader = m.createProcessInNewSlot(
          *box, Metadata<ConcreteKey_k, Gfx::Filter::Model>::get(),
          QStringLiteral(GFX_TEST_CORPUS_DIR "/isf-time-uniforms.fs"));
      m.commit();
    }
    REQUIRE(shader);
    REQUIRE(!shader->outlets().empty());
    const auto processes_before = box->processes.size();

    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    // A GUI application's first playback can be stopped by the audio engine
    // starting up: play until it stays playing
    bool steady = false;
    for(int i = 0; i < 5 && !steady; i++)
    {
      if(!exec.isPlaying())
        engine.execution().request_play_global(true);
      spin(1500);
      steady = exec.isPlaying();
    }
    REQUIRE(steady);

    Recording::RecordSession session{doc->context(), {}};
    REQUIRE(session.addSource(*shader->outlets()[0]));
    bool finished = false;
    QObject::connect(&session, &Recording::RecordSession::finished, [&] { finished = true; });
    REQUIRE(session.start());
    spin(2500);
    REQUIRE(!finished);
    session.stop();
    REQUIRE(spin_until([&] { return finished; }));
    engine.execution().request_stop();
    spin(200);

    REQUIRE(session.takes().size() == 1);
    const auto& take = session.takes()[0];
    INFO(take.file.toStdString());
    REQUIRE(QFile::exists(take.file));
    CHECK(QFileInfo{take.file}.suffix() == "mkv");

    // About the time recorded
    const auto info = probe(take.file);
    // The size of the settings, not a thumbnail's
    CHECK(info.width == 1920);
    CHECK(info.height == 1080);
    CHECK(info.seconds > 1.5);
    CHECK(info.seconds < 3.5);

    // A video process where the recording started
    REQUIRE(take.placed);
    CHECK(qobject_cast<Gfx::Video::Model*>(take.placed.data()));
    CHECK(take.placed->startOffset() == TimeVal{-take.startDate});
    CHECK(box->processes.size() == processes_before + 1);
    doc->commandStack().undo();
    CHECK(box->processes.size() == processes_before);
  });
}

TEST_CASE("Whatever stops the recording of a texture keeps it", "[recording][texture][stop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    for(int how = 0; how < 6; how++)
    {
      CAPTURE(how);
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& root = score::test::base_interval(*doc);
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto shader = m.createProcessInNewSlot(
          root, Metadata<ConcreteKey_k, Gfx::Filter::Model>::get(),
          QStringLiteral(GFX_TEST_CORPUS_DIR "/isf-time-uniforms.fs"));
      m.commit();
      REQUIRE(shader);
      if(how == 5)
      {
        const auto end = TimeVal::fromMsecs(6000);
        root.duration.setMinDuration(end);
        root.duration.setMaxInfinite(false);
        root.duration.setMaxDuration(end);
        root.duration.setDefaultDuration(end);
      }
      auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
      for(int i = 0; i < 5 && !plug.isPlaying(); i++)
      {
        exec.request_play_global(true);
        spin(1000);
      }
      REQUIRE(plug.isPlaying());
      auto session = rec.startSession(doc->context(), {shader->outlets()[0]}, {});
      REQUIRE(session);
      std::vector<Recording::RecordSession::Take> takes;
      QObject::connect(session, &Recording::RecordSession::finished, session, [&, session] {
        takes = session->takes();
      });
      spin(1500);
      switch(how)
      {
        case 0:
          rec.recordSelection(doc->context());
          break;
        case 1:
          ctx.actions.action<Actions::Stop>().action()->trigger();
          break;
        case 2:
          exec.request_play_global(false);
          spin(200);
          ctx.actions.action<Actions::Stop>().action()->trigger();
          break;
        case 3:
          exec.request_stop_from_localtree();
          break;
        case 4:
          rec.on_documentCloseRequested(*doc);
          break;
        default:
          break;
      }
      REQUIRE(spin_until([&] { return !rec.session(); }));
      REQUIRE(takes.size() == 1);
      CHECK(takes[0].placed);
      CHECK(probe(takes[0].file).seconds > 0.8);
      exec.request_stop();
      spin(200);
    }
  });
}

TEST_CASE(
    "A video take recorded at a point of a scenario goes there and moves nothing",
    "[recording][texture][placement][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenario = score::test::base_scenario(*doc);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto& state = m.createState(scenario, scenario.startEvent().id(), 0.1);
    const auto& mine
        = m.createIntervalAfter(scenario, state.id(), {TimeVal::fromMsecs(100), 0.1});
    auto shader = m.createProcessInNewSlot(
        score::test::base_interval(*doc),
        Metadata<ConcreteKey_k, Gfx::Filter::Model>::get(),
        QStringLiteral(GFX_TEST_CORPUS_DIR "/isf-time-uniforms.fs"));
    m.commit();
    REQUIRE(shader);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    for(int i = 0; i < 5 && !plug.isPlaying(); i++)
    {
      exec.request_play_global(true);
      spin(1000);
    }
    REQUIRE(plug.isPlaying());
    Recording::RecordOptions options;
    options.takesIn = &scenario;
    options.takesY = 0.6;
    auto session = rec.startSession(doc->context(), {shader->outlets()[0]}, options);
    REQUIRE(session);
    QPointer<Scenario::IntervalModel> box;
    QObject::connect(session, &Recording::RecordSession::finished, session, [&] {
      box = session->placedBox();
    });
    spin(1500);
    rec.stopSession();
    REQUIRE(spin_until([&] { return !rec.session(); }));
    exec.request_stop();
    spin(200);
    REQUIRE(box);
    CHECK(box->heightPercentage() == 0.6);
    CHECK(mine.heightPercentage() == 0.1);
    CHECK(scenario.states.at(mine.endState()).heightPercentage() == 0.1);
    CHECK(!scenario.states.at(mine.endState()).nextInterval());
    score::test::close_all_documents(ctx);
  });
}

TEST_CASE("A camera selected in the explorer is recorded to a video take", "[recording][texture][camera][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    constexpr auto camera_uuid = "d615690b-f2e2-447b-b70e-a800552db69c";
    if(!ctx.interfaces<Device::ProtocolFactoryList>().get(
           UuidKey<Device::ProtocolFactory>::fromString(QString{camera_uuid})))
      SKIP("no Camera protocol in this build");

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);

    // A real camera, as the explorer's "Add device" lists them
    QQmlEngine js;
    auto* api = new JS::EditJsContext;
    js.globalObject().setProperty("Score", js.newQObject(api));
    js.evaluate(
        QString{"var e = Score.enumerateDevices(\"%1\"); e.enumerate = true;"}.arg(camera_uuid));
    const int n = js.evaluate("e.devices.length").toInt();
    int pick = -1;
    for(int i = 0; i < n && pick < 0; i++)
    {
      const auto name = js.evaluate(QString{"e.devices[%1].name"}.arg(i)).toString();
      const auto cat = js.evaluate(QString{"e.devices[%1].category"}.arg(i)).toString();
      const QString both = name + " " + cat;
      if(both.contains("1280x720") && !both.contains("Default"))
        pick = i;
    }
    if(pick < 0)
      SKIP("no camera with a 1280x720 mode here");
    js.evaluate(
        QString{"Score.createDevice(\"Cam\", \"%1\", e.devices[%2].settings)"}
            .arg(camera_uuid)
            .arg(pick));
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    REQUIRE(spin_until([&] {
      auto* d = plug.list().findDevice("Cam");
      return d && d->connected() && d->getDevice()
             && d->getDevice()->get_root_node().get_parameter();
    }));

    // A GUI application's first playback can be stopped by the audio engine
    // starting up: play until it stays playing
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    bool steady = false;
    for(int i = 0; i < 5 && !steady; i++)
    {
      if(!exec.isPlaying())
        engine.execution().request_play_global(true);
      spin(1500);
      steady = exec.isPlaying();
    }
    REQUIRE(steady);

    // Recorded as the explorer's Record menu does: the device, into the main box
    auto& box = score::test::base_interval(*doc);
    const auto before = box.processes.size();
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto* session = rec.recordAddressesInto(
        box, {State::Address{"Cam", {}}}, Recording::AddressPlacement::Automations);
    REQUIRE(session);
    REQUIRE(session->sources() == 1);
    bool finished = false;
    std::vector<Recording::RecordSession::Take> takes;
    QObject::connect(session, &Recording::RecordSession::finished, [&] {
      finished = true;
      takes = session->takes();
    });
    spin(3000);
    REQUIRE(!finished);
    rec.stopSession();
    REQUIRE(spin_until([&] { return finished; }));
    engine.execution().request_stop();
    spin(200);

    REQUIRE(takes.size() == 1);
    INFO(takes[0].file.toStdString());
    REQUIRE(QFile::exists(takes[0].file));
    const auto info = probe(takes[0].file);
    CHECK(info.width == 1920);
    CHECK(info.height == 1080);
    CHECK(info.seconds > 1.0);
    REQUIRE(box.processes.size() == before + 1);
    bool video = false;
    for(auto& p : box.processes)
      video = video || qobject_cast<Gfx::Video::Model*>(&p);
    CHECK(video);
  });
}

TEST_CASE("Video takes are encoded with the codec and size asked", "[recording][texture][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Process::ProcessModel* shader{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      auto& box = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(20000), 0.1});
      shader = m.createProcessInNewSlot(
          box, Metadata<ConcreteKey_k, Gfx::Filter::Model>::get(),
          QStringLiteral(GFX_TEST_CORPUS_DIR "/isf-time-uniforms.fs"));
      m.commit();
    }
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    bool steady = false;
    for(int i = 0; i < 5 && !steady; i++)
    {
      if(!exec.isPlaying())
        engine.execution().request_play_global(true);
      spin(1500);
      steady = exec.isPlaying();
    }
    REQUIRE(steady);

    // Presets of the Video tab, at a size of their own
    for(const char* name : {"hap", "ffv1"})
    {
      std::optional<Gfx::LibavSettings> enc;
      for(const auto& p : Recording::builtinVideoPresets())
        if(p.settings.video_encoder_short == name)
          enc = p.settings;
      REQUIRE(enc);
      enc->width = 640;
      enc->height = 360;
      enc->rate = 25;
      Recording::RecordOptions opt;
      opt.target = Recording::RecordOptions::Target::FileOnly;
      opt.video.encoder = Recording::videoEncodingToJson(*enc);
      Recording::RecordSession session{doc->context(), opt};
      REQUIRE(session.addSource(*shader->outlets()[0]));
      bool finished = false;
      QObject::connect(&session, &Recording::RecordSession::finished, [&] { finished = true; });
      REQUIRE(session.start());
      spin(1500);
      session.stop();
      REQUIRE(spin_until([&] { return finished; }));
      REQUIRE(session.takes().size() == 1);
      const auto info = probe(session.takes()[0].file);
      INFO(session.takes()[0].file.toStdString());
      CHECK(info.codec == name);
      CHECK(info.width == 640);
      CHECK(info.height == 360);
    }
    // The FFmpeg output device's settings, as the Video tab gives them
    {
      auto enc = Recording::defaultVideoEncoding();
      enc.width = 320;
      enc.height = 240;
      enc.rate = 12;
      enc.muxer = "mov";
      enc.video_encoder_short = "prores_ks";
      enc.video_converted_pixfmt = "yuv422p10le";
      enc.options = {{"profile", "2"}};
      Recording::RecordOptions opt;
      opt.target = Recording::RecordOptions::Target::FileOnly;
      opt.video.encoder = Recording::videoEncodingToJson(enc);
      CHECK(opt.video.extension() == "mov");
      Recording::RecordSession session{doc->context(), opt};
      REQUIRE(session.addSource(*shader->outlets()[0]));
      bool finished = false;
      QObject::connect(&session, &Recording::RecordSession::finished, [&] { finished = true; });
      REQUIRE(session.start());
      spin(1500);
      session.stop();
      REQUIRE(spin_until([&] { return finished; }));
      REQUIRE(session.takes().size() == 1);
      const auto info = probe(session.takes()[0].file);
      INFO(session.takes()[0].file.toStdString());
      CHECK(session.takes()[0].file.endsWith(".mov"));
      CHECK(info.codec == "prores");
      CHECK(info.width == 320);
      CHECK(info.height == 240);
    }
    engine.execution().request_stop();
    spin(200);
  });
}

TEST_CASE("A video take starts on the bar asked and lasts the bars asked", "[recording][texture][gui][grid]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Scenario::IntervalModel* box{};
    Process::ProcessModel* shader{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      box = &m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(30000), 0.1});
      shader = m.createProcessInNewSlot(
          *box, Metadata<ConcreteKey_k, Gfx::Filter::Model>::get(),
          QStringLiteral(GFX_TEST_CORPUS_DIR "/isf-time-uniforms.fs"));
      m.commit();
    }
    REQUIRE(shader);

    // Its menu: the grid and the count-in are offered; passes and a loop of
    // it are not, nor a first value
    {
      Process::DataflowManager dfm;
      FocusDispatcher fd;
      Process::Context pctx{doc->context(), dfm, fd};
      QMenu menu;
      for(auto& f : ctx.interfaces<Process::PortContextMenuFactoryList>())
        f.setupMenu(menu, *shader->outlets()[0], pctx);
      QWidget* w{};
      for(auto* a : menu.actions())
        if(auto* sub = a->menu(); sub && a->text() == "Record")
          w = sub->findChild<QWidget*>("RecordChoices");
      REQUIRE(w);
      const auto enabled = [&](const char* name) {
        auto* b = w->findChild<QWidget*>(name);
        return b && b->isEnabled();
      };
      CHECK(enabled("rec-start-beat"));
      CHECK(enabled("rec-start-bar"));
      CHECK(enabled("rec-countin"));
      CHECK(enabled("rec-len-1"));
      CHECK(!enabled("rec-start-first"));
      CHECK(!enabled("rec-pass-alternatives"));
      CHECK(!enabled("rec-asloop"));
    }

    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    bool steady = false;
    for(int i = 0; i < 5 && !steady; i++)
    {
      if(!exec.isPlaying())
        engine.execution().request_play_global(true);
      spin(1500);
      steady = exec.isPlaying();
    }
    REQUIRE(steady);
    // Asked off a bar line
    spin(300);

    // From the next bar, one bar (2 s at 120 bpm in 4/4)
    Recording::RecordOptions opt;
    opt.startRate = 1.;
    opt.lengthBars = 1.;
    opt.loopFixedLength = false;
    Recording::RecordSession session{doc->context(), opt};
    REQUIRE(session.addSource(*shader->outlets()[0]));
    bool finished = false;
    QObject::connect(&session, &Recording::RecordSession::finished, [&] { finished = true; });
    REQUIRE(session.start());
    // It ends on its own after its bar
    REQUIRE(spin_until([&] { return finished; }, 9000));
    engine.execution().request_stop();
    spin(200);

    REQUIRE(session.takes().size() == 1);
    const auto& take = session.takes()[0];
    INFO(take.file.toStdString());
    REQUIRE(QFile::exists(take.file));
    // On a bar line of its box
    constexpr int64_t bar = 2 * 705600000;
    CHECK(take.startDate % bar == 0);
    CHECK(take.endDate - take.startDate == bar);
    // The frames of that bar only: not those before its start
    const auto info = probe(take.file);
    CHECK(info.seconds > 1.5);
    CHECK(info.seconds < 2.5);
  });
}
