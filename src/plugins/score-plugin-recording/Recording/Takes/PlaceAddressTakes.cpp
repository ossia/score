#include "PlaceAddressTakes.hpp"

#include <State/Message.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Process/Commands/Properties.hpp>
#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/command/Dispatchers/RuntimeDispatcher.hpp>

#include <QMimeData>
#include <QUrl>

#include <Automation/AutomationModel.hpp>
#include <Automation/Commands/InitAutomation.hpp>
#include <Recording/Takes/RecordedValues.hpp>

#include <ossia/network/dataspace/dataspace.hpp>

#include <algorithm>
#include <limits>
#include <map>

namespace Recording
{
std::map<int64_t, State::MessageList>
mergeMessages(std::map<int64_t, State::MessageList> by_date, CurveOptions curves)
{
  // As exact as can be, or not simplified: every message where it came
  if(!curves.simplify || curves.simplificationRatio >= maxSimplificationRatio)
    return by_date;
  // At most `ratio` states a second: what comes in a window goes in the
  // state at its start, the latest value of each address
  const int64_t window = std::max<int64_t>(
      1, int64_t(double(ossia::flicks_per_second<int64_t>)
                 / std::max(1., curves.simplificationRatio)));
  std::map<int64_t, State::MessageList> merged;
  auto current = merged.end();
  for(auto& [date, messages] : by_date)
  {
    if(current == merged.end() || date - current->first >= window)
      current = merged.emplace(date, State::MessageList{}).first;
    auto& list = current->second;
    for(auto& m : messages)
    {
      auto it = std::find_if(list.begin(), list.end(), [&](const State::Message& o) {
        return o.address == m.address;
      });
      if(it != list.end())
        it->value = std::move(m.value);
      else
        list.push_back(std::move(m));
    }
  }
  return merged;
}

QPointF takeNodePosition(const Scenario::IntervalModel& box, std::optional<QPointF> asked)
{
  if(asked)
    return freeNodePosition(box, *asked);
  QPointF anchor{};
  bool first = true;
  for(const auto& p : box.processes)
  {
    const auto pos = p.position();
    anchor = first ? pos : QPointF{std::min(anchor.x(), pos.x()), std::min(anchor.y(), pos.y())};
    first = false;
  }
  return freeNodePosition(box, anchor);
}

QPointF freeNodePosition(const Scenario::IntervalModel& box, QPointF wanted)
{
  constexpr double margin = 20.;
  QRectF r{wanted, takeNodeSize};
  for(int i = 0; i < 200; i++)
  {
    const Process::ProcessModel* hit{};
    for(const auto& p : box.processes)
    {
      // A node is drawn larger than its size: title, ports
      const QSizeF sz{
          std::max(p.size().width(), takeNodeSize.width()),
          std::max(p.size().height() + 60., takeNodeSize.height())};
      const QRectF other{p.position(), sz};
      if(other.adjusted(-margin, -margin, margin, margin).intersects(r))
      {
        hit = &p;
        r.moveTop(std::max(r.top(), other.bottom() + margin));
      }
    }
    if(!hit)
      break;
  }
  return r.topLeft();
}
namespace
{
//! Where the next process goes in the node view: from where the menu opened,
//! clear of the others, or where new processes go
struct Placer
{
  std::optional<QPointF> pos;
  Process::ProcessModel* operator()(
      Scenario::Command::Macro& macro, const Scenario::IntervalModel& box,
      const Process::ProcessData& data)
  {
    return macro.createProcessInNewSlot(box, data, takeNodePosition(box, pos));
  }
};

void placeAutomations(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& box,
    const AddressTake& take, int components, int64_t start, int64_t end,
    int64_t offset, CurveOptions curves, Placer& place)
{
  for(int c = 0; c < components; c++)
  {
    auto curve = curveOf(take.events, c, start, end, curves);
    if(!curve)
      continue;
    auto* proc = place(
        macro, box,
        Process::ProcessData{Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {}, {}});
    if(!proc)
      continue;
    auto& autom = *safe_cast<Automation::ProcessModel*>(proc);
    // A vector or a list: an automation for each of its numbers
    State::AddressAccessor addr = components == 1
                                      ? State::AddressAccessor{take.address, {}, take.unit}
                                      : State::AddressAccessor{
                                            take.address, {uint8_t(c)}, take.unit};
    macro.submit(new Automation::InitAutomation{
        autom, std::move(addr), curve->min, curve->max, std::move(curve->segments)});
    if(offset != 0)
      macro.submit(new Process::SetStartOffset{autom, TimeVal{offset}});
  }
}

void placeMessages(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& box,
    const std::vector<const AddressTake*>& takes, int64_t start, int64_t offset,
    CurveOptions curves, Placer& place)
{
  // The values by date, in the order they came
  std::map<int64_t, State::MessageList> by_date;
  for(const auto* t : takes)
    for(const auto& e : t->events)
      by_date[std::max<int64_t>(0, e.date - start)].push_back(
          State::Message{State::AddressAccessor{t->address}, e.value});
  if(by_date.empty())
    return;
  by_date = mergeMessages(std::move(by_date), curves);

  auto* proc = place(
      macro, box,
      Process::ProcessData{Metadata<ConcreteKey_k, Scenario::ProcessModel>::get(), {}, {}});
  if(!proc)
    return;
  auto& sub = *safe_cast<Scenario::ProcessModel*>(proc);
  if(offset != 0)
    macro.submit(new Process::SetStartOffset{sub, TimeVal{offset}});
  const auto& first_states = sub.startEvent().states();
  if(first_states.empty())
    return;

  Id<Scenario::StateModel> state = first_states.front();
  for(auto& [date, messages] : by_date)
  {
    if(date > 0)
    {
      auto cmd = new Scenario::Command::CreateInterval_State_Event_TimeSync{
          sub, state, TimeVal{date}, 0.5, false};
      macro.submit(cmd);
      state = cmd->createdState();
    }
    macro.submit(new Scenario::Command::AddMessagesToState{sub.state(state), messages});
  }
}
}

namespace
{
//! The span of the takes: [start, end)
std::pair<int64_t, int64_t>
spanOf(const std::vector<AddressTake>& takes, const std::vector<FileTake>& files)
{
  int64_t start = std::numeric_limits<int64_t>::max();
  int64_t end = std::numeric_limits<int64_t>::lowest();
  for(const auto& t : takes)
  {
    if(t.events.empty())
      continue;
    start = std::min(start, t.startDate);
    end = std::max(end, t.endDate);
  }
  for(const auto& f : files)
  {
    start = std::min(start, f.startDate);
    end = std::max(end, f.endDate);
  }
  return {start, end};
}

/**
 * The processes of the takes in `box`: their content starts at the box's
 * date `origin` and spans `span`; `offset` is their start offset, 0 in a box
 * made for them, -origin in a box that was there.
 */
void placeInto(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& box,
    const std::vector<AddressTake>& takes, AddressPlacement placement,
    CurveOptions curves, const std::vector<FileTake>& files, int64_t origin,
    int64_t span, int64_t offset, std::optional<QPointF> nodePosition)
{
  Placer place{nodePosition};
  std::vector<const AddressTake*> as_messages;
  for(const auto& t : takes)
  {
    if(t.events.empty())
      continue;
    const int components
        = placement == AddressPlacement::Automations ? numericComponents(t.events) : 0;
    if(components > 0)
      placeAutomations(
          macro, box, t, components, origin, origin + span, offset, curves, place);
    else
      as_messages.push_back(&t);
  }
  placeMessages(macro, box, as_messages, origin, offset, curves, place);

  // The files as their drop makes them, each from where it was recorded
  if(!files.empty())
  {
    const auto& handlers = score::AppContext().interfaces<Process::ProcessDropHandlerList>();
    score::Dispatcher_T disp{macro};
    for(const auto& f : files)
    {
      QMimeData mime;
      mime.setUrls({QUrl::fromLocalFile(f.file)});
      for(auto& d : handlers.getDrop(mime, box.context()))
      {
        auto* p = place(macro, box, d.creation);
        if(!p)
          continue;
        if(d.setup)
          d.setup(*p, disp);
        macro.submit(new Process::SetLoop{*p, false});
        macro.submit(
            new Process::SetStartOffset{*p, TimeVal{offset + origin - f.startDate}});
      }
    }
  }
}
}

Scenario::IntervalModel* placeAddressTakes(
    Scenario::Command::Macro& macro, const Scenario::ProcessModel& scenario, double y,
    const std::vector<AddressTake>& takes, AddressPlacement placement,
    CurveOptions curves, const std::vector<FileTake>& files)
{
  const auto [start, end] = spanOf(takes, files);
  if(end <= start)
    return nullptr;
  auto& box = macro.createBox(scenario, TimeVal{start}, TimeVal{end}, y);
  placeInto(macro, box, takes, placement, curves, files, start, end - start, 0, {});
  return &box;
}

Scenario::IntervalModel* placeAddressTakesAfter(
    Scenario::Command::Macro& macro, const Scenario::ProcessModel& scenario,
    const Scenario::StateModel& state, const std::vector<AddressTake>& takes,
    AddressPlacement placement, CurveOptions curves, const std::vector<FileTake>& files)
{
  const auto [start, end] = spanOf(takes, files);
  auto ev = scenario.events.find(state.eventId());
  if(end <= start || ev == scenario.events.end())
    return nullptr;
  const int64_t from = ev->date().impl;
  if(end <= from)
    return nullptr;

  // From the state, or from a new one of its event under its states
  const Scenario::StateModel* first = &state;
  if(state.nextInterval())
  {
    double y = state.heightPercentage();
    for(const auto& id : ev->states())
      if(auto it = scenario.states.find(id); it != scenario.states.end())
        y = std::max(y, it->heightPercentage());
    first = &macro.createState(scenario, ev->id(), std::min(0.95, y + 0.1));
  }
  auto& box = macro.createIntervalAfter(
      scenario, first->id(), {TimeVal{end}, first->heightPercentage()});
  // Dated in the scenario: what starts after the state starts that far in.
  // Its curves last as long as the box, which plays them from `origin`.
  const int64_t origin = std::max(start, from);
  placeInto(
      macro, box, takes, placement, curves, files, origin, end - from, from - origin, {});
  return &box;
}

bool placeAddressTakesInBox(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& box,
    const std::vector<AddressTake>& takes, AddressPlacement placement,
    CurveOptions curves, const std::vector<FileTake>& files,
    std::optional<QPointF> nodePosition)
{
  const auto [start, end] = spanOf(takes, files);
  if(end <= start)
    return false;
  const int64_t span = std::max(end - start, box.duration.defaultDuration().impl);
  placeInto(macro, box, takes, placement, curves, files, start, span, -start, nodePosition);
  return true;
}
}
