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

#include <State/Address.hpp>

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/DeviceInterface.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Process/Process.hpp>
#include <Process/LiveTake.hpp>
#include <Process/State/MessageNode.hpp>

#include <Curve/Settings/CurveSettingsModel.hpp>

#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Palette/ScenarioPoint.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Automation/AutomationModel.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Media/Commands/ChangeAudioFile.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Midi/MidiProcess.hpp>
#include <Midi/MidiNote.hpp>
#include <Protocols/MIDI/MIDIProtocolFactory.hpp>
#include <Protocols/MIDI/MIDISpecificSettings.hpp>
#include <QProcess>
#include <libremidi/libremidi.hpp>
#include <optional>
#include <QStandardPaths>
#include <ossia/audio/audio_parameter.hpp>
#include <ossia/dataflow/graph_edge.hpp>
#include <Audio/Settings/Model.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <score/model/EntitySerialization.hpp>

#include <catch2/catch_approx.hpp>
#include <dr_wav.h>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Recording/ApplicationPlugin.hpp>
#include <Recording/Session/RecordMenus.hpp>
#include <Recording/Record/RecordTools.hpp>
#include <Recording/Engine/Metronome.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <Recording/Settings/RecordingSettings.hpp>
#include <Process/Dataflow/PortContextMenu.hpp>
#include <Explorer/Explorer/ExplorerMenuFactory.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/DeviceExplorerView.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Execution/PortTap.hpp>
#include <Process/Commands/EditPort.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/ProcessContext.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <QItemSelectionModel>
#include <QMenu>
#include <Media/Metro/MetroNode.hpp>
#include <Media/Metro/MetroModel.hpp>
#include <QSlider>
#include <QWidgetAction>
#include <Recording/Session/RecordSession.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/network/base/device.hpp>
#include <ossia/network/common/destination_qualifiers.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QPointer>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Recording.hpp>

#include "../unit/FakeDeviceProtocol.hpp"

namespace
{
using score::test::spin;
using score::test::spin_until;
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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

TEST_CASE("A recording of addresses stopped before any value places nothing", "[recording][addresses]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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

TEST_CASE("The File control of a Sound is its file", "[recording][sound][file-inlet]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
    // Mapped to channels of a sound card, or the driver's own (the dummy
    // driver has silent ones)
    auto* in_param = in ? dynamic_cast<ossia::audio_parameter*>(in->get_parameter()) : nullptr;
    auto* mapped = dynamic_cast<ossia::mapped_audio_parameter*>(in_param);
    if(!in_param || (mapped ? mapped->mapping.empty() : in_param->audio.empty()))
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
//! A box of 20 s in a new document's scenario, the document playing
Scenario::IntervalModel* playingBox(
    const score::GUIApplicationContext& ctx, score::Document& doc)
{
  auto& scenar = score::test::base_scenario(doc);
  Scenario::IntervalModel* box{};
  {
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
    auto& from = m.createState(scenar, scenar.startEvent().id(), 0.1);
    box = &m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(20000), 0.1});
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
  }
  ~RestoreRecordSettings()
  {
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
    // Otherwise the same everywhere
    const auto same = [](QStringList t) {
      t.replaceInStrings("[rec-here] (off)", "[rec-here]");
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

TEST_CASE("The Record menu's buttons start as they say, with its toggles", "[recording][menus][options]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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

TEST_CASE("Only the file, the values of an address are written to a file and not placed", "[recording][addresses][fileonly]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
    // A bar long, at 120: 2 s
    CHECK(std::abs(placed->duration.defaultDuration().msec() - 2000.) < 50.);
  });
}

TEST_CASE("The count-in clicks are heard on the cue output, then stop", "[recording][countin][heard]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
    CHECK(hear(1500) >= 2);
    // A change replaces the metronome's node, it does not add one
    {
      const auto nodes = [&] { return exec.context().execGraph->get_nodes().size(); };
      const auto before = nodes();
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
      int first = 0, second = 0;
      for(const auto& p : takes[0]->values)
        (p.component == 0 ? first : second)++;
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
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
