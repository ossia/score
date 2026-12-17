#include <Gfx/Graph/interop/DrmFourcc.hpp>
#include <Gfx/WindowCapture/WindowCaptureBackend.hpp>
#include <Gfx/WindowCapture/WindowCapture_linux.hpp>

#include <ossia/detail/dylib_loader.hpp>

#include <QDebug>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <fcntl.h>
#include <unistd.h>

#if defined(SCORE_HAS_PIPEWIRE_VIDEO_IO)

#include <pipewire/pipewire.h>
#include <pipewire/stream.h>
#include <spa/param/format-utils.h>
#include <spa/param/video/format-utils.h>
#include <spa/pod/builder.h>
#include <spa/utils/result.h>

#include <libremidi/backends/linux/pipewire/context.hpp>
#include <libremidi/backends/linux/pipewire/instance.hpp>
#include <libremidi/backends/linux/pipewire/loader.hpp>
#include <libremidi/backends/linux/pipewire/subscription.hpp>
// WindowCapture does not use format_negotiation: the portal source defines
// its own width/height/format and whatever it offers is accepted. Advertising
// GPU-supported modifiers to the portal compositor would go here.

// ─── sd-bus types (no systemd headers needed) ───────────────────────────────

extern "C"
{
struct sd_bus;
struct sd_bus_message;
struct sd_bus_slot;

struct sd_bus_error
{
  const char* name;
  const char* message;
  int _need_free;
};

using sd_bus_message_handler_t
    = int (*)(sd_bus_message*, void*, sd_bus_error*);
} // extern "C"

namespace Gfx::WindowCapture
{

namespace
{

// Build the EnumFormat object pod for portal video capture.
// media.type=video, subtype=raw — the portal source provides its own
// width/height/format, so we don't constrain further. The buffer is
// caller-owned and must outlive the returned spa_pod*.
inline const spa_pod*
buildEnumFormatPod(uint8_t* buffer, std::size_t buffer_size)
{
  spa_pod_builder b
      = SPA_POD_BUILDER_INIT(buffer, static_cast<uint32_t>(buffer_size));
  spa_pod_frame frame{};
  spa_pod_builder_push_object(
      &b, &frame, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat);
  spa_pod_builder_add(
      &b, SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
      SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw), 0);
  return static_cast<const spa_pod*>(spa_pod_builder_pop(&b, &frame));
}

} // anonymous namespace

// ─── sd-bus symbol loader ───────────────────────────────────────────────────

extern "C"
{
using sd_bus_open_user_t = int (*)(sd_bus**);
using sd_bus_unref_t = sd_bus* (*)(sd_bus*);
using sd_bus_get_unique_name_t = int (*)(sd_bus*, const char**);
using sd_bus_call_t = int (*)(
    sd_bus*, sd_bus_message*, uint64_t usec, sd_bus_error*,
    sd_bus_message**);
using sd_bus_message_new_method_call_t = int (*)(
    sd_bus*, sd_bus_message**, const char*, const char*, const char*,
    const char*);
using sd_bus_message_unref_t = sd_bus_message* (*)(sd_bus_message*);
using sd_bus_message_append_basic_t
    = int (*)(sd_bus_message*, char, const void*);
using sd_bus_message_open_container_t
    = int (*)(sd_bus_message*, char, const char*);
using sd_bus_message_close_container_t = int (*)(sd_bus_message*);
using sd_bus_message_read_basic_t
    = int (*)(sd_bus_message*, char, void*);
using sd_bus_message_enter_container_t
    = int (*)(sd_bus_message*, char, const char*);
using sd_bus_message_exit_container_t = int (*)(sd_bus_message*);
using sd_bus_message_skip_t = int (*)(sd_bus_message*, const char*);
using sd_bus_add_match_t = int (*)(
    sd_bus*, sd_bus_slot**, const char*, sd_bus_message_handler_t,
    void*);
using sd_bus_slot_unref_t = sd_bus_slot* (*)(sd_bus_slot*);
using sd_bus_process_t = int (*)(sd_bus*, sd_bus_message**);
using sd_bus_wait_t = int (*)(sd_bus*, uint64_t);
using sd_bus_error_free_t = void (*)(sd_bus_error*);
}

struct libsdbus
{
  sd_bus_open_user_t open_user{};
  sd_bus_unref_t unref{};
  sd_bus_get_unique_name_t get_unique_name{};
  sd_bus_call_t call{};
  sd_bus_message_new_method_call_t message_new_method_call{};
  sd_bus_message_unref_t message_unref{};
  sd_bus_message_append_basic_t message_append_basic{};
  sd_bus_message_open_container_t message_open_container{};
  sd_bus_message_close_container_t message_close_container{};
  sd_bus_message_read_basic_t message_read_basic{};
  sd_bus_message_enter_container_t message_enter_container{};
  sd_bus_message_exit_container_t message_exit_container{};
  sd_bus_message_skip_t message_skip{};
  sd_bus_add_match_t add_match{};
  sd_bus_slot_unref_t slot_unref{};
  sd_bus_process_t process{};
  sd_bus_wait_t wait{};
  sd_bus_error_free_t error_free{};

  bool available{};

  static const libsdbus& instance()
  {
    static const libsdbus self;
    return self;
  }

private:
  ossia::dylib_loader m_lib;

  template <typename T>
  T sym(const char* name)
  {
    return m_lib.symbol<T>(name);
  }

