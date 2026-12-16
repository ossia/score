// A HID device saved in a document finds its collection again when its path
// changed (another USB port, a reboot): a receiver exposes a keyboard, a
// mouse, consumer controls and vendor collections with the same vendor,
// product and serial, so the usage page and usage are what tells them apart.

#include <Device/Protocol/DeviceSettings.hpp>

#include <Protocols/HID/HIDDevice.hpp>
#include <Protocols/HID/HIDProtocolFactory.hpp>
#include <Protocols/HID/HIDSpecificSettings.hpp>

#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/serialization/VisitorCommon.hpp>

#include <ossia/protocols/hid/hid_device.hpp>

#include <QJsonDocument>
#include <QJsonObject>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>

namespace
{
ossia::net::hid_device_info
collection(std::string path, int iface, uint16_t page, uint16_t usage)
{
  ossia::net::hid_device_info d;
  d.path = std::move(path);
  d.product = "USB Receiver";
  d.serial = "AB12";
  d.vendor_id = 0x046d;
  d.product_id = 0xc52b;
  d.interface_number = iface;
  d.usage_page = page;
  d.usage = usage;
  return d;
}

std::vector<ossia::net::hid_device_info> receiver(const std::string& port)
{
  return {
      collection(port + "&MI_00", 0, 0x01, 0x06),
      collection(port + "&MI_01&Col01", 1, 0x01, 0x02),
      collection(port + "&MI_01&Col02", 1, 0x0C, 0x01),
      collection(port + "&MI_01&Col03", 1, 0x01, 0x80),
      collection(port + "&MI_02&Col01", 2, 0xFF00, 0x01),
  };
}

Protocols::HIDSpecificSettings specific(const Device::DeviceSettings& s)
{
  return s.deviceSpecificSettings.value<Protocols::HIDSpecificSettings>();
}

QByteArray toJsonInApp(const Device::DeviceSettings& s)
{
  QByteArray r;
  score::test::run_in_app([&](const score::GUIApplicationContext&) { r = toJson(s); });
  return r;
}

//! Saved in a document and loaded back.
Device::DeviceSettings reloaded(const Device::DeviceSettings& s)
{
  Device::DeviceSettings r;
  score::test::run_in_app([&](const score::GUIApplicationContext&) {
    r = fromJson<Device::DeviceSettings>(toJson(s));
  });
  return r;
}

Device::DeviceSettings settingsOf(const ossia::net::hid_device_info& d)
{
  return Protocols::hidDeviceSettings(d, "x");
}
}

TEST_CASE("HID settings keep the collection in JSON and binary", "[hid][settings]")
{
  const auto s = settingsOf(collection("p", 1, 0x0C, 0x01));
  CHECK(specific(s).usagePage == 0x0C);
  CHECK(specific(s).usage == 0x01);

  const auto j = specific(reloaded(s));
  CHECK(j.path == "p");
  CHECK(j.serial == "AB12");
  CHECK(j.interfaceNumber == 1);
  CHECK(j.usagePage == 0x0C);
  CHECK(j.usage == 0x01);

  Protocols::HIDSpecificSettings b;
  score::test::run_in_app([&](const score::GUIApplicationContext&) {
    b = specific(
        score::unmarshall<Device::DeviceSettings>(score::marshall<DataStream>(s)));
  });
  CHECK(b.path == "p");
  CHECK(b.interfaceNumber == 1);
  CHECK(b.usagePage == 0x0C);
  CHECK(b.usage == 0x01);
}

