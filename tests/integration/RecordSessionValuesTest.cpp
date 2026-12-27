// The values a recording session records from addresses, through the
// engine (the dummy audio backend):
//  - the queues of the addresses recorded together share the memory set for
//    them in the settings, each keeping a minimum; what comes faster than the
//    writer drains is counted and said;
//  - the start fence: Record returns at once, never waiting for the audio
//    thread; what the addresses get from the click until the recorders are
//    linked is kept, the latest as the value the take starts with, and the
//    recorders get the rest;
//  - the fence never hangs: the event loop runs meanwhile; an audio thread
//    that does not link the recorders in time ends the recording, said, with
//    nothing placed; stopping, recording again or closing meanwhile returns.

#include <State/Address.hpp>

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/DeviceInterface.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>

#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/Settings/ExecutorModel.hpp>
#include <Execution/ExecutionController.hpp>
#include <Recording/ApplicationPlugin.hpp>
#include <Recording/Engine/ValueRecorder.hpp>
#include <Recording/Session/RecordSession.hpp>
#include <Recording/Settings/RecordingSettings.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentBackups.hpp>

#include <LocalTree/LocalTreeDocumentPlugin.hpp>

#include <ossia/audio/audio_engine.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <catch2/catch_test_macros.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Recording.hpp>
#include <score_test/Scriptable.hpp>

#include "../unit/FakeDeviceProtocol.hpp"

#include <QElapsedTimer>
#include <QEvent>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <memory>
#include <chrono>
#include <functional>
#include <thread>
#include <string>
#include <vector>

namespace
{
using score::test::spin;
using score::test::spin_until;

void defaultRecordingSettings(const score::GUIApplicationContext& ctx)
{
  namespace RS = Recording::Settings;
  auto& s = ctx.settings<RS::Model>();
  s.setStart(RS::Starts{}.now);
  s.setStartOn(RS::Grids{}.none);
  s.setLengthBars(0.);
  s.setCountIn(false);
  s.setPasses(RS::PassKinds{}.one);
  s.setPlayFromHere(false);
  s.setMetronome(false);
  s.setCountInOnPlay(false);
  s.setValueMemory(int(Recording::defaultValueMemory >> 20));
}

template <typename F>
void run_recording_test(F&& f)
{
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    defaultRecordingSettings(ctx);
    f(ctx);
    defaultRecordingSettings(ctx);
  });
}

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

  ossia::net::parameter_base& parameter(const State::Address& a)
  {
    auto* dev = plug.list().findDevice(name);
    REQUIRE(dev);
    REQUIRE(dev->getDevice());
    auto* n = ossia::net::find_node(
        dev->getDevice()->get_root_node(), "/" + a.path.front().toStdString());
    REQUIRE(n);
    REQUIRE(n->get_parameter());
    return *n->get_parameter();
  }

  void push(const State::Address& a, ossia::value v)
  {
    parameter(a).push_value(std::move(v));
  }
};

//! A session's end: its warnings and the files of its takes
struct Ended
{
  bool finished{};
  QStringList warnings;
  std::vector<QString> files;

  void watch(Recording::RecordSession* session)
  {
    QObject::connect(session, &Recording::RecordSession::finished, [this, session] {
      finished = true;
      warnings = session->warnings();
      for(const auto& t : session->takes())
        files.push_back(t.file);
    });
  }
};

bool mentions(const QStringList& warnings, const QString& text)
{
  for(const auto& w : warnings)
    if(w.contains(text))
      return true;
  return false;
}
}

TEST_CASE(
    "The values of addresses recorded together share the memory set for them; those "
    "that come too fast are counted and said",
    "[recording][values][memory]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    std::vector<State::Address> addrs;
    for(int i = 0; i < 120; i++)
      addrs.push_back(dev.add(QStringLiteral("m%1").arg(i), 0));
    spin(100);

    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    ctx.settings<Recording::Settings::Model>().setValueMemory(1);

    // Three addresses: an equal share of 1 MB each, which is fewer values than
    // the most a take keeps
    {
      auto* session = rec.recordAddresses(
          scenar, {TimeVal::fromMsecs(1000), 0.5}, {addrs[0], addrs[1], addrs[2]},
          Recording::AddressPlacement::Messages);
      REQUIRE(session);
      Ended end;
      end.watch(session);
      CHECK(session->valueCapacity() == Recording::valueTakeCapacity(3, 1 << 20));
      CHECK(session->valueCapacity() < Recording::valueTakeMaxCapacity);
      rec.stopSession();
      REQUIRE(spin_until([&] { return end.finished; }));
      spin(100);
    }

    // 120: each the fewest; a burst of one address is cut there, counted and said
    {
      auto* session = rec.recordAddresses(
          scenar, {TimeVal::fromMsecs(1000), 0.5}, addrs,
          Recording::AddressPlacement::Messages);
      REQUIRE(session);
      Ended end;
      end.watch(session);
      CHECK(session->valueCapacity() == Recording::valueTakeMinCapacity);

      dev.push(addrs[0], 1);
      REQUIRE(spin_until([&] { return exec.isPlaying(); }));
      spin(300);
      // Between two ticks: all of them come to the recorder in one tick
      for(int i = 0; i < 5000; i++)
        dev.push(addrs[5], i);
      spin(300);
      rec.stopSession();
      REQUIRE(spin_until([&] { return end.finished; }));
      engine.execution().request_stop();
      spin(200);
      INFO(end.warnings.join('\n').toStdString());
      CHECK(mentions(end.warnings, QStringLiteral("events came faster than they could be written")));
    }
  });
}

