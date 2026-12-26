// App test: the channels the "Add address" dialog of the audio device maps.
//
// The dialog sized its matrix with the counts saved in the audio settings. With
// "Default device", the engine opens the channels of the system's default
// device, which the settings do not hold: with an 8-channel default output and
// 2 saved, outputs 3 to 8 could not be mapped, and after "No device" (0 saved)
// then "Default device", there was nothing to map at all. The dialog now asks
// the audio plug-in for the channels of the running engine.
//
// The engine here stands for one opened on such a default device: its
// channels differ from the saved ones. The WASAPI test does it with a real one.

#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/AudioDevice.hpp>
#include <Audio/AudioInterface.hpp>
#include <Audio/PipeWireInterface.hpp>
#include <Audio/Settings/Model.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>

#include <core/document/Document.hpp>

#include <ossia/audio/audio_engine.hpp>
#include <ossia/audio/audio_parameter.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/generic/generic_device.hpp>

#include <QApplication>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QPushButton>
#include <QListView>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <memory>
#include <optional>

namespace
{
//! An engine as opened on a device: only its channels matter here.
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

struct Columns
{
  int in{-1};
  int out{-1};
};

//! The channels of the two maps of the "Add address" dialog of the
//! document's audio device: from the card, then to it.
Columns dialogColumns(const score::GUIApplicationContext& ctx, score::Document& doc)
{
  auto* dev = doc.context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice();
  REQUIRE(dev);
  auto* proto = ctx.interfaces<Device::ProtocolFactoryList>().get(
      Dataflow::AudioProtocolFactory::static_concreteKey());
  REQUIRE(proto);

  std::unique_ptr<Device::AddressDialog> dialog{
      proto->makeAddAddressDialog(*dev, doc.context(), nullptr)};
  REQUIRE(dialog);
  auto in = dialog->findChild<QListView*>("inputs");
  auto out = dialog->findChild<QListView*>("outputs");
  REQUIRE(in);
  REQUIRE(out);
  return {in->model()->rowCount(), out->model()->rowCount()};
}
}

TEST_CASE(
    "The audio address dialog maps the channels the engine opened",
    "[audio][device][dialog]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>();
    auto& set = ctx.settings<Audio::Settings::Model>();
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    REQUIRE(audio.audio);
    const auto running = audio.audio;

    // An 8-channel default output, 2 saved
    set.setDefaultIn(2);
    set.setDefaultOut(2);
    audio.audio = std::make_shared<OpenedEngine>(4, 8);
    CHECK(audio.channels() == std::pair{4, 8});
    {
      const auto c = dialogColumns(ctx, *doc);
      CHECK(c.in == 4);
      CHECK(c.out == 8);
    }

    // "No device", which saved 0, then "Default device", a stereo one
    set.setDefaultIn(0);
    set.setDefaultOut(0);
    audio.audio = std::make_shared<OpenedEngine>(0, 2);
    {
      const auto c = dialogColumns(ctx, *doc);
      CHECK(c.in == 0);
      CHECK(c.out == 2);
    }

    // What the engine opened is not saved over the settings
    CHECK(set.getDefaultIn() == 0);
    CHECK(set.getDefaultOut() == 0);

    // An engine that opens no output: those saved for the sound card the
    // document is prepared for are still offered
    audio.audio = std::make_shared<OpenedEngine>(2, 0);
    set.setDefaultIn(2);
    set.setDefaultOut(6);
    CHECK(audio.channels() == std::pair{2, 0});
    {
      const auto c = dialogColumns(ctx, *doc);
      CHECK(c.out == 6);
    }

    // No engine running: the channels the engine of the settings will open
    audio.audio.reset();
    CHECK(audio.channels() == std::pair{2, 6});
    audio.audio = running;
    set.setDefaultOut(2);
  });
}

TEST_CASE("The dummy engine has the channels of the settings", "[audio][device]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& set = ctx.settings<Audio::Settings::Model>();
    const auto in = set.getDefaultIn();
    const auto out = set.getDefaultOut();
    set.setDefaultIn(2);
    set.setDefaultOut(6);

    auto* dummy = ctx.interfaces<Audio::AudioFactoryList>().get(
        UuidKey<Audio::AudioFactory>::fromString(
            QStringLiteral("13dabcc3-9cda-422f-a8c7-5fef5c220677")));
    REQUIRE(dummy);
    CHECK(dummy->engineChannels(set) == std::pair{2, 6});
    {
      const auto engine = dummy->make_engine(set, ctx);
      REQUIRE(engine);
      CHECK(engine->effective_inputs == 2);
      CHECK(engine->effective_outputs == 6);
    }

    set.setDefaultIn(in);
    set.setDefaultOut(out);
  });
}