  libsdbus()
  try
    : m_lib{std::vector<std::string_view>{
          "libsystemd.so.0", "libsystemd.so"}}
  {
    open_user = sym<sd_bus_open_user_t>("sd_bus_open_user");
    unref = sym<sd_bus_unref_t>("sd_bus_unref");
    get_unique_name
        = sym<sd_bus_get_unique_name_t>("sd_bus_get_unique_name");
    call = sym<sd_bus_call_t>("sd_bus_call");
    message_new_method_call = sym<sd_bus_message_new_method_call_t>(
        "sd_bus_message_new_method_call");
    message_unref
        = sym<sd_bus_message_unref_t>("sd_bus_message_unref");
    message_append_basic = sym<sd_bus_message_append_basic_t>(
        "sd_bus_message_append_basic");
    message_open_container = sym<sd_bus_message_open_container_t>(
        "sd_bus_message_open_container");
    message_close_container = sym<sd_bus_message_close_container_t>(
        "sd_bus_message_close_container");
    message_read_basic = sym<sd_bus_message_read_basic_t>(
        "sd_bus_message_read_basic");
    message_enter_container = sym<sd_bus_message_enter_container_t>(
        "sd_bus_message_enter_container");
    message_exit_container = sym<sd_bus_message_exit_container_t>(
        "sd_bus_message_exit_container");
    message_skip
        = sym<sd_bus_message_skip_t>("sd_bus_message_skip");
    add_match = sym<sd_bus_add_match_t>("sd_bus_add_match");
    slot_unref = sym<sd_bus_slot_unref_t>("sd_bus_slot_unref");
    process = sym<sd_bus_process_t>("sd_bus_process");
    wait = sym<sd_bus_wait_t>("sd_bus_wait");
    error_free = sym<sd_bus_error_free_t>("sd_bus_error_free");

    available = open_user && unref && get_unique_name && call
                && message_new_method_call && message_unref
                && message_append_basic && message_open_container
                && message_close_container && message_read_basic
                && message_enter_container && message_exit_container
                && message_skip && add_match && slot_unref && process
                && wait && error_free;
  }
  catch(...)
  {
    available = false;
  }
};

// ─── xdg-desktop-portal helpers (sd-bus) ────────────────────────────────────