namespace
{
//! The values of a value take file, in order
std::vector<int> takeValues(const QString& file)
{
  std::vector<int> r;
  QFile f{file};
  if(!f.open(QIODevice::ReadOnly))
    return r;
  const auto events = QJsonDocument::fromJson(f.readAll()).object()["events"].toArray();
  for(const auto& e : events)
    r.push_back(e.toArray().last().toInt());
  return r;
}

//! Sends 1, 2, 3... to a parameter from its own thread, a value a
//! millisecond (or each `period`), as a network device does
struct Sender
{
  ossia::net::parameter_base& param;
  std::chrono::microseconds period{1000};
  std::atomic_bool run{true};
  std::atomic_int sent{0};
  std::thread thread{[this] {
    while(run.load())
    {
      param.push_value(ossia::value{sent.load() + 1});
      sent.fetch_add(1);
      std::this_thread::sleep_for(period);
    }
  }};
  explicit Sender(ossia::net::parameter_base& p, std::chrono::microseconds period = std::chrono::milliseconds(1))
      : param{p}
      , period{period}
  {
  }
  ~Sender() { stop(); }
  void stop()
  {
    run = false;
    if(thread.joinable())
      thread.join();
  }
};

//! No value is missing after the first: each is the one before it, or the next
bool noneMissing(const std::vector<int>& v)
{
  for(std::size_t i = 1; i < v.size(); i++)
    if(v[i] != v[i - 1] && v[i] != v[i - 1] + 1)
      return false;
  return true;
}

Recording::RecordOptions fileOnly(Recording::RecordOptions::Start start)
{
  Recording::RecordOptions opt;
  opt.target = Recording::RecordOptions::Target::FileOnly;
  opt.start = start;
  return opt;
}

//! The audio thread held: what is queued for it after this waits meanwhile
struct Hold
{
  std::shared_ptr<std::atomic_bool> entered{std::make_shared<std::atomic_bool>(false)};
  std::shared_ptr<std::atomic_bool> released{std::make_shared<std::atomic_bool>(false)};
  std::shared_ptr<std::atomic_bool> go{std::make_shared<std::atomic_bool>(false)};

  //! Held for `ms` from its next tick, or until release()
  void on(Execution::DocumentPlugin& exec, int ms) const
  {
    exec.context().executionQueue.enqueue([ms, e = entered, r = released, g = go] {
      e->store(true);
      const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
      while(!g->load() && std::chrono::steady_clock::now() < end)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      r->store(true);
    });
  }
  void release() const { go->store(true); }
  bool held() const { return entered->load() && !released->load(); }
};

//! The turns of the event loop while the audio thread is held: a timer of
//! this thread that fires every 2 ms
struct Turns
{
  QTimer timer;
  int whileHeld{};
  explicit Turns(const Hold& h)
  {
    timer.setInterval(2);
    QObject::connect(&timer, &QTimer::timeout, [this, h] {
      if(h.held())
        whileHeld++;
    });
    timer.start();
  }
};

//! A buffer of the execution, in ms
double bufferMs(Execution::DocumentPlugin& exec)
{
  const auto& st = exec.context().execState;
  return st && st->sampleRate > 0 ? 1000. * st->maxBufferSize / st->sampleRate : 0.;
}

double msSince(const QElapsedTimer& t)
{
  return double(t.nsecsElapsed()) / 1e6;
}

//! What listens to an address: the callbacks of its parameter, and whether
//! its device was asked to listen to it
struct Listeners
{
  std::size_t callbacks{};
  bool requested{};
  bool operator==(const Listeners&) const = default;
};
Listeners listenersOf(Addresses& dev, const State::Address& a)
{
  auto* d = dev.plug.list().findDevice(dev.name);
  REQUIRE(d);
  return {dev.parameter(a).callback_count(), ossia::contains(d->listeningRequests(), a)};
}
}

TEST_CASE(
    "Recording while playing, a value sent as soon as Record returns is recorded",
    "[recording][values][fence]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("x", 0);
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(300);

    auto* session = rec.recordAddresses(
        scenar, {TimeVal::fromMsecs(1000), 0.5}, {x},
        Recording::AddressPlacement::Messages,
        fileOnly(Recording::RecordOptions::Start::Now));
    REQUIRE(session);
    // At once: before the recorder is linked, or after
    dev.push(x, 1);
    Ended end;
    end.watch(session);
    spin(300);
    dev.push(x, 2);
    spin(300);
    rec.stopSession();
    REQUIRE(spin_until([&] { return end.finished; }));
    engine.execution().request_stop();
    spin(200);

    REQUIRE(end.files.size() == 1);
    const auto v = takeValues(end.files[0]);
    INFO(::Catch::Detail::stringify(v));
    // The value it held at the click starts the take, unless 1 came before
    // the recorder was linked: then 1 does
    CHECK((v == std::vector<int>{0, 1, 2} || v == std::vector<int>{1, 2}));
    CHECK(end.warnings.isEmpty());
  });
}

