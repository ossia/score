#include "LaneDrop.hpp"

#include <Process/Dataflow/Port.hpp>

#include <Scenario/Application/Drops/DropLayerInInterval.hpp>
#include <Scenario/Application/Drops/DroppedProcesses.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>

#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>

#include <core/document/Document.hpp>

#include <QPointer>
#include <QTimer>

#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/DroppedEffect.hpp>

namespace EffectSequencer
{
namespace
{
using Scenario::Command::Macro;
using Scenario::Command::ReparentProcess;

bool playsByItself(const Process::ProcessModel& proc)
{
  const auto s = laneSignals(proc);
  return s.hears == 0 && s.gives != 0;
}

std::vector<const Process::Port*> cabledPorts(const Process::ProcessModel& proc)
{
  const auto ports = lanePorts(proc);
  std::vector<const Process::Port*> res;
  res.reserve(ports.in.size() + ports.out.size());
  for(auto port : ports.in)
    if(port)
      res.push_back(port);
  for(auto port : ports.out)
    if(port)
      res.push_back(port);
  return res;
}

void moveHere(
    const Model& model, LanePlace at, const Process::ProcessModel& proc,
    const score::DocumentContext& ctx, bool slot, std::function<void(int32_t)> made)
{
  const auto replaced = at.replace && ossia::valid_index(at.index, model.lanes())
                            ? model.lanes()[at.index].id
                            : 0;
  // It can remove what the drag comes from, or goes to
  QTimer::singleShot(
      0, &ctx.document,
      [&ctx, at, slot, replaced, made = std::move(made),
       from = QPointer<const Process::ProcessModel>{&proc},
       to = QPointer<const Model>{&model}] {
    if(!from || !to || !ReparentProcess::canMove(*from, *to))
      return;
    if(replaced != 0)
    {
      // Itself in place of what it is in
      const auto lane = to->lane(replaced);
      if(!lane || from->parent() == to->graph(*lane))
        return;
    }
    Macro m{new DropEffectsMacro, ctx};
    const auto box = qobject_cast<const Scenario::IntervalModel*>(from->parent());
    const auto id = dropEffect(m, *to, at, fromHere(*from, cabledPorts(*from), ctx), ctx);
    if(id == 0)
      return;
    if(box && slot)
      Scenario::removeEmptiedBox(m, *box);
    m.commit();
    if(made)
      made(id);
  });
}
}

bool canDropEffects(
    const Model& model, const QMimeData& mime, const score::DocumentContext& ctx)
{
  return canDropIn(model, mime, ctx);
}

void dropEffects(
    const Model& model, LanePlace at, const QMimeData& mime,
    const score::DocumentContext& ctx, const Process::DropChooser& choose,
    std::function<void(int32_t)> made)
{
  if(const auto proc = draggedProcess(mime, ctx))
  {
    moveHere(model, at, *proc, ctx, Scenario::isSlotDrag(mime), std::move(made));
    return;
  }

  // A menu may be shown: the sequencer can go away meanwhile
  const QPointer alive{&model};
  const auto dropped = Scenario::droppedProcesses(mime, ctx, choose);
  if(!alive || dropped.empty())
    return;
  Macro m{new DropEffectsMacro, ctx};
  int32_t first = 0;
  const auto add = [&](const auto& f) {
    const int32_t id = f(at);
    if(id == 0)
      return;
    if(first == 0)
      first = id;
    // The next one goes after it
    if(at.replace || at.index >= 0)
      at = {at.index + 1};
  };
  const auto effect = [&](const NewEffect& e) {
    add([&](LanePlace p) { return dropEffect(m, model, p, e, ctx); });
  };
  for(const auto& d : dropped)
  {
    if(d.preset)
    {
      if(d.preset->key.key == model.concreteKey() && isLanePreset(*d.preset))
        add([&](LanePlace p) { return dropLane(m, model, p, *d.preset); });
      else
        effect(fromPreset(*d.preset));
    }
    else if(d.layer)
    {
      if(const auto e = fromLayer(*d.layer))
        effect(*e);
    }
    int32_t lane = 0;
    for(const auto& p : d.processes)
    {
      const auto made = fromFile(p, d.name, playsByItself);
      if(lane != 0)
        addToLane(m, model, lane, made, ctx);
      else
        add([&](LanePlace at) { return lane = dropEffect(m, model, at, made, ctx); });
    }
  }
  if(first == 0)
    return;
  m.commit();
  if(made)
    made(first);
}
}
