// App test: a bus of the audio device is edited in place, while the engine
// runs. Running processes may hold a pointer to the port, so
// it has to stay the same object.

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>
#include <Device/Protocol/ProtocolSettingsWidget.hpp>

#include <Explorer/Commands/Add/AddAddress.hpp>
#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/AudioBus.hpp>
#include <Audio/AudioDevice.hpp>
#include <Audio/PortGain.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>

#include <core/document/Document.hpp>

#include <ossia/audio/audio_engine.hpp>
#include <ossia/audio/audio_parameter.hpp>
#include <ossia/audio/audio_protocol.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QApplication>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QPushButton>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

namespace
{
std::vector<State::Address> listened(const Device::DeviceInterface& dev)
{
  return dev.listening();
}

Device::FullAddressSettings
port(const QString& name, const std::string& kind, ossia::audio_mapping mapping)
{
  Device::FullAddressSettings s;
  s.address = State::Address{"audio", {name}};
  s.extendedAttributes["audio-kind"] = kind;
  s.extendedAttributes["audio-mapping"] = std::move(mapping);
  return s;
}

Device::FullAddressSettings virtual_port(const QString& name, int channels)
{
  Device::FullAddressSettings s;
  s.address = State::Address{"audio", {name}};
  s.extendedAttributes["audio-kind"] = std::string{"virtual"};
  s.extendedAttributes["audio-channels"] = channels;
  return s;
}

ossia::audio_parameter* find(Dataflow::AudioDevice& dev, const std::string& path)
{
  auto node = ossia::net::find_node(dev.getDevice()->get_root_node(), path);
  return node ? static_cast<ossia::audio_parameter*>(node->get_parameter()) : nullptr;
}

//! An engine as opened on a sound card: only its channels matter here.
struct OpenedEngine final : ossia::audio_engine
{
  OpenedEngine(int inputs, int outputs)
  {
    effective_inputs = inputs;
    effective_outputs = outputs;
  }
  bool running() const override { return false; }
  void stop() override { }
};

constexpr int frames = 64;

//! What the card plays during a tick in which each channel of a bus gets a level.
std::vector<std::vector<float>> playOnCard(
    ossia::audio_protocol& proto, ossia::audio_parameter& bus,
    const std::vector<double>& levels, int outputs)
{
  std::vector<std::vector<float>> card(outputs, std::vector<float>(frames, 1.f));
  std::vector<float*> channels;
  for(auto& c : card)
    channels.push_back(c.data());
  ossia::audio_tick_state tick;
  tick.outputs = channels.data();
  tick.n_out = outputs;
  tick.frames = frames;

  proto.setup_buffers(tick);
  ossia::audio_port port;
  port.set_channels(levels.size());
  for(std::size_t c = 0; c < levels.size(); c++)
    port.channel(c).assign(frames, levels[c]);
  bus.push_value(port);
  proto.finish_tick(tick);
  proto.apply_main_gain(tick);
  proto.clear_buffers();
  return card;
}
}

TEST_CASE("A port of the audio device is edited in place", "[audio][ports]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    REQUIRE(ctx.guiApplicationPlugin<Audio::ApplicationPlugin>().audio);
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);
    REQUIRE(dev->getProtocol());
    auto& proto = *dev->getProtocol();

    int ports_changed = 0;
    QObject::connect(
        dev, &Dataflow::AudioDevice::portsChanged, [&] { ports_changed++; });

    SECTION("a bus sent to the card gets a new mapping, then takes card inputs")
    {
      dev->addAddress(port("fx", "out", {0, 1}));
      auto* p = dynamic_cast<ossia::virtual_audio_parameter*>(find(*dev, "/fx"));
      REQUIRE(p);
      CHECK(ossia::contains(proto.virtaudio, p));
      CHECK(p->output_mapping == ossia::audio_mapping{0, 1});
      CHECK(p->input_mapping.empty());

      dev->updateAddress(State::Address{"audio", {"fx"}}, port("fx", "out", {1}));
      CHECK(find(*dev, "/fx") == p);
      CHECK(p->output_mapping == ossia::audio_mapping{1});

      dev->updateAddress(State::Address{"audio", {"fx"}}, port("fx", "in", {0}));
      CHECK(find(*dev, "/fx") == p);
      CHECK(p->input_mapping == ossia::audio_mapping{0});
      CHECK(p->output_mapping.empty());

      dev->removeNode(State::Address{"audio", {"fx"}});
      CHECK(!find(*dev, "/fx"));
      CHECK(!ossia::contains(proto.virtaudio, p));
      CHECK(ports_changed == 4);
    }

    SECTION("a virtual port gets a new channel count")
    {
      dev->addAddress(virtual_port("bus", 2));
      auto* p = dynamic_cast<ossia::virtual_audio_parameter*>(find(*dev, "/bus"));
      REQUIRE(p);

      dev->updateAddress(State::Address{"audio", {"bus"}}, virtual_port("bus", 6));
      CHECK(find(*dev, "/bus") == p);
      CHECK(p->audio.size() == 6);
    }
  });
}