namespace
{

static std::string makeToken()
{
  static std::atomic<int> counter{0};
  return "ossia_score_"
         + std::to_string(static_cast<unsigned>(getpid())) + "_"
         + std::to_string(counter.fetch_add(1));
}

// Helper: append a string→string entry into an open a{sv} container
static void appendDictString(
    const libsdbus& sd, sd_bus_message* m, const char* key,
    const char* value)
{
  sd.message_open_container(m, 'e', "sv");
  sd.message_append_basic(m, 's', key);
  sd.message_open_container(m, 'v', "s");
  sd.message_append_basic(m, 's', value);
  sd.message_close_container(m);
  sd.message_close_container(m);
}

// Helper: append a string→uint32 entry into an open a{sv} container
static void appendDictUint32(
    const libsdbus& sd, sd_bus_message* m, const char* key,
    uint32_t value)
{
  sd.message_open_container(m, 'e', "sv");
  sd.message_append_basic(m, 's', key);
  sd.message_open_container(m, 'v', "u");
  sd.message_append_basic(m, 'u', &value);
  sd.message_close_container(m);
  sd.message_close_container(m);
}

// Helper: append a string→bool entry into an open a{sv} container
static void appendDictBool(
    const libsdbus& sd, sd_bus_message* m, const char* key, bool value)
{
  sd.message_open_container(m, 'e', "sv");
  sd.message_append_basic(m, 's', key);
  sd.message_open_container(m, 'v', "b");
  int v = value ? 1 : 0;
  sd.message_append_basic(m, 'b', &v);
  sd.message_close_container(m);
  sd.message_close_container(m);
}

// Data passed to the Response signal callback
struct PortalResponse
{
  const libsdbus* sd{};
  uint32_t code{99};
  std::string session_handle;
  uint32_t pipewire_node{0}; // PipeWire node ID from Start response
  bool received{false};
  std::string restore_token; // Start response, ScreenCast version 4+
};

// sd-bus callback for the Response(u, a{sv}) signal
static int onPortalResponse(
    sd_bus_message* m, void* userdata, sd_bus_error*)
{
  auto* resp = static_cast<PortalResponse*>(userdata);
  auto& sd = *resp->sd;

  // Read response code
  sd.message_read_basic(m, 'u', &resp->code);

  // Read results dict a{sv}
  if(sd.message_enter_container(m, 'a', "{sv}") >= 0)
  {
    while(sd.message_enter_container(m, 'e', "sv") > 0)
    {
      const char* key = nullptr;
      sd.message_read_basic(m, 's', &key);

      if(key && std::strcmp(key, "session_handle") == 0)
      {
        if(sd.message_enter_container(m, 'v', "s") >= 0)
        {
          const char* val = nullptr;
          sd.message_read_basic(m, 's', &val);
          if(val)
            resp->session_handle = val;
          sd.message_exit_container(m);
        }
      }
      else if(key && std::strcmp(key, "restore_token") == 0)
      {
        if(sd.message_enter_container(m, 'v', "s") >= 0)
        {
          const char* val = nullptr;
          sd.message_read_basic(m, 's', &val);
          if(val)
            resp->restore_token = val;
          sd.message_exit_container(m);
        }
      }
      else if(key && std::strcmp(key, "streams") == 0)
      {
        // streams: a(ua{sv}) — array of structs with node_id + properties
        // We read the first stream's node ID.
        if(sd.message_enter_container(m, 'v', "a(ua{sv})") >= 0)
        {
          if(sd.message_enter_container(m, 'a', "(ua{sv})") >= 0)
          {
            if(sd.message_enter_container(m, 'r', "ua{sv}") >= 0)
            {
              sd.message_read_basic(m, 'u', &resp->pipewire_node);
              sd.message_skip(m, "a{sv}"); // skip properties
              sd.message_exit_container(m);
            }
            sd.message_exit_container(m);
          }
          sd.message_exit_container(m);
        }
      }
      else
      {
        sd.message_skip(m, "v");
      }
      sd.message_exit_container(m);
    }
    sd.message_exit_container(m);
  }

  resp->received = true;
  return 0;
}

// Wait for a Response signal on the bus, with timeout.
static bool waitForResponse(
    const libsdbus& sd, sd_bus* bus, PortalResponse& resp,
    int timeoutMs)
{
  auto deadline = std::chrono::steady_clock::now()
                  + std::chrono::milliseconds(timeoutMs);

  while(!resp.received)
  {
    auto now = std::chrono::steady_clock::now();
    if(now >= deadline)
      break;

    int r = sd.process(bus, nullptr);
    if(r < 0)
      break;
    if(r > 0)
      continue; // more work queued

    int64_t remaining_us
        = std::chrono::duration_cast<std::chrono::microseconds>(
              deadline - now)
              .count();
    if(remaining_us > 100000)
      remaining_us = 100000;
    sd.wait(bus, static_cast<uint64_t>(remaining_us));
  }

  return resp.received;
}

// Build the request object path for the portal Response signal.
static std::string makeRequestPath(
    const libsdbus& sd, sd_bus* bus, const std::string& token)
{
  const char* uniqueName = nullptr;
  sd.get_unique_name(bus, &uniqueName);
  if(!uniqueName)
    return {};

  // Skip leading ':' and replace '.' with '_'
  std::string sender(uniqueName + 1);
  for(auto& c : sender)
    if(c == '.')
      c = '_';

  return "/org/freedesktop/portal/desktop/request/" + sender + "/"
         + token;
}

// Portal source types
static constexpr uint32_t PORTAL_SOURCE_MONITOR = 1;
static constexpr uint32_t PORTAL_SOURCE_WINDOW = 2;

// Portal cursor modes
static constexpr uint32_t PORTAL_CURSOR_HIDDEN = 1;
static constexpr uint32_t PORTAL_CURSOR_EMBEDDED = 2;
static constexpr uint32_t PORTAL_CURSOR_METADATA = 4;

static constexpr const char* PORTAL_DEST
    = "org.freedesktop.portal.Desktop";
static constexpr const char* PORTAL_PATH
    = "/org/freedesktop/portal/desktop";
static constexpr const char* PORTAL_SCREENCAST_IFACE
    = "org.freedesktop.portal.ScreenCast";

// Result of the portal ScreenCast flow
struct PortalScreenCastResult
{
  int fd{-1};
  uint32_t pipewire_node{0};
  // Set as soon as the portal made it, also when a later step failed: the
  // caller closes it with closePortalSession().
  std::string session;
};

// A uint32 property of the portal's ScreenCast interface: version,
// AvailableSourceTypes, AvailableCursorModes. Empty when there is no
// portal, no ScreenCast in it, or no answer within 5 s.
static std::optional<uint32_t> portalScreenCastProperty(const char* name)
{
  auto& sd = libsdbus::instance();
  if(!sd.available)
    return std::nullopt;

  sd_bus* bus = nullptr;
  if(sd.open_user(&bus) < 0 || !bus)
    return std::nullopt;

  std::optional<uint32_t> value;
  sd_bus_message* msg = nullptr;
  if(sd.message_new_method_call(
         bus, &msg, PORTAL_DEST, PORTAL_PATH, "org.freedesktop.DBus.Properties", "Get")
         >= 0
     && msg)
  {
    sd.message_append_basic(msg, 's', PORTAL_SCREENCAST_IFACE);
    sd.message_append_basic(msg, 's', name);

    sd_bus_error error{nullptr, nullptr, 0};
    sd_bus_message* reply = nullptr;
    if(sd.call(bus, msg, 5000000, &error, &reply) >= 0 && reply)
    {
      uint32_t v{};
      if(sd.message_enter_container(reply, 'v', "u") >= 0
         && sd.message_read_basic(reply, 'u', &v) >= 0)
        value = v;
    }
    sd.message_unref(msg);
    if(reply)
      sd.message_unref(reply);
    sd.error_free(&error);
  }
  sd.unref(bus);
  return value;
}

// Perform the full portal ScreenCast flow and return the PipeWire fd + node ID.
// sourceType: 1=MONITOR, 2=WINDOW. restoreToken: the one of the last
// session, given back to the portal so that it may skip its picker; replaced
// by the one the portal gives for this session.
static PortalScreenCastResult
openPortalScreenCast(sd_bus* bus, uint32_t sourceType, std::string& restoreToken)
{
  auto& sd = libsdbus::instance();
  if(!sd.available)
    return {};

  if(!bus)
  {
    qDebug() << "WindowCapture PipeWire: no session bus";
    return {};
  }

  PortalScreenCastResult result;
  sd_bus_error error{nullptr, nullptr, 0};

  // ── Step 1: CreateSession ──
  std::string sessionToken = makeToken();
  std::string requestToken = makeToken();
  std::string requestPath = makeRequestPath(sd, bus, requestToken);

  PortalResponse resp{&sd, {}, {}, {}, false, {}};
  sd_bus_slot* slot = nullptr;

  {
    std::string matchRule
        = "type='signal',interface='org.freedesktop.portal.Request'"
          ",member='Response',path='"
          + requestPath + "'";
    sd.add_match(bus, &slot, matchRule.c_str(), onPortalResponse, &resp);
  }

  {
    sd_bus_message* msg = nullptr;
    sd.message_new_method_call(
        bus, &msg, PORTAL_DEST, PORTAL_PATH, PORTAL_SCREENCAST_IFACE,
        "CreateSession");
    sd.message_open_container(msg, 'a', "{sv}");
    appendDictString(sd, msg, "handle_token", requestToken.c_str());
    appendDictString(
        sd, msg, "session_handle_token", sessionToken.c_str());
    sd.message_close_container(msg);

    sd_bus_message* reply = nullptr;
    int r = sd.call(bus, msg, 0, &error, &reply);
    sd.message_unref(msg);
    if(reply)
      sd.message_unref(reply);

    if(r < 0)
    {
      qDebug() << "WindowCapture PipeWire: CreateSession call failed:"
               << (error.message ? error.message : "unknown");
      sd.error_free(&error);
      sd.slot_unref(slot);
      return result;
    }
  }

  if(!waitForResponse(sd, bus, resp, 30000) || resp.code != 0)
  {
    qDebug() << "WindowCapture PipeWire: CreateSession rejected or timed out";
    sd.slot_unref(slot);
    return result;
  }

  std::string sessionHandle = resp.session_handle;
  result.session = sessionHandle;
  sd.slot_unref(slot);
  slot = nullptr;

  if(sessionHandle.empty())
  {
    qDebug() << "WindowCapture PipeWire: no session handle in response";
    return result;
  }

  // ── Step 2: SelectSources ──
  const auto cursorModes = portalScreenCastProperty("AvailableCursorModes");
  const auto version = portalScreenCastProperty("version");
  requestToken = makeToken();
  requestPath = makeRequestPath(sd, bus, requestToken);
  resp = PortalResponse{&sd, {}, {}, {}, false, {}};

  {
    std::string matchRule
        = "type='signal',interface='org.freedesktop.portal.Request'"
          ",member='Response',path='"
          + requestPath + "'";
    sd.add_match(bus, &slot, matchRule.c_str(), onPortalResponse, &resp);
  }

  {
    sd_bus_message* msg = nullptr;
    sd.message_new_method_call(
        bus, &msg, PORTAL_DEST, PORTAL_PATH, PORTAL_SCREENCAST_IFACE,
        "SelectSources");
    sd.message_append_basic(msg, 'o', sessionHandle.c_str());
    sd.message_open_container(msg, 'a', "{sv}");
    appendDictString(sd, msg, "handle_token", requestToken.c_str());
    appendDictUint32(sd, msg, "types", sourceType);
    appendDictBool(sd, msg, "multiple", false);
    // A cursor mode the portal does not offer fails the whole request
    if(cursorModes && (*cursorModes & PORTAL_CURSOR_EMBEDDED))
      appendDictUint32(sd, msg, "cursor_mode", PORTAL_CURSOR_EMBEDDED);
    // Version 4: the portal hands a token with which the next session on
    // this connection can have the same source, without the picker. Each
    // start() of the backend, at every rebuild of the render graph, is one.
    if(version && *version >= 4)
    {
      appendDictUint32(sd, msg, "persist_mode", 1); // while the connection lives
      if(!restoreToken.empty())
        appendDictString(sd, msg, "restore_token", restoreToken.c_str());
    }
    sd.message_close_container(msg);

    sd_bus_message* reply = nullptr;
    int r = sd.call(bus, msg, 0, &error, &reply);
    sd.message_unref(msg);
    if(reply)
      sd.message_unref(reply);

    if(r < 0)
    {
      qDebug() << "WindowCapture PipeWire: SelectSources call failed:"
               << (error.message ? error.message : "unknown");
      sd.error_free(&error);
      sd.slot_unref(slot);
      return result;
    }
  }

  if(!waitForResponse(sd, bus, resp, 60000) || resp.code != 0)
  {
    qDebug() << "WindowCapture PipeWire: SelectSources rejected or timed out";
    sd.slot_unref(slot);
    return result;
  }
  sd.slot_unref(slot);
  slot = nullptr;

  // ── Step 3: Start (user confirms the picker) ──
  requestToken = makeToken();
  requestPath = makeRequestPath(sd, bus, requestToken);
  resp = PortalResponse{&sd, {}, {}, {}, false, {}};

  {
    std::string matchRule
        = "type='signal',interface='org.freedesktop.portal.Request'"
          ",member='Response',path='"
          + requestPath + "'";
    sd.add_match(bus, &slot, matchRule.c_str(), onPortalResponse, &resp);
  }

  {
    sd_bus_message* msg = nullptr;
    sd.message_new_method_call(
        bus, &msg, PORTAL_DEST, PORTAL_PATH, PORTAL_SCREENCAST_IFACE,
        "Start");
    sd.message_append_basic(msg, 'o', sessionHandle.c_str());
    sd.message_append_basic(msg, 's', ""); // parent window identifier
    sd.message_open_container(msg, 'a', "{sv}");
    appendDictString(sd, msg, "handle_token", requestToken.c_str());
    sd.message_close_container(msg);

    sd_bus_message* reply = nullptr;
    int r = sd.call(bus, msg, 0, &error, &reply);
    sd.message_unref(msg);
    if(reply)
      sd.message_unref(reply);

    if(r < 0)
    {
      qDebug() << "WindowCapture PipeWire: Start call failed:"
               << (error.message ? error.message : "unknown");
      sd.error_free(&error);
      sd.slot_unref(slot);
      return result;
    }
  }

  if(!waitForResponse(sd, bus, resp, 60000) || resp.code != 0)
  {
    qDebug() << "WindowCapture PipeWire: Start rejected or timed out";
    sd.slot_unref(slot);
    return result;
  }

  // Extract the PipeWire node ID from the Start response
  result.pipewire_node = resp.pipewire_node;
  if(!resp.restore_token.empty())
    restoreToken = resp.restore_token;
  qDebug() << "WindowCapture PipeWire: got node id:" << result.pipewire_node;

  sd.slot_unref(slot);
  slot = nullptr;

  // ── Step 4: OpenPipeWireRemote ──
  {
    sd_bus_message* msg = nullptr;
    sd.message_new_method_call(
        bus, &msg, PORTAL_DEST, PORTAL_PATH, PORTAL_SCREENCAST_IFACE,
        "OpenPipeWireRemote");
    sd.message_append_basic(msg, 'o', sessionHandle.c_str());
    sd.message_open_container(msg, 'a', "{sv}");
    sd.message_close_container(msg);

    sd_bus_message* reply = nullptr;
    int r = sd.call(bus, msg, 0, &error, &reply);
    sd.message_unref(msg);

    if(r < 0 || !reply)
    {
      qDebug() << "WindowCapture PipeWire: OpenPipeWireRemote failed:"
               << (error.message ? error.message : "unknown");
      sd.error_free(&error);
      if(reply)
        sd.message_unref(reply);
      return result;
    }

    // The fd read from a message belongs to it, and is closed with it:
    // duplicate it first.
    int fd = -1;
    sd.message_read_basic(reply, 'h', &fd);
    result.fd = fd >= 0 ? ::fcntl(fd, F_DUPFD_CLOEXEC, 0) : -1;
    sd.message_unref(reply);

    if(result.fd < 0)
    {
      qDebug() << "WindowCapture PipeWire: invalid fd from OpenPipeWireRemote";
      return result;
    }
  }

  return result;
}

// Ends a portal session: the desktop stops sharing. The connection stays:
// the restore tokens of its sessions are only valid on it.
static void closePortalSession(sd_bus* bus, std::string& session)
{
  auto& sd = libsdbus::instance();
  if(bus && !session.empty())
  {
    sd_bus_message* msg = nullptr;
    if(sd.message_new_method_call(
           bus, &msg, PORTAL_DEST, session.c_str(), "org.freedesktop.portal.Session",
           "Close")
           >= 0
       && msg)
    {
      sd_bus_error error{nullptr, nullptr, 0};
      sd_bus_message* reply = nullptr;
      sd.call(bus, msg, 5000000, &error, &reply);
      sd.message_unref(msg);
      if(reply)
        sd.message_unref(reply);
      sd.error_free(&error);
    }
  }
  session.clear();
}

// What the portal can capture, see portalSupportsMode(); 0 without a portal
static uint32_t portalSourceTypes()
{
  return portalScreenCastProperty("AvailableSourceTypes").value_or(0);
}

} // anonymous namespace