TEST_CASE(
    "Recording from the first value while stopped, the values sent until the recorders "
    "run are kept: the latest is the one the take starts with",
    "[recording][values][fence][first-value]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("x", 0);
    const auto y = dev.add("y", 0);
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();

    // Two values in a row: the first starts playback, the second comes before
    // the recorders are linked
    {
      auto* session = rec.recordAddresses(
          scenar, {TimeVal::fromMsecs(1000), 0.5}, {x},
          Recording::AddressPlacement::Messages,
          fileOnly(Recording::RecordOptions::Start::FirstEvent));
      REQUIRE(session);
      Ended end;
      end.watch(session);
      dev.push(x, 1);
      dev.push(x, 2);
      REQUIRE(spin_until([&] { return exec.isPlaying(); }));
      spin(300);
      dev.push(x, 3);
      spin(300);
      rec.stopSession();
      REQUIRE(spin_until([&] { return end.finished; }));
      engine.execution().request_stop();
      spin(300);
      REQUIRE(end.files.size() == 1);
      const auto v = takeValues(end.files[0]);
      INFO(::Catch::Detail::stringify(v));
      CHECK(v == std::vector<int>{2, 3});
    }

    // A device that sends all along, from its own thread: after the value the
    // take starts with, none is missing
    {
      auto* session = rec.recordAddresses(
          scenar, {TimeVal::fromMsecs(1000), 0.5}, {y},
          Recording::AddressPlacement::Messages,
          fileOnly(Recording::RecordOptions::Start::FirstEvent));
      REQUIRE(session);
      Ended end;
      end.watch(session);
      Sender sender{dev.parameter(y)};
      REQUIRE(spin_until([&] { return exec.isPlaying(); }));
      spin(500);
      sender.stop();
      spin(100);
      rec.stopSession();
      REQUIRE(spin_until([&] { return end.finished; }));
      engine.execution().request_stop();
      spin(300);
      REQUIRE(end.files.size() == 1);
      const auto v = takeValues(end.files[0]);
      INFO(::Catch::Detail::stringify(v));
      REQUIRE(v.size() > 10);
      CHECK(noneMissing(v));
      CHECK(v.back() == sender.sent.load());
    }
  });
}

TEST_CASE(
    "Recording while playing from a device that sends all along, no value after the "
    "click is missing",
    "[recording][values][fence][playing]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("x", 0);
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(300);

    Sender sender{dev.parameter(x)};
    spin(100);
    const int before = sender.sent.load();
    auto* session = rec.recordAddresses(
        scenar, {TimeVal::fromMsecs(1000), 0.5}, {x},
        Recording::AddressPlacement::Messages,
        fileOnly(Recording::RecordOptions::Start::Now));
    REQUIRE(session);
    Ended end;
    end.watch(session);
    spin(500);
    sender.stop();
    spin(100);
    rec.stopSession();
    REQUIRE(spin_until([&] { return end.finished; }));
    engine.execution().request_stop();
    spin(200);

    REQUIRE(end.files.size() == 1);
    const auto v = takeValues(end.files[0]);
    INFO(::Catch::Detail::stringify(v));
    REQUIRE(v.size() > 10);
    // What the address held when Record was clicked, at most
    CHECK(v.front() >= before);
    CHECK(noneMissing(v));
    CHECK(v.back() == sender.sent.load());
  });
}

TEST_CASE(
    "A value an address gets between the click and its listener is the one its take "
    "starts with",
    "[recording][values][fence][playing][click]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("x", 0);
    spin(100);
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(300);

    // What Record does in one go, with a value from the device in between: the
    // address is added (its value read), then the session starts (listens)
    Recording::RecordSession session{
        doc->context(), fileOnly(Recording::RecordOptions::Start::Now)};
    REQUIRE(session.addAddress(x));
    dev.push(x, 7);
    session.placeInNewBox(
        scenar, {TimeVal::fromMsecs(1000), 0.5}, Recording::AddressPlacement::Messages,
        {}, false);
    Ended end;
    end.watch(&session);
    REQUIRE(session.start());
    REQUIRE(spin_until([&] { return !session.waiting(); }, 2000));
    spin(100);
    dev.push(x, 8);
    spin(300);
    session.stop();
    REQUIRE(spin_until([&] { return end.finished; }));
    engine.execution().request_stop();
    spin(200);

    REQUIRE(end.files.size() == 1);
    const auto v = takeValues(end.files[0]);
    INFO(::Catch::Detail::stringify(v));
    CHECK(v == std::vector<int>{7, 8});
  });
}

TEST_CASE(
    "With the audio engine stopped, Record returns at once",
    "[recording][values][fence][stopped]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("x", 0);
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>().audio;
    REQUIRE(audio);
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(300);

    // Its thread runs no tick
    audio->stop_processing = true;
    spin(100);
    QElapsedTimer t;
    t.start();
    auto* session = rec.recordAddresses(
        scenar, {TimeVal::fromMsecs(1000), 0.5}, {x},
        Recording::AddressPlacement::Messages,
        fileOnly(Recording::RecordOptions::Start::Now));
    const auto waited = t.elapsed();
    REQUIRE(session);
    Ended end;
    end.watch(session);
    INFO(waited << " ms");
    CHECK(waited < 200);

    // Running again: recorded from then on
    audio->stop_processing = false;
    spin(300);
    dev.push(x, 1);
    spin(300);
    rec.stopSession();
    REQUIRE(spin_until([&] { return end.finished; }));
    engine.execution().request_stop();
    spin(200);
    REQUIRE(end.files.size() == 1);
    CHECK(takeValues(end.files[0]).back() == 1);
  });
}

TEST_CASE(
    "Recording while playing with the audio thread held, Record returns at once, the "
    "event loop runs until the recorders are linked, and no value after the click is "
    "missing",
    "[recording][values][fence][no-wait]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("x", 0);
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(300);
    const double buffer = bufferMs(exec);
    REQUIRE(buffer > 0.);

    Sender sender{dev.parameter(x)};
    spin(100);
    Hold hold;
    hold.on(exec, 600);
    REQUIRE(spin_until([&] { return hold.entered->load(); }, 2000));
    Turns turns{hold};
    const int before = sender.sent.load();
    QElapsedTimer t;
    t.start();
    auto* session = rec.recordAddresses(
        scenar, {TimeVal::fromMsecs(1000), 0.5}, {x},
        Recording::AddressPlacement::Messages,
        fileOnly(Recording::RecordOptions::Start::Now));
    const double took = msSince(t);
    const bool heldAtReturn = hold.held();
    REQUIRE(session);
    Ended end;
    end.watch(session);
    INFO("Record took " << took << " ms; a buffer is " << buffer << " ms");
    CHECK(heldAtReturn);
    CHECK(took < buffer);

    // The event loop turns while the recorders wait for the audio thread
    REQUIRE(spin_until([&] { return hold.released->load(); }, 5000));
    INFO(turns.whileHeld << " turns while held");
    CHECK(turns.whileHeld > 20);

    spin(500);
    sender.stop();
    spin(100);
    rec.stopSession();
    REQUIRE(spin_until([&] { return end.finished; }));
    engine.execution().request_stop();
    spin(200);

    REQUIRE(end.files.size() == 1);
    const auto v = takeValues(end.files[0]);
    INFO(::Catch::Detail::stringify(v));
    REQUIRE(v.size() > 10);
    CHECK(v.front() >= before);
    CHECK(noneMissing(v));
    CHECK(v.back() == sender.sent.load());
    CHECK(end.warnings.isEmpty());
  });
}

