#pragma once
#include <State/Address.hpp>

#include <Device/Address/AddressSettings.hpp>

#include <Process/Commands/ProcessCommandFactory.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/Scene/SceneFollow.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/command/Command.hpp>
#include <score/command/PropertyCommand.hpp>
#include <score/model/path/Path.hpp>

namespace Process
{

class SCORE_LIB_PROCESS_EXPORT ChangePortSettings final : public score::Command
{
  SCORE_COMMAND_DECL(
      Process::CommandFactoryName(), ChangePortSettings, "Edit a node port")
public:
  ChangePortSettings(const Process::Port& p, Device::FullAddressAccessorSettings stgs);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Process::Port> m_model;

  Device::FullAddressAccessorSettings m_old, m_new;
  AddressUse m_use{};
};

}

PROPERTY_COMMAND_T(
    Process, SetPropagate, Outlet::p_propagate, "Set port propagation")
SCORE_COMMAND_DECL_T(Process::SetPropagate)

namespace Process
{
//! The address is re-anchored to what its name publishes on construction
class SCORE_LIB_PROCESS_EXPORT ChangePortAddress final : public score::Command
{
  SCORE_COMMAND_DECL(Process::CommandFactoryName(), ChangePortAddress, "Set port address")
public:
  ChangePortAddress(const Port& port, State::AddressAccessor address);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;
  void update(const Port& port, State::AddressAccessor address);

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Process::Port> m_port;
  State::AddressAccessor m_old, m_new;
  AddressUse m_use{};
};

//! A device, and the port that goes to it
class SCORE_LIB_PROCESS_EXPORT AddPortDevice final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(
      Process::CommandFactoryName(), AddPortDevice, "Add a device for a port")
};

//! Whether the address of an inlet is read
class SCORE_LIB_PROCESS_EXPORT SetAddressEnabled final : public score::Command
{
  SCORE_COMMAND_DECL(
      Process::CommandFactoryName(), SetAddressEnabled, "Turn an address on or off")
public:
  SetAddressEnabled(const Inlet& inlet, bool enabled);
  SetAddressEnabled(const Inlet& inlet, AddressUse use);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Process::Inlet> m_inlet;
  AddressUse m_old{}, m_new{};
};

class SCORE_LIB_PROCESS_EXPORT SetSceneFollow final : public score::Command
{
  SCORE_COMMAND_DECL(Process::CommandFactoryName(), SetSceneFollow, "Follow scene")
public:
  SetSceneFollow(const Inlet& inlet, std::optional<SceneFollow> follow);
  ~SetSceneFollow() override;

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;
  void update(const Inlet& inlet, std::optional<SceneFollow> follow);

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Process::Inlet> m_inlet;
  std::optional<SceneFollow> m_old, m_new;
};
}
namespace score
{
template <>
template <>
struct PropertyCommand_T<Process::Port::p_address>::command<void>
{
  using type = Process::ChangePortAddress;
};
}

PROPERTY_COMMAND_T(Process, SetValue, ControlInlet::p_value, "Set port value")
SCORE_COMMAND_DECL_T(Process::SetValue)

PROPERTY_COMMAND_T(
    Process, SetPortScriptable, Port::p_scriptable, "Set port scriptable")
SCORE_COMMAND_DECL_T(Process::SetPortScriptable)

PROPERTY_COMMAND_T(
    Process, SetPortScriptingName, Port::p_exposed, "Set port scripting name")
SCORE_COMMAND_DECL_T(Process::SetPortScriptingName)

PROPERTY_COMMAND_T(Process, SetGain, AudioOutlet::p_gain, "Set port gain")
SCORE_COMMAND_DECL_T(Process::SetGain)

PROPERTY_COMMAND_T(Process, SetPan, AudioOutlet::p_pan, "Set port pan")
SCORE_COMMAND_DECL_T(Process::SetPan)

namespace Process
{
//! The kind of upmix and its channel count, as one step.
class SCORE_LIB_PROCESS_EXPORT SetUpmix final : public score::Command
{
  SCORE_COMMAND_DECL(Process::CommandFactoryName(), SetUpmix, "Set port upmix")
public:
  SetUpmix(const Process::AudioOutlet& p, int mode, int channels);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  Path<Process::AudioOutlet> m_model;
  int m_oldMode{}, m_oldChannels{};
  int m_newMode{}, m_newChannels{};
};
}
PROPERTY_COMMAND_T(Process, RenamePort, Port::p_name, "Rename a port")
SCORE_COMMAND_DECL_T(Process::RenamePort)

PROPERTY_COMMAND_T(
    Process, SetCableEnabled, Cable::p_enabled, "Turn a cable on or off")
SCORE_COMMAND_DECL_T(Process::SetCableEnabled)
