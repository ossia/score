// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "RemoveProcessFromInterval.hpp"

#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Process/Algorithms/ProcessPolicy.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/EntityMap.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/model/path/ObjectPath.hpp>
#include <score/model/path/Path.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/plugins/StringFactoryKey.hpp>
#include <score/serialization/DataStreamVisitor.hpp>

#include <ossia/detail/pod_vector.hpp>

#include <boost/range/adaptor/reversed.hpp>

#include <algorithm>

namespace Scenario
{
namespace Command
{

RemoveProcessFromInterval::RemoveProcessFromInterval(
    const IntervalModel& interval, Id<Process::ProcessModel> processId)
    : m_path{interval}
    , m_processId{std::move(processId)}
{
  // Save the process
  DataStream::Serializer s1{&m_serializedProcessData};
  auto& proc = interval.processes.at(m_processId);
  s1.readFrom(proc);

  auto& ctx = score::IDocument::documentContext(interval);
  m_buses = Scenario::saveBuses({&proc}, ctx);
  m_cables = Dataflow::saveCables({&proc}, ctx);

  m_smallView = interval.smallView();
  m_smallViewVisible = interval.smallViewVisible();
  m_fullView = interval.fullView();
  m_nodalCenter = interval.nodalCenter();
  m_nodalScale = interval.nodalScale();
  m_following = processesAfter(interval, m_processId);
}

void RemoveProcessFromInterval::undo(const score::DocumentContext& ctx) const
{
  const SoloMuteScope solos{ctx, &m_buses};
  auto& interval = m_path.find(ctx);
  DataStream::Deserializer s{m_serializedProcessData};
  auto& fact = ctx.app.interfaces<Process::ProcessFactoryList>();
  auto proc = deserialize_interface(fact, s, ctx, &interval);
  SCORE_ASSERT(proc);

  // The canvas of the nodes went with the last of them: with this one, it is
  // back where it was. Otherwise it stays where it was moved since.
  if((proc->flags() & Process::ProcessFlags::TimeIndependent)
     && ossia::none_of(interval.fullView(), [](const FullSlot& s) { return s.nodal; }))
    interval.restoreNodalCanvas(m_nodalCenter, m_nodalScale);
  AddProcess(interval, proc, m_following);

  Dataflow::restoreCables(m_cables, ctx);
  Scenario::restoreBuses(m_buses, ctx);

  interval.restoreSmallView(m_smallView);
  interval.setSmallViewVisible(m_smallViewVisible);

  // Several removals made as one command are all created before the first is
  // done: some of the processes of these slots may still have to come back, and
  // the slot of the nodes comes with the first of them.
  const bool nodes
      = ossia::any_of(interval.fullView(), [](const FullSlot& s) { return s.nodal; });
  FullRack slots = m_fullView;
  std::erase_if(slots, [&](const FullSlot& s) {
    return s.nodal ? !nodes
                   : interval.processes.find(s.process) == interval.processes.end();
  });
  interval.replaceFullView(slots);
}

void RemoveProcessFromInterval::redo(const score::DocumentContext& ctx) const
{
  Dataflow::removeCables(m_cables, ctx);

  auto& interval = m_path.find(ctx);
  // Find the slots that will be empty : we remove them.
  ossia::int_vector slots_to_remove;
  int i = 0;
  for(const Slot& slot : interval.smallView())
  {
    // A slot made by a merge of two can have it twice
    if(!slot.nodal && !slot.processes.empty()
       && std::ranges::all_of(
           slot.processes, [&](const auto& id) { return id == m_processId; }))
      slots_to_remove.push_back(i);
    i++;
  }

  RemoveProcess(interval, m_processId);

  for(int slt : boost::adaptors::reverse(slots_to_remove))
    interval.removeSlot(slt);
}

void RemoveProcessFromInterval::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_processId << m_serializedProcessData << m_cables << m_smallView
    << m_smallViewVisible << m_buses << m_fullView << m_nodalCenter << m_nodalScale
    << m_following;
}

void RemoveProcessFromInterval::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_processId >> m_serializedProcessData >> m_cables >> m_smallView
      >> m_smallViewVisible >> m_buses >> m_fullView >> m_nodalCenter >> m_nodalScale
      >> m_following;
}
}
}
