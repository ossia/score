// The sync endpoints of a document's devices, in the application: built from
// the device settings, nodes of their device, and a Timeline Sync process on
// the root interval making the execution follow a clock.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <Device/Protocol/DeviceInterface.hpp>

#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/TimeSignatureMap.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <LocalTree/LocalTreeDocumentPlugin.hpp>
#include <Sync/Clock.hpp>
#include <Sync/DocumentPlugin.hpp>
#include <Sync/ProjectSettings.hpp>
#include <Sync/EndpointFactory.hpp>
#include <Sync/HubAction.hpp>
#include <Sync/TimelineSync/Model.hpp>

#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>

#include <ossia/network/base/node.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <Library/LibrarySettings.hpp>

#include <QApplication>
#include <QLineEdit>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QElapsedTimer>

#include <atomic>

#include <catch2/catch_all.hpp>
#include <Device/Protocol/SyncSettings.hpp>
#include <Scenario/Commands/Interval/SetRigidity.hpp>
#include <Device/Protocol/ProtocolList.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/Widgets/DeviceEditDialog.hpp>
#include <QMenu>
#include <QCheckBox>
#include <QTabWidget>
#include <QToolBar>
#include <core/command/CommandStack.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/plugins/documentdelegate/plugin/DocumentPluginCreator.hpp>
#include <ossia/sync/frame_timecode_endpoint.hpp>
#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <ossia/sync/link_endpoint.hpp>
#include <ossia-config.hpp>
#include <ossia/audio/bridged_audio_parameter.hpp>
#include <QProcess>
#include <Explorer/Explorer/DeviceExplorerView.hpp>
#include <Explorer/Explorer/DeviceExplorerWidget.hpp>
#include <Inspector/InspectorWidgetList.hpp>
#include <QFormLayout>
#include <QLabel>
#include <QScrollArea>
#include <QVBoxLayout>
#include <thread>

namespace
{
using namespace std::literals;

struct fake_endpoint final : ossia::sync::endpoint
{
  void set(const ossia::sync::source_sample& s) { publish(s); }
  void command(const ossia::sync::message& m) { push_command({0x7F, m}); }
  std::vector<ossia::sync::message> sent;
  bool send_command(const ossia::sync::addressed_message& m) noexcept override
  {
    sent.push_back(m.msg);
    return true;
  }

  // Audio thread
  std::atomic<int> started{}, stopped{}, located{}, spans{};
  std::atomic<double> last{};
  void send(
      const ossia::sync::tick_info&, const ossia::sync::timeline_state&,
      const ossia::sync::timeline_state& after) noexcept override
  {
    spans++;
    last = after.seconds;
  }
  void transport(
      const ossia::sync::tick_info&, ossia::sync::transport_event ev,
      const ossia::sync::timeline_state& at) noexcept override
  {
    using ossia::sync::transport_event;
    (ev == transport_event::started   ? started
     : ev == transport_event::stopped ? stopped
                                      : located)++;
    last = at.seconds;
  }
};

std::shared_ptr<fake_endpoint> g_clock;
std::shared_ptr<fake_endpoint> g_commands;

const UuidKey<Device::ProtocolFactory> audioProtocol
    = UuidKey<Device::ProtocolFactory>::fromString("2835e6da-9b55-4029-9802-e1c817acbdc1"s);
const UuidKey<Device::ProtocolFactory> oscProtocol
    = UuidKey<Device::ProtocolFactory>::fromString("9a42de4b-f6eb-4bca-9564-01b975f601b9"s);

struct FakeClockFactory final : Sync::EndpointFactory
{
  SCORE_CONCRETE("0e5b7a61-1c2d-4e3f-8a9b-0c1d2e3f4a51")
public:
  QString kind() const override { return "fakeclock"; }
  QString prettyName() const override { return "Fake clock"; }
  QString shortName() const override { return "FC"; }
  bool isClock() const override { return true; }
  bool supports(const UuidKey<Device::ProtocolFactory>& p) const override
  {
    return p == audioProtocol || p == oscProtocol;
  }
  std::shared_ptr<ossia::sync::endpoint>
  make(Device::DeviceInterface&, const Device::SyncEndpointSettings&) const override
  {
    return g_clock = std::make_shared<fake_endpoint>();
  }
};

struct FakeCommandsFactory final : Sync::EndpointFactory
{
  SCORE_CONCRETE("1f6c8b72-2d3e-4f40-9bac-1d2e3f4a5b62")
public:
  QString kind() const override { return "fakecmd"; }
  QString prettyName() const override { return "Fake commands"; }
  bool isClock() const override { return false; }
  bool supports(const UuidKey<Device::ProtocolFactory>& p) const override
  {
    return p == audioProtocol || p == oscProtocol;
  }
  std::vector<Sync::Option> options() const override
  {
    return {{"device", "Device", Sync::Option::Int, "127", {}, {}, 0, 127}};
  }
  ossia::sync::command_families commands() const override
  {
    return {.transport = true, .cues = true};
  }
  std::shared_ptr<ossia::sync::endpoint>
  make(Device::DeviceInterface&, const Device::SyncEndpointSettings&) const override
  {
    return g_commands = std::make_shared<fake_endpoint>();
  }
};

void spin(int ms)
{
  QElapsedTimer t;
  t.start();
  do
    QApplication::processEvents(QEventLoop::AllEvents, 5);
  while(t.elapsed() < ms);
}

ossia::net::parameter_base* param(score::Document& doc, const std::string& path)
{
  auto& root = doc.context().plugin<LocalTree::DocumentPlugin>().device().get_root_node();
  if(auto n = ossia::net::find_node(root, path))
    return n->get_parameter();
  return nullptr;
}

//! A node of a device's own tree
ossia::net::parameter_base* devParam(Device::DeviceInterface& dev, const std::string& path)
{
  if(auto d = dev.getDevice())
    if(auto n = ossia::net::find_node(d->get_root_node(), path))
      return n->get_parameter();
  return nullptr;
}

void registerFakes(const score::GUIApplicationContext& ctx)
{
  auto& list = const_cast<Sync::EndpointFactoryList&>(
      ctx.interfaces<Sync::EndpointFactoryList>());
  if(!list.byKind("fakeclock"))
  {
    list.insert(std::make_unique<FakeClockFactory>());
    list.insert(std::make_unique<FakeCommandsFactory>());
  }
}

Device::DeviceInterface& withEndpoints(score::Document& doc)
{
  auto& sync = doc.context().plugin<Sync::DocumentPlugin>();
  auto dev = doc.context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice();
  REQUIRE(dev);
  auto s = dev->settings();
  s.sync = {{"fakeclock", true, false, {}}, {"fakecmd", true, true, {{"device", "5"}}}};
  dev->updateSettings(s);
  sync.rebuild(*dev);
  return *dev;
}
}

TEST_CASE("a document's sync endpoints are nodes of their device, routed nowhere", "[sync][integration]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    registerFakes(ctx);
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& sync = doc->context().plugin<Sync::DocumentPlugin>();
    auto& dev = withEndpoints(*doc);
    const QString name = dev.settings().name;

    auto clock = sync.endpoint(name, "fakeclock");
    REQUIRE(clock);
    REQUIRE(clock->ep == g_clock);
    REQUIRE(sync.endpoint(name, "fakecmd"));
    CHECK(Sync::DocumentPlugin::address(*clock) == State::Address{name, {"fakeclock"}});
    REQUIRE(devParam(dev, "/fakeclock"));
    REQUIRE(devParam(dev, "/fakecmd/cue/go"));
    REQUIRE(devParam(dev, "/fakecmd/play"));
    CHECK_FALSE(param(*doc, "/sync"));

    // Where the clock is
    ossia::sync::source_sample s;
    s.valid = true;
    s.running = false;
    s.rate = ossia::sync::frame_rate::fps_25;
    s.position = 12.3;
    s.host_ns = ossia::sync::host_now_ns();
    g_clock->set(s);
    sync.poll();
    CHECK(ossia::convert<float>(devParam(dev, "/fakeclock/position")->value())
          == Catch::Approx(12.3f));
    CHECK(ossia::convert<std::string>(devParam(dev, "/fakeclock")->value()) == "00:00:12:07");
    CHECK_FALSE(ossia::convert<bool>(devParam(dev, "/fakeclock/running")->value()));

    // A cue received sets its node, and nothing else: no trigger fires
    auto& root = doc->context().plugin<LocalTree::DocumentPlugin>().device().get_root_node();
    int fired = 0;
    auto& trig = ossia::net::find_or_create_node(root, "/triggers/17.5");
    trig.create_parameter(ossia::val_type::IMPULSE)->add_callback([&](const ossia::value&) {
      fired++;
    });
    using namespace ossia::sync;
    g_commands->command(msg::cue{msg::cue_action::go, cue_id{"17.5"}, cue_id{"2"}, {}, 0.});
    sync.poll();
    CHECK(fired == 0);
    const auto got = devParam(dev, "/fakecmd/cue/go")->value();
    CHECK(ossia::convert<std::string>(got.target<std::vector<ossia::value>>()->at(0)) == "17.5");
    CHECK(ossia::convert<std::string>(got.target<std::vector<ossia::value>>()->at(1)) == "2");
    CHECK(g_commands->sent.empty());

    // Written, sent, to the device its settings name
    devParam(dev, "/fakecmd/play")->push_value(ossia::impulse{});
    REQUIRE(g_commands->sent.size() == 1);
    CHECK(std::holds_alternative<msg::play>(g_commands->sent[0]));

    // Removing the endpoints from the settings removes their nodes
    auto settings = dev.settings();
    settings.sync.clear();
    dev.updateSettings(settings);
    sync.rebuild(dev);
    CHECK_FALSE(sync.endpoint(name, "fakeclock"));
    CHECK_FALSE(devParam(dev, "/fakeclock"));
    CHECK_FALSE(devParam(dev, "/fakecmd/play"));
  });
}

