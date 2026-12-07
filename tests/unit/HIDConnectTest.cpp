// HID devices added the way the Device Explorer's browser adds them: each
// one either stays connected or says why it cannot be, and the reports a
// device sends reach its parameters.

#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Protocols/HID/HIDSpecificSettings.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/document/Document.hpp>

#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/value/value_conversion.hpp>
#include <ossia/protocols/hid/hid_default_protocol.hpp>
#include <ossia/protocols/hid/hid_device.hpp>
#include <ossia/protocols/hid/hid_report_descriptor.hpp>

#include <QMetaObject>

#include <algorithm>
#include <map>

#if defined(__linux__)
#include <fcntl.h>
#include <unistd.h>
#endif

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>

#if defined(OSSIA_PROTOCOL_HID)
namespace
{
constexpr UuidKey<Device::ProtocolFactory> hid_protocol_key()
{
  return UuidKey<Device::ProtocolFactory>{"68e15f6d-0aa3-455a-8442-c77c0931c1f2"};
}

struct entry
{
  QString label;
  Device::DeviceSettings settings;
};

std::vector<entry> browserEntries(
    const score::GUIApplicationContext& ctx, const score::Document& doc)
{
  std::vector<entry> out;
  auto* factory = ctx.interfaces<Device::ProtocolFactoryList>().get(hid_protocol_key());
  REQUIRE(factory != nullptr);
  for(auto& [category, e] : factory->getEnumerators(doc.context()))
  {
    e->enumerate([&](const QString& label, const Device::DeviceSettings& s) {
      out.push_back({label, s});
    });
    delete e;
  }
  return out;
}

Device::DeviceInterface*
addDevice(Explorer::DeviceDocumentPlugin& devplug, Device::DeviceSettings s, int i)
{
  s.name = QStringLiteral("hid%1").arg(i);
  CommandDispatcher<> disp{devplug.context().commandStack};
  disp.submit(new Explorer::Command::LoadDevice{devplug, s});
  return devplug.list().findDevice(s.name);
}

QString lastError(Device::DeviceInterface& dev)
{
  QString err;
  REQUIRE(QMetaObject::invokeMethod(
      &dev, "lastError", Qt::DirectConnection, Q_RETURN_ARG(QString, err)));
  return err;
}
}

TEST_CASE(
    "Each HID device added from the browser stays connected or says why it cannot",
    "[hid][device]")
{
  bool any = false;
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& devplug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();

    const auto entries = browserEntries(ctx, *doc);
    any = !entries.empty();

    std::vector<std::pair<QString, Device::DeviceInterface*>> added;
    for(std::size_t i = 0; i < entries.size(); i++)
    {
      auto* dev = addDevice(devplug, entries[i].settings, int(i));
      INFO(entries[i].label.toStdString());
      REQUIRE(dev != nullptr);
      added.emplace_back(entries[i].label, dev);
    }

    std::map<QString, QString> silent;
    for(int sample = 0; sample < 20; sample++)
    {
      score::test::run_events_for(100);
      for(auto& [label, dev] : added)
        if(!dev->connected() && lastError(*dev).isEmpty())
          silent[label] = QStringLiteral("disconnected without a reason after %1 ms")
                              .arg((sample + 1) * 100);
    }

    for(auto& [label, dev] : added)
    {
      const auto err = lastError(*dev);
      INFO(label.toStdString());
      INFO("connected: " << dev->connected() << ", error: " << err.toStdString());
      CHECK(!silent.contains(label));
      if(!dev->connected())
        CHECK(!err.isEmpty());
    }
  });
  if(!any)
    SKIP("no HID device");
}

TEST_CASE("The reports a HID device sends reach its parameters", "[hid][device]")
{
  bool found = false;
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& devplug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();

    // An ASUS Aura LED controller answers a firmware version request (output
    // report 0xEC 0x82) with an input report starting with 0xEC 0x02.
    for(auto& e : browserEntries(ctx, *doc))
    {
      const auto s = e.settings.deviceSpecificSettings.value<Protocols::HIDSpecificSettings>();
      if(s.vendorId != 0x0b05 || s.productId != 0x1939)
        continue;
      found = true;

      auto* dev = addDevice(devplug, e.settings, 0);
      REQUIRE(dev != nullptr);
      INFO(e.label.toStdString());
      REQUIRE(score::test::wait_until([&] { return dev->connected(); }, 3000));
      auto* odev = dev->getDevice();
      REQUIRE(odev != nullptr);
      auto* out = ossia::net::find_node(odev->get_root_node(), "/raw/output");
      auto* in = ossia::net::find_node(odev->get_root_node(), "/raw/input");
      REQUIRE(out);
      REQUIRE(in);
      REQUIRE(in->get_parameter());

      auto answered = [&] {
        const auto v = in->get_parameter()->value();
        const auto* l = v.target<std::vector<ossia::value>>();
        return l && l->size() >= 2 && ossia::convert<int>((*l)[0]) == 0xEC
               && ossia::convert<int>((*l)[1]) == 0x02;
      };
      CHECK(!answered());
      out->get_parameter()->push_value(
          std::vector<ossia::value>{int32_t(0xEC), int32_t(0x82)});
      CHECK(score::test::wait_until(answered, 3000));
      CHECK(dev->connected());
      break;
    }
  });
  if(!found)
    SKIP("no ASUS Aura LED controller");
}

