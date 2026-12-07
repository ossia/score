#include "WindowedOutputCommon.hpp"

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/GfxContext.hpp>
#include <Gfx/WindowDevice.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/tools/Timers.hpp>

#include <core/document/Document.hpp>

#include <QAction>
#include <QMenu>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <catch2/catch_test_macros.hpp>

using namespace Gfx;
using namespace score::test;
using namespace score::test::gfx;

TEST_CASE(
    "a window device is created when the graph update timer has stalled",
    "[gfx][window][device][watchdog]")
{
  std::string skip;
  bool timerStalled{}, registered{}, created{};
  QStringList menuTexts;

  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(!can_present())
    {
      skip = cannot_present_skip_reason();
      return;
    }
    auto* doc = score::test::new_document(ctx);
    if(!doc)
    {
      skip = "no document delegate";
      return;
    }

    auto& gfx = doc->context().plugin<Gfx::DocumentPlugin>().context;
    if(auto* timer = gfx.graphUpdateTimer())
      timerStalled = QObject::disconnect(timer, nullptr, &gfx, nullptr);
    if(!timerStalled)
      return;
    pump_for(100);

    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    Device::DeviceSettings set;
    set.name = QStringLiteral("Win");
    set.protocol = WindowProtocolFactory::static_concreteKey();
    WindowSettings ws;
    ws.mode = WindowMode::Single;
    set.deviceSpecificSettings = QVariant::fromValue(ws);
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Explorer::Command::LoadDevice{plug, std::move(set)});

    auto* dev = dynamic_cast<WindowDevice*>(plug.list().findDevice(QStringLiteral("Win")));
    registered = dev != nullptr;
    if(!dev)
      return;

    created = pump_until([&] { return dev->window() != nullptr; }, 3000);

    QMenu menu;
    dev->setupContextMenu(menu);
    for(auto* act : menu.actions())
      menuTexts.push_back(act->text());
  });

  if(!skip.empty())
    SKIP(skip);
  REQUIRE(timerStalled);
  REQUIRE(registered);
  INFO("context menu: " << menuTexts.join(QStringLiteral(", ")).toStdString());
  CHECK(created);
  CHECK((menuTexts.contains(QStringLiteral("Show")) || menuTexts.contains(QStringLiteral("Hide"))));
}
