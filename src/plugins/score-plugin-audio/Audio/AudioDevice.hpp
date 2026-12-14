#pragma once
#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/DeviceSettings.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolSettingsWidget.hpp>

#include <score/tools/std/String.hpp>

#include <ossia/network/generic/generic_device.hpp>

#include <score_plugin_audio_export.h>

#include <functional>

#include <verdigris>

namespace ossia
{
class audio_engine;
class audio_protocol;
}
class QLineEdit;
namespace Dataflow
{
class AudioProtocolFactory final : public Device::ProtocolFactory
{
  SCORE_CONCRETE("2835e6da-9b55-4029-9802-e1c817acbdc1")
  QString prettyName() const noexcept override;
  QString category() const noexcept override;
  QUrl manual() const noexcept override;
  Device::DeviceEnumerators
  getEnumerators(const score::DocumentContext& ctx) const override;

  Device::DeviceInterface* makeDevice(
      const Device::DeviceSettings& settings,
      const Explorer::DeviceDocumentPlugin& plugin,
      const score::DocumentContext& ctx) override;
  const Device::DeviceSettings& defaultSettings() const noexcept override;
  Device::AddressDialog* makeAddAddressDialog(
      const Device::DeviceInterface& dev, const score::DocumentContext& ctx,
      QWidget* parent) override;
  Device::AddressDialog* makeEditAddressDialog(
      const Device::AddressSettings&, const Device::DeviceInterface& dev,
      const score::DocumentContext& ctx, QWidget*) override;

  Device::ProtocolSettingsWidget* makeSettingsWidget() override;

  QVariant makeProtocolSpecificSettings(const VisitorVariant& visitor) const override;

  void serializeProtocolSpecificSettings(
      const QVariant& data, const VisitorVariant& visitor) const override;

  bool checkCompatibility(
      const Device::DeviceSettings& a,
      const Device::DeviceSettings& b) const noexcept override;
};

class SCORE_PLUGIN_AUDIO_EXPORT AudioDevice final : public Device::DeviceInterface
{
  W_OBJECT(AudioDevice)
public:
  explicit AudioDevice(const Device::DeviceSettings& settings);
  ~AudioDevice();

  void addNode(const Device::Node& n) override;
  void addAddress(const Device::FullAddressSettings& settings) override;

  void updateAddress(
      const State::Address& currentAddr,
      const Device::FullAddressSettings& settings) override;

  void removeNode(const State::Address& address) override;

  bool reconnect() override;
  void recreate(const Device::Node& n) override;
  const std::shared_ptr<ossia::net::generic_device>& sharedDevice() const noexcept
  {
    return m_dev;
  }
  ossia::net::device_base* getDevice() const override { return m_dev.get(); }

  //! The gain of a port, typed in the device explorer: an undoable change.
  score::Command* valueCommand(
      const State::Address& addr, const ossia::value& before,
      const ossia::value& after) const override;
  ossia::audio_protocol* getProtocol() const { return m_protocol; }

  //! Sets the gain of a port, which the document keeps: it is restored when
  //! the document is loaded and when the device reconnects.
  void setGain(const State::Address& addr, double gain);

  //! The whole device was rebuilt: every audio_parameter pointer is new.
  void changed() E_SIGNAL(SCORE_PLUGIN_AUDIO_EXPORT, changed)
  //! A mapped or virtual port was added, edited or removed.
  void portsChanged() E_SIGNAL(SCORE_PLUGIN_AUDIO_EXPORT, portsChanged)

private:
  using Device::DeviceInterface::refresh;
  //! Prepares a port; returns what must change between two audio ticks.
  [[nodiscard]] std::function<void()>
  setupNode(ossia::net::node_base&, const ossia::extended_attributes& attr);
  //! Hands the ports to the audio callback, with `change`, between two ticks.
  void publishPorts(const std::function<void()>& change = {});
  Device::Node refresh() override;
  void disconnect() override;
  void releaseNode(ossia::net::node_base& node) override;
  ossia::audio_protocol* m_protocol{};
  // What the tree was built for: a restarted engine is another one, even at
  // the same address.
  std::weak_ptr<ossia::audio_engine> m_builtFor;
  int m_builtInputs{-1};
  int m_builtOutputs{-1};
  std::shared_ptr<ossia::net::generic_device> m_dev;

  struct hash
  {
    std::size_t operator()(const QStringList& q) const noexcept { return qHash(q); }
  };

  ossia::hash_map<QStringList, Device::FullAddressSettings, hash> m_customAddresses;

  //! What publishPorts was given while a subtree is added.
  std::vector<std::function<void()>> m_batched;
  bool m_batching{};
};

class AudioSettingsWidget final : public Device::ProtocolSettingsWidget
{
public:
  AudioSettingsWidget(QWidget* parent = nullptr);

  Device::DeviceSettings getSettings() const override;

  void setSettings(const Device::DeviceSettings& settings) override;

private:
  void setDefaults();
  QLineEdit* m_deviceNameEdit{};
};
}
