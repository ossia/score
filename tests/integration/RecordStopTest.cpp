// Every way to stop keeps what was recorded: the same takes, at the same place.

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/LiveTake.hpp>
#include <Process/Process.hpp>

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Audio/Settings/Model.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Device/Address/AddressSettings.hpp>
#include <Device/Protocol/DeviceInterface.hpp>
#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>
#include <LocalTree/LocalTreeDocumentPlugin.hpp>
#include <Media/MediaFileHandle.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Midi/Commands/AddNote.hpp>
#include <Midi/MidiProcess.hpp>
#include <Recording/ApplicationPlugin.hpp>
#include <Recording/Session/RecordSession.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <ossia/detail/flicks.hpp>
#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>

#include <QAction>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <thread>
#include <vector>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Recording.hpp>

#include "../unit/FakeDeviceProtocol.hpp"

using score::test::spin;
using score::test::spin_until;
using Recording::RecordOptions;

namespace
{
enum Stop
{
  RecordButton,
  Enter,
  Paused,
  Reinitialize,
  Transport,
  Elsewhere,
  //! From the network, on /stop
  Osc,
  //! Space: playback is paused, the record button ends the take
  Space,
  //! By itself
  EndOfScore,
  Close,
  Stops
};

struct Fixture
{
  const score::GUIApplicationContext& app;
  QTemporaryDir dir;
  score::Document& doc;
  Scenario::IntervalModel& root{score::test::base_interval(doc)};
  Process::ProcessModel* sound{};
  Process::ProcessModel* gain{};
  Midi::ProcessModel* notes{};
  Recording::ApplicationPlugin& rec{app.guiApplicationPlugin<Recording::ApplicationPlugin>()};
  Execution::ExecutionController& exec{
      app.guiApplicationPlugin<Engine::ApplicationPlugin>().execution()};