TEST_CASE("a Timeline Sync process makes the root interval follow a clock", "[sync][integration]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    registerFakes(ctx);
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    REQUIRE(ctx.guiApplicationPlugin<Audio::ApplicationPlugin>().audio);
    auto& dev = withEndpoints(*doc);

    auto& root
        = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc).baseInterval();
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto proc = m.createProcessInNewSlot(
        root, Metadata<ConcreteKey_k, Sync::TimelineSync::Model>::get(), "");
    m.commit();
    auto ts = qobject_cast<Sync::TimelineSync::Model*>(proc);
    REQUIRE(ts);
    ts->setEndpointAddress(
        State::Address{dev.settings().name, {"fakeclock"}});
    {
      Scenario::TimeSignatureMap sigs;
      sigs[TimeVal::zero()] = ossia::time_signature{4, 4};
      sigs[TimeVal::fromMsecs(4000.)] = ossia::time_signature{3, 4};
      root.setTimeSignatureMap(sigs);
      root.setHasTimeSignature(true);
    }
    doc->context().plugin<Sync::ProjectSettings::Model>().setStartTimecode("01:00:00:00");

    // The clock is past the root's nominal end, which has no max: it plays on
    REQUIRE(root.duration.defaultDuration() < TimeVal::fromMsecs(20000.));
    REQUIRE(root.duration.isMaxInfinite());

    const auto t0 = ossia::sync::host_now_ns();
    auto feed = [&] {
      ossia::sync::source_sample s;
      s.valid = true;
      s.running = true;
      s.host_ns = ossia::sync::host_now_ns();
      s.position = 20. + double(s.host_ns - t0) * 1e-9;
      g_clock->set(s);
    };
    feed();

    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    exec.request_play_global(true);
    QElapsedTimer t;
    t.start();
    while(t.elapsed() < 2000)
    {
      feed();
      QApplication::processEvents(QEventLoop::AllEvents, 5);
    }
    const double expected = 20. + double(ossia::sync::host_now_ns() - t0) * 1e-9;
    const double played = exec.execution_time().msec() / 1000.;
    CHECK(std::abs(played - expected) < 0.15);

    // What the clock button shows
    CHECK(doc->context().plugin<Sync::DocumentPlugin>().clockState()
          == ossia::sync::chase_state::locked);

    // score:/ says where the root interval is
    const double published
        = ossia::convert<float>(param(*doc, "/position")->value());
    CHECK(std::abs(published - expected) < 0.15);
    const auto smpte = ossia::convert<std::string>(param(*doc, "/smpte")->value());
    // From the project's start timecode
    CHECK(smpte.substr(0, 8) == "01:00:2" + std::to_string(int(expected) - 20).substr(0, 1));
    CHECK(ossia::convert<float>(param(*doc, "/speed")->value()) == Catch::Approx(1.).margin(0.06));
    // The tempo that plays: the score's, at the speed of the chase
    CHECK(
        ossia::convert<float>(param(*doc, "/tempo")->value())
        == Catch::Approx(120. * ossia::convert<float>(param(*doc, "/speed")->value()))
               .epsilon(0.001));
    // 4/4 for 4 s, then 3/4: two 2 s bars, then 1.5 s bars of 3 pulses
    const int bar = ossia::convert<int>(param(*doc, "/bar")->value());
    const int beat = ossia::convert<int>(param(*doc, "/beat")->value());
    const int sub = ossia::convert<int>(param(*doc, "/subdivision")->value());
    const double in3 = published - 4.;
    CHECK(bar == 2 + int(in3 / 1.5) + 1);
    CHECK(beat == int(std::fmod(in3, 1.5) / 0.5) + 1);
    CHECK(sub >= 1);
    CHECK(sub <= 4);

    // Stopped while the clock still runs: it stays stopped
    exec.request_stop();
    t.restart();
    while(t.elapsed() < 1000)
    {
      feed();
      QApplication::processEvents(QEventLoop::AllEvents, 5);
    }
    CHECK_FALSE(doc->context().plugin<Execution::DocumentPlugin>().isPlaying());
    CHECK(ossia::convert<float>(param(*doc, "/position")->value()) == 0.f);
    CHECK(ossia::convert<std::string>(param(*doc, "/smpte")->value()) == "01:00:00:00");
    CHECK(doc->context().plugin<Sync::DocumentPlugin>().clockState()
          == ossia::sync::chase_state::waiting);
    CHECK(ossia::convert<int>(param(*doc, "/bar")->value()) == 1);

    // The clock stops then starts again: armed, score plays again
    spin(300);
    t.restart();
    while(t.elapsed() < 1000)
    {
      feed();
      QApplication::processEvents(QEventLoop::AllEvents, 5);
    }
    CHECK(doc->context().plugin<Execution::DocumentPlugin>().isPlaying());
    exec.request_stop();
    spin(300);
  });
}

TEST_CASE("the device dialog's Sync section edits a device's endpoints", "[sync][integration]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& factories = ctx.interfaces<Device::SyncSettingsFactoryList>();
    REQUIRE(factories.size() >= 1);
    const auto midiIn
        = UuidKey<Device::ProtocolFactory>::fromString("f5e04ef0-16dd-4997-8f81-f5a04b8702bc"s);
    const auto serial
        = UuidKey<Device::ProtocolFactory>::fromString("50c48ef3-8e60-400e-9a51-2ab535ad87eb"s);

    Device::SyncSettingsWidget* none{};
    for(auto& f : factories)
      if((none = f.make(serial, nullptr)))
        break;
    CHECK_FALSE(none);

    Device::SyncSettingsWidget* w{};
    for(auto& f : factories)
      if((w = f.make(midiIn, nullptr)))
        break;
    REQUIRE(w);
    CHECK(w->settings().empty());

    const std::vector<Device::SyncEndpointSettings> in{
        {"mtc", true, false, {{"fps", "29.97df"}, {"offset", "3600"}}},
        {"msc", true, true, {{"device", "12"}, {"format", "16"}}}};
    w->setSettings(in);
    const auto out = w->settings();
    REQUIRE(out.size() == 2);
    CHECK(out[0].kind == "mtc");
    CHECK(out[0].options.value("fps") == "29.97df");
    // The offset is what an output sends at the start: an input has none
    CHECK_FALSE(out[0].options.contains("offset"));
    CHECK(out[1].kind == "msc");
    CHECK(out[1].options.value("device") == "12");
    CHECK(out[1].options.value("format") == "16");
    // A MIDI input receives, and never sends
    for(auto& o : out)
    {
      CHECK(o.receive);
      CHECK_FALSE(o.send);
    }

    // Every kind not ticked is left out, and loading again resets the others
    w->setSettings({{"midiclock", true, false, {}}});
    const auto clock = w->settings();
    REQUIRE(clock.size() == 1);
    CHECK(clock[0].kind == "midiclock");
    delete w;

    // A MIDI output sends
    const auto midiOut
        = UuidKey<Device::ProtocolFactory>::fromString("d5a4a701-d152-4b3b-be05-4d847b623451"s);
    for(auto& f : factories)
      if((w = f.make(midiOut, nullptr)))
        break;
    REQUIRE(w);
    w->setSettings({{"mtc", false, true, {{"offset", "3600"}}}});
    const auto sent = w->settings();
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].options.value("offset").toDouble() == 3600.);
    CHECK(sent[0].send);
    CHECK_FALSE(sent[0].receive);
    delete w;
  });
}

#if defined(SCORE_TEST_WITH_PROTOCOLS)
#include <Device/Protocol/ProtocolList.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/Widgets/DeviceEditDialog.hpp>

#include <Protocols/Artnet/ArtnetSpecificSettings.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <QComboBox>
#include <QRadioButton>
#include <QTabBar>
#include <QTabWidget>

namespace
{
const auto artnetProtocol
    = UuidKey<Device::ProtocolFactory>::fromString("1c199b75-8052-4d5b-9f85-1b2b0d7e26a9"s);

Device::DeviceSettings artnetSettings(
    const Device::ProtocolFactory& f, const QString& name,
    Protocols::ArtnetSpecificSettings::Transport transport, bool sends)
{
  auto s = f.defaultSettings();
  s.name = name;
  auto a = s.deviceSpecificSettings.value<Protocols::ArtnetSpecificSettings>();
  a.transport = transport;
  a.mode = sends ? Protocols::ArtnetSpecificSettings::Source
                 : Protocols::ArtnetSpecificSettings::Sink;
  a.host = "127.0.0.1";
  s.deviceSpecificSettings = QVariant::fromValue(a);
  return s;
}
}

TEST_CASE("an Art-Net device carries sync only on Art-Net, in the way it is set", "[sync][integration]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    using A = Protocols::ArtnetSpecificSettings;
    auto& protocols = ctx.interfaces<Device::ProtocolFactoryList>();
    auto f = protocols.get(artnetProtocol);
    REQUIRE(f);

    auto dirs = f->syncDirections(artnetSettings(*f, "a", A::ArtNetV2, true));
    CHECK_FALSE(dirs.receive);
    CHECK(dirs.send);
    dirs = f->syncDirections(artnetSettings(*f, "a", A::ArtNetV2, false));
    CHECK(dirs.receive);
    CHECK_FALSE(dirs.send);
    for(auto t : {A::E131, A::DMXUSBPRO, A::DMXUSBPRO_Mk2, A::OpenDMX_USB})
      for(bool sends : {true, false})
      {
        dirs = f->syncDirections(artnetSettings(*f, "a", t, sends));
        CHECK_FALSE(dirs.receive);
        CHECK_FALSE(dirs.send);
      }

    // The Sync rows follow
    Device::SyncSettingsWidget* w{};
    for(auto& sf : ctx.interfaces<Device::SyncSettingsFactoryList>())
      if((w = sf.make(artnetProtocol, nullptr)))
        break;
    REQUIRE(w);
    CHECK(w->shownRows() == 2);
    w->setSettings({{"artnet-timecode", true, true, {{"offset", "10"}}}});
    w->setDirections({.receive = true, .send = false});
    auto out = w->settings();
    REQUIRE(out.size() == 1);
    CHECK(out[0].receive);
    CHECK_FALSE(out[0].send);
    CHECK_FALSE(out[0].options.contains("offset"));
    w->setDirections({.receive = false, .send = false});
    CHECK(w->shownRows() == 0);
    CHECK(w->settings().empty());
    // Ticked rows come back as they were when the device can carry them again
    w->setDirections({.receive = false, .send = true});
    out = w->settings();
    REQUIRE(out.size() == 1);
    CHECK(out[0].send);
    CHECK(out[0].options.value("offset").toDouble() == 10.);
    delete w;

    // What runs is what the device can do: none on sACN
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& devplug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    CommandDispatcher<> disp{doc->context().commandStack};
    auto artnet = artnetSettings(*f, "dmxa", A::ArtNetV2, true);
    artnet.sync = {{"artnet-timecode", true, true, {}}};
    disp.submit(new Explorer::Command::LoadDevice{devplug, Device::Node{artnet, nullptr}});
    auto sacn = artnetSettings(*f, "dmxs", A::E131, true);
    sacn.sync = {{"artnet-timecode", true, true, {}}};
    disp.submit(new Explorer::Command::LoadDevice{devplug, Device::Node{sacn, nullptr}});
    spin(200);
    REQUIRE(devplug.list().findDevice("dmxa"));
    REQUIRE(devplug.list().findDevice("dmxs"));
    auto& sync = doc->context().plugin<Sync::DocumentPlugin>();
    auto ep = sync.endpoint("dmxa", "timecode");
    REQUIRE(ep);
    CHECK(ep->settings.send);
    CHECK_FALSE(ep->settings.receive);
    CHECK_FALSE(sync.endpoint("dmxs", "timecode"));
  });
}

