#pragma once
#include <Device/Protocol/DeviceInterface.hpp>

namespace Explorer
{
/**
 * @brief In the place of a device that could not be made.
 *
 * Its protocol is not in this build, or refused the settings. The document
 * keeps the settings and the nodes: never connected, it only holds the name.
 */
class MissingDevice final : public Device::DeviceInterface
{
public:
  explicit MissingDevice(Device::DeviceSettings s)
      : Device::DeviceInterface{std::move(s)}
  {
    m_capas.canAddNode = false;
    m_capas.canRemoveNode = false;
    m_capas.canRenameNode = false;
    m_capas.canSetProperties = false;
    m_capas.canDisconnect = false;
    m_capas.canRefreshValue = false;
    m_capas.canListen = false;
    m_capas.hasCallbacks = false;
    m_capas.nodeKinds = Device::NodeKind::None;
  }

  bool reconnect() override { return false; }
  ossia::net::device_base* getDevice() const override { return nullptr; }
};
}
