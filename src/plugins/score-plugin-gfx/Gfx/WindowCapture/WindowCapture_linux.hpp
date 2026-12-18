#pragma once
#include <Gfx/WindowCapture/WindowCaptureBackend.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Shared by the two Linux backends: X11 (WindowCapture_x11.cpp) and the
// xdg-desktop-portal one (WindowCapture_pipewire.cpp), which chooses.
namespace Gfx::WindowCapture
{

//! What the X display named by $DISPLAY is, as far as capture is concerned.
enum class X11Display : std::uint8_t
{
  Absent,   //!< no X display could be opened, or no Xlib ("None" is an Xlib macro)
  Native,   //!< an X server, with the image of the whole desktop
  XWayland, //!< Xwayland: it only has the image of its own X11 clients
};

enum class LinuxBackend : std::uint8_t
{
  X11,           //!< on an X server
  Portal,        //!< the desktop's screen sharing service, xdg-desktop-portal
  X11OnXWayland, //!< X11 through Xwayland: windows of X11 applications only
};

//! The backends to try, in this order
struct LinuxBackendOrder
{
  std::array<LinuxBackend, 2> backends{};
  std::uint8_t count{};

  constexpr auto begin() const noexcept { return backends.begin(); }
  constexpr auto end() const noexcept { return backends.begin() + count; }
};

//! Whether the session is a Wayland one, from $WAYLAND_DISPLAY and
//! $XDG_SESSION_TYPE (either may be null).
constexpr bool isWaylandSession(const char* waylandDisplay, const char* sessionType)
{
  return (waylandDisplay && *waylandDisplay)
         || (sessionType && std::string_view{sessionType} == "wayland");
}

/**
 * @brief Which capture backends to try on Linux, best first.
 *
 * On an X server, X11 has no picker, finds a window again by its title and
 * captures regions. Under Wayland the X display is Xwayland, which only has
 * the image of its own X11 clients: the desktop's screen sharing service
 * comes first, then X11 for the windows of X11 applications. An X display
 * that does not tell it is Xwayland (Xwayland before 23.1 may not) is taken
 * for one in a Wayland session.
 */
constexpr LinuxBackendOrder linuxBackendOrder(X11Display x11, bool waylandSession)
{
  switch(x11)
  {
    case X11Display::Absent:
      return {{LinuxBackend::Portal}, 1};
    case X11Display::Native:
      if(!waylandSession)
        return {{LinuxBackend::X11, LinuxBackend::Portal}, 2};
      break;
    case X11Display::XWayland:
      break;
  }
  return {{LinuxBackend::Portal, LinuxBackend::X11OnXWayland}, 2};
}

//! Bits of the portal's ScreenCast AvailableSourceTypes
inline constexpr std::uint32_t portalSourceMonitor = 1;
inline constexpr std::uint32_t portalSourceWindow = 2;

//! Whether a portal offering these source types can capture in this mode.
//! It never captures a region of a screen.
constexpr bool portalSupportsMode(std::uint32_t sourceTypes, CaptureMode mode)
{
  switch(mode)
  {
    case CaptureMode::Window:
      return sourceTypes & portalSourceWindow;
    case CaptureMode::AllScreens:
    case CaptureMode::SingleScreen:
      return sourceTypes & portalSourceMonitor;
    case CaptureMode::Region:
      return false;
  }
  return false;
}

/**
 * @brief Each capture mode to the first of two backends that supports it.
 *
 * Under Wayland, a portal may only offer monitors, while X11 through
 * Xwayland can still capture the windows of X11 applications. A mode that
 * neither supports goes to the first, which says why it cannot start.
 */
class FirstSupportingBackend final : public WindowCaptureBackend
{
public:
  FirstSupportingBackend(
      std::unique_ptr<WindowCaptureBackend> first,
      std::unique_ptr<WindowCaptureBackend> second)
      : m_first{std::move(first)}
      , m_second{std::move(second)}
  {
  }

  ~FirstSupportingBackend() override { stop(); }

  bool available() const override
  {
    return m_first->available() || m_second->available();
  }
  bool supportsMode(CaptureMode mode) const override
  {
    return backendFor(mode) != nullptr;
  }
  std::vector<CapturableWindow> enumerate() override
  {
    auto* b = backendFor(CaptureMode::Window);
    return b ? b->enumerate() : std::vector<CapturableWindow>{};
  }
  std::vector<CapturableScreen> enumerateScreens() override
  {
    auto* b = backendFor(CaptureMode::SingleScreen);
    return b ? b->enumerateScreens() : std::vector<CapturableScreen>{};
  }
  bool start(const CaptureTarget& target) override
  {
    stop();
    m_active = backendFor(target.mode);
    if(!m_active)
      m_active = m_first.get();
    return m_active->start(target);
  }
  void stop() override
  {
    if(m_active)
      m_active->stop();
  }
  CapturedFrame grab() override { return m_active ? m_active->grab() : CapturedFrame{}; }
  std::string problem() const override
  {
    return m_active ? m_active->problem() : std::string{};
  }
  bool asksUser(CaptureMode mode) const override
  {
    auto* b = backendFor(mode);
    return b && b->asksUser(mode);
  }

private:
  WindowCaptureBackend* backendFor(CaptureMode mode) const
  {
    for(auto* b : {m_first.get(), m_second.get()})
      if(b->available() && b->supportsMode(mode))
        return b;
    return nullptr;
  }

  std::unique_ptr<WindowCaptureBackend> m_first;
  std::unique_ptr<WindowCaptureBackend> m_second;
  WindowCaptureBackend* m_active{};
};

//! Opens $DISPLAY to tell which it is; see X11Display.
X11Display probeX11Display();

//! The X11 backend, or null without Xlib or an X display. On Xwayland
//! (xwayland), it refuses screen and region capture, which would only ever
//! give black: Xwayland has no image of the desktop.
std::unique_ptr<WindowCaptureBackend> createX11Backend(bool xwayland);

}