TEST_CASE(
    "Recording from the first value while stopped, the audio thread held as playback "
    "starts: the event loop runs until the recorders are linked, and no value is "
    "missing",
    "[recording][values][fence][no-wait][first-value]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto y = dev.add("y", 0);
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();

    // Held from the first tick, before the commands that link the recorders
    // (this slot is connected before the session's)
    Hold hold;
    Turns turns{hold};
    auto held = QObject::connect(
        &exec, &Execution::DocumentPlugin::started, &exec, [&] { hold.on(exec, 600); },
        Qt::DirectConnection);
    auto* session = rec.recordAddresses(
        scenar, {TimeVal::fromMsecs(1000), 0.5}, {y},
        Recording::AddressPlacement::Messages,
        fileOnly(Recording::RecordOptions::Start::FirstEvent));
    REQUIRE(session);
    Ended end;
    end.watch(session);
    Sender sender{dev.parameter(y)};
    REQUIRE(spin_until([&] { return hold.entered->load(); }, 5000));
    REQUIRE(spin_until([&] { return hold.released->load(); }, 5000));
    QObject::disconnect(held);
    INFO(turns.whileHeld << " turns while held");
    CHECK(turns.whileHeld > 20);

    spin(500);
    sender.stop();
    spin(100);
    rec.stopSession();
    REQUIRE(spin_until([&] { return end.finished; }));
    engine.execution().request_stop();
    spin(300);
    REQUIRE(end.files.size() == 1);
    const auto v = takeValues(end.files[0]);
    INFO(::Catch::Detail::stringify(v));
    REQUIRE(v.size() > 10);
    CHECK(noneMissing(v));
    CHECK(v.back() == sender.sent.load());
    CHECK(end.warnings.isEmpty());
  });
}

TEST_CASE(
    "Recording from the first value while stopped, the audio thread held once the "
    "recorders are linked, before their first tick: no value is missing",
    "[recording][values][fence][first-value][held-after-link]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto y = dev.add("y", 0);
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();

    auto* session = rec.recordAddresses(
        scenar, {TimeVal::fromMsecs(1000), 0.5}, {y},
        Recording::AddressPlacement::Messages,
        fileOnly(Recording::RecordOptions::Start::FirstEvent));
    REQUIRE(session);
    // Held by the commands that follow those that link the recorders, as those
    // of a large document do (this slot is connected after the session's)
    Hold hold;
    Turns turns{hold};
    auto held = QObject::connect(
        &exec, &Execution::DocumentPlugin::started, &exec, [&] { hold.on(exec, 600); },
        Qt::DirectConnection);
    Ended end;
    end.watch(session);
    Sender sender{dev.parameter(y)};
    REQUIRE(spin_until([&] { return hold.entered->load(); }, 5000));
    REQUIRE(spin_until([&] { return hold.released->load(); }, 5000));
    QObject::disconnect(held);
    INFO(turns.whileHeld << " turns while held");
    CHECK(turns.whileHeld > 20);

    spin(500);
    sender.stop();
    spin(100);
    rec.stopSession();
    REQUIRE(spin_until([&] { return end.finished; }));
    engine.execution().request_stop();
    spin(300);
    REQUIRE(end.files.size() == 1);
    const auto v = takeValues(end.files[0]);
    INFO(::Catch::Detail::stringify(v));
    REQUIRE(v.size() > 10);
    CHECK(noneMissing(v));
    CHECK(v.back() == sender.sent.load());
    CHECK(end.warnings.isEmpty());
  });
}

TEST_CASE(
    "When the audio engine does not link the recorders in time, the user is told, "
    "nothing is placed and nothing listens any more",
    "[recording][values][fence][timeout]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("x", 0);
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(300);
    const double buffer = bufferMs(exec);
    const auto listening = listenersOf(dev, x);
    const auto boxes = scenar.intervals.size();

    // The audio thread runs nothing for 2.5 s
    Hold hold;
    hold.on(exec, 2500);
    REQUIRE(spin_until([&] { return hold.entered->load(); }, 2000));
    Turns turns{hold};
    QElapsedTimer t;
    t.start();
    Recording::RecordOptions opt;
    opt.start = Recording::RecordOptions::Start::Now;
    auto* session = rec.recordAddresses(
        scenar, {TimeVal::fromMsecs(1000), 0.5}, {x},
        Recording::AddressPlacement::Messages, opt);
    const double took = msSince(t);
    REQUIRE(session);
    Ended end;
    end.watch(session);
    INFO("Record took " << took << " ms; a buffer is " << buffer << " ms");
    CHECK(took < buffer);
    dev.push(x, 1);
    dev.push(x, 2);

    // Given up a second and eight buffers after Record, while still held
    REQUIRE(spin_until([&] { return end.finished; }, 5000));
    const double gaveUp = msSince(t);
    INFO("given up after " << gaveUp << " ms");
    CHECK(hold.held());
    CHECK(gaveUp >= 1000.);
    CHECK(gaveUp < 1000. + 8. * buffer + 200.);
    CHECK(turns.whileHeld > 100);
    INFO(end.warnings.join('\n').toStdString());
    CHECK(mentions(end.warnings, QStringLiteral("did not answer")));
    CHECK(end.files.empty());
    CHECK(scenar.intervals.size() == boxes);
    CHECK(listenersOf(dev, x) == listening);
    REQUIRE(spin_until([&] { return !rec.session(); }, 1000));

    // Once it runs again: the recorders it links are unlinked after, nothing
    // is recorded or placed
    REQUIRE(spin_until([&] { return hold.released->load(); }, 5000));
    spin(300);
    dev.push(x, 3);
    spin(300);
    CHECK(listenersOf(dev, x) == listening);
    CHECK(scenar.intervals.size() == boxes);
    engine.execution().request_stop();
    spin(200);
  });
}

