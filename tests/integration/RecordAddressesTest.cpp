// "Record automations from here" and "Record messages from here": the
// addresses selected in the explorer are recorded by the engine from a point
// of a scenario, and placed in a new box there in one undoable step.
//
// What has to hold:
//  - while stopped, nothing records until an address gets a value; that value
//    starts playback from the point and is where the take starts;
//  - as automations: an automation for every number of the addresses that
//    moved (one for a float, one per axis of a vec2), bound to the address
//    and its index, spanning the values it got; values an automation cannot
//    play (strings) as the states of a scenario in the same box; an address
//    that got nothing is not placed;
//  - as messages: a scenario whose states send the values in order;
//  - undo removes the box, redo puts it back; undo is off while recording.

#include "../unit/FakeDeviceProtocol.hpp"

#include <score/widgets/IntSlider.hpp>

#include <State/Address.hpp>
#include <State/Expression.hpp>

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortContextMenu.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/Execution/PortTap.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/LiveTake.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/State/MessageNode.hpp>

#include <Curve/Settings/CurveSettingsModel.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/DeviceExplorerView.hpp>
#include <Explorer/Explorer/ExplorerMenuFactory.hpp>

#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Execution/ScenarioExecution.hpp>
#include <Scenario/Palette/ScenarioPoint.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Audio/Settings/Model.hpp>
#include <Automation/AutomationModel.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Media/Metro/MetroModel.hpp>
#include <Media/Metro/MetroNode.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Midi/MidiNote.hpp>
#include <Midi/MidiProcess.hpp>
#include <Protocols/MIDI/MIDIProtocolFactory.hpp>
#include <Protocols/MIDI/MIDISpecificSettings.hpp>
#include <Protocols/OSC/OSCSpecificSettings.hpp>
#include <Recording/ApplicationPlugin.hpp>
#include <Recording/Engine/Metronome.hpp>
#include <Recording/Record/RecordTools.hpp>
#include <Recording/Session/RecordMenus.hpp>
#include <Recording/Session/RecordSession.hpp>
#include <Recording/Settings/RecordingSettings.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/selection/SelectionDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/audio/audio_parameter.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/graph_edge.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/common/destination_qualifiers.hpp>

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFocusEvent>
#include <QItemSelectionModel>
#include <QMainWindow>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QSlider>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStatusTipEvent>
#include <QTemporaryDir>
#include <QToolButton>
#include <QUdpSocket>
#include <QWidgetAction>

#include <Patternist/PatternModel.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <libremidi/libremidi.hpp>
#include <libremidi/reader.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Recording.hpp>

#include <dr_wav.h>

#include <cstring>
#include <functional>
#include <optional>

namespace
{
void defaultRecordingSettings(const score::GUIApplicationContext& ctx)
{
  namespace RS = Recording::Settings;
  auto& s = ctx.settings<RS::Model>();
  s.setStart(RS::Starts{}.now);
  s.setStartOn(RS::Grids{}.none);
  s.setLengthBars(0.);
  s.setMuteSource(false);
  s.setCountIn(false);
  s.setPasses(RS::PassKinds{}.one);
  s.setPlayFromHere(false);
  s.setLoopFixedLength(true);
  s.setPlacement(RS::Placements{}.wherePlayed);
  s.setMidiQuantize(RS::Quantizes{}.none);
  s.setTouchRelease(500);
  s.setCaptureBars(4);
  s.setInputLatency(0);
  s.setEngineLatency(false);
  s.setClickSound(RS::ClickSounds{}.classic);
  s.setClickVolume(100);
  s.setClickAccent(true);
  s.setCountInBars(1);
  s.setMetronome(false);
  s.setCountInOnPlay(false);
}

template <typename F>
void run_recording_test(F&& f)
{
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    defaultRecordingSettings(ctx);
    f(ctx);
  });
}

using score::test::spin;
using score::test::spin_until;
Scenario::IntervalModel*
playingBox(const score::GUIApplicationContext& ctx, score::Document& doc, int ms = 20000);
//! A device of the explorer whose addresses the test sets
struct Addresses
{
  Explorer::DeviceDocumentPlugin& plug;
  QString name{QStringLiteral("rec")};

  Addresses(const score::GUIApplicationContext& ctx, score::Document& doc)
      : plug{doc.context().plugin<Explorer::DeviceDocumentPlugin>()}
  {
    score::test::fake::registerFakeProtocol(ctx);
    CommandDispatcher<>{doc.context().commandStack}.submit(new Explorer::Command::LoadDevice{
        plug, Device::Node{score::test::fake::fakeSettings(name, {}), nullptr}});
    REQUIRE(node());
  }

  Device::Node* node() const
  {
    for(auto& n : plug.rootNode())
      if(n.get<Device::DeviceSettings>().name == name)
        return &n;
    return nullptr;
  }

  State::Address add(const QString& addr, ossia::value v)
  {
    auto* dev = node();
    REQUIRE(dev);
    Device::AddressSettings as;
    as.name = addr;
    as.value = std::move(v);
    as.ioType = ossia::access_mode::BI;
    plug.updateProxy.addAddress(Device::NodePath{*dev}, as, dev->childCount());
    return State::Address{name, {addr}};
  }

  void push(const State::Address& a, ossia::value v)
  {
    auto* dev = plug.list().findDevice(name);
    REQUIRE(dev);
    REQUIRE(dev->getDevice());
    auto* n = ossia::net::find_node(
        dev->getDevice()->get_root_node(), "/" + a.path.front().toStdString());
    REQUIRE(n);
    REQUIRE(n->get_parameter());
    n->get_parameter()->push_value(std::move(v));
  }
};

std::vector<Automation::ProcessModel*> automations(const Scenario::IntervalModel& box)
{
  std::vector<Automation::ProcessModel*> r;
  for(auto& p : box.processes)
    if(auto* a = qobject_cast<Automation::ProcessModel*>(&p))
      r.push_back(a);
  return r;
}

Scenario::ProcessModel* subScenario(const Scenario::IntervalModel& box)
{
  for(auto& p : box.processes)
    if(auto* s = qobject_cast<Scenario::ProcessModel*>(&p))
      return s;
  return nullptr;
}

//! The values the states of a scenario send, in time order
std::vector<ossia::value> sent(const Scenario::ProcessModel& sc)
{
  std::vector<std::pair<TimeVal, ossia::value>> v;
  for(auto& st : sc.states)
  {
    const auto date = sc.event(st.eventId()).date();
    for(const auto& m : Process::flatten(st.messages().rootNode()))
      v.emplace_back(date, m.value);
  }
  std::stable_sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first < b.first; });
  std::vector<ossia::value> r;
  for(auto& e : v)
    r.push_back(e.second);
  return r;
}
}

TEST_CASE(
    "Recording addresses as automations starts on the first value and places a box",
    "[recording][addresses]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("rec_x", 0.f);
    const auto v = dev.add("rec_v", ossia::vec2f{0.f, 0.f});
    const auto s = dev.add("rec_s", std::string{});
    const auto still = dev.add("rec_still", 3.f);
    spin(100);

    auto& curves = ctx.settings<Curve::Settings::Model>();
    curves.setPlayWhileRecording(true);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();

    const auto boxes_before = scenar.intervals.size();
    const int commands_before = doc->commandStack().currentIndex();
    const Scenario::Point pt{TimeVal::fromMsecs(1000), 0.3};
    auto* session = rec.recordAddresses(
        scenar, pt, {x, v, s, still}, Recording::AddressPlacement::Automations);
    REQUIRE(session);
    REQUIRE(session->sources() == 4);

    // Nothing plays until an address gets a value
    spin(300);
    CHECK(!exec.isPlaying());
    bool finished = false;
    // The session is gone once its takes are placed: what it made is kept here
    QPointer<Scenario::IntervalModel> placed_box;
    std::vector<Recording::RecordSession::Take> takes;
    QObject::connect(session, &Recording::RecordSession::finished, [&] {
      finished = true;
      placed_box = session->placedBox();
      takes = session->takes();
    });

    dev.push(x, 0.5f);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(300);
    dev.push(x, 0.2f);
    dev.push(v, ossia::vec2f{1.f, 2.f});
    dev.push(s, std::string{"a"});
    spin(200);
    dev.push(x, 0.9f);
    dev.push(s, std::string{"b"});
    spin(300);

    rec.stopSession();
    REQUIRE(spin_until([&] { return finished; }));
    engine.execution().request_stop();
    spin(200);

    REQUIRE(scenar.intervals.size() == boxes_before + 1);
    auto* box = placed_box.data();
    REQUIRE(box);
    CHECK(box->parent() == &scenar);
    // Where playback started, at the point
    CHECK(std::abs((box->date() - pt.date).msec()) < 50.);
    CHECK(box->duration.defaultDuration().msec() > 500.);

    // x, and v's two axes; nothing for the address that did not move
    const auto autos = automations(*box);
    REQUIRE(autos.size() == 3);
    int x_count = 0, v0 = 0, v1 = 0;
    for(auto* a : autos)
    {
      const auto& addr = a->address();
      if(addr.address == x && addr.qualifiers.get().accessors.empty())
      {
        x_count++;
        CHECK(std::abs(a->min() - 0.2) < 1e-6);
        CHECK(std::abs(a->max() - 0.9) < 1e-6);
      }
      else if(addr.address == v && addr.qualifiers.get().accessors.size() == 1)
      {
        (addr.qualifiers.get().accessors[0] == 0 ? v0 : v1)++;
      }
      CHECK(addr.address != still);
    }
    CHECK(x_count == 1);
    CHECK(v0 == 1);
    CHECK(v1 == 1);

    // The strings, as messages, in order
    auto* sc = subScenario(*box);
    REQUIRE(sc);
    const auto vals = sent(*sc);
    REQUIRE(vals.size() >= 2);
    CHECK(vals[vals.size() - 2] == ossia::value{std::string{"a"}});
    CHECK(vals.back() == ossia::value{std::string{"b"}});

    // One undoable step
    REQUIRE(doc->commandStack().currentIndex() == commands_before + 1);
    doc->commandStack().undo();
    CHECK(scenar.intervals.size() == boxes_before);
    doc->commandStack().redo();
    CHECK(scenar.intervals.size() == boxes_before + 1);
  });
}

TEST_CASE(
    "Recording addresses as messages places their values as states",
    "[recording][addresses]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("msg_x", 0);
    spin(100);

    ctx.settings<Curve::Settings::Model>().setPlayWhileRecording(true);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();

    auto* session = rec.recordAddresses(
        scenar, {TimeVal::zero(), 0.5}, {x}, Recording::AddressPlacement::Messages);
    REQUIRE(session);
    bool finished = false;
    // The session is gone once its takes are placed: what it made is kept here
    QPointer<Scenario::IntervalModel> placed_box;
    std::vector<Recording::RecordSession::Take> takes;
    QObject::connect(session, &Recording::RecordSession::finished, [&] {
      finished = true;
      placed_box = session->placedBox();
      takes = session->takes();
    });

    dev.push(x, 1);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(200);
    dev.push(x, 2);
    spin(200);
    dev.push(x, 3);
    spin(200);

    // Stopping playback ends it too
    engine.execution().request_stop();
    REQUIRE(spin_until([&] { return finished; }));

    auto* box = placed_box.data();
    REQUIRE(box);
    CHECK(automations(*box).empty());
    auto* sc = subScenario(*box);
    REQUIRE(sc);
    const auto vals = sent(*sc);
    REQUIRE(vals.size() == 3);
    CHECK(vals[0] == ossia::value{1});
    CHECK(vals[1] == ossia::value{2});
    CHECK(vals[2] == ossia::value{3});
  });
}

namespace
{
//! Messages of the addresses "cue", a number, "bang" and "early", impulses,
//! recorded by a session that starts as `start` says
struct ImpulseTake
{
  using Start = Recording::RecordOptions::Start;
  const score::GUIApplicationContext& ctx;
  score::Document& doc{*score::test::new_document(ctx)};
  Addresses dev{ctx, doc};
  State::Address cue{dev.add("cue", 0)};
  State::Address bang{dev.add("bang", ossia::impulse{})};
  State::Address early{dev.add("early", ossia::impulse{})};
  Execution::DocumentPlugin& exec{doc.context().plugin<Execution::DocumentPlugin>()};
  bool finished{};
  QPointer<Scenario::IntervalModel> box;
  QObject context{nullptr};

  void record(Start start, bool playOnFirst)
  {
    ctx.settings<Curve::Settings::Model>().setPlayWhileRecording(playOnFirst);
    Recording::RecordOptions opt;
    opt.start = start;
    auto* session = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>().recordAddresses(
        score::test::base_scenario(doc), {TimeVal::fromMsecs(1000), 0.5},
        {cue, bang, early}, Recording::AddressPlacement::Messages, opt);
    REQUIRE(session);
    QObject::connect(session, &Recording::RecordSession::finished, &context, [this, session] {
      finished = true;
      box = session->placedBox();
    });
  }

  void play()
  {
    ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution().request_play_global(true);
  }

  //! Every take records for a while: what comes now is not at its start
  void waitRecording()
  {
    REQUIRE(spin_until([] {
      const auto& takes = Process::LiveTakes::instance().takes();
      return takes.size() == 3 && ossia::all_of(takes, [](auto* t) {
        return t->recording && TimeVal{t->end - t->start}.msec() > 100.;
      });
    }, 30000));
  }

  //! Sends a number and waits until the session has recorded it, and so
  //! what was sent before it
  void sendCue(int v)
  {
    const auto count = [] {
      std::size_t n = 0;
      for(auto* t : Process::LiveTakes::instance().takes())
        n += t->valueCount();
      return n;
    };
    const auto before = count();
    dev.push(cue, v);
    REQUIRE(spin_until([&] { return count() > before; }, 30000));
  }

  //! What each address is sent, with its date in the take
  std::vector<std::pair<TimeVal, State::Message>> stop()
  {
    ctx.guiApplicationPlugin<Recording::ApplicationPlugin>().stopSession();
    REQUIRE(spin_until([this] { return finished; }, 30000));
    ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution().request_stop();
    REQUIRE(spin_until([this] { return !exec.isPlaying(); }, 30000));
    REQUIRE(box);
    auto* sc = subScenario(*box);
    REQUIRE(sc);
    std::vector<std::pair<TimeVal, State::Message>> r;
    for(auto& st : sc->states)
      for(auto& m : Process::flatten(st.messages().rootNode()))
        r.emplace_back(sc->event(st.eventId()).date(), std::move(m));
    ossia::sort(r, [](const auto& a, const auto& b) { return a.first < b.first; });
    return r;
  }
};

using DatedMessages = std::vector<std::pair<TimeVal, State::Message>>;
std::vector<TimeVal> datesOf(const DatedMessages& messages, const State::Address& a)
{
  std::vector<TimeVal> r;
  for(const auto& [date, m] : messages)
    if(m.address.address == a)
      r.push_back(date);
  return r;
}
std::vector<ossia::value> valuesOf(const DatedMessages& messages, const State::Address& a)
{
  std::vector<ossia::value> r;
  for(const auto& [date, m] : messages)
    if(m.address.address == a)
      r.push_back(m.value);
  return r;
}
}

TEST_CASE(
    "A take does not start with an impulse that did not come", "[recording][messages]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    ImpulseTake t{ctx};
    t.record(ImpulseTake::Start::FirstEvent, true);
    t.dev.push(t.cue, 3);
    t.waitRecording();
    t.dev.push(t.bang, ossia::impulse{});
    t.sendCue(4);

    const auto messages = t.stop();
    CHECK(valuesOf(messages, t.cue) == std::vector<ossia::value>{3, 4});
    const auto bangs = datesOf(messages, t.bang);
    REQUIRE(bangs.size() == 1);
    CHECK(bangs[0] > TimeVal::zero());
    CHECK(datesOf(messages, t.early).empty());
  });
}

TEST_CASE(
    "A take started by the user's playback does not start with an impulse received before",
    "[recording][messages][on-play]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    using Start = ImpulseTake::Start;
    for(const auto start : {Start::OnPlay, Start::FirstEvent})
    {
      ImpulseTake t{ctx};
      INFO((start == Start::OnPlay ? "on play" : "first event, played by hand"));
      t.record(start, false);
      t.dev.push(t.cue, 7);
      t.dev.push(t.early, ossia::impulse{});
      QCoreApplication::processEvents();
      REQUIRE(!t.exec.isPlaying());
      // The session has not had a turn of the event loop to take this one
      t.dev.push(t.bang, ossia::impulse{});
      t.play();
      t.waitRecording();
      t.dev.push(t.bang, ossia::impulse{});
      t.dev.push(t.early, ossia::impulse{});
      t.sendCue(8);

      const auto messages = t.stop();
      CHECK(valuesOf(messages, t.cue) == std::vector<ossia::value>{7, 8});
      CHECK(datesOf(messages, t.cue).front() == TimeVal::zero());
      for(const auto& address : {t.bang, t.early})
      {
        const auto bangs = datesOf(messages, address);
        REQUIRE(bangs.size() == 1);
        CHECK(bangs[0] > TimeVal::zero());
      }
      score::test::close_all_documents(ctx);
    }
  });
}

TEST_CASE(
    "The impulse that starts a take on the first event is in it", "[recording][messages]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    ImpulseTake t{ctx};
    t.record(ImpulseTake::Start::FirstEvent, true);
    t.dev.push(t.bang, ossia::impulse{});
    t.waitRecording();
    t.sendCue(4);

    const auto messages = t.stop();
    const auto bangs = datesOf(messages, t.bang);
    REQUIRE(bangs.size() == 1);
    CHECK(bangs[0] == TimeVal::zero());
  });
}

TEST_CASE("A recording of addresses stopped before any value places nothing", "[recording][addresses]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("none_x", 0.f);
    spin(100);

    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    const auto boxes_before = scenar.intervals.size();
    const int commands_before = doc->commandStack().currentIndex();
    auto* session = rec.recordAddresses(
        scenar, {TimeVal::zero(), 0.5}, {x}, Recording::AddressPlacement::Automations);
    REQUIRE(session);
    bool finished = false;
    // The session is gone once its takes are placed: what it made is kept here
    QPointer<Scenario::IntervalModel> placed_box;
    std::vector<Recording::RecordSession::Take> takes;
    QObject::connect(session, &Recording::RecordSession::finished, [&] {
      finished = true;
      placed_box = session->placedBox();
      takes = session->takes();
    });
    spin(200);
    rec.stopSession();
    REQUIRE(spin_until([&] { return finished; }));
    CHECK(!exec.isPlaying());
    CHECK(scenar.intervals.size() == boxes_before);
    CHECK(doc->commandStack().currentIndex() == commands_before);
    // Another can start
    CHECK(spin_until([&] { return rec.session() == nullptr; }));
  });
}

TEST_CASE("An audio address is recorded to a sound in the new box", "[recording][addresses][audio]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* audio = plug.list().audioDevice();
    REQUIRE(audio);
    const State::Address out{audio->name(), {"out", "main"}};

    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    const auto boxes_before = scenar.intervals.size();

    auto* session = rec.recordAddresses(
        scenar, {TimeVal::fromMsecs(500), 0.4}, {out},
        Recording::AddressPlacement::Automations);
    REQUIRE(session);
    REQUIRE(session->sources() == 1);
    bool finished = false;
    // The session is gone once its takes are placed: what it made is kept here
    QPointer<Scenario::IntervalModel> placed_box;
    std::vector<Recording::RecordSession::Take> takes;
    QObject::connect(session, &Recording::RecordSession::finished, [&] {
      finished = true;
      placed_box = session->placedBox();
      takes = session->takes();
    });
    // A sound sends no first message: it records from the point at once
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(1000);
    rec.stopSession();
    REQUIRE(spin_until([&] { return finished; }));
    engine.execution().request_stop();
    spin(200);

    REQUIRE(scenar.intervals.size() == boxes_before + 1);
    auto* box = placed_box.data();
    REQUIRE(box);
    CHECK(std::abs((box->date() - TimeVal::fromMsecs(500)).msec()) < 60.);
    Process::ProcessModel* sound{};
    for(auto& p : box->processes)
      if(p.concreteKey() == Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get())
        sound = &p;
    REQUIRE(sound);
    CHECK(!sound->loops());
    REQUIRE(takes.size() == 1);
    CHECK(QFile::exists(takes[0].file));
    CHECK(takes[0].file.endsWith(".wav"));
  });
}

