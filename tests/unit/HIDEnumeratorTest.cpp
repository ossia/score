// The HID protocol's device browser entry lists the machine's HID devices.
//
// On Linux the list is checked against an independent walk of
// /sys/class/hidraw, so a bug in the enumeration helpers cannot make the test
// agree with them. On macOS and Windows, where the keyboard and mouse are HID
// devices, it must at least list one.

#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Protocols/HID/HIDProtocolFactory.hpp>
#include <Protocols/HID/HIDSpecificSettings.hpp>

#include <ossia/protocols/hid/hid_device.hpp>

#include <core/document/Document.hpp>

#include <QDir>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <map>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#if defined(__linux__)
#include <fcntl.h>
#include <unistd.h>
#endif

#if defined(OSSIA_PROTOCOL_HID)
namespace
{
//! The uuid of Protocols::HIDProtocolFactory, spelled out: saved scores refer
//! to it.
constexpr UuidKey<Device::ProtocolFactory> hid_protocol_key()
{
  return UuidKey<Device::ProtocolFactory>{"68e15f6d-0aa3-455a-8442-c77c0931c1f2"};
}

struct entry
{
  QString category;
  QString label;
  Device::DeviceSettings settings;
};

struct listing
{
  int entries{};
  bool allHid{true};
  QStringList categories;
  QSet<QString> paths;
  QSet<QString> labels;
  std::vector<entry> all;
  std::map<QString, QStringList> order;
  std::map<QString, QStringList> pinned;
  std::vector<entry> defaults;
};

//! Which browser category a top-level collection belongs to, from the HID
//! usage tables.
QString expectedCategory(uint16_t page, uint16_t usage)
{
  if(page >= 0xFF00)
    return "Vendor-specific";
  if(page == 0x01 && (usage == 0x06 || usage == 0x07))
    return "Keyboards";
  if(page == 0x01 && (usage == 0x01 || usage == 0x02))
    return "Mice and pointers";
  if((page == 0x01 && (usage == 0x04 || usage == 0x05 || usage == 0x08)) || page == 0x02
     || page == 0x05)
    return "Game controllers";
  if(page == 0x0C)
    return "Consumer controls";
  if(page == 0x0D)
    return "Pens and touch";
  if(page == 0x59)
    return "Lighting";
  return "Other";
}

std::string joined(const QSet<QString>& s)
{
  QStringList l{s.begin(), s.end()};
  l.sort();
  return l.join(", ").toStdString();
}

listing listHidDevices()
{
  listing out;
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);

    auto* factory = ctx.interfaces<Device::ProtocolFactoryList>().get(hid_protocol_key());
    REQUIRE(factory != nullptr);

    for(auto& [category, e] : factory->getEnumerators(doc->context()))
    {
      REQUIRE(e != nullptr);
      out.categories.push_back(category);
      out.pinned[category] = e->pinned();
      e->enumerate([&](const QString& label, const Device::DeviceSettings& s) {
        out.order[category].push_back(label);
        if(s.deviceSpecificSettings.value<Protocols::HIDSpecificSettings>().defaultDevice
           != Protocols::HIDDefault::None)
        {
          out.defaults.push_back({category, label, s});
          return;
        }
        ++out.entries;
        if(label.isEmpty() || s.protocol != hid_protocol_key())
          out.allHid = false;
        out.labels.insert(category + "/" + label);
        out.all.push_back({category, label, s});
        out.paths.insert(
            s.deviceSpecificSettings.value<Protocols::HIDSpecificSettings>().path);
      });
      delete e;
    }
  });
  return out;
}

#if defined(__linux__)
//! The hidraw nodes this user can open, read straight out of sysfs and /dev.
QSet<QString> openableHidraw()
{
  QSet<QString> out;
  QDir sys{"/sys/class/hidraw"};
  for(const auto& name : sys.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::System))
  {
    const QString dev = "/dev/" + name;
    const int fd = ::open(dev.toLocal8Bit().constData(), O_RDWR | O_CLOEXEC);
    if(fd < 0)
      continue;
    ::close(fd);
    out.insert(dev);
  }
  return out;
}
#endif
}

