#pragma once
#include <State/Value.hpp>
#include <State/ValueSerialization.hpp>

#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/LoadedName.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/ScenarioCommandFactory.hpp>
#include <Scenario/Document/ScenarioDocument/SavedBuses.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Dataflow/Commands/CableHelpers.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/tools/Debug.hpp>
#include <score/tools/ProjectFiles.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QDebug>

#include <score_plugin_scenario_export.h>

#include <algorithm>
#include <optional>
#include <vector>

namespace Scenario::Command
{
//! The ids and types of a process's inlets and outlets, in order
struct PortSignature
{
  std::vector<std::pair<int, Process::PortType>> inlets, outlets;
  bool operator==(const PortSignature&) const noexcept = default;

  //! Every port of `before` is still there, in its place, of its type: the
  //! cables on them are still valid. A plug-in may expose more controls.
  bool keeps(const PortSignature& before) const noexcept
  {
    const auto prefix = [](const auto& now, const auto& old) {
      return now.size() >= old.size() && std::equal(old.begin(), old.end(), now.begin());
    };
    return prefix(inlets, before.inlets) && prefix(outlets, before.outlets);
  }
};

inline PortSignature portSignature(const Process::ProcessModel& proc)
{
  PortSignature sig;
  for(auto* p : proc.inlets())
    sig.inlets.emplace_back(p->id().val(), p->type());
  for(auto* p : proc.outlets())
    sig.outlets.emplace_back(p->id().val(), p->type());
  return sig;
}

//! What a preset command gives back on undo. The content of a scenario has a
//! command of its own.
inline Process::Preset savedPreset(const Process::ProcessModel& proc)
{
  auto res = proc.savePreset();
  if(qobject_cast<const Scenario::ProcessModel*>(&proc))
    res.data = Scenario::ProcessModel::portsOfPreset(readJson(res.data));
  return res;
}

//! For a process whose presets do not change its ports: only the values
//! change, the cables stay where they are
class LoadPreset final : public score::Command
{
  SCORE_COMMAND_DECL(
      Scenario::Command::CommandFactoryName(), LoadPreset, "Load a preset")

public:
  LoadPreset(
      const Process::ProcessModel& obj, Process::Preset newval,
      const score::DocumentContext& ctx)
      : m_path{obj}
      , m_old{savedPreset(obj)}
      , m_new{std::move(newval)}
      , m_buses{saveBuses({const_cast<Process::ProcessModel*>(&obj)}, ctx)}
  {
  }

private:
  void undo(const score::DocumentContext& ctx) const final override
  {
    const SoloMuteScope solos{ctx, &m_buses};
    load(m_path.find(ctx), m_old);
    restoreBuses(m_buses, ctx);
  }

  void redo(const score::DocumentContext& ctx) const final override
  {
    load(m_path.find(ctx), m_new);
  }

  static void load(Process::ProcessModel& proc, const Process::Preset& p)
  {
    const auto before = portSignature(proc);
    proc.loadPreset(p);
    if(!portSignature(proc).keeps(before))
    {
      // Its cables may now be on ports of another type
      qWarning() << "Loading a preset changed the ports of" << proc.prettyName()
                 << ": its presetChangesPorts() must say so";
      SCORE_SOFT_ASSERT(false);
    }
  }

  void serializeImpl(DataStreamInput& stream) const final override
  {
    stream << m_path << m_old << m_new << m_buses;
  }
  void deserializeImpl(DataStreamOutput& stream) final override
  {
    stream >> m_path >> m_old >> m_new >> m_buses;
  }

