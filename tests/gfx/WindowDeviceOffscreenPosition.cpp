#include "WindowedOutputCommon.hpp"

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/Graph/Window.hpp>
#include <Gfx/WindowDevice.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>

#include <core/document/Document.hpp>

#include <QGuiApplication>
#include <QScreen>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>

using namespace Gfx;
using namespace score::test;
using namespace score::test::gfx;

namespace
{
struct Result
{
  std::string skip;
  bool created{};
  bool titleBarOnAScreen{};
  QRect geometry;
  QRect afterFullScreen;
};

bool title_bar_on_a_screen(const QRect& g)
{
  const QRect titleBar{QPoint{g.x(), g.y() - 24}, QSize{std::min(g.width(), 200), 24}};
  for(const QScreen* s : QGuiApplication::screens())
    if(s->availableGeometry().contains(titleBar))
      return true;
  return false;
}

void push(WindowDevice& dev, std::string_view address, const ossia::value& v)
{
  if(auto* node = ossia::net::find_node(dev.getDevice()->get_root_node(), address))
    if(auto* param = node->get_parameter())
      param->push_value(v);
}

Result open_window_at(ossia::vec2f pos, bool toggleFullScreen = false)
{
  Result r;
  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(!can_present())
    {
      r.skip = cannot_present_skip_reason();
      return;
    }
    auto* doc = score::test::new_document(ctx);
    if(!doc)
    {
      r.skip = "no document delegate";
      return;
    }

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
    if(!dev || !dev->getDevice())
      return;
    push(*dev, "/position", pos);

    r.created = pump_until([&] { return dev->window() != nullptr; }, 3000);
    if(!r.created)
      return;
    pump_for(200);
    r.geometry = dev->window()->geometry();
    r.titleBarOnAScreen = title_bar_on_a_screen(r.geometry);
    if(toggleFullScreen)
    {
      push(*dev, "/fullscreen", true);
      pump_until([&] { return dev->window()->windowStates() & Qt::WindowFullScreen; }, 2000);
      pump_for(200);
      push(*dev, "/fullscreen", false);
      pump_until(
          [&] { return !(dev->window()->windowStates() & Qt::WindowFullScreen); }, 2000);
      pump_for(300);
      r.afterFullScreen = dev->window()->geometry();
    }
  });
  return r;
}
}

TEST_CASE(
    "a window whose saved position is on no screen opens on a screen",
    "[gfx][window][device][position]")
{
  const auto r = open_window_at({-100000.f, -100000.f});
  if(!r.skip.empty())
    SKIP(r.skip);
  REQUIRE(r.created);
  INFO(
      "geometry " << r.geometry.x() << "," << r.geometry.y() << " " << r.geometry.width()
                  << "x" << r.geometry.height());
  CHECK(r.titleBarOnAScreen);
}

TEST_CASE(
    "a window saved at the top edge of a screen opens with its title bar on it",
    "[gfx][window][device][position]")
{
  const auto r = open_window_at({100.f, 0.f});
  if(!r.skip.empty())
    SKIP(r.skip);
  REQUIRE(r.created);
  INFO("geometry " << r.geometry.x() << "," << r.geometry.y());
  CHECK(r.titleBarOnAScreen);
}

TEST_CASE(
    "a window put in full screen then back by its parameter gets its geometry back",
    "[gfx][window][device][fullscreen]")
{
  const auto r = open_window_at({60.f, 80.f}, true);
  if(!r.skip.empty())
    SKIP(r.skip);
  REQUIRE(r.created);
  INFO(
      "before " << r.geometry.x() << "," << r.geometry.y() << " " << r.geometry.width()
                << "x" << r.geometry.height() << " after " << r.afterFullScreen.x() << ","
                << r.afterFullScreen.y() << " " << r.afterFullScreen.width() << "x"
                << r.afterFullScreen.height());
  CHECK(r.afterFullScreen == r.geometry);
}

TEST_CASE(
    "a window whose saved position is on a screen keeps it",
    "[gfx][window][device][position]")
{
  const auto r = open_window_at({40.f, 50.f});
  if(!r.skip.empty())
    SKIP(r.skip);
  REQUIRE(r.created);
  INFO("position " << r.geometry.x() << "," << r.geometry.y());
  CHECK(std::abs(r.geometry.x() - 40) <= 40);
  CHECK(std::abs(r.geometry.y() - 50) <= 40);
}
