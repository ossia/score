#pragma once
#include <Process/Dataflow/PortType.hpp>
#include <Process/TimeValue.hpp>

#include <score/plugins/Interface.hpp>
#include <score/plugins/InterfaceList.hpp>
#include <score/selection/Selection.hpp>

#include <QString>

#include <optional>
#include <score_plugin_scenario_export.h>

class QMenu;
namespace score
{
struct DocumentContext;
}
namespace Process
{
struct Context;
class ProcessModel;
}
namespace Scenario
{
class IntervalModel;
namespace Command
{
class Macro;
}

/**
 * @brief A process which can hold what is recorded, in intervals of its own.
 *
 * What records looks for one next to what it records before it makes a
 * process in the interval itself.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT TakeHost : public score::InterfaceBase
{
  SCORE_INTERFACE(TakeHost, "4a3f9c0e-9f0c-4d57-8f0a-9d3c7f5b2e61")
public:
  ~TakeHost() override;

  //! Whether `proc` can hold takes at all.
  [[nodiscard]] virtual bool
  matches(const Process::ProcessModel& proc) const noexcept = 0;
  //! Whether the user asked for the takes of such ports to go in `proc`.
  [[nodiscard]] virtual bool
  accepts(const Process::ProcessModel& proc, Process::PortType type) const noexcept = 0;
  //! As its own button does. Those that can say so to Process::RecordArm.
  virtual void arm(
      const Process::ProcessModel& proc, bool armed,
      const score::DocumentContext& ctx) const;

  struct Take
  {
    //! In the interval of the process
    TimeVal start;
    TimeVal length;
    //! What was recorded; if shorter than `length`, it repeats
    TimeVal content;
    //! What it was recorded from; empty when there are several
    QString source;
  };
  //! An empty interval, for the take, which starts at its beginning. Null if the
  //! process cannot play the take where it was played.
  [[nodiscard]] virtual const IntervalModel*
  makeInterval(Command::Macro& macro, const Process::ProcessModel& proc, Take take) const
      = 0;
  //! The take was placed in the interval.
  virtual void filled(Command::Macro& macro, const IntervalModel& interval) const;
};

class SCORE_PLUGIN_SCENARIO_EXPORT TakeHostList final
    : public score::InterfaceList<TakeHost>
{
public:
  ~TakeHostList() override;

  struct Found
  {
    const TakeHost* host{};
    const Process::ProcessModel* process{};
  };
  //! In `interval`.
  [[nodiscard]] Found
  find(const IntervalModel& interval, Process::PortType type) const noexcept;
  //! Null if it cannot hold takes.
  [[nodiscard]] const TakeHost* of(const Process::ProcessModel& proc) const noexcept;
};

//! Adds to the context menu of a process which can hold takes what records in
//! it.
class SCORE_PLUGIN_SCENARIO_EXPORT TakeHostMenu : public score::InterfaceBase
{
  SCORE_INTERFACE(TakeHostMenu, "b0f3e3d2-3a55-4f5e-9d7f-52c61b2f7a18")
public:
  ~TakeHostMenu() override;

  //! `date` is where the menu was opened, in the interval of the process.
  //! `selection` is what was selected before, if the click changed it.
  virtual void setupMenu(
      QMenu& menu, const Process::ProcessModel& host, TimeVal date,
      const std::optional<Selection>& selection, const Process::Context& ctx) const
      = 0;
  //! Same, for an interval that is not in a scenario, such as a clip.
  virtual void setupIntervalMenu(
      QMenu& menu, const IntervalModel& interval,
      const std::optional<Selection>& selection, const Process::Context& ctx) const
      = 0;
};

class SCORE_PLUGIN_SCENARIO_EXPORT TakeHostMenuList final
    : public score::InterfaceList<TakeHostMenu>
{
public:
  ~TakeHostMenuList() override;
};
}