TEST_CASE("A port is added the way the mixer adds it", "[audio][ports]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* dev = static_cast<Dataflow::AudioDevice*>(plug.list().audioDevice());
    REQUIRE(dev);

    auto explorer_node = [&]() -> Device::Node* {
      for(auto& n : plug.rootNode())
        if(n.is<Device::DeviceSettings>()
           && n.get<Device::DeviceSettings>().name == dev->settings().name)
          return &n;
      return nullptr;
    };
    CHECK(!explorer_node());

    auto stgs = Device::AddressSettings{};
    stgs.name = "rev";
    stgs.extendedAttributes["audio-kind"] = std::string{"out"};
    stgs.extendedAttributes["audio-mapping"] = ossia::audio_mapping{1, 0};

    RedoMacroCommandDispatcher<Explorer::Command::AddAddresses> disp{
        doc->context().commandStack};
    disp.submit(new Explorer::Command::LoadDevice{plug, dev->settings()});
    auto node = explorer_node();
    REQUIRE(node);
    disp.submit(new Explorer::Command::AddAddress{
        plug, Device::NodePath{*node}, InsertMode::AsChild, stgs});
    disp.commit();

    CHECK(find(*dev, "/rev"));
  });
}

TEST_CASE("A port's gain is undoable and saved with the document", "[audio][ports][gain]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* dev = static_cast<Dataflow::AudioDevice*>(plug.list().audioDevice());
    REQUIRE(dev);
    auto* master = find(*dev, "/out/main");
    REQUIRE(master);

    // What a fader does: the gain changes live, then the release records it.
    master->push_value(0.5f);
    Audio::commitPortGain(
        doc->context(), State::Address{"audio", {"out", "main"}}, 1., 0.5);
    // Showing the device in the explorer does not rebuild it.
    CHECK(find(*dev, "/out/main") == master);
    auto gain = [&] { return master->gain(); };
    CHECK(gain() == Catch::Approx(0.5));
    auto node = Device::try_getNodeFromAddress(
        plug.rootNode(), State::Address{"audio", {"out", "main"}});
    REQUIRE(node);
    REQUIRE(node->is<Device::AddressSettings>());
    auto& attrs = node->get<Device::AddressSettings>().extendedAttributes;
    REQUIRE(attrs.contains("audio-gain"));

    doc->commandStack().undo();
    CHECK(gain() == Catch::Approx(1.));
    doc->commandStack().redo();
    CHECK(gain() == Catch::Approx(0.5));

    auto* reloaded = score::test::reload_via_json(ctx, *doc);
    REQUIRE(reloaded);
    auto& rplug = reloaded->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* rdev = static_cast<Dataflow::AudioDevice*>(rplug.list().audioDevice());
    REQUIRE(rdev);
    auto* rmaster = find(*rdev, "/out/main");
    REQUIRE(rmaster);
    CHECK(rmaster->gain() == Catch::Approx(0.5));
  });
}

