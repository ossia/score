// Which window capture backend Linux tries first: X11 on an X server, the
// desktop's screen sharing service (xdg-desktop-portal) under Wayland, where
// the X display is Xwayland and has no image of the desktop.

#include <Gfx/WindowCapture/WindowCapture_linux.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

using namespace Gfx::WindowCapture;

namespace
{
std::vector<LinuxBackend> order(X11Display x11, bool wayland)
{
  const auto o = linuxBackendOrder(x11, wayland);
  return {o.begin(), o.end()};
}
}

TEST_CASE("a Wayland session is told by either variable", "[unit][windowcapture]")
{
  STATIC_REQUIRE(isWaylandSession("wayland-0", nullptr));
  STATIC_REQUIRE(isWaylandSession(nullptr, "wayland"));
  STATIC_REQUIRE(isWaylandSession("wayland-1", "x11"));
  STATIC_REQUIRE_FALSE(isWaylandSession(nullptr, nullptr));
  STATIC_REQUIRE_FALSE(isWaylandSession("", "x11"));
  STATIC_REQUIRE_FALSE(isWaylandSession("", "tty"));
}

TEST_CASE("an X server is captured through X11 first", "[unit][windowcapture]")
{
  using enum LinuxBackend;
  CHECK(order(X11Display::Native, false) == std::vector{X11, Portal});
}

TEST_CASE(
    "under Wayland, the screen sharing service comes before Xwayland",
    "[unit][windowcapture]")
{
  using enum LinuxBackend;
  // Xwayland that names itself
  CHECK(order(X11Display::XWayland, true) == std::vector{Portal, X11OnXWayland});
  CHECK(order(X11Display::XWayland, false) == std::vector{Portal, X11OnXWayland});
  // Xwayland before 23.1 may not: the session tells
  CHECK(order(X11Display::Native, true) == std::vector{Portal, X11OnXWayland});
}

TEST_CASE(
    "without an X display, only the screen sharing service", "[unit][windowcapture]")
{
  using enum LinuxBackend;
  CHECK(order(X11Display::Absent, true) == std::vector{Portal});
  CHECK(order(X11Display::Absent, false) == std::vector{Portal});
}

TEST_CASE("the portal captures what its source types offer", "[unit][windowcapture]")
{
  constexpr auto monitor = portalSourceMonitor, window = portalSourceWindow;
  STATIC_REQUIRE(portalSupportsMode(monitor | window, CaptureMode::Window));
  STATIC_REQUIRE(portalSupportsMode(monitor | window, CaptureMode::AllScreens));
  STATIC_REQUIRE(portalSupportsMode(monitor | window, CaptureMode::SingleScreen));
  STATIC_REQUIRE_FALSE(portalSupportsMode(monitor | window, CaptureMode::Region));
  // e.g. a portal that only shares monitors
  STATIC_REQUIRE_FALSE(portalSupportsMode(monitor, CaptureMode::Window));
  STATIC_REQUIRE(portalSupportsMode(monitor, CaptureMode::AllScreens));
  STATIC_REQUIRE_FALSE(portalSupportsMode(window, CaptureMode::SingleScreen));
  STATIC_REQUIRE_FALSE(portalSupportsMode(0, CaptureMode::AllScreens));
}

namespace
{
// Records what it is asked; supports the modes it is given
struct FakeBackend final : WindowCaptureBackend
{
  std::vector<CaptureMode> modes;
  bool asks{};
  std::string name;
  std::vector<CaptureMode>* started{};

  bool available() const override { return true; }
  bool supportsMode(CaptureMode m) const override
  {
    return std::ranges::find(modes, m) != modes.end();
  }
  std::vector<CapturableWindow> enumerate() override { return {{name, 1}}; }
  std::vector<CapturableScreen> enumerateScreens() override { return {{name, 1}}; }
  bool start(const CaptureTarget& t) override
  {
    started->push_back(t.mode);
    m_running = supportsMode(t.mode);
    return m_running;
  }
  void stop() override { m_running = false; }
  CapturedFrame grab() override
  {
    CapturedFrame f;
    if(m_running)
    {
      f.type = CapturedFrame::CPU_BGRA;
      f.width = int(name.size());
    }
    return f;
  }
  std::string problem() const override { return m_running ? "" : name + " cannot"; }
  bool asksUser(CaptureMode m) const override { return asks && supportsMode(m); }

  bool m_running{};
};
}

TEST_CASE(
    "a monitor-only portal leaves the windows of X11 applications to Xwayland",
    "[unit][windowcapture]")
{
  using enum CaptureMode;
  std::vector<CaptureMode> portalStarts, x11Starts;
  auto portal = std::make_unique<FakeBackend>();
  portal->modes = {AllScreens, SingleScreen};
  portal->asks = true;
  portal->name = "portal";
  portal->started = &portalStarts;
  auto x11 = std::make_unique<FakeBackend>();
  x11->modes = {Window};
  x11->name = "xwayland";
  x11->started = &x11Starts;

  FirstSupportingBackend backend{std::move(portal), std::move(x11)};
  CHECK(backend.supportsMode(Window));
  CHECK(backend.supportsMode(AllScreens));
  CHECK_FALSE(backend.supportsMode(Region));
  CHECK(backend.enumerate().front().title == "xwayland");
  CHECK(backend.enumerateScreens().front().name == "portal");
  CHECK(backend.asksUser(AllScreens));
  CHECK_FALSE(backend.asksUser(Window));

  REQUIRE(backend.start({.mode = Window}));
  CHECK(x11Starts == std::vector{Window});
  CHECK(portalStarts.empty());
  CHECK(backend.grab().width == int(std::string("xwayland").size()));

  REQUIRE(backend.start({.mode = AllScreens}));
  CHECK(portalStarts == std::vector{AllScreens});
  CHECK(backend.grab().width == int(std::string("portal").size()));

  // Neither: the first says why
  CHECK_FALSE(backend.start({.mode = Region}));
  CHECK(portalStarts.back() == Region);
  CHECK(backend.problem() == "portal cannot");
}

TEST_CASE("a portal that shares windows keeps them", "[unit][windowcapture]")
{
  using enum CaptureMode;
  std::vector<CaptureMode> portalStarts, x11Starts;
  auto portal = std::make_unique<FakeBackend>();
  portal->modes = {Window, AllScreens, SingleScreen};
  portal->name = "portal";
  portal->started = &portalStarts;
  auto x11 = std::make_unique<FakeBackend>();
  x11->modes = {Window};
  x11->name = "xwayland";
  x11->started = &x11Starts;

  FirstSupportingBackend backend{std::move(portal), std::move(x11)};
  REQUIRE(backend.start({.mode = Window}));
  CHECK(portalStarts == std::vector{Window});
  CHECK(x11Starts.empty());
}
