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

class SCORE_PLUGIN_SCENARIO_TEST_EXPORT IntervalDropHandlerList final
    : public score::InterfaceList<IntervalDropHandler>
{
public:
  ~IntervalDropHandlerList() override;

  bool canDrop(
      const score::DocumentContext& ctx, const Scenario::IntervalModel&,
      const QMimeData& mime) const;

  bool drop(
      const score::DocumentContext& ctx, const Scenario::IntervalModel&, QPointF pos,
      const QMimeData& mime) const;
};
}