#include <Protocols/OSC/OSCSpecificSettings.hpp>

#include <ossia/network/context.hpp>
#include <ossia/network/base/parameter_data.hpp>
#include <ossia/network/base/protocol.hpp>
#include <ossia/protocols/osc/osc_factory.hpp>

TEST_CASE("an OSC device takes QLab's commands and sends them", "[sync][integration][osc]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    // The library's QLab namespace
    QTemporaryDir library;
    REQUIRE(library.isValid());
    const QString osc_dir = library.filePath("packages/default/Sync/OSC");
    REQUIRE(QDir{}.mkpath(osc_dir));
    REQUIRE(QFile::copy(SCORE_TEST_OSC_ROOT "/qlab.json", osc_dir + "/qlab.json"));
    auto& lib = ctx.settings<Library::Settings::Model>();
    const auto old_root = lib.getRootPath();
    lib.setRootPath(library.path());
    struct restore_root
    {
      Library::Settings::Model& lib;
      QString root;
      ~restore_root() { lib.setRootPath(root); }
    } restore{lib, old_root};

    auto& protocols = ctx.interfaces<Device::ProtocolFactoryList>();
    auto f = protocols.get(
        UuidKey<Device::ProtocolFactory>::fromString("9a42de4b-f6eb-4bca-9564-01b975f601b9"s));
    REQUIRE(f);
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& devplug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();

    using conf = ossia::net::osc_protocol_configuration;
    const ossia::net::udp_configuration udp{
        {.local = ossia::net::inbound_socket_configuration{.bind = "127.0.0.1", .port = 39781},
         .remote = ossia::net::outbound_socket_configuration{.host = "127.0.0.1", .port = 39782}}};
    auto settings = f->defaultSettings();
    settings.name = "qlab";
    auto osc = settings.deviceSpecificSettings.value<Protocols::OSCSpecificSettings>();
    osc.configuration = {.mode = conf::MIRROR, .version = conf::OSC1_1, .transport = udp};
    settings.deviceSpecificSettings = QVariant::fromValue(osc);
    settings.sync = {{"osc", true, true, {{"namespace", "qlab"}}}};
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Explorer::Command::LoadDevice{devplug, Device::Node{settings, nullptr}});
    spin(200);
    auto dev = devplug.list().findDevice("qlab");
    REQUIRE(dev);
    REQUIRE(dev->connected());

    auto& sync = doc->context().plugin<Sync::DocumentPlugin>();
    auto e = sync.endpoint("qlab", "commands");
    REQUIRE(e);
    REQUIRE(e->ep);
    REQUIRE(devParam(*dev, "/commands/cue/go"));
    // In the device explorer's tree too
    {
      spin(100);
      const Device::Node* devnode{};
      for(auto& n : devplug.rootNode())
        if(n.get<Device::DeviceSettings>().name == "qlab")
          devnode = &n;
      REQUIRE(devnode);
      QStringList children;
      for(auto& c : *devnode)
        children.push_back(c.displayName());
      INFO(children.join(",").toStdString());
      CHECK(children.contains("commands"));
    }

    // A controller on the other side, speaking QLab
    auto net = std::make_shared<ossia::net::network_context>();
    ossia::net::generic_device peer{
        ossia::net::make_osc_protocol(
            net, {.mode = conf::MIRROR,
                  .version = conf::OSC1_1,
                  .transport = ossia::net::udp_configuration{
                      {.local = ossia::net::inbound_socket_configuration{
                           .bind = "127.0.0.1", .port = 39782},
                       .remote = ossia::net::outbound_socket_configuration{
                           .host = "127.0.0.1", .port = 39781}}}}),
        "peer"};
    std::vector<std::string> heard;
    auto on_peer = [&](const std::string& a, const ossia::value&) { heard.push_back(a); };
    peer.on_unhandled_message.connect<decltype(on_peer)>(on_peer);

    peer.get_protocol().push_raw({"/cue/7/start", ossia::impulse{}});
    net->context.run_for(std::chrono::milliseconds(50));
    QElapsedTimer t;
    t.start();
    auto received = devParam(*dev, "/commands/cue/go");
    REQUIRE(received);
    auto cue = [&] {
      const auto v = received->value();
      auto l = v.target<std::vector<ossia::value>>();
      return l && !l->empty() ? ossia::convert<std::string>(l->front()) : std::string{};
    };
    while(cue().empty() && t.elapsed() < 2000)
      spin(20);
    CHECK(cue() == "7");

    // And score fires a QLab cue
    devParam(*dev, "/commands/cue/go")->push_value(std::string{"12"});
    t.restart();
    while(heard.empty() && t.elapsed() < 2000)
    {
      net->context.restart();
      net->context.run_for(std::chrono::milliseconds(20));
    }
    REQUIRE(heard.size() >= 1);
    CHECK(heard[0] == "/cue/12/start");

    // When the device goes, nothing uses it any more before it is destroyed
    bool released = false;
    QObject::connect(dev, &Device::DeviceInterface::deviceChanged, [&](auto old, auto) {
      if(old)
        released = sync.releasing() == 0 && sync.endpoint("qlab", "commands")
                   && !sync.endpoint("qlab", "commands")->ep;
    });
    dev->disconnect();
    CHECK(released);
  });
}

TEST_CASE("the device dialog shows the sync sections under the device's settings", "[sync][integration]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& model = Explorer::deviceExplorerFromContext(doc->context());
    auto& protocols = ctx.interfaces<Device::ProtocolFactoryList>();
    auto syncOf = [](QWidget& dialog) { return dialog.findChild<QWidget*>("syncSettings"); };
    auto shown = [](QWidget* w) { return w && w->isVisibleTo(w->window()); };

    {
      // A serial port carries no sync: no sections
      auto serial = protocols.get(
          UuidKey<Device::ProtocolFactory>::fromString("50c48ef3-8e60-400e-9a51-2ab535ad87eb"s));
      REQUIRE(serial);
      Explorer::DeviceEditDialog dialog{model, protocols, Explorer::DeviceEditDialog::Editing, nullptr};
      dialog.setSettings(serial->defaultSettings());
      CHECK_FALSE(syncOf(dialog));
      CHECK_FALSE(dialog.findChild<QTabWidget*>());
    }

    auto f = protocols.get(artnetProtocol);
    REQUIRE(f);
    Explorer::DeviceEditDialog dialog{model, protocols, Explorer::DeviceEditDialog::Editing, nullptr};
    auto s = artnetSettings(*f, "dmx", Protocols::ArtnetSpecificSettings::ArtNetV2, true);
    s.sync = {{"artnet-timecode", false, true, {}}};
    dialog.setSettings(s);
    dialog.show();
    QApplication::processEvents();
    CHECK_FALSE(dialog.findChild<QTabWidget*>());
    auto sync = syncOf(dialog);
    REQUIRE(sync);
    CHECK(shown(sync));
    REQUIRE(dialog.getSettings().sync.size() == 1);
    // A ticked section shows its options, an unticked one does not
    QCheckBox* timecode{};
    for(auto c : sync->findChildren<QCheckBox*>())
      if(c->text() == "Art-Net TimeCode")
        timecode = c;
    REQUIRE(timecode);
    CHECK(timecode->isChecked());
    auto options = sync->findChildren<QComboBox*>();
    REQUIRE(!options.empty());
    CHECK(shown(options.front()));
    timecode->setChecked(false);
    QApplication::processEvents();
    CHECK_FALSE(shown(options.front()));
    timecode->setChecked(true);
    QApplication::processEvents();

    // Switched to sACN: no sections, nothing saved
    auto transport = dialog.findChild<QComboBox*>("transport");
    REQUIRE(transport);
    transport->setCurrentIndex(1);
    QApplication::processEvents();
    CHECK_FALSE(shown(sync));
    CHECK(dialog.getSettings().sync.empty());

    // Back to Art-Net, receiving: the section is back, and receives
    transport->setCurrentIndex(0);
    QRadioButton* receive{};
    for(auto r : dialog.findChildren<QRadioButton*>())
      if(r->text() == "Receive DMX")
        receive = r;
    REQUIRE(receive);
    receive->setChecked(true);
    QApplication::processEvents();
    CHECK(shown(sync));
    const auto rows = dialog.getSettings().sync;
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].receive);
    CHECK_FALSE(rows[0].send);
  });
}
#endif

TEST_CASE("a rigid root interval stops past its end even when its clock runs on", "[sync][integration]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    registerFakes(ctx);
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dev = withEndpoints(*doc);
    auto& root
        = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc).baseInterval();
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto proc = m.createProcessInNewSlot(
        root, Metadata<ConcreteKey_k, Sync::TimelineSync::Model>::get(), "");
    m.submit(new Scenario::Command::SetRigidity{root, true});
    m.commit();
    REQUIRE_FALSE(root.duration.isMaxInfinite());
    const double end = root.duration.maxDuration().msec() / 1000.;
    REQUIRE(end < 20.);
    auto ts = qobject_cast<Sync::TimelineSync::Model*>(proc);
    REQUIRE(ts);
    ts->setEndpointAddress(
        State::Address{dev.settings().name, {"fakeclock"}});

    // From 2 s before the end
    const auto t0 = ossia::sync::host_now_ns();
    auto feed = [&] {
      ossia::sync::source_sample s;
      s.valid = true;
      s.running = true;
      s.host_ns = ossia::sync::host_now_ns();
      s.position = end - 2. + double(s.host_ns - t0) * 1e-9;
      g_clock->set(s);
    };
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    feed();
    exec.request_play_global(true);
    QElapsedTimer t;
    t.start();
    bool played = false;
    while(t.elapsed() < 1000)
    {
      feed();
      played |= plug.isPlaying();
      QApplication::processEvents(QEventLoop::AllEvents, 5);
    }
    CHECK(played);
    CHECK(exec.execution_time().msec() / 1000. > end - 1.5);
    while(t.elapsed() < 4000)
    {
      feed();
      QApplication::processEvents(QEventLoop::AllEvents, 5);
    }
    CHECK_FALSE(plug.isPlaying());
    exec.request_stop();
    spin(300);
  });
}