TEST_CASE(
    "Stopping or recording again while the recorders wait for the audio thread returns "
    "at once and ends cleanly",
    "[recording][values][fence][stop]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("x", 0);
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(300);
    const double buffer = bufferMs(exec);
    const auto listening = listenersOf(dev, x);

    // Stop
    {
      Hold hold;
      hold.on(exec, 600);
      REQUIRE(spin_until([&] { return hold.entered->load(); }, 2000));
      QElapsedTimer t;
      t.start();
      auto* session = rec.recordAddresses(
          scenar, {TimeVal::fromMsecs(1000), 0.5}, {x},
          Recording::AddressPlacement::Messages,
          fileOnly(Recording::RecordOptions::Start::Now));
      const double took = msSince(t);
      REQUIRE(session);
      Ended end;
      end.watch(session);
      dev.push(x, 1);
      spin(20);
      t.restart();
      rec.stopSession();
      const double stopTook = msSince(t);
      INFO("Record took " << took << " ms, stop " << stopTook << " ms");
      CHECK(took < buffer);
      CHECK(hold.held());
      CHECK(stopTook < buffer);
      REQUIRE(spin_until([&] { return end.finished; }, 5000));
      INFO(end.warnings.join('\n').toStdString());
      CHECK(!mentions(end.warnings, QStringLiteral("did not answer")));
      REQUIRE(spin_until([&] { return !rec.session(); }, 1000));
      REQUIRE(spin_until([&] { return hold.released->load(); }, 5000));
      spin(200);
      CHECK(listenersOf(dev, x) == listening);
    }

    // Record again: refused while one runs; the Record button stops it
    {
      Hold hold;
      hold.on(exec, 600);
      REQUIRE(spin_until([&] { return hold.entered->load(); }, 2000));
      auto* session = rec.recordAddresses(
          scenar, {TimeVal::fromMsecs(1000), 0.5}, {x},
          Recording::AddressPlacement::Messages,
          fileOnly(Recording::RecordOptions::Start::Now));
      REQUIRE(session);
      Ended end;
      end.watch(session);
      QElapsedTimer t;
      t.start();
      auto* again = rec.recordAddresses(
          scenar, {TimeVal::fromMsecs(1000), 0.5}, {x},
          Recording::AddressPlacement::Messages,
          fileOnly(Recording::RecordOptions::Start::Now));
      rec.recordSelection(doc->context());
      const double took = msSince(t);
      INFO("Record again took " << took << " ms");
      CHECK(!again);
      CHECK(hold.held());
      CHECK(took < buffer);
      REQUIRE(spin_until([&] { return end.finished; }, 5000));
      REQUIRE(spin_until([&] { return !rec.session(); }, 1000));
      REQUIRE(spin_until([&] { return hold.released->load(); }, 5000));
      spin(200);
      CHECK(listenersOf(dev, x) == listening);
    }

    // And once over, a recording records
    {
      auto* session = rec.recordAddresses(
          scenar, {TimeVal::fromMsecs(1000), 0.5}, {x},
          Recording::AddressPlacement::Messages,
          fileOnly(Recording::RecordOptions::Start::Now));
      REQUIRE(session);
      Ended end;
      end.watch(session);
      spin(100);
      dev.push(x, 5);
      spin(300);
      rec.stopSession();
      REQUIRE(spin_until([&] { return end.finished; }));
      REQUIRE(end.files.size() == 1);
      CHECK(takeValues(end.files[0]).back() == 5);
    }
    engine.execution().request_stop();
    spin(200);
  });
}

TEST_CASE(
    "A document closed while its recorders wait for the audio thread closes at once",
    "[recording][values][fence][close]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("x", 0);
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(300);
    const double buffer = bufferMs(exec);

    // Held for less than set_tick waits for it when playback stops; held
    // longer, see the cases below
    Hold hold;
    hold.on(exec, 300);
    REQUIRE(spin_until([&] { return hold.entered->load(); }, 2000));
    QElapsedTimer t;
    t.start();
    REQUIRE(rec.recordAddresses(
        scenar, {TimeVal::fromMsecs(1000), 0.5}, {x},
        Recording::AddressPlacement::Messages,
        fileOnly(Recording::RecordOptions::Start::Now)));
    const double took = msSince(t);
    dev.push(x, 1);
    spin(20);
    const bool heldAtClose = hold.held();
    t.restart();
    ctx.docManager.forceCloseDocument(ctx, *doc);
    const double closeTook = msSince(t);
    INFO("Record took " << took << " ms, close " << closeTook << " ms");
    CHECK(took < buffer);
    CHECK(heldAtClose);
    // The teardown waits for the held tick, not for the recorders
    CHECK(closeTook < 1000.);
    CHECK(!rec.session());
    spin(1500);
  });
}