TEST_CASE("Addresses recorded into a box: its processes, from where they started", "[recording][addresses][box]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("box_x", 0.f);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* audio = plug.list().audioDevice();
    REQUIRE(audio);
    const State::Address out{audio->name(), {"out", "main"}};
    spin(100);

    // The root of the document, as its node view at the centre shows it
    auto& box = score::test::base_interval(*doc);
    const auto before = box.processes.size();

    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(1000);

    auto* session = rec.recordAddressesInto(box, {x, out}, Recording::AddressPlacement::Automations);
    REQUIRE(session);
    REQUIRE(session->sources() == 2);
    bool finished = false;
    std::vector<Recording::RecordSession::Take> takes;
    QObject::connect(session, &Recording::RecordSession::finished, [&] {
      finished = true;
      takes = session->takes();
    });
    spin(300);
    dev.push(x, 0.25f);
    spin(300);
    dev.push(x, 0.75f);
    spin(300);
    rec.stopSession();
    REQUIRE(spin_until([&] { return finished; }));
    engine.execution().request_stop();
    spin(200);

    // An automation and a sound, in the box itself
    REQUIRE(box.processes.size() == before + 2);
    Automation::ProcessModel* autom{};
    Process::ProcessModel* sound{};
    for(auto& p : box.processes)
    {
      if(auto* a = qobject_cast<Automation::ProcessModel*>(&p))
        autom = a;
      else if(p.concreteKey() == Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get())
        sound = &p;
    }
    REQUIRE(autom);
    REQUIRE(sound);
    CHECK(autom->address().address == x);
    CHECK(std::abs(autom->max() - 0.75) < 1e-6);
    // Started a second in: their content too
    CHECK(autom->startOffset() < TimeVal::fromMsecs(-900));
    CHECK(sound->startOffset() < TimeVal::fromMsecs(-900));
    CHECK(!sound->loops());

    // One step
    doc->commandStack().undo();
    CHECK(box.processes.size() == before);
  });
}

TEST_CASE("Addresses recorded into a box at its start: their processes start with it", "[recording][addresses][box][placement]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("start_x", 0.f);
    spin(100);
    auto& box = score::test::base_interval(*doc);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(1000);

    auto opt = rec.defaultOptions();
    opt.start = Recording::RecordOptions::Start::Now;
    opt.lengthBars = 0.;
    opt.passes = Recording::RecordOptions::Passes::One;
    opt.placement = Recording::RecordOptions::Placement::AtStart;
    auto* session
        = rec.recordAddressesInto(box, {x}, Recording::AddressPlacement::Automations, {}, opt);
    REQUIRE(session);
    bool finished = false;
    QObject::connect(session, &Recording::RecordSession::finished, [&] { finished = true; });
    spin(300);
    dev.push(x, 0.25f);
    spin(300);
    dev.push(x, 0.75f);
    spin(300);
    rec.stopSession();
    REQUIRE(spin_until([&] { return finished; }));
    engine.execution().request_stop();
    spin(200);

    const auto autos = automations(box);
    REQUIRE(autos.size() == 1);
    CHECK(autos.front()->address().address == x);
    CHECK(autos.front()->startOffset() == TimeVal::zero());
  });
}

namespace
{
void write_dc(const QString& path, int rate, int frames, float value)
{
  drwav_data_format fmt{};
  fmt.container = drwav_container_riff;
  fmt.format = DR_WAVE_FORMAT_IEEE_FLOAT;
  fmt.channels = 1;
  fmt.sampleRate = drwav_uint32(rate);
  fmt.bitsPerSample = 32;
  drwav wav;
  REQUIRE(drwav_init_file_write(&wav, path.toStdString().c_str(), &fmt, nullptr));
  std::vector<float> data(frames, value);
  REQUIRE(drwav_write_pcm_frames(&wav, frames, data.data()) == drwav_uint64(frames));
  drwav_uninit(&wav);
}
}

TEST_CASE("A path received by a Sound's File inlet plays that file, the document keeping its own", "[recording][sound][file-inlet]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const int rate = ctx.settings<Audio::Settings::Model>().getRate();
    const QString a = dir.filePath("quiet.wav");
    const QString b = dir.filePath("loud.wav");
    write_dc(a, rate, rate * 20, 0.25f);
    write_dc(b, rate, rate * 20, 0.75f);

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Addresses dev{ctx, *doc};
    const auto path = dev.add("path", ossia::value{std::string{}});

    auto& scenar = score::test::base_scenario(*doc);
    Media::Sound::ProcessModel* sound{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      auto& box = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(10000), 0.1});
      sound = static_cast<Media::Sound::ProcessModel*>(m.createProcessInNewSlot(
          box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), a));
      m.commit();
    }
    REQUIRE(sound);
    REQUIRE(sound->fileInlet);
    REQUIRE(sound->inlets().size() == 1);
    // A file control: a chooser in the inspector and the node, files dropped on it
    CHECK(qobject_cast<Process::AudioFileChooser*>(sound->inlets()[0]));
    sound->fileInlet->setAddress(State::AddressAccessor{path});

    // What it plays, recorded
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    Recording::RecordOptions opt;
    opt.target = Recording::RecordOptions::Target::FileOnly;
    Recording::RecordSession session{doc->context(), opt};
    REQUIRE(session.addSource(*sound->outlet));
    bool finished = false;
    QObject::connect(&session, &Recording::RecordSession::finished, [&] { finished = true; });
    REQUIRE(session.start());
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(800);
    dev.push(path, ossia::value{b.toStdString()});
    spin(1200);
    session.stop();
    REQUIRE(spin_until([&] { return finished; }));
    engine.execution().request_stop();
    spin(200);

    REQUIRE(session.takes().size() == 1);
    drwav wav;
    REQUIRE(drwav_init_file(&wav, session.takes()[0].file.toStdString().c_str(), nullptr));
    const int ch = wav.channels;
    std::vector<float> v(std::size_t(wav.totalPCMFrameCount) * ch);
    drwav_read_pcm_frames_f32(&wav, wav.totalPCMFrameCount, v.data());
    drwav_uninit(&wav);
    const std::size_t frames = v.size() / ch;
    REQUIRE(frames > std::size_t(rate));
    // The document's file first, then the one received
    CHECK(std::abs(v[(rate / 4) * ch]) == Catch::Approx(0.25).margin(0.02));
    CHECK(std::abs(v[(frames - rate / 4) * ch]) == Catch::Approx(0.75).margin(0.02));
    // The document is as it was
    CHECK(sound->userFilePath() == a);

    // The file is saved once, in the File control
    JSONReader r;
    r.readFrom(static_cast<const Process::ProcessModel&>(*sound));
    auto json = readJson(r.toByteArray());
    REQUIRE(json.HasMember("FileInlet"));
    CHECK(!json.HasMember("File"));

    // Documents from before the inlet load with one, holding their file
    json.RemoveMember("FileInlet");
    json.AddMember("File", rapidjson::Value{a.toStdString().c_str(), json.GetAllocator()}, json.GetAllocator());
    JSONWriter w{json};
    auto old = std::make_unique<Media::Sound::ProcessModel>(w, sound->parent());
    REQUIRE(old->fileInlet);
    CHECK(old->inlets().size() == 1);
    CHECK(old->userFilePath() == a);
    CHECK(Media::Sound::fileOf(*old->fileInlet) == a);
  });
}

namespace
{
//! A 16-bit AIFF, which the Sound process reads in memory where it maps a WAV
void write_dc_aiff(const QString& path, int rate, int frames, double value)
{
  QByteArray d;
  const auto be = [&](quint64 v, int bytes) {
    for(int i = bytes - 1; i >= 0; i--)
      d.append(char((v >> (8 * i)) & 0xFF));
  };
  d.append("FORM");
  be(4 + 8 + 18 + 8 + 8 + quint64(frames) * 2, 4);
  d.append("AIFF");
  d.append("COMM");
  be(18, 4);
  be(1, 2);
  be(quint64(frames), 4);
  be(16, 2);
  // The rate as an 80-bit extended float
  int exponent = 16383 + 63;
  quint64 mantissa = quint64(rate);
  while(!(mantissa & (quint64{1} << 63)))
  {
    mantissa <<= 1;
    exponent--;
  }
  be(quint64(exponent), 2);
  be(mantissa, 8);
  d.append("SSND");
  be(8 + quint64(frames) * 2, 4);
  be(0, 4);
  be(0, 4);
  const auto sample = quint16(qint16(value * 32767.));
  for(int i = 0; i < frames; i++)
    be(sample, 2);
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  REQUIRE(f.write(d) == d.size());
}
}

TEST_CASE("A Sound whose file changes kind while playing keeps the cable into its File inlet", "[recording][sound][file-inlet][cable]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const int rate = ctx.settings<Audio::Settings::Model>().getRate();
    const QString a = dir.filePath("mapped.wav");
    const QString b = dir.filePath("in-memory.aiff");
    write_dc(a, rate, rate * 20, 0.25f);
    write_dc_aiff(b, rate, rate * 20, 0.75);

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    Media::Sound::ProcessModel* sound{};
    Automation::ProcessModel* autom{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      auto& box = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(10000), 0.1});
      sound = static_cast<Media::Sound::ProcessModel*>(m.createProcessInNewSlot(
          box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), a));
      autom = static_cast<Automation::ProcessModel*>(m.createProcessInNewSlot(
          box, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {}));
      REQUIRE(sound);
      REQUIRE(autom);
      m.createCable(sm, *autom->outlet, *sound->fileInlet, Process::CableType::ImmediateGlutton);
      m.commit();
    }
    REQUIRE(sound->fileInlet->cables().size() == 1);
    const auto cable = sound->fileInlet->cables()[0].find(doc->context()).id();
    REQUIRE(sound->outlet->cables().empty());

    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(500);

    // The cable's edge ends at the node the inlet is registered with
    auto& setup = exec.context().setup;
    const auto edge_reaches_inlet = [&] {
      auto e = setup.m_cables.find(cable);
      auto i = setup.inlets.find(sound->fileInlet.get());
      return e != setup.m_cables.end() && i != setup.inlets.end() && e->second
             && e->second->in_node == i->second.first;
    };
    REQUIRE(edge_reaches_inlet());
    const auto before = setup.inlets.find(sound->fileInlet.get())->second.first;

    // Another kind of file: another node plays it
    sound->setFile(b);
    REQUIRE(spin_until([&] {
      auto i = setup.inlets.find(sound->fileInlet.get());
      return i != setup.inlets.end() && i->second.first != before;
    }));
    spin(300);
    CHECK(edge_reaches_inlet());
    // A file that says nothing of its tempo has none
    CHECK(!sound->file()->knownTempo());

    engine.execution().request_stop();
    spin(200);
  });
}

TEST_CASE("A loop of a sound card input is recorded up to its end, the latency included", "[recording][addresses][latency][bars]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto& audio_settings = ctx.settings<Audio::Settings::Model>();
    if(audio_settings.getDefaultIn() < 2)
    {
      audio_settings.setDefaultIn(2);
      spin(2000);
    }
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* audio = doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice();
    REQUIRE(audio);
    REQUIRE(audio->getDevice());
    auto* in = ossia::net::find_node(audio->getDevice()->get_root_node(), "/in/main");
    if(!in || !dynamic_cast<ossia::audio_parameter*>(in->get_parameter()))
      SKIP("no input on the audio device of this run (SCORE_AUDIO_BACKEND)");

    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    // The frames of the whole take, and of the loop cut from it
    const auto run = [&](int latency) -> std::pair<int64_t, int64_t> {
      auto* box = playingBox(ctx, *doc);
      REQUIRE(box);
      Recording::RecordOptions opt;
      opt.lengthBars = 1.;
      opt.inputLatencyMs = latency;
      Recording::RecordSession session{doc->context(), opt};
      REQUIRE(session.addAddress(State::Address{audio->name(), {"in", "main"}}));
      session.placeInBox(*box, Recording::AddressPlacement::Automations, {});
      bool finished = false;
      QObject::connect(&session, &Recording::RecordSession::finished, [&] { finished = true; });
      REQUIRE(session.start());
      // By itself, after a bar: 2 s
      REQUIRE(spin_until([&] { return finished; }));
      engine.execution().request_stop();
      spin(300);
      REQUIRE(session.takes().size() == 1);
      const QFileInfo take{session.takes()[0].file};
      const auto frames = [](const QString& f) {
        int channels{};
        const auto samples = score::test::read_wav(f, channels);
        REQUIRE(channels > 0);
        return int64_t(samples.size() / channels);
      };
      return {
          frames(take.filePath()),
          frames(take.absolutePath() + "/" + take.completeBaseName() + "-pass1.wav")};
    };
    const auto [take0, loop0] = run(0);
    const auto [take1, loop1] = run(100);
    CHECK(loop1 == loop0);
    // And two frames, for the bars that are not a whole number of them
    CHECK(take0 == loop0 + 2);
    // 100 ms of 2 s
    CHECK(take1 == loop1 + loop1 / 20 + 2);
  });
}

TEST_CASE("The last pass of a sound card input is recorded up to its end when its box is over", "[recording][addresses][latency][bars]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto& audio_settings = ctx.settings<Audio::Settings::Model>();
    if(audio_settings.getDefaultIn() < 2)
    {
      audio_settings.setDefaultIn(2);
      spin(2000);
    }
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* audio = doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice();
    REQUIRE(audio);
    REQUIRE(audio->getDevice());
    auto* in = ossia::net::find_node(audio->getDevice()->get_root_node(), "/in/main");
    if(!in || !dynamic_cast<ossia::audio_parameter*>(in->get_parameter()))
      SKIP("no input on the audio device of this run (SCORE_AUDIO_BACKEND)");

    // Four bars, the document going on after it
    auto* box = playingBox(ctx, *doc, 8000);
    REQUIRE(box);
    Recording::RecordOptions opt;
    // As the settings make them
    opt.startRate = 1.;
    opt.passBars = 1.;
    opt.passes = Recording::RecordOptions::Passes::LastOnly;
    opt.inputLatencyMs = 100;
    Recording::RecordSession session{doc->context(), opt};
    REQUIRE(session.addAddress(State::Address{audio->name(), {"in", "main"}}));
    session.placeInBox(*box, Recording::AddressPlacement::Automations, {});
    bool finished = false;
    QObject::connect(&session, &Recording::RecordSession::finished, [&] { finished = true; });
    REQUIRE(session.start());
    REQUIRE(spin_until([&] { return finished; }, 20000));
    CHECK(doc->context().plugin<Execution::DocumentPlugin>().isPlaying());
    ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution().request_stop();
    spin(300);

    REQUIRE(session.takes().size() == 1);
    const auto& take = session.takes()[0];
    constexpr int64_t bar = 4 * ossia::quarter_duration<int64_t>;
    CHECK(take.endDate == 4 * bar);
    REQUIRE(take.startDate % bar == 0);
    const int64_t bars = (take.endDate - take.startDate) / bar;
    REQUIRE(bars >= 1);
    const QFileInfo file{take.file};
    const auto frames = [](const QString& f) {
      int channels{};
      const auto samples = score::test::read_wav(f, channels);
      REQUIRE(channels > 0);
      return int64_t(samples.size() / channels);
    };
    const int64_t pass
        = frames(file.absolutePath() + "/" + file.completeBaseName() + "-pass1.wav");
    CHECK(frames(file.filePath()) == bars * pass + pass / 20 + 2);
  });
}

TEST_CASE("The File control of a Sound is its file", "[recording][sound][file-inlet]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const int rate = ctx.settings<Audio::Settings::Model>().getRate();
    const QString a = dir.filePath("first.wav");
    const QString b = dir.filePath("from-control.wav");
    const QString c = dir.filePath("chosen.wav");
    write_dc(a, rate, rate * 2, 0.25f);
    write_dc(b, rate, rate * 2, 0.5f);
    write_dc(c, rate, rate * 2, 0.75f);

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Media::Sound::ProcessModel* sound{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      auto& box = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(10000), 0.1});
      sound = static_cast<Media::Sound::ProcessModel*>(m.createProcessInNewSlot(
          box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), a));
      m.commit();
    }
    REQUIRE(sound);
    // Made with a file: the control shows it
    CHECK(Media::Sound::fileOf(*sound->fileInlet) == a);
    // Chosen in the control: the process's file
    sound->fileInlet->setValue(b.toStdString());
    CHECK(sound->userFilePath() == b);
    CHECK(sound->file()->absoluteFileName() == b);
    // Changed by the command: the control's too
    sound->setFile(c);
    CHECK(sound->userFilePath() == c);
    CHECK(Media::Sound::fileOf(*sound->fileInlet) == c);
  });
}

TEST_CASE("A sound card input is recorded earlier by the latency set", "[recording][addresses][latency]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    // Two input channels: the audio engine starts again with them
    auto& audio_settings = ctx.settings<Audio::Settings::Model>();
    if(audio_settings.getDefaultIn() < 2)
    {
      audio_settings.setDefaultIn(2);
      spin(2000);
    }
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* audio = plug.list().audioDevice();
    REQUIRE(audio);
    auto* odev = audio->getDevice();
    REQUIRE(odev);
    auto* in = ossia::net::find_node(odev->get_root_node(), "/in/main");
    // The driver's own (the dummy driver has silent ones)
    auto* in_param = in ? dynamic_cast<ossia::audio_parameter*>(in->get_parameter()) : nullptr;
    if(!in_param || in_param->audio.empty())
      SKIP("no input channel on the audio device of this run (SCORE_AUDIO_BACKEND)");
    const State::Address addr{audio->name(), {"in", "main"}};

    Scenario::IntervalModel* box{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      box = &m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(10000), 0.1});
      m.commit();
    }
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    const auto run = [&](int latency) -> std::pair<int64_t, int64_t> {
      // Playing, steadily: the first playback of a test app is stopped by
      // the audio engine starting
      bool steady = false;
      for(int i = 0; i < 5 && !steady; i++)
      {
        if(!exec.isPlaying())
          engine.execution().request_play_global(true);
        spin(1500);
        steady = exec.isPlaying();
      }
      REQUIRE(steady);
      Recording::RecordOptions opt;
      opt.start = Recording::RecordOptions::Start::Now;
      opt.inputLatencyMs = latency;
      Recording::RecordSession session{doc->context(), opt};
      REQUIRE(session.addAddress(addr));
      session.placeInBox(*box, Recording::AddressPlacement::Automations, {});
      bool finished = false;
      QObject::connect(&session, &Recording::RecordSession::finished, [&] { finished = true; });
      REQUIRE(session.start());
      spin(1200);
      session.stop();
      REQUIRE(spin_until([&] { return finished; }));
      engine.execution().request_stop();
      spin(300);
      Process::ProcessModel* sound{};
      for(auto& p : box->processes)
        if(p.concreteKey() == Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get())
          sound = &p;
      REQUIRE(sound);
      REQUIRE(session.takes().size() == 1);
      const auto r = std::make_pair(sound->startOffset().impl, session.takes()[0].startDate);
      doc->commandStack().undo();
      return r;
    };
    // The file starts where its first sample was heard: without latency, at
    // the take's start; with 100 ms, 100 ms before it
    const auto [off0, start0] = run(0);
    const auto [off1, start1] = run(100);
    CHECK(off0 + start0 == 0);
    CHECK(std::abs((off1 + start1) - 70560000) < 705600);
  });
}

