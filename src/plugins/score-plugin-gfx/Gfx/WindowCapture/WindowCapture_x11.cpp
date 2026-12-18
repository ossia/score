#include <Gfx/WindowCapture/WindowCaptureBackend.hpp>
#include <Gfx/WindowCapture/WindowCapture_linux.hpp>

#include <score/tools/DynamicLibrary.hpp>

#include <ossia/detail/dylib_loader.hpp>

#include <QDebug>

#include <cstdlib>
#include <cstring>
#include <optional>
#include <sys/ipc.h>
#include <sys/shm.h>
// X11 types — headers required at build time, libs loaded at runtime via dylib_loader.
#include <X11/Xlib.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xrandr.h>
#undef DefaultRootWindow

extern "C" {

// Function types we need
using XOpenDisplay_t = Display* (*)(const char*);
using XCloseDisplay_t = int (*)(Display*);
using XDefaultRootWindow_t = Window (*)(Display*);
using XInternAtom_t = Atom (*)(Display*, const char*, Bool);
using XGetWindowProperty_t = int (*)(
    Display*, Window, Atom, long, long, Bool, Atom, Atom*, int*, unsigned long*,
    unsigned long*, unsigned char**);
using XFree_t = int (*)(void*);
using XFetchName_t = Status (*)(Display*, Window, char**);
using XGetWindowAttributes_t = Status (*)(Display*, Window, XWindowAttributes*);
using XShmQueryExtension_t = Bool (*)(Display*);
using XShmCreateImage_t = XImage* (*)(
    Display*, void*, unsigned int, int, char*, XShmSegmentInfo*, unsigned int,
    unsigned int);
using XShmAttach_t = Bool (*)(Display*, XShmSegmentInfo*);
using XShmDetach_t = Bool (*)(Display*, XShmSegmentInfo*);
using XShmGetImage_t = Bool (*)(Display*, Window, XImage*, int, int, unsigned long);
using XDestroyImage_t = int (*)(XImage*);
using XQueryTree_t = Status (*)(
    Display*, Window, Window*, Window*, Window**, unsigned int*);
using XFreePixmap_t = int (*)(Display*, Pixmap);
using XSync_t = int (*)(Display*, Bool);
using XQueryExtension_t = Bool (*)(Display*, const char*, int*, int*, int*);

// XComposite
using XCompositeQueryExtension_t = Bool (*)(Display*, int*, int*);
using XCompositeRedirectWindow_t = void (*)(Display*, Window, int);
using XCompositeUnredirectWindow_t = void (*)(Display*, Window, int);
using XCompositeNameWindowPixmap_t = Pixmap (*)(Display*, Window);

#define CompositeRedirectAutomatic 0

// ── XRandR function pointer types ──────────────────────────────────────

#ifndef RR_Connected
#define RR_Connected 0
#endif

using XRRGetScreenResourcesCurrent_t = XRRScreenResources* (*)(Display*, Window);
using XRRGetOutputInfo_t = XRROutputInfo* (*)(Display*, XRRScreenResources*, RROutput);
using XRRGetCrtcInfo_t = XRRCrtcInfo* (*)(Display*, XRRScreenResources*, RRCrtc);
using XRRFreeScreenResources_t = void (*)(XRRScreenResources*);
using XRRFreeOutputInfo_t = void (*)(XRROutputInfo*);
using XRRFreeCrtcInfo_t = void (*)(XRRCrtcInfo*);
}

namespace Gfx::WindowCapture
{

struct libx11
{
  XOpenDisplay_t OpenDisplay{};
  XCloseDisplay_t CloseDisplay{};
  XDefaultRootWindow_t DefaultRootWindow{};
  XInternAtom_t InternAtom{};
  XGetWindowProperty_t GetWindowProperty{};
  XFree_t Free{};
  XFetchName_t FetchName{};
  XGetWindowAttributes_t GetWindowAttributes{};
  XQueryTree_t QueryTree{};
  XDestroyImage_t DestroyImage{};
  XFreePixmap_t FreePixmap{};
  XSync_t Sync{};
  XQueryExtension_t QueryExtension{};

