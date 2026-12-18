// What the X11 window capture hands to the renderer when a capture fails
// right after the captured window changed size: the renderer copies
// stride * height bytes from the frame's data, so that memory has to exist.
//
// The test brings up its own Xvfb without the Composite extension, so that
// the backend reads the window itself. A window that reaches past the edge
// of the screen cannot be read that way (the server answers BadMatch), which
// makes the capture that follows a resize fail on demand.

#include <Gfx/WindowCapture/WindowCapture_linux.hpp>

#include <catch2/catch_test_macros.hpp>

#include <X11/Xlib.h>
#undef None

#include <csignal>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

using namespace Gfx::WindowCapture;

namespace
{
struct PrivateXvfb
{
  pid_t pid{-1};
  std::string display;

  PrivateXvfb()
  {
    int fds[2];
    if(pipe(fds) != 0)
      return;

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addclose(&actions, fds[0]);
    posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);

    const std::string fd = std::to_string(fds[1]);
    const char* argv[] = {"Xvfb",        "-displayfd", fd.c_str(), "-screen",
                          "0",           "640x480x24", "-extension", "Composite",
                          "-nolisten",   "tcp",        nullptr};
    if(posix_spawnp(
           &pid, "Xvfb", &actions, nullptr, const_cast<char**>(argv), environ)
       != 0)
      pid = -1;
    posix_spawn_file_actions_destroy(&actions);
    close(fds[1]);

    if(pid > 0)
    {
      char buf[32]{};
      std::size_t n = 0;
      pollfd p{fds[0], POLLIN, 0};
      while(n < sizeof(buf) - 1 && poll(&p, 1, 10000) > 0)
      {
        auto r = read(fds[0], buf + n, sizeof(buf) - 1 - n);
        if(r <= 0)
          break;
        n += r;
        if(std::memchr(buf, '\n', n))
          break;
      }
      for(std::size_t i = 0; i < n && buf[i] >= '0' && buf[i] <= '9'; i++)
        display += buf[i];
      if(!display.empty())
        display = ":" + display;
    }
    close(fds[0]);
  }

  ~PrivateXvfb()
  {
    if(pid > 0)
    {
      kill(pid, SIGTERM);
      waitpid(pid, nullptr, 0);
    }
  }
};

// The application's X error handler: Qt's xcb platform installs one that
// ignores errors, so a failed request only makes its Xlib call return false.
int ignoreXErrors(Display*, XErrorEvent*)
{
  return 0;
}

bool isMapped(const void* data, std::size_t size)
{
  const auto page = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
  const auto begin = reinterpret_cast<uintptr_t>(data) & ~(page - 1);
  const auto end = reinterpret_cast<uintptr_t>(data) + size;
  std::vector<unsigned char> residency((end - begin + page - 1) / page);
  return mincore(reinterpret_cast<void*>(begin), end - begin, residency.data()) == 0;
}
}

TEST_CASE(
    "a capture that fails after a window resize hands out no freed pixels",
    "[unit][windowcapture]")
{
  PrivateXvfb xvfb;
  if(xvfb.display.empty())
    SKIP("Xvfb is not available");
  setenv("DISPLAY", xvfb.display.c_str(), 1);
  XSetErrorHandler(ignoreXErrors);

  Display* dpy = XOpenDisplay(xvfb.display.c_str());
  REQUIRE(dpy);
  const Window root = DefaultRootWindow(dpy);
  const Window win = XCreateSimpleWindow(dpy, root, 0, 0, 300, 120, 0, 0, 0x336699);
  XStoreName(dpy, win, "capture-me");
  XMapWindow(dpy, win);
  XSync(dpy, false);

  auto backend = createX11Backend(false);
  REQUIRE(backend);
  CaptureTarget target;
  target.mode = CaptureMode::Window;
  target.windowId = win;
  REQUIRE(backend->start(target));

  const auto before = backend->grab();
  REQUIRE(before.type == CapturedFrame::CPU_BGRA);
  REQUIRE(before.width == 300);
  REQUIRE(before.height == 120);
  // A window without an alpha channel is opaque
  for(int x = 0; x < before.width; x++)
    REQUIRE(before.data[x * 4 + 3] == 255);

  // Smaller, and past the right edge of the 640 pixel wide screen.
  XMoveResizeWindow(dpy, win, 500, 0, 200, 100);
  XSync(dpy, false);

  for(int i = 0; i < 3; i++)
  {
    const auto after = backend->grab();
    if(after.type == CapturedFrame::None)
      continue;
    REQUIRE(after.data);
    REQUIRE(isMapped(after.data, std::size_t(after.stride) * after.height));
    // What the renderer does with it.
    std::vector<uint8_t> copy(std::size_t(after.stride) * after.height);
    std::memcpy(copy.data(), after.data, copy.size());
  }

  // Back on screen: the capture resumes at the new size.
  XMoveWindow(dpy, win, 0, 0);
  XSync(dpy, false);
  const auto resumed = backend->grab();
  REQUIRE(resumed.type == CapturedFrame::CPU_BGRA);
  CHECK(resumed.width == 200);
  CHECK(resumed.height == 100);
  REQUIRE(isMapped(resumed.data, std::size_t(resumed.stride) * resumed.height));

  backend->stop();
  CHECK(backend->grab().type == CapturedFrame::None);

  XDestroyWindow(dpy, win);
  XCloseDisplay(dpy);
}

