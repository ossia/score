#pragma once
#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolSettingsWidget.hpp>

#include <Sync/EndpointFactory.hpp>

#include <score/serialization/DataStreamFwd.hpp>

#include <QBasicTimer>

#include <score_plugin_sync_export.h>

#include <verdigris>

class QCheckBox;
class QDoubleSpinBox;
class QLineEdit;
class QSpinBox;

namespace ossia::sync
{
class link_session;
}
namespace Explorer
{
class DeviceDocumentPlugin;
}

namespace Sync::Link
{
struct Settings
{
  bool startStopSync{};
  double quantum{4.};
  double latencyMs{};
  //! Link Audio: the channels of the peers, and this many stereo sends
  bool audio{};
  int sends{};
  //! Received audio heard this long after its beat; 0: as soon as it arrives
  double beatDelayMs{};
};

struct link_receive;
class link_protocol;

class ProtocolFactory final : public ::Device::ProtocolFactory
{
  SCORE_CONCRETE("8f2b6c4d-1a3e-4f5b-9c7d-0e1f2a3b4c5d")
public:
  QString prettyName() const noexcept override;
  QString category() const noexcept override;
  ::Device::DeviceInterface* makeDevice(
      const ::Device::DeviceSettings& settings, const Explorer::DeviceDocumentPlugin& plugin,
      const score::DocumentContext& ctx) override;
  ::Device::ProtocolSettingsWidget* makeSettingsWidget() override;
  ::Device::AddressDialog* makeAddAddressDialog(
      const ::Device::DeviceInterface& dev, const score::DocumentContext& ctx,
      QWidget*) override;
  ::Device::AddressDialog* makeEditAddressDialog(
      const ::Device::AddressSettings&, const ::Device::DeviceInterface& dev,
      const score::DocumentContext& ctx, QWidget*) override;
  const ::Device::DeviceSettings& defaultSettings() const noexcept override;
  void serializeProtocolSpecificSettings(
      const QVariant& data, const VisitorVariant& visitor) const override;
  QVariant makeProtocolSpecificSettings(const VisitorVariant& visitor) const override;
  bool checkCompatibility(
      const ::Device::DeviceSettings& a,
      const ::Device::DeviceSettings& b) const noexcept override;
};

/**
 * The Ableton Link session: /tempo and /playing can be set, /beat, /phase,
 * /quantum and /peers are where it is.
 */
class SCORE_PLUGIN_SYNC_EXPORT LinkDevice final : public ::Device::OwningDeviceInterface
{
  W_OBJECT(LinkDevice)
public:
  explicit LinkDevice(const ::Device::DeviceSettings& settings);
  ~LinkDevice() override;

  bool reconnect() override;
  void disconnect() override;

  const std::shared_ptr<ossia::sync::link_session>& session() const noexcept
  {
    return m_session;
  }
  Settings linkSettings() const;

private:
  void timerEvent(QTimerEvent*) override;
  void updateChannels();
  std::shared_ptr<ossia::sync::link_session> m_session;
  QBasicTimer m_timer;
  struct Nodes;
  std::unique_ptr<Nodes> m_nodes;
  link_protocol* m_protocol{};
  std::vector<std::unique_ptr<link_receive>> m_received;
  struct Releasing
  {
    std::unique_ptr<link_receive> r;
    int64_t ticks{};
    int64_t ns{};
  };
  std::vector<Releasing> m_releasing;
};

class SettingsWidget final : public ::Device::ProtocolSettingsWidget
{
public:
  explicit SettingsWidget(QWidget* parent = nullptr);
  ::Device::DeviceSettings getSettings() const override;
  void setSettings(const ::Device::DeviceSettings& settings) override;

private:
  QLineEdit* m_name{};
  QCheckBox* m_startStop{};
  QDoubleSpinBox* m_quantum{};
  QDoubleSpinBox* m_latency{};
  QCheckBox* m_audio{};
  QSpinBox* m_sends{};
  QDoubleSpinBox* m_beatDelay{};
  ::Device::DeviceSettings m_settings;
};

//! Link as a clock: a Link device follows or leads it
class EndpointFactory final : public Sync::EndpointFactory
{
  SCORE_CONCRETE("9a3c7d5e-2b4f-4a6c-8d8e-1f2a3b4c5d6e")
public:
  QString kind() const override;
  bool peer() const override { return true; }
  bool clockNodes() const override { return false; }
  QString prettyName() const override;
  QString shortName() const override;
  bool isClock() const override;
  ossia::sync::time_domain domain() const override;
  bool supports(const UuidKey<::Device::ProtocolFactory>& p) const override;
  std::shared_ptr<ossia::sync::endpoint>
  make(::Device::DeviceInterface& dev, const ::Device::SyncEndpointSettings& s) const override;
};
}

Q_DECLARE_METATYPE(Sync::Link::Settings)
W_REGISTER_ARGTYPE(Sync::Link::Settings)
