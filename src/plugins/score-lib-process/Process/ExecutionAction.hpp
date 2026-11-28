#pragma once
#include <score/plugins/Interface.hpp>
#include <score/plugins/InterfaceList.hpp>

#include <ossia/audio/audio_tick.hpp>

#include <score_lib_process_export.h>

namespace ossia
{
class time_interval;
}
namespace Execution
{
class SCORE_LIB_PROCESS_EXPORT ExecutionAction : public score::InterfaceBase
{
  SCORE_INTERFACE(ExecutionAction, "1b08ebd8-4a5a-44a9-a448-3e90d7faf18a")
public:
  virtual ~ExecutionAction();
  virtual void startTick(const ossia::audio_tick_state& st);
  virtual void endTick(const ossia::audio_tick_state& st);
  //! After startTick: the score does not advance during this tick (a
  //! count-in before playback). Only asked when no external transport drives
  //! the execution. Audio thread.
  virtual bool holds() const noexcept;

  //! Around the ticks of an execution, which runs `root`: startTick / endTick
  virtual void beforeTick(const ossia::audio_tick_state& st, ossia::time_interval& root);
  virtual void afterTick(const ossia::audio_tick_state& st, ossia::time_interval& root);
};

class SCORE_LIB_PROCESS_EXPORT ExecutionActionList final
    : public score::InterfaceList<ExecutionAction>
{
public:
  ~ExecutionActionList();
};
}