  // XShm (from libXext)
  XShmQueryExtension_t ShmQueryExtension{};
  XShmCreateImage_t ShmCreateImage{};
  XShmAttach_t ShmAttach{};
  XShmDetach_t ShmDetach{};
  XShmGetImage_t ShmGetImage{};

  // XComposite (from libXcomposite)
  XCompositeQueryExtension_t CompositeQueryExtension{};
  XCompositeRedirectWindow_t CompositeRedirectWindow{};
  XCompositeUnredirectWindow_t CompositeUnredirectWindow{};
  XCompositeNameWindowPixmap_t CompositeNameWindowPixmap{};
  bool hasComposite{};

  // XRandR (from libXrandr)
  XRRGetScreenResourcesCurrent_t RRGetScreenResourcesCurrent{};
  XRRGetOutputInfo_t RRGetOutputInfo{};
  XRRGetCrtcInfo_t RRGetCrtcInfo{};
  XRRFreeScreenResources_t RRFreeScreenResources{};
  XRRFreeOutputInfo_t RRFreeOutputInfo{};
  XRRFreeCrtcInfo_t RRFreeCrtcInfo{};
  bool hasRandR{};

  bool available{};

  static const libx11& instance() noexcept
  {
    static const libx11 self;
    return self;
  }

private:
  std::optional<ossia::dylib_loader> m_x11;
  std::optional<ossia::dylib_loader> m_xext;
  std::optional<ossia::dylib_loader> m_xcomposite;
  std::optional<ossia::dylib_loader> m_xrandr;

  template <typename T>
  T sym(ossia::dylib_loader& lib, const char* name)
  {
    return lib.symbol<T>(name);
  }

  libx11()
  {
    m_x11 = score::try_load_library({"libX11.so.6", "libX11.so"});
    m_xext = score::try_load_library({"libXext.so.6", "libXext.so"});

    // Not installed: available stays false and every entry point bails out
    if(!m_x11 || !m_xext)
      return;

    OpenDisplay = sym<XOpenDisplay_t>(*m_x11, "XOpenDisplay");
    CloseDisplay = sym<XCloseDisplay_t>(*m_x11, "XCloseDisplay");
    DefaultRootWindow = sym<XDefaultRootWindow_t>(*m_x11, "XDefaultRootWindow");
    InternAtom = sym<XInternAtom_t>(*m_x11, "XInternAtom");
    GetWindowProperty = sym<XGetWindowProperty_t>(*m_x11, "XGetWindowProperty");
    Free = sym<XFree_t>(*m_x11, "XFree");
    FetchName = sym<XFetchName_t>(*m_x11, "XFetchName");
    GetWindowAttributes = sym<XGetWindowAttributes_t>(*m_x11, "XGetWindowAttributes");
    QueryTree = sym<XQueryTree_t>(*m_x11, "XQueryTree");
    DestroyImage = sym<XDestroyImage_t>(*m_x11, "XDestroyImage");
    FreePixmap = sym<XFreePixmap_t>(*m_x11, "XFreePixmap");
    Sync = sym<XSync_t>(*m_x11, "XSync");
    QueryExtension = sym<XQueryExtension_t>(*m_x11, "XQueryExtension");

    ShmQueryExtension = sym<XShmQueryExtension_t>(*m_xext, "XShmQueryExtension");
    ShmCreateImage = sym<XShmCreateImage_t>(*m_xext, "XShmCreateImage");
    ShmAttach = sym<XShmAttach_t>(*m_xext, "XShmAttach");
    ShmDetach = sym<XShmDetach_t>(*m_xext, "XShmDetach");
    ShmGetImage = sym<XShmGetImage_t>(*m_xext, "XShmGetImage");

    // XComposite is optional — graceful fallback if not available
    m_xcomposite = score::try_load_library({"libXcomposite.so.1", "libXcomposite.so"});
    if(m_xcomposite)
    {
      CompositeQueryExtension
          = sym<XCompositeQueryExtension_t>(*m_xcomposite, "XCompositeQueryExtension");
      CompositeRedirectWindow
          = sym<XCompositeRedirectWindow_t>(*m_xcomposite, "XCompositeRedirectWindow");
      CompositeUnredirectWindow = sym<XCompositeUnredirectWindow_t>(
          *m_xcomposite, "XCompositeUnredirectWindow");
      CompositeNameWindowPixmap = sym<XCompositeNameWindowPixmap_t>(
          *m_xcomposite, "XCompositeNameWindowPixmap");
      hasComposite = CompositeQueryExtension && CompositeRedirectWindow
                     && CompositeUnredirectWindow && CompositeNameWindowPixmap;
    }

    // XRandR is optional — needed for screen enumeration
    m_xrandr = score::try_load_library({"libXrandr.so.2", "libXrandr.so"});
    if(m_xrandr)
    {
      RRGetScreenResourcesCurrent = sym<XRRGetScreenResourcesCurrent_t>(
          *m_xrandr, "XRRGetScreenResourcesCurrent");
      RRGetOutputInfo
          = sym<XRRGetOutputInfo_t>(*m_xrandr, "XRRGetOutputInfo");
      RRGetCrtcInfo = sym<XRRGetCrtcInfo_t>(*m_xrandr, "XRRGetCrtcInfo");
      RRFreeScreenResources
          = sym<XRRFreeScreenResources_t>(*m_xrandr, "XRRFreeScreenResources");
      RRFreeOutputInfo
          = sym<XRRFreeOutputInfo_t>(*m_xrandr, "XRRFreeOutputInfo");
      RRFreeCrtcInfo
          = sym<XRRFreeCrtcInfo_t>(*m_xrandr, "XRRFreeCrtcInfo");
      hasRandR = RRGetScreenResourcesCurrent && RRGetOutputInfo && RRGetCrtcInfo
                 && RRFreeScreenResources && RRFreeOutputInfo && RRFreeCrtcInfo;
    }

    available = OpenDisplay && CloseDisplay && DefaultRootWindow && InternAtom
                && GetWindowProperty && Free && FetchName && GetWindowAttributes
                && ShmQueryExtension && ShmCreateImage && ShmAttach && ShmDetach
                && ShmGetImage && DestroyImage && QueryTree && FreePixmap && Sync;
  }
};

class X11WindowCaptureBackend final : public WindowCaptureBackend
{
public:
  explicit X11WindowCaptureBackend(bool xwayland)
      : m_xwayland{xwayland}
  {
  }

