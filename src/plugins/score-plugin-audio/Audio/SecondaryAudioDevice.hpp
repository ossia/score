#pragma once
#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/DeviceSettings.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolSettingsWidget.hpp>

#include <Audio/AudioInterface.hpp>
#include <Audio/BridgeSettings.hpp>

#include <score/tools/std/HashMap.hpp>

#include <ossia/network/generic/generic_device.hpp>

#include <QTimer>

#include <score_plugin_audio_export.h>

#include <verdigris>

namespace ossia
{
class audio_engine;
class bridged_audio_protocol;
}
namespace score
{
struct ApplicationContext;
}
class QComboBox;
class QLineEdit;
class QSpinBox;
class QVBoxLayout;

namespace Audio
{
//! A sound card the engine does not run on.
struct SecondaryAudioSettings
{
  AudioFactory::ConcreteKey driver{};
  QString cardIn;
  QString cardOut;
  int rate{};
  int bufferSize{};
  int inputs{2};
  int outputs{2};
  BridgeSettings bridge;

  bool operator==(const SecondaryAudioSettings&) const noexcept = default;
};

//! Opens the card these settings describe. On failure, returns nullptr and
//! says why in error.
SCORE_PLUGIN_AUDIO_EXPORT
std::shared_ptr<ossia::audio_engine> makeSecondaryEngine(
    const SecondaryAudioSettings& set, const score::ApplicationContext& ctx,
    QString& error);

class SecondaryAudioProtocolFactory final : public Device::ProtocolFactory
{
  SCORE_CONCRETE("4f3b6a3e-6c1d-4a7e-9b0f-2d6a8c1e5f37")
  QString prettyName() const noexcept override;
  QString category() const noexcept override;
  QUrl manual() const noexcept override;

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

class SCORE_PLUGIN_AUDIO_EXPORT SecondaryAudioDevice final
    : public Device::DeviceInterface
{
  W_OBJECT(SecondaryAudioDevice)
public:
  SecondaryAudioDevice(
      const Device::DeviceSettings& settings, const score::ApplicationContext& ctx);
  ~SecondaryAudioDevice();

  void addAddress(const Device::FullAddressSettings& settings) override;
  void updateAddress(
      const State::Address& currentAddr,
      const Device::FullAddressSettings& settings) override;
  void removeNode(const State::Address& address) override;

  bool reconnect() override;
  void recreate(const Device::Node& n) override;
  ossia::net::device_base* getDevice() const override { return m_dev.get(); }

  ossia::bridged_audio_protocol* protocol() const noexcept { return m_protocol; }
  const std::shared_ptr<ossia::audio_engine>& engine() const noexcept
  {
    return m_engine;
  }
  int inputs() const noexcept;
  int outputs() const noexcept;
  const QString& error() const noexcept { return m_error; }

  //! Pushes the bridges' measures into the /status nodes.
  void updateStatus();

private:
  using Device::DeviceInterface::refresh;
  Device::Node refresh() override;
  void disconnect() override;
  void createStatusNodes();

  const score::ApplicationContext& m_ctx;
  std::shared_ptr<ossia::audio_engine> m_engine;
  ossia::bridged_audio_protocol* m_protocol{};
  std::shared_ptr<ossia::net::generic_device> m_dev;
  QTimer m_statusTimer;
  QString m_error;

  struct status_params
  {
    ossia::net::parameter_base* input_latency{};
    ossia::net::parameter_base* output_latency{};
    ossia::net::parameter_base* drift{};
    ossia::net::parameter_base* underruns{};
    ossia::net::parameter_base* overruns{};
  } m_status;

  struct hash
  {
    std::size_t operator()(const QStringList& q) const noexcept { return qHash(q); }
  };
  ossia::hash_map<QStringList, Device::FullAddressSettings, hash> m_customAddresses;
};

namespace Settings
{
class Model;
class View;
}

class SecondaryAudioSettingsWidget final : public Device::ProtocolSettingsWidget
{
public:
  explicit SecondaryAudioSettingsWidget(QWidget* parent = nullptr);
  ~SecondaryAudioSettingsWidget() override;

  Device::DeviceSettings getSettings() const override;
  void setSettings(const Device::DeviceSettings& settings) override;

private:
  void setDriver(AudioFactory::ConcreteKey k);

  struct impl;
  std::unique_ptr<impl> m_impl;
  QLineEdit* m_name{};
  QComboBox* m_driver{};
  QSpinBox* m_inputs{};
  QSpinBox* m_outputs{};
  BridgeSettingsWidget* m_bridge{};
  QVBoxLayout* m_driverArea{};
  QWidget* m_driverWidget{};
};
}

Q_DECLARE_METATYPE(Audio::SecondaryAudioSettings)
W_REGISTER_ARGTYPE(Audio::SecondaryAudioSettings)

template <>
SCORE_PLUGIN_AUDIO_EXPORT void
DataStreamReader::read(const Audio::SecondaryAudioSettings&);
template <>
SCORE_PLUGIN_AUDIO_EXPORT void DataStreamWriter::write(Audio::SecondaryAudioSettings&);
template <>
SCORE_PLUGIN_AUDIO_EXPORT void JSONReader::read(const Audio::SecondaryAudioSettings&);
template <>
SCORE_PLUGIN_AUDIO_EXPORT void JSONWriter::write(Audio::SecondaryAudioSettings&);
