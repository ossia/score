#pragma once
#include <State/Message.hpp>

#include <Process/Scene/Scene.hpp>

#include <score_plugin_scenario_export.h>

#include <QColor>
#include <QString>

#include <functional>
#include <optional>
#include <vector>

class QMenu;
class QObject;
class QPainter;
class QRectF;
namespace Process
{
class Inlet;
class ControlInlet;
struct PatternRef;
struct SceneFollow;
}
namespace score
{
struct DocumentContext;
}
namespace Scenario
{
class IntervalModel;

struct SceneSource
{
  const IntervalModel* interval{};
  const Process::SceneSettings* settings{};

  explicit operator bool() const noexcept { return interval != nullptr; }
};

//! The scenes an interval plays: its own, or those of its closest parent that does not
//! play those of its parents. Empty if that one has none.
SCORE_PLUGIN_SCENARIO_EXPORT
SceneSource closestParentWithScenes(const IntervalModel& interval) noexcept;
//! Same, from any object of the document: a process, an inlet, a state...
SCORE_PLUGIN_SCENARIO_EXPORT
SceneSource closestParentWithScenes(const QObject& object) noexcept;
//! Where a scene is added for an interval: in the one whose scenes it plays, or in itself
//! if there is none.
SCORE_PLUGIN_SCENARIO_EXPORT
const IntervalModel& sceneLevel(const IntervalModel& interval) noexcept;
//! Whether the object plays the scenes of this interval, or would if it had some.
SCORE_PLUGIN_SCENARIO_EXPORT
bool isInScenesOf(const QObject& object, const IntervalModel& interval) noexcept;

//! The interval whose scenes this address launches: that of
//! score:/intervals/<name>/scene/launch
SCORE_PLUGIN_SCENARIO_EXPORT
const IntervalModel*
launchedInterval(const State::Address& a, const score::DocumentContext& ctx);

//! The interval is stretched: its markers follow. They are where `before` has
//! them, times the factor.
SCORE_PLUGIN_SCENARIO_EXPORT
void scaleSceneMarkers(
    IntervalModel& interval, std::vector<Process::SceneMarker> before, double factor);
SCORE_PLUGIN_SCENARIO_EXPORT
void scaleSceneMarkers(IntervalModel& interval, double factor);

//! What launches a scene of the interval, for a state. Empty if there is no such
//! scene.
SCORE_PLUGIN_SCENARIO_EXPORT
State::MessageList
launchMessages(const IntervalModel& interval, const Id<Process::Scene>& scene);

//! "0: Verse", "0: Verse > 1: Chorus": the scene that plays and the one that waits, or
//! "3 scenes" when there is neither. Empty if the interval has no scenes.
SCORE_PLUGIN_SCENARIO_EXPORT
QString sceneStatusText(const IntervalModel& interval);
//! Same in full, with who launched them.
SCORE_PLUGIN_SCENARIO_EXPORT
QString sceneStatusHelp(const IntervalModel& interval);

//! What the interface calls the first marker at this date or after it: "3: Chorus at
//! 33.1". Empty if there is none.
SCORE_PLUGIN_SCENARIO_EXPORT
QString sceneMarkerText(const IntervalModel& interval, const TimeVal& from);

//! Where the interval plays, in its own time
SCORE_PLUGIN_SCENARIO_EXPORT
TimeVal playDate(const IntervalModel& interval);

//! Asks for a scene as someone does with the mouse. An interval that is over starts again
//! with it, when a launch of the scene would happen. Nothing if the document does not play.
SCORE_PLUGIN_SCENARIO_EXPORT
void launchScene(const IntervalModel& interval, int index);

//! Same, and if the document does not play, the interval starts with it, from its beginning.
SCORE_PLUGIN_SCENARIO_EXPORT
void launchOrStartScene(const IntervalModel& interval, int index);

//! What is around an object plays: from its beginning if it was stopped, or on if it
//! was paused.
SCORE_PLUGIN_SCENARIO_EXPORT
void playAround(const QObject& object);
enum class Coming : uint8_t
{
  Playing,
  //! It is still to come, or can be launched
  Later,
  //! It has played, or was left out, in a scenario that still plays: it can start again.
  Over,
  //! What it is in is over
  Never
};
//! While the document plays. What waits for the interval to start is only shown as long as
//! that can happen.
SCORE_PLUGIN_SCENARIO_EXPORT Coming coming(const IntervalModel& interval);

//! The interval plays from a marker, once it gets to what a launch of its scene waits
//! for, or to this `rate`.
SCORE_PLUGIN_SCENARIO_EXPORT
void playFromMarker(
    const IntervalModel& interval, const Process::SceneMarker& marker,
    std::optional<double> rate = {},
    Process::SceneAsker asker = Process::SceneAsker::Interface);

//! Among the markers of a scene, from where the interval plays
enum class SceneMove : uint8_t
{
  First,
  Previous,
  Next,
  Nearest
};
//! Nothing if there is none that way
SCORE_PLUGIN_SCENARIO_EXPORT
std::optional<Process::SceneMarker> markerOf(
    const IntervalModel& interval, const Id<Process::Scene>& scene, SceneMove move);
//! "Launch and move to", for a scene that has a marker
SCORE_PLUGIN_SCENARIO_EXPORT
void addLaunchAndMove(
    QMenu& menu, const IntervalModel& interval, const Id<Process::Scene>& scene);

//! Same: what waits is not launched.
SCORE_PLUGIN_SCENARIO_EXPORT
void cancelScene(const IntervalModel& interval);

//! The markers start their scenes, or nothing: also for when the interval plays.
SCORE_PLUGIN_SCENARIO_EXPORT
void followMarkers(const IntervalModel& interval, bool follows);
//! They do, and the scene of the last one plays.
SCORE_PLUGIN_SCENARIO_EXPORT
void backToTimeline(const IntervalModel& interval);

//! What a launch waits for when neither it nor its scene say it.
SCORE_PLUGIN_SCENARIO_EXPORT
double sceneQuantization(const IntervalModel& interval);
//! What a launch of this scene of the interval waits for when nothing else is said.
SCORE_PLUGIN_SCENARIO_EXPORT
double sceneQuantization(const IntervalModel& interval, const Process::Scene& scene);
//! In seconds: less than this after its grid point, a launch does not wait.
SCORE_PLUGIN_SCENARIO_EXPORT
double sceneLateTolerance(const IntervalModel& interval, const Process::Scene& scene);

//! The pattern of the scene that waits for the interval to play. -1: none
SCORE_PLUGIN_SCENARIO_EXPORT
int waitingPattern(const Process::ControlInlet& inlet);

//! Calls f when the scene that plays around an object, or the one that waits, may
//! have changed.
SCORE_PLUGIN_SCENARIO_EXPORT
void onSceneStatusChanged(
    const QObject& object, const QObject& receiver, std::function<void()> f);

//! Calls f when the scenes that an object plays in may have changed.
SCORE_PLUGIN_SCENARIO_EXPORT
void onScenesChanged(
    const QObject& object, const QObject& receiver, std::function<void()> f);

//! Whether the scenes around an inlet set it.
SCORE_PLUGIN_SCENARIO_EXPORT
bool followsScenes(const Process::Inlet& inlet) noexcept;
//! What the sign of an object that can follow the scenes shows
enum class FollowSign : uint8_t
{
  //! There are none
  None,
  On,
  Off,
  //! A cable or an address chooses instead
  Set
};
SCORE_PLUGIN_SCENARIO_EXPORT
FollowSign followSign(const Process::Inlet& inlet) noexcept;
SCORE_PLUGIN_SCENARIO_EXPORT
QString followHelp(const Process::Inlet& inlet);
//! What an inlet that chooses a pattern has to follow once its patterns are
//! edited, as Process::followPatterns says. Empty: the same
SCORE_PLUGIN_SCENARIO_EXPORT
std::optional<Process::SceneFollow> followEditedPatterns(
    const Process::ControlInlet& inlet, const std::vector<Process::PatternRef>& after);

//! A scene, as shown beside the pattern it plays.
struct PatternScene
{
  //! As in Process::sceneText
  QString text;
  QColor color;
  int index{};
};
//! For each pattern an inlet chooses among, the scenes that play it now.
SCORE_PLUGIN_SCENARIO_EXPORT
std::vector<std::vector<PatternScene>> patternScenes(const Process::ControlInlet& inlet);
//! "Pattern 1 - Fills"
SCORE_PLUGIN_SCENARIO_EXPORT
QString patternTabToolTip(int index, const QString& name);

//! Has it follow the scenes there are, or stop: an undo step.
SCORE_PLUGIN_SCENARIO_EXPORT
void toggleFollowsScenes(const Process::Inlet& inlet, const score::DocumentContext& ctx);
}
