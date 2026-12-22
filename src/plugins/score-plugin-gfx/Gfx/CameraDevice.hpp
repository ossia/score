#pragma once
#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/DeviceSettings.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolSettingsWidget.hpp>

#include <Gfx/CameraSettings.hpp>
#include <Gfx/GfxInputDevice.hpp>

#include <score_plugin_gfx_export.h>

#include <utility>
#include <vector>

class QComboBox;
class QLineEdit;

namespace Gfx
{
//! Whether all the framerates a camera announces must be listed, instead of
//! only the highest one of each resolution.
SCORE_PLUGIN_GFX_TEST_EXPORT bool cameraShowAllFramerates() noexcept;

//! Keeps, for each (device, codec, pixel format, color range, resolution),
//! only the mode with the highest framerate.
SCORE_PLUGIN_GFX_TEST_EXPORT void
keepHighestFramerates(std::vector<std::pair<CameraSettings, QString>>& modes);

SCORE_PLUGIN_GFX_TEST_EXPORT CameraSettings
findBestCameraMode(const std::vector<CameraSettings>& candidates);

class CameraProtocolFactory final : public Device::ProtocolFactory
{
  SCORE_CONCRETE("d615690b-f2e2-447b-b70e-a800552db69c")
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
}

SCORE_SERIALIZE_DATASTREAM_DECLARE(, Gfx::CameraSettings);
Q_DECLARE_METATYPE(Gfx::CameraSettings)
namespace Gfx
{
//! The frame size a camera device is set to, invalid for another device.
SCORE_PLUGIN_GFX_EXPORT QSize cameraDeviceSize(const QVariant& deviceSpecificSettings);
//! The frame rate a camera device is set to, 0 for another device or when it has
//! none.
SCORE_PLUGIN_GFX_EXPORT double cameraDeviceRate(const QVariant& deviceSpecificSettings);
//! The frame rates, from the lowest, that the camera of a device offers at its
//! size and format; empty when they cannot be listed.
SCORE_PLUGIN_GFX_EXPORT std::vector<double>
cameraDeviceRates(const QVariant& deviceSpecificSettings);
//! The same among the modes of the cameras.
SCORE_PLUGIN_GFX_TEST_EXPORT std::vector<double>
cameraRates(const CameraSettings& camera, const std::vector<CameraSettings>& modes);
}
W_REGISTER_ARGTYPE(Gfx::CameraSettings)
