// SPDX-License-Identifier: MIT
#include "ProtocolFactory.hpp"

#include "Device.hpp"
#include "Discovery.hpp"
#include "Settings.hpp"

#include <State/Widgets/AddressFragmentLineEdit.hpp>

#include <Device/Protocol/ProtocolSettingsWidget.hpp>

#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QSpinBox>
#include <QTimer>
#include <QUrl>

#include <stdexcept>
#include <utility>
#include <vector>

namespace
{
constexpr quint32 identitySettingsTag = 0x504c5431;
}

template <>
void DataStreamReader::read(const PixLite::Settings& value)
{
  // Preserve the legacy binary layout. This reserved flag is always false.
  m_stream << value.host << value.port << false;
  insertDelimiter();
}
template <>
void DataStreamWriter::write(PixLite::Settings& value)
{
  bool wasSecure{};
  m_stream >> value.host >> value.port >> wasSecure;
  quint32 tag{};
  m_stream >> tag;
  if(tag == identitySettingsTag)
  {
    QString unusedIdentity;
    m_stream >> unusedIdentity;
    checkDelimiter();
  }
  else if(tag != 0xdeadbeef)
    throw std::runtime_error("Invalid PixLite connection settings version.");
  if(wasSecure)
  {
    value.host.clear();
    value.port = 80;
  }
}
template <>
void JSONReader::read(const PixLite::Settings& value)
{
  obj["Host"] = value.host;
  obj["Port"] = value.port;
}
template <>
void JSONWriter::write(PixLite::Settings& value)
{
  value.host = obj["Host"].toString();
  value.port = obj["Port"].toInt();
  // Require a new endpoint before an old encrypted connection can use HTTP.
  if(auto legacy = obj.tryGet("Secure");
     legacy && (!legacy->obj.IsBool() || legacy->toBool()))
  {
    value.host.clear();
    value.port = 80;
  }
}

namespace PixLite
{
namespace
{
class DiscoveryEnumerator final : public ::Device::DeviceEnumerator
{
  Discovery m_discovery{this};
  std::vector<std::pair<QString, ::Device::DeviceSettings>> m_devices;

public:
  DiscoveryEnumerator()
  {
    QTimer::singleShot(0, this, [this] {
      m_discovery.start([this](DiscoveryResult result) {
        const QPointer<DiscoveryEnumerator> alive{this};
        for(const auto& observation : result.devices)
        {
          const auto& device = observation.device;
          if(!device.connectable())
            continue;
          ::Device::DeviceSettings settings;
          settings.name = QStringLiteral("PixLite");
          settings.protocol = ProtocolFactory::static_concreteKey();
          settings.deviceSpecificSettings
              = QVariant::fromValue(Settings{device.address.toString(), 80});
          QString label = device.nickname.isEmpty()
                              ? device.product
                              : device.nickname + QStringLiteral(" - ") + device.product;
          label += QStringLiteral(" (%1)").arg(device.address.toString());
          if(result.limited || result.networkError)
            label += QStringLiteral(" [scan incomplete]");
          m_devices.emplace_back(label, settings);
          // Signal observers may close the dialog and destroy this enumerator.
          // Keep arguments on this stack rather than in its cached vector.
          deviceAdded(label, settings);
          if(!alive)
            return;
        }
        sort();
      });
    });
  }

  void enumerate(
      std::function<void(const QString&, const ::Device::DeviceSettings&)> callback)
      const override
  {
    const QPointer<const DiscoveryEnumerator> alive{this};
    for(const auto& entry : m_devices)
    {
      const auto copy = entry;
      callback(copy.first, copy.second);
      if(!alive)
        return;
    }
  }
};

class SettingsWidget final : public ::Device::ProtocolSettingsWidget
{
public:
  SettingsWidget()
  {
    auto* form = new QFormLayout{this};
    m_name = new State::AddressFragmentLineEdit{this};
    m_host = new QLineEdit{this};
    m_port = new QSpinBox{this};
    m_port->setRange(1, 65535);
    m_host->setPlaceholderText(QStringLiteral("192.168.0.100"));
    form->addRow(tr("Device name"), m_name);
    form->addRow(tr("IPv4 address"), m_host);
    form->addRow(tr("Port"), m_port);
    auto* hint = new QLabel{
        tr("Choose a controller on the same subnet or enter its IPv4 address. "
           "Use HTTP on a trusted network. After adding the device, right-click "
           "it and choose Connect to SHOWTime."),
        this};
    hint->setWordWrap(true);
    hint->setTextFormat(Qt::PlainText);
    form->addRow(hint);
    checkForChanges(m_name);
    checkForChanges(m_host);
    checkForChanges(m_port);
    m_name->setText(QStringLiteral("PixLite"));
    m_host->setText(QStringLiteral("127.0.0.1"));
    m_port->setValue(80);
  }

  ::Device::DeviceSettings getSettings() const override
  {
    ::Device::DeviceSettings settings;
    settings.name = m_name->text();
    settings.protocol = ProtocolFactory::static_concreteKey();
    settings.deviceSpecificSettings
        = QVariant::fromValue(Settings{m_host->text(), m_port->value()});
    return settings;
  }

  void setSettings(const ::Device::DeviceSettings& settings) override
  {
    const auto config = settings.deviceSpecificSettings.value<Settings>();
    m_name->setText(settings.name);
    m_host->setText(config.host);
    m_port->setValue(config.port);
  }

private:
  State::AddressFragmentLineEdit* m_name{};
  QLineEdit* m_host{};
  QSpinBox* m_port{};
};
}

QString ProtocolFactory::prettyName() const noexcept
{
  return QObject::tr("Advatek PixLite Mk3 (SHOWTime)");
}
QString ProtocolFactory::category() const noexcept
{
  return StandardCategories::lights;
}
::Device::DeviceEnumerators
ProtocolFactory::getEnumerators(const score::DocumentContext&) const
{
  return {{QStringLiteral("ADAR discovery"), new DiscoveryEnumerator}};
}
::Device::DeviceInterface* ProtocolFactory::makeDevice(
    const ::Device::DeviceSettings& settings, const Explorer::DeviceDocumentPlugin&,
    const score::DocumentContext&)
{
  return new Device{settings};
}

::Device::ProtocolSettingsWidget* ProtocolFactory::makeSettingsWidget()
{
  return new SettingsWidget;
}

const ::Device::DeviceSettings& ProtocolFactory::defaultSettings() const noexcept
{
  static const auto settings = [] {
    ::Device::DeviceSettings result;
    result.name = QStringLiteral("PixLite");
    result.protocol = ProtocolFactory::static_concreteKey();
    result.deviceSpecificSettings = QVariant::fromValue(Settings{});
    return result;
  }();
  return settings;
}

QVariant
ProtocolFactory::makeProtocolSpecificSettings(const VisitorVariant& visitor) const
{
  return makeProtocolSpecificSettings_T<Settings>(visitor);
}
void ProtocolFactory::serializeProtocolSpecificSettings(
    const QVariant& data, const VisitorVariant& visitor) const
{
  serializeProtocolSpecificSettings_T<Settings>(data, visitor);
}
bool ProtocolFactory::checkCompatibility(
    const ::Device::DeviceSettings&, const ::Device::DeviceSettings&) const noexcept
{
  return true;
}
}