  bool available() const override { return libx11::instance().available; }

  bool supportsMode(CaptureMode mode) const override
  {
    // Xwayland has no image of the screen
    if(m_xwayland)
      return mode == CaptureMode::Window;
    switch(mode)
    {
      case CaptureMode::Window:
      case CaptureMode::AllScreens:
      case CaptureMode::Region:
        return true;
      case CaptureMode::SingleScreen:
        return libx11::instance().hasRandR;
    }
    return false;
  }

  // Read a UTF-8 window name via _NET_WM_NAME, falling back to WM_NAME (XFetchName).
  static std::string getWindowName(const libx11& x11, Display* dpy, Window win)
  {
    Atom utf8Atom = x11.InternAtom(dpy, "UTF8_STRING", false);
    Atom netWmName = x11.InternAtom(dpy, "_NET_WM_NAME", false);

    Atom actualType{};
    int actualFormat{};
    unsigned long nItems{}, bytesAfter{};
    unsigned char* prop{};

    if(x11.GetWindowProperty(
           dpy, win, netWmName, 0, 1024, false, utf8Atom, &actualType,
           &actualFormat, &nItems, &bytesAfter, &prop)
           == 0
       && prop && nItems > 0)
    {
      std::string name(reinterpret_cast<char*>(prop), nItems);
      x11.Free(prop);
      return name;
    }
    if(prop)
      x11.Free(prop);

    // Fallback to WM_NAME (Latin-1)
    char* name{};
    if(x11.FetchName(dpy, win, &name) && name)
    {
      std::string s(name);
      x11.Free(name);
      return s;
    }
    return {};
  }

