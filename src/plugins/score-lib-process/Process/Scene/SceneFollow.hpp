#pragma once
#include <Process/Scene/Scene.hpp>
#include <Process/StepGrid/StepGrid.hpp>

#include <score/model/path/ObjectPath.hpp>

#include <ossia/detail/flat_map.hpp>
#include <ossia/network/value/value.hpp>

#include <optional>
#include <utility>
#include <vector>

namespace Process
{
class Inlet;
class ControlInlet;

//! The value an inlet takes in each scene of the interval it plays in.
struct SCORE_LIB_PROCESS_EXPORT SceneFollow
{
  using Values = ossia::flat_map<Id<Scene>, ossia::value>;
  Values values;
  //! For the scenes that have none. Empty: the inlet keeps the last one
  std::optional<ossia::value> otherwise;

  //! For an inlet that chooses a pattern, instead of its number: the scene goes
  //! on with it once the patterns are moved. 0, or a pattern that is not there:
  //! none, as without a value. Also with `automatic`: these scenes are held to
  //! what they play, the others are matched.
  using Patterns = ossia::flat_map<Id<Scene>, Id<StepPattern>>;
  Patterns patterns;
  Id<StepPattern> otherwisePattern;

  //! The interval that had these scenes, and their names in order: once the
  //! inlet is somewhere else, its scenes are matched by name.
  ObjectPath owner;
  std::vector<std::pair<Id<Scene>, QString>> names;

  //! The table is made anew for the scenes there are, as makeFollow does; the
  //! values above are not used. Without scenes the inlet is as any other.
  bool automatic{};
  //! Off, the table is kept but the scenes do not set the inlet.
  bool enabled{true};

  friend bool operator==(const SceneFollow&, const SceneFollow&) noexcept = default;

  //! Whether these are the scenes the values are for.
  bool isFor(const ObjectPath& interval, const SceneSettings& scenes) const noexcept;
  //! Sets whose scenes the values are for.
  void setScenes(const ObjectPath& interval, const SceneSettings& scenes);
  //! Whether there is something in it for the scenes it is for.
  bool hasTable() const noexcept { return !automatic || !patterns.empty(); }
  //! Whether a scene is held to this pattern.
  bool plays(const Id<StepPattern>& pattern) const noexcept;
};

//! The same values, for the scenes of an interval: matched by name if they were
//! for others.
SCORE_LIB_PROCESS_EXPORT SceneFollow
matchFollow(const SceneFollow& f, const ObjectPath& interval, const SceneSettings& scenes);

//! A first table for an inlet: the scenes and what the inlet offers are matched
//! by name if some have the same, else in order.
SCORE_LIB_PROCESS_EXPORT SceneFollow
makeFollow(const Inlet& inlet, const ObjectPath& interval, const SceneSettings& scenes);

//! The value that each of these scenes gives to the inlet now: without
//! `automatic`, and with the patterns by their number.
SCORE_LIB_PROCESS_EXPORT SceneFollow resolveFollow(
    const Inlet& inlet, const SceneFollow& f, const ObjectPath& interval,
    const SceneSettings& scenes);

//! The numbers of patterns that are there become their ids.
SCORE_LIB_PROCESS_EXPORT void
holdPatterns(SceneFollow& f, const std::vector<PatternRef>& patterns);

//! What an inlet that chooses a pattern has to follow once `before` is edited
//! into `after`, for the scenes to play what they do. Empty: the same
SCORE_LIB_PROCESS_EXPORT std::optional<SceneFollow> followPatterns(
    const SceneFollow& f, const std::vector<PatternRef>& before,
    const std::vector<PatternRef>& after, const ObjectPath& interval,
    const SceneSettings& scenes);

//! Follows whatever scenes are around: those of today and the ones added later.
SCORE_LIB_PROCESS_EXPORT SceneFollow automaticFollow();

//! What can be set at any sample of the audio thread: not what allocates
SCORE_LIB_PROCESS_EXPORT bool canFollowScenes(const ossia::value& v) noexcept;
//! Value inlets, and controls of such a value that do not change the ports
SCORE_LIB_PROCESS_EXPORT bool canFollowScenes(const Inlet& inlet) noexcept;
}

SCORE_SERIALIZE_DATASTREAM_DECLARE(SCORE_LIB_PROCESS_EXPORT, Process::SceneFollow)
Q_DECLARE_METATYPE(Process::SceneFollow)
W_REGISTER_ARGTYPE(Process::SceneFollow)
