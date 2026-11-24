#pragma once
#include <State/Address.hpp>

#include <score_plugin_recording_export.h>

#include <vector>

namespace Explorer
{
class DeviceExplorerModel;
class DeviceDocumentPlugin;
}

namespace Recording
{
//! The addresses selected in the explorer, audio and texture inputs
//! included; those under a selected node only when it records nothing itself
SCORE_PLUGIN_RECORDING_EXPORT std::vector<State::Address> addressesToRecord(Explorer::DeviceExplorerModel& explorer);

//! A MIDI device as a whole, or one of its channels: recorded as notes, the
//! messages it gives
SCORE_PLUGIN_RECORDING_EXPORT bool isMidiStream(Explorer::DeviceDocumentPlugin& devices, const State::Address& address);

//! What addresses record as
struct AddressKinds
{
  //! Numbers, strings...: automations or messages
  bool values{};
  //! MIDI devices: notes
  bool midi{};
  //! Audio and video inputs: files
  bool streams{};
};
SCORE_PLUGIN_RECORDING_EXPORT AddressKinds addressKinds(
    Explorer::DeviceDocumentPlugin& devices, const std::vector<State::Address>& addresses);
}
