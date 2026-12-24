#pragma once
#include <State/Address.hpp>

#include <Device/Address/AddressSettings.hpp>

#include <Audio/AudioBus.hpp>
#include <Audio/PortGain.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/command/Command.hpp>
#include <score/model/path/Path.hpp>

#include <score_plugin_audio_export.h>

#include <utility>
#include <vector>

namespace Process
{
class Port;
}

namespace Audio
{
class SCORE_PLUGIN_AUDIO_EXPORT ChangeRouting final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(
      Audio::CommandFactoryName(), ChangeRouting, "Change the audio routing")
};

//! Renames or routes a bus, found by its address: its row in the explorer
//! depends on the channels of the sound card.
class SCORE_PLUGIN_AUDIO_EXPORT UpdateBus final : public score::Command
{
  SCORE_COMMAND_DECL(Audio::CommandFactoryName(), UpdateBus, "Update a bus")
public:
  UpdateBus(
      const score::DocumentContext& ctx, State::Address address,
      Device::AddressSettings before, Device::AddressSettings after);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  void apply(
      const score::DocumentContext& ctx, const QString& current,
      const Device::AddressSettings& settings) const;

  State::Address m_address;
  Device::AddressSettings m_before, m_after;
  //! Those a rename has to follow.
  std::vector<Path<Process::Port>> m_ports;
};

struct Bus
{
  State::Address address;
  BusSettings settings;
};

//! The buses of the audio device of a document, the cue bus first.
SCORE_PLUGIN_AUDIO_EXPORT
std::vector<Bus> buses(const score::DocumentContext& ctx);

//! The inputs and outputs a bus can be routed to: those of the sound card, or
//! those the settings ask for when it has fewer.
SCORE_PLUGIN_AUDIO_EXPORT
std::pair<int, int> routableChannels();

//! The inputs and outputs of the sound card that the engine has open, or will
//! open when it is stopped.
SCORE_PLUGIN_AUDIO_EXPORT
std::pair<int, int> openChannels();

//! Each of these is one undo step.
SCORE_PLUGIN_AUDIO_TEST_EXPORT
void changeBus(
    const score::DocumentContext& ctx, const State::Address& address,
    const BusSettings& settings);
SCORE_PLUGIN_AUDIO_TEST_EXPORT
void renameBus(
    const score::DocumentContext& ctx, const State::Address& address,
    const QString& name);
SCORE_PLUGIN_AUDIO_EXPORT
void removeBus(const score::DocumentContext& ctx, const State::Address& address);

//! Adds a bus of two channels, routed nowhere. Its address is empty when there
//! is no audio device.
SCORE_PLUGIN_AUDIO_EXPORT
State::Address addBus(const score::DocumentContext& ctx);

enum class RoutingFocus
{
  Bus,
  BusName
};

//! Shows the routing window, on a bus if one is given.
SCORE_PLUGIN_AUDIO_EXPORT
void showAudioRouting(
    const score::DocumentContext& ctx, const State::Address& bus = {},
    RoutingFocus focus = RoutingFocus::Bus);
}