TEST_CASE("The HID browser has one category per kind of device", "[hid]")
{
  auto l = listHidDevices();
  l.categories.sort();
  CHECK(
      l.categories.join(", ").toStdString()
      == "Consumer controls, Game controllers, Keyboards, Lighting, Mice and pointers, "
         "Other, Pens and touch, Vendor-specific");
}

TEST_CASE("The HID browser lists the default keyboard and mouse first", "[hid]")
{
  const auto l = listHidDevices();
  REQUIRE(l.defaults.size() == 2);

  const auto& kb = l.defaults[0];
  CHECK(kb.category == "Keyboards");
  CHECK(kb.label == "Default Keyboard");
  CHECK(kb.settings.name == "Keyboard");
  CHECK(kb.settings.protocol == hid_protocol_key());
  CHECK(
      kb.settings.deviceSpecificSettings.value<Protocols::HIDSpecificSettings>().defaultDevice
      == Protocols::HIDDefault::Keyboard);

  const auto& mouse = l.defaults[1];
  CHECK(mouse.category == "Mice and pointers");
  CHECK(mouse.label == "Default Mouse");
  CHECK(mouse.settings.name == "Mouse");
  CHECK(
      mouse.settings.deviceSpecificSettings.value<Protocols::HIDSpecificSettings>()
          .defaultDevice
      == Protocols::HIDDefault::Mouse);

  for(const auto& [category, labels] : l.order)
  {
    INFO(category.toStdString());
    if(category == "Keyboards")
    {
      CHECK(labels.front() == "Default Keyboard");
      CHECK(l.pinned.at(category) == QStringList{"Default Keyboard"});
    }
    else if(category == "Mice and pointers")
    {
      CHECK(labels.front() == "Default Mouse");
      CHECK(l.pinned.at(category) == QStringList{"Default Mouse"});
    }
    else
    {
      CHECK(l.pinned.at(category).isEmpty());
    }
  }
}

TEST_CASE("Each HID device is listed under its kind", "[hid][device]")
{
  const auto l = listHidDevices();
  if(l.all.empty())
    SKIP("no HID device listed");

  const auto devices = ossia::net::hid_enumerate();
  for(const auto& e : l.all)
  {
    const auto s = e.settings.deviceSpecificSettings.value<Protocols::HIDSpecificSettings>();
    auto it = std::find_if(devices.begin(), devices.end(), [&](const auto& d) {
      return QString::fromStdString(d.path) == s.path;
    });
    INFO(e.category.toStdString() << " / " << e.label.toStdString());
    REQUIRE(it != devices.end());
    CHECK(e.category == expectedCategory(it->usage_page, it->usage));

    const auto kind = QString::fromStdString(it->kind());
    const auto twins = std::count_if(devices.begin(), devices.end(), [&](const auto& d) {
      return d.product == it->product && d.serial == it->serial
             && (!d.product.empty()
                 || (d.vendor_id == it->vendor_id && d.product_id == it->product_id));
    });
    if(twins == 1 && !kind.isEmpty())
    {
      const auto inProduct = QString::fromStdString(it->product).count(kind);
      CHECK(e.label.count(kind) == inProduct);
      CHECK(e.settings.name.count(kind) == inProduct);
    }
  }

  QSet<QString> names;
  for(const auto& e : l.all)
    names.insert(e.settings.name);
  CHECK(names.size() == qsizetype(l.all.size()));
}

#if defined(__linux__)
TEST_CASE("The HID browser lists every HID device the user can open", "[hid][device]")
{
  const auto expected = openableHidraw();
  if(expected.isEmpty())
    SKIP("no HID device this user can open");

  const auto l = listHidDevices();
  INFO("openable: " << joined(expected));
  INFO("listed: " << joined(l.paths));
  CHECK(l.entries > 0);
  CHECK(l.allHid);
  CHECK(l.labels.size() == l.entries);
  CHECK(l.paths.size() == l.entries);
  for(const auto& dev : expected)
  {
    INFO(dev.toStdString());
    CHECK(l.paths.contains(dev));
  }
}
#else
TEST_CASE("The HID browser lists at least one HID device", "[hid][device]")
{
  const auto l = listHidDevices();
  INFO("listed: " << joined(l.paths));
  CHECK(l.entries > 0);
  CHECK(l.allHid);
  CHECK(l.labels.size() == l.entries);
}
#endif

