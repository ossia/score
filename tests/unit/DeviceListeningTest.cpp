// The device explorer listens to exactly what it shows: the children of every
// unfolded node, and nothing else - across the device's tree being re-explored
// (which swaps its nodes in place) and its settings being edited.

#include "FakeDeviceProtocol.hpp"

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/Commands/Update/UpdateDeviceSettings.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/DeviceExplorerView.hpp>
#include <Explorer/Explorer/DeviceExplorerWidget.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>

#include <core/document/Document.hpp>

#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>

#include <QApplication>
#include <QElapsedTimer>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <set>
#include <string>
#include <thread>

using namespace score::test::fake;

namespace
{
void spin(int ms)
{
  QElapsedTimer t;
  t.start();
  do
  {
    QApplication::processEvents(QEventLoop::AllEvents, 5);
  } while(t.elapsed() < ms);
}

std::set<std::string> listened(Device::DeviceInterface& dev)
{
  std::set<std::string> out;
  for(const auto& a : dev.listening())
    out.insert(a.path.join('/').toStdString());
  return out;
}

using Names = std::set<std::string>;

struct Fixture
{
  score::Document* doc{};
  Explorer::DeviceDocumentPlugin* plug{};
  Explorer::DeviceExplorerWidget* widget{};

  explicit Fixture(const score::GUIApplicationContext& ctx)
  {
    g_opts = {};
    registerFakeProtocol(ctx);

    doc = score::test::new_document(ctx);
    REQUIRE(doc);
    plug = &doc->context().plugin<Explorer::DeviceDocumentPlugin>();

    widget = Explorer::findDeviceExplorerWidgetInstance(ctx);
    REQUIRE(widget);
    spin(20);
  }

  void submit(score::Command* cmd)
  {
    CommandDispatcher<>{doc->context().commandStack}.submit(cmd);
  }

  Device::Node* deviceNode(const QString& name) const
  {
    for(auto& n : plug->rootNode())
      if(n.get<Device::DeviceSettings>().name == name)
        return &n;
    return nullptr;
  }

  QModelIndex viewIndex(Device::Node& n)
  {
    return widget->proxyIndex(plug->explorer().modelIndexFromNode(n, 0));
  }

  void setExpanded(Device::Node& n, bool b)
  {
    widget->view()->setExpanded(viewIndex(n), b);
    spin(10);
  }
  bool isExpanded(Device::Node& n) { return widget->view()->isExpanded(viewIndex(n)); }

  Device::Node* child(Device::Node& parent, const QString& name)
  {
    for(auto& c : parent)
      if(c.displayName() == name)
        return &c;
    return nullptr;
  }
};
}

TEST_CASE("Unfolding a device listens to its children and folding stops", "[deviceexplorer][listening][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    f.submit(new Explorer::Command::LoadDevice{*f.plug, fakeSettings("cam", {"pan", "tilt"})});
    spin(20);

    auto dev = f.plug->list().findDevice("cam");
    REQUIRE(dev);
    auto node = f.deviceNode("cam");
    REQUIRE(node);

    CHECK(listened(*dev).empty());
    f.setExpanded(*node, true);
    CHECK(listened(*dev) == Names{"pan", "tilt"});
    f.setExpanded(*node, false);
    CHECK(listened(*dev).empty());
  });
}

TEST_CASE("Re-exploring a device keeps it unfolded and listened to", "[deviceexplorer][listening][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    f.submit(new Explorer::Command::LoadDevice{*f.plug, fakeSettings("cam", {"pan", "tilt"})});
    spin(20);
    auto dev = f.plug->list().findDevice("cam");
    auto node = f.deviceNode("cam");
    REQUIRE(dev);
    REQUIRE(node);

    f.setExpanded(*node, true);
    REQUIRE(listened(*dev) == Names{"pan", "tilt"});

    // A remote namespace: what the host has replaces what was replayed
    g_opts.remoteAuthoritative = true;

    // Edit: the tree is re-explored and swapped in place
    f.submit(new Explorer::Command::UpdateDeviceSettings{
        *f.plug, "cam", fakeSettings("cam", {"pan", "zoom"})});
    spin(40);

    node = f.deviceNode("cam");
    REQUIRE(node);
    CHECK(f.isExpanded(*node));
    // Listening follows what is shown now: pan and zoom, not tilt
    CHECK(listened(*dev) == Names{"pan", "zoom"});

    // Folded device: editing must not start listening to anything
    f.setExpanded(*node, false);
    CHECK(listened(*dev).empty());
    f.submit(new Explorer::Command::UpdateDeviceSettings{
        *f.plug, "cam", fakeSettings("cam", {"pan", "focus"})});
    spin(40);
    CHECK(listened(*dev).empty());
    CHECK(!f.isExpanded(*f.deviceNode("cam")));
  });
}

TEST_CASE("Nodes that leave the tree are no longer listened to", "[deviceexplorer][listening][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    f.submit(new Explorer::Command::LoadDevice{*f.plug, fakeSettings("cam", {"pan", "tilt"})});
    spin(20);
    auto dev = f.plug->list().findDevice("cam");
    auto node = f.deviceNode("cam");
    REQUIRE(dev);
    REQUIRE(node);
    f.setExpanded(*node, true);
    REQUIRE(dev->listeningRequests().size() == 2);

    // The device's tree is replaced by one without "tilt": the request for it
    // goes away with the row, it is not brought back by a later rebuild.
    Device::Node replacement{fakeSettings("cam", {"pan"}), nullptr};
    Device::AddressSettings as;
    as.name = "pan";
    as.value = ossia::value{0};
    as.ioType = ossia::access_mode::BI;
    replacement.push_back(Device::Node{as, nullptr});
    f.plug->explorer().replaceDevice(std::move(replacement));
    spin(20);

    CHECK(listened(*dev) == Names{"pan"});
    CHECK(dev->listeningRequests().size() == 1);
  });
}