  std::vector<CapturableWindow> enumerate() override
  {
    std::vector<CapturableWindow> result;
    auto& x11 = libx11::instance();
    if(!x11.available)
    {
      qDebug() << "WindowCapture X11: libx11 not available";
      return result;
    }

    Display* dpy = x11.OpenDisplay(nullptr);
    if(!dpy)
    {
      qDebug() << "WindowCapture X11: XOpenDisplay failed";
      return result;
    }

    Window root = x11.DefaultRootWindow(dpy);

    // Try _NET_CLIENT_LIST_STACKING first (includes all desktops, stacking order),
    // then _NET_CLIENT_LIST (all desktops, creation order).
    // Some WMs only populate one of these.
    const char* atomNames[] = {"_NET_CLIENT_LIST_STACKING", "_NET_CLIENT_LIST"};
    bool found = false;

    for(const char* atomName : atomNames)
    {
      if(found)
        break;

      Atom clientListAtom = x11.InternAtom(dpy, atomName, true);
      if(!clientListAtom)
        continue;

      Atom actualType{};
      int actualFormat{};
      unsigned long nItems{}, bytesAfter{};
      unsigned char* data{};

      int ret = x11.GetWindowProperty(
          dpy, root, clientListAtom, 0, 4096, false, AnyPropertyType, &actualType,
          &actualFormat, &nItems, &bytesAfter, &data);

      if(ret == 0 && data && actualFormat == 32 && nItems > 0)
      {
        found = true;
        auto* windowIds = reinterpret_cast<long*>(data);
        for(unsigned long i = 0; i < nItems; i++)
        {
          Window win = static_cast<Window>(windowIds[i]);
          // Don't filter on attributes at all — windows on other virtual
          // desktops may be unmapped with zero-size attributes on some WMs.
          // The _NET_CLIENT_LIST guarantees these are real toplevel windows.
          std::string name = getWindowName(x11, dpy, win);
          if(name.empty())
            name = "(untitled) " + std::to_string(win);
          result.push_back({std::move(name), win});
        }
        x11.Free(data);
      }
      else
      {
        if(data)
          x11.Free(data);
      }
    }

    // No window manager publishes a client list (a bare X server, as in a
    // kiosk or under Xvfb): the top-level windows are the root's children.
    if(!found)
    {
      Window rootRet{}, parentRet{};
      Window* children{};
      unsigned int count{};
      if(x11.QueryTree(dpy, root, &rootRet, &parentRet, &children, &count) && children)
      {
        for(unsigned int i = 0; i < count; i++)
        {
          XWindowAttributes attrs{};
          if(!x11.GetWindowAttributes(dpy, children[i], &attrs)
             || attrs.map_state != IsViewable)
            continue;
          std::string name = getWindowName(x11, dpy, children[i]);
          if(!name.empty())
            result.push_back({std::move(name), children[i]});
        }
        x11.Free(children);
      }
    }

    x11.CloseDisplay(dpy);
    return result;
  }

  std::vector<CapturableScreen> enumerateScreens() override
  {
    std::vector<CapturableScreen> result;
    auto& x11 = libx11::instance();
    if(!x11.available || !x11.hasRandR)
      return result;

    Display* dpy = x11.OpenDisplay(nullptr);
    if(!dpy)
      return result;

    Window root = x11.DefaultRootWindow(dpy);
    XRRScreenResources* res = x11.RRGetScreenResourcesCurrent(dpy, root);
    if(!res)
    {
      x11.CloseDisplay(dpy);
      return result;
    }

    for(int i = 0; i < res->noutput; i++)
    {
      XRROutputInfo* outInfo = x11.RRGetOutputInfo(dpy, res, res->outputs[i]);
      if(!outInfo)
        continue;

      // Only include connected outputs with an active CRTC
      if(outInfo->connection == RR_Connected && outInfo->crtc != 0)
      {
        XRRCrtcInfo* crtcInfo = x11.RRGetCrtcInfo(dpy, res, outInfo->crtc);
        if(crtcInfo)
        {
          CapturableScreen screen;
          screen.name = std::string(outInfo->name, outInfo->nameLen);
          screen.id = res->outputs[i];
          screen.x = crtcInfo->x;
          screen.y = crtcInfo->y;
          screen.width = static_cast<int>(crtcInfo->width);
          screen.height = static_cast<int>(crtcInfo->height);
          result.push_back(std::move(screen));
          x11.RRFreeCrtcInfo(crtcInfo);
        }
      }
      x11.RRFreeOutputInfo(outInfo);
    }

    x11.RRFreeScreenResources(res);
    x11.CloseDisplay(dpy);
    return result;
  }