TEST_CASE(
    "a capture whose window is destroyed keeps handing out pixels that exist",
    "[unit][windowcapture]")
{
  PrivateXvfb xvfb;
  if(xvfb.display.empty())
    SKIP("Xvfb is not available");
  setenv("DISPLAY", xvfb.display.c_str(), 1);
  XSetErrorHandler(ignoreXErrors);

  Display* dpy = XOpenDisplay(xvfb.display.c_str());
  REQUIRE(dpy);
  const Window root = DefaultRootWindow(dpy);
  const Window win = XCreateSimpleWindow(dpy, root, 0, 0, 300, 120, 0, 0, 0x336699);
  XMapWindow(dpy, win);
  XSync(dpy, false);

  auto backend = createX11Backend(false);
  REQUIRE(backend);
  CaptureTarget target;
  target.mode = CaptureMode::Window;
  target.windowId = win;
  REQUIRE(backend->start(target));
  REQUIRE(backend->grab().type == CapturedFrame::CPU_BGRA);

  // Resized, then gone before the next capture looks at it
  XResizeWindow(dpy, win, 200, 100);
  XDestroyWindow(dpy, win);
  XSync(dpy, false);

  for(int i = 0; i < 3; i++)
  {
    const auto after = backend->grab();
    if(after.type == CapturedFrame::None)
      continue;
    REQUIRE(after.data);
    REQUIRE(isMapped(after.data, std::size_t(after.stride) * after.height));
  }

  // A capture started on a window that does not exist fails cleanly
  backend->stop();
  CHECK_FALSE(backend->start(target));
  CHECK(backend->grab().type == CapturedFrame::None);

  XCloseDisplay(dpy);
}

TEST_CASE("a capture that has no image says why", "[unit][windowcapture]")
{
  PrivateXvfb xvfb;
  if(xvfb.display.empty())
    SKIP("Xvfb is not available");
  setenv("DISPLAY", xvfb.display.c_str(), 1);
  XSetErrorHandler(ignoreXErrors);

  Display* dpy = XOpenDisplay(xvfb.display.c_str());
  REQUIRE(dpy);
  const Window root = DefaultRootWindow(dpy);
  const Window win = XCreateSimpleWindow(dpy, root, 0, 0, 300, 120, 0, 0, 0x336699);
  XMapWindow(dpy, win);
  XSync(dpy, false);

  auto backend = createX11Backend(false);
  REQUIRE(backend);
  CaptureTarget target;
  target.mode = CaptureMode::Window;
  target.windowId = win;

  // Shown: an image, nothing to say
  REQUIRE(backend->start(target));
  CHECK(backend->grab().type == CapturedFrame::CPU_BGRA);
  CHECK(backend->problem().empty());
  backend->stop();

  // Unmapped, as a window manager does to the windows of another workspace:
  // the capture starts, and has nothing to show
  XUnmapWindow(dpy, win);
  XSync(dpy, false);
  REQUIRE(backend->start(target));
  CHECK(backend->grab().type == CapturedFrame::None);
  CHECK(backend->problem().find("hidden") != std::string::npos);

  // Shown again while it is captured
  XMapWindow(dpy, win);
  XSync(dpy, false);
  CHECK(backend->grab().type == CapturedFrame::CPU_BGRA);
  CHECK(backend->problem().empty());
  backend->stop();

  // A window that does not exist
  XDestroyWindow(dpy, win);
  XSync(dpy, false);
  CHECK_FALSE(backend->start(target));
  CHECK(backend->problem().find("no longer exists") != std::string::npos);

  // The whole screen has an image
  target.mode = CaptureMode::AllScreens;
  REQUIRE(backend->start(target));
  CHECK(backend->grab().type == CapturedFrame::CPU_BGRA);
  CHECK(backend->problem().empty());
  backend->stop();

  XCloseDisplay(dpy);
}