// Writes the device dialog of a MIDI input, as the user sees it, to
// $SCORE_SYNC_SCREENSHOT_DIR.
TEST_CASE("screenshot of the device dialog's Sync section", "[.tour]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    const QString dir = qEnvironmentVariable("SCORE_SYNC_SCREENSHOT_DIR", QDir::tempPath());
    auto& model = Explorer::deviceExplorerFromContext(doc->context());
    auto& protocols = ctx.interfaces<Device::ProtocolFactoryList>();
    const auto midiIn
        = UuidKey<Device::ProtocolFactory>::fromString("f5e04ef0-16dd-4997-8f81-f5a04b8702bc"s);
    auto f = protocols.get(midiIn);
    REQUIRE(f);

    auto shootSettings = [&](const QString& name, const Device::DeviceSettings& s) {
      Explorer::DeviceEditDialog dialog{model, protocols, Explorer::DeviceEditDialog::Editing, nullptr};
      dialog.setSettings(s);
      dialog.resize(dialog.sizeHint().expandedTo(QSize{900, 600}));
      dialog.show();
      for(int i = 0; i < 20; i++)
        QApplication::processEvents();
      CHECK(dialog.grab().save(dir + "/" + name + ".png"));
      if(auto tabs = dialog.findChild<QTabWidget*>())
      {
        tabs->setCurrentIndex(1);
        for(int i = 0; i < 20; i++)
          QApplication::processEvents();
        CHECK(dialog.grab().save(dir + "/" + name + "-tab.png"));
      }
    };
    auto shoot = [&](const QString& name, std::vector<Device::SyncEndpointSettings> sync) {
      auto s = f->defaultSettings();
      s.name = "midi";
      s.sync = std::move(sync);
      shootSettings(name, s);
    };
    // The clock button and its menu, following a clock
    registerFakes(ctx);
    withEndpoints(*doc);
    const auto sources = Sync::clockSources(doc->context());
    REQUIRE(!sources.empty());
    Sync::setClock(doc->context(), &sources[0]);
    {
      QToolBar bar;
      auto button = new Sync::ClockButton{&bar};
      bar.addWidget(button);
      bar.show();
      button->refresh();
      for(int i = 0; i < 20; i++)
        QApplication::processEvents();
      CHECK(bar.grab().save(dir + "/clock-button.png"));
      button->menu()->popup(button->mapToGlobal(QPoint{0, button->height()}));
      for(int i = 0; i < 20; i++)
        QApplication::processEvents();
      CHECK(button->menu()->grab().save(dir + "/clock-menu.png"));
      button->menu()->hide();
    }
    {
      Sync::ProjectSettings::View view;
      view.setFrameRate("29.97df");
      view.setStartTimecode("01:00:00:00");
      auto w = static_cast<score::ProjectSettingsView&>(view).getWidget();
      w->resize(500, 200);
      w->show();
      for(int i = 0; i < 20; i++)
        QApplication::processEvents();
      CHECK(w->grab().save(dir + "/project-sync.png"));
    }
    shoot("sync-empty", {});
    shoot("sync-set", {{"mtc", true, false, {{"fps", "29.97df"}, {"offset", "3600"}}},
                       {"msc", true, true, {{"device", "12"}, {"format", "16"}}}});
    if(auto out = protocols.get(UuidKey<Device::ProtocolFactory>::fromString(
           "d5a4a701-d152-4b3b-be05-4d847b623451"s)))
    {
      auto s = out->defaultSettings();
      s.name = "midiout";
      s.sync = {{"mtc", false, true, {{"fps", "25"}, {"offset", "3600"}}}};
      shootSettings("sync-midi-out", s);
    }
    if(auto osc = protocols.get(UuidKey<Device::ProtocolFactory>::fromString(
           "9a42de4b-f6eb-4bca-9564-01b975f601b9"s)))
    {
      auto s = osc->defaultSettings();
      s.name = "qlab";
      s.sync = {{"osc", true, true, {{"namespace", "qlab"}}},
                {"osc-position", true, true, {{"prefix", "/show"}, {"rate", "30"}}}};
      shootSettings("sync-osc", s);
    }
#if defined(SCORE_TEST_WITH_PROTOCOLS)
    if(auto a = protocols.get(artnetProtocol))
    {
      auto s = artnetSettings(*a, "dmx", Protocols::ArtnetSpecificSettings::ArtNetV2, true);
      s.sync = {{"artnet-timecode", false, true, {}}};
      shootSettings("sync-artnet", s);
    }
#endif
  });
}

TEST_CASE("the Clock menu edits the root interval's Follow process", "[sync][integration]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    registerFakes(ctx);
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dctx = doc->context();
    auto& dev = withEndpoints(*doc);
    auto& root = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc).baseInterval();
    const auto processes = root.processes.size();

    // The clocks that receive; the command endpoint is not one
    const auto sources = Sync::clockSources(dctx);
    REQUIRE(sources.size() == 1);
    CHECK(sources[0].label == dev.settings().name + " FC");
    CHECK(sources[0].address
          == State::Address{dev.settings().name, {"fakeclock"}});
    CHECK_FALSE(Sync::rootClock(dctx));

    // The show starts at 01:00:00:00
    auto& project = dctx.plugin<Sync::ProjectSettings::Model>();
    project.setStartTimecode("01:00:00:00");
    CHECK(project.startOffset() == 3600.);

    Sync::setClock(dctx, &sources[0]);
    auto ts = Sync::rootClock(dctx);
    REQUIRE(ts);
    CHECK(root.processes.size() == processes + 1);
    CHECK(ts->endpointAddress() == sources[0].address);
    CHECK(ts->role() == Sync::TimelineSync::Role::Follow);
    CHECK(ts->followOptions().offset == -3600.);

    // Another clock edits the same process
    Sync::ClockSource other{"other", State::Address{"x", {"mtc"}}};
    Sync::setClock(dctx, &other);
    CHECK(Sync::rootClock(dctx) == ts);
    CHECK(ts->endpointAddress() == other.address);
    CHECK(root.processes.size() == processes + 1);

    // Internal removes it; each step is one undo
    Sync::setClock(dctx, nullptr);
    CHECK_FALSE(Sync::rootClock(dctx));
    CHECK(root.processes.size() == processes);

    auto& stack = doc->commandStack();
    stack.undo();
    REQUIRE(Sync::rootClock(dctx));
    CHECK(Sync::rootClock(dctx)->endpointAddress() == other.address);
    stack.undo();
    REQUIRE(Sync::rootClock(dctx));
    CHECK(Sync::rootClock(dctx)->endpointAddress() == sources[0].address);
    stack.undo();
    CHECK_FALSE(Sync::rootClock(dctx));
    CHECK(root.processes.size() == processes);
    stack.redo();
    REQUIRE(Sync::rootClock(dctx));
    CHECK(Sync::rootClock(dctx)->followOptions().offset == -3600.);

    project.setFrameRate("30");
    CHECK(dctx.plugin<Sync::DocumentPlugin>().frameRate() == ossia::sync::frame_rate::fps_30);

    // Saved with the document, loaded as the document loads it
    auto& factories = ctx.interfaces<score::DocumentPluginFactoryList>();
    auto& mctx = const_cast<score::DocumentContext&>(dctx);
    auto check = [](score::DocumentPlugin* p) {
      auto loaded = dynamic_cast<Sync::ProjectSettings::Model*>(p);
      REQUIRE(loaded);
      CHECK(loaded->getFrameRate() == "30");
      CHECK(loaded->getStartTimecode() == "01:00:00:00");
      delete loaded;
    };
    {
      const auto bytes = DataStreamReader::marshall(project);
      DataStream::Deserializer d{bytes};
      check(deserialize_interface(factories, d, mctx, nullptr));
    }
    {
      JSONReader r;
      r.readFrom(project);
      const auto json = readJson(r.toByteArray());
      JSONObject::Deserializer d{json};
      check(deserialize_interface(factories, d, mctx, nullptr));
    }
  });
}

namespace
{
QStringList g_warnings;
void captureWarnings(QtMsgType t, const QMessageLogContext&, const QString& msg)
{
  if(t == QtWarningMsg)
    g_warnings.push_back(msg);
}
}

TEST_CASE("losing the clock is in the messages, not more than once every 2 s", "[sync][integration]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    registerFakes(ctx);
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    withEndpoints(*doc);
    const auto sources = Sync::clockSources(doc->context());
    REQUIRE(!sources.empty());
    Sync::setClock(doc->context(), &sources[0]);
    auto ts = Sync::rootClock(doc->context());
    REQUIRE(ts);

    auto& sync = doc->context().plugin<Sync::DocumentPlugin>();
    auto status = std::make_shared<ossia::sync::binding_status>();
    sync.setBindingStatus(ts->id(), status);
    auto prev = qInstallMessageHandler(captureWarnings);
    g_warnings.clear();
    auto lose = [&] {
      status->state = ossia::sync::chase_state::locked;
      spin(250);
      status->state = ossia::sync::chase_state::freewheel;
      spin(250);
    };
    lose();
    REQUIRE(g_warnings.size() == 1);
    CHECK(g_warnings[0].contains(sources[0].address.toString()));
    // Again at once: not logged again
    lose();
    CHECK(g_warnings.size() == 1);
    // A stop is not a loss
    status->state = ossia::sync::chase_state::locked;
    spin(2100);
    status->state = ossia::sync::chase_state::stopped;
    spin(250);
    CHECK(g_warnings.size() == 1);
    qInstallMessageHandler(prev);
    sync.setBindingStatus(ts->id(), nullptr);
  });
}

TEST_CASE("the device explorer shows the clock and the devices that send", "[sync][integration]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    registerFakes(ctx);
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dev = withEndpoints(*doc);
    spin(300);
    CHECK(dev.syncIndicators().sends);
    CHECK_FALSE(dev.syncIndicators().clock);

    const auto sources = Sync::clockSources(doc->context());
    REQUIRE(!sources.empty());
    Sync::setClock(doc->context(), &sources[0]);
    spin(300);
    CHECK(dev.syncIndicators().clock);
    Sync::setClock(doc->context(), nullptr);
    spin(300);
    CHECK_FALSE(dev.syncIndicators().clock);

    // As a device of the explorer, with an icon
    auto fact = ctx.interfaces<Device::ProtocolFactoryList>().get(
        UuidKey<Device::ProtocolFactory>::fromString("8f2b6c4d-1a3e-4f5b-9c7d-0e1f2a3b4c5d"s));
    if(!fact)
      return;
    auto& devplug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto settings = fact->defaultSettings();
    settings.sync = {{"link", true, true, {}}};
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Explorer::Command::LoadDevice{devplug, Device::Node{settings, nullptr}});
    spin(300);
    auto link = devplug.list().findDevice("link");
    REQUIRE(link);
    auto& explorer = devplug.explorer();
    auto row = [&]() -> QModelIndex {
      for(auto& n : explorer.rootNode())
        if(n.is<Device::DeviceSettings>() && n.get<Device::DeviceSettings>().name == "link")
          return explorer.modelIndexFromNode(n, 0);
      return {};
    };
    REQUIRE(row().isValid());
    CHECK(link->syncIndicators().sends);
    CHECK_FALSE(explorer.data(row(), Qt::DecorationRole).isNull());

    // Without sync: no icon
    auto plain = link->settings();
    plain.sync.clear();
    link->updateSettings(plain);
    doc->context().plugin<Sync::DocumentPlugin>().rebuild(*link);
    spin(300);
    CHECK_FALSE(link->syncIndicators().sends);
    CHECK(explorer.data(row(), Qt::DecorationRole).isNull());
  });
}