  explicit Fixture(const score::GUIApplicationContext& ctx)
      : app{ctx}
      , doc{*score::test::new_document(ctx)}
  {
    const int rate = app.settings<Audio::Settings::Model>().getRate();
    const QString ramp = dir.filePath("ramp.wav");
    score::test::write_ramp_wav(ramp, rate, rate * 20);
    const auto add = [&](const auto& key, const QString& data) {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
      auto p = m.createProcessInNewSlot(root, key, data);
      m.commit();
      REQUIRE(p);
      return p;
    };
    sound = add(Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), ramp);
    gain = add(
        UuidKey<Process::ProcessModel>::fromString(
            QStringLiteral("6c158669-0f81-41c9-8cc6-45820dcda867")),
        {});
    notes = qobject_cast<Midi::ProcessModel*>(
        add(Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}));
    REQUIRE(notes);
    // One every 100 ms of the first 10 s
    const double length = root.duration.defaultDuration().msec();
    for(int i = 0; i < 100; i++)
      CommandDispatcher<>{doc.context().commandStack}.submit(new Midi::AddNote{
          *notes, Midi::NoteData{i * 100. / length, 50. / length, 60, 100}});
    gain->setPosition({900., 300.});
  }
  ~Fixture()
  {
    for(auto port : Process::RecordArm::instance().armedIn(doc))
      Process::RecordArm::instance().setArmed(*port, false);
    exec.request_stop();
    spin(100);
  }

  void endAfter(double ms)
  {
    root.duration.setMinDuration(TimeVal::fromMsecs(ms));
    root.duration.setMaxInfinite(false);
    root.duration.setMaxDuration(TimeVal::fromMsecs(ms));
    root.duration.setDefaultDuration(TimeVal::fromMsecs(ms));
  }
  bool playing() const
  {
    return doc.context().plugin<Execution::DocumentPlugin>().isPlaying();
  }
  void play()
  {
    exec.request_play_global(true);
    REQUIRE(spin_until([&] { return playing(); }));
    spin(300);
  }
  void stop(Stop how)
  {
    switch(how)
    {
      case RecordButton:
        rec.recordSelection(doc.context());
        break;
      case Enter:
        app.actions.action<Actions::Stop>().action()->trigger();
        break;
      case Paused:
        exec.request_play_global(false);
        spin(100);
        app.actions.action<Actions::Stop>().action()->trigger();
        break;
      case Reinitialize:
        app.actions.action<Actions::Reinitialize>().action()->trigger();
        break;
      case Transport:
        exec.request_stop();
        break;
      case Osc: {
        auto& device = doc.context().plugin<LocalTree::DocumentPlugin>().device();
        auto node = ossia::net::find_node(device.get_root_node(), "/stop");
        REQUIRE(node);
        std::thread{[p = node->get_parameter()] { p->push_value(ossia::impulse{}); }}.join();
        break;
      }
      case Space:
        app.actions.action<Actions::Play>().action()->trigger();
        spin(200);
        REQUIRE(rec.session());
        rec.recordSelection(doc.context());
        break;
      case EndOfScore:
        break;
      case Close:
        rec.on_documentCloseRequested(doc);
        break;
      default:
        exec.request_play_from_here(TimeVal::fromMsecs(6000));
        break;
    }
  }
  //! The takes once it is over
  std::vector<Recording::RecordSession::Take> record(
      const Process::Port& port, const RecordOptions& options, Stop how, int ms = 700)
  {
    return finish(rec.startSession(doc.context(), {&port}, options), how, ms);
  }
  std::vector<Recording::RecordSession::Take>
  finish(Recording::RecordSession* session, Stop how, int ms = 700)
  {
    REQUIRE(session);
    std::vector<Recording::RecordSession::Take> takes;
    QObject::connect(session, &Recording::RecordSession::finished, session, [&, session] {
      takes = session->takes();
    });
    spin(ms);
    stop(how);
    REQUIRE(spin_until([&] { return !rec.session(); }, 4000));
    return takes;
  }
  //! No cable of a document has an end which is not there
  static void checkCables(score::Document& in)
  {
    const auto& ctx = in.context();
    for(const auto& cable : ctx.model<Scenario::ScenarioDocumentModel>().cables)
    {
      const auto from = cable.source().try_find(ctx);
      const auto to = cable.sink().try_find(ctx);
      REQUIRE(from);
      REQUIRE(to);
      CHECK(from->cables().size() >= 1);
      CHECK(to->cables().size() >= 1);
    }
  }
};

constexpr double score_length = 2000.;
//! Up to when it was stopped
void checkWhole(const Recording::RecordSession::Take& take, Stop how)
{
  if(how == EndOfScore)
    CHECK(TimeVal{take.endDate}.msec() > score_length - 50.);
  else
    CHECK(TimeVal{take.endDate - take.startDate}.msec() > 400.);
}

RecordOptions optionsOf(int mode, int placement)
{
  RecordOptions res;
  if(mode < 4)
  {
    res.passes = RecordOptions::Passes(mode);
    res.passBars = 0.125;
  }
  else
  {
    res.lengthBars = 4.;
  }
  res.placement = RecordOptions::Placement(placement);
  return res;
}
}

TEST_CASE("Whatever stops a recording keeps it", "[recording][stop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    for(int source = 0; source < 3; source++)
      for(int mode = 0; mode < 5; mode++)
        for(int how = 0; how < Stops; how++)
        {
          CAPTURE(source, mode, how);
          Fixture f{ctx};
          if(how == EndOfScore)
            f.endAfter(score_length);
          const auto step = f.doc.commandStack().currentIndex();
          f.play();
          const Process::Port& port
              = source == 2 ? static_cast<const Process::Port&>(*f.gain->inlets()[0])
                            : *(source ? f.notes : f.sound)->outlets()[0];
          const auto takes = f.record(port, optionsOf(mode, mode % 2), Stop(how));
          REQUIRE(takes.size() == 1);
          CHECK(QFileInfo{takes[0].file}.size() > 40);
          checkWhole(takes[0], Stop(how));
          REQUIRE(takes[0].placed);
          CHECK(f.doc.commandStack().currentIndex() == step + 1);
          Fixture::checkCables(f.doc);
        }
  });
}