TEST_CASE(
    "What plays in a bus with card inputs is recorded without their latency",
    "[recording][sound][latency]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const int rate = ctx.settings<Audio::Settings::Model>().getRate();
    const QString file = dir.filePath("played.wav");
    write_dc(file, rate, rate * 20, 0.25f);

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* audio
        = doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice();
    REQUIRE(audio);
    Device::FullAddressSettings bus;
    bus.address = State::Address{audio->name(), {"mon"}};
    bus.extendedAttributes["audio-kind"] = std::string{"in"};
    bus.extendedAttributes["audio-channels"] = 2;
    bus.extendedAttributes["audio-mapping"] = ossia::audio_mapping{0, 1};
    audio->addAddress(bus);
    const auto monitored = [&] {
      auto* odev = audio->getDevice();
      auto* node = odev ? ossia::net::find_node(odev->get_root_node(), "/mon") : nullptr;
      auto* p = node ? dynamic_cast<ossia::virtual_audio_parameter*>(node->get_parameter())
                     : nullptr;
      return p && !p->input_mapping.empty();
    };

    auto& scenar = score::test::base_scenario(*doc);
    Media::Sound::ProcessModel* sound{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      auto& box = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(10000), 0.1});
      sound = static_cast<Media::Sound::ProcessModel*>(m.createProcessInNewSlot(
          box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), file));
      m.commit();
    }
    REQUIRE(sound);
    sound->outlet->setAddress(State::AddressAccessor{bus.address});

    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    for(const int latency : {0, 100})
    {
      INFO("latency: " << latency);
      // The first playback of a test app is stopped by the audio engine starting
      for(int i = 0; i < 5 && !exec.isPlaying(); i++)
      {
        engine.execution().request_play_global(true);
        spin(1500);
      }
      REQUIRE(exec.isPlaying());
      REQUIRE(monitored());

      Recording::RecordOptions opt;
      opt.inputLatencyMs = latency;
      Recording::RecordSession session{doc->context(), opt};
      REQUIRE(session.addSource(*sound->outlet));
      bool finished = false;
      QObject::connect(
          &session, &Recording::RecordSession::finished, [&] { finished = true; });
      REQUIRE(session.start());
      spin(1200);
      session.stop();
      REQUIRE(spin_until([&] { return finished; }));
      engine.execution().request_stop();
      spin(300);

      REQUIRE(session.takes().size() == 1);
      const auto& take = session.takes()[0];
      REQUIRE(take.placed);
      CHECK(take.placed->startOffset().impl + take.startDate == 0);
      doc->commandStack().undo();
    }
  });
}

namespace
{
//! "client:port" of an ALSA sequencer port whose name contains `name`
QString alsaPort(const QString& name)
{
  QProcess p;
  // Ports other programs write to: score's inputs
  p.start("aconnect", {"-o", "-l"});
  if(!p.waitForFinished(3000))
    return {};
  QString client;
  for(const auto& line : QString::fromUtf8(p.readAllStandardOutput()).split('\n'))
  {
    if(line.startsWith("client "))
      client = line.section(' ', 1, 1).chopped(1);
    else if(line.contains(name))
      return client + ":" + line.trimmed().section(' ', 0, 0);
  }
  return {};
}
}

TEST_CASE("A MIDI device of the explorer is recorded as notes", "[recording][addresses][midi-device]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    if(QStandardPaths::findExecutable("aseqsend").isEmpty()
       || QStandardPaths::findExecutable("aconnect").isEmpty())
      SKIP("needs ALSA's aseqsend and aconnect");
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& devices = doc->context().plugin<Explorer::DeviceDocumentPlugin>();

    // A MIDI input of its own, which notes are sent to from outside
    Device::DeviceSettings dev;
    dev.name = "keys";
    dev.protocol = Protocols::MIDIInputProtocolFactory::static_concreteKey();
    Protocols::MIDISpecificSettings ms;
    ms.io = Protocols::MIDISpecificSettings::IO::In;
    ms.handle.api = libremidi::API::ALSA_SEQ;
    ms.virtualPort = true;
    ms.handle.port_name = "score-record-test";
    ms.handle.display_name = "score-record-test";
    dev.deviceSpecificSettings = QVariant::fromValue(ms);
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Explorer::Command::LoadDevice{devices, Device::Node{dev, nullptr}});
    spin(500);
    // score names the virtual port of an input after its device: "i <name>"
    const QString port = alsaPort("i keys");
    if(port.isEmpty())
      SKIP("the MIDI input did not appear in ALSA");

    auto& scenar = score::test::base_scenario(*doc);
    Scenario::IntervalModel* box{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      box = &m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(20000), 0.1});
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

    Recording::RecordOptions opt;
    opt.start = Recording::RecordOptions::Start::Now;
    Recording::RecordSession session{doc->context(), opt};
    REQUIRE(session.addAddress(State::Address{"keys", {}}));
    session.placeInBox(*box, Recording::AddressPlacement::Automations, {});
    bool finished = false;
    QObject::connect(&session, &Recording::RecordSession::finished, [&] { finished = true; });
    REQUIRE(session.start());
    spin(400);
    QProcess::execute("aseqsend", {"-p", port, "90", "3C", "64"});
    spin(500);
    QProcess::execute("aseqsend", {"-p", port, "80", "3C", "00"});
    spin(400);
    session.stop();
    REQUIRE(spin_until([&] { return finished; }));
    engine.execution().request_stop();
    spin(200);

    Midi::ProcessModel* midi{};
    for(auto& p : box->processes)
      if(auto* m = qobject_cast<Midi::ProcessModel*>(&p))
        midi = m;
    INFO(session.warnings().join(" | ").toStdString());
    REQUIRE(midi);
    REQUIRE(midi->notes.size() == 1);
    CHECK(midi->notes.begin()->pitch() == 60);
  });
}

TEST_CASE("Addresses recorded for a number of bars loop as a port's take does", "[recording][addresses][bars]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* audio = plug.list().audioDevice();
    REQUIRE(audio);
    const State::Address out{audio->name(), {"out", "main"}};
    Scenario::IntervalModel* box{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      box = &m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(20000), 0.1});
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

    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto opt = rec.defaultOptions();
    opt.startRate = 1.;
    opt.lengthBars = 1.;
    opt.loopFixedLength = true;
    opt.placement = Recording::RecordOptions::Placement::AtStart;
    opt.target = Recording::RecordOptions::Target::ThisBox;
    auto* session = rec.recordAddressesInto(
        *box, {out}, Recording::AddressPlacement::Automations, {}, opt);
    REQUIRE(session);
    bool finished = false;
    QObject::connect(session, &Recording::RecordSession::finished, [&] { finished = true; });
    // A bar is 2 s at 120: it ends by itself
    for(int i = 0; i < 16 && !finished; i++)
    {
      spin(500);
    }
    REQUIRE(finished);
    engine.execution().request_stop();
    spin(300);
    Process::ProcessModel* sound{};
    for(auto& p : box->processes)
      if(p.concreteKey() == Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get())
        sound = &p;
    REQUIRE(sound);
    CHECK(sound->loops());
    CHECK(sound->loopDuration().impl == int64_t(4 * 352800000LL));
  });
}

namespace
{
//! A box in a new document's scenario, the document playing
Scenario::IntervalModel* playingBox(
    const score::GUIApplicationContext& ctx, score::Document& doc, int ms)
{
  auto& scenar = score::test::base_scenario(doc);
  Scenario::IntervalModel* box{};
  {
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
    auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
    box = &m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(ms), 0.1});
    m.commit();
  }
  auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
  auto& exec = doc.context().plugin<Execution::DocumentPlugin>();
  for(int i = 0; i < 5 && !exec.isPlaying(); i++)
  {
    engine.execution().request_play_global(true);
    spin(1500);
  }
  return exec.isPlaying() ? box : nullptr;
}
}

TEST_CASE("Numbers of addresses recorded for a number of bars are automations placed as a loop", "[recording][addresses][bars][values]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("loop_x", 0.f);
    const auto xy = dev.add("loop_xy", ossia::vec2f{0.f, 0.f});
    spin(100);
    auto* box = playingBox(ctx, *doc);
    REQUIRE(box);

    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto opt = rec.defaultOptions();
    opt.startRate = 1.;
    opt.lengthBars = 1.;
    opt.loopFixedLength = true;
    opt.placement = Recording::RecordOptions::Placement::AtStart;
    opt.passes = Recording::RecordOptions::Passes::One;
    opt.target = Recording::RecordOptions::Target::ThisBox;
    auto* session = rec.recordAddressesInto(
        *box, {x, xy}, Recording::AddressPlacement::Automations, {}, opt);
    REQUIRE(session);
    bool finished = false;
    QObject::connect(session, &Recording::RecordSession::finished, [&] { finished = true; });
    // A bar is 2 s at 120: it ends by itself
    for(int i = 0; i < 40 && !finished; i++)
    {
      dev.push(x, i % 2 ? 0.75f : 0.25f);
      dev.push(xy, ossia::vec2f{i % 2 ? 2.f : 1.f, i % 2 ? -1.f : -3.f});
      spin(200);
    }
    REQUIRE(finished);
    ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution().request_stop();
    spin(300);

    // One for the number, one for each number of the vector, sending to them
    const auto autos = automations(*box);
    REQUIRE(autos.size() == 3);
    int plain = 0, first = 0, second = 0;
    for(auto* a : autos)
    {
      INFO(a->address().toString().toStdString());
      CHECK(a->loops());
      CHECK(a->loopDuration().impl == int64_t(4 * 352800000LL));
      const auto& acc = a->address().qualifiers.get().accessors;
      if(a->address().address == x)
      {
        plain++;
        CHECK(acc.empty());
        // In the range it was recorded in
        CHECK(a->min() == Catch::Approx(0.).margin(1e-6));
        CHECK(a->max() == Catch::Approx(0.75).margin(1e-6));
      }
      else
      {
        CHECK(a->address().address == xy);
        REQUIRE(acc.size() == 1);
        (acc[0] == 0 ? first : second)++;
        if(acc[0] == 0)
          CHECK(a->max() == Catch::Approx(2.).margin(1e-6));
        else
          CHECK(a->min() == Catch::Approx(-3.).margin(1e-6));
      }
    }
    CHECK(plain == 1);
    CHECK(first == 1);
    CHECK(second == 1);

    // One step
    doc->commandStack().undo();
    CHECK(automations(*box).empty());
  });
}

TEST_CASE("Numbers of addresses recorded in passes are automations, as the passes of a port", "[recording][addresses][passes][values]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    using P = Recording::RecordOptions::Passes;
    for(auto kind : {P::Alternatives, P::LastOnly, P::SideBySide})
    {
      INFO("passes " << int(kind));
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      Addresses dev{ctx, *doc};
      const auto x = dev.add("pass_x", 0.f);
      spin(100);
      auto* box = playingBox(ctx, *doc);
      REQUIRE(box);

      auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
      auto opt = rec.defaultOptions();
      opt.startRate = 1.;
      opt.passes = kind;
      opt.passBars = 1.;
      opt.loopFixedLength = false;
      opt.placement = Recording::RecordOptions::Placement::AtStart;
      opt.target = Recording::RecordOptions::Target::ThisBox;
      auto* session = rec.recordAddressesInto(
          *box, {x}, Recording::AddressPlacement::Automations, {}, opt);
      REQUIRE(session);
      bool finished = false;
      QObject::connect(session, &Recording::RecordSession::finished, [&] { finished = true; });
      REQUIRE(spin_until([&] { return !session->waiting(); }));
      // Two whole bars of 2 s and a part of a third, which is left out
      for(int i = 0; i < 24; i++)
      {
        dev.push(x, float(i % 4) / 4.f);
        spin(200);
      }
      rec.stopSession();
      REQUIRE(spin_until([&] { return finished; }));
      ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution().request_stop();
      spin(300);

      const auto autos = automations(*box);
      REQUIRE(autos.size() == (kind == P::LastOnly ? 1u : 2u));
      int muted = 0;
      for(auto* a : autos)
      {
        CHECK(a->address().address == x);
        CHECK(a->loops() == (kind != P::SideBySide));
        muted += a->muted();
      }
      // Alternatives: the last one plays
      CHECK(muted == (kind == P::Alternatives ? 1 : 0));
      if(kind == P::SideBySide)
      {
        // Each where it was played: a bar apart
        const auto d = std::abs(
            autos[0]->startOffset().impl - autos[1]->startOffset().impl);
        CHECK(d == int64_t(4 * 352800000LL));
      }
    }
  });
}

namespace
{
//! Every entry of a menu, "Sub/Entry", disabled ones marked
//! The Recording settings the menus change, put back as they were
struct RestoreRecordSettings
{
  Recording::Settings::Model& s;
  QString start{s.getStart()}, startOn{s.getStartOn()}, passes{s.getPasses()};
  double bars{s.getLengthBars()};
  bool mute{s.getMuteSource()}, countIn{s.getCountIn()}, asLoop{s.getLoopFixedLength()},
      here{s.getPlayFromHere()};
  QString placement{s.getPlacement()};
  explicit RestoreRecordSettings(Recording::Settings::Model& m)
      : s{m}
  {
    // Every test starts from the defaults
    s.setLengthBars(0.);
    s.setCountIn(false);
    s.setLoopFixedLength(true);
    s.setPlayFromHere(false);
    s.setMuteSource(false);
    s.setPasses(Recording::Settings::PassKinds{}.one);
    s.setPlacement(Recording::Settings::Placements{}.wherePlayed);
  }
  ~RestoreRecordSettings()
  {
    s.setPlacement(placement);
    s.setStart(start);
    s.setStartOn(startOn);
    s.setLengthBars(bars);
    s.setMuteSource(mute);
    s.setCountIn(countIn);
    s.setLoopFixedLength(asLoop);
    s.setPasses(passes);
    s.setPlayFromHere(here);
  }
};

QStringList menuTree(const QMenu& m, const QString& prefix = {})
{
  QStringList r;
  for(auto* a : m.actions())
  {
    // The Record choices: their buttons, by name, under the section of the
    // menu they are in when it has several
    if(auto* wa = qobject_cast<QWidgetAction*>(a))
    {
      if(auto* w = wa->defaultWidget(); w && w->objectName() == "RecordChoices")
      {
        const QString section = w->property("section").toString();
        const QString p = section.isEmpty() ? prefix : prefix + section + "/";
        for(auto* c : w->findChildren<QWidget*>())
          if(c->objectName().startsWith("rec-"))
            r.push_back(
                p + "[" + c->objectName() + "]" + (c->isEnabled() ? "" : " (off)"));
      }
      continue;
    }
    if(a->isSeparator())
      continue;
    const QString t = prefix + a->text() + (a->isEnabled() ? "" : " (off)");
    r.push_back(t);
    if(auto* sub = a->menu())
      r += menuTree(*sub, t + "/");
  }
  return r;
}
QStringList under(const QStringList& tree, const QString& prefix)
{
  QStringList r;
  for(auto& t : tree)
    if(t.startsWith(prefix))
      r.push_back(t.mid(prefix.size()));
  return r;
}
}

TEST_CASE("Every background's Record menu has the same entries", "[recording][menus]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Addresses dev{ctx, *doc};
    dev.add("a", 0.f);
    auto& scenar = score::test::base_scenario(*doc);
    Scenario::IntervalModel* box{};
    Process::ProcessModel* sound{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      box = &m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(10000), 0.1});
      sound = m.createProcessInNewSlot(
          *box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), {});
      m.commit();
    }
    REQUIRE(sound);
    score::SelectionDispatcher{doc->context().selectionStack}.select(*sound);

    // The address selected in the explorer, through a view as in the app
    auto& explorer = Explorer::deviceExplorerFromContext(doc->context());
    Explorer::DeviceExplorerView view;
    view.setModel(&explorer);
    explorer.setView(&view);
    Device::Node* a{};
    for(auto& n : *dev.node())
      if(n.displayName() == "a")
        a = &n;
    REQUIRE(a);
    view.selectionModel()->select(
        explorer.modelIndexFromNode(*a, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);

    auto& plug = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    REQUIRE(plug.selectedAddresses(doc->context()).size() == 1);

    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{doc->context(), dfm, fd};

    RestoreRecordSettings restore{ctx.settings<Recording::Settings::Model>()};
    QMenu nodal, scenario, exp;
    for(auto& f : ctx.interfaces<Process::NodalViewMenuFactoryList>())
      f.setupMenu(nodal, *box, QPointF{}, pctx);
    Recording::RecordMenuTarget t;
    t.scenario = &scenar;
    t.point = {TimeVal::fromMsecs(1000), 0.5};
    Recording::addRecordEntries(scenario, plug, doc->context(), t);
    for(auto& f : ctx.interfaces<Explorer::ExplorerMenuFactoryList>())
      f.setupMenu(exp, explorer, doc->context());

    const auto a1 = menuTree(nodal), a2 = menuTree(scenario), a3 = menuTree(exp);
    INFO(a1.join("\n").toStdString());
    INFO(a2.join("\n").toStdString());
    // Addresses into a new box of the scenario always start playback there:
    // Play from here is shown on and greyed out; into a box, it is a choice
    CHECK(a2.contains("Record/addresses/[rec-here] (off)"));
    CHECK(a1.contains("Record/addresses/[rec-here]"));
    CHECK(a3.contains("Record/addresses/[rec-here]"));
    CHECK(a2.contains("Record/processes/[rec-here]"));
    // Into a new box of the scenario made where they were played, takes start
    // with it: Place is greyed out; into a box, it is a choice
    for(const QString what : {"processes", "addresses"})
      for(const QString place : {"where-played", "at-start"})
      {
        CHECK(a2.contains("Record/" + what + "/[rec-place-" + place + "] (off)"));
        CHECK(a1.contains("Record/" + what + "/[rec-place-" + place + "]"));
      }
    // Otherwise the same everywhere
    const auto same = [](QStringList t) {
      t.replaceInStrings("[rec-here] (off)", "[rec-here]");
      t.replaceInStrings("[rec-place-where-played] (off)", "[rec-place-where-played]");
      t.replaceInStrings("[rec-place-at-start] (off)", "[rec-place-at-start]");
      return t;
    };
    CHECK(same(a1) == same(a2));
    CHECK(a1 == a3);
    // One level: what is recorded named on a line, its choices under it
    CHECK(a1.contains("Record/The selected processes: " + sound->prettyName() + " (off)"));
    CHECK(a1.contains("Record/The selected addresses: " + dev.name + ":/a (off)"));
    const QString P = "Record/processes/", A = "Record/addresses/";
    // Every row in every menu: starts, toggles, lengths of 1, 2, 4, 16 bars
    // and any other number, as a loop, passes, into
    for(const char* b : {"[rec-start-now]", "[rec-start-beat]", "[rec-start-bar]",
                         "[rec-start-play]", "[rec-countin]", "[rec-here]", "[rec-mute]",
                         "[rec-len-0]", "[rec-len-1]", "[rec-len-2]", "[rec-len-4]",
                         "[rec-len-16]", "[rec-len-n]"})
    {
      CHECK(a1.contains(P + b));
      CHECK(a1.contains(A + b));
    }
    // Until stopped: no passes, nothing to place as a loop
    for(const char* b : {"[rec-asloop] (off)", "[rec-pass-one-take] (off)",
                         "[rec-pass-alternatives] (off)", "[rec-pass-side-by-side] (off)",
                         "[rec-pass-last] (off)"})
    {
      CHECK(a1.contains(P + b));
      CHECK(a1.contains(A + b));
    }
    CHECK(!a1.contains(P + "[rec-len-3]"));
    CHECK(!a1.contains(P + "[rec-len-32]"));
    // A sound waits for no first value, and goes into a new process only:
    // shown, greyed out
    CHECK(a1.contains(P + "[rec-start-first] (off)"));
    CHECK(a1.contains(P + "[rec-into-0] (off)"));
    // Addresses: from the first value, into automations or as messages
    CHECK(a1.contains(A + "[rec-start-first]"));
    CHECK(a1.contains(A + "[rec-into-0]"));
    CHECK(a1.contains(A + "[rec-into-1]"));
    // A take is always placed: no entry writes only its file
    for(const auto& e : a1)
      CHECK(!e.contains("only the file"));

    // With a length: passes and one take as a loop offered for the sound,
    // and for values as automations; as messages in states, they are placed
    // as long as they were recorded
    restore.s.setLengthBars(2.);
    {
      QMenu m;
      Recording::addRecordEntries(m, plug, doc->context(), t);
      const auto b = menuTree(m);
      INFO(b.join("\n").toStdString());
      CHECK(b.contains(P + "[rec-pass-alternatives]"));
      CHECK(b.contains(P + "[rec-asloop]"));
      CHECK(b.contains(A + "[rec-pass-alternatives]"));
      CHECK(b.contains(A + "[rec-asloop]"));
      // Passes: one take is not placed as a loop of its own
      restore.s.setPasses(Recording::Settings::PassKinds{}.sideBySide);
      const auto c = menuTree(m);
      CHECK(c.contains(P + "[rec-asloop] (off)"));
      CHECK(c.contains(A + "[rec-asloop] (off)"));
      CHECK(c.contains(A + "[rec-pass-side-by-side]"));
      // Side by side: each pass where it was played, in a box's menu too
      {
        QMenu boxMenu;
        Recording::RecordMenuTarget tb;
        tb.box = box;
        Recording::addRecordEntries(boxMenu, plug, doc->context(), tb);
        const auto e = menuTree(boxMenu);
        INFO(e.join("\n").toStdString());
        CHECK(e.contains(P + "[rec-place-at-start] (off)"));
        restore.s.setPasses(Recording::Settings::PassKinds{}.alternatives);
        const auto f = menuTree(boxMenu);
        CHECK(f.contains(P + "[rec-place-at-start]"));
        CHECK(f.contains(A + "[rec-place-at-start]"));
        restore.s.setPasses(Recording::Settings::PassKinds{}.sideBySide);
      }
      // As messages: one take, as long as it was recorded
      auto* messages = m.findChild<QToolButton*>("rec-into-1");
      REQUIRE(messages);
      messages->click();
      const auto d = menuTree(m);
      INFO(d.join("\n").toStdString());
      CHECK(d.contains(A + "[rec-pass-alternatives] (off)"));
      CHECK(d.contains(A + "[rec-asloop] (off)"));
      CHECK(d.contains(P + "[rec-pass-alternatives]"));
    }
    restore.s.setPasses(Recording::Settings::PassKinds{}.one);
    restore.s.setLengthBars(0.);

    // A port's menu: the same choices, for the port itself
    QMenu port;
    for(auto& f : ctx.interfaces<Process::PortContextMenuFactoryList>())
      f.setupMenu(port, *sound->outlets()[0], pctx);
    const auto pt = under(menuTree(port), "Record/");
    const auto procs = under(a1, P);
    INFO(pt.join("\n").toStdString());
    REQUIRE(!procs.empty());
    for(const auto& e : procs)
      CHECK(pt.contains(e));

    // Nothing selected, nothing armed: said, and the addresses still offered
    score::SelectionDispatcher{doc->context().selectionStack}.deselect();
    QMenu none;
    Recording::addRecordEntries(none, plug, doc->context(), t);
    const auto n = menuTree(none);
    CHECK(n.contains("Record/Select or arm processes to record them (off)"));
    CHECK(n.contains("Record/addresses/[rec-start-now]"));
    explorer.setView(nullptr);
  });
}

