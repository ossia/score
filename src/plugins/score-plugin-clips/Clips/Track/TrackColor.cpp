#include "TrackColor.hpp"

#include <Process/Scene/Scene.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Metadata/ChangeElementColor.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Clips/Track/Copy.hpp>
#include <Clips/Track/TrackModel.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/small_vector.hpp>

#include <QRandomGenerator>

#include <utility>

namespace Clips
{
void ColorAdded::created(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& interval,
    std::span<const Process::ProcessModel* const> processes) const
{
  const auto shared = interval.metadata().getColor();
  ossia::small_vector<score::ColorRef, 16> used{shared};
  // Drawn as such
  if(!hasOwnColor(interval.metadata()))
    used.push_back(&score::Skin::Base1);
  bool first = true;
  for(const auto& p : interval.processes)
    if(qobject_cast<const Track::Model*>(&p))
    {
      used.push_back(p.metadata().getColor());
      first &= ossia::contains(processes, &p);
    }

  for(const auto p : processes)
  {
    if(!qobject_cast<const Track::Model*>(p) || std::exchange(first, false)
       || p->metadata().getColor() != shared)
      continue;
    ossia::small_vector<score::ColorRef, 6> free;
    const auto colors = Process::sceneColors();
    for(const auto& c : colors)
      if(!ossia::contains(used, c))
        free.push_back(c);
    if(free.empty())
      free.assign(colors.begin(), colors.end());
    const auto color = free[QRandomGenerator::global()->bounded(int(free.size()))];
    used.push_back(color);
    macro.submit(
        new Scenario::Command::ChangeElementColor<Process::ProcessModel>{*p, color});
  }
}
}