TEST_CASE("The ports of earlier versions are buses", "[audio][ports][bus]")
{
  using Audio::BusSettings;
  auto attrs = [](const std::string& kind, ossia::audio_mapping m, int channels) {
    ossia::extended_attributes a;
    a["audio-kind"] = kind;
    a["audio-channels"] = channels;
    if(!m.empty())
      a["audio-mapping"] = std::move(m);
    return a;
  };

  SECTION("as their dialog saved them")
  {
    CHECK(Audio::readBus(attrs("in", {2, 3}, 2)) == BusSettings{2, {2, 3}, {}});
    CHECK(Audio::readBus(attrs("out", {-1, 1}, 2)) == BusSettings{2, {}, {-1, 1}});
    CHECK(Audio::readBus(attrs("virtual", {}, 4)) == BusSettings{4, {}, {}});
    // A port routed nowhere is a bus that only carries sound between processes.
    CHECK(Audio::readBus(attrs("out", {-1, -1}, 2)) == BusSettings{2, {}, {}});
  }

  SECTION("and are saved as one of them")
  {
    auto write = [](BusSettings b) {
      ossia::extended_attributes a;
      a["audio-gain"] = 0.5;
      Audio::writeBus(a, b);
      return a;
    };
    auto kind = [](const ossia::extended_attributes& a) {
      return ossia::any_cast<std::string>(a.at("audio-kind"));
    };
    auto mapping = [](const ossia::extended_attributes& a, std::string_view key) {
      return ossia::any_cast<ossia::audio_mapping>(a.at(key));
    };

    auto in = write({2, {0, 1}, {}});
    CHECK(kind(in) == "in");
    CHECK(mapping(in, "audio-mapping") == ossia::audio_mapping{0, 1});
    CHECK(!in.contains("audio-out-mapping"));
    CHECK(in.contains("audio-gain"));

    auto out = write({2, {}, {3}});
    CHECK(kind(out) == "out");
    CHECK(mapping(out, "audio-mapping") == ossia::audio_mapping{3, -1});

    auto both = write({2, {0, 1}, {1, 0}});
    CHECK(kind(both) == "in");
    CHECK(mapping(both, "audio-mapping") == ossia::audio_mapping{0, 1});
    CHECK(mapping(both, "audio-out-mapping") == ossia::audio_mapping{1, 0});
    CHECK(Audio::readBus(both) == BusSettings{2, {0, 1}, {1, 0}});

    auto none = write({3, {-1, -1, -1}, {}});
    CHECK(kind(none) == "virtual");
    CHECK(!none.contains("audio-mapping"));
    CHECK(ossia::any_cast<int>(none.at("audio-channels")) == 3);
  }
}

TEST_CASE("A bus that monitors card inputs is saved with the document", "[audio][ports][bus]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* dev = static_cast<Dataflow::AudioDevice*>(plug.list().audioDevice());
    REQUIRE(dev);

    Device::AddressSettings mon;
    mon.name = "mon";
    Audio::writeBus(mon.extendedAttributes, {2, {1, 0}, {0, 1}});
    Device::AddressSettings legacy_out;
    legacy_out.name = "pa";
    legacy_out.extendedAttributes["audio-kind"] = std::string{"out"};
    legacy_out.extendedAttributes["audio-channels"] = 2;
    legacy_out.extendedAttributes["audio-mapping"] = ossia::audio_mapping{0, 1};

    RedoMacroCommandDispatcher<Explorer::Command::AddAddresses> disp{
        doc->context().commandStack};
    disp.submit(new Explorer::Command::LoadDevice{plug, dev->settings()});
    Device::Node* node{};
    for(auto& n : plug.rootNode())
      if(n.is<Device::DeviceSettings>()
         && n.get<Device::DeviceSettings>().name == dev->settings().name)
        node = &n;
    REQUIRE(node);
    for(auto& s : {mon, legacy_out})
      disp.submit(new Explorer::Command::AddAddress{
          plug, Device::NodePath{*node}, InsertMode::AsChild, s});
    disp.commit();

    auto check = [](Dataflow::AudioDevice& d) {
      auto* m = dynamic_cast<ossia::virtual_audio_parameter*>(find(d, "/mon"));
      REQUIRE(m);
      CHECK(m->input_mapping == ossia::audio_mapping{1, 0});
      CHECK(m->output_mapping == ossia::audio_mapping{0, 1});
      auto* pa = dynamic_cast<ossia::virtual_audio_parameter*>(find(d, "/pa"));
      REQUIRE(pa);
      CHECK(pa->input_mapping.empty());
      CHECK(pa->output_mapping == ossia::audio_mapping{0, 1});
      CHECK(pa->audio.size() == 2);
    };
    check(*dev);

    auto* reloaded = score::test::reload_via_json(ctx, *doc);
    REQUIRE(reloaded);
    auto* rdev = static_cast<Dataflow::AudioDevice*>(
        reloaded->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(rdev);
    check(*rdev);
  });
}

