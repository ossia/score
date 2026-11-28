#pragma once
#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/DeviceSettings.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolSettingsWidget.hpp>

#include <score/tools/std/String.hpp>

#include <ossia/network/generic/generic_device.hpp>

#include <score_plugin_audio_export.h>

#include <verdigris>

namespace ossia
{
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

//! Gives a node of an audio device's tree the parameter its address settings
//! describe: mapped input or output channels, or a virtual bus.
SCORE_PLUGIN_AUDIO_EXPORT
void setupAudioNode(ossia::net::node_base&, const ossia::extended_attributes& attr);

//! The dialog that adds or edits such a node, for a device with these channels.
SCORE_PLUGIN_AUDIO_EXPORT
Device::AddressDialog* makeAudioAddressDialog(
    const Device::AddressSettings* set, const Device::DeviceInterface& dev,
    int inputs, int outputs, QWidget* parent);

class SCORE_PLUGIN_AUDIO_EXPORT AudioDevice final : public Device::DeviceInterface
{
  W_OBJECT(AudioDevice)
public:
  explicit AudioDevice(const Device::DeviceSettings& settings);
  ~AudioDevice();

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
  ossia::audio_protocol* getProtocol() const { return m_protocol; }

  void changed() E_SIGNAL(SCORE_PLUGIN_AUDIO_EXPORT, changed)

private:
  using Device::DeviceInterface::refresh;
  void setupNode(ossia::net::node_base&, const ossia::extended_attributes& attr);
  Device::Node refresh() override;
  void disconnect() override;
  ossia::audio_protocol* m_protocol{};
  std::shared_ptr<ossia::net::generic_device> m_dev;

  struct hash
  {
    std::size_t operator()(const QStringList& q) const noexcept { return qHash(q); }
  };

  ossia::hash_map<QStringList, Device::FullAddressSettings, hash> m_customAddresses;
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
