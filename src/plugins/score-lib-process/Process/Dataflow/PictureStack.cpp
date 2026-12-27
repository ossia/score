#include "PictureStack.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>

#include <score/model/IdentifiedObjectAbstract.hpp>

#include <ossia/detail/algorithms.hpp>

#include <algorithm>
#include <limits>

namespace Process
{
PictureStack::~PictureStack() = default;

PicturePlace picturePlace(const Outlet& outlet)
{
  constexpr auto above = std::numeric_limits<int64_t>::max();

  // From the inside out
  PicturePlace place;
  const QObject* object = &outlet;
  const auto* parent = object->parent();
  if(const auto proc = qobject_cast<const ProcessModel*>(parent))
  {
    const auto& outlets = proc->outlets();
    place.push_back(ossia::find(outlets, &outlet) - outlets.begin());
    place.push_back(above);
  }

  for(; parent; object = parent, parent = parent->parent())
  {
    std::optional<int64_t> rank;
    if(const auto stack = dynamic_cast<const PictureStack*>(parent))
    {
      rank = stack->pictureRank(*object);
    }
    else if(const auto host = object != &outlet ? asHost(parent) : nullptr)
    {
      const auto& children = host->childProcesses();
      rank = std::distance(children.begin(), ossia::find_if(children, [&](auto& child) {
                             return &child == object;
                           }));
    }
    if(!rank)
      continue;
    if(object != &outlet)
      if(const auto identified = qobject_cast<const IdentifiedObjectAbstract*>(object))
        place.push_back(identified->id_val());
    place.push_back(*rank);
  }
  std::ranges::reverse(place);
  return place;
}
}
