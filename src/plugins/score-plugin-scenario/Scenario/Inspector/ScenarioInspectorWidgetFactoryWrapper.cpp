// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ScenarioInspectorWidgetFactoryWrapper.hpp"

#include <Process/Process.hpp>

#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Inspector/Event/EventInspectorWidget.hpp>
#include <Scenario/Inspector/Interval/IntervalInspectorFactory.hpp>
#include <Scenario/Inspector/State/StateInspectorWidget.hpp>
#include <Scenario/Inspector/Summary/SummaryInspectorWidget.hpp>
#include <Scenario/Inspector/TimeSync/TimeSyncInspectorWidget.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>

namespace Scenario
{
ScenarioInspectorWidgetFactoryWrapper::~ScenarioInspectorWidgetFactoryWrapper() { }

QWidget* ScenarioInspectorWidgetFactoryWrapper::make(
    const InspectedObjects& sourceElements, const score::DocumentContext& doc,
    QWidget* parent) const
{
  ossia::hash_set<const IntervalModel*> intervals;
  ossia::hash_set<const TimeSyncModel*> timesyncs;
  ossia::hash_set<const EventModel*> events;
  ossia::hash_set<const StateModel*> states;

  if(sourceElements.empty())
    return nullptr;

  auto scenar = dynamic_cast<ScenarioInterface*>(sourceElements[0]->parent());
  auto abstr = safe_cast<const IdentifiedObjectAbstract*>(sourceElements[0]);

  for(auto elt : sourceElements)
  {
    if(auto st = qobject_cast<const StateModel*>(elt))
    {
      if(scenar)
      {
        if(auto ev = scenar->findEvent(st->eventId()))
        {
          auto tn = scenar->findTimeSync(ev->timeSync());
          if(!tn)
            continue;
          states.insert(st);
          events.insert(ev);
          timesyncs.insert(tn);
        }
      }
    }
    else if(auto ev = qobject_cast<const EventModel*>(elt))
    {
      if(scenar)
      {
        auto tn = scenar->findTimeSync(ev->timeSync());
        if(!tn)
          continue;
        events.insert(ev);
        timesyncs.insert(tn);
      }
    }
    else if(auto tn = qobject_cast<const TimeSyncModel*>(elt))
    {
      timesyncs.insert(tn);
    }
    else if(auto cstr = qobject_cast<const IntervalModel*>(elt))
    {
      intervals.insert(cstr);
    }
  }

  if(states.size() == 1 && intervals.empty())
    return new StateInspectorWidget{**states.begin(), doc, parent};
  if(events.size() == 1 && intervals.empty())
    return new EventInspectorWidget{**events.begin(), doc, parent};
  if(timesyncs.size() == 1 && intervals.empty())
    return new TimeSyncInspectorWidget{**timesyncs.begin(), doc, parent};

  if(intervals.size() == 1 && timesyncs.empty())
  {
    return IntervalInspectorFactory{}.make({*intervals.begin()}, doc, parent);
  }

  // The default InspectorWidgetBase needs one IdentifiedObject
  return new SummaryInspectorWidget{
      abstr, intervals, timesyncs, events, std::size_t(sourceElements.size()),
      doc,   parent};
}

bool ScenarioInspectorWidgetFactoryWrapper::update(
    QWidget* cur, const QList<const IdentifiedObjectAbstract*>& obj) const
{
  if(obj.size() <= 1)
    return false;
  // Several clips have an inspector of their own; several processes, an empty one
  if(!matches(obj) && !qobject_cast<const Process::ProcessModel*>(obj.front()))
    return false;

  auto w = qobject_cast<SummaryInspectorWidget*>(cur);
  if(!w)
    return false;

  auto& ctx = score::IDocument::documentContext(*obj.front());
  if(&ctx != &w->context())
    return false;

  w->update(obj);
  return true;
}

bool ScenarioInspectorWidgetFactoryWrapper::matches(
    const InspectedObjects& objects) const
{
  return std::any_of(objects.begin(), objects.end(), [](const QObject* obj) {
    return dynamic_cast<const StateModel*>(obj) || dynamic_cast<const EventModel*>(obj)
           || dynamic_cast<const TimeSyncModel*>(obj)
           || dynamic_cast<const IntervalModel*>(obj);
  });
}
}
