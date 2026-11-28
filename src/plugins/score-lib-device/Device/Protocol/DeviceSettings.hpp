#pragma once
#include <score/plugins/UuidKey.hpp>
#include <score/serialization/DataStreamFwd.hpp>
#include <score/tools/Metadata.hpp>

#include <ossia/detail/flat_map.hpp>
#include <ossia/detail/small_vector.hpp>
#include <ossia/detail/variant.hpp>

#include <QMap>
#include <QString>
#include <QVariant>

#include <score_lib_device_export.h>

#include <verdigris>

#include <vector>
namespace Device
{
class ProtocolFactory;

//! A sync protocol the device takes part in: MTC, LTC, Art-Net timecode...
struct SyncEndpointSettings
{
  //! The endpoint factory's name for it, e.g. "mtc"
  QString kind;
  bool receive{};
  bool send{};
  //! The endpoint's own settings, as text
  QMap<QString, QString> options;

  bool operator==(const SyncEndpointSettings&) const noexcept = default;
};

//! Which ways a device, as it is set, can carry sync
struct SyncDirections
{
  bool receive{true};
  bool send{true};
};

struct DeviceSettings
{
  UuidKey<Device::ProtocolFactory> protocol;
  QString name;
  QVariant deviceSpecificSettings;
  std::vector<SyncEndpointSettings> sync;
};

inline bool operator==(const DeviceSettings& lhs, const DeviceSettings& rhs) noexcept
{
  return lhs.protocol == rhs.protocol && lhs.name == rhs.name
         && lhs.deviceSpecificSettings == rhs.deviceSpecificSettings
         && lhs.sync == rhs.sync;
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
W_REGISTER_ARGTYPE(Device::DeviceSettings)