TEST_CASE("HID device names add the kind only to tell devices apart", "[hid]")
{
  auto device = [](std::string product, uint16_t page, uint16_t usage, std::string path,
                   std::string serial = {}) {
    ossia::net::hid_device_info d;
    d.path = std::move(path);
    d.product = std::move(product);
    d.vendor_id = 0x046d;
    d.product_id = 0xc52b;
    d.usage_page = page;
    d.usage = usage;
    d.serial = std::move(serial);
    return d;
  };
  auto names = [](std::vector<ossia::net::hid_device_info> devices) {
    return Protocols::hidDeviceNames(devices).join(" | ").toStdString();
  };

  CHECK(names({device("USB Receiver", 0x01, 0x02, "a")}) == "USB Receiver");
  CHECK(names({device("USB Receiver", 0x01, 0x02, "a", "AB12")}) == "USB Receiver (AB12)");
  CHECK(
      names({device("USB Receiver", 0x01, 0x02, "a"), device("Keyboard", 0x01, 0x06, "b")})
      == "USB Receiver | Keyboard");
  CHECK(
      names(
          {device("USB Receiver", 0x01, 0x06, "a"), device("USB Receiver", 0x01, 0x02, "b"),
           device("Keyboard", 0x01, 0x06, "c")})
      == "USB Receiver (keyboard) | USB Receiver (mouse) | Keyboard");
  CHECK(
      names(
          {device("USB Receiver", 0x01, 0x06, "a", "AB12"),
           device("USB Receiver", 0x0C, 0x01, "b", "AB12")})
      == "USB Receiver (keyboard, AB12) | USB Receiver (consumer control, AB12)");
  CHECK(
      names({device("Pad", 0x0F, 0x01, "a"), device("Pad", 0x0F, 0x02, "b")})
      == "Pad [usage 000f:0001] | Pad [usage 000f:0002]");
  CHECK(
      names({device("Keyboard", 0x01, 0x06, "a"), device("Keyboard", 0x01, 0x06, "b")})
      == "Keyboard (a) | Keyboard (b)");
  CHECK(
      names(
          {device("Keyboard", 0x01, 0x06, "a"), device("Keyboard", 0x01, 0x06, "b"),
           device("Keyboard", 0x01, 0x02, "c")})
      == "Keyboard (a) | Keyboard (b) | Keyboard (mouse)");
}

TEST_CASE("HID device names say what each collection is", "[hid]")
{
  auto name = [](uint16_t page, uint16_t usage, int iface = -1, std::string serial = {}) {
    ossia::net::hid_device_info d;
    d.path = "p";
    d.product = "USB Receiver";
    d.vendor_id = 0x046d;
    d.product_id = 0xc52b;
    d.usage_page = page;
    d.usage = usage;
    d.interface_number = iface;
    d.serial = std::move(serial);
    return d.display_name();
  };

  CHECK(name(0x01, 0x06, 0) == "USB Receiver (keyboard)");
  CHECK(name(0x01, 0x02, 1) == "USB Receiver (mouse)");
  CHECK(name(0x01, 0x05) == "USB Receiver (gamepad)");
  CHECK(name(0x01, 0x80) == "USB Receiver (system control)");
  CHECK(name(0x0C, 0x01) == "USB Receiver (consumer control)");
  CHECK(name(0xFF00, 0x04, 2) == "USB Receiver (vendor ff00)");
  CHECK(name(0x59, 0x01, 1) == "USB Receiver (lamp array)");
  CHECK(name(0x01, 0x06, 0, "AB12") == "USB Receiver (keyboard, AB12)");
  CHECK(name(0x0F, 0x01, 3) == "USB Receiver #3");
  CHECK(name(0x0F, 0x01, 3, "AB12") == "USB Receiver (AB12) #3");
}
#endif
