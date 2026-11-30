// App test: an "Audio interface" device opens a sound card beside the engine's.

#include <Audio/BridgeStatus.hpp>
#include <Audio/SecondaryAudioDevice.hpp>
#include <Audio/Settings/Model.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <ossia/audio/audio_engine.hpp>
#include <ossia/audio/bridged_audio_protocol.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>

#include <QApplication>
#include <QSettings>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>

namespace
{
using Key = Audio::AudioFactory::ConcreteKey;
const Key dummy = Key::fromString(std::string{"13dabcc3-9cda-422f-a8c7-5fef5c220677"});
const Key jack = Key::fromString(std::string{"7ff2af00-f2f5-4930-beec-0e2d21eda195"});

Device::DeviceSettings deviceSettings(const Audio::SecondaryAudioSettings& s)
{
  Device::DeviceSettings d;
  d.name = "card2";
  d.protocol = Audio::SecondaryAudioProtocolFactory::static_concreteKey();
  d.deviceSpecificSettings = QVariant::fromValue(s);
  return d;
}
}

namespace
{
QMap<QString, QVariant> savedSettings()
{
  QSettings s;
  QMap<QString, QVariant> res;
  for(const auto& k : s.allKeys())
    res[k] = s.value(k);
  return res;
}

void check_settings_round_trip()
{
  Audio::SecondaryAudioSettings s;
  s.driver = dummy;
  s.cardIn = "in card";
  s.cardOut = "out card";
  s.rate = 96000;
  s.bufferSize = 64;
  s.inputs = 6;
  s.outputs = 8;
  s.bridge.mode = ossia::audio_bridge_mode::fixed;
  s.bridge.latencyMs = 12.5;
  s.bridge.quality = ossia::audio_bridge_quality::best;

  {
    QByteArray data;
    DataStreamReader w{&data};
    w.readFrom(s);
    Audio::SecondaryAudioSettings r;
    DataStream::Deserializer d{data};
    d.writeTo(r);
    CHECK(r == s);
  }
  {
    JSONReader reader;
    reader.stream.StartObject();
    reader.readFrom(s);
    reader.stream.EndObject();
    const auto doc = readJson(reader.toByteArray());
    Audio::SecondaryAudioSettings r;
    JSONObject::Deserializer des{doc};
    des.writeTo(r);
    CHECK(r == s);
  }
}
}

TEST_CASE("an audio interface's saved settings may leave keys out", "[audio][secondary]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const auto doc = readJson(QByteArray{R"({"CardOut":"out card","Outputs":4})"});
    Audio::SecondaryAudioSettings r;
    JSONObject::Deserializer des{doc};
    REQUIRE_NOTHROW(des.writeTo(r));
    CHECK(r.cardOut == "out card");
    CHECK(r.outputs == 4);
    CHECK(r.inputs == Audio::SecondaryAudioSettings{}.inputs);
    CHECK(r.driver == Audio::SecondaryAudioSettings{}.driver);
  });
}

TEST_CASE("an audio interface opens a card or says why it cannot", "[audio][secondary]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    const auto saved = savedSettings();
    check_settings_round_trip();
    {
      Audio::SecondaryAudioSettings s;
      s.driver = jack;
      Audio::SecondaryAudioDevice dev{deviceSettings(s), ctx};
      CHECK_FALSE(dev.reconnect());
      CHECK_FALSE(dev.connected());
      CHECK_FALSE(dev.error().isEmpty());
    }
    {
      auto& main = ctx.settings<Audio::Settings::Model>();
      Audio::SecondaryAudioSettings s;
      s.driver = main.getDriver();
      s.cardIn = main.getCardIn();
      s.cardOut = main.getCardOut();
      Audio::SecondaryAudioDevice dev{deviceSettings(s), ctx};
      CHECK_FALSE(dev.reconnect());
      CHECK_FALSE(dev.error().isEmpty());
    }
    {
      Audio::SecondaryAudioSettings s;
      s.driver = dummy;
      s.cardIn = "second";
      s.cardOut = "second";
      s.rate = 44100;
      s.bufferSize = 128;
      Audio::SecondaryAudioDevice dev{deviceSettings(s), ctx};
      REQUIRE(dev.reconnect());
      CHECK(dev.error().isEmpty());
      REQUIRE(dev.connected());
      REQUIRE(dev.engine());
      CHECK(dev.engine()->effective_sample_rate == 44100);
      REQUIRE(dev.protocol());

      auto& root = dev.getDevice()->get_root_node();
      CHECK(ossia::net::find_node(root, "/in/main"));
      CHECK(ossia::net::find_node(root, "/out/main"));
      // A status where audio crosses: none on the dummy driver's channel-less card
      CHECK(bool(ossia::net::find_node(root, "/in/status")) == (dev.inputs() > 0));
      CHECK(bool(ossia::net::find_node(root, "/out/status")) == (dev.outputs() > 0));
      for(auto [dir, n] : {std::pair{"/in", dev.inputs()}, std::pair{"/out", dev.outputs()}})
      {
        if(n == 0)
          continue;
        for(auto leaf : {"/status/latency", "/status/drift", "/status/underruns",
                         "/status/overruns"})
        {
          auto node = ossia::net::find_node(root, std::string(dir) + leaf);
          CAPTURE(dir, leaf);
          REQUIRE(node);
          CHECK(node->get_parameter());
        }
      }
      Audio::updateBridgeStatus();

      // The card's thread runs the bridge: a reconnection replaces it cleanly
      QApplication::processEvents();
      REQUIRE(dev.reconnect());
      CHECK(dev.connected());
    }

    // The card's settings are the device's: none reached the application's
    CHECK(savedSettings() == saved);
    auto& main = ctx.settings<Audio::Settings::Model>();
    CHECK(main.getCardIn() != "second");
    CHECK((main.getRate() != 44100 || main.getBufferSize() != 128));
  });
}