TEST_CASE("an endpoint sends the timeline only where a Lead or Peer process binds it", "[sync][integration]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    registerFakes(ctx);
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dev = withEndpoints(*doc);
    auto out = g_commands;
    REQUIRE(out);
    spin(200);

    // Nothing binds it: it sends nothing
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    exec.request_play_global(true);
    spin(700);
    exec.request_stop();
    spin(300);
    CHECK(out->started.load() == 0);
    CHECK(out->spans.load() == 0);

    // A Lead process binds it: the root interval's time goes to it
    auto& root = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc).baseInterval();
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto proc = m.createProcessInNewSlot(
        root, Metadata<ConcreteKey_k, Sync::TimelineSync::Model>::get(), "");
    m.commit();
    auto ts = qobject_cast<Sync::TimelineSync::Model*>(proc);
    REQUIRE(ts);
    ts->roleControl->setValue(int(Sync::TimelineSync::Role::Lead));
    ts->setEndpointAddress(State::Address{dev.settings().name, {"fakecmd"}});
    spin(200);
    exec.request_play_global(true);
    spin(1000);
    CHECK(out->started.load() == 1);
    CHECK(out->spans.load() > 10);
    CHECK(out->last.load() > 0.5);
    CHECK(out->last.load() < 1.5);
    exec.request_stop();
    spin(300);
    CHECK(out->stopped.load() == 1);

    // Follow does not send
    ts->roleControl->setValue(int(Sync::TimelineSync::Role::Follow));
    spin(200);
    const int spans = out->spans.load();
    exec.request_play_global(true);
    spin(500);
    exec.request_stop();
    spin(300);
    CHECK(out->spans.load() == spans);
  });
}

TEST_CASE("the LTC add-on gives the audio device an LTC endpoint", "[sync][integration][ltc]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& factories = ctx.interfaces<Sync::EndpointFactoryList>();
    auto ltc = factories.byKind("ltc");
    if(!ltc)
      SKIP("score-addon-ltc is not built");
    CHECK(ltc->supports(audioProtocol));
    CHECK(ltc->isClock());

    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& sync = doc->context().plugin<Sync::DocumentPlugin>();
    auto dev = doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice();
    REQUIRE(dev);
    auto s = dev->settings();
    s.sync = {{"ltc", true, true, {{"in", "1"}, {"out", "2"}, {"fps", "25"}}}};
    dev->updateSettings(s);
    sync.rebuild(*dev);

    auto e = sync.endpoint(dev->settings().name, "ltc");
    REQUIRE(e);
    REQUIRE(e->ep);
    CHECK(e->ep->uses_audio());
    CHECK(e->slot >= 0);
    CHECK(devParam(*dev, "/ltc/position"));
    CHECK(devParam(*dev, "/ltc"));

    // It is a clock the root can follow
    bool listed = false;
    for(auto& src : Sync::clockSources(doc->context()))
      listed |= src.label == dev->settings().name + " LTC";
    CHECK(listed);

    // Control vinyl, on the same device: a clock it only receives
    auto dvs = factories.byKind("dvs");
    REQUIRE(dvs);
    CHECK(dvs->supports(audioProtocol));
    CHECK(dvs->isClock());
    CHECK_FALSE(dvs->canSend(audioProtocol));
    s.sync = {{"dvs", true, false, {{"in", "1"}, {"vinyl", "serato_2a"}}}};
    dev->updateSettings(s);
    sync.rebuild(*dev);
    auto d = sync.endpoint(dev->settings().name, "dvs");
    REQUIRE(d);
    REQUIRE(d->ep);
    CHECK(d->ep->uses_audio());
    CHECK(devParam(*dev, "/dvs/position"));
  });
}

TEST_CASE("a Direct Video input with AJA gives the timecode of its frames", "[sync][integration][video]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto tc = ctx.interfaces<Sync::EndpointFactoryList>().byKind("video-timecode");
    if(!tc)
      SKIP("score-addon-videoio is not built");
    auto& protocols = ctx.interfaces<Device::ProtocolFactoryList>();
    const auto inKey
        = UuidKey<Device::ProtocolFactory>::fromString("b3f0a91c-7d24-4e6b-8a3f-1c5e9d2074af"s);
    const auto outKey
        = UuidKey<Device::ProtocolFactory>::fromString("d7e1c4a2-3b56-4f08-9c1d-6a8e2f0b71d4"s);
    auto in = protocols.get(inKey);
    auto out = protocols.get(outKey);
    REQUIRE(in);
    REQUIRE(out);
    CHECK(tc->isClock());
    CHECK(tc->canReceive(inKey));
    CHECK_FALSE(tc->canSend(inKey));
    CHECK(tc->canSend(outKey));
    // AJA by default: an input receives, an output sends
    CHECK(in->syncDirections(in->defaultSettings()).receive);
    CHECK_FALSE(in->syncDirections(in->defaultSettings()).send);
    CHECK(out->syncDirections(out->defaultSettings()).send);

    // The device's own endpoint, made without a card
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& devplug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto settings = in->defaultSettings();
    settings.name = "sdi";
    std::unique_ptr<Device::DeviceInterface> dev{
        in->makeDevice(settings, devplug, doc->context())};
    REQUIRE(dev);
    const Device::SyncEndpointSettings row{"video-timecode", true, false, {}};
    auto ep = tc->make(*dev, row);
    REQUIRE(ep);
    CHECK(tc->make(*dev, row) == ep);
    auto frames = std::dynamic_pointer_cast<ossia::sync::frame_timecode_endpoint>(ep);
    REQUIRE(frames);
    using namespace ossia::sync;
    frames->received({10, 0, 0, 1, 0, frame_rate::fps_25}, host_now_ns());
    CHECK(ep->source().valid);

    auto osettings = out->defaultSettings();
    osettings.name = "sdi_out";
    std::unique_ptr<Device::DeviceInterface> odev{
        out->makeDevice(osettings, devplug, doc->context())};
    REQUIRE(odev);
    auto oep = std::dynamic_pointer_cast<frame_timecode_endpoint>(
        tc->make(*odev, {"video-timecode", false, true, {{"offset", "3600"}}}));
    REQUIRE(oep);
    timeline_state tl;
    tl.running = true;
    tl.seconds = 1.;
    oep->transport({host_now_ns(), 512, 48000.}, transport_event::started, tl);
    auto label = oep->label_at(host_now_ns(), frame_rate::fps_25);
    REQUIRE(label);
    CHECK(label->hours == 1);
  });
}

TEST_CASE("the JACK transport row is there only with the JACK driver", "[sync][integration]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto jack = ctx.interfaces<Sync::EndpointFactoryList>().byKind("jack");
    REQUIRE(jack);
    // The root follows it in client mode by itself: not a clock to choose
    CHECK_FALSE(jack->isClock());
    CHECK_FALSE(jack->supports(audioProtocol));
  });
}

TEST_CASE("the NDI add-on gives its devices a timecode endpoint", "[sync][integration][ndi]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto ndi = ctx.interfaces<Sync::EndpointFactoryList>().byKind("ndi-timecode");
    if(!ndi)
      SKIP("score-addon-ndi is not built, or there is no NDI runtime");
    const auto input
        = UuidKey<Device::ProtocolFactory>::fromString("ae78b7c6-6400-483e-b45b-fd6ff87ec700"s);
    const auto output
        = UuidKey<Device::ProtocolFactory>::fromString("07651c13-83de-48b8-a450-abe2891051e8"s);
    CHECK(ndi->isClock());
    CHECK(ndi->canReceive(input));
    CHECK_FALSE(ndi->canSend(input));
    CHECK(ndi->canSend(output));
    CHECK_FALSE(ndi->canReceive(output));
    CHECK_FALSE(ndi->supports(audioProtocol));

    // Video inputs receive, video outputs send: LTC on an output has no input
    auto& protocols = ctx.interfaces<Device::ProtocolFactoryList>();
    auto in = protocols.get(input);
    auto out = protocols.get(output);
    REQUIRE(in);
    REQUIRE(out);
    CHECK(in->syncDirections(in->defaultSettings()).receive);
    CHECK_FALSE(in->syncDirections(in->defaultSettings()).send);
    CHECK(out->syncDirections(out->defaultSettings()).send);
    CHECK_FALSE(out->syncDirections(out->defaultSettings()).receive);
    if(auto ltc = ctx.interfaces<Sync::EndpointFactoryList>().byKind("ltc"))
    {
      CHECK(ltc->supports(output));
      Device::SyncSettingsWidget* w{};
      for(auto& f : ctx.interfaces<Device::SyncSettingsFactoryList>())
        if((w = f.make(output, nullptr)))
          break;
      REQUIRE(w);
      w->setDirections(out->syncDirections(out->defaultSettings()));
      w->setSettings({{"ltc", true, true, {{"in", "2"}, {"out", "3"}}}});
      const auto saved = w->settings();
      delete w;
      bool found = false;
      for(auto& e : saved)
        if(e.kind == "ltc")
        {
          found = true;
          CHECK(e.send);
          CHECK_FALSE(e.receive);
          CHECK(e.options.value("out") == "3");
          CHECK_FALSE(e.options.contains("in"));
        }
      CHECK(found);
    }
  });
}

