#pragma once
#include <score/plugins/UuidKey.hpp>
#include <score/serialization/DataStreamFwd.hpp>
#include <score/tools/Metadata.hpp>

#include <ossia/detail/flat_map.hpp>
#include <ossia/detail/small_vector.hpp>
#include <ossia/detail/variant.hpp>

#include <QByteArray>
#include <QString>
#include <QVariant>

#include <score_lib_device_export.h>

#include <verdigris>
namespace Device
{
class ProtocolFactory;
struct DeviceSettings
{
  UuidKey<Device::ProtocolFactory> protocol;
  QString name;
  QVariant deviceSpecificSettings;
};

//! The settings of a device whose protocol is not in this build (an add-on
//! that is not installed), as the document had them: they are saved again as
//! they were. `json` is the device's object of a .score file, `binary` the
//! protocol's own part of the binary format: when it is all there is, a .score
//! file keeps it too.
struct UnknownProtocolSettings
{
  QByteArray json;
  QByteArray binary;

  bool operator==(const UnknownProtocolSettings&) const noexcept = default;
};

inline bool operator==(const DeviceSettings& lhs, const DeviceSettings& rhs) noexcept
{
  return lhs.protocol == rhs.protocol && lhs.name == rhs.name
         && lhs.deviceSpecificSettings == rhs.deviceSpecificSettings;
}

struct UDPPortDeviceResource
{
  int port{};
};
struct TCPPortDeviceResource
{
  int port{};
};
struct HardwarePortDeviceResource
{
  QString hardware;
};

using DeviceResource = ossia::variant<
    UDPPortDeviceResource, TCPPortDeviceResource, HardwarePortDeviceResource>;
using DeviceResources = ossia::small_vector<DeviceResource, 2>;
using DeviceResourceMap = ossia::flat_map<QString, DeviceResources>;
}

// See note in AddressSettings.hpp for Address / Device
JSON_METADATA(Device::DeviceSettings, "Device")
SCORE_SERIALIZE_DATASTREAM_DECLARE(SCORE_LIB_DEVICE_EXPORT, Device::DeviceSettings);

Q_DECLARE_METATYPE(Device::DeviceSettings)
Q_DECLARE_METATYPE(Device::UnknownProtocolSettings)
W_REGISTER_ARGTYPE(Device::DeviceSettings)