namespace
{
//! Closes a playing document while its audio thread is held for `holdMs`,
//! with a recorder bound to an address that has received values: the graph
//! reads that parameter in the tick that is held. Returns the time the close
//! took; the document is gone once the audio thread has let go of it.
//! `meanwhile` runs after the close, while the thread is still held.
double closeWhileHeld(
    const score::GUIApplicationContext& ctx, int holdMs, bool& deferred,
    const std::function<void(score::Document&)>& meanwhile = {})
{
  auto* doc = score::test::new_document(ctx);
  REQUIRE(doc);
  auto& scenar = score::test::base_scenario(*doc);
  Addresses dev{ctx, *doc};
  const auto x = dev.add("x", 0);
  spin(100);
  auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
  auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
  auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
  engine.execution().request_play_global(true);
  REQUIRE(spin_until([&] { return exec.isPlaying(); }));
  spin(300);

  Hold hold;
  hold.on(exec, holdMs);
  REQUIRE(spin_until([&] { return hold.entered->load(); }, 2000));
  REQUIRE(rec.recordAddresses(
      scenar, {TimeVal::fromMsecs(1000), 0.5}, {x},
      Recording::AddressPlacement::Messages,
      fileOnly(Recording::RecordOptions::Start::Now)));
  dev.push(x, 1);
  dev.push(x, 2);
  spin(20);
  REQUIRE(hold.held());

  QPointer<score::Document> d = doc;
  QElapsedTimer t;
  t.start();
  ctx.docManager.forceCloseDocument(ctx, *doc);
  const double took = msSince(t);
  deferred = bool(d);
  if(meanwhile && d && hold.held())
    meanwhile(*d);
  // What was checked meanwhile is done: the thread comes back
  hold.release();
  CHECK(!rec.session());
  CHECK(!ossia::contains(ctx.docManager.documents(), d.data()));

  // The held tick goes on with the graph once released
  REQUIRE(spin_until([&] { return hold.released->load(); }, holdMs + 2000));
  CHECK(spin_until([&] { return !d; }, 2000));
  spin(300);
  return took;
}
}

TEST_CASE(
    "A document closed while the audio thread is held for longer than the stop "
    "waits for it is torn down once the thread has left the tick",
    "[recording][values][close][execution]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    constexpr int ms = 600;
    bool deferred{};
    const double took = closeWhileHeld(ctx, ms, deferred);
    INFO("held " << ms << " ms, close took " << took << " ms");
    // Waited for: the held tick ends within the bounded wait
    CHECK(!deferred);
    CHECK(took < ms + 1500.);
  });
}

TEST_CASE(
    "A document closed while the audio thread does not come back closes at once, "
    "and is torn down once it does",
    "[recording][values][close][execution]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    // Another document keeps the engine running: closing the last one stops
    // it, and a stopped engine keeps its last tick until it is reaped
    auto* other = score::test::new_document(ctx);
    REQUIRE(other);
    // Held until what the test checks while the close waits is done
    constexpr int hold = 60'000;
    bool deferred{};
    auto& execution = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    auto& otherExec = other->context().plugin<Execution::DocumentPlugin>();
    bool checkedMeanwhile{};
    const double took = closeWhileHeld(ctx, hold, deferred, [&](score::Document& closing) {
      checkedMeanwhile = true;
      // Gone from the application while it waits: the other one is current
      CHECK(ctx.documents.currentDocument() == other);
      CHECK(!ossia::contains(ctx.docManager.documents(), &closing));
      CHECK(closing.closing());

      // Nothing is played in the document that waits
      auto& closingExec = closing.context().plugin<Execution::DocumentPlugin>();
      auto& closingModel
          = score::IDocument::get<Scenario::ScenarioDocumentModel>(closing);
      execution.request_play_interval(closingModel.baseInterval(), {}, TimeVal::zero());
      spin(100);
      CHECK(!closingExec.isPlaying());
      CHECK(!execution.has_execution());

      // Nor through its local tree, from the network: /play would play the
      // current document, the other one
      auto& lt = closing.context().plugin<LocalTree::DocumentPlugin>();
      auto* play = ossia::net::find_node(lt.device().get_root_node(), "/play");
      REQUIRE(play);
      REQUIRE(play->get_parameter());
      play->get_parameter()->push_value(true);
      spin(200);
      CHECK(!otherExec.isPlaying());
      CHECK(!execution.has_execution());

      // The other document plays, and stops
      execution.request_play_global(true);
      CHECK(spin_until([&] { return otherExec.isPlaying(); }, 2000));
      CHECK(!closingExec.isPlaying());
      execution.request_stop();
      CHECK(spin_until([&] { return !otherExec.isPlaying(); }, 4000));
    });
    INFO("close took " << took << " ms");
    CHECK(checkedMeanwhile);
    CHECK(deferred);
    // Not waiting for the thread: what waits is what parks the engine on
    // another tick, a few buffers each time (the execution stopping, the audio
    // engine, its rebinding to the other document), and the execution, a second
    CHECK(took < 5000.);
    ctx.docManager.forceCloseDocument(ctx, *other);
  });
}

// The only document: its close stops the engine, which waits for the thread
// held past what it waits for, then joins it (the dummy engine's stop runs
// on this thread, so the hold is for a time, not until the test releases it).
// The engine is reaped once its thread is gone, and the document deleted.
TEST_CASE(
    "The only document, closed while the audio thread is held past the stop of "
    "the engine, is torn down once the thread has left",
    "[recording][values][close][execution]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    REQUIRE(ctx.docManager.documents().empty());
    bool deferred{};
    closeWhileHeld(ctx, 4000, deferred);
    CHECK(deferred);
    CHECK(ctx.docManager.documents().empty());
  });
}