TEST_CASE("A gain typed in the device explorer is a live change", "[audio][ports][gain]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* dev = static_cast<Dataflow::AudioDevice*>(plug.list().audioDevice());
    REQUIRE(dev);
    auto* master = find(*dev, "/out/main");
    REQUIRE(master);

    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Explorer::Command::LoadDevice{plug, dev->settings()});
    const State::Address addr{"audio", {"out", "main"}};
    auto node = Device::try_getNodeFromAddress(plug.rootNode(), addr);
    REQUIRE(node);
    auto& model = plug.explorer();
    const auto index = model.modelIndexFromNode(*node, int(Explorer::Column::Value));
    const auto type = [&](float v) {
      REQUIRE(model.setData(index, QVariant::fromValue(ossia::value{v}), Qt::EditRole));
    };
    const auto saved = [&] {
      return ossia::any_cast<double>(
          node->get<Device::AddressSettings>().extendedAttributes.at("audio-gain"));
    };

    Audio::commitPortGain(doc->context(), addr, 1., 0.8);
    const auto steps = doc->commandStack().size();

    type(3.f);
    CHECK(master->gain() == Catch::Approx(1.));
    qApp->processEvents();
    CHECK(
        ossia::convert<float>(node->get<Device::AddressSettings>().value)
        == Catch::Approx(1.));
    type(0.25f);
    CHECK(master->gain() == Catch::Approx(0.25));
    CHECK(
        ossia::convert<float>(node->get<Device::AddressSettings>().value)
        == Catch::Approx(0.25));
    CHECK(doc->commandStack().size() == steps);
    CHECK(saved() == Catch::Approx(0.8));

    auto* reloaded = score::test::reload_via_json(ctx, *doc);
    REQUIRE(reloaded);
    auto* rdev = static_cast<Dataflow::AudioDevice*>(
        reloaded->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(rdev);
    auto* rmaster = find(*rdev, "/out/main");
    REQUIRE(rmaster);
    CHECK(rmaster->gain() == Catch::Approx(0.8));
  });
}

TEST_CASE("A bus cannot take the name of the card's ports", "[audio][ports][bus]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* dev = static_cast<Dataflow::AudioDevice*>(plug.list().audioDevice());
    REQUIRE(dev);
    auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>();
    const auto running = audio.audio;
    audio.audio = std::make_shared<OpenedEngine>(2, 2);
    dev->reconnect();
    auto* master = find(*dev, "/out/main");
    auto* first = find(*dev, "/out/1");
    REQUIRE(master);
    REQUIRE(first);

    SECTION("adding one then undoing keeps the ports of the card")
    {
      RedoMacroCommandDispatcher<Explorer::Command::AddAddresses> disp{
          doc->context().commandStack};
      disp.submit(new Explorer::Command::LoadDevice{plug, dev->settings()});
      Device::Node* node{};
      for(auto& n : plug.rootNode())
        if(n.is<Device::DeviceSettings>()
           && n.get<Device::DeviceSettings>().name == dev->settings().name)
          node = &n;
      REQUIRE(node);
      Device::AddressSettings s;
      s.name = "out";
      s.extendedAttributes = port("out", "out", {0, 1}).extendedAttributes;
      disp.submit(new Explorer::Command::AddAddress{
          plug, Device::NodePath{*node}, InsertMode::AsChild, s});
      disp.commit();
      CHECK(!find(*dev, "/out"));

      doc->commandStack().undo();
      CHECK(find(*dev, "/out/main") == master);
      CHECK(find(*dev, "/out/1") == first);
      CHECK(dev->getProtocol()->main_audio_out == master);
    }

    SECTION("the dialog refuses it, and the names of the other buses")
    {
      dev->addAddress(virtual_port("rev", 2));
      dev->addAddress(virtual_port("fx", 2));
      auto proto
          = ctx.interfaces<Device::ProtocolFactoryList>().get(dev->settings().protocol);
      REQUIRE(proto);
      Device::AddressSettings s;
      s.name = "rev";
      s.extendedAttributes = virtual_port("rev", 2).extendedAttributes;
      std::unique_ptr<Device::AddressDialog> dial{
          proto->makeEditAddressDialog(s, *dev, doc->context(), nullptr)};
      auto name = dial->findChild<QLineEdit*>();
      auto buttons = dial->findChild<QDialogButtonBox*>();
      REQUIRE(name);
      REQUIRE(buttons);
      auto ok = buttons->button(QDialogButtonBox::Ok);
      CHECK(ok->isEnabled());
      for(auto taken : {"in", "out", "fx"})
      {
        name->setText(taken);
        CHECK(!ok->isEnabled());
      }
      for(auto free : {"rev", "delay"})
      {
        name->setText(free);
        CHECK(ok->isEnabled());
      }
    }
    audio.audio = running;
    dev->reconnect();
  });
}

