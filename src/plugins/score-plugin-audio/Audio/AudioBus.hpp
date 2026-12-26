#pragma once
#include <ossia/detail/any_map.hpp>
#include <ossia/detail/pod_vector.hpp>

#include <score_plugin_audio_export.h>

#include <string_view>

namespace Device
{
struct AddressSettings;
}
namespace State
{
struct Address;
}
namespace Audio
{
//! The metronome and the count-in click on this bus. The device creates it on
//! the first two outputs of the card when it connects, if it is missing.
inline constexpr std::string_view cueBus = "/out/cue";
SCORE_PLUGIN_AUDIO_EXPORT
bool isCue(const State::Address& addr);

//! Sound cards have up to 1024 channels.
inline constexpr int max_bus_channels = 1024;

//! In a mapping, a channel that goes to none of the card's.
inline constexpr int unrouted = -1;

//! A bus of the audio device, as the attributes of its node describe it: its
//! channels, the card inputs each starts from and the card outputs each is sent
//! to. A mapping is empty when no channel of it is routed.
struct BusSettings
{
  int channels{2};
  ossia::int_vector inputs;
  ossia::int_vector outputs;

  //! The channels that are added are not routed.
  void setChannels(int n)
  {
    channels = n;
    inputs.resize(n, unrouted);
    outputs.resize(n, unrouted);
  }

  bool operator==(const BusSettings&) const noexcept = default;
};

//! Reads the kinds that the ports of earlier versions were saved as too:
//! "in" and "out" ports mapped onto channels of the sound card, and "virtual".
SCORE_PLUGIN_AUDIO_TEST_EXPORT
BusSettings readBus(const ossia::extended_attributes& attrs);

//! Written as one of those kinds: a bus that takes card inputs is an "in" port,
//! whose card outputs, if any, are in "audio-out-mapping". Not for score 3.9.1
//! and older, which use a channel without a route as an index into the buffers
//! of the card.
SCORE_PLUGIN_AUDIO_TEST_EXPORT
void writeBus(ossia::extended_attributes& attrs, const BusSettings& bus);

//! Whether the attributes are those of a bus, and not of a channel of the card.
SCORE_PLUGIN_AUDIO_EXPORT
bool isBus(const ossia::extended_attributes& attrs);

//! What the explorer keeps of a bus, next to its name: its channels and routes,
//! and a gain, which is what its value is.
SCORE_PLUGIN_AUDIO_EXPORT
void describeBus(Device::AddressSettings& settings, const BusSettings& bus);
}