namespace
{
//! An address of the audio device, accepted unchanged in its "Edit" dialog
Device::AddressSettings
editUnchanged(score::Document& doc, const Device::AddressSettings& addr)
{
  auto& ctx = score::GUIAppContext();
  auto* dev = doc.context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice();
  REQUIRE(dev);
  auto* proto = ctx.interfaces<Device::ProtocolFactoryList>().get(
      Dataflow::AudioProtocolFactory::static_concreteKey());
  REQUIRE(proto);
  std::unique_ptr<Device::AddressDialog> dialog{
      proto->makeEditAddressDialog(addr, *dev, doc.context(), nullptr)};
  REQUIRE(dialog);
  QApplication::processEvents();
  QApplication::processEvents();
  return dialog->getSettings();
}

Device::AddressSettings mapped(std::string kind, ossia::audio_mapping channels)
{
  Device::AddressSettings addr;
  addr.name = "mapped";
  addr.extendedAttributes["audio-kind"] = std::move(kind);
  addr.extendedAttributes["audio-channels"] = int(channels.size());
  addr.extendedAttributes["audio-mapping"] = std::move(channels);
  return addr;
}

std::optional<ossia::audio_mapping> mappingOf(const Device::AddressSettings& addr)
{
  auto it = addr.extendedAttributes.find("audio-mapping");
  if(it == addr.extendedAttributes.end())
    return std::nullopt;
  return ossia::any_cast<ossia::audio_mapping>(it->second);
}
}

TEST_CASE(
    "Editing an audio address keeps the channels it is mapped to",
    "[audio][device][dialog]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>();
    auto& set = ctx.settings<Audio::Settings::Model>();
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    REQUIRE(audio.audio);

    // Mapped on an 8-channel card, edited with a smaller one, the dummy
    // engine, or none at all: OK without a change keeps the mapping.
    const ossia::audio_mapping out{6, 7};
    const ossia::audio_mapping in{4, 5};
    for(int saved : {8, 2, 0})
    {
      INFO("saved: " << saved);
      set.setDefaultIn(saved);
      set.setDefaultOut(saved);
      CHECK(mappingOf(editUnchanged(*doc, mapped("out", out))) == out);
      CHECK(mappingOf(editUnchanged(*doc, mapped("in", in))) == in);
    }

    // Within what the card has, as before
    set.setDefaultIn(2);
    set.setDefaultOut(2);
    const ossia::audio_mapping swapped{1, 0};
    CHECK(mappingOf(editUnchanged(*doc, mapped("out", swapped))) == swapped);
  });
}

TEST_CASE(
    "The name of an audio address only conflicts with its siblings",
    "[audio][device][dialog]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);
    const auto name = dev->settings().name;
    for(const QStringList& path :
        {QStringList{"headphones"}, QStringList{"out", "cue"}, QStringList{"out", "fx"}})
    {
      Device::FullAddressSettings bus;
      static_cast<Device::AddressSettingsCommon&>(bus) = mapped("virtual", {0, 1});
      bus.address = State::Address{name, path};
      dev->addAddress(bus);
    }

    auto* proto = ctx.interfaces<Device::ProtocolFactoryList>().get(
        Dataflow::AudioProtocolFactory::static_concreteKey());
    REQUIRE(proto);
    const auto accepts = [&](const QStringList& path, const QString& renamed) {
      auto addr = mapped("virtual", {0, 1});
      addr.name = path.back();
      std::unique_ptr<Device::AddressDialog> dialog{
          proto->makeEditAddressDialog(addr, *dev, doc->context(), nullptr)};
      REQUIRE(dialog);
      dialog->setAddress(State::Address{name, path});
      dialog->findChild<QLineEdit*>({}, Qt::FindDirectChildrenOnly)->setText(renamed);
      return dialog->findChild<QDialogButtonBox*>()
          ->button(QDialogButtonBox::Ok)
          ->isEnabled();
    };

    CHECK(accepts({"out", "cue"}, "headphones"));
    CHECK(accepts({"out", "cue"}, "cue"));
    CHECK(!accepts({"out", "cue"}, "fx"));
    CHECK(!accepts({"out", "cue"}, ""));
    CHECK(accepts({"headphones"}, "cue"));
    CHECK(!accepts({"headphones"}, "out"));
  });
}

