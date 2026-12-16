#include "HIDDevice.hpp"

#include "HIDSpecificSettings.hpp"

#include <ossia/network/generic/generic_device.hpp>
#include <ossia/protocols/hid/hid_default_protocol.hpp>
#include <ossia/protocols/hid/hid_protocol.hpp>

#include <QDebug>

#include <Protocols/DeviceNodeAccess.hpp>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Protocols::HIDDevice)

namespace Protocols
{
ossia::net::hid_device_configuration hidConfiguration(const HIDSpecificSettings& s)
{
  return {
      .path = s.path.toStdString(),
      .serial = s.serial.toStdString(),
      .vendor_id = uint16_t(s.vendorId),
      .product_id = uint16_t(s.productId),
      .interface_number = s.interfaceNumber,
      .usage_page = uint16_t(s.usagePage),
      .usage = uint16_t(s.usage)};
}

HIDDevice::HIDDevice(
    const Device::DeviceSettings& settings, const ossia::net::network_context_ptr& ctx)
    : OwningDeviceInterface{settings}
    , m_ctx{ctx}
{
  m_capas.canRefreshTree = true;
  m_capas.canAddNode = false;
  m_capas.canRemoveNode = false;
  m_capas.canRenameNode = false;
  m_capas.canSetProperties = false;
  m_capas.canSerialize = false;

  connect(this, &HIDDevice::unplugged, this, &HIDDevice::on_unplugged, Qt::QueuedConnection);

  m_rescan.setInterval(1000);
  connect(&m_rescan, &QTimer::timeout, this, [this] {
    if(m_default)
    {
      m_default->rescan();
      reportDefaultError();
    }
  });

  m_replug.setInterval(1000);
  connect(&m_replug, &QTimer::timeout, this, [this] {
    auto set = this->settings().deviceSpecificSettings.value<HIDSpecificSettings>();
    if(ossia::net::hid_find_device(hidConfiguration(set)))
    {
      m_replug.stop();
      if(reconnect())
        namespaceUpdated();
    }
  });
}

HIDDevice::~HIDDevice() { }

bool HIDDevice::reconnect()
{
  disconnect();

  auto set = settings().deviceSpecificSettings.value<HIDSpecificSettings>();
  if(set.defaultDevice != HIDDefault::None)
  {
    auto proto = std::make_unique<ossia::net::hid_default_protocol>(
        m_ctx, set.defaultDevice == HIDDefault::Keyboard
                   ? ossia::net::hid_default_kind::keyboard
                   : ossia::net::hid_default_kind::mouse);
    m_default = proto.get();
    m_default->rescan();
    m_dev = std::make_unique<ossia::net::generic_device>(
        std::move(proto), settings().name.toStdString());
    deviceChanged(nullptr, m_dev.get());
    reportDefaultError();
    m_rescan.start();
    return connected();
  }

  try
  {
    auto proto = std::make_unique<ossia::net::hid_protocol>(m_ctx, hidConfiguration(set));
    proto->on_connection_closed.connect<&HIDDevice::unplugged>(*this);
    m_dev = std::make_unique<ossia::net::generic_device>(
        std::move(proto), settings().name.toStdString());
    deviceChanged(nullptr, m_dev.get());
    m_lastError.clear();
  }
  catch(const std::exception& e)
  {
    // Said once: the device is looked for again every second
    QString why = QString::fromUtf8(e.what());
    if(const auto info = ossia::net::hid_find_device(hidConfiguration(set)))
      if(const auto access = Protocols::deviceNodeAccessProblem(
             QString::fromStdString(info->path), true);
         !access.isEmpty())
        why = access;
    if(why != m_lastError)
    {
      qWarning().noquote() << "HID: cannot open" << settings().name << "-" << why;
      m_lastError = why;
    }
    m_replug.start();
  }

  return connected();
}

void HIDDevice::disconnect()
{
  m_rescan.stop();
  if(m_dev)
  {
    auto& proto = m_dev->get_protocol();
    proto.stop();
    proto.on_connection_closed.disconnect<&HIDDevice::unplugged>(*this);
  }
  m_default = nullptr;
  OwningDeviceInterface::disconnect();
}

void HIDDevice::reportDefaultError()
{
  if(!m_default || m_default->source_count() > 0 || m_default->last_error().empty())
  {
    m_lastError.clear();
    return;
  }

  QString why = QString::fromStdString(m_default->last_error());
  if(const auto access = Protocols::deviceNodeAccessProblem(
         QString::fromStdString(m_default->last_error_path()), true);
     !access.isEmpty())
    why = access;
  if(why != m_lastError)
  {
    qWarning().noquote() << "HID: cannot open" << settings().name << "-" << why;
    m_lastError = why;
  }
}

void HIDDevice::on_unplugged()
{
  if(m_dev && m_dev->get_protocol().connected())
    return;
  disconnect();
  m_replug.start();
}
}