TEST_CASE("Whatever stops the recording of addresses keeps it", "[recording][stop][addresses][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    using enum Recording::AddressPlacement;
    score::test::fake::registerFakeProtocol(ctx);
    for(const auto placement : {Automations, Messages})
      for(const bool loops : {false, true})
        for(int how = 0; how < Stops; how++)
        {
          CAPTURE(int(placement), loops, how);
          Fixture f{ctx};
          if(how == EndOfScore)
            f.endAfter(score_length);
          auto& devices = f.doc.context().plugin<Explorer::DeviceDocumentPlugin>();
          const auto name = QStringLiteral("rec");
          CommandDispatcher<>{f.doc.context().commandStack}.submit(
              new Explorer::Command::LoadDevice{
                  devices,
                  Device::Node{score::test::fake::fakeSettings(name, {}), nullptr}});
          for(auto& n : devices.rootNode())
            if(n.get<Device::DeviceSettings>().name == name)
            {
              Device::AddressSettings as;
              as.name = "x";
              as.value = 0.f;
              as.ioType = ossia::access_mode::BI;
              devices.updateProxy.addAddress(Device::NodePath{n}, as, 0);
              break;
            }
          auto dev = devices.list().findDevice(name);
          REQUIRE(dev);
          auto node = ossia::net::find_node(dev->getDevice()->get_root_node(), "/x");
          REQUIRE(node);
          const auto step = f.doc.commandStack().currentIndex();
          const auto processes = f.root.processes.size();
          f.play();
          QTimer sends;
          float value = 0.f;
          QObject::connect(&sends, &QTimer::timeout, [&] {
            node->get_parameter()->push_value(value += 0.01f);
          });
          sends.start(20);
          const auto takes = f.finish(
              f.rec.recordAddressesInto(
                  f.root, {State::Address{name, {"x"}}}, placement, {},
                  loops ? optionsOf(3, 1) : RecordOptions{}),
              Stop(how));
          sends.stop();
          REQUIRE(takes.size() == 1);
          checkWhole(takes[0], Stop(how));
          CHECK(f.root.processes.size() == processes + 1);
          CHECK(f.doc.commandStack().currentIndex() == step + 1);
        }
  });
}

TEST_CASE(
    "A loop recorded from an inlet is a node next to it, cabled to it",
    "[recording][stop][cables][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    const int mode = GENERATE(1, 3, 4);
    const int placement = GENERATE(0, 1);
    CAPTURE(mode, placement);
    Fixture f{ctx};
    auto& inlet = *f.gain->inlets()[0];
    const auto before = score::test::save_as_json(f.doc);
    const auto cables = [&] {
      return f.doc.context().model<Scenario::ScenarioDocumentModel>().cables.size();
    };
    REQUIRE(cables() == 0);
    f.play();
    // Where it is shown meanwhile is where it goes
    QPointF shown;
    const auto watch = QObject::connect(
        &Process::LiveTakes::instance(), &Process::LiveTakes::added, &f.doc,
        [&](Process::LiveTake* take) {
      REQUIRE(take->nodePosition);
      shown = *take->nodePosition;
    });
    const auto takes = f.record(inlet, optionsOf(mode, placement), Enter);
    QObject::disconnect(watch);
    REQUIRE(takes.size() == 1);
    REQUIRE(takes[0].placed);
    const auto& take = *takes[0].placed;
    // Not in a box of its own, where the node view does not show it
    CHECK(take.parent() == &f.root);
    CHECK(take.loops());
    CHECK(cables() >= 1);
    REQUIRE(inlet.cables().size() == cables());
    const auto end = f.gain->position().x() - Scenario::nodeHorizontalMargin;
    CHECK(shown.x() + Process::LiveTakeNode::width == end);
    CHECK(take.position().x() + Scenario::nodeFootprint(take).width() == end);
    if(mode != 1)
      CHECK(take.position().y() == shown.y());
    Fixture::checkCables(f.doc);

    const auto after = score::test::save_as_json(f.doc);
    auto again = score::test::load_json(ctx, after);
    REQUIRE(again);
    CHECK(
        again->context().model<Scenario::ScenarioDocumentModel>().cables.size()
        == cables());
    Fixture::checkCables(*again);
    ctx.docManager.forceCloseDocument(ctx, *again);

    f.doc.commandStack().undo();
    CHECK(cables() == 0);
    CHECK(inlet.cables().empty());
    f.doc.commandStack().redo();
    CHECK(cables() >= 1);
    Fixture::checkCables(f.doc);
  });
}