TEST_CASE("a scheduled start holds the execution still until its time", "[sync][integration]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    registerFakes(ctx);
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dev = withEndpoints(*doc);
    auto out = g_commands;
    {
      auto& root = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc).baseInterval();
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto ts = qobject_cast<Sync::TimelineSync::Model*>(m.createProcessInNewSlot(
          root, Metadata<ConcreteKey_k, Sync::TimelineSync::Model>::get(), ""));
      m.commit();
      REQUIRE(ts);
      ts->roleControl->setValue(int(Sync::TimelineSync::Role::Lead));
      ts->setEndpointAddress(State::Address{dev.settings().name, {"fakecmd"}});
    }
    spin(200);

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    const auto start = ossia::sync::host_now_ns() + int64_t(700'000'000);
    plug.scheduleStart(start);
    exec.request_play_global(true);

    // Before: not moving, and nothing told it started
    spin(300);
    CHECK(exec.execution_time().msec() == 0.);
    CHECK(out->started.load() == 0);

    // After: as far as it has been since the start
    while(ossia::sync::host_now_ns() < start + int64_t(800'000'000))
      QApplication::processEvents(QEventLoop::AllEvents, 5);
    const double played = exec.execution_time().msec() / 1000.;
    const double expected = double(ossia::sync::host_now_ns() - start) * 1e-9;
    CHECK(std::abs(played - expected) < 0.1);
    CHECK(out->started.load() == 1);

    exec.request_stop();
    spin(300);
  });
}

#if defined(OSSIA_ENABLE_LINK)
#include <Sync/Link/LinkDevice.hpp>
#endif

TEST_CASE("audio that crosses a bridge has status nodes", "[sync][integration][link]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto fact = ctx.interfaces<Device::ProtocolFactoryList>().get(
        UuidKey<Device::ProtocolFactory>::fromString("8f2b6c4d-1a3e-4f5b-9c7d-0e1f2a3b4c5d"s));
    if(!fact)
      SKIP("built without Ableton Link");
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& devplug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto settings = fact->defaultSettings();
    auto s = settings.deviceSpecificSettings.value<Sync::Link::Settings>();
    s.audio = true;
    s.sends = 1;
    settings.deviceSpecificSettings = QVariant::fromValue(s);
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Explorer::Command::LoadDevice{devplug, Device::Node{settings, nullptr}});
    spin(600);
    auto dev = devplug.list().findDevice("link");
    REQUIRE(dev);
    auto& root = dev->getDevice()->get_root_node();
    for(auto n : {"/audio/send/1/status/latency", "/audio/send/1/status/drift",
                  "/audio/send/1/status/underruns", "/audio/send/1/status/overruns"})
    {
      INFO(n);
      auto node = ossia::net::find_node(root, n);
      REQUIRE(node);
      REQUIRE(node->get_parameter());
      CHECK(node->get_parameter()->get_access() == ossia::access_mode::GET);
    }
    // Only where a bridge is
    CHECK_FALSE(ossia::net::find_node(root, "/tempo/status"));
  });
}

TEST_CASE("an Ableton Link device keeps its beat delay", "[sync][integration][link]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto fact = ctx.interfaces<Device::ProtocolFactoryList>().get(
        UuidKey<Device::ProtocolFactory>::fromString("8f2b6c4d-1a3e-4f5b-9c7d-0e1f2a3b4c5d"s));
    if(!fact)
      SKIP("built without Ableton Link");
    auto settings = fact->defaultSettings();
    auto s = settings.deviceSpecificSettings.value<Sync::Link::Settings>();
    s.audio = true;
    s.beatDelayMs = 80.;
    settings.deviceSpecificSettings = QVariant::fromValue(s);

    std::unique_ptr<Device::ProtocolSettingsWidget> w{fact->makeSettingsWidget()};
    w->setSettings(settings);
    CHECK(w->getSettings().deviceSpecificSettings.value<Sync::Link::Settings>().beatDelayMs == 80.);

    {
      const QByteArray bytes = DataStreamReader::marshall(settings);
      Device::DeviceSettings r;
      DataStream::Deserializer d{bytes};
      d.writeTo(r);
      CHECK(r.deviceSpecificSettings.value<Sync::Link::Settings>().beatDelayMs == 80.);
    }
    {
      JSONReader reader;
      reader.readFrom(settings);
      const auto json = readJson(reader.toByteArray());
      Device::DeviceSettings r;
      JSONObject::Deserializer d{json};
      d.writeTo(r);
      CHECK(r.deviceSpecificSettings.value<Sync::Link::Settings>().beatDelayMs == 80.);
    }
  });
}

TEST_CASE("an Ableton Link device: its session, and a clock that starts on Link's beat", "[sync][integration][link]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& protocols = ctx.interfaces<Device::ProtocolFactoryList>();
    const auto key
        = UuidKey<Device::ProtocolFactory>::fromString("8f2b6c4d-1a3e-4f5b-9c7d-0e1f2a3b4c5d"s);
    auto fact = protocols.get(key);
    if(!fact)
      SKIP("built without Ableton Link");

    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& devplug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto settings = fact->defaultSettings();
    REQUIRE(settings.sync.size() == 1);
    CHECK(settings.sync[0].kind == "link");
    settings.sync[0].send = true;
    auto s = settings.deviceSpecificSettings.value<Sync::Link::Settings>();
    s.startStopSync = true;
    settings.deviceSpecificSettings = QVariant::fromValue(s);
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Explorer::Command::LoadDevice{devplug, Device::Node{settings, nullptr}});
    spin(200);

    auto dev = devplug.list().findDevice("link");
    REQUIRE(dev);
    REQUIRE(dev->connected());
    auto& root = dev->getDevice()->get_root_node();
    // Its clock is already its own nodes: no second copy below /link
    CHECK_FALSE(ossia::net::find_node(root, "/link"));
    for(auto n : {"/tempo", "/playing", "/quantum", "/beat", "/phase", "/peers"})
      CHECK(ossia::net::find_node(root, n));

    // The session, through its nodes
    auto session = ossia::sync::link_session::instance();
    session->set_playing(false);
    ossia::net::find_node(root, "/tempo")->get_parameter()->push_value(111.f);
    spin(200);
    CHECK(session->tempo() == Catch::Approx(111.));

    // Link is a clock the root can follow
    auto& sync = doc->context().plugin<Sync::DocumentPlugin>();
    REQUIRE(sync.endpoint("link", "link"));
    const auto sources = Sync::clockSources(doc->context());
    const Sync::ClockSource* link = nullptr;
    for(auto& src : sources)
      if(src.label == "link Link")
        link = &src;
    REQUIRE(link);
    Sync::setClock(doc->context(), link);
    REQUIRE(Sync::rootClock(doc->context()));

    // A peer starts the session in 600 ms: score starts then, not before
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    const auto start = ossia::sync::host_now_ns() + int64_t(600'000'000);
    session->set_playing(true, start);
    spin(300);
    CHECK(plug.isPlaying());
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    CHECK(exec.execution_time().msec() == 0.);
    while(ossia::sync::host_now_ns() < start + int64_t(700'000'000))
      QApplication::processEvents(QEventLoop::AllEvents, 5);
    CHECK(exec.execution_time().msec() > 300.);

    // A peer stops the session: score stops
    session->set_playing(false);
    spin(300);
    CHECK_FALSE(plug.isPlaying());

    // Sending to Link instead of following it: a peer's start starts score too
    Sync::setClock(doc->context(), nullptr);
    const auto targets = Sync::clockTargets(doc->context());
    REQUIRE(targets.size() == 1);
    Sync::setSending(doc->context(), targets[0], true);
    exec.request_stop();
    spin(300);
    REQUIRE_FALSE(plug.isPlaying());
    session->set_playing(true);
    spin(300);
    CHECK(plug.isPlaying());
    session->set_playing(false);
    spin(300);
    CHECK_FALSE(plug.isPlaying());
    exec.request_stop();
    spin(300);

    // Without start/stop sync, the session always runs: it starts nothing
    session->set_start_stop_sync(false);
    Sync::setSending(doc->context(), targets[0], false);
    Sync::setClock(doc->context(), link);
    spin(500);
    CHECK_FALSE(plug.isPlaying());
  });
}

TEST_CASE("LTC goes out on a bridged device's audio, and lets go of it", "[sync][integration][ltc]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    if(!ctx.interfaces<Sync::EndpointFactoryList>().byKind("ltc"))
      SKIP("score-addon-ltc is not built");
    auto& protocols = ctx.interfaces<Device::ProtocolFactoryList>();
    auto fact = protocols.get(
        UuidKey<Device::ProtocolFactory>::fromString("8f2b6c4d-1a3e-4f5b-9c7d-0e1f2a3b4c5d"s));
    if(!fact)
      SKIP("built without Ableton Link");
    auto ltc = ctx.interfaces<Sync::EndpointFactoryList>().byKind("ltc");
    CHECK(ltc->supports(fact->concreteKey()));

    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& devplug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto settings = fact->defaultSettings();
    auto s = settings.deviceSpecificSettings.value<Sync::Link::Settings>();
    s.audio = true;
    s.sends = 1;
    settings.deviceSpecificSettings = QVariant::fromValue(s);
    settings.sync = {{"ltc", false, true, {{"out", "2"}, {"fps", "25"}}}};
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Explorer::Command::LoadDevice{devplug, Device::Node{settings, nullptr}});
    spin(200);
    auto dev = devplug.list().findDevice("link");
    REQUIRE(dev);
    auto& sync = doc->context().plugin<Sync::DocumentPlugin>();
    auto e = sync.endpoint("link", "ltc");
    REQUIRE(e);
    REQUIRE(e->ep);
    CHECK(e->settings.send);

    auto node = ossia::net::find_node(dev->getDevice()->get_root_node(), "/audio/send/1");
    REQUIRE(node);
    auto send = dynamic_cast<ossia::bridged_audio_output_parameter*>(node->get_parameter());
    REQUIRE(send);
    auto bridge = send->shared_bridge();
    CHECK(bridge->tap() == dynamic_cast<ossia::audio_tap*>(e->ep.get()));

    // A channel the device does not have: nothing runs
    auto none = dev->settings();
    none.sync = {{"ltc", false, true, {{"out", "3"}, {"fps", "25"}}}};
    dev->updateSettings(none);
    sync.rebuild(*dev);
    CHECK(bridge->tap() == nullptr);
    auto after = sync.endpoint("link", "ltc");
    REQUIRE(after);
    CHECK_FALSE(after->ep);
  });
}

