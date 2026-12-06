// The HID protocol's device browser entry lists the machine's HID devices.
//
// On Linux the list is checked against an independent walk of
// /sys/class/hidraw, so a bug in the enumeration helpers cannot make the test
// agree with them. On macOS and Windows, where the keyboard and mouse are HID
// devices, it must at least list one.

#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Protocols/HID/HIDSpecificSettings.hpp>

#include <core/document/Document.hpp>

#include <QDir>
#include <QSet>
#include <QStringList>

#include <algorithm>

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
      e->enumerate([&](const QString& label, const Device::DeviceSettings& s) {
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
    if(e.category != "Other" && !kind.isEmpty())
      CHECK_FALSE(e.label.contains(kind));
    const bool anonymous = it->product.empty() && it->vendor_id == 0 && it->product_id == 0;
    if(!kind.isEmpty() && !anonymous)
      CHECK(e.settings.name.contains(kind));
  }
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
#endif