  std::string problem() const override { return m_problem; }

  bool start(const CaptureTarget& target) override
  {
    stop();
    m_problem.clear();

    auto& x11 = libx11::instance();
    if(!x11.available)
    {
      m_problem = "The X11 libraries could not be loaded.";
      return false;
    }

    // Xwayland gives the root window as all black, without an error: it
    // only has the image of its own X11 clients, not of the desktop.
    if(m_xwayland && target.mode != CaptureMode::Window)
    {
      m_problem
          = "The screen cannot be captured through Xwayland, and the "
            "screen sharing service of the desktop (xdg-desktop-portal) "
            "is not available. Only windows of X11 applications can be "
            "captured.";
      return false;
    }

    m_display = x11.OpenDisplay(nullptr);
    if(!m_display)
    {
      m_problem = "The X display could not be opened.";
      return false;
    }

    m_captureMode = target.mode;
    Window root = x11.DefaultRootWindow(m_display);

    switch(target.mode)
    {
      case CaptureMode::Window:
        return startWindow(x11, target.windowId);

      case CaptureMode::AllScreens:
      {
        XWindowAttributes rootAttrs{};
        if(!x11.GetWindowAttributes(m_display, root, &rootAttrs)
           || rootAttrs.width <= 0 || rootAttrs.height <= 0)
        {
          x11.CloseDisplay(m_display);
          m_display = nullptr;
          return false;
        }
        m_width = rootAttrs.width;
        m_height = rootAttrs.height;
        m_captureX = 0;
        m_captureY = 0;
        m_rootWindow = root;
        return startScreenCapture(x11);
      }

      case CaptureMode::SingleScreen:
      {
        // Look up current geometry for the requested screen via XRandR
        if(!x11.hasRandR)
        {
          x11.CloseDisplay(m_display);
          m_display = nullptr;
          return false;
        }

        XRRScreenResources* res
            = x11.RRGetScreenResourcesCurrent(m_display, root);
        if(!res)
        {
          x11.CloseDisplay(m_display);
          m_display = nullptr;
          return false;
        }

        bool found = false;
        for(int i = 0; i < res->noutput && !found; i++)
        {
          if(res->outputs[i] != static_cast<RROutput>(target.screenId))
            continue;

          XRROutputInfo* outInfo
              = x11.RRGetOutputInfo(m_display, res, res->outputs[i]);
          if(!outInfo)
            continue;

          if(outInfo->connection == RR_Connected && outInfo->crtc != 0)
          {
            XRRCrtcInfo* crtcInfo
                = x11.RRGetCrtcInfo(m_display, res, outInfo->crtc);
            if(crtcInfo && crtcInfo->width > 0 && crtcInfo->height > 0)
            {
              m_width = static_cast<int>(crtcInfo->width);
              m_height = static_cast<int>(crtcInfo->height);
              m_captureX = crtcInfo->x;
              m_captureY = crtcInfo->y;
              m_rootWindow = root;
              found = true;
              x11.RRFreeCrtcInfo(crtcInfo);
            }
          }
          x11.RRFreeOutputInfo(outInfo);
        }
        x11.RRFreeScreenResources(res);

        if(!found)
        {
          qDebug() << "WindowCapture X11: screen" << target.screenId
                   << "not found";
          x11.CloseDisplay(m_display);
          m_display = nullptr;
          return false;
        }
        return startScreenCapture(x11);
      }

      case CaptureMode::Region:
      {
        if(target.regionW <= 0 || target.regionH <= 0)
        {
          x11.CloseDisplay(m_display);
          m_display = nullptr;
          return false;
        }
        m_width = target.regionW;
        m_height = target.regionH;
        m_captureX = target.regionX;
        m_captureY = target.regionY;
        m_rootWindow = root;
        return startScreenCapture(x11);
      }
    }

    x11.CloseDisplay(m_display);
    m_display = nullptr;
    return false;
  }