namespace
{
//! A listener of a device's values that takes its time with those of one address
struct SlowListener
{
  QString slowName;
  std::chrono::milliseconds duration{20};
  std::atomic_bool inside{false};
  std::atomic_int calls{0};
  void onValue(const State::Address& a, const ossia::value&)
  {
    if(a.path.size() != 1 || a.path[0] != slowName)
      return;
    inside = true;
    std::this_thread::sleep_for(duration);
    calls++;
    inside = false;
  }
};

struct CountingListener
{
  std::atomic_int calls{0};
  void onValue(const State::Address&, const ossia::value&) { calls++; }
};

ossia::net::parameter_base& parameterOf(Device::DeviceInterface& dev, const char* path)
{
  auto* node = ossia::net::find_node(dev.getDevice()->get_root_node(), path);
  REQUIRE(node);
  REQUIRE(node->get_parameter());
  return *node->get_parameter();
}
}

TEST_CASE(
    "A value listener disconnected while a device's thread calls it is not called "
    "once disconnecting returns",
    "[device][listening][threads]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    f.submit(new Explorer::Command::LoadDevice{*f.plug, fakeSettings("cam", {"pan"})});
    spin(20);
    auto dev = f.plug->list().findDevice("cam");
    REQUIRE(dev);
    REQUIRE(dev->getDevice());
    const State::Address pan{"cam", {"pan"}};
    dev->setListening(pan, true, false);
    auto& param = parameterOf(*dev, "/pan");

    // The device's thread sends all along, the listener is disconnected and
    // destroyed meanwhile, several times
    std::atomic_bool run{true};
    std::thread sender{[&] {
      int i = 0;
      while(run.load())
        param.push_value(i++);
    }};
    for(int k = 0; k < 5; k++)
    {
      auto listener = std::make_unique<SlowListener>();
      listener->slowName = "pan";
      dev->connectValueUpdated<&SlowListener::onValue>(*listener);
      QElapsedTimer t;
      t.start();
      while(!listener->inside.load() && t.elapsed() < 2000)
        std::this_thread::yield();
      REQUIRE(listener->inside.load());

      dev->disconnectValueUpdated<&SlowListener::onValue>(*listener);
      CHECK(!listener->inside.load());
      const int calls = listener->calls.load();
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      CHECK(listener->calls.load() == calls);
    }
    run = false;
    sender.join();
    dev->setListening(pan, false);
  });
}

TEST_CASE(
    "A device's thread calls its value listeners without waiting while the GUI "
    "waits in a disconnect for a listener still running",
    "[device][listening][threads][nonblocking]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    f.submit(
        new Explorer::Command::LoadDevice{*f.plug, fakeSettings("cam", {"pan", "tilt"})});
    spin(20);
    auto dev = f.plug->list().findDevice("cam");
    REQUIRE(dev);
    REQUIRE(dev->getDevice());
    const State::Address pan{"cam", {"pan"}};
    const State::Address tilt{"cam", {"tilt"}};
    dev->setListening(pan, true, false);
    dev->setListening(tilt, true, false);
    auto& panParam = parameterOf(*dev, "/pan");
    auto& tiltParam = parameterOf(*dev, "/tilt");

    SlowListener slow;
    slow.slowName = "pan";
    slow.duration = std::chrono::milliseconds(300);
    CountingListener fast;
    dev->connectValueUpdated<&SlowListener::onValue>(slow);
    dev->connectValueUpdated<&CountingListener::onValue>(fast);

    // One device thread is inside the slow listener for a while
    std::thread inSlow{[&] { panParam.push_value(1); }};
    QElapsedTimer t;
    t.start();
    while(!slow.inside.load() && t.elapsed() < 2000)
      std::this_thread::yield();
    REQUIRE(slow.inside.load());

    // Another one keeps sending while the GUI waits for the slow listener
    std::atomic_bool run{true};
    std::atomic<int64_t> longestCall{0};
    std::atomic_int sent{0};
    std::thread sender{[&] {
      int i = 0;
      while(run.load())
      {
        const auto t0 = std::chrono::steady_clock::now();
        tiltParam.push_value(i++);
        const auto took = std::chrono::duration_cast<std::chrono::microseconds>(
                              std::chrono::steady_clock::now() - t0)
                              .count();
        if(took > longestCall.load())
          longestCall = took;
        sent++;
      }
    }};

    t.restart();
    const int fastBefore = fast.calls.load();
    dev->disconnectValueUpdated<&SlowListener::onValue>(slow);
    const auto waited = t.elapsed();
    const int fastDuring = fast.calls.load() - fastBefore;
    run = false;
    sender.join();
    inSlow.join();

    // The GUI did wait for the slow listener; nothing else did
    CHECK(waited >= 100);
    CHECK(!slow.inside.load());
    CHECK(slow.calls.load() == 1);
    CHECK(fastDuring > 0);
    CHECK(sent.load() > 0);
    // Far below the 300 ms the slow listener holds its thread
    CHECK(longestCall.load() < 50'000);

    dev->disconnectValueUpdated<&CountingListener::onValue>(fast);
    dev->setListening(pan, false);
    dev->setListening(tilt, false);
  });
}