namespace
{
QAction* actionAt(const QMenu& m, QString path)
{
  for(auto* a : m.actions())
  {
    if(a->isSeparator() || qobject_cast<QWidgetAction*>(a))
      continue;
    if(a->text() == path)
      return a;
    if(auto* sub = a->menu(); sub && path.startsWith(a->text() + "/"))
      return actionAt(*sub, path.mid(a->text().size() + 1));
  }
  return nullptr;
}

//! The Record choices of the submenu at `path`; "path#section" for those of
//! one section of it
QWidget* choicesAt(const QMenu& m, QString path)
{
  QString section;
  if(const int h = path.indexOf('#'); h >= 0)
  {
    section = path.mid(h + 1);
    path = path.left(h);
  }
  const QMenu* sub = &m;
  if(!path.isEmpty())
  {
    auto* a = actionAt(m, path);
    if(!a || !a->menu())
      return nullptr;
    sub = a->menu();
  }
  for(auto* a : sub->actions())
    if(auto* wa = qobject_cast<QWidgetAction*>(a))
      if(auto* w = wa->defaultWidget(); w && w->objectName() == "RecordChoices"
                                        && w->property("section").toString() == section)
        return w;
  return nullptr;
}

//! Clicks the button `name` of the Record choices at `path`
bool press(const QMenu& m, const QString& path, const QString& name)
{
  if(auto* w = choicesAt(m, path))
    if(auto* b = w->findChild<QToolButton*>(name); b && b->isEnabled())
    {
      b->click();
      return true;
    }
  return false;
}

}

TEST_CASE("The Record menu's choices are highlighted under the mouse and explained", "[recording][menus][help]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Addresses dev{ctx, *doc};
    dev.add("h", 0.f);
    auto& box = score::test::base_interval(*doc);
    Process::ProcessModel* sound{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      sound = m.createProcessInNewSlot(
          box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), {});
      m.commit();
    }
    REQUIRE(sound);
    score::SelectionDispatcher{doc->context().selectionStack}.select(*sound);
    auto& plug = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    RestoreRecordSettings restore{ctx.settings<Recording::Settings::Model>()};

    QMenu menu;
    Recording::RecordMenuTarget t;
    t.box = &box;
    Recording::addRecordEntries(menu, plug, doc->context(), t);
    QMenu* sub{};
    for(auto* a : menu.actions())
      if(a->menu() && a->text() == QObject::tr("Record"))
        sub = a->menu();
    REQUIRE(sub);
    sub->popup(QPoint{100, 100});
    REQUIRE(spin_until([&] { return sub->isVisible(); }));
    spin(100);

    // Every choice says what it does, in its tooltip and in the window's help
    int choices = 0;
    for(auto* c : sub->findChildren<QWidget*>())
    {
      if(!c->objectName().startsWith("rec-") || c->objectName().startsWith("rec-into"))
        continue;
      INFO(c->objectName().toStdString());
      CHECK(!c->toolTip().isEmpty());
      CHECK(!c->statusTip().isEmpty());
      CHECK(!c->whatsThis().isEmpty());
      choices++;
    }
    CHECK(choices >= 20);

    // Over a choice, the help of the window says what it does; without a
    // window of the application here, one stands in for it
    QMainWindow standIn;
    auto& app = const_cast<score::GUIApplicationContext&>(ctx);
    QMainWindow* const previous = app.mainWindow;
    if(!app.mainWindow)
      app.mainWindow = &standIn;
    {
      auto* win = app.mainWindow;
      struct Tips : QObject
      {
        QStringList got;
        bool eventFilter(QObject*, QEvent* e) override
        {
          if(e->type() == QEvent::StatusTip)
            got.push_back(static_cast<QStatusTipEvent*>(e)->tip());
          return false;
        }
      } tips;
      win->installEventFilter(&tips);
      auto* loop = sub->findChild<QToolButton*>("rec-asloop");
      REQUIRE(loop);
      QEvent in{QEvent::Enter}, out{QEvent::Leave};
      QCoreApplication::sendEvent(loop, &in);
      QCoreApplication::sendEvent(loop, &out);
      win->removeEventFilter(&tips);
      REQUIRE(tips.got.size() == 2);
      CHECK(tips.got[0] == loop->statusTip());
      CHECK(tips.got[0].contains("repeats"));
      CHECK(tips.got[1].isEmpty());
    }
    app.mainWindow = previous;

    // Under the mouse, a choice is drawn as a menu's item under the mouse
    auto* bar = sub->findChild<QToolButton*>("rec-start-bar");
    REQUIRE(bar);
    REQUIRE(bar->isEnabled());
    const auto corner = [&] { return bar->grab().toImage().pixelColor(1, 1); };
    // The menu's highlight over what is behind the button, as a menu draws it
    const QColor behind = corner();
    QImage expected{1, 1, QImage::Format_ARGB32};
    expected.fill(behind);
    {
      QPainter p{&expected};
      p.fillRect(QRect{0, 0, 1, 1}, bar->palette().color(QPalette::Highlight));
    }
    const QColor highlight = expected.pixelColor(0, 0);
    CHECK(behind != highlight);
    // As the mouse entering it does
    bar->setAttribute(Qt::WA_UnderMouse, true);
    QEvent enter{QEvent::Enter};
    QCoreApplication::sendEvent(bar, &enter);
    spin(50);
    const QColor hovered = corner();
    INFO(hovered.name().toStdString() << " " << highlight.name().toStdString());
    CHECK(std::abs(hovered.red() - highlight.red()) <= 2);
    CHECK(std::abs(hovered.green() - highlight.green()) <= 2);
    CHECK(std::abs(hovered.blue() - highlight.blue()) <= 2);
    sub->grab().save(QDir::temp().filePath("record-menu-hover.png"));
    sub->close();
  });
}

TEST_CASE("The Record menu's buttons start as they say, with its toggles", "[recording][menus][options]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Process::ProcessModel* sound{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      auto& box = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(10000), 0.1});
      sound = m.createProcessInNewSlot(
          box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), {});
      m.commit();
    }
    REQUIRE(sound);
    auto& plug = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    RestoreRecordSettings restore{ctx.settings<Recording::Settings::Model>()};
    auto& settings = restore.s;

    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{doc->context(), dfm, fd};
    using O = Recording::RecordOptions;
    struct Step
    {
      std::vector<QString> toggles;
      QString start;
      O::Start expStart;
      double startRate;
      bool countIn;
      double lengthBars;
      O::Passes passes;
      double passBars;
      bool mute;
    };
    const Step steps[]{
        {{}, "rec-start-now", O::Start::Now, 0., false, 0., O::Passes::One, 1., false},
        {{}, "rec-start-beat", O::Start::Now, 4., false, 0., O::Passes::One, 1., false},
        {{}, "rec-start-bar", O::Start::Now, 1., false, 0., O::Passes::One, 1., false},
        // Counted in: from a bar line, also when asked now
        {{"rec-countin"}, "rec-start-now", O::Start::Now, 1., true, 0., O::Passes::One, 1., false},
        {{"rec-countin", "rec-len-2"}, "rec-start-bar", O::Start::Now, 1., false, 2.,
         O::Passes::One, 1., false},
        // Passes of that length, kept as chosen
        {{"rec-len-1", "rec-pass-last"}, "rec-start-bar", O::Start::Now, 1., false, 0.,
         O::Passes::LastOnly, 1., false},
        {{"rec-len-4", "rec-pass-side-by-side"}, "rec-start-bar", O::Start::Now, 1., false, 0.,
         O::Passes::SideBySide, 4., false},
        // Passes from now or from the next beat, not only from a bar line
        {{"rec-len-2", "rec-pass-alternatives"}, "rec-start-now", O::Start::Now, 0., false, 0.,
         O::Passes::Alternatives, 2., false},
        {{}, "rec-start-beat", O::Start::Now, 4., false, 0., O::Passes::Alternatives, 2., false},
        // Counted in when playback starts: the clicks, then the next bar line
        {{"rec-pass-one-take", "rec-len-0", "rec-countin"}, "rec-start-play", O::Start::OnPlay, 1.,
         true, 0., O::Passes::One, 1., false},
        {{"rec-countin", "rec-mute"}, "rec-start-play", O::Start::OnPlay, 0., false, 0.,
         O::Passes::One, 1., true},
    };
    for(const auto& e : steps)
    {
      INFO(e.start.toStdString());
      QMenu menu;
      for(auto& f : ctx.interfaces<Process::PortContextMenuFactoryList>())
        f.setupMenu(menu, *sound->outlets()[0], pctx);
      for(const auto& t : e.toggles)
      {
        INFO(t.toStdString());
        REQUIRE(press(menu, "Record", t));
      }
      REQUIRE(press(menu, "Record", e.start));
      auto* session = plug.session();
      REQUIRE(session);
      const auto& o = session->options();
      CHECK(o.start == e.expStart);
      CHECK(o.startRate == e.startRate);
      CHECK(o.countIn == e.countIn);
      CHECK(o.lengthBars == e.lengthBars);
      CHECK(o.passes == e.passes);
      CHECK(o.passBars == e.passBars);
      CHECK(o.muteSource == e.mute);
      CHECK(o.length == 0);
      plug.endSessionOf(*doc);
      REQUIRE(!plug.session());
      engine.execution().request_stop();
      spin(300);
    }
    // The toggles are the settings, and the last start is what the Record
    // button does
    CHECK(settings.getStart() == Recording::Settings::Starts{}.onPlay);
    CHECK(settings.getMuteSource());
    CHECK(plug.defaultOptions().start == O::Start::OnPlay);

    // An open menu follows the settings, changed here or elsewhere: the
    // passes need a length, one take as a loop needs no passes
    {
      settings.setLengthBars(0.);
      QMenu menu;
      for(auto& f : ctx.interfaces<Process::PortContextMenuFactoryList>())
        f.setupMenu(menu, *sound->outlets()[0], pctx);
      auto* w = choicesAt(menu, "Record");
      REQUIRE(w);
      const auto enabled = [&](const char* name) {
        auto* b = w->findChild<QWidget*>(name);
        return b && b->isEnabled();
      };
      CHECK(!enabled("rec-pass-alternatives"));
      CHECK(!enabled("rec-asloop"));
      settings.setLengthBars(2.);
      CHECK(enabled("rec-pass-alternatives"));
      CHECK(enabled("rec-asloop"));
      settings.setPasses(Recording::Settings::PassKinds{}.alternatives);
      CHECK(!enabled("rec-asloop"));
      CHECK(w->findChild<QToolButton*>("rec-pass-alternatives")->isChecked());
      settings.setPasses(Recording::Settings::PassKinds{}.one);
      CHECK(enabled("rec-asloop"));

      // The box of bars selects the number it shows when clicked, changed
      // or not
      auto* box = w->findChild<QSpinBox*>("rec-len-n");
      REQUIRE(box);
      // It keeps the last number of its own while a preset is chosen
      CHECK(box->value() == 8);
      QFocusEvent focus{QEvent::FocusIn, Qt::MouseFocusReason};
      QCoreApplication::sendEvent(box, &focus);
      CHECK(settings.getLengthBars() == 8.);
      CHECK(!w->findChild<QToolButton*>("rec-len-2")->isChecked());
      // Set elsewhere to a number with no button: shown there
      settings.setLengthBars(5.);
      CHECK(box->value() == 5);
    }
  });
}

TEST_CASE("Addresses recorded at a point of a scenario inside a box start playback where that point is in the document", "[recording][addresses][nested]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("nx", 0.f);
    spin(100);

    // A box from 4 s to 14 s, a scenario in it
    Scenario::ProcessModel* inner{};
    Scenario::IntervalModel* second{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      auto& first = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(4000), 0.1});
      second = &m.createIntervalAfter(
          scenar, first.endState(), {TimeVal::fromMsecs(14000), 0.1});
      inner = static_cast<Scenario::ProcessModel*>(m.createProcessInNewSlot(
          *second, Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), {}));
      m.commit();
    }
    REQUIRE(inner);
    REQUIRE(std::abs(second->date().msec() - 4000.) < 1.);

    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    // 1 s into the inner scenario: 5 s into the document
    auto* session = rec.recordAddresses(
        *inner, {TimeVal::fromMsecs(1000), 0.4}, {x},
        Recording::AddressPlacement::Automations, Recording::RecordOptions{});
    REQUIRE(session);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(300);
    const double at = engine.execution().execution_time().msec();
    CHECK(at >= 5000.);
    CHECK(at < 6500.);
    rec.endSessionOf(*doc);
    engine.execution().request_stop();
    spin(300);
  });
}

TEST_CASE("A recording that has to start playback is refused in a document that is not the one shown", "[recording][session][documents]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Process::ProcessModel* sound{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      auto& box = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(10000), 0.1});
      sound = m.createProcessInNewSlot(
          box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), {});
      m.commit();
    }
    REQUIRE(sound);
    // Another document is shown
    auto* other = score::test::new_document(ctx);
    REQUIRE(other);
    REQUIRE(ctx.currentDocument() == &other->context());

    Recording::RecordSession session{doc->context(), {}};
    REQUIRE(session.addSource(*sound->outlets()[0]));
    CHECK(!session.start());
    CHECK(!session.error().isEmpty());
    CHECK(!session.running());
    auto& exec = other->context().plugin<Execution::DocumentPlugin>();
    spin(300);
    CHECK(!exec.isPlaying());
    CHECK(!doc->commandStack().historyLocked());
  });
}

TEST_CASE("A port selected with its process is recorded once", "[recording][session][selection]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Process::ProcessModel* sound{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      auto& box = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(10000), 0.1});
      sound = m.createProcessInNewSlot(
          box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), {});
      m.commit();
    }
    REQUIRE(sound);
    Selection sel;
    sel.append(sound);
    sel.append(sound->outlets()[0]);
    score::SelectionDispatcher{doc->context().selectionStack}.select(sel);
    auto& plug = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    const auto ports = plug.portsToRecord(doc->context());
    REQUIRE(ports.size() == 1);
    CHECK(ports[0] == sound->outlets()[0]);
  });
}

TEST_CASE("An outlet goes on writing to its address while watched, by one tap or by two", "[recording][taps][address]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("tx", 0.f);
    spin(100);

    // An automation ramping to the address, for 20 s
    Automation::ProcessModel* autom{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      auto& box = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(20000), 0.1});
      autom = static_cast<Automation::ProcessModel*>(m.createProcessInNewSlot(
          box, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {}));
      REQUIRE(autom);
      m.setProperty<Process::Port::p_address>(*autom->outlet, State::AddressAccessor{x});
      m.commit();
    }
    auto* odev = dev.plug.list().findDevice(dev.name);
    REQUIRE(odev);
    auto* node = ossia::net::find_node(odev->getDevice()->get_root_node(), "/tx");
    REQUIRE(node);
    const auto value = [&] { return ossia::convert<float>(node->get_parameter()->value()); };
    // The address gets new values over 400 ms
    const auto moves = [&] {
      const float before = value();
      spin(400);
      return value() != before;
    };

    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(300);
    REQUIRE(moves());

    {
      Execution::PortTap one{*autom->outlet, exec.context()};
      REQUIRE(one.monitor());
      spin(200);
      CHECK(moves());
      {
        // As a port hovered while it is recorded
        Execution::PortTap two{*autom->outlet, exec.context()};
        REQUIRE(two.monitor());
        spin(200);
        CHECK(moves());
      }
      spin(200);
      CHECK(moves());
    }
    spin(200);
    CHECK(moves());

    engine.execution().request_stop();
    spin(300);
  });
}

TEST_CASE("A box started by a trigger quantized to the bar starts on the bar line, to the sample", "[execution][trigger][quantized]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const int rate = ctx.settings<Audio::Settings::Model>().getRate();
    const QString tone = dir.filePath("dc.wav");
    write_dc(tone, rate, rate * 20, 0.5f);

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    auto& scenar = score::test::base_scenario(*doc);
    auto& devs = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* audio = devs.list().audioDevice();
    REQUIRE(audio);
    const State::Address out{audio->name(), {"out", "main"}};

    // A box that waits for its trigger, quantized to the bar; then a sound
    Scenario::IntervalModel* waiting{};
    Scenario::IntervalModel* box{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      waiting = &m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(500), 0.1});
      box = &m.createIntervalAfter(
          scenar, waiting->endState(), {TimeVal::fromMsecs(12000), 0.1});
      REQUIRE(m.createProcessInNewSlot(
          *box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), tone));
      m.commit();
    }
    waiting->duration.setRigid(false);
    waiting->duration.setMinNull(true);
    waiting->duration.setMaxInfinite(true);
    auto& sync = Scenario::endTimeSync(*waiting, scenar);
    sync.setActive(true);
    sync.setMusicalSync(1.);

    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));

    // What reaches the main output, dated on the document
    Recording::RecordOptions opt;
    opt.target = Recording::RecordOptions::Target::FileOnly;
    Recording::RecordSession heard{doc->context(), opt};
    REQUIRE(heard.addAddress(out));
    heard.placeInBox(root, Recording::AddressPlacement::Automations, {});
    bool done = false;
    QObject::connect(&heard, &Recording::RecordSession::finished, [&] { done = true; });
    REQUIRE(heard.start());

    // Triggered in the middle of a bar: 120 in 4/4, a bar lasts 2 s
    REQUIRE(spin_until([&] {
      const double ms = engine.execution().execution_time().msec();
      return ms > 2700. && ms < 3300.;
    }, 6000));
    sync.triggeredByGui();
    spin(2600);
    heard.stop();
    REQUIRE(spin_until([&] { return done; }));
    engine.execution().request_stop();
    spin(300);

    REQUIRE(heard.takes().size() == 1);
    const auto& take = heard.takes()[0];
    unsigned int ch{}, sr{};
    drwav_uint64 frames{};
    float* data = drwav_open_file_and_read_pcm_frames_f32(
        take.file.toUtf8().constData(), &ch, &sr, &frames, nullptr);
    REQUIRE(data);
    REQUIRE(ch >= 1);
    // The first frame of the sound
    drwav_uint64 first = frames;
    for(drwav_uint64 i = 0; i < frames && first == frames; i++)
      if(data[i * ch] != 0.f)
        first = i;
    drwav_free(data, nullptr);
    REQUIRE(first < frames);
    const double started = take.startDate / 705600000. + double(first) / sr;
    INFO("the sound starts at " << started << " s, frame " << first << " of the take from "
                                << take.startDate / 705600000. << " s");
    // On the bar line at 4 s: within two frames (the sound fades in from 0)
    CHECK(std::abs(started - 4.) <= 2. / sr);
  });
}

