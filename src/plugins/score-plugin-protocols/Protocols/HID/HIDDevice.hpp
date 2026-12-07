#pragma once
#include <Device/Protocol/DeviceInterface.hpp>

#include <ossia/protocols/hid/hid_device.hpp>

#include <QTimer>

#include <score_plugin_protocols_export.h>

#include <verdigris>

namespace ossia::net
{
class hid_default_protocol;
}

namespace Protocols
{
struct HIDSpecificSettings;

//! What a device looks for: its path, or the same collection of the same
//! device when the path changed.
SCORE_PLUGIN_PROTOCOLS_EXPORT
ossia::net::hid_device_configuration hidConfiguration(const HIDSpecificSettings& s);

class HIDDevice final : public Device::OwningDeviceInterface
{
  W_OBJECT(HIDDevice)
public:
  HIDDevice(
      const Device::DeviceSettings& settings, const ossia::net::network_context_ptr& ctx);
  ~HIDDevice();

  bool reconnect() override;
  void disconnect() override;

  QString lastError() const { return m_lastError; }
  W_INVOKABLE(lastError)

  void unplugged() W_SIGNAL(unplugged);

private:
  void on_unplugged();
  void reportDefaultError();
  const ossia::net::network_context_ptr& m_ctx;
  QTimer m_replug;
  QTimer m_rescan;
  ossia::net::hid_default_protocol* m_default{};
  //! Why the device could not be opened the last time it was tried
  QString m_lastError;
};
}
