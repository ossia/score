#include "WindowedOutputCommon.hpp"

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/Commands/Remove.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Gfx/Settings/Model.hpp>
#include <Gfx/WindowDevice.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/document/Document.hpp>

#include <QColor>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

using namespace Gfx;
using namespace score::test;
using namespace score::test::gfx;
using score::gfx::DisplayWaitPriority;

namespace
{
struct WindowDevices
{
  const score::GUIApplicationContext& ctx;
  score::Document* doc{};
  std::vector<score::gfx::Window*> windows;

  explicit WindowDevices(const score::GUIApplicationContext& ctx, const QString& api)
      : ctx{ctx}
  {
    auto& settings = ctx.settings<Gfx::Settings::Model>();
    settings.setGraphicsApi(api);
    settings.setVSync(true);
    doc = score::test::new_document(ctx);
  }

  ~WindowDevices() { ctx.docManager.forceCloseDocument(ctx, *doc); }

  Explorer::DeviceDocumentPlugin& plugin() const
  {
    return doc->context().plugin<Explorer::DeviceDocumentPlugin>();
  }

  score::gfx::Window* find(int n) const
  {
    auto* d = dynamic_cast<WindowDevice*>(
        plugin().list().findDevice(QStringLiteral("Win%1").arg(n)));
    return d ? d->window() : nullptr;
  }

  bool add(int n)
  {
    Device::DeviceSettings set;
    set.name = QStringLiteral("Win%1").arg(n);
    set.protocol = WindowProtocolFactory::static_concreteKey();
    set.deviceSpecificSettings = QVariant::fromValue(WindowSettings{});
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Explorer::Command::LoadDevice{plugin(), std::move(set)});
    const bool ok = pump_until([&] {
      return find(n) && find(n)->isExposed() && find(n)->swapInterval() != -1;
    }, 5000);
    windows.push_back(find(n));
    return ok;
  }

  std::vector<int> intervals() const
  {
    std::vector<int> res;
    for(auto* w : windows)
      res.push_back(w->swapInterval());
    return res;
  }

  bool draw(score::gfx::GraphicsApi api) const
  {
    const auto expected = api == score::gfx::OpenGL ? QRhi::OpenGLES2 : QRhi::Vulkan;
    for(int n = 1; n <= int(windows.size()); n++)
    {
      auto* d = dynamic_cast<WindowDevice*>(
          plugin().list().findDevice(QStringLiteral("Win%1").arg(n)));
      const auto state
          = d && d->screenNode() ? d->screenNode()->renderState() : nullptr;
      if(!state || !state->rhi || state->rhi->backend() != expected)
        return false;
    }
    return true;
  }

  bool become(const std::vector<int>& expected) const
  {
    return pump_until([&] { return intervals() == expected; }, 3000);
  }
};
}

TEST_CASE(
    "The window that waits for its display is chosen in a fixed order",
    "[gfx][window][vsync]")
{
  const DisplayWaitPriority base{
      .refreshRate = 60.,
      .creationIndex = 5,
      .drivenByDisplay = false,
      .topLevel = true,
      .primaryScreen = false};
  CHECK(!base.before(base));

  const auto wins = [&](auto change, auto otherChange) {
    auto a = base, b = base;
    change(a);
    otherChange(b);
    return a.before(b) && !b.before(a);
  };
  using P = DisplayWaitPriority;
  CHECK(wins([](P& p) { p.creationIndex = 4; }, [](P&) { }));
  CHECK(wins([](P& p) { p.primaryScreen = true; }, [](P& p) { p.creationIndex = 1; }));
  CHECK(wins([](P& p) { p.refreshRate = 144.; }, [](P& p) { p.primaryScreen = true; }));
  CHECK(wins([](P&) { }, [](P& p) {
    p.topLevel = false;
    p.refreshRate = 144.;
  }));
  CHECK(wins([](P& p) {
    p.drivenByDisplay = true;
    p.topLevel = false;
  }, [](P&) { }));
}