// ─── PipeWire Window Capture Backend ─────────────────────────────────────────

class PipeWireWindowCaptureBackend final : public WindowCaptureBackend
{
public:
  ~PipeWireWindowCaptureBackend() override
  {
    stop();
    if(m_portalBus)
      libsdbus::instance().unref(m_portalBus);
  }

  bool available() const override
  {
    auto& pw = libremidi::pipewire::load();
    return pw.stream_available && pw.context_connect_fd && sourceTypes() != 0;
  }

  bool supportsMode(CaptureMode mode) const override
  {
    return portalSupportsMode(sourceTypes(), mode);
  }

  std::vector<CapturableWindow> enumerate() override
  {
    // Wayland does not allow window enumeration.
    // The portal picker dialog handles selection during start().
    return {};
  }

  std::vector<CapturableScreen> enumerateScreens() override
  {
    // Wayland does not allow screen enumeration.
    // The portal picker dialog handles selection during start().
    return {};
  }

  std::string problem() const override { return m_problem; }
  bool asksUser(CaptureMode mode) const override { return supportsMode(mode); }

  bool start(const CaptureTarget& target) override
  {
    stop();
    m_problem.clear();

    auto& pw = libremidi::pipewire::load();
    if(!pw.stream_available || !pw.context_connect_fd)
      return false;

    if(!supportsMode(target.mode))
    {
      m_problem = target.mode == CaptureMode::Region
                      ? "A region of the screen cannot be captured through the "
                        "screen sharing service of the desktop: capture a screen "
                        "or a window instead."
                  : target.mode == CaptureMode::Window
                      ? "The screen sharing service of the desktop cannot capture "
                        "a single window: capture a screen instead."
                      : "The screen sharing service of the desktop cannot capture "
                        "a screen: capture a window instead.";
      return false;
    }

    // Choose portal source type based on capture mode
    uint32_t sourceType = PORTAL_SOURCE_WINDOW;
    switch(target.mode)
    {
      case CaptureMode::Window:
        sourceType = PORTAL_SOURCE_WINDOW;
        break;
      case CaptureMode::AllScreens:
      case CaptureMode::SingleScreen:
        sourceType = PORTAL_SOURCE_MONITOR;
        break;
      case CaptureMode::Region:
        return false;
    }

    // Run the portal flow to get a PipeWire fd and node ID.
    auto portalResult = openPortalScreenCast(portalBus(), sourceType, m_restoreToken);
    m_portalSession = portalResult.session;
    if(portalResult.fd < 0)
    {
      qDebug() << "WindowCapture PipeWire: portal flow failed";
      closePortalSession(m_portalBus, m_portalSession);
      m_problem
          = "The screen sharing service of the desktop gave nothing to "
            "capture: the request was cancelled, refused, or not "
            "answered within a minute.";
      return false;
    }
    m_pipewireNode = portalResult.pipewire_node;

    // Build a per-session pipewire context attached to the portal's
    // socket fd. Different from the process-wide shared_context() —
    // portal sessions get a private connection scoped to the
    // screencast permission grant. The context takes ownership of
    // the fd and closes it on destruction.
    libremidi::pipewire::context_config cfg{};
    cfg.kind = libremidi::pipewire::loop_kind::thread;
    cfg.loop_name = "score-wincap";
    cfg.fd = portalResult.fd;
    cfg.auto_reconnect = false; // Portal session is one-shot; if the
                                // socket dies, the permission is gone.

    m_pwContext = libremidi::pipewire::context::make(
        libremidi::pipewire::shared_instance(), cfg);
    if(!m_pwContext || !m_pwContext->ok())
    {
      qDebug()
          << "WindowCapture PipeWire: context attach to portal fd failed";
      m_pwContext.reset();
      closePortalSession(m_portalBus, m_portalSession);
      return false;
    }

    // Watch for the portal revoking the screencast permission (user
    // hits "Stop sharing" or the source closes). The daemon takes
    // away our node id when that happens; we flip m_running so the
    // next onProcess bails and frames stop being produced.
    m_pwSubs.clear();
    const std::uint32_t targetNodeId = m_pipewireNode;
    m_pwSubs.push_back(m_pwContext->on_node_removed(
        [this, targetNodeId](std::uint32_t removed_id) {
      if(removed_id == targetNodeId)
      {
        qDebug() << "WindowCapture PipeWire: portal source revoked";
        m_running.store(false, std::memory_order_release);
      }
    }));
    m_pwSubs.push_back(m_pwContext->on_state_changed(
        [](libremidi::pipewire::connection_state s) {
      using cs = libremidi::pipewire::connection_state;
      const char* name = (s == cs::connected)    ? "connected"
                         : (s == cs::connecting) ? "connecting"
                         : (s == cs::broken)     ? "broken"
                                                 : "disconnected";
      qDebug() << "WindowCapture PipeWire: portal context ->" << name;
    }));

    // Stream lifecycle under the thread-loop lock. The new shared
    // context drives its own thread; we just create + connect the
    // stream and stash the listener.
    int connect_rc = 0;
    m_pwContext->with_lock([&] {
      pw_properties* props = pw.properties_new(
          PW_KEY_MEDIA_TYPE, "Video", PW_KEY_MEDIA_CATEGORY, "Capture",
          PW_KEY_MEDIA_ROLE, "Screen", nullptr);

      m_stream = pw.stream_new(
          m_pwContext->pw_core_ptr(), "score-window-capture", props);
      if(!m_stream)
      {
        qDebug() << "WindowCapture PipeWire: pw_stream_new failed";
        return;
      }

      m_streamEvents = {};
      m_streamEvents.version = PW_VERSION_STREAM_EVENTS;
      m_streamEvents.state_changed
          = &PipeWireWindowCaptureBackend::onStateChanged;
      m_streamEvents.param_changed
          = &PipeWireWindowCaptureBackend::onParamChanged;
      m_streamEvents.process
          = &PipeWireWindowCaptureBackend::onProcess;

      m_streamListener = {};
      pw.stream_add_listener(
          m_stream, &m_streamListener, &m_streamEvents, this);

      // Build EnumFormat into a scratch buffer; lifetime is fine as
      // pipewire copies the pod during stream_connect.
      uint8_t pod_buf[1024];
      const spa_pod* params[1] = {
          buildEnumFormatPod(pod_buf, sizeof(pod_buf))};

      connect_rc = pw.stream_connect(
          m_stream, PW_DIRECTION_INPUT, m_pipewireNode,
          (pw_stream_flags)(
              PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS),
          params, 1);
    });

    if(!m_stream || connect_rc < 0)
    {
      qDebug() << "WindowCapture PipeWire: pw_stream_connect failed:"
               << connect_rc;
      stop();
      return false;
    }

    m_running.store(true, std::memory_order_release);
    return true;
  }

