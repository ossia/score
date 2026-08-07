// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "AddOnlyProcessToInterval.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/ProcessList.hpp>
#include <Process/RemoteState.hpp>
#include <score/document/DocumentContext.hpp>

#include <Scenario/Document/Interval/IntervalDurations.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/Algorithms/ProcessPolicy.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/document/ChangeId.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/EntityMap.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/plugins/InterfaceList.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/plugins/StringFactoryKey.hpp>
#include <score/plugins/StringFactoryKeySerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <vector>

namespace Scenario
{
namespace Command
{
AddOnlyProcessToInterval::AddOnlyProcessToInterval(
    const IntervalModel& cst, UuidKey<Process::ProcessModel> process, const QString& dat,
    QPointF pos)
    : AddOnlyProcessToInterval{cst, getStrongId(cst.processes), process, dat, pos}
{
}

AddOnlyProcessToInterval::AddOnlyProcessToInterval(
    const IntervalModel& cst, Id<Process::ProcessModel> processId,
    UuidKey<Process::ProcessModel> process, const QString& dat, QPointF pos)
    : m_path{cst}
    , m_processName{process}
    , m_data{dat}
    , m_graphpos{pos}
    , m_createdProcessId{std::move(processId)}
{
  if(m_graphpos == QPointF{})
  {
    m_graphpos = newProcessPosition(cst);
  }
}

void AddOnlyProcessToInterval::undo(const score::DocumentContext& ctx) const
{
  undo(m_path.find(ctx));
}

void AddOnlyProcessToInterval::redo(const score::DocumentContext& ctx) const
{
  redo(m_path.find(ctx), ctx);
}

void AddOnlyProcessToInterval::undo(IntervalModel& interval) const
{
  RemoveProcess(interval, m_createdProcessId);
}

Process::ProcessModel& AddOnlyProcessToInterval::redo(
    IntervalModel& interval, const score::DocumentContext& ctx) const
{
  // Create process model
  auto& facs = ctx.app.interfaces<Process::ProcessFactoryList>();
  auto fac = facs.get(m_processName);

  // A peer in a session runs its own build, so a command can name a process
  // this one cannot make. Asserting aborted in debug and threw out of a socket
  // callback in release, which stopped that peer applying anything ever again.
  // A stand-in keeps the document in step; it reports itself incomplete,
  // because what the process should contain is only known where it was made.
  Process::ProcessModel* proc
      = fac ? fac->make(
                  interval.duration.defaultDuration(), // TODO should maybe be max ?
                  m_data, m_createdProcessId, ctx, &interval)
            : facs.makeMissing(
                  m_processName, interval.duration.defaultDuration(),
                  m_createdProcessId, &interval);
  SCORE_ASSERT(proc);

  // The creation data can name a file on the machine that sent the command --
  // a library entry for a shader carries the path it was scanned from -- so a
  // factory that exists here still produces an empty process. What it should
  // contain is only known there.
  if(fac && ctx.role() != score::DocumentRole::Local)
    Process::awaitingRemoteState().push_back(proc);

  proc->setPosition(m_graphpos);

  // Where the time is musical, the time choosers start in note values.
  if(closestParentWithMusicalMetrics(&interval).parent)
    for(auto* inlet : proc->inlets())
      if(auto* t = qobject_cast<Process::TimeChooser*>(inlet))
        t->preferSynced();

  AddProcess(interval, proc);
  return *proc;
}

void AddOnlyProcessToInterval::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_processName << m_data << m_graphpos << m_createdProcessId;
}

void AddOnlyProcessToInterval::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_processName >> m_data >> m_graphpos >> m_createdProcessId;
}

LoadOnlyLayerInInterval::LoadOnlyLayerInInterval(
    const IntervalModel& cst, Id<Process::ProcessModel> processId,
    const rapidjson::Value& dat)
    : m_path{cst}
    , m_createdProcessId{std::move(processId)}
    , m_data{clone(dat)}
{
}

void LoadOnlyLayerInInterval::undo(const score::DocumentContext& ctx) const
{
  undo(m_path.find(ctx));
}

void LoadOnlyLayerInInterval::redo(const score::DocumentContext& ctx) const
{
  redo(m_path.find(ctx), ctx);
}

void LoadOnlyLayerInInterval::undo(IntervalModel& interval) const
{
  RemoveProcess(interval, m_createdProcessId);
}

Process::ProcessModel& LoadOnlyLayerInInterval::redo(
    IntervalModel& interval, const score::DocumentContext& ctx) const
{
  // Create process model
  const JsonValue obj{m_data.GetObject()};
  auto key = obj[score::StringConstant().uuid].to<UuidKey<Process::ProcessModel>>();

  auto& facs = ctx.app.interfaces<Process::ProcessFactoryList>();
  auto fac = facs.get(key);

  // This command carries the process serialized, so a build without the factory
  // loses nothing: loadMissing keeps the data verbatim and rebuilds the ports,
  // which is what makes the process still show its controls and its cables
  // still resolve.
  JSONObject::Deserializer des{obj};
  Process::ProcessModel* proc
      = fac ? fac->load(des.toVariant(), ctx, &interval)
            : facs.loadMissing(key, des.toVariant(), ctx, &interval);
  SCORE_ASSERT(proc);
  const auto ports = proc->findChildren<Process::Port*>();
  for(Process::Port* port : ports)
  {
    while(!port->cables().empty())
    {
      port->removeCable(port->cables().back());
    }
  }
  score::IDocument::changeObjectId(*proc, m_createdProcessId);

  AddProcess(interval, proc);
  return *proc;
}

void LoadOnlyLayerInInterval::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_data << m_createdProcessId;
}

void LoadOnlyLayerInInterval::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_data >> m_createdProcessId;
}

DuplicateOnlyProcessToInterval::DuplicateOnlyProcessToInterval(
    const IntervalModel& cst, const Process::ProcessModel& process)
    : DuplicateOnlyProcessToInterval{cst, getStrongId(cst.processes), process}
{
}

DuplicateOnlyProcessToInterval::DuplicateOnlyProcessToInterval(
    const IntervalModel& cst, Id<Process::ProcessModel> processId,
    const Process::ProcessModel& process)
    : m_path{cst}
    , m_processData{score::marshall<DataStream>(process)}
    , m_createdProcessId{std::move(processId)}
{
}

void DuplicateOnlyProcessToInterval::undo(const score::DocumentContext& ctx) const
{
  undo(m_path.find(ctx));
}

void DuplicateOnlyProcessToInterval::redo(const score::DocumentContext& ctx) const
{
  redo(m_path.find(ctx), ctx);
}

void DuplicateOnlyProcessToInterval::undo(IntervalModel& interval) const
{
  RemoveProcess(interval, m_createdProcessId);
}

Process::ProcessModel& DuplicateOnlyProcessToInterval::redo(
    IntervalModel& interval, const score::DocumentContext& ctx) const
{
  // Create process model
  auto& pl = ctx.app.interfaces<Process::ProcessFactoryList>();
  Process::ProcessModel* proc = deserialize_interface(
      pl, DataStream::Deserializer{m_processData}, ctx, &interval);
  score::IDocument::changeObjectId(*proc, m_createdProcessId);

  AddProcess(interval, proc);

  return *proc;
}

void DuplicateOnlyProcessToInterval::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_processData << m_createdProcessId;
}

void DuplicateOnlyProcessToInterval::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_processData >> m_createdProcessId;
}
}
}