  Path<Process::ProcessModel> m_path;
  Process::Preset m_old;
  Process::Preset m_new;
  SavedBuses m_buses;
};

// Note: see ScriptEditCommand.hpp which is very similar!
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT LoadPresetWithCablesBackup final : public score::Command
{
  SCORE_COMMAND_DECL(
      Scenario::Command::CommandFactoryName(), LoadPresetWithCablesBackup,
      "Load a preset")

public:
  LoadPresetWithCablesBackup(
      const Process::ProcessModel& model, Process::Preset newval,
      const score::DocumentContext& ctx)
      : m_path{model}
      , m_old{savedPreset(model)}
      , m_new{std::move(newval)}
      , m_oldName{model.metadata()}
      , m_buses{saveBuses({const_cast<Process::ProcessModel*>(&model)}, ctx)}
  {
    // The cables of the processes it hosts stay: only its own ports change.
    m_oldCables = Dataflow::saveOwnCables(model, ctx);

    m_oldInlets = Dataflow::savePorts(model.inlets());
    m_oldOutlets = Dataflow::savePorts(model.outlets());
  }

private:
  void undo(const score::DocumentContext& ctx) const final override
  {
    const SoloMuteScope solos{ctx, &m_buses};
    auto& cmt = m_path.find(ctx);
    const auto hold = holdPorts(cmt);
    // Remove all the cables that could have been added during
    // the creation
    Dataflow::removeCables(m_oldCables, ctx);

    // Set the old preset
    loadOwnPart(cmt, m_old);
    m_oldName.restore(cmt.metadata());

    Dataflow::restorePorts(m_oldInlets, m_oldOutlets, cmt);

    // Recreate the old cables; the ports at the other end lost them too
    auto cables = Dataflow::restoreCablesQuietly(
        Dataflow::retargetCablesToPorts(m_oldCables, cmt, ctx), ctx);
    cmt.inletsChanged();
    cmt.outletsChanged();
    Dataflow::notifyAddedCables(cables, ctx);
    loadChildren(cmt, m_old);
    restoreBuses(m_buses, ctx);
  }

  void redo(const score::DocumentContext& ctx) const final override
  {
    auto& cmt = m_path.find(ctx);
    // A port may only be there for its cable.
    const auto hold = holdPorts(cmt);
    Dataflow::removeCables(m_oldCables, ctx);

    std::vector<int> inletIds, outletIds;
    inletIds.reserve(cmt.inlets().size());
    outletIds.reserve(cmt.outlets().size());
    for(auto* port : cmt.inlets())
      inletIds.push_back(port->id().val());
    for(auto* port : cmt.outlets())
      outletIds.push_back(port->id().val());
    loadOwnPart(cmt, m_new);

    // Cables and addresses only: the values are the preset's now, and a
    // controller given its old value back would resize the ports again.
    auto cables = Dataflow::reloadPortsInNewProcess(
        m_oldInlets, m_oldOutlets, m_oldCables, cmt, Process::PortLoadDataFlags{}, ctx,
        inletIds, outletIds);

    cmt.inletsChanged();
    cmt.outletsChanged();
    Dataflow::notifyAddedCables(cables, ctx);
    loadChildren(cmt, m_new);
  }

  static std::optional<Process::ProcessHost::HoldPorts>
  holdPorts(Process::ProcessModel& proc)
  {
    auto host = proc.asHost();
    return host ? std::optional<Process::ProcessHost::HoldPorts>{std::in_place, *host}
                : std::nullopt;
  }

  // What a host hosts is given its values once the host has its cables
  // back: its children are the preset's only if their cables are too.
  static void loadOwnPart(Process::ProcessModel& proc, const Process::Preset& p)
  {
    if(proc.asHost())
      proc.loadPreset(hostPresetOwnPart(p));
    else
      proc.loadPreset(p);
  }
  static void loadChildren(Process::ProcessModel& proc, const Process::Preset& p)
  {
    if(proc.asHost())
      loadHostPresetChildren(proc, p.data);
  }

  void serializeImpl(DataStreamInput& stream) const final override
  {
    stream << m_path << m_old << m_new << m_oldInlets << m_oldOutlets << m_oldCables
           << m_oldName.name << m_oldName.label << m_oldName.touched << m_buses;
  }
  void deserializeImpl(DataStreamOutput& stream) final override
  {
    stream >> m_path >> m_old >> m_new >> m_oldInlets >> m_oldOutlets >> m_oldCables
        >> m_oldName.name >> m_oldName.label >> m_oldName.touched >> m_buses;
  }

  Path<Process::ProcessModel> m_path;
  Process::Preset m_old;
  Process::Preset m_new;
  Process::SavedName m_oldName;
  SavedBuses m_buses;

  std::vector<Dataflow::SavedPort> m_oldInlets, m_oldOutlets;

  Dataflow::SerializedCables m_oldCables;
};

class LoadPresetCommandFactory final : public Process::LoadPresetCommandFactory
{
  SCORE_CONCRETE("b04a9d8a-1374-4223-a258-0f90e8e0aef6")
public:
  //! What no other factory has a command for
  bool matches(
      const Process::ProcessModel& obj, unused_t,
      const score::DocumentContext& ctx) const noexcept override
  {
    for(auto& other : ctx.app.interfaces<Process::LoadPresetCommandFactoryList>())
      if(&other != this && other.matches(obj, unused_t{}, ctx))
        return false;
    return true;
  }
  score::Command* make(
      const Process::ProcessModel& obj, Process::Preset newval,
      const score::DocumentContext& ctx) const override
  {
    newval.enterProject(score::pathRoots(ctx));
    // A host whose children are not the preset's gets them replaced, and
    // gets back the ones it had with their cables on undo
    if(obj.asHost() && !hostPresetKeepsChildren(obj, newval))
      return new LoadHostPreset{obj, std::move(newval), ctx};
    // Cables are taken off and matched again only around a load that can
    // move the ports they are on
    if(obj.presetChangesPorts(newval))
      return new LoadPresetWithCablesBackup{obj, std::move(newval), ctx};
    else
      return new LoadPreset{obj, std::move(newval), ctx};
  }
};
}
