#pragma once
#include <EffectSequencer/LaneSeam.hpp>

#include <functional>

namespace Scenario::Command
{
class Macro;
}
namespace Library
{
struct PickedProcess;
}
namespace EffectSequencer
{
struct NewEffect
{
  UuidKey<Process::ProcessModel> key;
  QString data;
  const Process::Preset* preset{};
  //! When it is made in another way: moved, pasted...
  std::function<Process::ProcessModel*(
      Scenario::Command::Macro&, const Process::ProcessModel& host, QPointF pos)>
      make{};
  //! As chosen in the library, for what has no name of its own
  QString pickedName{};
};
[[nodiscard]] NewEffect fromPreset(const Process::Preset& preset);
//! It has to outlive the effect.
[[nodiscard]] NewEffect fromPicker(const Library::PickedProcess& picked);

//! As a child of `host`, with its preset if there is one.
Process::ProcessModel* createEffect(
    Scenario::Command::Macro& m, const Process::ProcessModel& host,
    const NewEffect& effect, QPointF pos);

//! Gives a Nodal the stepPorts() it does not have, and its mixPort(): a new one is
//! cabled to the intensity of the steps.
void addStepPorts(
    Scenario::Command::Macro& m, const Process::ProcessModel& graph,
    const score::DocumentContext& ctx);

//! Gives all the lanes the ports of the types that the sequencer uses.
void addUsedPorts(Scenario::Command::Macro& m, const Model& model);

//! insertEffect as a part of another command.
Process::ProcessModel* chainEffect(
    Scenario::Command::Macro& m, const Process::ProcessModel& graph,
    const NewEffect& effect, const score::DocumentContext& ctx);
}
