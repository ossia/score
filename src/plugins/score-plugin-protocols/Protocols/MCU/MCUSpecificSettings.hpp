#pragma once
#include "MCUPorts.hpp"

#include <QString>
#include <QVariant>

#include <libremidi/api.hpp>
#include <libremidi/observer_configuration.hpp>

#include <vector>
#include <verdigris>

namespace Protocols
{
struct MCUSpecificSettings
{
  static const MCUSpecificSettings* from(const QVariant&) noexcept;

  // In MCU mode each index is one input/output pair, from left to right.
  // Each pair carries its own backend. api is the legacy single-port default.
  std::vector<libremidi::input_port> input_handle;
  std::vector<libremidi::output_port> output_handle;
  libremidi::API api{};

  libremidi::API surfaceApi(std::size_t i) const noexcept
  {
    const auto backend = input_handle[i].api;
    return backend == libremidi::API::UNSPECIFIED ? api : backend;
  }

  // Append peer claims only to a lookup snapshot, never the serialized chain
  // or the list used for bank width. Inputs and outputs are resolved separately.
  void includeClaims(const MCUSpecificSettings& peer)
  {
    if(peer.mode != MCU)
      return;
    input_handle.insert(
        input_handle.end(), peer.input_handle.begin(), peer.input_handle.end());
    output_handle.insert(
        output_handle.end(), peer.output_handle.begin(), peer.output_handle.end());
  }

  bool
  claims(const libremidi::input_port& input, const libremidi::output_port& output) const
  {
    auto claimed = [](const auto& ports, const auto& wanted) {
      for(const auto& p : ports)
        if(MCUPorts::sameEndpoint(p, wanted) && MCUPorts::matches(p, wanted))
          return true;
      return false;
    };
    return mode == MCU
           && (claimed(input_handle, input) || claimed(output_handle, output));
  }

  struct SurfaceIssue
  {
    enum Kind
    {
      None,
      NoPorts,
      NoInput,
      NoOutput,
      WrongBackend,
      DuplicateInput,
      DuplicateOutput
    };
    Kind kind{};
    std::size_t other{};
  };

  SurfaceIssue surfaceIssue(std::size_t i) const noexcept
  {
    const auto none = libremidi::port_information{}.port;
    const auto& in = input_handle[i];
    const auto& out = output_handle[i];
    if(in.port == none)
      return {out.port == none ? SurfaceIssue::NoPorts : SurfaceIssue::NoInput};
    if(out.port == none)
      return {SurfaceIssue::NoOutput};
    if(out.api != libremidi::API::UNSPECIFIED && out.api != surfaceApi(i))
      return {SurfaceIssue::WrongBackend};
    for(std::size_t j = 0; j < i; ++j)
    {
      if(surfaceApi(j) != surfaceApi(i))
        continue;
      if(MCUPorts::sameEndpoint(input_handle[j], in))
        return {SurfaceIssue::DuplicateInput, j};
      if(MCUPorts::sameEndpoint(output_handle[j], out))
        return {SurfaceIssue::DuplicateOutput, j};
    }
    return {};
  }

  bool validChain() const noexcept
  {
    if(input_handle.empty() || input_handle.size() != output_handle.size())
      return false;
    for(std::size_t i = 0; i < input_handle.size(); ++i)
      if(surfaceIssue(i).kind != SurfaceIssue::None)
        return false;
    return true;
  }

  enum Mode
  {
    //! Mapped onto score's remote control interface; no node tree of its own.
    MCU,

    //! A tree built from a `.midimap.json` description: a controller's knobs
    //! and pads, or an instrument's parameters.
    //! @see Protocols/MIDIDevices/MidiDeviceProtocol.hpp
    MidiDeviceMap
  } mode{MidiDeviceMap};

  /**
   * One device on the port, and the channel it is set to.
   *
   * The map is named as `<source>/<file>.midimap.json` rather than by path: a
   * score has to keep pointing at the same description across a package update,
   * a different machine, or a user's own copy of the maps.
   */
  struct MapSlot
  {
    QString map;
    int channel{1};

    /**
     * Put this device's controls under a level of their own, named after the
     * description.
     *
     * On by default, because two devices on one port would otherwise merge
     * into one subtree. Worth turning off for the ordinary case of a single
     * device, where the level adds a step to every address and is named by
     * whatever the document calls itself -- which for an instrument patch can
     * be a sentence.
     */
    bool level{true};

    bool operator==(const MapSlot&) const noexcept = default;
  };

  /**
   * A MIDI cable carries sixteen channels, so one port can reach several
   * instruments at once. Each is a description of its own, on its own channel.
   */
  std::vector<MapSlot> maps;

  //! Zero if each instrument has a distinct channel in the range 1–16.
  int conflictingChannel() const noexcept
  {
    unsigned used{};
    for(const auto& slot : maps)
    {
      if(slot.channel < 1 || slot.channel > 16)
        return -1;
      const unsigned mask = 1u << (slot.channel - 1);
      if(used & mask)
        return slot.channel;
      used |= mask;
    }
    return 0;
  }
};
}
Q_DECLARE_METATYPE(Protocols::MCUSpecificSettings)
W_REGISTER_ARGTYPE(Protocols::MCUSpecificSettings)

inline const Protocols::MCUSpecificSettings*
Protocols::MCUSpecificSettings::from(const QVariant& value) noexcept
{
  if(value.metaType() != QMetaType::fromType<MCUSpecificSettings>())
    return nullptr;
  return static_cast<const MCUSpecificSettings*>(value.constData());
}
