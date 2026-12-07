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
namespace
{
QString hidDeviceName(const ossia::net::hid_device_info& d, int level)
{
  const auto path = QString::fromStdString(d.path);
  if(d.product.empty() && d.vendor_id == 0 && d.product_id == 0)
    return QStringLiteral("HID (%1)").arg(path);

  const QString product = d.product.empty() ? QStringLiteral("%1:%2")
                                                  .arg(d.vendor_id, 4, 16, QChar('0'))
                                                  .arg(d.product_id, 4, 16, QChar('0'))
                                            : QString::fromStdString(d.product);
  const auto serial = QString::fromStdString(d.serial);
  const QString plain
      = serial.isEmpty() ? product : QStringLiteral("%1 (%2)").arg(product, serial);
  switch(level)
  {
    case 0:
      return plain;
    case 1: {
      const auto kind = QString::fromStdString(d.kind());
      if(kind.isEmpty())
        return plain;
      return serial.isEmpty() ? QStringLiteral("%1 (%2)").arg(product, kind)
                              : QStringLiteral("%1 (%2, %3)").arg(product, kind, serial);
    }
    case 2:
      return QStringLiteral("%1 [usage %2:%3]")
          .arg(plain)
          .arg(d.usage_page, 4, 16, QChar('0'))
          .arg(d.usage, 4, 16, QChar('0'));
    default:
      return QStringLiteral("%1 (%2)").arg(plain, path);
  }
}
}

QStringList hidDeviceNames(std::span<const ossia::net::hid_device_info> devices)
{
  const auto n = devices.size();
  std::vector<int> level(n);
  QStringList names;
  for(const auto& d : devices)
    names.push_back(hidDeviceName(d, 0));

  for(bool again = true; again;)
  {
    again = false;
    std::vector<bool> duplicate(n);
    for(std::size_t i = 0; i < n; i++)
      for(std::size_t j = i + 1; j < n; j++)
        if(names[i] == names[j])
          duplicate[i] = duplicate[j] = true;

    for(std::size_t i = 0; i < n; i++)
    {
      if(!duplicate[i] || level[i] >= 3)
        continue;
      const auto previous = names[i];
      do
        names[i] = hidDeviceName(devices[i], ++level[i]);
      while(level[i] < 3 && names[i] == previous);
      again = true;
    }
  }
  return names;
}

Device::DeviceSettings
hidDeviceSettings(const ossia::net::hid_device_info& info, const QString& name)
{
  Device::DeviceSettings s;
  s.name = QString{name}.replace(QStringLiteral(", "), " ");
  ossia::net::sanitize_device_name(s.name);
  s.protocol = HIDProtocolFactory::static_concreteKey();

  HIDSpecificSettings specif;
  specif.path = QString::fromStdString(info.path);
  specif.serial = QString::fromStdString(info.serial);
  specif.product = QString::fromStdString(info.product);
  specif.vendorId = info.vendor_id;
  specif.productId = info.product_id;
  specif.interfaceNumber = info.interface_number;
  specif.usagePage = info.usage_page;
  specif.usage = info.usage;
  s.deviceSpecificSettings = QVariant::fromValue(specif);
  return s;
}

QString hidDefaultLabel(HIDDefault d)
{
  switch(d)
  {
    case HIDDefault::Keyboard:
      return QObject::tr("Default Keyboard");
    case HIDDefault::Mouse:
      return QObject::tr("Default Mouse");
    case HIDDefault::None:
      break;
  }
  return {};
}

Device::DeviceSettings hidDefaultSettings(HIDDefault d)
{
  Device::DeviceSettings s;
  s.name = d == HIDDefault::Keyboard ? QStringLiteral("Keyboard") : QStringLiteral("Mouse");
  s.protocol = HIDProtocolFactory::static_concreteKey();

  HIDSpecificSettings specif;
  specif.defaultDevice = d;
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

HIDDefault hidCategoryDefault(HIDCategory c)
{
  switch(c)
  {
    case HIDCategory::Keyboards:
      return HIDDefault::Keyboard;
    case HIDCategory::Pointers:
      return HIDDefault::Mouse;
    default:
      return HIDDefault::None;
  }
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

  QStringList pinned() const override
  {
    if(const auto d = hidCategoryDefault(m_category); d != HIDDefault::None)
      return {hidDefaultLabel(d)};
    return {};
  }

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
    const auto deviceNames = hidDeviceNames(devices);
    std::vector<ossia::net::hid_device_info> listed;
    QStringList names;
    for(std::size_t i = 0; i < devices.size(); i++)
    {
      if(hidCategory(devices[i]) != m_category)
        continue;
      listed.push_back(devices[i]);
      names.push_back(deviceNames[i]);
    }

    device_list res;
    if(const auto d = hidCategoryDefault(m_category); d != HIDDefault::None)
      res.emplace_back(hidDefaultLabel(d), hidDefaultSettings(d));
    const auto labels = hidDeviceNames(listed);
    for(std::size_t i = 0; i < listed.size(); i++)
      res.emplace_back(labels[i], hidDeviceSettings(listed[i], names[i]));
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
  if(a_.defaultDevice != b_.defaultDevice)
    return true;
  return a_.defaultDevice == HIDDefault::None && a_.path != b_.path;
}
}
