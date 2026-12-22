#pragma once
#include <score_plugin_gfx_export.h>

#include <ossia/math/safe_math.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace ossia
{
class value;
namespace net
{
class node_base;
class parameter_base;
}
}

namespace Gfx
{
struct CameraSettings;

//! The names of a camera's controls under <device>:/controls/color, shared
//! with the depth camera add-on. Exposure is in microseconds.
namespace CameraControlNames
{
inline constexpr const char* root = "/controls/color/";
inline constexpr const char* exposure = "exposure";
inline constexpr const char* auto_exposure = "auto_exposure";
inline constexpr const char* focus = "focus";
inline constexpr const char* auto_focus = "auto_focus";
inline constexpr const char* gain = "gain";
inline constexpr const char* white_balance = "white_balance";
inline constexpr const char* auto_white_balance = "auto_white_balance";
inline constexpr const char* backlight_compensation = "backlight_compensation";
}

//! A camera's hardware controls, as one platform API reaches them. Every call
//! is made on the CameraControls thread, open() first and close() last.
class SCORE_PLUGIN_GFX_EXPORT CameraControlBackend
{
public:
  struct Control
  {
    std::string name;
    std::string auto_name;
    double min{}, max{};
    bool is_float{};
  };
  struct State
  {
    double value{};
    bool automatic{};
  };

  virtual ~CameraControlBackend();
  //! The controls the camera has; empty when it cannot be reached.
  virtual std::vector<Control> open() = 0;
  virtual std::optional<State> get(std::size_t control) = 0;
  //! In the units of Control: the backend rounds and clamps to the device.
  virtual bool set(std::size_t control, double value, bool automatic) = 0;
  //! What get() reports once set() was given `value`.
  virtual double rounded(std::size_t control, double value) const = 0;
  virtual void close() = 0;
};

//! Publishes a backend's controls as parameters and drives the camera from
//! them on a thread of its own: writes from any thread are merged per
//! control, so the camera sees the latest value only; controls on auto are
//! polled; and for a few seconds after the capture starts, the controls that
//! were written are compared to the device and set again, since a camera may
//! go back to values of its own when its stream opens. A camera that was
//! unplugged, or absent, is looked for again when the capture starts and when
//! one of its controls is written.
//!
//! The parameters hold what the camera reports, not what was asked of it: once
//! a write has been applied, the value the camera clamped or rounded it to.
class SCORE_PLUGIN_GFX_EXPORT CameraControls
{
public:
  using clock = std::chrono::steady_clock;
  static constexpr auto poll_interval = std::chrono::milliseconds(500);
  static constexpr auto enforce_interval = std::chrono::milliseconds(100);
  static constexpr auto enforce_duration = std::chrono::seconds(5);
  //! How long a written control is read back, for the cameras that report the
  //! new value late.
  static constexpr auto confirm_duration = std::chrono::seconds(1);
  //! How long every read must fail for the camera to be considered gone.
  static constexpr auto lost_after = std::chrono::milliseconds(1500);
  //! How many times a value the camera does not take is set again.
  static constexpr int max_reapply = 10;
  static constexpr auto stop_timeout = std::chrono::milliseconds(50);

  //! With `threaded` false, nothing runs until step() is called: for tests.
  //! `onOpened` is called from the thread, once, when the camera is found.
  explicit CameraControls(
      std::unique_ptr<CameraControlBackend> backend, bool threaded = true,
      std::function<void()> onOpened = {});
  ~CameraControls();
  CameraControls(const CameraControls&) = delete;
  CameraControls& operator=(const CameraControls&) = delete;

  //! Waits for the first look for the camera; whether it has controls.
  bool waitOpened(std::chrono::milliseconds timeout);

  //! Creates the parameters, once the camera was found. Does nothing and
  //! returns false before that, and when they already exist.
  bool setup(ossia::net::node_base& root);
  bool push(const ossia::net::parameter_base&, const ossia::value&);

  //! The capture started: a camera may reset itself when its stream opens.
  void streamStarted();

  //! Must be called before the nodes given to setup() are destroyed. A camera
  //! in the middle of a call is left behind after stop_timeout: its thread
  //! closes it when the call returns.
  void stop();

  //! One turn of the thread: the pending writes, then a poll when due.
  void step(clock::time_point now);

  struct Wanted
  {
    bool written{};
    double value{}; //!< as CameraControlBackend::rounded
    bool automatic{};
    //! What the device answered instead when `value` was set again.
    std::optional<double> instead{};
  };
  //! Whether a control the device reports in `read` must be set again.
  static bool needsReapply(
      const Wanted& w, CameraControlBackend::State read, bool hasAuto) noexcept;

private:
  struct Worker;
  std::shared_ptr<Worker> m_worker;
  std::thread m_thread;
  bool m_stopped{};
};

//! Null when there is no control API for this camera. For `onOpened`, see
//! CameraControls.
SCORE_PLUGIN_GFX_EXPORT
std::shared_ptr<CameraControls>
make_camera_controls(const CameraSettings&, std::function<void()> onOpened);

namespace dshow
{
//! Whether the name of an input, as the settings dialog or a document has it,
//! is DirectShow: "dshow (DirectShow capture)" is, as in Video::CameraInput.
inline bool isInput(std::string_view input) noexcept
{
  return input.substr(0, input.find_first_of(", :")) == "dshow";
}

//! The camera in a DirectShow url of ffmpeg, "video=<name>[:audio=<name>]".
inline std::string videoDeviceName(std::string_view url)
{
  constexpr std::string_view key = "video=";
  while(!url.empty())
  {
    const auto end = std::min(url.find(':'), url.size());
    if(url.substr(0, end).starts_with(key))
      return std::string{url.substr(key.size(), end - key.size())};
    url.remove_prefix(std::min(end + 1, url.size()));
  }
  return {};
}

//! A control takes min, min + step, min + 2 * step...
inline long steppedValue(double value, long min, long max, long step) noexcept
{
  const double s = step > 1 ? double(step) : 1.;
  const double last = std::floor((double(max) - double(min)) / s);
  const double n = std::round((value - double(min)) / s);
  return long(double(min) + std::clamp(n, 0., last) * s);
}

//! DirectShow counts exposure in whole log2 seconds.
inline std::optional<long>
exposureStop(double microseconds, long min, long max, long step) noexcept
{
  if(!ossia::safe_isfinite(microseconds) || !(microseconds > 0.))
    return std::nullopt;
  return steppedValue(std::log2(microseconds * 1e-6), min, max, step);
}

inline double exposureMicroseconds(long stop) noexcept
{
  return std::exp2(double(stop)) * 1e6;
}
}
}