  void stop() override
  {
    m_running = false;
    m_lastFrame = {};
    freeShmImage();
    auto& x11 = libx11::instance();
    if(m_display)
    {
      if(m_useComposite && m_captureMode == CaptureMode::Window)
      {
        if(m_pixmap)
        {
          x11.FreePixmap(m_display, m_pixmap);
          m_pixmap = 0;
        }
        x11.CompositeUnredirectWindow(
            m_display, m_windowId, CompositeRedirectAutomatic);
        m_useComposite = false;
      }
      x11.CloseDisplay(m_display);
      m_display = nullptr;
    }
    m_captureMode = CaptureMode::Window;
  }

  CapturedFrame grab() override
  {
    if(!m_running || !m_display)
      return m_lastFrame;

    auto& x11 = libx11::instance();

    if(m_captureMode == CaptureMode::Window)
      return grabWindow(x11);
    else if(m_ximage)
      return grabScreen(x11);
    return m_lastFrame;
  }

private:
  // ── Window capture (existing logic) ──

  bool startWindow(const libx11& x11, uint64_t windowId)
  {
    m_windowId = windowId;

    // Check that the window exists and get its size
    XWindowAttributes attrs{};
    if(!x11.GetWindowAttributes(m_display, m_windowId, &attrs))
    {
      qDebug() << "WindowCapture X11: window" << m_windowId << "not found";
      m_problem = "This window no longer exists.";
      x11.CloseDisplay(m_display);
      m_display = nullptr;
      return false;
    }

    m_width = attrs.width;
    m_height = attrs.height;

    // Check XShm support
    if(!x11.ShmQueryExtension(m_display))
    {
      qDebug() << "WindowCapture X11: MIT-SHM extension not available";
      m_problem = "The X server has no shared memory extension (MIT-SHM).";
      x11.CloseDisplay(m_display);
      m_display = nullptr;
      return false;
    }

    // Try XComposite for occlusion-free capture of offscreen windows
    m_useComposite = false;
    m_pixmap = 0;
    if(x11.hasComposite)
    {
      int eventBase{}, errorBase{};
      if(x11.CompositeQueryExtension(m_display, &eventBase, &errorBase))
      {
        x11.CompositeRedirectWindow(
            m_display, m_windowId, CompositeRedirectAutomatic);
        m_pixmap = x11.CompositeNameWindowPixmap(m_display, m_windowId);
        if(m_pixmap)
        {
          m_useComposite = true;
        }
        else
        {
          x11.CompositeUnredirectWindow(
              m_display, m_windowId, CompositeRedirectAutomatic);
          qDebug() << "WindowCapture X11: XCompositeNameWindowPixmap failed,"
                      " falling back to direct capture";
        }
      }
    }

    if(!allocateShmImage(m_windowId))
    {
      m_problem = "The shared memory image for the capture could not be made.";
      return false;
    }

    m_running = true;
    return true;
  }

  CapturedFrame grabWindow(const libx11& x11)
  {
    // Check if window still exists and get current size
    XWindowAttributes attrs{};
    if(!x11.GetWindowAttributes(m_display, m_windowId, &attrs))
    {
      m_problem = "This window no longer exists.";
      return m_lastFrame;
    }

    // The X server only has the image of a window that is shown: one on
    // another workspace, minimised or behind a tab of a tiling window manager
    // is unmapped, with or without Composite.
    if(attrs.map_state != IsViewable)
      m_problem = "This window is hidden: it is on another workspace, minimised "
                  "or behind a tab. X11 only has the image of windows that are "
                  "shown.";

    // Without composite, the window must be mapped
    if(!m_useComposite && attrs.map_state != IsViewable)
      return m_lastFrame;

    // Handle window resize. An image or a pixmap that could not be had at the
    // last one is asked for again: the image is always either missing or the
    // size of what is read into it.
    const bool resized = attrs.width != m_width || attrs.height != m_height;
    const bool incomplete = !m_ximage || (m_useComposite && !m_pixmap);
    if(attrs.map_state == IsViewable && attrs.width > 0 && attrs.height > 0
       && (resized || incomplete))
    {
      m_width = attrs.width;
      m_height = attrs.height;
      freeShmImage();

      if(m_useComposite)
      {
        if(m_pixmap)
          x11.FreePixmap(m_display, m_pixmap);
        m_pixmap = x11.CompositeNameWindowPixmap(m_display, m_windowId);
        if(!m_pixmap)
          return m_lastFrame;
      }

      if(!allocateShmImage(m_windowId))
        return m_lastFrame;
    }

    if(!m_ximage || (m_useComposite && !m_pixmap))
      return m_lastFrame;

    XID target = m_useComposite ? m_pixmap : m_windowId;
    if(!x11.ShmGetImage(m_display, target, m_ximage, 0, 0, AllPlanes))
    {
      if(m_problem.empty())
        m_problem = "The X server did not give the image of this window.";
      return m_lastFrame;
    }

    m_problem.clear();
    return lastFrameFromImage();
  }