  void stop() override
  {
    m_running.store(false, std::memory_order_release);

    auto& pw = libremidi::pipewire::load();

    // Subscriptions hold weak refs to m_pwContext; release before
    // dropping the context so the dtor path doesn't double-dispatch.
    m_pwSubs.clear();

    // Tear down our stream under the thread-loop lock BEFORE releasing
    // the context. The shared context's own destructor handles the
    // remaining proxy/core/loop teardown in the right order (locked +
    // pre-stop).
    if(m_pwContext && m_stream)
    {
      m_pwContext->with_lock([&] {
        if(pw.stream_disconnect)
          pw.stream_disconnect(m_stream);
        if(pw.stream_destroy)
          pw.stream_destroy(m_stream);
        m_stream = nullptr;
      });
    }

    // Releasing the shared_ptr triggers context::~context, which:
    //   - acquires the thread-loop lock
    //   - tears down registry/core/context proxies
    //   - releases the lock, stops + destroys the thread_loop
    // No "wrong context" errors because everything proxy-shaped is
    // destroyed while the loop is still alive.
    m_pwContext.reset();
    closePortalSession(m_portalBus, m_portalSession);

    {
      std::lock_guard lock(m_frameMutex);
      m_frameData.clear();
      m_grabData.clear();
      m_frameNew = false;
      m_frameWidth = 0;
      m_frameHeight = 0;
      m_frameStride = 0;
      m_frameFormat = CapturedFrame::None;
      if(m_dmabufFdDup >= 0)
        ::close(m_dmabufFdDup);
      m_dmabufFdDup = -1;
      m_dmabufFd = -1;
    }
  }