TEST_CASE("HID settings saved without a collection still load", "[hid][settings]")
{
  const auto json = toJsonInApp(settingsOf(collection("/dev/hidraw3", 1, 0x01, 0x02)));
  auto saved = QJsonDocument::fromJson(json).object();
  REQUIRE(saved.contains("UsagePage"));
  REQUIRE(saved.contains("Usage"));
  saved.remove("UsagePage");
  saved.remove("Usage");

  Device::DeviceSettings loaded;
  score::test::run_in_app([&](const score::GUIApplicationContext&) {
    loaded = fromJson<Device::DeviceSettings>(QJsonDocument{saved}.toJson());
  });
  const auto s = specific(loaded);
  CHECK(s.path == "/dev/hidraw3");
  CHECK(s.vendorId == 0x046d);
  CHECK(s.interfaceNumber == 1);
  CHECK(s.usagePage == 0);
  CHECK(s.usage == 0);

  const auto found
      = ossia::net::hid_match_device(receiver("new"), Protocols::hidConfiguration(s));
  REQUIRE(found);
  CHECK(found->path == "new&MI_01&Col01");
}

TEST_CASE("A HID device whose path changed reconnects to the same collection", "[hid]")
{
  const auto before = receiver("old");
  const auto after = receiver("new");
  for(std::size_t i = 0; i < before.size(); i++)
  {
    const auto saved = specific(reloaded(settingsOf(before[i])));
    const auto found
        = ossia::net::hid_match_device(after, Protocols::hidConfiguration(saved));
    INFO(before[i].path);
    REQUIRE(found);
    CHECK(found->path == after[i].path);
    CHECK(found->usage_page == before[i].usage_page);
    CHECK(found->usage == before[i].usage);
  }
}

TEST_CASE("A HID device at its saved path opens there", "[hid]")
{
  const auto devices = receiver("p");
  const auto found = ossia::net::hid_match_device(
      devices, Protocols::hidConfiguration(specific(settingsOf(devices[3]))));
  REQUIRE(found);
  CHECK(found->path == devices[3].path);
}

TEST_CASE("On Linux and macOS one path holds several collections", "[hid]")
{
  std::vector<ossia::net::hid_device_info> devices{
      collection("/dev/hidraw2", 1, 0x01, 0x02),
      collection("/dev/hidraw2", 1, 0x0C, 0x01),
      collection("/dev/hidraw2", 1, 0x01, 0x80),
  };
  const auto saved = specific(settingsOf(collection("/dev/hidraw7", 1, 0x0C, 0x01)));
  const auto found
      = ossia::net::hid_match_device(devices, Protocols::hidConfiguration(saved));
  REQUIRE(found);
  CHECK(found->path == "/dev/hidraw2");
  CHECK(found->usage_page == 0x0C);
}

TEST_CASE("A HID collection that is not there is not replaced by another", "[hid]")
{
  auto devices = receiver("new");
  devices.erase(devices.begin() + 2);
  const auto saved = specific(settingsOf(collection("old&MI_01&Col02", 1, 0x0C, 0x01)));
  CHECK_FALSE(ossia::net::hid_match_device(devices, Protocols::hidConfiguration(saved)));
}

TEST_CASE("The default keyboard and mouse are saved as such", "[hid][settings]")
{
  using Protocols::HIDDefault;
  for(auto d : {HIDDefault::Keyboard, HIDDefault::Mouse})
  {
    const auto s = Protocols::hidDefaultSettings(d);
    REQUIRE(specific(s).defaultDevice == d);
    CHECK(specific(s).path.isEmpty());

    const auto saved = QJsonDocument::fromJson(toJsonInApp(s)).object();
    CHECK(
        saved["Default"].toString()
        == (d == HIDDefault::Keyboard ? QStringLiteral("Keyboard") : QStringLiteral("Mouse")));
    CHECK(saved["Path"].toString().isEmpty());

    const auto j = reloaded(s);
    CHECK(j.name == s.name);
    CHECK(specific(j).defaultDevice == d);
    CHECK(specific(j).path.isEmpty());

    Device::DeviceSettings b;
    score::test::run_in_app([&](const score::GUIApplicationContext&) {
      b = score::unmarshall<Device::DeviceSettings>(score::marshall<DataStream>(s));
    });
    CHECK(specific(b).defaultDevice == d);
    CHECK(specific(b).path.isEmpty());
  }

  CHECK(specific(reloaded(settingsOf(collection("p", 1, 0x01, 0x06)))).defaultDevice
        == HIDDefault::None);
}
