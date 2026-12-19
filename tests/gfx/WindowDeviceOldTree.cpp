// A window device saved by a version that did not have some of its nodes yet
// (show, fullscreen...): once loaded, they are in the explorer too, and what
// the document saved of the nodes it has is kept.
#include "WindowedOutputCommon.hpp"

#include <Device/Node/DeviceNode.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Gfx/WindowDevice.hpp>

#include <core/document/Document.hpp>

#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/value/value.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <catch2/catch_test_macros.hpp>

using namespace Gfx;
using namespace score::test;
using namespace score::test::gfx;

namespace
{
Device::Node savedChild(const QString& name, ossia::value v)
{
  Device::AddressSettings s;
  s.name = name;
  s.value = std::move(v);
  s.ioType = ossia::access_mode::BI;
  return Device::Node{s, nullptr};
}

const Device::Node* child(const Device::Node& n, const QString& name)
{
  for(auto& c : n)
    if(c.displayName() == name)
      return &c;
  return nullptr;
}
}

TEST_CASE(
    "a window device saved without its newer nodes gets them on load",
    "[gfx][window][device][load]")
{
  std::string skip;
  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(!can_present())
    {
      skip = cannot_present_skip_reason();
      return;
    }
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();

    Device::DeviceSettings set;
    set.name = QStringLiteral("Win");
    set.protocol = WindowProtocolFactory::static_concreteKey();
    WindowSettings ws;
    ws.mode = WindowMode::Single;
    set.deviceSpecificSettings = QVariant::fromValue(ws);

    // What an older version saved: no show, no fullscreen
    Device::Node saved{set, nullptr};
    saved.push_back(savedChild("title", std::string{"Saved title"}));
    saved.push_back(savedChild("rendersize", ossia::vec2f{320.f, 240.f}));

    // As a document being loaded does
    plug.updateProxy.loadDevice(saved);

    const Device::Node* dev{};
    for(auto& d : plug.rootNode())
      if(d.displayName() == "Win")
        dev = &d;
    REQUIRE(dev);

    // The nodes it did not have
    CHECK(child(*dev, "show"));
    CHECK(child(*dev, "fullscreen"));
    CHECK(child(*dev, "fps"));

    // The saved ones, once each, as saved
    int titles = 0;
    for(auto& c : *dev)
      titles += c.displayName() == "title";
    CHECK(titles == 1);
    auto title = child(*dev, "title");
    REQUIRE(title);
    CHECK(title->get<Device::AddressSettings>().value == ossia::value{std::string{"Saved title"}});
    auto rs = child(*dev, "rendersize");
    REQUIRE(rs);
    CHECK(rs->get<Device::AddressSettings>().value == ossia::value{ossia::vec2f{320.f, 240.f}});
  });
  if(!skip.empty())
    SKIP(skip);
}
