// Whether an output window is shown (the Window device's /show, a multi-window
// device's /i/show) is state of the output, not of the QWindow that happens to
// exist: an output hidden by the score, or closed by the user, stays hidden
// when its windows are rebuilt (swapchain flag or format, graphics API), and
// tearing the windows down is not reported as the user hiding them.

#include "WindowedOutputCommon.hpp"

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Gfx/Graph/ScreenNode.hpp>
#include <Gfx/WindowDevice.hpp>

#include <core/document/Document.hpp>

#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/value/value.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <QCloseEvent>
#include <QGuiApplication>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <utility>
#include <vector>

using namespace score::test;
using namespace score::test::gfx;

namespace
{
std::vector<Gfx::OutputMapping> two_up(bool firstFullScreen = false)
{
  Gfx::OutputMapping left;
  left.sourceRect = {0.0, 0.0, 0.5, 1.0};
  left.windowPosition = {20, 40};
  left.windowSize = {192, 144};
  left.fullscreen = firstFullScreen;

  Gfx::OutputMapping right;
  right.sourceRect = {0.5, 0.0, 0.5, 1.0};
  right.windowPosition = {240, 40};
  right.windowSize = {192, 144};

  return {left, right};
}

score::gfx::OutputConfiguration output_conf(score::gfx::GraphicsApi api)
{
  return {.graphicsApi = api, .onReady = [] {}, .onResize = [] {}};
}

// No Graph in the node tests: destroyOutput() frees the QRhi, which a render
// list built on it would outlive (see MultiWindowOutput.cpp).
std::string unavailable(score::gfx::GraphicsApi api)
{
  if(api == score::gfx::Null)
    return null_backend_skip_reason();
  if(!can_present())
    return cannot_present_skip_reason();
  std::string probed;
  if(!probe_api(api, probed))
    return std::string("RHI backend '") + backend_name(api) + "' cannot initialize here";
  return {};
}
}

TEST_CASE(
    "a hidden output window stays hidden when the window is rebuilt",
    "[gfx][window][screen][show]")
{
  const auto api = GENERATE(from_range(platform_backends()));

  std::string skip;
  bool shownAtFirst{}, hiddenAfterRebuild{}, shownAgain{};
  std::vector<bool> reported;
  int reportedOnTeardown{-1};

  run_in_gui_app([&](const score::GUIApplicationContext&) {
    skip = unavailable(api);
    if(!skip.empty())
      return;

    score::gfx::ScreenNode node{score::gfx::OutputNode::Configuration{
        .manualRenderingRate = 1000. / 60., .supportsVSync = false}};
    node.onVisibilityChanged = [&](bool v) { reported.push_back(v); };

    node.createOutput(output_conf(api));
    pump_until([&] { return node.window() && node.window()->isVisible(); }, 3000);
    shownAtFirst = node.window() && node.window()->isVisible();

    // Destroying a shown window must not report it as hidden: the device would
    // write /show false, and the next window would open hidden.
    reported.clear();
    node.destroyOutput();
    pump_for(50);
    reportedOnTeardown = int(reported.size());
    node.createOutput(output_conf(api));
    pump_until([&] { return node.window() && node.window()->isVisible(); }, 3000);
    shownAgain = node.window() && node.window()->isVisible();

    node.setVisible(false);
    pump_for(50);
    node.destroyOutput();
    node.createOutput(output_conf(api));
    pump_for(200);
    hiddenAfterRebuild = node.window() && !node.window()->isVisible();
    node.destroyOutput();
  });

  if(!skip.empty())
    SKIP(skip);

  INFO("backend: " << backend_name(api));
  CHECK(shownAtFirst);
  CHECK(reportedOnTeardown == 0);
  CHECK(shownAgain);
  CHECK(hiddenAfterRebuild);
}

TEST_CASE(
    "each output of a multi-window node keeps its own visibility",
    "[gfx][window][multiwindow][show]")
{
  const auto api = GENERATE(from_range(platform_backends()));

  std::string skip;
  bool bothShown{}, oneHidden{}, otherStillShown{};
  bool fullScreenWhileHidden{}, stillHiddenAfterFullScreen{};
  bool rebuiltHidden{}, rebuiltShown{}, rebuiltFullScreenState{};
  bool shownFullScreen{};
  int reportedOnTeardown{-1};
  std::vector<std::pair<int, bool>> reported;

  run_in_gui_app([&](const score::GUIApplicationContext&) {
    skip = unavailable(api);
    if(!skip.empty())
      return;

    score::gfx::MultiWindowNode node{
        score::gfx::OutputNode::Configuration{
            .manualRenderingRate = 1000. / 60., .supportsVSync = false},
        two_up()};
    node.onWindowVisibilityChanged
        = [&](int i, bool v) { reported.emplace_back(i, v); };

    auto window = [&](int i) -> QWindow* {
      auto& outs = node.windowOutputs();
      return i < (int)outs.size() ? outs[i].window.get() : nullptr;
    };
    auto shown = [&](int i) { return window(i) && window(i)->isVisible(); };

    node.createOutput(output_conf(api));
    pump_until([&] { return shown(0) && shown(1); }, 3000);
    bothShown = shown(0) && shown(1);

    node.setWindowVisible(1, false);
    pump_for(50);
    oneHidden = window(1) && !shown(1);
    otherStillShown = shown(0);

    // Full screen on a hidden output: recorded, not shown
    node.setWindowFullScreen(1, true);
    pump_for(50);
    stillHiddenAfterFullScreen = window(1) && !shown(1);
    fullScreenWhileHidden
        = window(1) && (window(1)->windowStates() & Qt::WindowFullScreen);

    reported.clear();
    node.destroyOutput();
    pump_for(50);
    reportedOnTeardown = int(reported.size());

    node.createOutput(output_conf(api));
    pump_until([&] { return shown(0); }, 3000);
    pump_for(100);
    rebuiltShown = shown(0);
    rebuiltHidden = window(1) && !shown(1);
    rebuiltFullScreenState
        = window(1) && (window(1)->windowStates() & Qt::WindowFullScreen);

    node.setWindowVisible(1, true);
    pump_until([&] { return shown(1); }, 3000);
    shownFullScreen = shown(1) && (window(1)->windowStates() & Qt::WindowFullScreen);

    node.destroyOutput();
  });

  if(!skip.empty())
    SKIP(skip);

  INFO("backend: " << backend_name(api));
  CHECK(bothShown);
  CHECK(oneHidden);
  CHECK(otherStillShown);
  CHECK(stillHiddenAfterFullScreen);
  CHECK(fullScreenWhileHidden);
  CHECK(reportedOnTeardown == 0);
  CHECK(rebuiltShown);
  CHECK(rebuiltHidden);
  CHECK(rebuiltFullScreenState);
  CHECK(shownFullScreen);
}