TEST_CASE("an Ableton Link device sends and receives Link Audio", "[sync][integration][link]")
{
#if !defined(SCORE_TEST_LINK_PEER) || !defined(OSSIA_ENABLE_LINK)
  SKIP("built without Ableton Link");
#else
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& protocols = ctx.interfaces<Device::ProtocolFactoryList>();
    auto fact = protocols.get(
        UuidKey<Device::ProtocolFactory>::fromString("8f2b6c4d-1a3e-4f5b-9c7d-0e1f2a3b4c5d"s));
    REQUIRE(fact);
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& devplug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto settings = fact->defaultSettings();
    auto s = settings.deviceSpecificSettings.value<Sync::Link::Settings>();
    s.audio = true;
    s.sends = 2;
    settings.deviceSpecificSettings = QVariant::fromValue(s);
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Explorer::Command::LoadDevice{devplug, Device::Node{settings, nullptr}});
    spin(200);
    auto dev = devplug.list().findDevice("link");
    REQUIRE(dev);
    auto& root = dev->getDevice()->get_root_node();
    CHECK(ossia::net::find_node(root, "/audio/send/1"));
    CHECK(ossia::net::find_node(root, "/audio/send/2"));
    CHECK_FALSE(ossia::net::find_node(root, "/audio/send/3"));

    // Another peer announces a channel: it appears, and its audio comes in
    const QString name = QStringLiteral("score-peer-%1").arg(QCoreApplication::applicationPid());
    QProcess peer;
    peer.start(SCORE_TEST_LINK_PEER, {"--send", name, "8"});
    REQUIRE(peer.waitForStarted());

    ossia::net::node_base* recv{};
    bool seen = false;
    QElapsedTimer t;
    t.start();
    while(!recv && t.elapsed() < 8000)
    {
      QApplication::processEvents(QEventLoop::AllEvents, 20);
      for(auto& c : ossia::sync::link_session::instance()->channels())
        seen |= c.name == name.toStdString();
      if(auto r = ossia::net::find_node(root, "/audio/recv"))
        for(auto& p : r->children())
          if(auto c = p->find_child(name.toStdString()))
            recv = c;
    }
    if(!seen)
    {
      peer.kill();
      peer.waitForFinished();
      SKIP("the peers did not find each other");
    }
    REQUIRE(recv);
    auto param = dynamic_cast<ossia::bridged_audio_input_parameter*>(recv->get_parameter());
    REQUIRE(param);
    auto& bridge = param->bridge();
    t.restart();
    while(bridge.readable_frames() == 0 && t.elapsed() < 10000)
      QApplication::processEvents(QEventLoop::AllEvents, 20);
    CHECK(bridge.readable_frames() > 0);

    // When it goes away, so does its node
    peer.kill();
    peer.waitForFinished();
    t.restart();
    bool gone = false;
    while(!gone && t.elapsed() < 8000)
    {
      QApplication::processEvents(QEventLoop::AllEvents, 20);
      gone = true;
      if(auto r = ossia::net::find_node(root, "/audio/recv"))
        for(auto& p : r->children())
          if(p->find_child(name.toStdString()))
            gone = false;
    }
    CHECK(gone);
  });
#endif
}