  CapturedFrame grab() override
  {
    if(!m_running.load(std::memory_order_acquire))
      return {};

    std::lock_guard lock(m_frameMutex);

    if(m_frameFormat == CapturedFrame::None)
      return {};

    CapturedFrame frame;
    frame.width = m_frameWidth;
    frame.height = m_frameHeight;

    if(m_frameFormat == CapturedFrame::DMA_BUF_FD)
    {
      frame.type = CapturedFrame::DMA_BUF_FD;
      // Hand the consumer its OWN dup: our m_dmabufFdDup is closed and
      // replaced by the pipewire thread on the next frame, which would
      // otherwise race the consumer's import (EBADF / wrong buffer).
      // The consumer owns and closes this fd (ownsDmabufFd).
      frame.dmabufFd
          = m_dmabufFd >= 0 ? ::fcntl(m_dmabufFd, F_DUPFD_CLOEXEC, 0) : -1;
      frame.ownsDmabufFd = (frame.dmabufFd >= 0);
      frame.drmFormat = m_drmFormat;
      frame.drmModifier = m_drmModifier;
      frame.dmabufStride = m_dmabufStride;
      frame.dmabufOffset = m_dmabufOffset;
    }
    else
    {
      // Double buffer: hand the consumer its own vector so the pipewire
      // thread's next resize/memcpy can't reallocate storage the render
      // thread is still reading from.
      if(m_frameNew)
      {
        std::swap(m_frameData, m_grabData);
        m_frameNew = false;
      }
      frame.type = m_frameFormat;
      frame.data = m_grabData.data();
      frame.stride = m_frameStride;
    }

    return frame;
  }

private:
  // ── PipeWire stream callbacks (static, dispatched via user_data) ──

