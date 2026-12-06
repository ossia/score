#include "HIDProtocolFactory.hpp"

#include "HIDDevice.hpp"
#include "HIDProtocolSettingsWidget.hpp"
#include "HIDSpecificSettings.hpp"

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/protocols/hid/hid_device.hpp>

#include <ossia-qt/name_utils.hpp>

#include <QObject>
#include <QTimer>
#include <QUrl>

#include <memory>

namespace Protocols
{
Device::DeviceSettings hidDeviceSettings(const ossia::net::hid_device_info& info)
{
  Device::DeviceSettings s;
  s.name = QString::fromStdString(info.display_name()).replace(QStringLiteral(", "), " ");
  ossia::net::sanitize_device_name(s.name);
  s.protocol = HIDProtocolFactory::static_concreteKey();

  HIDSpecificSettings specif;
  specif.path = QString::fromStdString(info.path);
  specif.serial = QString::fromStdString(info.serial);
  specif.product = QString::fromStdString(info.product);
  specif.vendorId = info.vendor_id;
  specif.productId = info.product_id;
  specif.interfaceNumber = info.interface_number;
  s.deviceSpecificSettings = QVariant::fromValue(specif);
  return s;
}

namespace
{
enum class HIDCategory
{
  Keyboards,
  Pointers,
  GameControllers,
  ConsumerControls,
  Digitizers,
  Lighting,
  VendorSpecific,
  Other
};

constexpr HIDCategory hidCategories[]{
    HIDCategory::Keyboards,        HIDCategory::Pointers,
    HIDCategory::GameControllers,  HIDCategory::ConsumerControls,
    HIDCategory::Digitizers,       HIDCategory::Lighting,
    HIDCategory::VendorSpecific,   HIDCategory::Other};

QString hidCategoryName(HIDCategory c)
{
  switch(c)
  {
    case HIDCategory::Keyboards:
      return QObject::tr("Keyboards");
    case HIDCategory::Pointers:
      return QObject::tr("Mice and pointers");
    case HIDCategory::GameControllers:
      return QObject::tr("Game controllers");
    case HIDCategory::ConsumerControls:
      return QObject::tr("Consumer controls");
    case HIDCategory::Digitizers:
      return QObject::tr("Pens and touch");
    case HIDCategory::Lighting:
      return QObject::tr("Lighting");
    case HIDCategory::VendorSpecific:
      return QObject::tr("Vendor-specific");
    case HIDCategory::Other:
      break;
  }
  return QObject::tr("Other");
}

HIDCategory hidCategory(const ossia::net::hid_device_info& d)
{
  if(d.usage_page >= 0xFF00)
    return HIDCategory::VendorSpecific;

  switch(d.usage_page)
  {
    case 0x01:
      switch(d.usage)
      {
        case 0x01:
        case 0x02:
          return HIDCategory::Pointers;
        case 0x04:
        case 0x05:
        case 0x08:
          return HIDCategory::GameControllers;
        case 0x06:
        case 0x07:
          return HIDCategory::Keyboards;
      }
      break;
    case 0x02:
    case 0x05:
      return HIDCategory::GameControllers;
    case 0x0C:
      return HIDCategory::ConsumerControls;
    case 0x0D:
      return HIDCategory::Digitizers;
    case 0x59:
      return HIDCategory::Lighting;
  }
  return HIDCategory::Other;
}

QString hidBrowserLabel(const ossia::net::hid_device_info& d, HIDCategory c)
{
  if(c == HIDCategory::Other)
    return QString::fromStdString(d.display_name());

  if(d.product.empty() && d.vendor_id == 0 && d.product_id == 0)
    return QStringLiteral("HID (%1)").arg(QString::fromStdString(d.path));

  QString name = d.product.empty() ? QStringLiteral("%1:%2")
                                         .arg(d.vendor_id, 4, 16, QChar('0'))
                                         .arg(d.product_id, 4, 16, QChar('0'))
                                   : QString::fromStdString(d.product);
  if(!d.serial.empty())
    name += QStringLiteral(" (%1)").arg(QString::fromStdString(d.serial));
  return name;
}

class HIDEnumerator;
class HIDScanner
{
public:
  HIDScanner()
      : m_devices{ossia::net::hid_enumerate()}
  {
    m_timer.setInterval(1000);
    QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this] { poll(); });
    m_timer.start();
  }

  const std::vector<ossia::net::hid_device_info>& devices() const noexcept
  {
    return m_devices;
  }

  std::vector<HIDEnumerator*> listeners;

private:
  void poll();

  QTimer m_timer;
  uint32_t m_changeCount{};
  std::vector<ossia::net::hid_device_info> m_devices;
};

class HIDEnumerator final : public Device::DeviceEnumerator
{
public:
  HIDEnumerator(std::shared_ptr<HIDScanner> scanner, HIDCategory category)
      : m_scanner{std::move(scanner)}
      , m_category{category}
  {
    m_scanner->listeners.push_back(this);
  }