TEST_CASE(
    "A document whose close waits for the audio thread is not restored after a "
    "restart",
    "[recording][values][close][execution][restore]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    // As above: another document keeps the engine running
    auto* other = score::test::new_document(ctx);
    REQUIRE(other);
    // The backups a restart would offer to restore
    const auto backups = [] { return score::DocumentBackups::restorableDocuments().size(); };
    const auto before = backups();
    REQUIRE(before >= 1);

    bool deferred{};
    bool checkedMeanwhile{};
    closeWhileHeld(ctx, 60'000, deferred, [&](score::Document&) {
      checkedMeanwhile = true;
      // Closed: score quitting now would leave nothing of it to restore, and
      // the other document is kept
      CHECK(backups() == before);
    });
    CHECK(checkedMeanwhile);
    CHECK(deferred);
    CHECK(backups() == before);
    ctx.docManager.forceCloseDocument(ctx, *other);
  });
}

TEST_CASE(
    "A document closed while it plays stops, and sends its devices nothing",
    "[execution][close][devices]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("x", 0);
    spin(100);
    CommandDispatcher<>{doc->context().commandStack}
        .submit<Scenario::Command::AddMessagesToState>(
            score::test::end_state(*doc),
            State::MessageList{{State::AddressAccessor{x}, 42}});

    // What the device gets: the values pushed to its parameter
    auto ends = std::make_shared<std::atomic_int>(0);
    dev.parameter(x).add_callback([ends](const ossia::value& v) {
      if(ossia::convert<float>(v) == 42.f)
        ends->fetch_add(1);
    });

    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    auto& execution = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    const auto play = [&] {
      execution.request_play_global(true);
      REQUIRE(spin_until([&] { return exec.isPlaying(); }));
      spin(300);
    };

    // Stopping sends the end state
    play();
    execution.request_stop();
    REQUIRE(spin_until([&] { return !exec.isPlaying(); }));
    spin(100);
    REQUIRE(ends->load() == 1);

    // Closing does not
    play();
    ctx.docManager.forceCloseDocument(ctx, *doc);
    spin(300);
    CHECK(ends->load() == 1);
  });
}

namespace
{
//! The queued calls delivered to an object
struct QueuedCalls final : QObject
{
  int count{};
  bool eventFilter(QObject*, QEvent* e) override
  {
    if(e->type() == QEvent::MetaCall)
      count++;
    return false;
  }
};
}

TEST_CASE(
    "Recording on play while stopped, addresses sent to faster than the event loop "
    "runs queue one call, and each take starts with the latest value of its address",
    "[recording][values][on-play][coalesce]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    std::vector<State::Address> addrs;
    constexpr int others = 100;
    addrs.push_back(dev.add("x", 0));
    for(int i = 0; i < others; i++)
      addrs.push_back(dev.add(QStringLiteral("o%1").arg(i), 0));
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();

    // The devices are listened to at once; the recorders wait for Play
    auto* session = rec.recordAddresses(
        scenar, {TimeVal::fromMsecs(1000), 0.5}, addrs,
        Recording::AddressPlacement::Messages,
        fileOnly(Recording::RecordOptions::Start::OnPlay));
    REQUIRE(session);
    Ended end;
    end.watch(session);
    spin(100);
    REQUIRE(!exec.isPlaying());
    QueuedCalls calls;
    session->installEventFilter(&calls);

    // A device's thread sending while the event loop runs
    {
      Sender sender{dev.parameter(addrs[0]), std::chrono::microseconds(20)};
      spin(300);
      sender.stop();
      INFO(sender.sent.load() << " values, " << calls.count << " calls");
      CHECK(sender.sent.load() > 100);
    }
    spin(50);

    // Faster than the event loop runs: none turns meanwhile
    calls.count = 0;
    constexpr int burst = 100'000;
    for(int i = 1; i <= burst; i++)
      dev.push(addrs[0], i);
    for(int k = 0; k < 20; k++)
      for(int i = 0; i < others; i++)
        dev.push(addrs[1 + i], 1000 * k + i);
    spin(200);
    INFO(calls.count << " calls for " << burst + 20 * others << " values");
    CHECK(calls.count >= 1);
    CHECK(calls.count <= 2);

    // Play: each take starts with the last value its address was sent
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(300);
    rec.stopSession();
    REQUIRE(spin_until([&] { return end.finished; }));
    engine.execution().request_stop();
    spin(300);
    session = nullptr;

    REQUIRE(end.files.size() == addrs.size());
    std::vector<int> firsts, expected;
    expected.push_back(burst);
    for(int i = 0; i < others; i++)
      expected.push_back(19'000 + i);
    for(const auto& f : end.files)
    {
      const auto v = takeValues(f);
      REQUIRE(!v.empty());
      firsts.push_back(v.front());
    }
    std::sort(firsts.begin(), firsts.end());
    std::sort(expected.begin(), expected.end());
    CHECK(firsts == expected);
    CHECK(end.warnings.isEmpty());
  });
}

