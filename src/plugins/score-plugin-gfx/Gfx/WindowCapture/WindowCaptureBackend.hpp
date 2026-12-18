#pragma once
#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Gfx::WindowCapture
{

enum class CaptureMode : int
{
  Window = 0,
  AllScreens = 1,
  SingleScreen = 2,
  Region = 3
};

struct CapturedFrame
{
  enum Type
  {
    None,
    CPU_RGBA,
    CPU_BGRA,
    D3D11_Texture,
    IOSurface_Ref,
    DMA_BUF_FD
  };
  Type type{None};

  // CPU path
  const uint8_t* data{};
  int stride{};

  // GPU path: D3D11 ID3D11Texture2D*, or IOSurfaceRef
  void* nativeHandle{};

  // PipeWire DMA-BUF path. When ownsDmabufFd is set, dmabufFd is a dup
  // handed to the consumer, which must close it after import.
  int dmabufFd{-1};
  bool ownsDmabufFd{false};
  uint32_t drmFormat{};
  uint64_t drmModifier{};
  int dmabufStride{};
  int dmabufOffset{};

  int width{};
  int height{};
};

struct CapturableWindow
{
  std::string title;
  uint64_t id{};
};

struct CapturableScreen
{
  std::string name;
  uint64_t id{};
  int x{}, y{}, width{}, height{};
};

struct CaptureTarget
{
  CaptureMode mode{CaptureMode::Window};
  uint64_t windowId{};
  uint64_t screenId{};
  int regionX{}, regionY{}, regionW{}, regionH{};
};

/**
 * @brief The id to capture, given what the settings remember of a window.
 *
 * Window ids do not survive a restart of the captured application, and
 * settings written by hand or by a script may only name the window: the
 * stored id wins while such a window exists, then the first window whose
 * title is the stored one, then the first whose title contains it. The
 * stored id comes back unchanged when nothing matches.
 */
inline uint64_t resolveWindowId(
    const std::vector<CapturableWindow>& windows, uint64_t id, std::string_view title)
{
  if(id != 0 && std::ranges::any_of(windows, [=](auto& w) { return w.id == id; }))
    return id;
  if(title.empty())
    return id;
  for(auto& w : windows)
    if(w.title == title)
      return w.id;
  for(auto& w : windows)
    if(w.title.find(title) != std::string::npos)
      return w.id;
  return id;
}

//! As resolveWindowId, for a screen and its name.
inline uint64_t resolveScreenId(
    const std::vector<CapturableScreen>& screens, uint64_t id, std::string_view name)
{
  if(id != 0 && std::ranges::any_of(screens, [=](auto& s) { return s.id == id; }))
    return id;
  if(name.empty())
    return id;
  for(auto& s : screens)
    if(s.name == name)
      return s.id;
  for(auto& s : screens)
    if(s.name.find(name) != std::string::npos)
      return s.id;
  return id;
}

struct WindowCaptureBackend
{
  virtual ~WindowCaptureBackend() = default;
  virtual bool available() const = 0;
  virtual bool supportsMode(CaptureMode mode) const = 0;
  virtual std::vector<CapturableWindow> enumerate() = 0;
  virtual std::vector<CapturableScreen> enumerateScreens() = 0;
  virtual bool start(const CaptureTarget& target) = 0;
  virtual void stop() = 0;
  virtual CapturedFrame grab() = 0;
  //! Why the last start() or grab() gave nothing, in words for the user;
  //! empty when there is nothing to say.
  virtual std::string problem() const { return {}; }
  //! Whether start(), in this mode, has the desktop ask the user what to
  //! capture, and waits for the answer: the target is not chosen in score
  //! then, and nothing should start a capture only to show a preview.
  virtual bool asksUser(CaptureMode) const { return false; }
};

// Returns the appropriate backend for the current platform and session type.
std::unique_ptr<WindowCaptureBackend> createWindowCaptureBackend();

}
