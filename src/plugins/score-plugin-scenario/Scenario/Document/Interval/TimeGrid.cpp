#include "TimeGrid.hpp"

#include <Process/Process.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <score/tools/Bind.hpp>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Scenario::TimeGridWatcher)

namespace Scenario
{
ossia::time_signature signatureAt(const TimeGrid& grid, TimeVal date) noexcept
{
  ossia::time_signature sig{4, 4};
  for(const auto& [t, s] : grid.signatures)
  {
    if(t > date)
      break;
    if(s.upper > 0 && s.lower > 0)
      sig = s;
  }
  return sig;
}

TimeGridWatcher::TimeGridWatcher(const Process::ProcessModel& proc, QObject* parent)
    : QObject{parent}
    , m_process{proc}
{
  con(proc, &Process::ProcessModel::startOffsetChanged, this, &TimeGridWatcher::update);
  update();
}

void TimeGridWatcher::update()
{
  for(auto& c : m_connections)
    QObject::disconnect(c);
  m_connections.clear();

  TimeVal delta = TimeVal::zero();
  const IntervalModel* found{};
  for(auto itv = closestParentInterval(m_process.parent()); itv;
      itv = closestParentInterval(itv->parent()))
  {
    // Any interval up to the one found can gain a signature and become it.
    m_connections.push_back(connect(
        itv, &IntervalModel::hasTimeSignatureChanged, this,
        &TimeGridWatcher::update));
    m_connections.push_back(connect(
        itv, &IntervalModel::timeSignaturesChanged, this,
        &TimeGridWatcher::update));

    found = itv;
    if(itv->hasTimeSignature() || itv->tempoCurve())
      break;
    delta += itv->date();
  }

  TimeGrid g;
  if(found && found->hasTimeSignature())
    for(const auto& [date, sig] : found->timeSignatureMap())
      g.signatures.emplace_back(date, sig);
  g.playStart = delta;
  g.origin = (m_process.flags() & Process::ProcessFlags::HandlesLooping)
                 ? delta
                 : delta - m_process.startOffset();

  if(!(g == m_grid))
  {
    m_grid = std::move(g);
    changed(m_grid);
  }
}
}
