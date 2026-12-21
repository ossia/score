#pragma once

/**
 * @file The ossia protocol that turns a `.midimap.json` device description into
 * a device tree: one node per control, addressed by the message the description
 * gives it and grouped by its groups.
 *
 *     MPK 225/Solos/Button 1
 *     MPK 225/Pandirection/Encoder 3
 *     Volca Keys/Factory/Program
 *     Volca Keys/Factory/Program/choice      (when the values are named)
 *
 * Writing a node sends the message; receiving the message updates the node.
 *
 * @see Protocols/MIDIDevices/MidiDeviceMap.hpp for the format and its reader.
 */

#include <Protocols/MIDIDevices/MidiDeviceMap.hpp>

#include <ossia/network/base/protocol.hpp>

#include <libremidi/api.hpp>
#include <libremidi/observer_configuration.hpp>

#include <memory>
#include <optional>
#include <vector>

namespace Protocols::MIDIDevices
{

//! One description, and the channel the device it describes is set to.
struct MappedDevice
{
  DeviceMap map;

  /**
   * 1-16, for a control whose description states no channel of its own -- an
   * instrument documents its parameters without one, because the channel is
   * whatever the user set on the front panel.
   */
  int channel{1};

  /**
   * Build the controls under a level of their own, named after the
   * description, rather than straight onto the root.
   *
   * A port carrying one device does not need the level: it lengthens every
   * address by a step named after whatever the document calls itself, which
   * for an instrument patch can be a whole sentence. A port carrying several
   * does, or their controls would collide.
   */
  bool level{true};
};

/**
 * A channel addressed as raw MIDI, for what no description covers: one node
 * per message kind, under a level named by the channel.
 *
 *     1/on          (note, velocity)
 *     1/off         (note, velocity)
 *     1/control     (control, value)
 *     1/program     program
 *     1/pitchbend   0-16383, centred on 8192
 *
 * The same structure ossia's plain MIDI device builds, so a score written
 * against one reads against the other.
 */
struct GenericChannel
{
  //! 1-16.
  int channel{1};

  /**
   * Also one node per note, control and program -- `1/on/60`, `1/control/7`,
   * `1/program/3` -- which address a single message each rather than carrying
   * the number as half of their value.
   */
  bool expanded{};
};

struct ProtocolSettings
{
  libremidi::API api{};

  /**
   * Either may be unset: output only drives the device, input only follows its
   * knobs, neither is refused. A control's access mode is the narrower of what
   * it declares and what the open ports allow.
   */
  std::optional<libremidi::input_port> input;
  std::optional<libremidi::output_port> output;

  /**
   * The descriptions reachable through those ports.
   *
   * More than one is the ordinary case for a MIDI chain: several instruments
   * on one cable, each listening on its own channel. Each gets its own level
   * of the tree, so two of the same model do not collide and a control's
   * address says which device it belongs to.
   */
  std::vector<MappedDevice> devices;

  //! Raw channels, which need no description and may share the port with any.
  std::vector<GenericChannel> generic;
};

//! Throws std::runtime_error when the ports cannot be opened or the settings
//! describe nothing to talk to. The tree is built in set_device().
SCORE_PLUGIN_PROTOCOLS_TEST_EXPORT
std::unique_ptr<ossia::net::protocol_base> makeProtocol(ProtocolSettings settings);

}