  // ── Screen/region capture ──

  bool startScreenCapture(const libx11& x11)
  {
    // Check XShm support
    if(!x11.ShmQueryExtension(m_display))
    {
      qDebug() << "WindowCapture X11: MIT-SHM extension not available";
      m_problem = "The X server has no shared memory extension (MIT-SHM).";
      x11.CloseDisplay(m_display);
      m_display = nullptr;
      return false;
    }

    if(!allocateShmImage(m_rootWindow))
    {
      m_problem = "The shared memory image for the capture could not be made.";
      return false;
    }

    m_running = true;
    return true;
  }

  CapturedFrame grabScreen(const libx11& x11)
  {
    if(!x11.ShmGetImage(
           m_display, m_rootWindow, m_ximage, m_captureX, m_captureY,
           AllPlanes))
    {
      m_problem = "The X server did not give the image of this part of the "
                  "screen: it may reach outside of it.";
      return m_lastFrame;
    }

    m_problem.clear();
    return lastFrameFromImage();
  }

  // ── SHM image management ──

  bool allocateShmImage(Window attrWindow)
  {
    auto& x11 = libx11::instance();

    // The window can be gone by now: XShmCreateImage reads the visual.
    XWindowAttributes attrs{};
    if(!x11.GetWindowAttributes(m_display, attrWindow, &attrs) || !attrs.visual)
    {
      qDebug() << "WindowCapture X11: no attributes for window" << attrWindow;
      return false;
    }

    std::memset(&m_shmInfo, 0, sizeof(m_shmInfo));

    m_ximage = x11.ShmCreateImage(
        m_display, attrs.visual, attrs.depth, ZPixmap, nullptr, &m_shmInfo, m_width,
        m_height);
    if(!m_ximage)
    {
      qDebug() << "WindowCapture X11: XShmCreateImage failed";
      return false;
    }

    m_shmInfo.shmid
        = shmget(IPC_PRIVATE, m_ximage->bytes_per_line * m_height, IPC_CREAT | 0777);
    if(m_shmInfo.shmid < 0)
    {
      qDebug() << "WindowCapture X11: shmget failed";
      m_ximage->data = nullptr;
      x11.DestroyImage(m_ximage);
      m_ximage = nullptr;
      return false;
    }

    m_shmInfo.shmaddr = static_cast<char*>(shmat(m_shmInfo.shmid, nullptr, 0));
    if(m_shmInfo.shmaddr == reinterpret_cast<char*>(-1))
    {
      qDebug() << "WindowCapture X11: shmat failed";
      shmctl(m_shmInfo.shmid, IPC_RMID, nullptr);
      m_ximage->data = nullptr;
      x11.DestroyImage(m_ximage);
      m_ximage = nullptr;
      return false;
    }

    m_ximage->data = m_shmInfo.shmaddr;
    m_shmInfo.readOnly = false;

    if(!x11.ShmAttach(m_display, &m_shmInfo))
    {
      qDebug() << "WindowCapture X11: XShmAttach failed";
      shmdt(m_shmInfo.shmaddr);
      shmctl(m_shmInfo.shmid, IPC_RMID, nullptr);
      m_ximage->data = nullptr;
      x11.DestroyImage(m_ximage);
      m_ximage = nullptr;
      return false;
    }

    // Mark for deletion — will be freed when last detach happens
    shmctl(m_shmInfo.shmid, IPC_RMID, nullptr);
    return true;
  }

