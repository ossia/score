#include "ScenarioDocumentPresenter.hpp"

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>

#include <score/application/GUIApplicationContext.hpp>

#include <Scenario/Document/Interval/FullView/FullViewIntervalPresenter.hpp>
#include <Scenario/Document/Interval/FullView/NodeCanvas.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>
#include <Scenario/Document/Minimap/Minimap.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/small_vector.hpp>

#include <cmath>
#include <ranges>

namespace Scenario
{
//! A place projected into an enclosing process. Below its relative y, the
//! nested slots have fixed pixel heights. A zero height means the entire layer.
struct PlaceAbove : RevealedPlace
{
  double offset{};
  double height{};
};

namespace
{
using PlacePath = ossia::small_vector<PlaceAbove, 4>;

struct SlotExtent
{
  double top;
  double height;
};

//! From the interval line to the contents of the slot, if visible.
std::optional<SlotExtent>
slotInBox(const IntervalModel& box, const Process::ProcessModel& process) noexcept
{
  if(!box.smallViewVisible())
    return std::nullopt;
  // Count from the bottom to include the space taken by any scene row.
  double top = 1. + box.getHeight();
  for(const auto& s : std::views::reverse(box.smallView()))
  {
    top -= SlotFooter::footerHeight() + s.height;
    if(s.nodal ? ossia::contains(s.processes, process.id())
               : s.frontProcess == process.id())
      return SlotExtent{top, double(s.height)};
    top -= SlotHeader::headerHeight();
  }
  return std::nullopt;
}

const Process::ProcessModel* parentProcess(const IntervalModel& itv) noexcept
{
  const QObject* obj = itv.parent();
  while(obj && !qobject_cast<const Process::ProcessModel*>(obj))
    obj = obj->parent();
  return static_cast<const Process::ProcessModel*>(obj);
}

//! Project outwards until the clocks differ. A folded or clipped take is
//! represented by its enclosing interval, not by opening that interval.
PlacePath placesAbove(const RevealedPlace& place)
{
  PlacePath res;
  PlaceAbove at{place};
  while(at.interval)
  {
    const auto& itv = *at.interval;
    if(at.process)
      res.push_back(at);
    const auto in = dynamic_cast<const ScenarioInterface*>(itv.parent());
    if(!in || Process::asHost(itv.parent()->parent()))
      break;

    const auto slot = at.process ? slotInBox(itv, *at.process) : std::nullopt;
    const double top = slot ? std::round(at.y * slot->height) + at.offset : 0.;
    // Require a visible strip of the take, not just the edge of a clipped layer.
    constexpr double least = 20.;
    const bool shown = slot && at.start >= TimeVal::zero()
                       && at.end <= itv.duration.defaultDuration()
                       && top + least <= slot->height;
    if(shown)
    {
      at.offset = slot->top + top;
      const double remaining = slot->height - top;
      at.height = at.height > 0. ? std::min(at.height, remaining) : remaining;
    }
    else
    {
      at.start = TimeVal::zero();
      at.end = itv.duration.defaultDuration();
      at.offset = 0.;
      at.height = itv.getHeight();
    }
    const auto start = in->dateAround(itv.date() + at.start);
    const auto end = in->dateAround(itv.date() + at.end);
    if(!start || !end)
      break;
    at.start = *start;
    at.end = *end;
    at.process = parentProcess(itv);
    at.interval = at.process ? qobject_cast<const IntervalModel*>(at.process->parent())
                             : nullptr;
    if(qobject_cast<const ProcessModel*>(itv.parent()))
    {
      at.y = itv.heightPercentage();
    }
    else
    {
      // A clip of a track, which is as high as its lane
      at.y = at.offset = at.height = 0.;
    }
  }
  if(res.empty())
    res.push_back({place});
  return res;
}

const PlaceAbove*
seenFrom(const PlacePath& places, const IntervalModel& itv) noexcept
{
  const auto it = ossia::find_if(
      places, [&](const RevealedPlace& p) { return p.interval == &itv; });
  return it != places.end() ? &*it : nullptr;
}
}

bool ScenarioDocumentPresenter::showsAsNodes(
    std::span<const RevealedPlace> places) const
{
  const auto canvas = nodeCanvas();
  if(!canvas)
    return false;
  const auto shown = view().visibleSceneRect();
  return ossia::all_of(places, [&](const RevealedPlace& p) {
    return p.process && ossia::any_of(canvas->nodeItems(), [&](const auto* node) {
      return &node->model() == p.process.data()
             && shown.contains(node->sceneBoundingRect());
    });
  });
}

void ScenarioDocumentPresenter::reveal(
    std::vector<RevealedPlace> places, bool centred)
{
  std::erase_if(places, [](const RevealedPlace& p) { return !p.interval; });
  if(places.empty() || !displayedElements.hasInterval() || showsAsNodes(places))
    return;

  std::vector<PlacePath> above;
  above.reserve(places.size());
  for(const auto& p : places)
    above.push_back(placesAbove(p));

  // What is played by a launcher or a sequencer has a time of its own: from outside of
  // it there is nothing to go to
  const auto around = placesAbove(
      {.interval = &displayedInterval(), .process = m_displayedProcess});
  if(!ossia::all_of(above, [&](const auto& a) {
       return a.back().interval == around.back().interval;
     }))
    return;

  const auto shows = [&](const IntervalModel& itv) {
    return ossia::all_of(above, [&](const auto& a) { return seenFrom(a, itv); });
  };
  const IntervalModel* target = &displayedInterval();
  if(!shows(*target))
  {
    const auto it = ossia::find_if(
        around, [&](const RevealedPlace& p) { return p.interval && shows(*p.interval); });
    if(it == around.end())
      return;
    target = it->interval;
  }

  // What goes on is not left, only scrolled
  if(centred && (target != &displayedInterval() || isNodal()))
    return;

  std::vector<PlaceAbove> seen;
  seen.reserve(above.size());
  for(const auto& a : above)
    seen.push_back(*seenFrom(a, *target));

  const bool alone
      = m_displayedProcess && ossia::all_of(seen, [&](const RevealedPlace& p) {
          return p.process == m_displayedProcess;
        });
  if(target == &displayedInterval() && (alone || (!m_displayedProcess && !isNodal())))
  {
    showPlaces(seen, centred);
    return;
  }

  auto& itv = const_cast<IntervalModel&>(*target);
  connect(
      this, &ScenarioDocumentPresenter::viewSettled, this,
      [this, seen = std::move(seen), centred] { showPlaces(seen, centred); },
      Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
  if(target == &displayedInterval())
  {
    setNodalMode(false);
  }
  else
  {
    itv.setViewModeSettled();
    itv.setViewMode(IntervalModel::ViewMode::Temporal);
    setDisplayedInterval(&itv);
  }
}

void ScenarioDocumentPresenter::showPlaces(
    std::span<const PlaceAbove> places, bool centred)
{
  std::optional<TimeVal> start, end;
  for(const auto& p : places)
  {
    if(!p.interval)
      continue;
    // Another one was chosen in the meantime
    if(p.interval != &displayedInterval())
      return;
    start = start ? std::min(*start, p.start) : p.start;
    end = end ? std::max(*end, p.end) : p.end;
  }
  if(!start || m_zoomRatio <= 0. || nodeCanvas() || showsNoTimeline())
    return;
  start = std::max(*start, TimeVal::zero());
  if(const auto sight = view().visibleSceneRect();
     centred
     && (start->toPixels(m_zoomRatio) < sight.left()
         || start->toPixels(m_zoomRatio) > sight.right()))
  {
    const auto around = TimeVal::fromPixels(0.45 * view().viewportRect().width(), m_zoomRatio);
    end = *start + around;
    start = std::max(*start - around, TimeVal::zero());
  }
  showTimeRange(*start, *end);

  const auto full
      = qobject_cast<const FullViewIntervalPresenter*>(displayedIntervalPresenter());
  if(!full || m_displayedProcess)
    return;
  const auto visible = view().visibleSceneRect();
  const double room = visible.height();
  const double x = visible.center().x();
  const auto show = [&](double top, double height) {
    view().view().ensureVisible(QRectF{x, top, 1., height}, 0, 0);
  };
  for(const auto& p : places)
  {
    if(!p.process)
      continue;
    const auto slot = full->slotRect(*p.process);
    if(slot.isEmpty())
      continue;
    if(slot.height() <= room || p.height <= 0.)
      show(slot.top(), std::min(slot.height(), room));
    else
    {
      const double content = slot.height() - SlotHeader::headerHeight()
                             - SlotFooter::footerHeight();
      const double top = slot.top() + SlotHeader::headerHeight()
                         + std::round(p.y * content) + p.offset;
      show(top, std::min(p.height, room));
    }
  }
}

void ScenarioDocumentPresenter::showTimeRange(TimeVal start, TimeVal end)
{
  const double width = view().viewportRect().width();
  const double left = view().visibleSceneRect().left();
  const double from = start.toPixels(m_zoomRatio), to = end.toPixels(m_zoomRatio);
  // To the pixel: both ends of an interval that fills the view are in it
  if(from >= left - 1. && to <= left + width + 1.)
    return;
  const double margin = 0.025 * width;
  if(to - from + 2. * margin > width)
  {
    fitTimeRange(start, end);
    return;
  }

  auto& map = view().minimap();
  if(map.width() <= 0.)
    return;
  const double x = std::max(0., from < left ? from - margin : to + margin - width);
  auto& c = displayedInterval();
  if(const auto last = TimeVal::fromPixels(x + width, m_zoomRatio);
     c.duration.guiDuration() < last)
    c.duration.setGuiDuration(last);
  const double handles = computeReverseZoom(m_zoomRatio);
  const double l = ossia::clamp(
      TimeVal::fromPixels(x, m_zoomRatio).impl / double(c.duration.guiDuration().impl)
          * map.width(),
      0., std::max(0., map.width() - handles));
  map.setMinDistance(minHandleDistance(minZoomRatio()));
  map.restoreHandles(l, l + handles);
}
}
