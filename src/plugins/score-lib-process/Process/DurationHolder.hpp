#pragma once
#include <Process/TimeValue.hpp>

#include <score_lib_process_export.h>

#include <functional>

class QObject;
namespace Process
{
//! What a process lasts for: an interval, that may go on past the duration it
//! gives to its processes when it is flexible.
class SCORE_LIB_PROCESS_EXPORT DurationHolder
{
public:
  virtual ~DurationHolder();

  //! Infinite if only something else ends it
  virtual TimeVal latestEnd() const noexcept = 0;
  virtual void
  onLatestEndChanged(const QObject& receiver, std::function<void()> f) const = 0;
};
}
