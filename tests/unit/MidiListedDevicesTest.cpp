// What the device browser lists under a MIDI protocol is of that protocol.

#include <Device/Protocol/DeviceSettings.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Protocols/MIDI/MIDIProtocolFactory.hpp>
#include <Protocols/MIDI/MIDISpecificSettings.hpp>

#include <score/application/GUIApplicationContext.hpp>

#include <core/document/Document.hpp>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <memory>

TEST_CASE("The MIDI devices listed are of the protocol listing them", "[unit][midi][protocols]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);

    using IO = Protocols::MIDISpecificSettings::IO;
    const auto check = [&](const UuidKey<Device::ProtocolFactory>& key, IO io,
                           const QString& default_device) {
      auto* factory = ctx.interfaces<Device::ProtocolFactoryList>().get(key);
      REQUIRE(factory);
      bool has_default = false;
      for(auto& [category, ptr] : factory->getEnumerators(doc->context()))
      {
        const std::unique_ptr<Device::DeviceEnumerator> e{ptr};
        e->enumerate([&](const QString& name, const Device::DeviceSettings& s) {
          CAPTURE(name.toStdString());
          CHECK(s.protocol == key);
          REQUIRE(
              s.deviceSpecificSettings.metaType()
              == QMetaType::fromType<Protocols::MIDISpecificSettings>());
          CHECK(s.deviceSpecificSettings.value<Protocols::MIDISpecificSettings>().io == io);
          has_default |= name == default_device;
        });
      }
      CHECK(has_default);
    };
    check(
        Protocols::MIDIInputProtocolFactory::static_concreteKey(), IO::In,
        "Default MIDI In");
    check(
        Protocols::MIDIOutputProtocolFactory::static_concreteKey(), IO::Out,
        "Default MIDI Out");
  });
}
