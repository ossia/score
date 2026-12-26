// The Avahi daemon runs but the system bus refuses the connection, as in a
// sandbox: what is found on the network is missing, the rest of the protocols
// works.
#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Protocols/OSC/OSCSpecificSettings.hpp>

#include <core/document/Document.hpp>

#include <QElapsedTimer>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Recording.hpp>
#include <servus/servus.h>

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <thread>

namespace
{
//! A system bus which hangs up on whoever connects, after some time
struct ClosedBus
{
  QTemporaryDir dir;
  int fd{::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0)};
  std::atomic_int connections{};
  std::atomic_int delay_ms{};
  std::atomic_bool running{true};
  std::thread thread;

  // Before anything of the process connects to the real one
  ClosedBus()
  {
    const auto path = dir.filePath("bus").toStdString();
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    qputenv("DBUS_SYSTEM_BUS_ADDRESS", QByteArray::fromStdString("unix:path=" + path));
    if(::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0
       || ::listen(fd, 16) != 0)
      return;
    thread = std::thread{[this] {
      while(running)
      {
        pollfd p{.fd = fd, .events = POLLIN, .revents = 0};
        if(::poll(&p, 1, 20) <= 0)
          continue;
        const int client = ::accept(fd, nullptr, nullptr);
        if(client < 0)
          continue;
        connections++;
        std::this_thread::sleep_for(std::chrono::milliseconds{delay_ms});
        ::close(client);
      }
    }};
  }

  ~ClosedBus()
  {
    running = false;
    if(thread.joinable())
      thread.join();
    ::close(fd);
  }
} bus;

void requireAvahi()
{
  const int before = bus.connections;
  try
  {
    const servus::Servus service{"_score-test._udp"};
  }
  catch(const std::exception&)
  {
    REQUIRE(bus.connections > before);
    return;
  }
  SKIP("Avahi is not installed or its daemon does not run");
}

Device::ProtocolFactory* protocol(const score::GUIApplicationContext& ctx, const char* name)
{
  for(auto& f : ctx.interfaces<Device::ProtocolFactoryList>())
    if(f.prettyName() == name)
      return &f;
  return nullptr;
}

void destroy(Device::DeviceEnumerators& found)
{
  for(auto& [category, enumerator] : found)
    delete enumerator;
  found.clear();
}

//! An OSC device announced over Bonjour
std::unique_ptr<Device::DeviceInterface> announcedDevice(
    const score::GUIApplicationContext& ctx, const score::Document& doc,
    ossia::net::udp_configuration udp)
{
  auto* const fact = protocol(ctx, "OSC");
  REQUIRE(fact);
  auto settings = fact->defaultSettings();
  settings.name = "announced";
  Protocols::OSCSpecificSettings osc;
  osc.configuration.transport = std::move(udp);
  osc.bonjour = true;
  settings.deviceSpecificSettings = QVariant::fromValue(osc);

  const auto& plugin = doc.context().plugin<Explorer::DeviceDocumentPlugin>();
  return std::unique_ptr<Device::DeviceInterface>{
      fact->makeDevice(settings, plugin, doc.context())};
}

//! What fills in the tree of a device waits for this signal
void checkOpens(Device::DeviceInterface& dev)
{
  ossia::net::device_base* created{};
  const auto con = QObject::connect(
      &dev, &Device::DeviceInterface::deviceChanged, &dev,
      [&](auto*, ossia::net::device_base* d) { created = d; });
  CHECK(dev.reconnect());
  CHECK(created);
  CHECK(created == dev.getDevice());
  QObject::disconnect(con);
}
}

TEST_CASE("protocols list their devices without the system bus", "[protocols][zeroconf]")
{
  bus.delay_ms = 0;
  requireAvahi();
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    REQUIRE(protocol(ctx, "OSC"));
    // In one application: the thread of the searches ends with it
    for(const char* name : {"OSC", "OSCQuery", "MQTT", "CoAP"})
    {
      auto* fact = protocol(ctx, name);
      if(!fact)
        continue;
      INFO(name);
      const int before = bus.connections;
      Device::DeviceEnumerators found;
      CHECK_NOTHROW(found = fact->getEnumerators(doc->context()));
      CHECK(!found.empty());
      CHECK(score::test::spin_until([&] { return bus.connections > before; }, 5000));
      score::test::spin(100);
      destroy(found);
      score::test::spin(100);
    }

    // A slow one does not hold the interface
    auto* fact = protocol(ctx, "OSC");
    static constexpr int delay = 2000;
    bus.delay_ms = delay;
    const int before = bus.connections;
    QElapsedTimer clock;
    clock.start();
    Device::DeviceEnumerators found;
    CHECK_NOTHROW(found = fact->getEnumerators(doc->context()));
    CHECK(clock.elapsed() < delay / 2);
    CHECK(score::test::spin_until([&] { return bus.connections > before; }, 5000));

    // Closed while the first of its two searches still connects: the other one
    // does not start
    clock.start();
    destroy(found);
    CHECK(clock.elapsed() < delay / 2);
    score::test::spin(delay + delay / 2);
    CHECK(bus.connections == before + 1);
    bus.delay_ms = 0;
  });
}

TEST_CASE(
    "an OSC device announced over Bonjour opens without the system bus",
    "[protocols][zeroconf]")
{
  bus.delay_ms = 0;
  requireAvahi();
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    ossia::net::udp_configuration udp;
    udp.local = ossia::net::inbound_socket_configuration{"127.0.0.1", 0};
    udp.remote = ossia::net::outbound_socket_configuration{"127.0.0.1", 9};
    const auto dev = announcedDevice(ctx, *doc, udp);
    REQUIRE(dev);
    const int before = bus.connections;
    checkOpens(*dev);
    CHECK(bus.connections > before);
    dev->disconnect();
  });
}

TEST_CASE("an OSC device which only sends is not announced", "[protocols][zeroconf]")
{
  bus.delay_ms = 0;
  requireAvahi();
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    ossia::net::udp_configuration udp;
    udp.remote = ossia::net::outbound_socket_configuration{"127.0.0.1", 9};
    const auto dev = announcedDevice(ctx, *doc, udp);
    REQUIRE(dev);
    const int before = bus.connections;
    checkOpens(*dev);
    CHECK(bus.connections == before);
    dev->disconnect();
  });
}
