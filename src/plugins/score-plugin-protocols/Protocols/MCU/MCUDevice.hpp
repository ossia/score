#pragma once
#include <Device/Protocol/DeviceInterface.hpp>

#include <memory>

namespace ossia::net
{
class protocol_base;
}

namespace Explorer
{
class DeviceDocumentPlugin;
}

namespace Protocols
{
struct MCUSpecificSettings;

/**
 * The MIDI Controller device. Two unrelated things behind one protocol, chosen
 * by MCUSpecificSettings::mode: a Mackie Control surface mapped onto score's
 * remote control interface, or the devices a `.midimap.json` description names,
 * whose controls become the device's tree.
 */
class MCUDevice final : public Device::OwningDeviceInterface
{
public:
  MCUDevice(
      const Device::DeviceSettings& settings,
      const Explorer::DeviceDocumentPlugin& plugin, const score::DocumentContext& doc);
  ~MCUDevice();

  bool reconnect() override;
  void disconnect() override;

  static void appendPeerClaims(
      MCUSpecificSettings&, const Explorer::DeviceDocumentPlugin&,
      const QString& except);

private:
  //! Null when the settings describe nothing openable.
  std::unique_ptr<ossia::net::protocol_base>
  makeMCUProtocol(const MCUSpecificSettings& set);

  std::unique_ptr<ossia::net::protocol_base>
  makeMidiDeviceMapProtocol(const MCUSpecificSettings& set);

  // Online rows use the endpoints actually opened; offline rows keep their reservation.
  std::unique_ptr<MCUSpecificSettings> m_assignments;
  const Explorer::DeviceDocumentPlugin& m_plugin;
  const score::DocumentContext& m_doc;
};
}
