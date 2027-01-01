#include "PlaceAddressTakes.hpp"

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/NodeItemGeometry.hpp>
#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/command/Dispatchers/RuntimeDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/tools/FilePath.hpp>

#include <QMimeData>
#include <QUrl>

#include <Automation/AutomationModel.hpp>
#include <Automation/Commands/InitAutomation.hpp>
#include <Media/Commands/ChangeAudioFile.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Messages/MessagesCommands.hpp>
#include <Messages/MessagesEdit.hpp>
#include <Recording/Takes/RecordedValues.hpp>

#include <ossia/detail/hash_map.hpp>
#include <ossia/network/dataspace/dataspace.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace Recording
{
QPointF takeNodePosition(const Scenario::IntervalModel& box, std::optional<QPointF> asked)
{
  if(asked)
    return freeNodePosition(box, *asked);
  return freeNodePosition(box, Scenario::newProcessPositionInColumn(box, takeNodeSize));
}

QPointF freeNodePosition(
    const Scenario::IntervalModel& box, QPointF wanted, QSizeF size,
    const Process::ProcessModel* ignore)
{
  // As any process created in the node view: below what is in the way. The
  // title and the frame are drawn above the position of a node.
  constexpr double above = Process::NodeItemGeometry::TitleHeight + 4.;
  const auto top = Scenario::freeProcessPositionBelow(
      box, {wanted.x(), wanted.y() - above}, {size.width(), size.height() + above},
      ignore);
  return {top.x(), top.y() + above};
}

void setupTake(
    Scenario::Command::Macro& macro, Process::ProcessModel& take,
    const Process::ProcessDropHandler::ProcessDrop& drop, const QString& file)
{
  // ChangeAudioFile, which a drop submits, fits the box of a sound that is alone
  // in it to the file and moves what comes after
  if(auto* sound = qobject_cast<Media::Sound::ProcessModel*>(&take);
     sound && file.endsWith(QStringLiteral(".wav"), Qt::CaseInsensitive))
  {
    macro.submit(new Media::SetSoundFile{
        *sound, score::relativizeFilePath(
                    file, score::IDocument::documentContext(*sound))});
    return;
  }
  score::Dispatcher_T disp{macro};
  if(drop.setup)
    drop.setup(take, disp);
}

namespace
{
//! Where the next process goes in the node view: from where the menu opened,
//! clear of the others, or where new processes go
struct Placer
{
  std::optional<QPointF> pos;
  //! Where the last one went: the next goes under it. Searching from the top
  //! of the box again for each would go past all the takes placed so far.
  std::optional<QPointF> last;
  Process::ProcessModel* operator()(
      Scenario::Command::Macro& macro, const Scenario::IntervalModel& box,
      const Process::ProcessData& data)
  {
    const QPointF at = last ? freeNodePosition(box, *last) : takeNodePosition(box, pos);
    auto* p = macro.createProcessInNewSlot(box, data, at);
    if(p)
      last = p->position();
    return p;
  }
};

void placeAutomations(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& box,
    const AddressTake& take, int components, int64_t start, int64_t end,
    int64_t offset, CurveOptions curves, Placer& place)
{
  // Each value gone through once, not once per number
  const auto counts = numberCounts(take.events);
  for(int c = 0; c < components; c++)
  {
    auto curve = curveOf(take.events, counts, c, start, end, curves);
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
    Placer& place)
{
  Messages::Change content;
  std::size_t count = 0;
  for(const auto* t : takes)
    count += t->events.size();
  if(count == 0)
    return;

  std::vector<Messages::TimedMessage> messages;
  messages.reserve(count);
  ossia::hash_map<State::Address, int32_t> lanes;
  for(const auto* t : takes)
  {
    const auto [it, added]
        = lanes.try_emplace(t->address, int32_t(content.lanesAdded.size()));
    const int32_t id = it->second;
    if(added)
      content.lanesAdded.emplace_back(
          id, Messages::Lane{
                  .address = State::AddressAccessor{t->address},
                  .id = id,
                  .kind = Messages::defaultKind(t->events.front().value)});
    for(const auto& e : t->events)
      messages.push_back({TimeVal{std::max<int64_t>(0, e.date - start)}, e.value, id});
  }
  std::ranges::stable_sort(messages, {}, &Messages::TimedMessage::date);
  content.added.reserve(count);
  for(auto& m : messages)
    content.added.emplace_back(int64_t(content.added.size()), std::move(m));

  auto* proc = place(
      macro, box,
      Process::ProcessData{Metadata<ConcreteKey_k, Messages::ProcessModel>::get(), {}, {}});
  if(!proc)
    return;
  if(offset != 0)
    macro.submit(new Process::SetStartOffset{*proc, TimeVal{offset}});
  macro.submit(new Messages::EditMessages{
      *safe_cast<Messages::ProcessModel*>(proc), std::move(content)});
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
  if(placement == AddressPlacement::Automations)
  {
    std::vector<State::Address> addresses;
    addresses.reserve(takes.size());
    for(const auto& t : takes)
      addresses.push_back(t.address);
    macro.keepValuesAround(box, addresses);
  }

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
  placeMessages(macro, box, as_messages, origin, offset, place);

  // The files as their drop makes them, each from where it was recorded
  if(!files.empty())
  {
    const auto& handlers = score::AppContext().interfaces<Process::ProcessDropHandlerList>();
    for(const auto& f : files)
    {
      QMimeData mime;
      mime.setUrls({QUrl::fromLocalFile(f.file)});
      for(auto& d : handlers.getDrop(mime, box.context()))
      {
        auto* p = place(macro, box, d.creation);
        if(!p)
          continue;
        setupTake(macro, *p, d, f.file);
        macro.submit(new Process::SetLoop{*p, false});
        macro.submit(
            new Process::SetStartOffset{*p, TimeVal{offset + origin - f.startDate}});
      }
    }
  }
}
}

double heightAfter(const Scenario::ProcessModel& scenario, const Scenario::StateModel& state)
{
  double y = state.heightPercentage();
  if(!state.nextInterval())
    return y;
  for(const auto& id : Scenario::parentEvent(state, scenario).states())
    if(auto it = scenario.states.find(id); it != scenario.states.end())
      y = std::max(y, it->heightPercentage());
  return std::min(0.95, y + 0.1);
}

namespace
{
//! Whether playing the scenario gets to the event by itself or by a trigger
bool isReached(
    const Scenario::ProcessModel& scenario, const Scenario::EventModel& event,
    ossia::hash_map<Id<Scenario::TimeSyncModel>, bool>& known)
{
  const auto& sync = scenario.timeSyncs.at(event.timeSync());
  const auto [it, added] = known.try_emplace(sync.id(), false);
  if(!added)
    return it->second;
  bool reached = sync.id() == scenario.startTimeSync().id() || sync.active();
  for(const auto& ev : sync.events())
  {
    if(reached)
      break;
    for(const auto& st : scenario.events.at(ev).states())
      if(const auto& previous = scenario.states.at(st).previousInterval())
      {
        const auto& from = scenario.intervals.at(*previous).startState();
        reached = isReached(scenario, Scenario::parentEvent(scenario.states.at(from), scenario), known);
        if(reached)
          break;
      }
  }
  known[sync.id()] = reached;
  return reached;
}
}

Scenario::IntervalModel& createLinkedBox(
    Scenario::Command::Macro& macro, const Scenario::ProcessModel& scenario,
    TimeVal start, TimeVal end, double y)
{
  // The state before it that is the nearest in time, then in height
  const Scenario::StateModel* from{};
  TimeVal fromDate{};
  ossia::hash_map<Id<Scenario::TimeSyncModel>, bool> known;
  for(const auto& st : scenario.states)
  {
    const auto& ev = Scenario::parentEvent(st, scenario);
    const auto date = ev.date();
    if(date > start || (from && date < fromDate))
      continue;
    if(from && date == fromDate
       && std::abs(st.heightPercentage() - y) >= std::abs(from->heightPercentage() - y))
      continue;
    if(!isReached(scenario, ev, known))
      continue;
    from = &st;
    fromDate = date;
  }
  if(!from)
    return macro.createBox(scenario, start, end, y);

  // Of its event, not itself: an interval from it would bring what is before
  // it to the height of the box
  from = &macro.createState(scenario, from->eventId(), y);
  if(fromDate < start)
  {
    const auto& lead = macro.createIntervalAfter(scenario, from->id(), {start, y});
    from = &scenario.states.at(lead.endState());
  }
  return macro.createIntervalAfter(scenario, from->id(), {end, y});
}

Scenario::IntervalModel* placeAddressTakes(
    Scenario::Command::Macro& macro, const Scenario::ProcessModel& scenario, double y,
    const std::vector<AddressTake>& takes, AddressPlacement placement,
    CurveOptions curves, const std::vector<FileTake>& files)
{
  const auto [start, end] = spanOf(takes, files);
  if(end <= start)
    return nullptr;
  auto& box = createLinkedBox(macro, scenario, TimeVal{start}, TimeVal{end}, y);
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
    first = &macro.createState(scenario, ev->id(), heightAfter(scenario, state));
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
    std::optional<QPointF> nodePosition, bool atStart)
{
  const auto [start, end] = spanOf(takes, files);
  if(end <= start)
    return false;
  const int64_t span = std::max(end - start, box.duration.defaultDuration().impl);
  placeInto(
      macro, box, takes, placement, curves, files, start, span, atStart ? 0 : -start,
      nodePosition);
  return true;
}
}
