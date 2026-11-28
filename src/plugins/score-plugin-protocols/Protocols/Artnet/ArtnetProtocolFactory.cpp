#include <ossia/detail/config.hpp>
#if defined(OSSIA_PROTOCOL_ARTNET)
#include "ArtnetDevice.hpp"
#include "ArtnetProtocolFactory.hpp"
#include "ArtnetProtocolSettingsWidget.hpp"
#include "ArtnetSpecificSettings.hpp"

#include <State/Widgets/AddressFragmentLineEdit.hpp>

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/widgets/SignalUtils.hpp>

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QObject>
#include <QUrl>

namespace Protocols
{

Device::SyncDirections
ArtnetProtocolFactory::syncDirections(const Device::DeviceSettings& settings) const noexcept
{
  const auto set = settings.deviceSpecificSettings.value<ArtnetSpecificSettings>();
  switch(set.transport)
  {
    case ArtnetSpecificSettings::ArtNet:
    case ArtnetSpecificSettings::ArtNetV2:
      if(set.mode == ArtnetSpecificSettings::Source)
        return {.receive = false, .send = true};
      return {.receive = true, .send = false};
    default:
      return {.receive = false, .send = false};
  }
}

QString ArtnetProtocolFactory::prettyName() const noexcept
{
  return QObject::tr("DMX");
}

QUrl ArtnetProtocolFactory::manual() const noexcept
{
  return QUrl("https://ossia.io/score-docs/devices/artnet-device.html");
}

QString ArtnetProtocolFactory::category() const noexcept
{
  return StandardCategories::lights;
}

Device::DeviceInterface* ArtnetProtocolFactory::makeDevice(
    const Device::DeviceSettings& settings, const Explorer::DeviceDocumentPlugin& plugin,
    const score::DocumentContext& ctx)
{
  return new ArtnetDevice{settings, plugin.networkContext()};
}

const Device::DeviceSettings& ArtnetProtocolFactory::defaultSettings() const noexcept
{
  static const Device::DeviceSettings& settings = [&]() {
    Device::DeviceSettings s;
    s.protocol = concreteKey();
    s.name = "DMX";
    ArtnetSpecificSettings settings;
    s.deviceSpecificSettings = QVariant::fromValue(settings);
    return s;
  }();

  return settings;
}

Device::ProtocolSettingsWidget* ArtnetProtocolFactory::makeSettingsWidget()
{
  return new ArtnetProtocolSettingsWidget;
}

QVariant
ArtnetProtocolFactory::makeProtocolSpecificSettings(const VisitorVariant& visitor) const
{
  return makeProtocolSpecificSettings_T<ArtnetSpecificSettings>(visitor);
}

void ArtnetProtocolFactory::serializeProtocolSpecificSettings(
    const QVariant& data, const VisitorVariant& visitor) const
{
  serializeProtocolSpecificSettings_T<ArtnetSpecificSettings>(data, visitor);
}

bool ArtnetProtocolFactory::checkCompatibility(
    const Device::DeviceSettings& a, const Device::DeviceSettings& b) const noexcept
{
  auto lhs = a.deviceSpecificSettings.value<ArtnetSpecificSettings>();
  auto rhs = b.deviceSpecificSettings.value<ArtnetSpecificSettings>();
  if(lhs.transport != rhs.transport)
    return true;
  if(lhs.transport == ArtnetSpecificSettings::ArtNetV2)
    return lhs.host != rhs.host;

  return true; //  TODO
}
}
#endif
