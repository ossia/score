// The values a recording session records from addresses, through the
// engine (the dummy audio backend):
//  - the queues of the addresses recorded together share the memory set for
//    them in the settings, each keeping a minimum; what comes faster than the
//    writer drains is counted and said.

#include <State/Address.hpp>

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/DeviceInterface.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>

#include <Scenario/Process/ScenarioModel.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Recording/ApplicationPlugin.hpp>
#include <Recording/Engine/ValueRecorder.hpp>
#include <Recording/Session/RecordSession.hpp>
#include <Recording/Settings/RecordingSettings.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/document/Document.hpp>

#include <ossia/audio/audio_engine.hpp>
#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <catch2/catch_test_macros.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Recording.hpp>

#include "../unit/FakeDeviceProtocol.hpp"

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
