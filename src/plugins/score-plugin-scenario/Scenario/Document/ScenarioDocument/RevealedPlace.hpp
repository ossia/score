#pragma once
#include <Process/TimeValue.hpp>

#include <QPointer>

namespace Process
{
class ProcessModel;
}
namespace Scenario
{
class IntervalModel;

//! Something that was made and that the user should see: what is from `start` to `end`
//! in `interval`, in what `process` draws of it.
struct RevealedPlace
{
  QPointer<const IntervalModel> interval;
  //! Of `interval`. Null: the interval itself, as a box or a clip of what it is in
  QPointer<const Process::ProcessModel> process;
  TimeVal start{};
  TimeVal end{};
  //! How low it is in the process, from 0 to 1, then in pixels
  double y{};
  double offset{};
  //! In pixels. 0: all of the process
  double height{};
};
}
