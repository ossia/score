#pragma once
#include <Device/Protocol/SyncSettings.hpp>

#include <Sync/EndpointFactory.hpp>

class QCheckBox;

class QFormLayout;

namespace Sync
{
//! One row per sync protocol a device can carry: a check box and its options.
//! A device receives or sends as its protocol does: a MIDI input receives.
class SettingsWidget final : public Device::SyncSettingsWidget
{
public:
  SettingsWidget(
      const UuidKey<Device::ProtocolFactory>& protocol,
      std::vector<const EndpointFactory*> factories, QWidget* parent);

  std::vector<Device::SyncEndpointSettings> settings() const override;
  void setSettings(const std::vector<Device::SyncEndpointSettings>& s) override;
  void setDirections(Device::SyncDirections d) override;
  int shownRows() const noexcept override;
  int enabledRows() const noexcept override;

private:
  struct Value
  {
    Option option;
    QWidget* widget{};
    QWidget* label{};
  };
  struct Row
  {
    const EndpointFactory* factory{};
    QCheckBox* enabled{};
    QWidget* options{};
    QFormLayout* form{};
    std::vector<Value> values;
    bool receive{};
    bool send{};
  };
  void updateRow(Row& r);
  UuidKey<Device::ProtocolFactory> m_protocol;
  std::vector<Row> m_rows;
};

class SettingsFactory final : public Device::SyncSettingsFactory
{
  SCORE_CONCRETE("b03c8f7e-4b9d-4ec0-9c7f-6d8b0e2f4a79")
public:
  Device::SyncSettingsWidget*
  make(const UuidKey<Device::ProtocolFactory>& protocol, QWidget* parent) const override;
};
}