TEST_CASE("A renamed bus does not come back under its old name", "[audio][ports][bus]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);
    auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>();
    const auto running = audio.audio;

    dev->addAddress(virtual_port("a", 2));
    dev->updateAddress(State::Address{"audio", {"a"}}, virtual_port("b", 2));
    REQUIRE(find(*dev, "/b"));
    REQUIRE(!find(*dev, "/a"));

    audio.audio = std::make_shared<OpenedEngine>(3, 5);
    dev->reconnect();
    CHECK(find(*dev, "/b"));
    CHECK(!find(*dev, "/a"));

    audio.audio = running;
    dev->reconnect();
  });
}

TEST_CASE("The explorer still listens to what is under a renamed bus", "[audio][ports][bus]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);
    auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>();
    const auto running = audio.audio;

    const State::Address before{"audio", {"fx", "a"}}, after{"audio", {"wet", "a"}},
        other{"audio", {"dry"}};
    auto nested = virtual_port("a", 2);
    nested.address = before;
    dev->addAddress(virtual_port("fx", 2));
    dev->addAddress(virtual_port("dry", 2));
    dev->addAddress(nested);
    dev->setListening(before, true);
    dev->setListening(other, true);
    REQUIRE(ossia::contains(dev->listeningRequests(), before));

    dev->updateAddress(State::Address{"audio", {"fx"}}, virtual_port("wet", 2));
    CHECK(ossia::contains(dev->listeningRequests(), after));
    CHECK(ossia::contains(dev->listeningRequests(), other));
    CHECK(!ossia::contains(dev->listeningRequests(), before));

    audio.audio = std::make_shared<OpenedEngine>(3, 5);
    REQUIRE(dev->reconnect());
    CHECK(ossia::contains(listened(*dev), after));
    CHECK(ossia::contains(listened(*dev), other));

    audio.audio = running;
    dev->reconnect();
  });
}

TEST_CASE("The cue bus plays with its gain once the engine is back", "[audio][ports][gain]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);
    auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>();
    const auto running = audio.audio;

    dev->setGain(State::Address{"audio", {"out", "cue"}}, 0.5);
    audio.audio.reset();
    dev->reconnect();
    audio.audio = std::make_shared<OpenedEngine>(0, 2);
    REQUIRE(dev->reconnect());

    auto* cue = dynamic_cast<ossia::virtual_audio_parameter*>(find(*dev, "/out/cue"));
    REQUIRE(cue);
    CHECK(cue->output_mapping == ossia::audio_mapping{0, 1});
    const auto card = playOnCard(*dev->getProtocol(), *cue, {0.5, 0.25}, 2);
    CHECK(card[0] == std::vector<float>(frames, 0.25f));
    CHECK(card[1] == std::vector<float>(frames, 0.125f));

    audio.audio = running;
    dev->reconnect();
  });
}