  // Size and stride come from the image the data belongs to, which can lag
  // behind m_width / m_height when a resize could not reallocate it.
  CapturedFrame lastFrameFromImage()
  {
    // A drawable without an alpha channel (depth 24: the screen, most
    // windows) comes as 32-bit pixels whose fourth byte is whatever the
    // server left there: 255 for some, 0 for others, which would make the
    // whole capture transparent. Such an image is opaque.
    if(m_ximage->depth < 32 && m_ximage->bits_per_pixel == 32)
    {
      const std::size_t words = m_ximage->bytes_per_line / 4;
      for(int y = 0; y < m_ximage->height; y++)
      {
        auto* line = m_ximage->data + std::size_t(y) * m_ximage->bytes_per_line;
        for(std::size_t x = 0; x < words; x++)
          line[x * 4 + 3] = char(0xFF);
      }
    }

    m_lastFrame.type = CapturedFrame::CPU_BGRA;
    m_lastFrame.data = reinterpret_cast<const uint8_t*>(m_ximage->data);
    m_lastFrame.stride = m_ximage->bytes_per_line;
    m_lastFrame.width = m_ximage->width;
    m_lastFrame.height = m_ximage->height;
    return m_lastFrame;
  }

  void freeShmImage()
  {
    // grab() hands m_lastFrame out again whenever a capture fails: it must
    // not keep pointing into the segment detached below.
    m_lastFrame = {};
    auto& x11 = libx11::instance();
    if(m_ximage && m_display)
    {
      x11.ShmDetach(m_display, &m_shmInfo);
      shmdt(m_shmInfo.shmaddr);
      m_ximage->data = nullptr;
      x11.DestroyImage(m_ximage);
      m_ximage = nullptr;
    }
  }

  Display* m_display{};
  Window m_windowId{};
  Window m_rootWindow{};
  Pixmap m_pixmap{};
  XImage* m_ximage{};
  XShmSegmentInfo m_shmInfo{};
  CapturedFrame m_lastFrame{};
  std::string m_problem;
  CaptureMode m_captureMode{CaptureMode::Window};
  int m_width{};
  int m_height{};
  int m_captureX{};
  int m_captureY{};
  bool m_running{};
  bool m_useComposite{};
  bool m_xwayland{};
};

namespace
{
// Xwayland names itself with the XWAYLAND extension since 23.1. Before
// (Debian 12 has 22.1), there is no such extension, but its RandR outputs
// may be named XWAYLAND0, XWAYLAND1... Neither proves the contrary: later
// versions report the compositor's own output names, so the caller also
// looks at the session.
bool isXWayland(const libx11& x11, Display* dpy)
{
  int opcode{}, event{}, error{};
  if(x11.QueryExtension && x11.QueryExtension(dpy, "XWAYLAND", &opcode, &event, &error))
    return true;

  if(!x11.hasRandR)
    return false;
  bool found = false;
  if(auto* res = x11.RRGetScreenResourcesCurrent(dpy, x11.DefaultRootWindow(dpy)))
  {
    for(int i = 0; i < res->noutput && !found; i++)
    {
      if(auto* out = x11.RRGetOutputInfo(dpy, res, res->outputs[i]))
      {
        found = out->name && std::strncmp(out->name, "XWAYLAND", 8) == 0;
        x11.RRFreeOutputInfo(out);
      }
    }
    x11.RRFreeScreenResources(res);
  }
  return found;
}
}

X11Display probeX11Display()
{
  auto& x11 = libx11::instance();
  if(!x11.available)
    return X11Display::Absent;

  Display* dpy = x11.OpenDisplay(nullptr);
  if(!dpy)
    return X11Display::Absent;
  const bool xwayland = isXWayland(x11, dpy);
  x11.CloseDisplay(dpy);
  return xwayland ? X11Display::XWayland : X11Display::Native;
}

// Platform factory function for Linux — X11 backend
// (PipeWire backend is in WindowCapture_pipewire.cpp; selection happens
// in createWindowCaptureBackend())

std::unique_ptr<WindowCaptureBackend> createX11Backend(bool xwayland)
{
  auto& x11 = libx11::instance();
  if(!x11.available)
    return nullptr;

  // Quick probe: try to open the display. If it fails, X11 isn't running.
  Display* dpy = x11.OpenDisplay(nullptr);
  if(!dpy)
    return nullptr;
  x11.CloseDisplay(dpy);

  return std::make_unique<X11WindowCaptureBackend>(xwayland);
}
}
