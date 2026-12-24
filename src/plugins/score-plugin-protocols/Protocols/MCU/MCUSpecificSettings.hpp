#pragma once
#include <QString>

#include <vector>

#include <libremidi/api.hpp>
#include <libremidi/observer_configuration.hpp>

#include <verdigris>

namespace Protocols
{
struct MCUSpecificSettings
{
  std::vector<libremidi::input_port> input_handle;
  std::vector<libremidi::output_port> output_handle;
  libremidi::API api{};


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
