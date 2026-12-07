#pragma once
#include <Device/Protocol/DeviceInterface.hpp>

#include <QTimer>

#include <verdigris>

namespace Protocols
{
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
  const ossia::net::network_context_ptr& m_ctx;
  QTimer m_replug;
  //! Why the device could not be opened the last time it was tried
  QString m_lastError;
};
}
