// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ClearInterval.hpp"

#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Process/Algorithms/ProcessPolicy.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/model/EntityMap.hpp>
#include <score/model/IdentifiedObject.hpp>
#include <score/model/path/Path.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/plugins/StringFactoryKey.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/tools/MapCopy.hpp>

namespace Scenario
{
namespace Command
{
ClearInterval::ClearInterval(const IntervalModel& interval)
    : m_intervalSaveData{interval, true}
{
  QObjectList l;
  for(auto& proc : interval.processes)
    l.push_back(&proc);

  auto& ctx = score::IDocument::documentContext(interval);
  m_buses = Scenario::saveBuses(l, ctx);
  m_cables = Dataflow::saveCables(std::move(l), ctx);
}

void ClearInterval::undo(const score::DocumentContext& ctx) const
{
  auto& interval = m_intervalSaveData.intervalPath.find(ctx);

  m_intervalSaveData.reload(interval);
  Dataflow::restoreCables(m_cables, ctx);
  Scenario::restoreBuses(m_buses, ctx);
}

void ClearInterval::redo(const score::DocumentContext& ctx) const
{
  Dataflow::removeCables(m_cables, ctx);
  auto& interval = m_intervalSaveData.intervalPath.find(ctx);

  interval.clearSmallView();

  // We make copies since the iterators might change.
  // TODO check if this is still valid wrt boost::multi_index
  auto processes = shallow_copy(interval.processes);
  for(auto process : processes)
  {
    RemoveProcess(interval, process->id());
  }
}

void ClearInterval::serializeImpl(DataStreamInput& s) const
{
  s << m_intervalSaveData << m_cables << m_buses;
}

void ClearInterval::deserializeImpl(DataStreamOutput& s)
{
  s >> m_intervalSaveData >> m_cables >> m_buses;
}
}
}