TEST_CASE(
    "A loop is in its box when it is shown as nodes, else where it was played",
    "[recording][stop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    const bool nodes = GENERATE(false, true);
    CAPTURE(nodes);
    Fixture f{ctx};
    f.root.setViewMode(
        nodes ? Scenario::IntervalModel::ViewMode::Nodal
              : Scenario::IntervalModel::ViewMode::Temporal);
    f.play();
    const auto takes = f.record(*f.sound->outlets()[0], optionsOf(3, 0), Enter);
    REQUIRE(takes.size() == 1);
    REQUIRE(takes[0].placed);
    CHECK((takes[0].placed->parent() == &f.root) == nodes);
    if(!nodes)
      return;
    // In time from the start of the box: turned by what it started after
    const auto& sound = safe_cast<const Media::Sound::ProcessModel&>(*takes[0].placed);
    int channels{};
    const auto samples
        = score::test::read_wav(sound.file()->absoluteFileName(), channels);
    const int rate = ctx.settings<Audio::Settings::Model>().getRate();
    REQUIRE(samples.size() > 40);
    const double length = 0.25 * rate;
    const double heard = std::fmod(samples[0] * 1e6 - 1., length);
    CHECK(std::min(heard, length - heard) <= 2.);
  });
}

TEST_CASE("What is written over a take while it records stays in its frame", "[recording][live][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    Process::LiveTake take{nullptr, Process::LiveTake::Audio, "Sound_file.2-Audio_Out"};
    take.recording = true;
    take.end = 5 * ossia::flicks_per_second<int64_t>;
    take.passLength = 2 * ossia::flicks_per_second<int64_t>;
    QFont font;
    font.setPointSizeF(8.5);
    auto bold = font;
    bold.setBold(true);
    bool full = true;
    for(double width = 400.; width >= 20.; width--)
    {
      CAPTURE(width);
      const Process::LiveTakeTitle title{take, font, width};
      CHECK(title.statusWidth <= width);
      CHECK(QFontMetrics{font}.horizontalAdvance(title.status) <= width);
      if(!title.name.isEmpty())
        CHECK(
            18. + QFontMetrics{bold}.horizontalAdvance(title.name) + title.statusWidth
            <= width);
      // The name goes first, then the word; they do not come back
      const bool word = title.status == take.status();
      CHECK((full || !word));
      full = word;
      if(width >= 70.)
        CHECK(title.status.endsWith("0:05 x3"));
      if(width > 350.)
        CHECK(title.name == take.name);
    }
    CHECK(!full);
  });
}

TEST_CASE("What records says which pass it is in", "[recording][live]")
{
  using Process::LiveTake;
  constexpr int64_t second = ossia::flicks_per_second<int64_t>;
  LiveTake take{nullptr, LiveTake::Audio, "in"};
  take.recording = true;
  take.start = 5 * second;
  take.end = 8 * second;
  CHECK(take.status() == "Recording 0:03");
  take.passLength = 2 * second;
  CHECK(take.pass() == 2);
  CHECK(take.status() == "Recording 0:03 x2");
  take.end = 7 * second;
  CHECK(take.pass() == 1);
  take.end = take.start;
  CHECK(take.pass() == 1);
  take.end = 11 * second + 1;
  CHECK(take.status() == "Recording 0:06 x4");
  take.recording = false;
  CHECK(take.status() == "Waiting");
}
