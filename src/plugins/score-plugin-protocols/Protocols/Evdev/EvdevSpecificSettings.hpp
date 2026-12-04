#pragma once
#include <ossia/detail/config.hpp>
#if defined(OSSIA_PROTOCOL_EVDEV)
#include <score/tools/std/StringHash.hpp>

#include <ossia/detail/variant.hpp>

#include <QString>

#include <utility>
#include <vector>
#include <verdigris>

namespace Protocols
{
struct EvdevSpecificSettings
{
  QString name;
  QString handler;
  QString bus, vendor, product, version;
};
}

namespace Protocols
{
//! The input devices of the system, as /proc/bus/input/devices lists them
std::vector<EvdevSpecificSettings> evdevDevices();

//! The handler (eventN) a saved device has now. The numbers are given out
//! again at every boot and whenever something is plugged: the one that was
//! saved is only kept when it still names the same device.
QString currentEvdevHandler(const EvdevSpecificSettings& saved);
}

Q_DECLARE_METATYPE(Protocols::EvdevSpecificSettings)
W_REGISTER_ARGTYPE(Protocols::EvdevSpecificSettings)
#endif