#if defined(__linux__)
TEST_CASE(
    "The default keyboard and mouse read every keyboard and mouse the user can open",
    "[hid][device]")
{
  int tested = 0;
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& devplug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();

    const auto collections = ossia::net::hid_enumerate_collections();
    int i = 0;
    for(auto& e : browserEntries(ctx, *doc))
    {
      const auto s = e.settings.deviceSpecificSettings.value<Protocols::HIDSpecificSettings>();
      if(s.defaultDevice == Protocols::HIDDefault::None)
        continue;

      const auto kind = s.defaultDevice == Protocols::HIDDefault::Keyboard
                            ? ossia::net::hid_default_kind::keyboard
                            : ossia::net::hid_default_kind::mouse;
      std::size_t openable = 0;
      for(const auto& d : ossia::net::hid_default_sources(kind, collections))
      {
        const int fd = ::open(d.path.c_str(), O_RDWR | O_CLOEXEC);
        if(fd < 0)
          continue;
        ::close(fd);
        openable++;
      }

      auto* dev = addDevice(devplug, e.settings, i++);
      INFO(e.label.toStdString());
      REQUIRE(dev != nullptr);
      REQUIRE(score::test::wait_until([&] { return dev->connected(); }, 3000));
      auto* odev = dev->getDevice();
      REQUIRE(odev != nullptr);
      auto* proto = dynamic_cast<ossia::net::hid_default_protocol*>(&odev->get_protocol());
      REQUIRE(proto != nullptr);
      CHECK(proto->kind() == kind);
      CHECK(proto->source_count() == openable);
      if(openable > 0)
      {
        tested++;
        CHECK(lastError(*dev).isEmpty());
      }
      CHECK(ossia::net::find_node(
          odev->get_root_node(), kind == ossia::net::hid_default_kind::keyboard
                                     ? "/input/key/a"
                                     : "/input/button/1"));
    }
  });
  if(tested == 0)
    SKIP("no keyboard or mouse this user can open");
}
#endif

#if defined(_WIN32)
TEST_CASE(
    "Keyboards and mice connect on Windows and expose their keys, buttons and axes",
    "[hid][device]")
{
  int tested = 0;
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& devplug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();

    const auto devices = ossia::net::hid_enumerate();
    const auto entries = browserEntries(ctx, *doc);
    for(std::size_t i = 0; i < entries.size(); i++)
    {
      const auto s
          = entries[i].settings.deviceSpecificSettings.value<Protocols::HIDSpecificSettings>();
      auto it = std::find_if(devices.begin(), devices.end(), [&](const auto& d) {
        return QString::fromStdString(d.path) == s.path;
      });
      if(it == devices.end() || it->usage_page != 0x01
         || (it->usage != 0x02 && it->usage != 0x06))
        continue;
      tested++;

      const bool keyboard = it->usage == 0x06;
      auto* dev = addDevice(devplug, entries[i].settings, int(i));
      INFO(entries[i].label.toStdString());
      REQUIRE(dev != nullptr);
      score::test::run_events_for(500);
      INFO("error: " << lastError(*dev).toStdString());
      REQUIRE(dev->connected());
      CHECK(lastError(*dev).isEmpty());

      auto* odev = dev->getDevice();
      REQUIRE(odev != nullptr);
      auto& root = odev->get_root_node();
      if(keyboard)
      {
        CHECK(ossia::net::find_node(root, "/input/key/a"));
        CHECK(ossia::net::find_node(root, "/input/key/left_shift"));
      }
      else
      {
        CHECK(ossia::net::find_node(root, "/input/x"));
        CHECK(ossia::net::find_node(root, "/input/y"));
        CHECK(ossia::net::find_node(root, "/input/button/1"));

        const auto descriptor = ossia::net::hid::parse_report_descriptor(
            ossia::net::hid_read_report_descriptor(it->path));
        for(const auto& f : descriptor.fields)
        {
          if(f.type != ossia::net::hid::report_type::input || f.is_constant()
             || !f.is_variable())
            continue;
          for(const uint32_t usage : f.usages)
          {
            if(usage != 0x00010038 && usage != 0x000C0238)
              continue;
            const auto address = "/input/" + ossia::net::hid::usage_name(usage);
            INFO(address);
            CHECK(ossia::net::find_node(root, address));
          }
        }
      }
    }
  });
  if(tested == 0)
    SKIP("no keyboard or mouse");
}
#endif
#endif