TEST_CASE(
    "Only one of several OpenGL windows waits for its display",
    "[gfx][window][device][vsync]")
{
  std::string skip;
  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(!can_present())
    {
      skip = cannot_present_skip_reason();
      return;
    }
    WindowDevices devs{ctx, "OpenGL"};
    if(!devs.add(1))
    {
      skip = "the swap interval cannot be set on this platform";
      return;
    }
    CHECK(devs.become({1}));
    const bool added = devs.add(2) && devs.add(3);
    CHECK(added);
    if(!added)
      return;
    CHECK(devs.become({1, 0, 0}));

    // Hidden, then shown again: the next one takes over, then gives it back.
    auto windows = devs.windows;
    windows[0]->hide();
    CHECK(pump_until([&] {
      return windows[1]->swapInterval() == 1 && windows[2]->swapInterval() == 0;
    }, 3000));
    windows[0]->show();
    CHECK(devs.become({1, 0, 0}));

    windows[0]->close();
    CHECK(pump_until([&] {
      return windows[1]->swapInterval() == 1 && windows[2]->swapInterval() == 0;
    }, 3000));

    // Its device removed: the window is gone for good.
    auto& root = devs.plugin().rootNode();
    CommandDispatcher<> disp{devs.doc->context().commandStack};
    disp.submit(new Explorer::Command::Remove{devs.plugin(), root.childAt(0)});
    CHECK(!devs.find(1));
    devs.windows.erase(devs.windows.begin());
    CHECK(devs.become({1, 0}));
  });
  if(!skip.empty())
    SKIP(skip);
}

TEST_CASE(
    "A change of VSync applies to the windows already open",
    "[gfx][window][device][vsync]")
{
  const auto api = GENERATE(score::gfx::OpenGL, score::gfx::Vulkan);
  const bool gl = api == score::gfx::OpenGL;
  std::string skip;
  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(!can_present())
    {
      skip = cannot_present_skip_reason();
      return;
    }
    WindowDevices devs{ctx, gl ? "OpenGL" : "Vulkan"};
    if(!devs.add(1) || !devs.add(2) || !devs.draw(api))
    {
      skip = "no swap chain, or the swap interval cannot be set on this platform";
      return;
    }
    INFO(backend_name(api));
    const std::vector<int> on = gl ? std::vector{1, 0} : std::vector{1, 1};
    const auto windows = devs.windows;
    auto& settings = ctx.settings<Gfx::Settings::Model>();

    CHECK(devs.become(on));
    for(int i = 0; i < 2; i++)
    {
      settings.setVSync(false);
      CHECK(devs.become({0, 0}));
      settings.setVSync(true);
      CHECK(devs.become(on));
    }
    CHECK(devs.find(1) == windows[0]);
    CHECK(devs.find(2) == windows[1]);
    CHECK(devs.draw(api));
  });
  if(!skip.empty())
    SKIP(skip);
}

TEST_CASE("A window still shows its picture after a change of VSync", "[gfx][window][vsync]")
{
  const auto api = GENERATE(from_range(platform_backends()));
  std::string skip, error;
  std::vector<int> expected, intervals;
  std::vector<QColor> colors;

  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto& settings = ctx.settings<Gfx::Settings::Model>();
    settings.setVSync(true);
    ScreenRig rig;
    if(!rig.build(api))
    {
      skip = rig.skipReason();
      error = rig.error();
      return;
    }

    const auto show = [&] {
      auto rb = rig.screen->readback();
      rb->data.clear();
      rig.render(4);
      rig.screen->requestReadback();
      for(int i = 0; i < 60 && rb->data.isEmpty(); ++i)
        rig.render(1);

      const auto size = rb->pixelSize;
      const qsizetype center
          = (size.height() / 2 * qsizetype(size.width()) + size.width() / 2) * 4;
      QColor c;
      if(rb->data.size() >= center + 4)
      {
        const auto* px = reinterpret_cast<const uint8_t*>(rb->data.constData()) + center;
        c = rb->format == QRhiTexture::BGRA8 ? QColor{px[2], px[1], px[0]}
                                             : QColor{px[0], px[1], px[2]};
      }
      colors.push_back(c);
      intervals.push_back(rig.window()->swapInterval());
    };

    show();
    const bool known = intervals.back() != -1;
    for(bool vsync : {false, true, false, true})
    {
      settings.setVSync(vsync);
      // What a change of the setting does in the application
      rig.graph.createAllRenderLists(api);
      pump_until([&] { return rig.screen->canRender(); }, 5000);
      show();
      expected.push_back(known ? int(vsync) : -1);
    }
    intervals.erase(intervals.begin());
  });

  if(!skip.empty())
    SKIP(skip);
  REQUIRE(error == "");
  INFO(backend_name(api));
  CHECK(intervals == expected);
  for(const auto& c : colors)
  {
    INFO(c.name().toStdString());
    CHECK(c.isValid());
    CHECK(c.red() > 250);
    CHECK(c.green() < 5);
    CHECK(c.blue() > 250);
  }
}
