#pragma once
#include <State/Expression.hpp>
#include <State/Message.hpp>

#include <Process/Scene/TriggerState.hpp>
#include <Process/TimeValue.hpp>

#include <score/model/ColorReference.hpp>
#include <score/model/Identifier.hpp>
#include <score/serialization/DataStreamFwd.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <ossia/detail/flat_map.hpp>

#include <QString>

#include <score_lib_process_export.h>

#include <array>
#include <chrono>
#include <optional>
#include <vector>

namespace Process
{
//! Also compares the objects that the addresses are anchored to, which the
//! comparison of addresses leaves out: a copy has the same names elsewhere.
SCORE_LIB_PROCESS_EXPORT
bool sameMessages(const State::MessageList& a, const State::MessageList& b) noexcept;

//! What an interval can be made to play: launchers, inlets and states refer to
//! it by its id, along with the interval it belongs to.
struct SCORE_LIB_PROCESS_EXPORT Scene
{
  Id<Scene> id;
  QString name;
  score::ColorRef color;
  //! Sent each time the scene starts.
  State::MessageList messages;
  //! Launches the scene each time it becomes true, as a click does. Nothing if
  //! empty.
  State::Expression trigger;
  //! The musical rate a launch waits for. Empty: the one of the interval's scenes.
  std::optional<double> quantization;
  //! A launch this late after a point of the grid does not wait for the next.
  //! Empty: as for the interval's scenes.
  std::optional<std::chrono::milliseconds> lateTolerance;
  QString comment;
  //! Without it the trigger stays, and launches nothing.
  bool triggerActive{true};

  bool launchedByTrigger() const noexcept
  {
    return triggerActive && trigger.hasChildren();
  }

  friend bool operator==(const Scene& lhs, const Scene& rhs) noexcept
  {
    return lhs.id == rhs.id && lhs.name == rhs.name && lhs.color == rhs.color
           && sameMessages(lhs.messages, rhs.messages)
           && State::identical(lhs.trigger, rhs.trigger)
           && lhs.quantization == rhs.quantization
           && lhs.lateTolerance == rhs.lateTolerance && lhs.comment == rhs.comment
           && lhs.triggerActive == rhs.triggerActive;
  }
};

//! Where a scene starts by itself in the interval that has it
struct SceneMarker
{
  //! From the start of the interval
  TimeVal date;
  Id<Scene> scene;

  friend bool operator==(const SceneMarker&, const SceneMarker&) noexcept = default;
};

struct SCORE_LIB_PROCESS_EXPORT SceneSettings
{
  //! In user order: the rows of a launcher, what `next` goes through.
  std::vector<Scene> scenes;
  //! By date, each date once
  std::vector<SceneMarker> markers;
  //! For the scenes which do not have their own. Empty: the one of the interval.
  std::optional<double> quantization;
  //! Same.
  std::chrono::milliseconds lateTolerance{0};
  //! The last id given: those of removed scenes are not given again, as what
  //! refers to them comes back with them.
  int32_t lastId{0};
  //! From there on, the ids that stand for scenes which are only known by their name
  static constexpr int32_t firstUnknown = 1 << 30;

  friend bool operator==(const SceneSettings&, const SceneSettings&) noexcept = default;

  const Scene* find(const Id<Scene>& id) const noexcept;
  Scene* find(const Id<Scene>& id) noexcept;
  //! -1 if there is none
  int indexOf(const Id<Scene>& id) const noexcept;

  //! By name, or by index if none has that name.
  const Scene* find(const ossia::value& nameOrIndex) const noexcept;
  const Scene* find(const QString& name) const noexcept;
  //! Empty if there is no such scene
  QString nameOf(const Id<Scene>& id) const;

  //! Names are unique, as what launches a scene saves its name: see
  //! freeSceneName.
  void rename(const Id<Scene>& id, const QString& name);
  //! Appends a scene, with a name as above. Without a color, it gets the next one
  //! of the skin.
  Scene& add(const QString& name, std::optional<score::ColorRef> color = {});
  //! Appends the same scene, with another id and a name as above.
  Scene& addCopy(const Scene& scene);