TEST_CASE(
    "a window follows the last of several quick /show writes, and stays so",
    "[gfx][window][device][show]")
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
    set.protocol = Gfx::WindowProtocolFactory::static_concreteKey();
    Gfx::WindowSettings ws;
    ws.mode = Gfx::WindowMode::Single;
    set.deviceSpecificSettings = QVariant::fromValue(ws);
    plug.updateProxy.loadDevice(Device::Node{set, nullptr});

    auto* dev = dynamic_cast<Gfx::WindowDevice*>(plug.list().findDevice(QStringLiteral("Win")));
    REQUIRE(dev);
    REQUIRE(pump_until([&] { return dev->window() && dev->window()->isVisible(); }, 3000));
    auto* w = dev->window();

    auto* node = ossia::net::find_node(
        dev->getDevice()->get_root_node(), "/show");
    REQUIRE(node);
    auto* param = node->get_parameter();
    REQUIRE(param);

    int changes = 0;
    QObject::connect(w, &QWindow::visibleChanged, w, [&](bool) { changes++; });

    // Written faster than the GUI applies them
    param->push_value(false);
    param->push_value(true);
    param->push_value(false);
    pump_for(300);
    CHECK_FALSE(w->isVisible());
    CHECK(param->value() == ossia::value{false});

    // Nothing goes on toggling it
    const int settled = changes;
    pump_for(300);
    CHECK(changes == settled);

    param->push_value(true);
    param->push_value(false);
    param->push_value(true);
    pump_for(300);
    CHECK(w->isVisible());
    CHECK(param->value() == ossia::value{true});
  });
  if(!skip.empty())
    SKIP(skip);
}

TEST_CASE(
    "a multi-window device's /i/show follows and drives its output",
    "[gfx][window][multiwindow][device][show]")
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
    set.name = QStringLiteral("Multi");
    set.protocol = Gfx::WindowProtocolFactory::static_concreteKey();
    Gfx::WindowSettings ws;
    ws.mode = Gfx::WindowMode::MultiWindow;
    ws.outputs = two_up();
    set.deviceSpecificSettings = QVariant::fromValue(ws);
    plug.updateProxy.loadDevice(Device::Node{set, nullptr});

    auto* dev = plug.list().findDevice(QStringLiteral("Multi"));
    REQUIRE(dev);
    REQUIRE(dev->getDevice());
    auto& root = dev->getDevice()->get_root_node();

    auto output = [](int i) -> QWindow* {
      const auto title = QStringLiteral("Output %1").arg(i);
      for(auto* w : QGuiApplication::topLevelWindows())
        if(w->title() == title)
          return w;
      return nullptr;
    };
    REQUIRE(pump_until(
        [&] { return output(0) && output(0)->isVisible() && output(1)
                     && output(1)->isVisible(); },
        5000));

    auto param = [&](const char* path) {
      auto* n = ossia::net::find_node(root, path);
      REQUIRE(n);
      REQUIRE(n->get_parameter());
      return n->get_parameter();
    };
    auto* show0 = param("/0/show");
    auto* show1 = param("/1/show");
    CHECK(show0->value() == ossia::value{true});

    // Written faster than the GUI applies them: the last one wins
    show1->push_value(false);
    show1->push_value(true);
    show1->push_value(false);
    pump_for(300);
    CHECK_FALSE(output(1)->isVisible());
    CHECK(output(0)->isVisible());
    CHECK(show1->value() == ossia::value{false});

    // Closing an output's window is hiding it
    QCloseEvent close;
    QCoreApplication::sendEvent(output(0), &close);
    pump_for(300);
    CHECK_FALSE(output(0)->isVisible());
    CHECK(show0->value() == ossia::value{false});

    show0->push_value(true);
    REQUIRE(pump_until([&] { return output(0)->isVisible(); }, 3000));
    CHECK_FALSE(output(1)->isVisible());
  });
  if(!skip.empty())
    SKIP(skip);
}