  ~HIDEnumerator() override { ossia::remove_erase(m_scanner->listeners, this); }

  void enumerate(std::function<void(const QString&, const Device::DeviceSettings&)> f)
      const override
  {
    m_current = scan(m_scanner->devices());
    for(auto& [name, set] : m_current)
      f(name, set);
  }

  void update(const std::vector<ossia::net::hid_device_info>& devices)
  {
    auto next = scan(devices);
    auto has = [](const device_list& l, const QString& n) {
      return ossia::any_of(l, [&n](const auto& p) { return p.first == n; });
    };

    for(auto& [name, set] : m_current)
      if(!has(next, name))
        deviceRemoved(name);

    bool added = false;
    for(auto& [name, set] : next)
    {
      if(!has(m_current, name))
      {
        deviceAdded(name, set);
        added = true;
      }
    }

    m_current = std::move(next);
    if(added)
      sort();
  }

private:
  using device_list = std::vector<std::pair<QString, Device::DeviceSettings>>;

  device_list scan(const std::vector<ossia::net::hid_device_info>& devices) const
  {
    device_list res;
    for(const auto& d : devices)
    {
      if(hidCategory(d) != m_category)
        continue;

      const auto taken = [&res](const QString& name) {
        return ossia::any_of(res, [&name](const auto& p) { return p.first == name; });
      };
      auto name = hidBrowserLabel(d, m_category);
      if(taken(name))
      {
        const auto with_usage = QStringLiteral("%1 [usage %2:%3]")
                                    .arg(name)
                                    .arg(d.usage_page, 4, 16, QChar('0'))
                                    .arg(d.usage, 4, 16, QChar('0'));
        name = taken(with_usage)
                   ? QStringLiteral("%1 (%2)").arg(name, QString::fromStdString(d.path))
                   : with_usage;
      }
      res.emplace_back(std::move(name), hidDeviceSettings(d));
    }
    return res;
  }

  std::shared_ptr<HIDScanner> m_scanner;
  HIDCategory m_category{};
  mutable device_list m_current;
};

void HIDScanner::poll()
{
  if(const auto count = ossia::net::hid_device_change_count(); count == m_changeCount)
    return;
  else
    m_changeCount = count;

  m_devices = ossia::net::hid_enumerate();
  for(auto* e : listeners)
    e->update(m_devices);
}
}

QString HIDProtocolFactory::prettyName() const noexcept
{
  return QObject::tr("HID");
}

QString HIDProtocolFactory::category() const noexcept
{
  return StandardCategories::hardware;
}

QUrl HIDProtocolFactory::manual() const noexcept
{
  return QUrl("https://ossia.io/score-docs/devices/hid-device.html");
}

Device::DeviceEnumerators
HIDProtocolFactory::getEnumerators(const score::DocumentContext& ctx) const
{
  auto scanner = std::make_shared<HIDScanner>();
  Device::DeviceEnumerators res;
  for(auto c : hidCategories)
    res.emplace_back(hidCategoryName(c), new HIDEnumerator{scanner, c});
  return res;
}

Device::DeviceInterface* HIDProtocolFactory::makeDevice(
    const Device::DeviceSettings& settings, const Explorer::DeviceDocumentPlugin& plugin,
    const score::DocumentContext& ctx)
{
  return new HIDDevice{settings, plugin.networkContext()};
}

const Device::DeviceSettings& HIDProtocolFactory::defaultSettings() const noexcept
{
  static const Device::DeviceSettings settings = [&]() {
    Device::DeviceSettings s;
    s.protocol = concreteKey();
    s.name = "HID";
    s.deviceSpecificSettings = QVariant::fromValue(HIDSpecificSettings{});
    return s;
  }();
  return settings;
}

Device::ProtocolSettingsWidget* HIDProtocolFactory::makeSettingsWidget()
{
  return new HIDProtocolSettingsWidget;
}

QVariant
HIDProtocolFactory::makeProtocolSpecificSettings(const VisitorVariant& visitor) const
{
  return makeProtocolSpecificSettings_T<HIDSpecificSettings>(visitor);
}

void HIDProtocolFactory::serializeProtocolSpecificSettings(
    const QVariant& data, const VisitorVariant& visitor) const
{
  serializeProtocolSpecificSettings_T<HIDSpecificSettings>(data, visitor);
}

bool HIDProtocolFactory::checkCompatibility(
    const Device::DeviceSettings& a, const Device::DeviceSettings& b) const noexcept
{
  if(a.protocol != b.protocol)
    return true;
  auto a_ = a.deviceSpecificSettings.value<HIDSpecificSettings>();
  auto b_ = b.deviceSpecificSettings.value<HIDSpecificSettings>();
  return a_.path != b_.path;
}
}
