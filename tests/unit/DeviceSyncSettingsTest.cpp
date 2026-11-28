// The sync endpoints of a device are saved with its settings, in both formats,
// and settings saved before they existed still load.

#include <Device/Protocol/DeviceSettings.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>

namespace
{
Device::DeviceSettings audioDevice()
{
  using namespace std::literals;
  Device::DeviceSettings s;
  s.name = "audio";
  s.protocol
      = UuidKey<Device::ProtocolFactory>::fromString("2835e6da-9b55-4029-9802-e1c817acbdc1"s);
  return s;
}

Device::DeviceSettings viaDataStream(const Device::DeviceSettings& s)
{
  const QByteArray bytes = DataStreamReader::marshall(s);
  Device::DeviceSettings r;
  DataStream::Deserializer d{bytes};
  d.writeTo(r);
  return r;
}

Device::DeviceSettings viaJson(const Device::DeviceSettings& s)
{
  JSONReader reader;
  reader.readFrom(s);
  const auto doc = readJson(reader.toByteArray());
  Device::DeviceSettings r;
  JSONObject::Deserializer des{doc};
  des.writeTo(r);
  return r;
}
}

TEST_CASE("a device's sync endpoints are saved with it", "[device][sync]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto s = audioDevice();
    s.sync.push_back({"ltc", true, false, {{"channel", "3"}, {"fps", "25"}}});
    s.sync.push_back({"mtc", false, true, {}});

    CHECK(viaDataStream(s) == s);
    CHECK(viaJson(s) == s);

    const auto plain = audioDevice();
    CHECK(viaDataStream(plain) == plain);
    CHECK(viaJson(plain) == plain);

    // Without endpoints, the bytes are those of the format before them
    QByteArray before;
    {
      DataStreamReader w{&before};
      w.m_stream << plain.name << plain.protocol;
      w.insertDelimiter();
    }
    CHECK(DataStreamReader::marshall(plain) == before);
  });
}