namespace
{
//! When the first and last samples of a constant sound in a box reach the main
//! output, and when it was asked to start, in seconds of the document's own
//! time: at a speed of 0.5, a second of it lasts two of the sound card's
struct HeardSpan
{
  double asked{-1.};
  double first{-1.};
  double last{-1.};
};

//! `build` makes the box, with the sound in it, in a new document; `ask`
//! starts it while playing, in the middle of the second bar (120 in 4/4: a bar
//! lasts 2 s); `stop`, if given, is called 1.6 s later
HeardSpan heardSpan(
    const score::GUIApplicationContext& ctx,
    std::function<Scenario::IntervalModel*(score::Document&, const QString&)> build,
    std::function<void(score::Document&, Scenario::IntervalModel&)> ask,
    std::function<void(score::Document&, Scenario::IntervalModel&)> stop = {},
    double speed = 1.)
{
  HeardSpan res;
  // Waits, in the time of the sound card
  const auto wall = [speed](int ms) { return int(ms / speed); };
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const int rate = ctx.settings<Audio::Settings::Model>().getRate();
  const QString tone = dir.filePath("dc.wav");
  write_dc(tone, rate, rate * 20, 0.5f);

  auto* doc = score::test::new_document(ctx);
  REQUIRE(doc);
  auto& root = score::test::base_interval(*doc);
  auto* box = build(*doc, tone);
  REQUIRE(box);
  auto& devs = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
  auto* audio = devs.list().audioDevice();
  REQUIRE(audio);
  const State::Address out{audio->name(), {"out", "main"}};

  auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
  auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
  root.duration.setSpeed(speed);
  engine.execution().request_play_global(true);
  REQUIRE(spin_until([&] { return exec.isPlaying(); }));

  Recording::RecordOptions opt;
  opt.target = Recording::RecordOptions::Target::FileOnly;
  Recording::RecordSession heard{doc->context(), opt};
  REQUIRE(heard.addAddress(out));
  heard.placeInBox(root, Recording::AddressPlacement::Automations, {});
  bool done = false;
  QObject::connect(&heard, &Recording::RecordSession::finished, [&] { done = true; });
  REQUIRE(heard.start());

  REQUIRE(spin_until([&] {
    const double ms = engine.execution().execution_time().msec();
    return ms > 2700. && ms < 3300.;
  }, wall(6000)));
  // Playing at the speed asked, not one rounded by the transport's slider
  CHECK(root.duration.speed() == speed);
  res.asked = engine.execution().execution_time().msec() / 1000.;
  ask(*doc, *box);
  spin(wall(1600));
  if(stop)
  {
    stop(*doc, *box);
    spin(wall(2600));
  }
  else
  {
    spin(wall(1000));
  }
  heard.stop();
  REQUIRE(spin_until([&] { return done; }));
  engine.execution().request_stop();
  spin(300);

  REQUIRE(heard.takes().size() == 1);
  const auto& take = heard.takes()[0];
  unsigned int ch{}, sr{};
  drwav_uint64 frames{};
  float* data = drwav_open_file_and_read_pcm_frames_f32(
      take.file.toUtf8().constData(), &ch, &sr, &frames, nullptr);
  REQUIRE(data);
  REQUIRE(ch >= 1);
  drwav_uint64 first = frames, last = frames;
  for(drwav_uint64 i = 0; i < frames; i++)
    if(data[i * ch] != 0.f)
    {
      if(first == frames)
        first = i;
      last = i;
    }
  drwav_free(data, nullptr);
  REQUIRE(first < frames);
  const double from = take.startDate / 705600000.;
  res.first = from + double(first) / sr * speed;
  // The sample after the last one heard: where it stopped
  res.last = from + double(last + 1) / sr * speed;
  return res;
}

//! A grid of `rate` points per bar at 120 in 4/4, from the start of the document
double gridOf(double rate)
{
  return 2. / rate;
}

//! Within two samples of a point of the grid, at the document's speed
bool onGrid(double t, double rate, int sr, double speed = 1.)
{
  const double g = gridOf(rate);
  return std::abs(t - g * std::round(t / g)) <= 2. / sr * speed;
}

//! Arbitrary speeds, slower and faster, none of them a simple ratio
constexpr double odd_speeds[]{0.63256, 1.37719, 0.4115, 1.9031, 0.89};

//! A box with a sound, after a dot: nothing before it
Scenario::IntervalModel* floatingBox(score::Document& doc, const QString& tone)
{
  auto& scenar = score::test::base_scenario(doc);
  Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
  auto [ts, ev, st] = m.createDot(scenar, {TimeVal::fromMsecs(500), 0.4});
  auto* box = &m.createIntervalAfter(scenar, st.id(), {TimeVal::fromMsecs(12000), 0.4});
  m.createProcessInNewSlot(
      *box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), tone);
  m.commit();
  return box;
}
}

TEST_CASE("A box with nothing before its trigger starts on the next point of its quantization, to the sample", "[execution][trigger][quantized][floating]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    const int sr = ctx.settings<Audio::Settings::Model>().getRate();
    // Per bar: a bar, half, quarter, eighth notes, two bars; none
    for(double rate : {1., 2., 4., 8., 0.5, 0.})
    {
      INFO("quantized to " << rate << " per bar");
      const auto span = heardSpan(
          ctx,
          [&](score::Document& doc, const QString& tone) {
        auto* box = floatingBox(doc, tone);
        auto& sync = Scenario::startTimeSync(*box, score::test::base_scenario(doc));
        sync.setStartPoint(true);
        sync.setActive(true);
        sync.setMusicalSync(rate);
        return box;
          },
          [](score::Document& doc, Scenario::IntervalModel& box) {
        Scenario::startTimeSync(box, score::test::base_scenario(doc)).triggeredByGui();
          });
      INFO("asked at " << span.asked << " s, heard from " << span.first << " s");
      CHECK(span.first >= span.asked - 0.02);
      if(rate > 0.)
      {
        CHECK(onGrid(span.first, rate, sr));
        CHECK(span.first - span.asked <= gridOf(rate) + 0.03);
      }
      else
      {
        // As soon as it can: in the next buffers
        CHECK(span.first - span.asked <= 0.06);
      }
    }
  });
}

TEST_CASE("A box after a trigger starts on the next point of its quantization, whatever its rate", "[execution][trigger][quantized][rates]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    const int sr = ctx.settings<Audio::Settings::Model>().getRate();
    for(double rate : {2., 4., 8., 0.5})
    {
      INFO("quantized to " << rate << " per bar");
      const auto span = heardSpan(
          ctx,
          [&](score::Document& doc, const QString& tone) {
        auto& scenar = score::test::base_scenario(doc);
        Scenario::IntervalModel* waiting{};
        Scenario::IntervalModel* box{};
        {
          Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
          auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
          waiting = &m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(500), 0.1});
          box = &m.createIntervalAfter(
              scenar, waiting->endState(), {TimeVal::fromMsecs(12000), 0.1});
          m.createProcessInNewSlot(
              *box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), tone);
          m.commit();
        }
        waiting->duration.setRigid(false);
        waiting->duration.setMinNull(true);
        waiting->duration.setMaxInfinite(true);
        auto& sync = Scenario::endTimeSync(*waiting, scenar);
        sync.setActive(true);
        sync.setMusicalSync(rate);
        return box;
          },
          [](score::Document& doc, Scenario::IntervalModel& box) {
        Scenario::startTimeSync(box, score::test::base_scenario(doc)).triggeredByGui();
          });
      INFO("asked at " << span.asked << " s, heard from " << span.first << " s");
      CHECK(span.first >= span.asked - 0.02);
      CHECK(onGrid(span.first, rate, sr));
      CHECK(span.first - span.asked <= gridOf(rate) + 0.03);
    }
  });
}

TEST_CASE("The play and stop buttons of a quantized box act on the next point of its quantization, to the sample", "[execution][quantized][play-button]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    const int sr = ctx.settings<Audio::Settings::Model>().getRate();
    auto& execution = ctx.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>().execution();
    for(double rate : {1., 4., 0.})
    {
      INFO("quantized to " << rate << " per bar");
      const auto span = heardSpan(
          ctx,
          [&](score::Document& doc, const QString& tone) {
        auto* box = floatingBox(doc, tone);
        box->setQuantizationRate(rate);
        return box;
          },
          [&](score::Document&, Scenario::IntervalModel& box) { execution.playInterval(&box); },
          [&](score::Document&, Scenario::IntervalModel& box) { execution.stopInterval(&box); });
      INFO("asked at " << span.asked << " s, heard from " << span.first << " s to " << span.last << " s");
      CHECK(span.first >= span.asked - 0.02);
      if(rate > 0.)
      {
        CHECK(onGrid(span.first, rate, sr));
        CHECK(onGrid(span.last, rate, sr));
        CHECK(span.first - span.asked <= gridOf(rate) + 0.03);
      }
      else
      {
        CHECK(span.first - span.asked <= 0.06);
      }
    }
  });
}

namespace
{
//! A box after a box waiting for its trigger, quantized; the waiting one at
//! `speed` of its own
Scenario::IntervalModel*
afterTrigger(score::Document& doc, const QString& tone, double rate, double speed)
{
  auto& scenar = score::test::base_scenario(doc);
  Scenario::IntervalModel* waiting{};
  Scenario::IntervalModel* box{};
  {
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
    auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
    waiting = &m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(500), 0.1});
    box = &m.createIntervalAfter(scenar, waiting->endState(), {TimeVal::fromMsecs(12000), 0.1});
    m.createProcessInNewSlot(
        *box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), tone);
    m.commit();
  }
  waiting->duration.setRigid(false);
  waiting->duration.setMinNull(true);
  waiting->duration.setMaxInfinite(true);
  waiting->duration.setSpeed(speed);
  auto& sync = Scenario::endTimeSync(*waiting, scenar);
  sync.setActive(true);
  sync.setMusicalSync(rate);
  return box;
}

void triggerStart(score::Document& doc, Scenario::IntervalModel& box)
{
  Scenario::startTimeSync(box, score::test::base_scenario(doc)).triggeredByGui();
}
}

TEST_CASE("Quantized starts and stops land on their point at any speed of the document", "[execution][quantized][speed]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    const int sr = ctx.settings<Audio::Settings::Model>().getRate();
    auto& execution = ctx.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>().execution();
    for(double speed : odd_speeds)
    {
      for(double rate : {1., 4., 0.5})
      {
        INFO("document at " << speed << ", quantized to " << rate << " per bar");
        // A box with nothing before its trigger
        {
          INFO("trigger with nothing before it");
          const auto span = heardSpan(
              ctx,
              [&](score::Document& doc, const QString& tone) {
            auto* box = floatingBox(doc, tone);
            auto& sync = Scenario::startTimeSync(*box, score::test::base_scenario(doc));
            sync.setStartPoint(true);
            sync.setActive(true);
            sync.setMusicalSync(rate);
            return box;
              },
              triggerStart, {}, speed);
          INFO("asked at " << span.asked << ", heard from " << span.first);
          CHECK(onGrid(span.first, rate, sr, speed));
          CHECK(span.first >= span.asked - 0.02);
          CHECK(span.first - span.asked <= gridOf(rate) + 0.05);
        }
        // A box after a trigger, the box before it running
        {
          INFO("trigger after a box");
          const auto span = heardSpan(
              ctx,
              [&](score::Document& doc, const QString& tone) {
            return afterTrigger(doc, tone, rate, 1.);
              },
              triggerStart, {}, speed);
          INFO("asked at " << span.asked << ", heard from " << span.first);
          CHECK(onGrid(span.first, rate, sr, speed));
          CHECK(span.first >= span.asked - 0.02);
          CHECK(span.first - span.asked <= gridOf(rate) + 0.05);
        }
      }
      // The play and stop buttons
      for(double rate : {1., 4.})
      {
        INFO("document at " << speed << ", buttons quantized to " << rate << " per bar");
        const auto span = heardSpan(
            ctx,
            [&](score::Document& doc, const QString& tone) {
          auto* box = floatingBox(doc, tone);
          box->setQuantizationRate(rate);
          return box;
            },
            [&](score::Document&, Scenario::IntervalModel& box) { execution.playInterval(&box); },
            [&](score::Document&, Scenario::IntervalModel& box) { execution.stopInterval(&box); },
            speed);
        INFO("asked at " << span.asked << ", heard from " << span.first << " to " << span.last);
        CHECK(onGrid(span.first, rate, sr, speed));
        CHECK(onGrid(span.last, rate, sr, speed));
        CHECK(span.first >= span.asked - 0.02);
      }
    }
  });
}

TEST_CASE("A box after a quantized trigger starts on its point whatever the speed of the box before it", "[execution][quantized][speed][before]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    const int sr = ctx.settings<Audio::Settings::Model>().getRate();
    for(double speed : odd_speeds)
    {
      for(double rate : {1., 4.})
      {
        INFO("the box before at " << speed << ", quantized to " << rate << " per bar");
        const auto span = heardSpan(
            ctx,
            [&](score::Document& doc, const QString& tone) {
          return afterTrigger(doc, tone, rate, speed);
            },
            triggerStart);
        INFO("asked at " << span.asked << ", heard from " << span.first);
        CHECK(onGrid(span.first, rate, sr));
        CHECK(span.first >= span.asked - 0.02);
        CHECK(span.first - span.asked <= gridOf(rate) + 0.03);
      }
    }
  });
}

TEST_CASE("A pattern in a box started by a trigger quantized to the bar plays its first step", "[execution][trigger][quantized][pattern]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);

    Scenario::IntervalModel* waiting{};
    Scenario::IntervalModel* box{};
    Patternist::ProcessModel* pattern{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      waiting = &m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(500), 0.1});
      box = &m.createIntervalAfter(
          scenar, waiting->endState(), {TimeVal::fromMsecs(12000), 0.1});
      pattern = static_cast<Patternist::ProcessModel*>(m.createProcessInNewSlot(
          *box, Metadata<ConcreteKey_k, Patternist::ProcessModel>::get(), {}));
      m.commit();
    }
    REQUIRE(pattern);
    // The pattern it comes with: a kick (36) on its first step
    REQUIRE(pattern->patterns().size() >= 1);
    waiting->duration.setRigid(false);
    waiting->duration.setMinNull(true);
    waiting->duration.setMaxInfinite(true);
    auto& sync = Scenario::endTimeSync(*waiting, scenar);
    sync.setActive(true);
    sync.setMusicalSync(1.);

    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));

    // Its notes, dated in the box, from when the box starts
    Recording::RecordOptions opt;
    opt.target = Recording::RecordOptions::Target::FileOnly;
    Recording::RecordSession played{doc->context(), opt};
    REQUIRE(played.addSource(*pattern->outlet));
    bool done = false;
    QObject::connect(&played, &Recording::RecordSession::finished, [&] { done = true; });
    REQUIRE(played.start());

    REQUIRE(spin_until([&] {
      const double ms = engine.execution().execution_time().msec();
      return ms > 2700. && ms < 3300.;
    }, 6000));
    sync.triggeredByGui();
    // To the bar line at 4 s, then a bar of the pattern
    spin(3200);
    played.stop();
    REQUIRE(spin_until([&] { return done; }));
    engine.execution().request_stop();
    spin(300);

    REQUIRE(played.takes().size() == 1);
    const auto& take = played.takes()[0];
    CHECK(take.startDate == 0);
    QFile f{take.file};
    REQUIRE(f.open(QIODevice::ReadOnly));
    const QByteArray bytes = f.readAll();
    libremidi::reader r;
    std::vector<uint8_t> raw(bytes.begin(), bytes.end());
    REQUIRE(r.parse(raw) != libremidi::reader::invalid);
    REQUIRE(r.tracks.size() == 1);
    // Ticks of the kicks: 480 to the quarter, a step of the pattern is 120
    std::vector<int> kicks;
    int tick = 0;
    for(const auto& ev : r.tracks[0])
    {
      tick += ev.tick;
      if(ev.m.get_message_type() == libremidi::message_type::NOTE_ON && ev.m.bytes[2] > 0
         && ev.m.bytes[1] == 36)
        kicks.push_back(tick);
    }
    INFO("kicks at " << [&] {
      std::string t;
      for(int k : kicks)
        t += std::to_string(k) + " ";
      return t;
    }());
    REQUIRE(kicks.size() >= 3);
    // Steps 0, 4, 6, 8 of the pattern
    CHECK(kicks[0] <= 1);
    CHECK(std::abs(kicks[1] - 480) <= 1);
    CHECK(std::abs(kicks[2] - 720) <= 1);
  });
}

TEST_CASE("The Record menu of an element of a scenario records into it, or after it", "[recording][menus][target]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Scenario::IntervalModel* box{};
    Scenario::StateModel* from{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      from = &m.createState(scenar, scenar.startEvent().id(), 0.3);
      box = &m.createIntervalAfter(scenar, from->id(), {TimeVal::fromMsecs(2000), 0.3});
      m.commit();
    }
    auto& end_state = Scenario::endState(*box, scenar);
    auto& end_event = Scenario::parentEvent(end_state, scenar);
    auto& end_sync = Scenario::parentTimeSync(end_event, scenar);

    const auto target_of = [&](const IdentifiedObjectAbstract* obj) {
      Recording::RecordMenuTarget t;
      t.scenario = &scenar;
      Selection sel;
      sel.append(obj);
      Recording::targetOfSelection(scenar, sel, t);
      return t;
    };
    CHECK(target_of(box).box == box);
    CHECK(target_of(box).after == nullptr);
    CHECK(target_of(&end_state).after == &end_state);
    CHECK(target_of(&end_event).after == &end_state);
    CHECK(target_of(&end_sync).after == &end_state);
    CHECK(target_of(&end_sync).box == nullptr);

    // Nothing selected, or two things: the point where the menu opened
    Recording::RecordMenuTarget none;
    Recording::targetOfSelection(scenar, Selection{}, none);
    CHECK(!none.box);
    CHECK(!none.after);
    Selection two;
    two.append(box);
    two.append(&end_state);
    Recording::RecordMenuTarget both;
    Recording::targetOfSelection(scenar, two, both);
    CHECK(!both.box);
    CHECK(!both.after);
  });
}