  static void onStateChanged(
      void* data, enum pw_stream_state old_state,
      enum pw_stream_state state, const char* error)
  {
    (void)old_state;
    (void)data;

    static constexpr const char* stateNames[]
        = {"error", "unconnected", "connecting", "paused", "streaming"};
    int idx = static_cast<int>(state) + 1;
    if(idx >= 0 && idx < 5)
      qDebug() << "WindowCapture PipeWire: stream state:"
               << stateNames[idx];
    if(error)
      qDebug() << "WindowCapture PipeWire: stream error:" << error;
  }

  static void
  onParamChanged(void* data, uint32_t id, const spa_pod* param)
  {
    if(!param || id != SPA_PARAM_Format)
      return;

    auto* self = static_cast<PipeWireWindowCaptureBackend*>(data);

    // Real spa_format_video_raw_parse from <spa/param/video/format-utils.h>
    // is a static-inline that walks the object via SPA's iteration
    // macros; no extern symbol, no DT_NEEDED.
    spa_video_info_raw info{};
    if(spa_format_video_raw_parse(param, &info) < 0)
      return;

    self->m_spaVideoFormat = info.format;
    self->m_negotiatedWidth = info.size.width;
    self->m_negotiatedHeight = info.size.height;
    qDebug() << "WindowCapture PipeWire: negotiated"
             << info.size.width << "x" << info.size.height
             << "format:" << info.format;
  }

  static void onProcess(void* data)
  {
    auto* self = static_cast<PipeWireWindowCaptureBackend*>(data);
    auto& pw = libremidi::pipewire::load();
    if(!pw.stream_available || !self->m_stream)
      return;

    pw_buffer* buf = pw.stream_dequeue_buffer(self->m_stream);
    if(!buf)
      return;

    spa_buffer* spaBuf = buf->buffer;
    if(!spaBuf || spaBuf->n_datas == 0)
    {
      pw.stream_queue_buffer(self->m_stream, buf);
      return;
    }

    spa_data& d = spaBuf->datas[0];
    int width = self->m_negotiatedWidth;
    int height = self->m_negotiatedHeight;

    if(width <= 0 || height <= 0)
    {
      pw.stream_queue_buffer(self->m_stream, buf);
      return;
    }

    if(d.type == SPA_DATA_MemPtr || d.type == SPA_DATA_MemFd)
    {
      if(d.data && d.chunk && d.chunk->size > 0)
      {
        int stride = d.chunk->stride;
        if(stride <= 0)
          stride = width * 4;

        uint32_t frameOffset = d.chunk->offset;
        uint32_t size = d.chunk->size;
        const uint8_t* src
            = static_cast<const uint8_t*>(d.data) + frameOffset;

        CapturedFrame::Type frameType = CapturedFrame::CPU_BGRA;
        switch(self->m_spaVideoFormat)
        {
          case SPA_VIDEO_FORMAT_RGBx:
          case SPA_VIDEO_FORMAT_RGBA:
            frameType = CapturedFrame::CPU_RGBA;
            break;
          default:
            frameType = CapturedFrame::CPU_BGRA;
            break;
        }

        {
          std::lock_guard lock(self->m_frameMutex);
          self->m_frameData.resize(size);
          std::memcpy(self->m_frameData.data(), src, size);
          self->m_frameWidth = width;
          self->m_frameHeight = height;
          self->m_frameStride = stride;
          self->m_frameFormat = frameType;
          self->m_frameNew = true;
          self->m_dmabufFd = -1;
        }
      }
    }
    else if(d.type == SPA_DATA_DmaBuf)
    {
      if(d.fd >= 0)
      {
        std::lock_guard lock(self->m_frameMutex);
        self->m_frameData.clear();
        self->m_frameWidth = width;
        self->m_frameHeight = height;
        self->m_frameStride = 0;
        self->m_frameFormat = CapturedFrame::DMA_BUF_FD;
        // The buffer is requeued to pipewire at the end of this callback,
        // after which the server may close its fds (renegotiation,
        // teardown). Publish a dup we own so grab()'s import always sees
        // a valid fd. (Producer-side rewrites can still tear; avoiding
        // that needs holding the pw_buffer until the consumer is done.)
        if(self->m_dmabufFdDup >= 0)
          ::close(self->m_dmabufFdDup);
        self->m_dmabufFdDup = fcntl(d.fd, F_DUPFD_CLOEXEC, 0);
        self->m_dmabufFd = self->m_dmabufFdDup;
        self->m_dmabufStride
            = d.chunk ? d.chunk->stride : (width * 4);
        self->m_dmabufOffset
            = d.chunk ? static_cast<int>(d.chunk->offset) : 0;

        // Map SPA video format to DRM fourcc via the shared interop table;
        // unmapped formats fall back to XRGB8888.
        const uint32_t fcc
            = score::gfx::interop::spaToDrmFourcc(self->m_spaVideoFormat);
        self->m_drmFormat = fcc ? fcc : score::gfx::interop::DRM_XRGB8888;
        self->m_drmModifier = 0; // LINEAR
      }
    }

    pw.stream_queue_buffer(self->m_stream, buf);
  }

