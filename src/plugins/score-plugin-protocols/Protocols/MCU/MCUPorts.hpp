#pragma once
#include <libremidi/port_information.hpp>

#if defined(LIBREMIDI_ALSA)
#include <libremidi/backends/linux/alsa.hpp>
#if LIBREMIDI_ALSA_HAS_RAMWIDI
#include <libremidi/backends/alsa_raw/helpers.hpp>
#endif
#endif

#include <vector>

namespace Protocols::MCUPorts
{
using Port = libremidi::port_information;

// A saved physical location distinguishes serial-less, identically named units.
// ALSA client/card numbers and sysfs card numbers can change on each boot.
inline bool differentHardware(const Port& a, const Port& b) noexcept
{
  if(!a.serial.empty() && !b.serial.empty())
    return a.serial != b.serial;
  return a.container.index() && b.container.index() && a.container != b.container;
}

// Unlike MIDI device maps, an ordered chain must not use a fuzzy best match:
// the closest port may be the next surface on the desk.
inline bool matches(const Port& saved, const Port& live)
{
  if(saved.api != live.api || saved.port == Port{}.port)
    return false;
  if(differentHardware(saved, live)
     || (!saved.serial.empty() && saved.serial != live.serial))
    return false;
  if(saved.container.index() && !live.container.index() && saved.serial.empty())
    return false;
  if(saved.api == libremidi::API::WINDOWS_MIDI_SERVICES && saved.device.index() != 0
     && saved.device != live.device)
    return false;
  // JACK opens the fully qualified port name, not the observer's client name.
  if(saved.api == libremidi::API::JACK_MIDI || saved.api == libremidi::API::WINDOWS_UWP)
    return !saved.port_name.empty() && saved.port_name == live.port_name;
#if defined(LIBREMIDI_ALSA) && LIBREMIDI_ALSA_HAS_RAMWIDI
  if(saved.api == libremidi::API::ALSA_RAW)
  {
    // RawMIDI card numbers may change. The device and subdevice numbers
    // identify distinct cables even when every subdevice has the same name.
    const auto from = libremidi::raw_from_port_handle(saved.port);
    const auto to = libremidi::raw_from_port_handle(live.port);
    if(from.dev != to.dev || from.port != to.port)
      return false;
    // Older VirMIDI setups used the Sequencer labels for the RawMIDI pair.
    if(live.device_name == "Virtual Raw MIDI" && live.port_name.empty())
    {
      const auto suffix = std::to_string(from.card) + "-" + std::to_string(from.dev);
      if(saved.device_name == "Virtual Raw MIDI " + suffix
         && saved.port_name == "VirMIDI " + suffix)
        return true;
    }
  }
#endif
  if(!saved.device_name.empty() && saved.device_name != live.device_name)
    return false;
  if(!saved.port_name.empty())
    return saved.port_name == live.port_name;
  if(!saved.display_name.empty())
    return saved.display_name == live.display_name;
  return !saved.device_name.empty();
}

inline bool sameEndpoint(const Port& a, const Port& b) noexcept
{
  if(a.api != b.api || a.port != b.port || differentHardware(a, b))
    return false;
  switch(a.api)
  {
    case libremidi::API::JACK_MIDI:
    case libremidi::API::WINDOWS_UWP:
      return a.port_name == b.port_name;
    case libremidi::API::WINDOWS_MIDI_SERVICES:
      if(a.device.index() && b.device.index())
        return a.device == b.device;
      return a.device_name == b.device_name && a.port_name == b.port_name;
    default:
      return true;
  }
}

// A renumbered port is usable only when both sides of the match are unique.
// In particular, do not claim a later row's exact match while resolving the first.
template <typename T, typename Listed>
int resolve(
    const std::vector<T>& saved, std::size_t row, const std::vector<T>& live,
    Listed listed)
{
  const auto& wanted = saved[row];
  int candidate = -1;
  int exact = -1;
  int candidates = 0;
  bool unclaimed = false;
  for(std::size_t i = 0; i < live.size(); ++i)
  {
    if(!matches(wanted, live[i]) || !listed(int(i)))
      continue;
    candidate = int(i);
    ++candidates;
    if(sameEndpoint(wanted, live[i]))
      exact = candidate;
    else
    {
      bool claimed = false;
      for(const auto& other : saved)
        if(sameEndpoint(other, live[i]) && matches(other, live[i]))
          claimed = true;
      unclaimed |= !claimed;
    }
  }
  if(candidate < 0 || (exact < 0 && candidates != 1))
    return -1;

  // {20,24} becoming {24,28} is not evidence that 24 stayed put. With no
  // distinguishing identity, do not move either unit to another bank.
  const int result = exact >= 0 ? exact : candidate;
  for(std::size_t i = 0; i < saved.size(); ++i)
  {
    if(i == row || !matches(saved[i], live[result]))
      continue;
    if(exact < 0 || unclaimed || sameEndpoint(saved[i], live[result]))
      return -1;
  }
  return result;
}
}