TEST_CASE("Addresses recorded after a state go into a new box from it, or from a new state of its event", "[recording][addresses][after]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("ax", 0.f);
    spin(100);

    // A state at 1 s with nothing after it, and the box before it
    Scenario::IntervalModel* before{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& s0 = m.createState(scenar, scenar.startEvent().id(), 0.3);
      before = &m.createIntervalAfter(scenar, s0.id(), {TimeVal::fromMsecs(1000), 0.3});
      m.commit();
    }
    auto& state = Scenario::endState(*before, scenar);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();

    const auto record_after = [&](const Scenario::StateModel& st) {
      Recording::RecordOptions opt;
      opt.start = Recording::RecordOptions::Start::FirstEvent;
      auto* session = rec.recordAddresses(
          scenar, {}, {x}, Recording::AddressPlacement::Automations, opt, &st);
      REQUIRE(session);
      bool finished = false;
      QPointer<Scenario::IntervalModel> placed;
      QObject::connect(session, &Recording::RecordSession::finished, [&] {
        finished = true;
        placed = session->placedBox();
      });
      // Playback starts from the state with the first value
      for(int i = 0; i < 12; i++)
      {
        dev.push(x, float(i) / 12.f);
        spin(100);
      }
      CHECK(exec.isPlaying());
      rec.stopSession();
      REQUIRE(spin_until([&] { return finished; }));
      engine.execution().request_stop();
      spin(300);
      return placed;
    };

    const auto boxes = scenar.intervals.size();
    auto first = record_after(state);
    REQUIRE(first);
    CHECK(scenar.intervals.size() == boxes + 1);
    // Right after the state
    CHECK(&Scenario::startState(*first, scenar) == &state);
    CHECK(std::abs(first->date().msec() - 1000.) < 1.);
    CHECK(automations(*first).size() == 1);
    CHECK(first->duration.defaultDuration().msec() > 500.);

    // The state has a box after it now: the next one starts from a new state
    // of the same event
    auto second = record_after(state);
    REQUIRE(second);
    CHECK(scenar.intervals.size() == boxes + 2);
    auto& start2 = Scenario::startState(*second, scenar);
    CHECK(&start2 != &state);
    CHECK(start2.eventId() == state.eventId());
    CHECK(std::abs(second->date().msec() - 1000.) < 1.);
    CHECK(automations(*second).size() == 1);

    // One step each
    doc->commandStack().undo();
    CHECK(scenar.intervals.size() == boxes + 1);
    CHECK(Scenario::parentEvent(state, scenar).states().size() == 1);
  });
}

TEST_CASE("The count-in's menu sets how it clicks, and a recording counted in for two bars waits two bars", "[recording][countin][menu]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    struct Restore
    {
      Recording::Settings::Model& s;
      int bars{s.getCountInBars()};
      QString sound{s.getClickSound()};
      int volume{s.getClickVolume()};
      bool accent{s.getClickAccent()};
      ~Restore()
      {
        s.setCountInBars(bars);
        s.setClickSound(sound);
        s.setClickVolume(volume);
        s.setClickAccent(accent);
      }
    } restore{ctx.settings<Recording::Settings::Model>()};
    auto& settings = restore.s;
    auto& plug = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();

    QMenu menu;
    Recording::addCountInEntries(menu, ctx);
    const auto tree = menuTree(menu);
    INFO(tree.join("\n").toStdString());
    {
      const bool metro = settings.getMetronome();
      const bool on_play = settings.getCountInOnPlay();
      REQUIRE(actionAt(menu, "Metronome"));
      actionAt(menu, "Metronome")->trigger();
      CHECK(settings.getMetronome() == !metro);
      REQUIRE(actionAt(menu, "Count in before playback"));
      actionAt(menu, "Count in before playback")->trigger();
      CHECK(settings.getCountInOnPlay() == !on_play);
      settings.setMetronome(metro);
      settings.setCountInOnPlay(on_play);
    }
    REQUIRE(actionAt(menu, "Count-in length/2 bars"));
    actionAt(menu, "Count-in length/2 bars")->trigger();
    CHECK(settings.getCountInBars() == 2);
    REQUIRE(actionAt(menu, "Sound/Beep"));
    actionAt(menu, "Sound/Beep")->trigger();
    CHECK(settings.getClickSound() == Recording::Settings::ClickSounds{}.beep);
    // How the metronome and the count-in both click: not in the count-in's menu
    CHECK(!actionAt(menu, "Count-in length/Sound/Beep"));
    CHECK(!actionAt(menu, "Sound/Cowbell"));
    auto* accent = actionAt(menu, "Accent the first beat");
    REQUIRE(accent);
    accent->setChecked(!settings.getClickAccent());
    auto* slider = menu.findChild<score::IntSlider*>();
    REQUIRE(slider);
    slider->setValue(40);
    CHECK(settings.getClickVolume() == 40);

    // What a recording started from the settings does
    const auto o = plug.defaultOptions();
    CHECK(o.click.bars == 2);
    CHECK(o.click.sound == int(Media::Metro::Beep));
    CHECK(o.click.volume == Catch::Approx(0.4f));
    CHECK(o.click.accent == settings.getClickAccent());
    {
      // The most channels of an audio take
      const int most = settings.getMaxChannels();
      settings.setMaxChannels(100);
      CHECK(plug.defaultOptions().maxChannels == 100);
      settings.setMaxChannels(most);
    }

    // Counted in for two bars while playing: it starts on a bar line two bars
    // after it was asked, at least
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Process::ProcessModel* sound{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      auto& box = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(30000), 0.1});
      sound = m.createProcessInNewSlot(
          box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), {});
      m.commit();
    }
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(2300);
    auto opt = o;
    opt.startRate = 1.;
    opt.countIn = true;
    opt.target = Recording::RecordOptions::Target::FileOnly;
    Recording::RecordSession session{doc->context(), opt};
    REQUIRE(session.addSource(*sound->outlets()[0]));
    bool finished = false;
    QObject::connect(&session, &Recording::RecordSession::finished, [&] { finished = true; });
    const double asked = engine.execution().execution_time().msec();
    REQUIRE(session.start());
    REQUIRE(spin_until([&] { return session.running() && !session.waiting(); }, 9000));
    const int beats = session.countInBeats();
    spin(300);
    session.stop();
    REQUIRE(spin_until([&] { return finished; }));
    engine.execution().request_stop();
    spin(300);
    REQUIRE(session.takes().size() == 1);
    const double started = session.takes()[0].startDate / 705600.;
    INFO("asked at " << asked << " ms, started at " << started << " ms, " << beats << " beats");
    // 120 in 4/4: two bars are 4 s; the box starts at 0, so do its bars
    CHECK(started >= asked + 4000. - 30.);
    CHECK(started < asked + 6000. + 30.);
    // On a bar line: a whole number of bars, to a millisecond either side
    CHECK(std::abs(started - 2000. * std::round(started / 2000.)) < 1.);
    CHECK(beats >= 8);
    CHECK(beats <= 13);
  });
}

TEST_CASE("The takes of a process go into the box the menu was opened on, or into a new box after its state", "[recording][menus][target][ports]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Process::ProcessModel* sound{};
    Scenario::IntervalModel* source{};
    Scenario::IntervalModel* other{};
    Scenario::IntervalModel* shortBox{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& a = m.createState(scenar, scenar.startEvent().id(), 0.1);
      source = &m.createIntervalAfter(scenar, a.id(), {TimeVal::fromMsecs(30000), 0.1});
      sound = m.createProcessInNewSlot(
          *source, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), {});
      // Starting 1 s into the document
      auto [ts, ev, st] = m.createDot(scenar, {TimeVal::fromMsecs(1000), 0.5});
      other = &m.createIntervalAfter(scenar, st.id(), {TimeVal::fromMsecs(20000), 0.5});
      auto& c = m.createState(scenar, scenar.startEvent().id(), 0.8);
      shortBox = &m.createIntervalAfter(scenar, c.id(), {TimeVal::fromMsecs(500), 0.8});
      m.commit();
    }
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();

    struct Result
    {
      double start{};
      double offset{};
      Scenario::IntervalModel* box{};
      //! Where it was shown while recording, from when
      const QObject* liveBox{};
      double liveStart{};
    };
    const auto record = [&](Recording::RecordOptions opt) {
      engine.execution().request_play_global(true);
      REQUIRE(spin_until([&] { return exec.isPlaying(); }));
      spin(1500);
      opt.target = Recording::RecordOptions::Target::ThisBox;
      opt.startRate = 0.;
      Recording::RecordSession session{doc->context(), opt};
      REQUIRE(session.addSource(*sound->outlets()[0]));
      bool finished = false;
      QObject::connect(&session, &Recording::RecordSession::finished, [&] { finished = true; });
      const double asked = engine.execution().execution_time().msec();
      REQUIRE(session.start());
      spin(800);
      Result r;
      {
        auto& live = Process::LiveTakes::instance();
        REQUIRE(live.takes().size() == 1);
        r.liveBox = live.takes()[0]->interval;
        r.liveStart = live.takes()[0]->start / 705600.;
      }
      session.stop();
      REQUIRE(spin_until([&] { return finished; }));
      engine.execution().request_stop();
      spin(300);
      REQUIRE(session.takes().size() == 1);
      auto& t = session.takes()[0];
      REQUIRE(t.placed);
      r.start = t.startDate / 705600.;
      r.offset = t.placed->startOffset().msec();
      r.box = Scenario::closestParentInterval(t.placed->parent());
      INFO("asked at " << asked << " ms");
      CHECK(std::abs(r.start + r.offset) < 60.);
      return r;
    };

    // Into the box 1 s later: dated 1 s earlier there, the box as long as it was
    {
      const auto length = other->duration.defaultDuration();
      Recording::RecordOptions opt;
      opt.takesInto = other;
      const auto r = record(opt);
      CHECK(r.box == other);
      CHECK(other->duration.defaultDuration() == length);
      // Shown there while it recorded, at the same dates
      CHECK(r.liveBox == other);
      CHECK(std::abs(r.liveStart - r.start) < 30.);
      CHECK(r.start > 300.);
      CHECK(r.start < 800.);
      CHECK(source->processes.size() == 1);
    }

    // After a state with nothing after it: a new box from there
    {
      auto& end = Scenario::endState(*shortBox, scenar);
      const auto boxes = scenar.intervals.size();
      Recording::RecordOptions opt;
      opt.takesAfter = &end;
      const auto r = record(opt);
      REQUIRE(r.box);
      CHECK(scenar.intervals.size() == boxes + 1);
      CHECK(&Scenario::startState(*r.box, scenar) == &end);
      CHECK(std::abs(r.box->date().msec() - 500.) < 1.);
      CHECK(r.start > 800.);
      CHECK(r.start < 1300.);
    }

    // After a state with a box after it: from a new state of its event
    {
      auto& st = Scenario::startState(*other, scenar);
      const auto boxes = scenar.intervals.size();
      Recording::RecordOptions opt;
      opt.takesAfter = &st;
      const auto r = record(opt);
      REQUIRE(r.box);
      CHECK(scenar.intervals.size() == boxes + 1);
      auto& start = Scenario::startState(*r.box, scenar);
      CHECK(&start != &st);
      CHECK(start.eventId() == st.eventId());
      CHECK(std::abs(r.box->date().msec() - 1000.) < 1.);
    }

    // The background of the scenario: a new box over what was recorded, at
    // the height the menu was opened at
    {
      const auto boxes = scenar.intervals.size();
      Recording::RecordOptions opt;
      opt.takesIn = &scenar;
      opt.takesY = 0.6;
      const auto r = record(opt);
      REQUIRE(r.box);
      CHECK(scenar.intervals.size() == boxes + 1);
      CHECK(r.box != source);
      CHECK(std::abs(Scenario::startState(*r.box, scenar).heightPercentage() - 0.6) < 0.01);
      // It starts where the take starts, after the 1.5 s played
      CHECK(r.box->date().msec() > 1300.);
      CHECK(r.box->date().msec() < 2600.);
      CHECK(std::abs(r.start) < 30.);
      CHECK(r.box->duration.defaultDuration().msec() > 600.);
      // Shown in the scenario's box while it recorded, at that height
      CHECK(r.liveBox == Scenario::closestParentInterval(&scenar));
      CHECK(std::abs(r.liveStart - r.box->date().msec()) < 30.);
    }
    CHECK(source->processes.size() == 1);
  });
}

namespace
{
//! The starts of the sounds of a recorded file, in ms, in windows of 10 ms
std::vector<double> onsetsOf(const QString& file)
{
  std::vector<double> onsets;
  unsigned int ch{}, sr{};
  drwav_uint64 frames{};
  float* data = drwav_open_file_and_read_pcm_frames_f32(
      file.toStdString().c_str(), &ch, &sr, &frames, nullptr);
  if(!data || sr == 0)
    return onsets;
  const int win = int(sr) / 100;
  bool loud = false;
  for(drwav_uint64 i = 0; i + win <= frames; i += win)
  {
    float peak = 0.f;
    for(int k = 0; k < win; k++)
      for(unsigned c = 0; c < ch; c++)
        peak = std::max(peak, std::abs(data[(i + k) * ch + c]));
    if(peak > 0.05f && !loud)
      onsets.push_back(double(i) / sr * 1000.);
    loud = peak > 0.05f;
  }
  drwav_free(data, nullptr);
  return onsets;
}

struct MetronomeSettings
{
  Recording::Settings::Model& s;
  bool metronome{s.getMetronome()};
  bool countIn{s.getCountInOnPlay()};
  int bars{s.getCountInBars()};
  QString sound{s.getClickSound()};
  int volume{s.getClickVolume()};
  ~MetronomeSettings()
  {
    s.setClickSound(sound);
    s.setClickVolume(volume);
    s.setMetronome(metronome);
    s.setCountInOnPlay(countIn);
    s.setCountInBars(bars);
  }
};
}

TEST_CASE("The audio device has a cue output on its first two channels", "[recording][metronome][cue]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* param = Recording::Metronome::cueOutput(doc->context());
    REQUIRE(param);
    CHECK(param->get_node().osc_address() == "/out/cue");
    const auto channels = Recording::Metronome::cueChannels(doc->context());
    REQUIRE(!channels.empty());
    CHECK(channels[0] == 0);
    if(channels.size() > 1)
      CHECK(channels[1] == 1);
  });
}

TEST_CASE("Counted in before playback, play waits for the bars of clicks, then the score starts", "[recording][metronome][countin][play]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    MetronomeSettings restore{ctx.settings<Recording::Settings::Model>()};
    auto& settings = restore.s;
    settings.setMetronome(false);
    settings.setCountInOnPlay(true);
    settings.setCountInBars(1);
    auto* hold = Recording::CountInHold::instance();
    REQUIRE(hold);

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    QElapsedTimer clock;
    clock.start();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(900);
    // 120 in 4/4: four beats, two seconds
    CHECK(hold->counting());
    CHECK(engine.execution().execution_time().msec() < 30.);
    REQUIRE(spin_until([&] { return !hold->counting(); }, 5000));
    const double counted = clock.elapsed();
    INFO("counted in for " << counted << " ms");
    // The wall clock can only be late: a lower bound. How long it held, in
    // the frames of the audio engine: four beats, and less than a buffer.
    const int rate = ctx.settings<Audio::Settings::Model>().getRate();
    // Buffers of any size the driver gives, up to the largest one there is
    constexpr int buffer = 4096;
    CHECK(counted > 1900.);
    CHECK(hold->clicked() == 4);
    CHECK(hold->beatFrames() == rate / 2);
    CHECK(hold->heldFrames() >= 4 * hold->beatFrames());
    CHECK(hold->heldFrames() < 4 * hold->beatFrames() + buffer);
    spin(1000);
    const double played = engine.execution().execution_time().msec();
    INFO("then played " << played << " ms");
    CHECK(played > 800.);
    engine.execution().request_stop();
    spin(300);

    // Stopped while counting: the next play counts again from the start
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(500);
    CHECK(hold->counting());
    engine.execution().request_stop();
    spin(300);
    CHECK(!hold->counting());

    // At 180 (speed x1.5 in the transport): the bar lasts 1.33 s
    auto& root = score::test::base_interval(*doc);
    root.duration.setSpeed(1.5);
    CHECK(Recording::Metronome::playedTempo(root, TimeVal::zero()) == Catch::Approx(180.));
    {
      QElapsedTimer fast;
      fast.start();
      engine.execution().request_play_global(true);
      REQUIRE(spin_until([&] { return exec.isPlaying(); }));
      spin(200);
      CHECK(hold->counting());
      REQUIRE(spin_until([&] { return !hold->counting(); }, 5000));
      const double took = fast.elapsed();
      INFO("counted in at 180 for " << took << " ms");
      CHECK(took > 1250.);
      const int rate = ctx.settings<Audio::Settings::Model>().getRate();
      CHECK(std::abs(hold->beatFrames() - rate / 3) <= 1);
      engine.execution().request_stop();
      spin(300);
    }
    root.duration.setSpeed(1.);

    // At the level of the cue output, as the metronome
    {
      auto* cue = dynamic_cast<ossia::audio_parameter*>(
          Recording::Metronome::cueOutput(doc->context()));
      REQUIRE(cue);
      const double gain = cue->gain();
      settings.setClickVolume(100);
      cue->set_value(0.25f);
      engine.execution().request_play_global(true);
      REQUIRE(spin_until([&] { return exec.isPlaying(); }));
      CHECK(hold->counting());
      CHECK(hold->volume() == Catch::Approx(0.25f));
      engine.execution().request_stop();
      spin(300);
      cue->set_value(float(gain));
    }

    // Off: the score starts at once
    settings.setCountInOnPlay(false);
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(700);
    CHECK(!hold->counting());
    CHECK(engine.execution().execution_time().msec() > 400.);
    engine.execution().request_stop();
    spin(300);
  });
}

TEST_CASE("The metronome clicks the beats while playing, on the cue output, and not when off", "[recording][metronome][heard]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    MetronomeSettings restore{ctx.settings<Recording::Settings::Model>()};
    auto& settings = restore.s;
    settings.setCountInOnPlay(false);
    for(bool on : {true, false})
    {
      INFO("metronome " << on);
      settings.setMetronome(on);
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& devs = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
      auto* audio = devs.list().audioDevice();
      REQUIRE(audio);
      auto& root = score::test::base_interval(*doc);
      auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
      auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
      engine.execution().request_play_global(true);
      REQUIRE(spin_until([&] { return exec.isPlaying(); }));
      spin(600);

      Recording::RecordOptions opt;
      opt.target = Recording::RecordOptions::Target::FileOnly;
      Recording::RecordSession heard{doc->context(), opt};
      REQUIRE(heard.addAddress(State::Address{audio->name(), {"out", "cue"}}));
      heard.placeInBox(root, Recording::AddressPlacement::Automations, {});
      bool done = false;
      QObject::connect(&heard, &Recording::RecordSession::finished, [&] { done = true; });
      REQUIRE(heard.start());
      spin(2200);
      auto* metro = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>().metronome();
      REQUIRE(metro);
      const int beats = metro->beats();
      INFO("beats " << beats);
      if(on)
        CHECK(beats >= 4);
      heard.stop();
      REQUIRE(spin_until([&] { return done; }));
      engine.execution().request_stop();
      spin(300);
      REQUIRE(heard.takes().size() == 1);
      const auto onsets = onsetsOf(heard.takes()[0].file);
      for(auto o : onsets)
        UNSCOPED_INFO("click at " << o << " ms");
      if(on)
      {
        // A beat every 500 ms
        CHECK(onsets.size() >= 3);
        CHECK(onsets.size() <= 6);
        for(std::size_t i = 1; i < onsets.size(); i++)
          CHECK(std::abs(onsets[i] - onsets[i - 1] - 500.) < 30.);
      }
      else
      {
        CHECK(onsets.empty());
      }
    }
  });
}

TEST_CASE("The metronome clicks the first beat of playback", "[recording][metronome][first-beat]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    MetronomeSettings restore{ctx.settings<Recording::Settings::Model>()};
    auto& settings = restore.s;
    settings.setCountInOnPlay(false);
    settings.setMetronome(true);
    auto* metro = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>().metronome();
    REQUIRE(metro);
    for(int run = 0; run < 5; run++)
    {
      INFO("run " << run);
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
      auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
      engine.execution().request_play_global(true);
      REQUIRE(spin_until([&] { return exec.isPlaying(); }));
      // At 120 the second beat is 500 ms in: by a quarter of a beat, the
      // first one was clicked
      spin(250);
      CHECK(metro->beats() == 1);
      engine.execution().request_stop();
      spin(300);
    }
  });
}

