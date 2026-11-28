#pragma once
#include <State/Address.hpp>

#include <Process/Process.hpp>

#include <Device/Protocol/DeviceSettings.hpp>

#include <score/plugins/documentdelegate/plugin/DocumentPlugin.hpp>

#include <ossia/sync/hub.hpp>

#include <score_plugin_sync_export.h>

#include <QHash>

#include <array>

#include <verdigris>

#include <memory>
#include <optional>
#include <vector>

namespace Device
{
class DeviceInterface;
}
namespace ossia::net
{
class node_base;
class parameter_base;
}

namespace Sync
{
class EndpointFactory;

/**
 * The sync endpoints of a document's devices, as their settings ask for them.
 *
 * Each is published under score:/sync/<device>/<kind>: where its clock is, and
 * parameters that send its commands. What it receives is routed to the
 * transport of the score: tree, and cues to score:/triggers.
 */
class SCORE_PLUGIN_SYNC_EXPORT DocumentPlugin final : public score::DocumentPlugin
{
  W_OBJECT(DocumentPlugin)
public:
  DocumentPlugin(const score::DocumentContext& ctx, QObject* parent);
  ~DocumentPlugin() override;


  struct Endpoint
  {
    QString device;
    QString kind;
    const EndpointFactory* factory{};
    Device::SyncEndpointSettings settings;
    std::shared_ptr<ossia::sync::endpoint> ep;

    ossia::net::node_base* node{};
    ossia::net::parameter_base* position{};
    ossia::net::parameter_base* smpte{};
    ossia::net::parameter_base* running{};
    ossia::net::parameter_base* tempo{};
    ossia::net::parameter_base* received{};

    //! Its HubAction slot; -1 without
    int slot{-1};
    //! Whether it sends where the root interval is: it sends, and no Lead
    //! process binds it
    bool lead{};
  };

  const Endpoint* endpoint(const QString& device, const QString& kind) const noexcept;
  const std::vector<std::unique_ptr<Endpoint>>& endpoints() const noexcept
  {
    return m_endpoints;
  }

  //! The device and kind of score:/sync/<device>/<kind>[/...]
  static std::optional<std::pair<QString, QString>>
  parseAddress(const State::Address& a) noexcept;

  //! Delivers what came in and refreshes the published state. GUI thread.
  void poll();

  //! Starts the transport when a clock the root interval follows starts.
  void armedStart();

  //! Publishes where the root interval is, under score:/: position, smpte...
  void publishTransport();

  //! The project's timecode: Sync::ProjectSettings
  ossia::sync::frame_rate frameRate() const noexcept;
  double startOffset() const noexcept;

  //! How the root interval's Follow binding is locked, while it plays
  ossia::sync::chase_state clockState() const noexcept;
  //! By the executors of Timeline Sync processes, GUI thread
  void setBindingStatus(
      const Id<Process::ProcessModel>& process,
      std::shared_ptr<ossia::sync::binding_status> status);

  //! Makes the endpoints of the device again, from its settings.
  void rebuild(Device::DeviceInterface& dev);
  //! The JACK row of the audio device is the JACK transport mode of the engine
  void applyJackTransport(Device::DeviceInterface& dev);
  static const UuidKey<Device::ProtocolFactory>& audioProtocolKey() noexcept;

  //! Released endpoints the audio thread may still be using
  std::size_t releasing() const noexcept { return m_released.size(); }

private:
  void timerEvent(QTimerEvent*) override;
  void on_documentClosing() override;
  void remove(const QString& device);
  void publish(Endpoint& e);
  void route(const Endpoint& e, const ossia::sync::addressed_message& m);
  void createCommandParameters(Endpoint& e);
  void release(Endpoint& e);
  void collect(bool wait);
  void updateLeads();
  void updateIndicators();
  void watchLocks();
  ossia::net::node_base* scoreRoot() const;

  std::vector<std::unique_ptr<Endpoint>> m_endpoints;
  QHash<Device::DeviceInterface*, std::array<QMetaObject::Connection, 2>> m_watched;
  int m_timer{};
  int m_timerTicks{};
  //! Endpoints the audio thread may still use, and HubAction::ticks() then
  struct Released
  {
    std::shared_ptr<ossia::sync::endpoint> ep;
    int64_t ticks{};
    int64_t ns{};
  };
  std::vector<Released> m_released;
  bool m_clockRunning{};
  int64_t m_lastTicks{-1};
  struct LockWatch
  {
    Id<Process::ProcessModel> process;
    ossia::sync::chase_state state{};
    int64_t warned_ns{};
  };
  std::vector<LockWatch> m_lockWatch;
  std::vector<std::pair<Id<Process::ProcessModel>, std::shared_ptr<ossia::sync::binding_status>>>
      m_statuses;
  struct
  {
    ossia::net::parameter_base* position{};
    ossia::net::parameter_base* smpte{};
    ossia::net::parameter_base* bar{};
    ossia::net::parameter_base* beat{};
    ossia::net::parameter_base* subdivision{};
    ossia::net::parameter_base* tempo{};
    ossia::net::parameter_base* speed{};
  } m_transport;
};
}
