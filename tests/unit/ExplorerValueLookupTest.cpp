// The values a device reports reach the node of their address in the
// explorer, however many siblings it has, and only while it has that address.
//
// What has to hold:
//  - a value updates the node the address names, as a search through the
//    names of its parents finds it;
//  - once a node is renamed, removed, its device renamed or its children
//    replaced, a value for its former address updates nothing and its new
//    address finds it.

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/DeviceSettings.hpp>

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>

#include <core/document/Document.hpp>

#include <QElapsedTimer>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <limits>

namespace
{
State::Address addr(const QString& dev, const QString& group, const QString& leaf)
{
  return State::Address{dev, {group, leaf}};
}

//! A device "dev" with /g/0 ... /g/<count-1>, holding 0
Device::Node makeTree(const QString& name, int count)
{
  Device::DeviceSettings ds;
  ds.name = name;
  Device::Node dev{ds, nullptr};
  Device::AddressSettings g;
  g.name = "g";
  auto& group = dev.emplace_back(g, &dev);
  for(int i = 0; i < count; i++)
  {
    Device::AddressSettings leaf;
    leaf.name = QString::number(i);
    leaf.value = 0;
    group.emplace_back(leaf, &group);
  }
  return dev;
}

const ossia::value& valueOf(const Device::Node& n)
{
  return n.get<Device::AddressSettings>().value;
}
}

TEST_CASE(
    "A value reported for an address updates the node it names",
    "[deviceexplorer][values]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto& explorer = plug.explorer();
    auto& proxy = plug.updateProxy;
    explorer.addDevice(makeTree("dev", 200));
    auto& root = plug.rootNode();
    const auto node = [&](const State::Address& a) {
      return Device::try_getNodeFromAddress(root, a);
    };
    const auto update = [&](const State::Address& a, int v) {
      proxy.updateLocalValue(State::AddressAccessor{a}, ossia::value{v});
    };

    // The node of each address, the same as a search finds
    for(int i = 0; i < 200; i += 7)
    {
      const auto a = addr("dev", "g", QString::number(i));
      CHECK(explorer.findNode(a) == node(a));
      update(a, 1000 + i);
      CHECK(valueOf(*node(a)) == ossia::value{1000 + i});
    }
    CHECK(explorer.findNode(addr("dev", "g", "nope")) == nullptr);
    CHECK(explorer.findNode(addr("other", "g", "0")) == nullptr);

    // Renamed: the former address updates nothing, the new one the node
    {
      const auto before = addr("dev", "g", "150");
      update(before, 1);
      auto* n = node(before);
      REQUIRE(n);
      auto settings = n->get<Device::AddressSettings>();
      settings.name = "renamed";
      explorer.updateAddress(n, settings);
      CHECK(explorer.findNode(before) == nullptr);
      update(before, 2);
      CHECK(valueOf(*n) == ossia::value{1});
      update(addr("dev", "g", "renamed"), 3);
      CHECK(valueOf(*n) == ossia::value{3});

      // Another node given the former name is the one it names now
      auto* other = node(addr("dev", "g", "151"));
      REQUIRE(other);
      settings = other->get<Device::AddressSettings>();
      settings.name = "150";
      explorer.updateAddress(other, settings);
      update(before, 4);
      CHECK(valueOf(*other) == ossia::value{4});
      CHECK(valueOf(*n) == ossia::value{3});
    }

    // Removed after a value reached it: found no more
    {
      const auto gone = addr("dev", "g", "42");
      update(gone, 5);
      proxy.removeLocalNode(gone);
      CHECK(node(gone) == nullptr);
      CHECK(explorer.findNode(gone) == nullptr);
      update(gone, 6);
      // Added again: found
      Device::AddressSettings leaf;
      leaf.name = "42";
      leaf.value = 0;
      auto* group = node(State::Address{"dev", {"g"}});
      REQUIRE(group);
      proxy.addLocalAddress(*group, leaf, 0);
      update(gone, 7);
      REQUIRE(node(gone));
      CHECK(valueOf(*node(gone)) == ossia::value{7});
    }

    // The device's children replaced by the same names: the new nodes
    {
      const auto a = addr("dev", "g", "10");
      update(a, 8);
      REQUIRE(explorer.replaceDevice(makeTree("dev", 20)));
      update(a, 9);
      REQUIRE(node(a));
      CHECK(valueOf(*node(a)) == ossia::value{9});
      CHECK(explorer.findNode(addr("dev", "g", "150")) == nullptr);
    }

    // The device renamed: its former name finds nothing
    {
      const auto a = addr("dev", "g", "3");
      update(a, 10);
      auto settings = node(State::Address{"dev", {}})->get<Device::DeviceSettings>();
      settings.name = "renamed";
      explorer.updateDevice("dev", settings);
      CHECK(explorer.findNode(a) == nullptr);
      const auto now = addr("renamed", "g", "3");
      update(now, 11);
      REQUIRE(node(now));
      CHECK(valueOf(*node(now)) == ossia::value{11});
    }
  });
}

TEST_CASE(
    "The node of an address is found without going through its siblings",
    "[deviceexplorer][values][bench]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& explorer = doc->context().plugin<Explorer::DeviceDocumentPlugin>().explorer();
    constexpr int count = 5000;
    explorer.addDevice(makeTree("dev", count));
    const auto first = addr("dev", "g", "0");
    const auto last = addr("dev", "g", QString::number(count - 1));
    REQUIRE(explorer.findNode(first));
    REQUIRE(explorer.findNode(last));

    // The best of a few rounds, each address in turn: a search through the
    // names of the siblings costs thousands of times more for the last one
    const auto time = [&](const State::Address& a) {
      QElapsedTimer t;
      t.start();
      std::size_t found = 0;
      for(int i = 0; i < 20000; i++)
        found += explorer.findNode(a) != nullptr;
      REQUIRE(found == 20000);
      return t.nsecsElapsed();
    };
    qint64 tFirst = std::numeric_limits<qint64>::max();
    qint64 tLast = tFirst;
    for(int round = 0; round < 5; round++)
    {
      tFirst = std::min(tFirst, time(first));
      tLast = std::min(tLast, time(last));
    }
    INFO("first " << tFirst / 20000 << " ns, last " << tLast / 20000 << " ns");
    CHECK(tLast < 4 * tFirst);
  });
}