TEST_CASE("Record now from a port's menu while playing records at once", "[recording][menus][now]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    const QString file = dir.filePath("ramp.wav");
    const int rate = ctx.settings<Audio::Settings::Model>().getRate();
    score::test::write_ramp_wav(file, rate, rate);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Process::ProcessModel* sound{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      auto& box = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(8000), 0.1});
      // ChangeAudioFile also resizes a single-process interval to the file.
      // Load the one-second loop into the eight-second box instead.
      sound = m.createProcessInNewSlot(
          box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), file);
      REQUIRE(sound);
      REQUIRE(box.duration.defaultDuration() == TimeVal::fromMsecs(8000));
      REQUIRE(sound->loopDuration() == TimeVal::fromMsecs(1000));
      m.submit(new Process::SetLoop{*sound, true});
      m.commit();
    }
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    auto& plug = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(800);

    // The port's menu, its entry
    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{doc->context(), dfm, fd};
    QMenu menu;
    for(auto& f : ctx.interfaces<Process::PortContextMenuFactoryList>())
      f.setupMenu(menu, *sound->outlets()[0], pctx);
    RestoreRecordSettings restore{ctx.settings<Recording::Settings::Model>()};
    REQUIRE(choicesAt(menu, "Record"));
    const auto box_date = [&] {
      return Scenario::closestParentInterval(sound->parent())->duration.playPercentage()
             * double(Scenario::closestParentInterval(sound->parent())
                          ->duration.defaultDuration()
                          .impl);
    };
    const double asked = box_date();
    REQUIRE(press(menu, "Record", "rec-start-now"));
    REQUIRE(plug.session());
    const QPointer<Recording::RecordSession> session{plug.session()};
    // At once: no wait for a bar or a first value
    REQUIRE(spin_until(
        [&] { return session && session->running() && !session->waiting(); }, 300));
    spin(1000);
    REQUIRE(session);
    bool finished = false;
    std::vector<Recording::RecordSession::Take> takes;
    QObject::connect(session.data(), &Recording::RecordSession::finished, [&] {
      takes = session->takes();
      finished = true;
    });
    plug.stopSession();
    REQUIRE(spin_until([&] { return finished; }));
    engine.execution().request_stop();
    spin(300);
    // Its take starts where the entry was chosen, within a buffer or two
    REQUIRE(takes.size() == 1);
    int channels{};
    const auto samples = score::test::read_wav(takes[0].file, channels);
    REQUIRE(channels > 0);
    REQUIRE(samples.size() > std::size_t(rate / 2) * channels);
    CHECK(ossia::any_of(samples, [](float s) { return s > 0.001f; }));
    const double started = double(takes[0].startDate);
    INFO("asked at " << asked / 705600000. << " s, started at " << started / 705600000. << " s");
    CHECK(std::abs(started - asked) < 0.1 * 705600000.);
  });
}

TEST_CASE("Only the file, the values of an address are written to a file and not placed", "[recording][addresses][fileonly]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("fx", 0.f);
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();

    const auto boxes_before = scenar.intervals.size();
    const int index = doc->commandStack().currentIndex();
    Recording::RecordOptions opt;
    opt.target = Recording::RecordOptions::Target::FileOnly;
    auto* session = rec.recordAddresses(
        scenar, {TimeVal::fromMsecs(1000), 0.4}, {x},
        Recording::AddressPlacement::Automations, opt);
    REQUIRE(session);
    QString file;
    bool values = false;
    bool finished = false;
    QObject::connect(session, &Recording::RecordSession::finished, [&] {
      finished = true;
      if(session->takes().size() == 1)
      {
        file = session->takes()[0].file;
        values = session->takes()[0].values;
      }
    });
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    for(int i = 0; i < 10; i++)
    {
      dev.push(x, float(i) / 10.f);
      spin(100);
    }
    rec.stopSession();
    REQUIRE(spin_until([&] { return finished; }));
    engine.execution().request_stop();
    spin(300);

    // Nothing in the document, the values in a file
    CHECK(scenar.intervals.size() == boxes_before);
    CHECK(doc->commandStack().currentIndex() == index);
    CHECK(values);
    INFO(file.toStdString());
    REQUIRE(file.endsWith(".values"));
    QFile f{file};
    REQUIRE(f.open(QIODevice::ReadOnly));
    const auto json = readJson(f.readAll());
    REQUIRE(json.IsObject());
    CHECK(f.size() > 100);
  });
}

TEST_CASE("Addresses recorded from a scenario's menu for a bar, while playing, end by themselves in a new box", "[recording][addresses][menus][scenario-bars]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("bx", 0.f);
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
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

    const auto boxes_before = scenar.intervals.size();
    auto opt = rec.defaultOptions();
    opt.startRate = 1.;
    opt.lengthBars = 1.;
    const Scenario::Point pt{TimeVal::fromMsecs(1000), 0.4};
    auto* session = rec.recordAddresses(
        scenar, pt, {x}, Recording::AddressPlacement::Automations, opt);
    REQUIRE(session);
    bool finished = false;
    QPointer<Scenario::IntervalModel> placed;
    QObject::connect(session, &Recording::RecordSession::finished, [&] {
      finished = true;
      placed = session->placedBox();
    });
    // Playback goes on: it is not restarted from the point
    spin(100);
    CHECK(exec.isPlaying());
    for(int i = 0; i < 40 && !finished; i++)
    {
      dev.push(x, float(i % 10) / 10.f);
      spin(100);
    }
    // One bar at 120 is 2 s, waiting for the next bar at most 2 s more
    REQUIRE(spin_until([&] { return finished; }, 3000));
    engine.execution().request_stop();
    spin(300);
    CHECK(scenar.intervals.size() == boxes_before + 1);
    REQUIRE(placed);
    REQUIRE(automations(*placed).size() == 1);
    // One take of a bar, as a loop
    CHECK(automations(*placed).front()->loops());
    // A bar long, at 120: 2 s
    CHECK(std::abs(placed->duration.defaultDuration().msec() - 2000.) < 50.);
  });
}

TEST_CASE("The count-in clicks are heard on the cue output, then stop", "[recording][countin][heard]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    // At full volume, then at none: the setting reaches what is heard
    for(float volume : {1.f, 0.f})
    {
    INFO("volume " << volume);
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& scenar = score::test::base_scenario(*doc);
      auto& devs = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
      auto* audio = devs.list().audioDevice();
      REQUIRE(audio);
      const State::Address out{audio->name(), {"out", "cue"}};

      // A sound, muted: the cue output only gets the clicks
      Scenario::IntervalModel* box{};
      Process::ProcessModel* sound{};
      {
        Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
        auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
        box = &m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(20000), 0.1});
        sound = m.createProcessInNewSlot(
            *box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), {});
        REQUIRE(sound);
        m.submit(new Process::SetProcessMuted{*sound, true});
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

      // Counted in, on a muted sound
      QElapsedTimer clock;
      clock.start();
      Recording::RecordOptions opt;
      opt.startRate = 1.;
      opt.countIn = true;
      opt.click.volume = volume;
      opt.target = Recording::RecordOptions::Target::FileOnly;
      Recording::RecordSession counted{doc->context(), opt};
      REQUIRE(counted.addSource(*sound->outlets()[0]));
      bool counted_done = false;
      QObject::connect(&counted, &Recording::RecordSession::finished, [&] { counted_done = true; });
      REQUIRE(counted.start());

      // What reaches the cue output, read after the count-in has written to
      // it: the graph runs the nodes in the order they came
      spin(50);
      Recording::RecordOptions heard_opt;
      heard_opt.target = Recording::RecordOptions::Target::FileOnly;
      Recording::RecordSession heard{doc->context(), heard_opt};
      REQUIRE(heard.addAddress(out));
      heard.placeInBox(*box, Recording::AddressPlacement::Automations, {});
      bool heard_done = false;
      QObject::connect(&heard, &Recording::RecordSession::finished, [&] { heard_done = true; });
      REQUIRE(heard.start());
      const qint64 asked = clock.elapsed();
      REQUIRE(spin_until([&] { return counted.running() && !counted.waiting(); }, 8000));
      const qint64 recording = clock.elapsed();
      spin(1500);
      counted.stop();
      REQUIRE(spin_until([&] { return counted_done; }));
      heard.stop();
      REQUIRE(spin_until([&] { return heard_done; }));
      engine.execution().request_stop();
      spin(300);

      REQUIRE(heard.takes().size() == 1);
      const QString file = heard.takes()[0].file;
      INFO(file.toStdString());
      REQUIRE(QFile::exists(file));
      unsigned int ch{}, sr{};
      drwav_uint64 frames{};
      float* data = drwav_open_file_and_read_pcm_frames_f32(
          file.toUtf8().constData(), &ch, &sr, &frames, nullptr);
      REQUIRE(data);
      // The clicks: onsets in windows of 10 ms
      std::vector<double> onsets;
      const int win = int(sr) / 100;
      bool loud = false;
      for(drwav_uint64 i = 0; i + win <= frames; i += win)
      {
        float peak = 0.f;
        for(int k = 0; k < win; k++)
          for(unsigned c = 0; c < ch; c++)
            peak = std::max(peak, std::abs(data[(i + k) * ch + c]));
        if(peak > 0.05f && !loud)
          onsets.push_back(double(i) / sr * 1000.);
        loud = peak > 0.05f;
      }
      drwav_free(data, nullptr);
      INFO("asked at " << asked << " ms, recording from " << recording << " ms");
      for(auto o : onsets)
        UNSCOPED_INFO("click at " << o << " ms");
      // A beat every 500 ms while counting in, none once it records
      int during = 0, after = 0;
      // The file starts when the main output began to be read, at `asked`
      for(auto o : onsets)
      {
        if(o < recording - asked - 50)
          during++;
        else if(o >= recording - asked + 300)
          after++;
      }
      if(volume > 0.f)
      {
        CHECK(during >= 3);
        CHECK(after == 0);
      }
      else
      {
        // Counted in all the same, without a sound
        CHECK(onsets.empty());
        CHECK(counted.countInBeats() >= 3);
      }
    }
  });
}

TEST_CASE("Addresses recorded from the first value while playing let playback go on, and wait where it plays", "[recording][addresses][playing]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("px", 0.f);
    spin(100);

    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(800);

    // From the background of the scenario, at 5 s, while it plays at about 1 s
    Recording::RecordOptions opt;
    opt.start = Recording::RecordOptions::Start::FirstEvent;
    auto* session = rec.recordAddresses(
        scenar, {TimeVal::fromMsecs(5000), 0.5}, {x},
        Recording::AddressPlacement::Automations, opt);
    REQUIRE(session);
    bool finished = false;
    QPointer<Scenario::IntervalModel> placed;
    QObject::connect(session, &Recording::RecordSession::finished, [&] {
      finished = true;
      placed = session->placedBox();
    });
    spin(400);
    // Still playing: what score sends to the address would still come
    CHECK(exec.isPlaying());
    // Waiting where its box plays, not at its start
    {
      const auto& takes = Process::LiveTakes::instance().takes();
      REQUIRE(takes.size() == 1);
      CHECK(!takes[0]->recording);
      CHECK(TimeVal{takes[0]->start}.msec() > 500.);
      CHECK(TimeVal{takes[0]->start}.msec() < 4000.);
    }

    for(int i = 0; i < 12; i++)
    {
      dev.push(x, float(i) / 12.f);
      spin(100);
    }
    CHECK(exec.isPlaying());
    rec.stopSession();
    REQUIRE(spin_until([&] { return finished; }));
    engine.execution().request_stop();
    spin(300);
    REQUIRE(placed);
    CHECK(automations(*placed).size() == 1);
    // Where the first value came, while it played
    CHECK(placed->date().msec() > 1000.);
    CHECK(placed->date().msec() < 4000.);
  });
}

TEST_CASE("Each sound of the metronome is heard after another one, and a change is heard while playing", "[recording][metronome][heard][sounds]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    MetronomeSettings restore{ctx.settings<Recording::Settings::Model>()};
    auto& settings = restore.s;
    settings.setCountInOnPlay(false);
    settings.setMetronome(true);
    settings.setClickVolume(100);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& devs = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* audio = devs.list().audioDevice();
    REQUIRE(audio);
    auto& root = score::test::base_interval(*doc);
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();

    // The clicks on the cue output for a while
    const auto hear = [&](int ms) {
      Recording::RecordOptions opt;
      opt.target = Recording::RecordOptions::Target::FileOnly;
      Recording::RecordSession heard{doc->context(), opt};
      REQUIRE(heard.addAddress(State::Address{audio->name(), {"out", "cue"}}));
      heard.placeInBox(root, Recording::AddressPlacement::Automations, {});
      bool done = false;
      QObject::connect(&heard, &Recording::RecordSession::finished, [&] { done = true; });
      REQUIRE(heard.start());
      spin(ms);
      heard.stop();
      REQUIRE(spin_until([&] { return done; }));
      REQUIRE(heard.takes().size() == 1);
      return onsetsOf(heard.takes()[0].file).size();
    };
    const auto play = [&] {
      engine.execution().request_play_global(true);
      REQUIRE(spin_until([&] { return exec.isPlaying(); }));
      spin(300);
    };
    const auto stop = [&] {
      engine.execution().request_stop();
      spin(300);
    };

    // Each one from the start of playback, the first one last
    const QStringList sounds = Recording::Settings::ClickSounds{};
    QStringList order = sounds.mid(1);
    order.push_back(sounds.front());
    for(const auto& name : order)
    {
      INFO("sound " << name.toStdString());
      settings.setClickSound(name);
      play();
      CHECK(hear(1800) >= 2);
      stop();
    }

    // While playing: silent, then heard again, in another sound
    settings.setClickSound(sounds.back());
    play();
    const auto nodes = [&] { return exec.context().execGraph->get_nodes().size(); };
    const auto before = nodes();
    CHECK(hear(1500) >= 2);
    // A change replaces the metronome's node, it does not add one
    {
      REQUIRE(spin_until([&] { return nodes() == before; }));
      for(int i = 0; i < 4; i++)
      {
        settings.setClickVolume(90 - i);
        spin(100);
      }
      CHECK(nodes() == before);
    }
    settings.setClickVolume(0);
    spin(200);
    CHECK(hear(1500) == 0);
    settings.setClickVolume(100);
    settings.setClickSound(sounds.front());
    spin(200);
    CHECK(hear(1500) >= 2);
    stop();
  });
}

TEST_CASE("The live take of an address of several numbers shows each of them", "[recording][addresses][live]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    Addresses dev{ctx, *doc};
    const auto v = dev.add("live_v", ossia::vec2f{0.f, 0.f});
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto* session = rec.recordAddressesInto(root, {v}, Recording::AddressPlacement::Automations);
    REQUIRE(session);
    for(int i = 0; i < 10; i++)
    {
      dev.push(v, ossia::vec2f{float(i) / 10.f, 1.f - float(i) / 10.f});
      spin(80);
    }
    spin(200);
    {
      const auto& takes = Process::LiveTakes::instance().takes();
      REQUIRE(takes.size() == 1);
      REQUIRE(takes[0]->values.size() == 2);
      const int first = int(takes[0]->values[0].dates.size());
      const int second = int(takes[0]->values[1].dates.size());
      CHECK(first >= 5);
      CHECK(second == first);
    }
    bool finished = false;
    QObject::connect(session, &Recording::RecordSession::finished, [&] { finished = true; });
    rec.stopSession();
    REQUIRE(spin_until([&] { return finished; }));
    engine.execution().request_stop();
    spin(300);
  });
}

TEST_CASE("A channel of a MIDI device selected in the explorer is chosen alone, as a stream of notes", "[recording][addresses][midi-device][channel]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& devices = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    Device::DeviceSettings dev;
    dev.name = "chankeys";
    dev.protocol = Protocols::MIDIInputProtocolFactory::static_concreteKey();
    Protocols::MIDISpecificSettings ms;
    ms.io = Protocols::MIDISpecificSettings::IO::In;
    ms.handle.api = libremidi::API::ALSA_SEQ;
    ms.virtualPort = true;
    ms.handle.port_name = "score-record-channel-test";
    ms.handle.display_name = "score-record-channel-test";
    dev.deviceSpecificSettings = QVariant::fromValue(ms);
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Explorer::Command::LoadDevice{devices, Device::Node{dev, nullptr}});
    spin(500);
    auto* odev = devices.list().findDevice("chankeys");
    if(!odev || !odev->getDevice())
      SKIP("no MIDI input could be made");

    // Its channel 1 with a controller under it, as learning makes them
    auto& explorer = Explorer::deviceExplorerFromContext(doc->context());
    Explorer::DeviceExplorerView view;
    view.setModel(&explorer);
    explorer.setView(&view);
    Device::Node* devNode{};
    for(auto& n : explorer.rootNode())
      if(n.displayName() == "chankeys")
        devNode = &n;
    REQUIRE(devNode);
    {
      Device::AddressSettings as;
      as.name = "1";
      devices.updateProxy.addAddress(Device::NodePath{*devNode}, as, 0);
    }
    Device::Node* channel{};
    for(auto& n : *devNode)
      if(n.displayName() == "1")
        channel = &n;
    REQUIRE(channel);
    {
      Device::AddressSettings as;
      as.name = "control";
      devices.updateProxy.addAddress(Device::NodePath{*channel}, as, 0);
    }
    spin(100);
    REQUIRE(channel->childCount() > 0);
    view.selectionModel()->select(
        explorer.modelIndexFromNode(*channel, 0),
        QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);

    auto& plug = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    const auto addresses = plug.selectedAddresses(doc->context());
    // The channel alone, not what is under it
    REQUIRE(addresses.size() == 1);
    CHECK(addresses[0] == State::Address{"chankeys", {"1"}});
    CHECK(Recording::isMidiStream(devices, addresses[0]));
    CHECK(Recording::addressKinds(devices, addresses).midi);
    CHECK(!Recording::addressKinds(devices, addresses).values);

    // As notes: it is no address of a value
    Recording::RecordSession session{doc->context(), {}};
    REQUIRE(session.addAddress(addresses[0]));
    CHECK(session.sources() == 1);
  });
}

TEST_CASE("The metronome plays the Classic sound from the first playback after starting score", "[recording][metronome][heard][classic]")
{
  // A new application: the Classic sounds have not been decoded yet
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    MetronomeSettings restore{ctx.settings<Recording::Settings::Model>()};
    auto& settings = restore.s;
    settings.setCountInOnPlay(false);
    settings.setMetronome(true);
    settings.setClickVolume(100);
    settings.setClickSound(Recording::Settings::ClickSounds{}.classic);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& devs = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* audio = devs.list().audioDevice();
    REQUIRE(audio);
    auto& root = score::test::base_interval(*doc);
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));

    Recording::RecordOptions opt;
    opt.target = Recording::RecordOptions::Target::FileOnly;
    Recording::RecordSession heard{doc->context(), opt};
    REQUIRE(heard.addAddress(State::Address{audio->name(), {"out", "cue"}}));
    heard.placeInBox(root, Recording::AddressPlacement::Automations, {});
    bool done = false;
    QObject::connect(&heard, &Recording::RecordSession::finished, [&] { done = true; });
    REQUIRE(heard.start());
    spin(2500);
    heard.stop();
    REQUIRE(spin_until([&] { return done; }));
    engine.execution().request_stop();
    spin(300);
    REQUIRE(heard.takes().size() == 1);

    unsigned int ch{}, sr{};
    drwav_uint64 frames{};
    float* data = drwav_open_file_and_read_pcm_frames_f32(
        heard.takes()[0].file.toUtf8().constData(), &ch, &sr, &frames, nullptr);
    REQUIRE(data);
    std::vector<float> left(frames);
    for(drwav_uint64 i = 0; i < frames; i++)
      left[i] = data[i * ch];
    drwav_free(data, nullptr);

    auto classic = Media::Metro::Model::classicSounds(int(sr));
    if(!classic)
      SKIP("no Classic sounds in the library of this machine");
    auto click = Media::Metro::make_builtin_sounds(Media::Metro::Click, int(sr));
    REQUIRE(click);

    // How much a click heard looks like each sound's beat, from its start
    const auto likeness = [&](std::size_t at, const std::vector<float>& snd) {
      const std::size_t n = std::min<std::size_t>({snd.size(), 512, left.size() - at});
      double xy = 0, xx = 0, yy = 0;
      for(std::size_t k = 0; k < n; k++)
      {
        xy += left[at + k] * snd[k];
        xx += left[at + k] * left[at + k];
        yy += snd[k] * snd[k];
      }
      return xx > 0 && yy > 0 ? xy / std::sqrt(xx * yy) : 0.;
    };
    // Every click heard
    int clicks = 0, classic_like = 0;
    for(std::size_t i = 0; i + 600 < left.size(); i++)
    {
      if(std::abs(left[i]) > 0.02f)
      {
        clicks++;
        const double c = std::max(likeness(i, classic->beat.left), likeness(i, classic->accent.left));
        const double k = std::max(likeness(i, click->beat.left), likeness(i, click->accent.left));
        INFO("click " << clicks << " at frame " << i << ": like Classic " << c << ", like Click " << k);
        CHECK(c > k);
        classic_like += c > k;
        i += std::size_t(sr) / 4;
      }
    }
    CHECK(clicks >= 3);
    CHECK(classic_like == clicks);
  });
}