// Run by hand against a real session: `DISPLAY=:0 test_unit_window_capture_x11
// "[.session]"`. An X server is free to leave anything in the unused byte of a
// depth 24 pixel: Xvfb writes 255, the NVIDIA driver 0.
TEST_CASE("a capture of the session's screen is opaque", "[.session][windowcapture]")
{
  XSetErrorHandler(ignoreXErrors);
  auto backend = createX11Backend(false);
  if(!backend)
    SKIP("no X display");
  CaptureTarget target;
  target.mode = CaptureMode::Region;
  target.regionX = 0;
  target.regionY = 0;
  target.regionW = 256;
  target.regionH = 256;
  REQUIRE(backend->start(target));
  const auto frame = backend->grab();
  REQUIRE(frame.type == CapturedFrame::CPU_BGRA);
  std::size_t transparent = 0;
  for(int y = 0; y < frame.height; y++)
    for(int x = 0; x < frame.width; x++)
      transparent += frame.data[std::size_t(y) * frame.stride + x * 4 + 3] != 255;
  CHECK(transparent == 0);
  backend->stop();
}

TEST_CASE("an X server is not taken for Xwayland", "[unit][windowcapture]")
{
  PrivateXvfb xvfb;
  if(xvfb.display.empty())
    SKIP("Xvfb is not available");
  setenv("DISPLAY", xvfb.display.c_str(), 1);
  XSetErrorHandler(ignoreXErrors);

  CHECK(probeX11Display() == X11Display::Native);
}

// Xwayland answers a capture of its root window with black, and no error:
// such a capture is refused, with the reason, rather than started.
TEST_CASE(
    "through Xwayland, the screen is refused with a reason and windows are captured",
    "[unit][windowcapture]")
{
  PrivateXvfb xvfb;
  if(xvfb.display.empty())
    SKIP("Xvfb is not available");
  setenv("DISPLAY", xvfb.display.c_str(), 1);
  XSetErrorHandler(ignoreXErrors);

  Display* dpy = XOpenDisplay(xvfb.display.c_str());
  REQUIRE(dpy);
  const Window win
      = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), 0, 0, 300, 120, 0, 0, 0x336699);
  XMapWindow(dpy, win);
  XSync(dpy, false);

  auto xwayland = createX11Backend(true);
  REQUIRE(xwayland);
  CHECK(xwayland->supportsMode(CaptureMode::Window));
  CHECK_FALSE(xwayland->supportsMode(CaptureMode::AllScreens));
  CHECK_FALSE(xwayland->supportsMode(CaptureMode::SingleScreen));
  CHECK_FALSE(xwayland->supportsMode(CaptureMode::Region));
  for(auto mode :
      {CaptureMode::AllScreens, CaptureMode::SingleScreen, CaptureMode::Region})
  {
    CaptureTarget target;
    target.mode = mode;
    target.regionW = 64;
    target.regionH = 64;
    CHECK_FALSE(xwayland->start(target));
    CHECK_FALSE(xwayland->problem().empty());
    CHECK(xwayland->grab().type == CapturedFrame::None);
  }

  CaptureTarget window;
  window.mode = CaptureMode::Window;
  window.windowId = win;
  REQUIRE(xwayland->start(window));
  CHECK(xwayland->grab().type == CapturedFrame::CPU_BGRA);
  xwayland->stop();

  // The same screen, on an X server
  auto x11 = createX11Backend(false);
  REQUIRE(x11);
  CHECK(x11->supportsMode(CaptureMode::AllScreens));
  CHECK(x11->supportsMode(CaptureMode::Region));
  CaptureTarget screen;
  screen.mode = CaptureMode::AllScreens;
  REQUIRE(x11->start(screen));
  const auto frame = x11->grab();
  CHECK(frame.type == CapturedFrame::CPU_BGRA);
  CHECK(frame.width == 640);
  CHECK(frame.height == 480);
  x11->stop();

  XDestroyWindow(dpy, win);
  XCloseDisplay(dpy);
}
