// SPDX-License-Identifier: MIT
#pragma once
#include <Device/Protocol/ProtocolFactoryInterface.hpp>

namespace PixLite
{
class ProtocolFactory final : public ::Device::ProtocolFactory
{
  SCORE_CONCRETE("b1c8376b-7906-42f6-a683-76373a3d9d2e")

  QString prettyName() const noexcept override;
  QString category() const noexcept override;
  ::Device::DeviceEnumerators
  getEnumerators(const score::DocumentContext&) const override;
  Flags flags() const noexcept override { return EditingReloadsEverything; }
  ::Device::DeviceInterface* makeDevice(
      const ::Device::DeviceSettings& settings, const Explorer::DeviceDocumentPlugin&,
      const score::DocumentContext&) override;
  ::Device::ProtocolSettingsWidget* makeSettingsWidget() override;
  const ::Device::DeviceSettings& defaultSettings() const noexcept override;
  ::Device::AddressDialog* makeAddAddressDialog(
      const ::Device::DeviceInterface&, const score::DocumentContext&, QWidget*) override
  {
    return nullptr;
  }
  ::Device::AddressDialog* makeEditAddressDialog(
      const ::Device::AddressSettings&, const ::Device::DeviceInterface&,
      const score::DocumentContext&, QWidget*) override
  {
    return nullptr;
  }
  QVariant makeProtocolSpecificSettings(const VisitorVariant& visitor) const override;
  void serializeProtocolSpecificSettings(
      const QVariant& data, const VisitorVariant& visitor) const override;
  bool checkCompatibility(
      const ::Device::DeviceSettings&,
      const ::Device::DeviceSettings&) const noexcept override;
};
}
