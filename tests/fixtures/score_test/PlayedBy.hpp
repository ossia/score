#pragma once
#include <Process/Process.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>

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
}