TEST_CASE("screenshot tour of the sync features", "[.tour]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    registerFakes(ctx);
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dctx = doc->context();
    const QString dir = qEnvironmentVariable("SCORE_SYNC_SCREENSHOT_DIR", QDir::tempPath());
    QDir{}.mkpath(dir + "/frames");
    auto& model = Explorer::deviceExplorerFromContext(dctx);
    auto& protocols = ctx.interfaces<Device::ProtocolFactoryList>();
    auto key = [](const char* k) {
      return UuidKey<Device::ProtocolFactory>::fromString(std::string{k});
    };
    auto settle = [](int n = 20) {
      for(int i = 0; i < n; i++)
        QApplication::processEvents();
    };
    auto save = [&](QWidget& w, const QString& name) {
      CHECK(w.grab().save(dir + "/" + name + ".png"));
    };
    int frameNo = 0;
    auto frame = [&](QWidget& w, const QString& name, int repeat = 1) {
      const auto img = w.grab();
      for(int i = 0; i < repeat; i++)
        img.save(dir + QString("/frames/%1-%2.png").arg(name).arg(frameNo++, 4, 10, QChar('0')));
    };

    auto dialog = [&](const QString& name, Device::DeviceSettings s, QSize size = {900, 560}) {
      Explorer::DeviceEditDialog d{model, protocols, Explorer::DeviceEditDialog::Editing, nullptr};
      d.setSettings(s);
      d.resize(d.sizeHint().expandedTo(size));
      d.show();
      settle();
      save(d, name + "-device");
      if(auto tabs = d.findChild<QTabWidget*>(); tabs && tabs->isTabVisible(1))
      {
        tabs->setCurrentIndex(1);
        settle();
        save(d, name + "-sync");
      }
    };
    auto withSync = [&](const char* k, const QString& name,
                        std::vector<Device::SyncEndpointSettings> sync) {
      auto f = protocols.get(key(k));
      if(!f)
      {
        WARN("no protocol " << name.toStdString());
        return;
      }
      auto s = f->defaultSettings();
      s.name = name;
      s.sync = std::move(sync);
      dialog(name, s);
    };

    withSync("f5e04ef0-16dd-4997-8f81-f5a04b8702bc", "midi-in",
             {{"mtc", true, false, {{"fps", "29.97df"}}},
              {"mmc", true, false, {{"device", "127"}}},
              {"msc", true, false, {{"device", "12"}, {"format", "16"}}}});
    withSync("d5a4a701-d152-4b3b-be05-4d847b623451", "midi-out",
             {{"mtc", false, true, {{"fps", "25"}, {"offset", "3600"}}},
              {"midiclock", false, true, {}}});
    withSync("9a42de4b-f6eb-4bca-9564-01b975f601b9", "osc",
             {{"osc", true, true, {{"namespace", "qlab"}}},
              {"osc-position", false, true, {{"prefix", "/show"}, {"rate", "30"}}}});
    withSync("2835e6da-9b55-4029-9802-e1c817acbdc1", "audio",
             {{"ltc", true, true, {{"in", "1"}, {"out", "2"}, {"fps", "25"}}},
              {"dvs", true, false, {{"in", "3"}, {"vinyl", "serato_2a"}}}});
    withSync("4f3b6a3e-6c1d-4a7e-9b0f-2d6a8c1e5f37", "second-card",
             {{"ltc", false, true, {{"out", "1"}, {"fps", "25"}}}});
    withSync("2c644357-16a4-4c25-9e27-8e5c4a9a647d", "gstreamer",
             {{"ltc", true, false, {{"in", "1"}, {"fps", "25"}}}});
    withSync("8b3e4f2a-1d5c-4e7b-a9f3-6c2d8e4b1a7f", "libav", {});
    withSync("ae78b7c6-6400-483e-b45b-fd6ff87ec700", "ndi-in",
             {{"ndi-timecode", true, false, {}}});
    withSync("07651c13-83de-48b8-a450-abe2891051e8", "ndi-out",
             {{"ndi-timecode", false, true, {{"offset", "3600"}}},
              {"ltc", false, true, {{"out", "2"}, {"fps", "25"}}}});
    withSync("b3f0a91c-7d24-4e6b-8a3f-1c5e9d2074af", "video-in",
             {{"video-timecode", true, false, {}}});
    withSync("d7e1c4a2-3b56-4f08-9c1d-6a8e2f0b71d4", "video-out",
             {{"video-timecode", false, true, {{"offset", "3600"}}}});
#if defined(OSSIA_ENABLE_LINK)
    if(auto f = protocols.get(key("8f2b6c4d-1a3e-4f5b-9c7d-0e1f2a3b4c5d")))
    {
      auto s = f->defaultSettings();
      auto l = s.deviceSpecificSettings.value<Sync::Link::Settings>();
      l.audio = true;
      l.sends = 2;
      l.beatDelayMs = 40.;
      l.startStopSync = true;
      s.deviceSpecificSettings = QVariant::fromValue(l);
      s.sync = {{"link", true, true, {}}, {"ltc", false, true, {{"out", "2"}, {"fps", "25"}}}};
      dialog("link", s);
    }
#endif

#if defined(SCORE_TEST_WITH_PROTOCOLS)
    if(auto a = protocols.get(artnetProtocol))
    {
      auto s = artnetSettings(*a, "dmx", Protocols::ArtnetSpecificSettings::ArtNetV2, true);
      s.sync = {{"artnet-timecode", false, true, {{"offset", "3600"}}},
                {"artnet-trigger", false, true, {}}};
      dialog("artnet", s);

      // The Sync tab follows the Device tab
      Explorer::DeviceEditDialog d{model, protocols, Explorer::DeviceEditDialog::Editing, nullptr};
      d.setSettings(s);
      d.resize(QSize{900, 560});
      d.show();
      settle();
      auto tabs = d.findChild<QTabWidget*>();
      auto transport = d.findChild<QComboBox*>("transport");
      QRadioButton* receive{};
      QRadioButton* send{};
      for(auto r : d.findChildren<QRadioButton*>())
      {
        if(r->text() == "Receive DMX")
          receive = r;
        if(r->text() == "Send DMX")
          send = r;
      }
      if(tabs && transport && receive)
      {
        frameNo = 0;
        frame(d, "artnet-tabs", 12);
        tabs->setCurrentIndex(1);
        settle();
        frame(d, "artnet-tabs", 12);
        tabs->setCurrentIndex(0);
        transport->setCurrentIndex(1);
        settle();
        frame(d, "artnet-tabs", 12);
        transport->setCurrentIndex(0);
        receive->setChecked(true);
        settle();
        frame(d, "artnet-tabs", 12);
        tabs->setCurrentIndex(1);
        settle();
        frame(d, "artnet-tabs", 16);
        if(send)
          send->setChecked(true);
        settle();
        frame(d, "artnet-tabs", 16);
      }
    }
#endif

    // Clocks to choose from
    auto& devplug = dctx.plugin<Explorer::DeviceDocumentPlugin>();
    auto& sync = dctx.plugin<Sync::DocumentPlugin>();
    auto audio = devplug.list().audioDevice();
    REQUIRE(audio);
    {
      auto s = audio->settings();
      s.sync = {{"fakeclock", true, false, {}},
                {"ltc", true, true, {{"in", "1"}, {"out", "2"}, {"fps", "25"}}}};
      audio->updateSettings(s);
      sync.rebuild(*audio);
    }
    CommandDispatcher<> disp{dctx.commandStack};
#if defined(OSSIA_ENABLE_LINK)
    if(auto f = protocols.get(key("8f2b6c4d-1a3e-4f5b-9c7d-0e1f2a3b4c5d")))
    {
      auto s = f->defaultSettings();
      auto l = s.deviceSpecificSettings.value<Sync::Link::Settings>();
      l.audio = true;
      l.sends = 1;
      s.deviceSpecificSettings = QVariant::fromValue(l);
      disp.submit(new Explorer::Command::LoadDevice{devplug, Device::Node{s, nullptr}});
    }
#endif
    spin(600);

    const auto sources = Sync::clockSources(dctx);
    REQUIRE(!sources.empty());
    const Sync::ClockSource* fake{};
    for(auto& src : sources)
      if(src.label.endsWith(" FC"))
        fake = &src;
    REQUIRE(fake);

    QWidget clockPanel;
    auto lay = new QVBoxLayout{&clockPanel};
    auto bar = new QToolBar;
    auto button = new Sync::ClockButton{bar};
    bar->addWidget(button);
    lay->addWidget(bar);
    auto form = new QFormLayout;
    lay->addLayout(form);
    std::vector<std::pair<QLabel*, std::string>> readouts;
    for(auto n : {"/position", "/smpte", "/bar", "/beat", "/tempo", "/speed"})
    {
      auto l = new QLabel;
      l->setMinimumWidth(160);
      form->addRow(QString("score:") + n, l);
      readouts.push_back({l, n});
    }
    auto refreshReadouts = [&] {
      for(auto& [l, n] : readouts)
        if(auto p = param(*doc, n))
          l->setText(QString::fromStdString(ossia::value_to_pretty_string(p->value())));
    };
    clockPanel.resize(380, 260);
    clockPanel.show();
    button->refresh();
    settle();
    save(clockPanel, "clock-internal");
    button->menu()->popup(button->mapToGlobal(QPoint{0, button->height()}));
    settle();
    save(*button->menu(), "clock-menu");
    button->menu()->hide();

    Sync::setClock(dctx, fake);
    dctx.plugin<Sync::ProjectSettings::Model>().setFrameRate("25");
    auto ts = Sync::rootClock(dctx);
    REQUIRE(ts);
    settle();

    {
      auto& inspectors = ctx.interfaces<Inspector::InspectorWidgetList>();
      QWidget host;
      auto hl = new QVBoxLayout{&host};
      for(auto w : inspectors.make(dctx, {ts}, &host))
        hl->addWidget(w);
      host.resize(420, 520);
      host.show();
      settle();
      save(host, "timeline-sync-follow");
      ts->roleControl->setValue(int(Sync::TimelineSync::Role::Peer));
      settle();
      save(host, "timeline-sync-peer");
      ts->roleControl->setValue(int(Sync::TimelineSync::Role::Follow));
    }

    // Following: waiting, locked, the clock drops out (freewheel), back
    auto& exec = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
    const auto t0 = ossia::sync::host_now_ns();
    auto feed = [&](double base) {
      ossia::sync::source_sample s;
      s.valid = true;
      s.running = true;
      s.host_ns = ossia::sync::host_now_ns();
      s.position = base + double(s.host_ns - t0) * 1e-9;
      g_clock->set(s);
    };
    frameNo = 0;
    std::atomic_bool feeding{false};
    std::atomic_bool quit{false};
    std::thread feeder{[&] {
      while(!quit)
      {
        if(feeding)
          feed(3600.);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }};
    exec.request_play_global(true);
    QElapsedTimer t;
    t.start();
    qint64 nextFrame = 0;
    auto run = [&](qint64 until, bool feed_, double) {
      feeding = feed_;
      while(t.elapsed() < until)
      {
        QApplication::processEvents(QEventLoop::AllEvents, 5);
        if(t.elapsed() >= nextFrame)
        {
          button->refresh();
          refreshReadouts();
          frame(clockPanel, "clock-follow");
          nextFrame += 100;
        }
      }
    };
    run(800, false, 0.);
    run(3800, true, 3600.);
    save(clockPanel, "clock-locked");
    run(5300, false, 3600.);
    save(clockPanel, "clock-freewheel");
    run(8000, true, 3600.);
    quit = true;
    feeder.join();
    exec.request_stop();
    spin(300);

    // The explorer: the clock it follows, the devices that send, bridge status
    for(auto& src : Sync::clockSources(dctx))
      if(src.label == "link Link")
        Sync::setClock(dctx, &src);
    if(auto osc = protocols.get(key("9a42de4b-f6eb-4bca-9564-01b975f601b9")))
    {
      auto s = osc->defaultSettings();
      s.name = "lighting";
#if defined(SCORE_TEST_WITH_PROTOCOLS)
      using conf = ossia::net::osc_protocol_configuration;
      auto o = s.deviceSpecificSettings.value<Protocols::OSCSpecificSettings>();
      o.configuration
          = {.mode = conf::MIRROR,
             .version = conf::OSC1_1,
             .transport = ossia::net::udp_configuration{
                 {.local = ossia::net::inbound_socket_configuration{
                      .bind = "127.0.0.1", .port = 39791},
                  .remote = ossia::net::outbound_socket_configuration{
                      .host = "127.0.0.1", .port = 39792}}}};
      s.deviceSpecificSettings = QVariant::fromValue(o);
#endif
      s.sync = {{"osc-position", false, true, {{"prefix", "/show"}, {"rate", "30"}}}};
      disp.submit(new Explorer::Command::LoadDevice{devplug, Device::Node{s, nullptr}});
    }
    spin(600);
    if(auto lighting = devplug.list().findDevice("lighting"))
    {
      auto e = sync.endpoint("lighting", "timeline");
      CHECK(e);
      if(e)
      {
        CHECK(e->ep);
        CHECK(e->settings.send);
      }
      CHECK(lighting->connected());
      CHECK(lighting->syncIndicators().sends);
    }
    {
      Explorer::DeviceExplorerWidget w{protocols, nullptr};
      w.setModel(&devplug.explorer());
      w.resize(520, 640);
      w.show();
      settle();
      auto view = static_cast<QTreeView*>(w.view());
      view->expandAll();
      settle(40);
      save(w, "explorer");
    }
    {
      // A device's sync, as its nodes: a clock received and sent, commands both ways
      auto audio = devplug.list().findDevice("lighting");
      REQUIRE(audio);
      auto as = audio->settings();
      const auto before = as.sync;
      as.sync.push_back({"fakeclock", true, true, {}});
      as.sync.push_back({"fakecmd", true, true, {{"device", "5"}}});
      audio->updateSettings(as);
      sync.rebuild(*audio);
      ossia::sync::source_sample cs;
      cs.valid = true;
      cs.running = true;
      cs.rate = ossia::sync::frame_rate::fps_25;
      cs.position = 3600. + 12.5;
      cs.host_ns = ossia::sync::host_now_ns();
      g_clock->set(cs);
      g_commands->command(ossia::sync::msg::cue{
          ossia::sync::msg::cue_action::go, ossia::sync::cue_id{"17.5"},
          ossia::sync::cue_id{"2"}, {}, 0.});
      sync.poll();
      Explorer::DeviceExplorerWidget w{protocols, nullptr};
      w.setModel(&devplug.explorer());
      w.resize(520, 760);
      w.show();
      settle();
      auto view = static_cast<QTreeView*>(w.view());
      view->collapseAll();
      auto& model = *view->model();
      QStringList seen;
      for(int r = 0; r < model.rowCount(QModelIndex{}); r++)
      {
        const auto dev = model.index(r, 0, QModelIndex{});
        if(model.data(dev, Qt::DisplayRole).toString() != audio->settings().name)
          continue;
        view->expand(dev);
        for(int c = 0; c < model.rowCount(dev); c++)
        {
          const auto child = model.index(c, 0, dev);
          const auto name = model.data(child, Qt::DisplayRole).toString();
          seen.push_back(name);
          if(name == "fakeclock" || name == "fakecmd")
          {
            view->expand(child);
            for(int k = 0; k < model.rowCount(child); k++)
              if(model.data(model.index(k, 0, child), Qt::DisplayRole).toString() == "cue")
                view->expand(model.index(k, 0, child));
          }
        }
      }
      settle(40);
      CHECK(seen.contains("fakeclock"));
      CHECK(seen.contains("fakecmd"));
      save(w, "explorer-nodes");

      button->refresh();
      button->menu()->popup(button->mapToGlobal(QPoint{0, button->height()}));
      settle();
      save(*button->menu(), "clock-menu-send");
      button->menu()->hide();
      as.sync = before;
      audio->updateSettings(as);
      sync.rebuild(*audio);
    }
    Sync::setClock(dctx, nullptr);
    spin(300);
  });
}

TEST_CASE("the start timecode is checked at the project's frame rate", "[sync][integration]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    Sync::ProjectSettings::View view;
    QString got;
    QObject::connect(
        &view, &Sync::ProjectSettings::View::StartTimecodeChanged, &view,
        [&](const QString& s) { got = s; });
    view.setFrameRate("25");
    auto w = static_cast<score::ProjectSettingsView&>(view).getWidget();
    QLineEdit* edit{};
    for(auto e : w->findChildren<QLineEdit*>())
      if(!e->inputMask().isEmpty())
        edit = e;
    REQUIRE(edit);

    edit->setText("00:00:00:27");
    edit->editingFinished();
    CHECK(got.isEmpty());

    edit->setText("00:00:01:24");
    edit->editingFinished();
    CHECK(got == "00:00:01:24");
  });
}

TEST_CASE("the Clock menu's Send to adds the root interval's Lead process, undoably", "[sync][integration]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    registerFakes(ctx);
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dctx = doc->context();
    auto dev = dctx.plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice();
    REQUIRE(dev);
    auto s = dev->settings();
    s.sync = {{"fakeclock", false, true, {}}};
    dev->updateSettings(s);
    dctx.plugin<Sync::DocumentPlugin>().rebuild(*dev);

    const auto targets = Sync::clockTargets(dctx);
    REQUIRE(targets.size() == 1);
    CHECK(targets[0].address == State::Address{dev->settings().name, {"fakeclock"}});
    CHECK(Sync::clockSources(dctx).empty());
    CHECK_FALSE(Sync::sendsTo(dctx, targets[0]));

    Sync::setSending(dctx, targets[0], true);
    CHECK(Sync::sendsTo(dctx, targets[0]));
    CHECK_FALSE(Sync::rootClock(dctx));
    auto& root = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc).baseInterval();
    Sync::TimelineSync::Model* ts{};
    for(auto& p : root.processes)
      if(auto t = qobject_cast<Sync::TimelineSync::Model*>(&p))
        ts = t;
    REQUIRE(ts);
    CHECK(ts->role() == Sync::TimelineSync::Role::Lead);

    doc->commandStack().undo();
    CHECK_FALSE(Sync::sendsTo(dctx, targets[0]));
    doc->commandStack().redo();
    CHECK(Sync::sendsTo(dctx, targets[0]));
    Sync::setSending(dctx, targets[0], false);
    CHECK_FALSE(Sync::sendsTo(dctx, targets[0]));
  });
}