namespace
{
//! A box after a box whose trigger is quantized and whose condition is
//! already true: it fires when the box before reaches its minimum, `min_ms`
//! into the document, in the middle of an audio buffer
Scenario::IntervalModel* afterTrueCondition(
    score::Document& doc, const QString& tone, double rate, double min_ms)
{
  auto& scenar = score::test::base_scenario(doc);
  Scenario::IntervalModel* waiting{};
  Scenario::IntervalModel* box{};
  {
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
    auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
    waiting = &m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(min_ms), 0.1});
    box = &m.createIntervalAfter(scenar, waiting->endState(), {TimeVal::fromMsecs(12000), 0.1});
    m.createProcessInNewSlot(
        *box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), tone);
    m.commit();
  }
  waiting->duration.setRigid(false);
  waiting->duration.setMinDuration(TimeVal::fromMsecs(min_ms));
  waiting->duration.setMaxInfinite(true);
  auto& sync = Scenario::endTimeSync(*waiting, scenar);
  sync.setActive(true);
  sync.setExpression(State::defaultTrueExpression());
  sync.setMusicalSync(rate);
  return box;
}
}

TEST_CASE("A quantized trigger whose condition is already true starts its box on the first point after the minimum, to the sample", "[execution][trigger][quantized][condition]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    const int sr = ctx.settings<Audio::Settings::Model>().getRate();
    // Not a multiple of a buffer at any usual size: the minimum falls inside
    // one. At 3.6113 s most grids give 4 s; at 2.3377 s they differ.
    for(double min_ms : {3611.3, 2337.7})
    for(double speed : {1., odd_speeds[0], odd_speeds[1]})
    {
      const double min_s = min_ms / 1000.;
      for(double rate : {1., 2., 4., 8., 0.5, 0.})
      {
        INFO("quantized to " << rate << " per bar, at speed " << speed);
        const auto span = heardSpan(
            ctx,
            [&](score::Document& doc, const QString& tone) {
          return afterTrueCondition(doc, tone, rate, min_ms);
            },
            [](score::Document&, Scenario::IntervalModel&) {}, {}, speed);
        INFO("minimum at " << min_s << ", heard from " << span.first);
        CHECK(span.first >= min_s - 2. / sr * speed);
        if(rate > 0.)
        {
          CHECK(onGrid(span.first, rate, sr, speed));
          CHECK(span.first - min_s <= gridOf(rate) + 2. / sr * speed);
        }
        else
        {
          // As soon as it can: in the tick that reaches the minimum, or the next
          CHECK(span.first - min_s <= 0.025 * speed);
        }
      }
    }
  });
}

namespace
{
constexpr int osc_in_port = 42317;

//! An OSC message with one float
QByteArray oscFloat(const QByteArray& address, float v)
{
  const auto pad = [](QByteArray& b) {
    do
      b.append('\0');
    while(b.size() % 4 != 0);
  };
  QByteArray out = address;
  pad(out);
  QByteArray tags = ",f";
  pad(tags);
  out.append(tags);
  uint32_t bits{};
  std::memcpy(&bits, &v, 4);
  for(int b = 3; b >= 0; b--)
    out.append(char((bits >> (8 * b)) & 0xFF));
  return out;
}

//! An OSC device listening on osc_in_port, with /x, selected in the explorer
struct OscInput
{
  score::Document* doc{};
  std::unique_ptr<Explorer::DeviceExplorerView> view;

  explicit OscInput(const score::GUIApplicationContext& ctx)
  {
    doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& devices = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    Device::ProtocolFactory* fact{};
    for(auto& f : ctx.interfaces<Device::ProtocolFactoryList>())
      if(f.prettyName() == "OSC")
        fact = &f;
    REQUIRE(fact);
    auto settings = fact->defaultSettings();
    settings.name = "osc";
    Protocols::OSCSpecificSettings specif;
    ossia::net::udp_configuration udp;
    udp.local = ossia::net::inbound_socket_configuration{"0.0.0.0", osc_in_port};
    udp.remote = ossia::net::outbound_socket_configuration{"127.0.0.1", osc_in_port + 1};
    specif.configuration.transport = udp;
    settings.deviceSpecificSettings = QVariant::fromValue(specif);
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Explorer::Command::LoadDevice{devices, Device::Node{settings, nullptr}});
    spin(300);

    auto& explorer = Explorer::deviceExplorerFromContext(doc->context());
    view = std::make_unique<Explorer::DeviceExplorerView>();
    view->setModel(&explorer);
    explorer.setView(view.get());
    Device::Node* devNode{};
    for(auto& n : explorer.rootNode())
      if(n.displayName() == "osc")
        devNode = &n;
    REQUIRE(devNode);
    {
      Device::AddressSettings as;
      as.name = "x";
      as.value = 0.f;
      as.domain = ossia::make_domain(0.f, 1.f);
      as.ioType = ossia::access_mode::BI;
      devices.updateProxy.addAddress(Device::NodePath{*devNode}, as, 0);
    }
    spin(100);
    Device::Node* x{};
    for(auto& n : *devNode)
      if(n.displayName() == "x")
        x = &n;
    REQUIRE(x);
    view->selectionModel()->select(
        explorer.modelIndexFromNode(*x, 0),
        QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  }
};

//! The leaves of a menu, by their path of titles
void addBackgroundMenu(QMenu& menu, score::Document& doc, Recording::ApplicationPlugin& plug)
{
  Recording::RecordMenuTarget target;
  target.scenario = &score::test::base_scenario(doc);
  target.point = {TimeVal::fromMsecs(1000), 0.6};
  Recording::addRecordEntries(menu, plug, doc.context(), target);
}
}

TEST_CASE("Every entry of a scenario's Record menu records an OSC address fed from outside", "[recording][osc][background]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto& plug = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();

    // Every start, counted in, a bar long, and as messages
    struct Entry
    {
      std::vector<QString> toggles;
      QString start;
    };
    const std::vector<Entry> entries{
        {{}, "rec-start-now"},
        {{}, "rec-start-bar"},
        {{"rec-countin"}, "rec-start-bar"},
        {{"rec-len-1"}, "rec-start-bar"},
        {{}, "rec-start-first"},
        {{}, "rec-start-play"},
        {{"rec-into-1"}, "rec-start-now"},
        {{"rec-into-1"}, "rec-start-first"},
    };
    const QString path = "Record#addresses";

    QUdpSocket sock;
    for(const auto& entry : entries)
    {
      INFO(entry.start.toStdString() << " " << (entry.toggles.empty() ? "" : entry.toggles[0].toStdString()));
      RestoreRecordSettings restore{ctx.settings<Recording::Settings::Model>()};
      OscInput in{ctx};
      auto& doc = *in.doc;
      auto& scenar = score::test::base_scenario(doc);
      auto& exec = doc.context().plugin<Execution::DocumentPlugin>();
      const bool onPlay = entry.start == "rec-start-play";
      const bool asMessages
          = std::find(entry.toggles.begin(), entry.toggles.end(), "rec-into-1")
            != entry.toggles.end();
      if(!onPlay)
      {
        engine.execution().request_play_global(true);
        REQUIRE(spin_until([&] { return exec.isPlaying(); }));
      }
      const int boxesBefore = int(scenar.intervals.size());

      QMenu menu;
      addBackgroundMenu(menu, doc, plug);
      for(const auto& t : entry.toggles)
        REQUIRE(press(menu, path, t));
      REQUIRE(press(menu, path, entry.start));
      spin(200);
      REQUIRE(plug.session());
      if(onPlay)
      {
        engine.execution().request_play_global(true);
        REQUIRE(spin_until([&] { return exec.isPlaying(); }));
      }

      // From outside: a value every 20 ms for 5 s
      QElapsedTimer t;
      t.start();
      while(t.elapsed() < 5000)
      {
        const float v = 0.5f + 0.4f * std::sin(float(t.elapsed()) / 300.f);
        sock.writeDatagram(oscFloat("/x", v), QHostAddress{"127.0.0.1"}, osc_in_port);
        spin(20);
      }
      if(plug.session())
        plug.stopSession();
      REQUIRE(spin_until([&] { return !plug.session(); }, 8000));
      engine.execution().request_stop();
      spin(300);

      // A new box where the menu was opened, with what was received
      CHECK(int(scenar.intervals.size()) > boxesBefore);
      const State::Address x{"osc", {"x"}};
      int automations = 0, points = 0, messages = 0;
      for(auto& itv : scenar.intervals)
        for(auto& p : itv.processes)
          if(auto* a = qobject_cast<Automation::ProcessModel*>(&p))
            if(a->address().address == x)
            {
              automations++;
              points = std::max(points, int(a->curve().segments().size()));
            }
      // As messages: in the states of a scenario in the new box
      for(auto& itv : scenar.intervals)
        for(auto& p : itv.processes)
          if(auto* sub = qobject_cast<Scenario::ProcessModel*>(&p))
            for(auto& st : sub->states)
              for(const auto& m : Process::flatten(st.messages().rootNode()))
                if(m.address.address == x)
                  messages++;
      INFO(automations << " automation(s) of osc:/x, " << points << " segments; "
                       << messages << " message(s)");
      if(asMessages)
        CHECK(messages >= 3);
      else
      {
        CHECK(automations == 1);
        CHECK(points >= 3);
      }

      ctx.docManager.forceCloseDocument(ctx, doc);
      spin(300);
    }
  });
}

TEST_CASE("Play from here: recording while stopped starts playback from the box", "[recording][menus][here]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto& plug = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    for(bool here : {true, false})
    {
      INFO("play from here " << here);
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& scenar = score::test::base_scenario(*doc);
      Process::ProcessModel* sound{};
      {
        // An empty box of 5 s, then the box recorded
        Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
        auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
        auto& first = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(5000), 0.1});
        auto& box = m.createIntervalAfter(scenar, first.endState(), {TimeVal::fromMsecs(8000), 0.1});
        sound = m.createProcessInNewSlot(
            box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), {});
        m.commit();
      }
      RestoreRecordSettings restore{ctx.settings<Recording::Settings::Model>()};
      Process::DataflowManager dfm;
      FocusDispatcher fd;
      Process::Context pctx{doc->context(), dfm, fd};
      QMenu menu;
      for(auto& f : ctx.interfaces<Process::PortContextMenuFactoryList>())
        f.setupMenu(menu, *sound->outlets()[0], pctx);
      if(here)
        REQUIRE(press(menu, "Record", "rec-here"));
      REQUIRE(press(menu, "Record", "rec-start-now"));
      auto* session = plug.session();
      REQUIRE(session);
      spin(1000);
      // From the box: recording at once; from the start: waiting for the box
      CHECK(session->running());
      CHECK(session->waiting() == !here);
      plug.stopSession();
      REQUIRE(spin_until([&] { return !plug.session(); }, 5000));
      engine.execution().request_stop();
      spin(300);
      ctx.docManager.forceCloseDocument(ctx, *doc);
      spin(200);
    }
  });
}

TEST_CASE("Play from here: from the box, the state or the point the menu was opened on", "[recording][menus][here]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto& plug = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    enum Where
    {
      Box,
      State,
      Point,
      Source,
      Start
    };
    struct Case
    {
      Where where;
      double expected_ms;
    };
    // A box from 1 s to 4 s, a gap, the recorded sound in a box from 5 s
    for(const Case cs : {Case{Box, 1000.}, Case{State, 4000.}, Case{Point, 2500.},
                         Case{Source, 5000.}, Case{Start, 0.}})
    {
      INFO("case " << int(cs.where));
      auto* doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& scenar = score::test::base_scenario(*doc);
      Process::ProcessModel* sound{};
      Scenario::IntervalModel* a{};
      {
        Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
        auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
        auto& lead = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(1000), 0.1});
        a = &m.createIntervalAfter(scenar, lead.endState(), {TimeVal::fromMsecs(4000), 0.1});
        auto& gap = m.createIntervalAfter(scenar, a->endState(), {TimeVal::fromMsecs(5000), 0.1});
        auto& box = m.createIntervalAfter(scenar, gap.endState(), {TimeVal::fromMsecs(13000), 0.1});
        sound = m.createProcessInNewSlot(
            box, Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get(), {});
        m.commit();
      }
      REQUIRE(sound);
      REQUIRE(std::abs(a->date().msec() - 1000.) < 1.);
      score::SelectionDispatcher{doc->context().selectionStack}.select(*sound);
      RestoreRecordSettings restore{ctx.settings<Recording::Settings::Model>()};
      restore.s.setPlayFromHere(cs.where != Start);

      Recording::RecordMenuTarget t;
      t.scenario = &scenar;
      t.point = {TimeVal::fromMsecs(2500), 0.5};
      if(cs.where == Box)
        t.box = a;
      else if(cs.where == State)
        t.after = &Scenario::endState(*a, scenar);
      else if(cs.where == Source)
        t = {};
      QMenu menu;
      Recording::addRecordEntries(menu, plug, doc->context(), t);
      REQUIRE(press(menu, "Record#processes", "rec-start-now"));
      REQUIRE(plug.session());
      // Where playback is, in the document
      auto* root = Scenario::closestParentInterval(&scenar);
      REQUIRE(root);
      const auto at = [&] {
        return root->duration.playPercentage() * root->duration.defaultDuration().msec();
      };
      REQUIRE(spin_until([&] { return at() > 0.; }, 3000));
      spin(200);
      const double now = at();
      CHECK(now >= cs.expected_ms);
      CHECK(now < cs.expected_ms + 900.);
      plug.stopSession();
      REQUIRE(spin_until([&] { return !plug.session(); }, 5000));
      engine.execution().request_stop();
      spin(300);
      ctx.docManager.forceCloseDocument(ctx, *doc);
      spin(200);
    }
  });
}

TEST_CASE("Recorded into a process, a take is neither a loop nor in passes", "[recording][menus][into]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Process::ProcessModel* roll{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
      auto& box = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(10000), 0.1});
      roll = m.createProcessInNewSlot(
          box, Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {});
      m.commit();
    }
    REQUIRE(roll);
    REQUIRE(!roll->outlets().empty());
    auto& plug = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    RestoreRecordSettings restore{ctx.settings<Recording::Settings::Model>()};
    auto& settings = restore.s;
    settings.setLengthBars(2.);
    settings.setPasses(Recording::Settings::PassKinds{}.alternatives);

    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{doc->context(), dfm, fd};
    QMenu menu;
    for(auto& f : ctx.interfaces<Process::PortContextMenuFactoryList>())
      f.setupMenu(menu, *roll->outlets()[0], pctx);
    auto* w = choicesAt(menu, "Record");
    REQUIRE(w);
    const auto button = [&](const char* name) { return w->findChild<QToolButton*>(name); };
    REQUIRE(button("rec-into-1"));
    // A new take: passes offered
    CHECK(button("rec-pass-alternatives")->isEnabled());
    CHECK(button("rec-pass-alternatives")->isChecked());
    // Into the piano roll: one take, its notes change
    button("rec-into-1")->click();
    CHECK(!button("rec-pass-alternatives")->isEnabled());
    CHECK(button("rec-pass-one-take")->isChecked());
    CHECK(!button("rec-asloop")->isEnabled());
    CHECK(button("rec-asloop")->toolTip().contains(roll->prettyName()));
    // The setting is kept for the next new take
    CHECK(settings.getPasses() == Recording::Settings::PassKinds{}.alternatives);
    // Started: two bars into the piano roll, not passes of two bars
    REQUIRE(press(menu, "Record", "rec-start-bar"));
    auto* session = plug.session();
    REQUIRE(session);
    const auto& o = session->options();
    CHECK(o.target == Recording::RecordOptions::Target::Into);
    CHECK(o.passes == Recording::RecordOptions::Passes::One);
    CHECK(o.lengthBars == 2.);
    CHECK(!o.loopFixedLength);
    plug.endSessionOf(*doc);
    engine.execution().request_stop();
    spin(300);

    // Until stopped: why the passes and the loop wait
    settings.setLengthBars(0.);
    QMenu m2;
    for(auto& f : ctx.interfaces<Process::PortContextMenuFactoryList>())
      f.setupMenu(m2, *roll->outlets()[0], pctx);
    auto* w2 = choicesAt(m2, "Record");
    REQUIRE(w2);
    CHECK(!w2->findChild<QToolButton*>("rec-asloop")->isEnabled());
    CHECK(w2->findChild<QToolButton*>("rec-asloop")->toolTip()
          == QObject::tr("Choose a number of bars first"));
    CHECK(w2->findChild<QToolButton*>("rec-pass-last")->toolTip()
          == QObject::tr("Choose a number of bars first"));
  });
}

TEST_CASE("Counted in, addresses recorded from their first value start playback for the clicks", "[recording][addresses][count-in]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("ci_x", 0.f);
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();

    Recording::RecordOptions opt;
    opt.start = Recording::RecordOptions::Start::FirstEvent;
    opt.countIn = true;
    auto* session = rec.recordAddresses(
        scenar, {TimeVal::fromMsecs(1000), 0.3}, {x},
        Recording::AddressPlacement::Automations, opt);
    REQUIRE(session);
    // Playback starts at once, from the point, for the clicks; the take waits
    // for a value after them
    REQUIRE(spin_until([&] { return exec.isPlaying(); }, 3000));
    CHECK(session->waiting());
    rec.stopSession();
    REQUIRE(spin_until([&] { return !rec.session(); }, 5000));
    engine.execution().request_stop();
    spin(300);
  });
}

namespace
{
//! An audio input whose value (its gain) is read on the execution thread
//! only: counts the reads
struct CountingAudioParameter final : ossia::audio_parameter
{
  using ossia::audio_parameter::audio_parameter;
  mutable std::atomic_int reads{0};
  ossia::value value() const override
  {
    reads++;
    return ossia::audio_parameter::value();
  }
};
}

TEST_CASE("Recording an audio input does not read its value from the GUI thread", "[recording][addresses][audio]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Addresses dev{ctx, *doc};
    // A value address, and an audio input of the same device
    const auto v = dev.add("level", 0.25f);
    spin(100);
    auto* odev = dev.plug.list().findDevice(dev.name)->getDevice();
    REQUIRE(odev);
    auto& node = *odev->get_root_node().create_child("in");
    auto param = std::make_unique<CountingAudioParameter>(node);
    auto* counting = param.get();
    node.set_parameter(std::move(param));

    Recording::RecordOptions opt;
    Recording::RecordSession session{doc->context(), opt};
    REQUIRE(session.addAddress(State::Address{dev.name, {"in"}}));
    CHECK(counting->reads == 0);
    // A value address takes the value it holds, to start its take with
    REQUIRE(session.addAddress(v));
    CHECK(session.sources() == 2);
  });
}
