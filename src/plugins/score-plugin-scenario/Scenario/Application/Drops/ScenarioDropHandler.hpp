#pragma once
#include <Process/TimeValue.hpp>
#include <Process/ZoomHelper.hpp>

#include <Scenario/Palette/ScenarioPoint.hpp>

#include <score/model/Identifier.hpp>
#include <score/plugins/Interface.hpp>
#include <score/plugins/InterfaceList.hpp>
#include <score/selection/Selection.hpp>

#include <QMimeData>
#include <QPointF>

#include <score_plugin_scenario_export.h>

#include <functional>
#include <optional>

namespace score
{
struct DocumentContext;
}
namespace Scenario
{
class StateModel;
class ProcessModel;
class ScenarioPresenter;
class TimeSyncModel;
namespace Command
{
class Macro;
}

//! Whether the modifiers held during a drop ask for a start-on-play trigger
SCORE_PLUGIN_SCENARIO_EXPORT bool dropStartsOnPlay() noexcept;
SCORE_PLUGIN_SCENARIO_EXPORT bool dropStartsOnPlay(Qt::KeyboardModifiers) noexcept;

//! Enable the trigger and start-on-play, like a double-click in a scenario does
SCORE_PLUGIN_SCENARIO_EXPORT void
addStartOnPlayTrigger(Command::Macro& m, const TimeSyncModel& ts);

struct MagneticStates
{
  Scenario::StateModel* horizontal{};
  Scenario::StateModel* vertical{};
  bool magnetic{};
};

MagneticStates magneticStates(
    MagneticStates cur, Scenario::Point pt, const Scenario::ScenarioPresenter& pres);

class ScenarioPresenter;
class SCORE_PLUGIN_SCENARIO_EXPORT DropHandler : public score::InterfaceBase
{
  SCORE_INTERFACE(DropHandler, "ce1c5b6c-fe4c-416f-877c-eae642a1413a")
public:
  ~DropHandler() override;

  // Returns false if not handled.
  virtual bool
  dragEnter(const Scenario::ScenarioPresenter&, QPointF pos, const QMimeData& mime);

  virtual bool
  dragMove(const Scenario::ScenarioPresenter&, QPointF pos, const QMimeData& mime);

  virtual bool
  dragLeave(const Scenario::ScenarioPresenter&, QPointF pos, const QMimeData& mime);

  virtual bool canDrop(const QMimeData& mime) const noexcept;

  virtual bool
  drop(const Scenario::ScenarioPresenter&, QPointF pos, const QMimeData& mime)
      = 0;
};

class SCORE_PLUGIN_SCENARIO_EXPORT GhostIntervalDropHandler : public DropHandler
{
public:
  ~GhostIntervalDropHandler() override;

protected:
  std::vector<QString> m_acceptableMimeTypes;
  std::vector<QString> m_acceptableSuffixes;

  MagneticStates m_magnetic{};

private:
  bool dragEnter(const Scenario::ScenarioPresenter&, QPointF pos, const QMimeData& mime)
      final override;
  bool dragMove(const Scenario::ScenarioPresenter&, QPointF pos, const QMimeData& mime)
      final override;
  bool dragLeave(const Scenario::ScenarioPresenter&, QPointF pos, const QMimeData& mime)
      final override;
};

class SCORE_PLUGIN_SCENARIO_TEST_EXPORT DropHandlerList final
    : public score::InterfaceList<DropHandler>
{
public:
  ~DropHandlerList() override;

  bool
  dragEnter(const ScenarioPresenter& scen, QPointF pos, const QMimeData& mime) const;
  bool dragMove(const ScenarioPresenter& scen, QPointF pos, const QMimeData& mime) const;
  bool dragLeave(const ScenarioPresenter&, QPointF pos, const QMimeData& mime) const;
  bool drop(const ScenarioPresenter& scen, QPointF pos, const QMimeData& mime) const;
};

class IntervalModel;
class SCORE_PLUGIN_SCENARIO_EXPORT IntervalDropHandler : public score::InterfaceBase
{
  SCORE_INTERFACE(IntervalDropHandler, "b9f3efc0-b906-487a-ac49-87924edd2cff")
public:
  ~IntervalDropHandler() override;

  //! Whether drop has something to do with these data. It shows what can be
  //! dropped where during a drag: no UI, no change, and no more I/O than the
  //! head of the files.
  virtual bool canDrop(
      const score::DocumentContext& ctx, const Scenario::IntervalModel&,
      const QMimeData& mime) const;

  // Returns false if not handled.
  virtual bool drop(
      const score::DocumentContext& ctx, const Scenario::IntervalModel&, QPointF pos,
      const QMimeData& mime)
      = 0;
};

//! What is dropped on an interval can become something else than processes in it,
//! which has a place in time.
class SCORE_PLUGIN_SCENARIO_EXPORT IntervalFileDrop : public score::InterfaceBase
{
  SCORE_INTERFACE(IntervalFileDrop, "64e8385d-cef6-4755-9241-1b7654eab4c8")
public:
  ~IntervalFileDrop() override;

  //! Asked before anything is made of them. True ends the drop: something else
  //! was made, or the user gave up. \p date: where in the interval they fell.
  virtual bool drop(
      const score::DocumentContext& ctx, const Scenario::IntervalModel& interval,
      const QMimeData& mime, TimeVal date) const
      = 0;

  //! What fills the box that a drop in a scenario makes
  struct BoxContent
  {
    TimeVal duration;
    QString name;
    //! Returns what is selected then. Empty: the user gave up.
    std::function<Selection(Command::Macro&, const IntervalModel&)> make;
  };
  //! The same for a drop in a scenario. Nothing if it makes processes. \p receiver
  //! can go away while the user is asked.
  virtual std::optional<BoxContent> inNewBox(
      const score::DocumentContext& ctx, const QObject& receiver,
      const QMimeData& mime) const;
};

class SCORE_PLUGIN_SCENARIO_EXPORT IntervalFileDropList final
    : public score::InterfaceList<IntervalFileDrop>
{
public:
  ~IntervalFileDropList() override;
};

class SCORE_PLUGIN_SCENARIO_TEST_EXPORT IntervalDropHandlerList final
    : public score::InterfaceList<IntervalDropHandler>
{
public:
  ~IntervalDropHandlerList() override;

  bool canDrop(
      const score::DocumentContext& ctx, const Scenario::IntervalModel&,
      const QMimeData& mime) const;

  //! \p date: where in the interval it falls, for what has a place in time.
  bool drop(
      const score::DocumentContext& ctx, const Scenario::IntervalModel&, QPointF pos,
      const QMimeData& mime, TimeVal date = TimeVal::zero()) const;
};

//! Where something dropped at \p x on an interval goes, on the grid of the view.
[[nodiscard]] TimeVal dateOfDrop(
    const score::DocumentContext& ctx, const IntervalModel& interval, double x,
    ZoomRatio zoom);
}