  // ── Member state ──

  std::shared_ptr<libremidi::pipewire::context> m_pwContext;
  pw_stream* m_stream{};
  pw_stream_events m_streamEvents{};
  spa_hook m_streamListener{};
  uint32_t m_pipewireNode{0};
  std::atomic<bool> m_running{false};

  std::vector<libremidi::pipewire::subscription> m_pwSubs;

  // Negotiated video format
  spa_video_format m_spaVideoFormat{SPA_VIDEO_FORMAT_UNKNOWN};
  int m_negotiatedWidth{0};
  int m_negotiatedHeight{0};

  // Latest frame (written from PipeWire thread, read from grab())
  std::mutex m_frameMutex;
  std::vector<uint8_t> m_frameData;
  // Consumer-side half of the CPU double buffer; only touched by grab().
  std::vector<uint8_t> m_grabData;
  bool m_frameNew{false};
  // Our own dup of the latest DMA-BUF fd; the original belongs to the
  // pw_buffer which is requeued (and may be torn down) before import.
  int m_dmabufFdDup{-1};
  int m_frameWidth{0};
  int m_frameHeight{0};
  int m_frameStride{0};
  CapturedFrame::Type m_frameFormat{CapturedFrame::None};

  // DMA-BUF frame info
  int m_dmabufFd{-1};
  uint32_t m_drmFormat{0};
  uint64_t m_drmModifier{0};
  int m_dmabufStride{0};
  int m_dmabufOffset{0};

  // AvailableSourceTypes, read once
  uint32_t sourceTypes() const
  {
    if(!m_sourceTypesRead)
    {
      m_sourceTypes = portalSourceTypes();
      m_sourceTypesRead = true;
    }
    return m_sourceTypes;
  }
  mutable uint32_t m_sourceTypes{};
  mutable bool m_sourceTypesRead{};

  std::string m_problem;
  // From the last portal session: lets the next one skip the picker.
  std::string m_restoreToken;
  // The connection to the portal, for as long as the backend lives: the
  // portal ends a session with the connection that made it, and only
  // honours a restore token (persist_mode 1) on the connection it was
  // given on.
  sd_bus* portalBus()
  {
    auto& sd = libsdbus::instance();
    if(!m_portalBus && sd.available && (sd.open_user(&m_portalBus) < 0 || !m_portalBus))
      m_portalBus = nullptr;
    return m_portalBus;
  }
  sd_bus* m_portalBus{};
  // The session being captured
  std::string m_portalSession;
};

} // namespace Gfx::WindowCapture

#endif // SCORE_HAS_PIPEWIRE_VIDEO_IO

// ─── Linux factory ──────────────────────────────────────────────────────────

namespace Gfx::WindowCapture
{

std::unique_ptr<WindowCaptureBackend> createWindowCaptureBackend()
{
#if defined(HAS_X11_WINDOW_CAPTURE)
  const auto x11 = probeX11Display();
#else
  const auto x11 = X11Display::Absent;
#endif
  const bool wayland = isWaylandSession(
      std::getenv("WAYLAND_DISPLAY"), std::getenv("XDG_SESSION_TYPE"));

  const auto order = linuxBackendOrder(x11, wayland);
  for(const auto backend : order)
  {
    switch(backend)
    {
      case LinuxBackend::X11:
#if defined(HAS_X11_WINDOW_CAPTURE)
        if(auto x = createX11Backend(false))
          return x;
#endif
        break;
      case LinuxBackend::Portal:
#if defined(SCORE_HAS_PIPEWIRE_VIDEO_IO)
        if(auto pw = std::make_unique<PipeWireWindowCaptureBackend>(); pw->available())
        {
#if defined(HAS_X11_WINDOW_CAPTURE)
          // The windows of X11 applications remain capturable through
          // Xwayland when the portal does not offer windows.
          if(std::ranges::find(order, LinuxBackend::X11OnXWayland) != order.end())
            if(auto x = createX11Backend(true))
              return std::make_unique<FirstSupportingBackend>(
                  std::move(pw), std::move(x));
#endif
          return pw;
        }
#endif
        break;
      case LinuxBackend::X11OnXWayland:
#if defined(HAS_X11_WINDOW_CAPTURE)
        if(auto x = createX11Backend(true))
        {
          qWarning() << "Window capture: Wayland session without a screen "
                        "sharing service (xdg-desktop-portal): only windows of "
                        "X11 applications can be captured.";
          return x;
        }
#endif
        break;
    }
  }
  return nullptr;
}

} // namespace Gfx::WindowCapture