TEST_CASE("Another device cannot take the name of the audio device", "[audio][device]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* dev = plug.list().audioDevice();
    REQUIRE(dev);
    Device::ProtocolFactory* osc{};
    for(auto& f : ctx.interfaces<Device::ProtocolFactoryList>())
      if(f.prettyName() == "OSC")
        osc = &f;
    REQUIRE(osc);

    // The explorer does not show the audio device yet.
    auto settings = osc->defaultSettings();
    settings.name = dev->name();
    CHECK(!plug.explorer().checkDeviceInstantiatable(settings));
    CHECK(!plug.explorer().checkDeviceEditable("remote", settings));
    settings.name = "remote";
    CHECK(plug.explorer().checkDeviceInstantiatable(settings));
    CHECK(plug.explorer().checkDeviceInstantiatable(dev->settings()));
  });
}

TEST_CASE("The gain set last survives a failed audio engine", "[audio][ports][gain]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);
    auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>();
    const auto running = audio.audio;

    auto saved = virtual_port("a", 2);
    saved.value = 1.f;
    saved.extendedAttributes["audio-gain"] = 1.;
    dev->addAddress(saved);
    dev->setGain(State::Address{"audio", {"a"}}, 0.1);
    REQUIRE(find(*dev, "/a")->gain() == Catch::Approx(0.1));

    audio.audio.reset();
    dev->reconnect();
    audio.audio = std::make_shared<OpenedEngine>(2, 2);
    dev->reconnect();
    REQUIRE(find(*dev, "/a"));
    CHECK(find(*dev, "/a")->gain() == Catch::Approx(0.1));

    audio.audio = running;
    dev->reconnect();
  });
}

TEST_CASE("Editing a bus leaves its automated gain alone", "[audio][ports][gain]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);

    auto bus = virtual_port("a", 2);
    bus.extendedAttributes["audio-gain"] = 0.8;
    dev->addAddress(bus);
    auto* p = find(*dev, "/a");
    REQUIRE(p);
    REQUIRE(p->gain() == Catch::Approx(0.8));
    p->push_value(0.3f);

    bus.extendedAttributes["audio-channels"] = 4;
    dev->updateAddress(bus.address, bus);
    CHECK(p->gain() == Catch::Approx(0.3));

    bus.extendedAttributes["audio-gain"] = 0.6;
    dev->updateAddress(bus.address, bus);
    CHECK(p->gain() == Catch::Approx(0.6));
  });
}

TEST_CASE("A tree of buses is published once", "[audio][ports][bus]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);
    int published = 0;
    QObject::connect(dev, &Dataflow::AudioDevice::portsChanged, [&] { published++; });

    Device::Node root{dev->settings(), nullptr};
    Device::AddressSettings group;
    group.name = "grp";
    auto& grp = root.emplace_back(group, &root);
    for(int i = 0; i < 20; i++)
    {
      Device::AddressSettings s;
      s.name = QString("b%1").arg(i);
      s.extendedAttributes = virtual_port("b", 2).extendedAttributes;
      grp.emplace_back(s, &grp);
    }
    dev->addNode(grp);
    CHECK(published == 1);
    for(int i = 0; i < 20; i++)
    {
      auto* p = find(*dev, "/grp/b" + std::to_string(i));
      REQUIRE(p);
      CHECK(ossia::contains(
          dev->getProtocol()->virtaudio, dynamic_cast<ossia::virtual_audio_parameter*>(p)));
    }
  });
}

TEST_CASE("A bus made in the dialog has a value to edit", "[audio][ports][bus]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);
    auto proto
        = ctx.interfaces<Device::ProtocolFactoryList>().get(dev->settings().protocol);
    REQUIRE(proto);
    std::unique_ptr<Device::AddressDialog> add{
        proto->makeAddAddressDialog(*dev, doc->context(), nullptr)};
    REQUIRE(add);
    const auto made = add->getSettings();
    CHECK(made.ioType == ossia::access_mode::BI);
    CHECK(ossia::convert<float>(made.value) == Catch::Approx(1.f));

    Device::AddressSettings s = made;
    s.name = "a";
    s.value = 0.4f;
    std::unique_ptr<Device::AddressDialog> edit{
        proto->makeEditAddressDialog(s, *dev, doc->context(), nullptr)};
    REQUIRE(edit);
    CHECK(ossia::convert<float>(edit->getSettings().value) == Catch::Approx(0.4f));
  });
}