TEST_CASE(
    "Recording stops listening while a device's thread sends to an address listened "
    "to before, and to another one of the device; the device keeps what listened "
    "before",
    "[recording][values][stop][listened]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("x", 0);
    const auto y = dev.add("y", 0);
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();

    // Both shown in the explorer: the session adds no callback to x, and y,
    // which it does not record, keeps calling the device's listeners
    auto* d = dev.plug.list().findDevice(dev.name);
    REQUIRE(d);
    d->setListening(x, true);
    d->setListening(y, true);
    const auto listeningX = listenersOf(dev, x);
    const auto listeningY = listenersOf(dev, y);
    REQUIRE(listeningX.callbacks == 1);
    REQUIRE(listeningX.requested);

    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(300);

    // The device's threads send all along: the session connects, stops
    // listening once its recorder is linked, ends and is deleted meanwhile
    {
      Sender sx{dev.parameter(x), std::chrono::microseconds(20)};
      Sender sy{dev.parameter(y), std::chrono::microseconds(20)};
      for(int i = 0; i < 8; i++)
      {
        auto* session = rec.recordAddresses(
            scenar, {TimeVal::fromMsecs(1000), 0.5}, {x},
            Recording::AddressPlacement::Messages,
            fileOnly(Recording::RecordOptions::Start::Now));
        REQUIRE(session);
        Ended end;
        end.watch(session);
        spin(100);
        rec.stopSession();
        REQUIRE(spin_until([&] { return end.finished; }));
        REQUIRE(spin_until([&] { return !rec.session(); }, 1000));
        REQUIRE(end.files.size() == 1);
        CHECK(!takeValues(end.files[0]).empty());
      }
      sx.stop();
      sy.stop();
    }
    spin(100);
    CHECK(listenersOf(dev, x) == listeningX);
    CHECK(listenersOf(dev, y) == listeningY);
    engine.execution().request_stop();
    spin(200);
  });
}

// The GUI thread, not the audio thread, is what was slow: a large document
// set up when playback starts. The recorders are linked on the first tick;
// the time spent before it is not the audio engine's.
TEST_CASE(
    "A slow start of the playback is not an audio engine that does not answer",
    "[recording][values][fence][timeout]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("x", 0);
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();

    // Before it: the first tick takes a little more than a turn of the event
    // loop to come to that link
    Hold hold;
    QObject context;
    QObject::connect(&exec, &Execution::DocumentPlugin::started, &context, [&] {
      hold.on(exec, 150);
    });
    auto* session = rec.recordAddresses(
        scenar, {TimeVal::fromMsecs(1000), 0.5}, {x},
        Recording::AddressPlacement::Messages,
        fileOnly(Recording::RecordOptions::Start::OnPlay));
    REQUIRE(session);
    Ended end;
    end.watch(session);
    spin(100);

    // After the session's own slot, which queued the link of the recorders
    QObject::connect(&exec, &Execution::DocumentPlugin::started, &context, [&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(2000));
    });
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    REQUIRE(spin_until([&] { return hold.released->load(); }, 5000));
    spin(300);
    INFO(end.warnings.join('\n').toStdString());
    CHECK(!end.finished);
    CHECK(end.warnings.isEmpty());
    if(!end.finished)
    {
      dev.push(x, 7);
      spin(200);
      rec.stopSession();
      REQUIRE(spin_until([&] { return end.finished; }));
    }
    engine.execution().request_stop();
    spin(200);
    REQUIRE(end.files.size() == 1);
    CHECK(ossia::contains(takeValues(end.files[0]), 7));
  });
}

// A value that came before the recorders were linked waits for a turn of the
// event loop. A session that ends before that turn, from a script or as the
// document closes, has it all the same.
TEST_CASE(
    "The value sent before the recorders are linked is kept when the session ends "
    "before the event loop turns",
    "[recording][values][fence][stop]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("x", 0);
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(300);

    // The audio thread links the recorders only after the value
    Hold hold;
    hold.on(exec, 100);
    while(!hold.entered->load())
      std::this_thread::yield();
    auto* session = rec.recordAddresses(
        scenar, {TimeVal::fromMsecs(1000), 0.5}, {x},
        Recording::AddressPlacement::Messages,
        fileOnly(Recording::RecordOptions::Start::Now));
    REQUIRE(session);
    Ended end;
    end.watch(session);
    dev.push(x, 7);
    REQUIRE(hold.held());
    // Linked, and recording, then stopped, without a turn of the event loop
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    // As the document closes
    session->stopNow();
    REQUIRE(end.finished);
    engine.execution().request_stop();
    spin(200);
    REQUIRE(end.files.size() == 1);
    const auto v = takeValues(end.files[0]);
    REQUIRE(!v.empty());
    CHECK(v.front() == 7);
  });
}

// "Listen during execution" off: playback stops all that listens as it starts,
// before the recorders are linked. The session's own addresses go on.
TEST_CASE(
    "Recording on play with listening turned off during execution keeps the value sent "
    "before the recorders are linked",
    "[recording][values][on-play][listening-off]")
{
  run_recording_test([](const score::GUIApplicationContext& ctx) {
    auto& settings = ctx.settings<Execution::Settings::Model>();
    const bool before = settings.getExecutionListening();
    settings.setExecutionListening(false);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Addresses dev{ctx, *doc};
    const auto x = dev.add("x", 0);
    spin(100);
    auto& rec = ctx.guiApplicationPlugin<Recording::ApplicationPlugin>();
    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = doc->context().plugin<Execution::DocumentPlugin>();
    auto* session = rec.recordAddresses(
        scenar, {TimeVal::fromMsecs(1000), 0.5}, {x},
        Recording::AddressPlacement::Messages,
        fileOnly(Recording::RecordOptions::Start::OnPlay));
    REQUIRE(session);
    Ended end;
    end.watch(session);
    QObject context;
    QObject::connect(&exec, &Execution::DocumentPlugin::started, &context, [&] {
      dev.push(x, 42);
    });
    engine.execution().request_play_global(true);
    REQUIRE(spin_until([&] { return exec.isPlaying(); }));
    spin(400);
    dev.push(x, 43);
    spin(100);
    rec.stopSession();
    CHECK(spin_until([&] { return end.finished; }));
    engine.execution().request_stop();
    spin(200);
    settings.setExecutionListening(before);
    REQUIRE(end.files.size() == 1);
    const auto values = takeValues(end.files[0]);
    REQUIRE(!values.empty());
    CHECK(values.front() == 42);
    CHECK(ossia::contains(values, 43));
    CHECK(!listenersOf(dev, x).requested);
  });
}
