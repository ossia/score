#pragma once
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <stdexcept>
#include <vector>

namespace score::test
{
//! What the content of a clip plays, without the nodes of its inputs and outputs
inline std::vector<Process::ProcessModel*>
played_by(const Scenario::IntervalModel& content)
{
  std::vector<Process::ProcessModel*> res;
  for(auto& p : content.processes)
    if(!p.madeByParent())
      res.push_back(&p);
  return res;
}

//! Without the cables to the nodes of the outputs of the clips and of the graphs
inline int cables_outside(
    const Scenario::ScenarioDocumentModel& model, const score::DocumentContext& ctx)
{
  int res = 0;
  for(auto& cable : model.cables)
  {
    const auto sink = cable.sink().try_find(ctx);
    const auto to
        = sink ? qobject_cast<const Process::ProcessModel*>(sink->parent()) : nullptr;
    res += !(to && to->madeByParent());
  }
  return res;
}

//! How many processes a graph has, without those nodes
inline int added_in(const score::EntityMap<Process::ProcessModel, true>& children)
{
  int res = 0;
  for(auto& p : children)
    res += !p.madeByParent();
  return res;
}

//! The first of them
inline auto& first_in(auto& children)
{
  for(auto& p : children)
    if(!p.madeByParent())
      return p;
  throw std::runtime_error("empty");
}
}
