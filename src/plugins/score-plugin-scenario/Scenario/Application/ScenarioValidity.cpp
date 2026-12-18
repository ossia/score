// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ScenarioValidity.hpp"

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/TimeValueSerialization.hpp>

#include <Curve/CurveModel.hpp>

#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/model/Component.hpp>
#include <score/model/ModelMetadata.hpp>
#include <score/selection/Selectable.hpp>
#include <score/tools/MapCopy.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>
namespace Scenario
{

ScenarioValidityChecker::~ScenarioValidityChecker() { }

namespace
{
//! How many elements list an id, each counted once, and the last of them.
//! A list may repeat an id (a time sync adds an event without looking, a
//! loaded document keeps its lists as they were saved): what matters is which
//! elements list it, as the check always did.
template <typename T>
struct Owner
{
  int count{};
  Id<T> last;
  //! The entries of an element are added one after the other.
  void add(const Id<T>& id)
  {
    if(count == 0 || last != id)
    {
      count++;
      last = id;
    }
  }
  //! Exactly one element lists it: `id`.
  bool only(const Id<T>& id) const noexcept { return count == 1 && last == id; }
};

//! What cannot own a process, so neither a scenario, most frequent first:
//! the components and selection state of every model, the ports and their
//! controls, the metadata, the cables, a curve's segments and points. Any
//! other object may: a process holds processes (an interval its processes, a
//! state its state processes, a Nodal process its nodes...), at any depth.
bool cannotOwnProcess(const QMetaObject& mo) noexcept
{
  return &mo == &Selectable::staticMetaObject
         || mo.inherits(&score::Component::staticMetaObject)
         || mo.inherits(&Process::Port::staticMetaObject)
         || &mo == &score::ModelMetadata::staticMetaObject
         || &mo == &Process::Cable::staticMetaObject
         || mo.inherits(&Curve::Model::staticMetaObject);
}

// Runs twice per command, over the whole document: what cannot own a process
// is not walked.
void findScenarios(const QObject& obj, std::vector<Scenario::ProcessModel*>& out)
{
  for(QObject* child : obj.children())
  {
    const auto& mo = *child->metaObject();
    if(cannotOwnProcess(mo))
      continue;
    // Scenario::ProcessModel is final
    if(&mo == &Scenario::ProcessModel::staticMetaObject)
      out.push_back(static_cast<Scenario::ProcessModel*>(child));
    findScenarios(*child, out);
  }
}
}

bool ScenarioValidityChecker::validate(const score::DocumentContext& ctx)
{
  static std::vector<Scenario::ProcessModel*> scenars;
  scenars.clear();
  findScenarios(ctx.document.model(), scenars);
  for(auto scenar : scenars)
  {
    checkValidity(*scenar);
  }

#if 0
  auto ports = ctx.document.model().findChildren<Process::Port*>();
  ossia::flat_set<int> known_cable_ids;
  known_cable_ids.reserve(16);
  for(auto& port : ports)
  {
    known_cable_ids.clear();
    for(auto& cable : port->cables())
    {
      int id = cable.unsafePath().vec().back().id();
      SCORE_ASSERT(!known_cable_ids.contains(id));
    }
  }
#endif
  return true;
}

void ScenarioValidityChecker::checkValidity(const ProcessModel& scenar)
{
  using namespace ossia;

  for(const IntervalModel& interval : scenar.intervals)
  {
    auto ss = scenar.findState(interval.startState());
    SCORE_ASSERT(ss);
    auto es = scenar.findState(interval.endState());
    SCORE_ASSERT(es);

    SCORE_ASSERT(ss != es);

    SCORE_ASSERT(ss->nextInterval() == interval.id());
    SCORE_ASSERT(es->previousInterval() == interval.id());

    {
      auto sev = scenar.findEvent(ss->eventId());
      SCORE_ASSERT(sev);
      auto eev = scenar.findEvent(es->eventId());
      SCORE_ASSERT(eev);

      SCORE_ASSERT(sev != eev);
      {
        auto stn = scenar.findTimeSync(sev->timeSync());
        SCORE_ASSERT(stn);
        auto etn = scenar.findTimeSync(eev->timeSync());
        SCORE_ASSERT(etn);

        SCORE_ASSERT(stn != etn);
      }
    }

    auto& dur = interval.duration;
    SCORE_ASSERT(dur.defaultDuration() >= 0_tv);

    SCORE_ASSERT(!dur.minDuration().infinite());
    // SCORE_ASSERT(dur.minDuration() >= 0_tv);
    SCORE_ASSERT(dur.minDuration() <= dur.maxDuration());
    SCORE_ASSERT((dur.defaultDuration() <= dur.maxDuration()) || dur.isMaxInfinite());

    for(auto& slot : interval.smallView())
    {
      if(!slot.nodal)
      {
        bool missing_processes{};
        for(auto& proc : slot.processes)
        {
          auto it = interval.processes.find(proc);
          if(it == interval.processes.end())
          {
            missing_processes = true;
          }
        }

        if(missing_processes)
        {
          const_cast<Scenario::IntervalModel&>(interval).clearSmallView();
          break;
        }
        else
        {
          SCORE_ASSERT(slot.frontProcess);
          SCORE_ASSERT(ossia::contains(slot.processes, *slot.frontProcess));
        }
      }
      else
      {
        SCORE_ASSERT(!slot.frontProcess);
      }
    }

    auto defaultDur = dur.defaultDuration();
    auto startStateDate = Scenario::startEvent(interval, scenar).date();
    auto endStateDate = Scenario::endEvent(interval, scenar).date();
    if(!interval.graphal())
    {
      // If reloading an old score:
      // (((endStateDate - startStateDate) - defaultDur) == TimeVal{1})

      if((endStateDate - startStateDate) != defaultDur)
      {
        if(endStateDate.impl <= startStateDate.impl
           || interval.duration.defaultDuration().impl == 0)
          const_cast<IntervalModel&>(interval).setGraphal(true);
        else
          IntervalDurations::Algorithms::changeAllDurations(
              const_cast<IntervalModel&>(interval), endStateDate - startStateDate);
      }
      //SCORE_ASSERT((endStateDate - startStateDate) == defaultDur);
    }
    /*
    if (dur.isRigid())
    {
      SCORE_ASSERT(dur.minDuration() == dur.defaultDuration());
      SCORE_ASSERT(dur.maxDuration() == dur.defaultDuration());
    }
    else
    {
      if (dur.isMinNull())
      {
      }
      if (dur.isMaxInfinite())
      {
      }
    }
    */
  }

  // Which events list each state, and which time syncs list each event, in
  // one pass: this runs twice per command over every scenario, and searching
  // the lists of all the events for every state would be quadratic in the size
  // of the scenario. The tables are this scenario's, sized for it: a small
  // scenario does not pay for a large one checked before it, and a check
  // started while this one runs (by an observer of the removal of a state
  // below) does not change them.
  ossia::hash_map<Id<StateModel>, Owner<EventModel>> state_owners;
  ossia::hash_map<Id<EventModel>, Owner<TimeSyncModel>> event_owners;
  state_owners.reserve(scenar.states.size());
  event_owners.reserve(scenar.events.size());
  for(const EventModel& event : scenar.events)
    for(auto& state : event.states())
      state_owners[state].add(event.id());
  for(const TimeSyncModel& tn : scenar.timeSyncs)
    for(auto& event : tn.events())
      event_owners[event].add(tn.id());

  std::vector st = shallow_copy(scenar.states);
  for(StateModel* sstate : st)
  {
    auto& state = *sstate;
    if(auto ev = scenar.findEvent(state.eventId()))
    {
      SCORE_ASSERT(ev);
      auto owner = state_owners.find(state.id());
      SCORE_ASSERT(owner != state_owners.end() && owner->second.only(ev->id()));

      if(state.previousInterval())
      {
        auto cst = scenar.findInterval(*state.previousInterval());
        SCORE_ASSERT(cst);
        SCORE_ASSERT(cst->endState() == state.id());
      }

      if(state.nextInterval())
      {
        auto cst = scenar.findInterval(*state.nextInterval());
        SCORE_ASSERT(cst);
        SCORE_ASSERT(cst->startState() == state.id());
      }
    }
    else
    {
      const_cast<Scenario::ProcessModel&>(scenar).states.remove(state);
    }
  }

  for(const EventModel& event : scenar.events)
  {
    auto tn = scenar.findTimeSync(event.timeSync());
    SCORE_ASSERT(tn);
    auto owner = event_owners.find(event.id());
    SCORE_ASSERT(owner != event_owners.end() && owner->second.only(tn->id()));
    SCORE_ASSERT(tn->date().impl == event.date().impl);

    SCORE_ASSERT(!event.states().empty());
    for(auto& state : event.states())
    {
      auto st = scenar.findState(state);
      SCORE_ASSERT(st);
      /*
      if(st->eventId() != event.id())
      {
          st->setEventId(event.id());
      }*/
      SCORE_ASSERT(st->eventId() == event.id());
    }
  }

  for(const TimeSyncModel& tn : scenar.timeSyncs)
  {
    SCORE_ASSERT(tn.date().impl >= 0);
    SCORE_ASSERT(!tn.events().empty());
    for(auto& event : tn.events())
    {
      auto ev = scenar.findEvent(event);
      SCORE_ASSERT(ev);
      SCORE_ASSERT(ev->timeSync() == tn.id());
    }
  }

  // Start event validation
  auto& startEvent = scenar.startEvent();
  for(auto& state : startEvent.states())
  {
    if(auto itv = scenar.state(state).previousInterval())
    {
      auto& i = scenar.interval(*itv);
      if(!i.graphal())
      {
        qDebug() << "Invalid interval: " << i.metadata().getName()
                 << i.metadata().getLabel() << i.id_val();
        i.setGraphal(true);
      }
    }
  }
}
}