TEST_CASE("A document saved without the cue bus shows it", "[audio][ports][bus]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* dev = static_cast<Dataflow::AudioDevice*>(plug.list().audioDevice());
    REQUIRE(dev);
    const State::Address cue{"audio", {"out", "cue"}};

    // As 3.9 saved it.
    Device::Node saved = static_cast<Device::DeviceInterface*>(dev)->refresh();
    Device::Node* out{};
    for(auto& n : saved)
      if(n.is<Device::AddressSettings>() && n.get<Device::AddressSettings>().name == "out")
        out = &n;
    REQUIRE(out);
    for(auto it = out->begin(); it != out->end(); ++it)
      if(it->get<Device::AddressSettings>().name == "cue")
      {
        out->erase(it);
        break;
      }
    plug.explorer().addDevice(std::move(saved));
    REQUIRE(!Device::try_getNodeFromAddress(plug.rootNode(), cue));

    auto* reloaded = score::test::reload_via_json(ctx, *doc);
    REQUIRE(reloaded);
    for(int i = 0; i < 4; i++)
      QApplication::processEvents();
    auto& rplug = reloaded->context().plugin<Explorer::DeviceDocumentPlugin>();
    CHECK(Device::try_getNodeFromAddress(rplug.rootNode(), cue));
  });
}

TEST_CASE("What the document holds is not the gain of an automation", "[audio][ports][gain]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* dev = static_cast<Dataflow::AudioDevice*>(plug.list().audioDevice());
    REQUIRE(dev);
    auto* master = find(*dev, "/out/main");
    REQUIRE(master);
    const State::Address addr{"audio", {"out", "main"}};
    const auto saved = [&](const Device::Node& from) {
      auto node = Device::try_getNodeFromAddress(from, addr);
      REQUIRE(node);
      return ossia::any_cast<double>(
          node->get<Device::AddressSettings>().extendedAttributes.at("audio-gain"));
    };

    SECTION("a fader is undone to the saved gain")
    {
      Audio::commitPortGain(doc->context(), addr, 1., 0.8);
      master->push_value(0.25f);
      Audio::PortGainGesture gesture;
      gesture.change(*master, 0.6);
      gesture.end(doc->context(), *master);
      CHECK(saved(plug.rootNode()) == Catch::Approx(0.6));
      doc->commandStack().undo();
      CHECK(saved(plug.rootNode()) == Catch::Approx(0.8));
      CHECK(master->gain() == Catch::Approx(0.8));
    }

    SECTION("a gesture given up leaves the port where it was")
    {
      master->push_value(0.25f);
      const int start = doc->commandStack().currentIndex();
      Audio::PortGainGesture gesture;
      gesture.change(*master, 0.6);
      gesture.revert(*master);
      CHECK(!gesture.active());
      CHECK(master->gain() == Catch::Approx(0.25));
      CHECK(doc->commandStack().currentIndex() == start);
    }

    SECTION("a refresh of the explorer keeps the saved gain")
    {
      Device::FullAddressSettings s;
      s.address = addr;
      s.extendedAttributes["audio-gain"] = 0.8;
      dev->addAddress(s);
      master->push_value(0.25f);
      Device::Node root;
      root.push_back(static_cast<Device::DeviceInterface*>(dev)->refresh());
      CHECK(saved(root) == Catch::Approx(0.8));
    }

    SECTION("a document that only has the gain as a value")
    {
      CommandDispatcher<>{doc->context().commandStack}.submit(
          new Explorer::Command::LoadDevice{plug, dev->settings()});
      auto node = Device::try_getNodeFromAddress(plug.rootNode(), addr);
      REQUIRE(node);
      node->get<Device::AddressSettings>().extendedAttributes.erase("audio-gain");
      Device::FullAddressSettings s;
      static_cast<Device::AddressSettingsCommon&>(s)
          = node->get<Device::AddressSettings>();
      s.address = addr;
      s.value = 0.5f;
      dev->addAddress(s);
      for(int i = 0; i < 4; i++)
        QApplication::processEvents();
      CHECK(master->gain() == Catch::Approx(0.5));
      master->push_value(0.25f);
      CHECK(saved(plug.rootNode()) == Catch::Approx(0.5));
    }
  });
}