  //! The one at this date, or null
  const SceneMarker* markerAt(const TimeVal& date) const noexcept;
  //! The first one at this date or after it, or null
  const SceneMarker* nextMarker(const TimeVal& date) const noexcept;
  //! A date before the start is the start. If there is a marker already, it
  //! gets this scene.
  void setMarker(TimeVal date, const Id<Scene>& scene);
  void removeMarker(const TimeVal& date);
  //! With all its markers
  void remove(const Id<Scene>& id);
  //! Those that are too close to be told apart then keep their order.
  void scaleMarkers(double factor);
};

//! Who asked for a scene. Same values as ossia::scene_source
enum class SceneAsker : uint8_t
{
  None,
  State,
  Launcher,
  Interface,
  Remote,
  Script,
  Trigger,
  Marker
};
//! After "launched": "by hand", "from a state"...
SCORE_LIB_PROCESS_EXPORT QString describe(SceneAsker);

//! What a running interval plays. Never saved.
struct SceneStatus
{
  std::optional<Id<Scene>> current, pending;
  //! Until the pending one starts, if it can be known
  std::optional<TimeVal> wait;
  //! Requests that could not be taken since the start
  uint32_t refused{};
  SceneAsker asker{};
  SceneAsker pendingAsker{};
  bool running{};

  friend bool operator==(const SceneStatus&, const SceneStatus&) noexcept = default;
};

struct SceneRequest
{
  enum Kind : uint8_t
  {
    Launch,
    Next,
    Previous,
    Cancel,
    //! The markers are followed, and the scene of the last one plays at once
    Back,
    //! The interval is moved to a marker of the scene: it is told as waiting until then
    Move
  };
  //! As in SceneSettings::find
  ossia::value scene;
  //! Empty: what the interval says
  std::optional<double> quantization;
  Kind kind{Launch};
  SceneAsker asker{};
};

//! Which scenes get one after the other
[[nodiscard]] SCORE_LIB_PROCESS_EXPORT std::array<score::ColorRef, 6> sceneColors();

//! What the interface calls a scene: "0 - Verse", with the number that an address
//! sends for it. Never saved. Where it is painted: NumberedLabel
SCORE_LIB_PROCESS_EXPORT QString sceneText(int index, const QString& name);
//! Same. Empty if it is not one of these scenes
SCORE_LIB_PROCESS_EXPORT
QString sceneText(const SceneSettings& scenes, const Id<Scene>& id);

//! What a new scene is called: "Scene A", "Scene B"... "Scene AA", from the one after as
//! many as there are. A letter, not to be taken for its number.
SCORE_LIB_PROCESS_EXPORT QString newSceneName(const SceneSettings& scenes);

//! `name` if no scene has it, else "name.1", "name.2"... as for an interval which
//! is pasted next to another one.
SCORE_LIB_PROCESS_EXPORT
QString freeSceneName(const SceneSettings& scenes, const QString& name);

using SceneMapping = ossia::flat_map<Id<Scene>, Id<Scene>>;

//! Scenes of `from` to those of `to` that have the same name.
SCORE_LIB_PROCESS_EXPORT
SceneMapping matchScenes(const SceneSettings& from, const SceneSettings& to);

//! Same, and what is missing in `to` is added to it.
SCORE_LIB_PROCESS_EXPORT
SceneMapping mergeScenes(const SceneSettings& from, SceneSettings& to);
}

SCORE_SERIALIZE_DATASTREAM_DECLARE(SCORE_LIB_PROCESS_EXPORT, Process::Scene)
SCORE_SERIALIZE_DATASTREAM_DECLARE(SCORE_LIB_PROCESS_EXPORT, Process::SceneMarker)
SCORE_SERIALIZE_DATASTREAM_DECLARE(SCORE_LIB_PROCESS_EXPORT, Process::SceneSettings)
Q_DECLARE_METATYPE(Process::SceneSettings)
W_REGISTER_ARGTYPE(Process::SceneSettings)
Q_DECLARE_METATYPE(Process::SceneRequest)
W_REGISTER_ARGTYPE(Process::SceneRequest)