TEST_CASE(
    "The ports of the card are told apart from buses by their address",
    "[audio][device]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>();
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    const auto running = audio.audio;
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);
    const auto name = dev->settings().name;
    const auto add = [&](const QStringList& path) {
      Device::FullAddressSettings bus;
      static_cast<Device::AddressSettingsCommon&>(bus) = mapped("virtual", {0, 1});
      bus.address = State::Address{name, path};
      dev->addAddress(bus);
    };
    const auto exists = [&](const std::string& path) {
      return ossia::net::find_node(dev->getDevice()->get_root_node(), path) != nullptr;
    };
    add({"a"});
    add({"fx"});
    add({"fx", "b"});

    // Names are checked where the bus goes.
    CHECK(!dev->acceptsBusName("a"));
    CHECK(dev->acceptsBusName("a", {"fx"}));
    CHECK(!dev->acceptsBusName("b", {"fx"}));
    for(const QString& reserved : {"7", "1024", "main"})
    {
      CHECK(!dev->acceptsBusName(reserved, {"out"}));
      CHECK(!dev->acceptsBusName(reserved, {"in"}));
      CHECK(dev->acceptsBusName(reserved, {"fx"}));
    }

    // One that a document has already stays when the engine restarts.
    add({"out", "7"});
    audio.audio = std::make_shared<OpenedEngine>(0, 2);
    REQUIRE(dev->reconnect());
    CHECK(exists("/out/2"));
    CHECK(exists("/out/7"));
    CHECK(dev->canRemoveNode({name, {"out", "7"}}));
    CHECK(!dev->canRemoveNode({name, {"out", "2"}}));
    CHECK(!dev->canRemoveNode({name, {"out", "cue"}}));

    // With no card, its ports are kept all the same.
    audio.audio = {};
    dev->reconnect();
    CHECK(!exists("/out/2"));
    CHECK(!dev->canRemoveNode({name, {"out"}}));
    CHECK(!dev->canRemoveNode({name, {"out", "main"}}));
    CHECK(!dev->canRemoveNode({name, {"out", "2"}}));
    CHECK(dev->canRemoveNode({name, {"a"}}));

    audio.audio = running;
    dev->reconnect();
  });
}

namespace
{
struct GainSpy
{
  std::vector<State::Address> reported;
  void on_value(const State::Address& a, const ossia::value&) { reported.push_back(a); }
};
}

TEST_CASE("The gain of a renamed bus is still reported", "[audio][device]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);
    const auto name = dev->settings().name;
    const State::Address before{name, {"fx", "a"}}, after{name, {"wet", "a"}};
    const auto settings = [&](const QStringList& path) {
      Device::FullAddressSettings bus;
      static_cast<Device::AddressSettingsCommon&>(bus) = mapped("virtual", {0, 1});
      bus.address = State::Address{name, path};
      return bus;
    };
    dev->addAddress(settings({"fx"}));
    dev->addAddress(settings({"fx", "a"}));

    GainSpy spy;
    dev->connectValueUpdated<&GainSpy::on_value>(spy);
    dev->setListening(before, true, false);
    dev->updateAddress({name, {"fx"}}, settings({"wet"}));
    dev->setGain(after, 0.25);
    dev->reportGains();
    CHECK(spy.reported == std::vector{after});

    // Neither a removed bus nor one of a former tree is read.
    dev->removeNode({name, {"wet"}});
    dev->reportGains();
    CHECK(spy.reported.size() == 1);
    dev->disconnectValueUpdated<&GainSpy::on_value>(spy);
  });
}

TEST_CASE("The gain of a bus renamed with no card open is still reported", "[audio][device]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& audio = ctx.guiApplicationPlugin<Audio::ApplicationPlugin>();
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* dev = static_cast<Dataflow::AudioDevice*>(
        doc->context().plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
    REQUIRE(dev);
    const auto name = dev->settings().name;
    const State::Address before{name, {"fx"}}, after{name, {"wet"}};
    Device::FullAddressSettings bus;
    static_cast<Device::AddressSettingsCommon&>(bus) = mapped("virtual", {0, 1});
    bus.address = before;
    dev->addAddress(bus);
    dev->setListening(before, true, false);

    const auto running = audio.audio;
    audio.audio = {};
    dev->reconnect();
    bus.address = after;
    dev->updateAddress(before, bus);
    audio.audio = running;
    dev->reconnect();

    GainSpy spy;
    dev->connectValueUpdated<&GainSpy::on_value>(spy);
    dev->setGain(after, 0.25);
    dev->reportGains();
    CHECK(spy.reported == std::vector{after});
    dev->disconnectValueUpdated<&GainSpy::on_value>(spy);
  });
}

#if defined(OSSIA_AUDIO_PIPEWIRE)
TEST_CASE(
    "PipeWire opens a port per output name saved", "[audio][device][pipewire]")
{
  // No connection to the session's PipeWire daemon: only the counts matter
  qputenv("PIPEWIRE_REMOTE", "score-test-no-such-server");
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& set = ctx.settings<Audio::Settings::Model>();
    const auto names_in = set.getInputNames();
    const auto names_out = set.getOutputNames();
    Audio::PipeWireAudioFactory pipewire;

    set.setInputNames({"a", "b", "c"});
    set.setOutputNames({"1", "2", "3", "4", "5", "6", "7", "8"});
    set.setDefaultIn(2);
    set.setDefaultOut(2);
    CHECK(pipewire.engineChannels(set) == std::pair{3, 8});

    set.setInputNames({});
    set.setOutputNames({"1"});
    set.setDefaultIn(2);
    set.setDefaultOut(4);
    CHECK(pipewire.engineChannels(set) == std::pair{2, 4});

    set.setInputNames(names_in);
    set.setOutputNames(names_out);
    set.setDefaultOut(2);
  });
  qunsetenv("PIPEWIRE_REMOTE");
}
#endif
