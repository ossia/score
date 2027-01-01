#pragma once
#include <Process/Scene/SceneFollow.hpp>

#include <optional>
#include <vector>

namespace Process
{
class ControlInlet;

//! Whether an inlet chooses the pattern of a step sequencer. Where there are
//! scenes, each one has a pattern: only those of the interval that the sequencer is
//! in count, and not when a cable or an address sets the inlet.
SCORE_LIB_PROCESS_EXPORT bool choosesPattern(const Inlet& inlet) noexcept;
//! Of those, whether something else than the scenes sets it.
SCORE_LIB_PROCESS_EXPORT bool isPatternSet(const Inlet& inlet) noexcept;

//! An edit of the scenes of an interval
struct SceneChange
{
  ObjectPath interval;
  SceneSettings before, after;
  //! What a new scene is a copy of. The others are copies of the one before them.
  ossia::flat_map<Id<Scene>, Id<Scene>> copies;
};

//! What an object plays in goes from some scenes to others: their ids may be the same and
//! mean nothing. Either can be empty.
struct SceneLevelChange
{
  ObjectPath before;
  SceneSettings from;
  ObjectPath after;
  SceneSettings to;
};

//! What the patterns of a sequencer become with the scenes.
struct SCORE_LIB_PROCESS_EXPORT PatternsEdit
{
  struct Item
  {
    //! In the list before
    int from{};
    Id<StepPattern> id;
    bool operator==(const Item&) const noexcept = default;
  };
  std::vector<Item> items;
  int current{};
  std::optional<SceneFollow> follow;

  template <typename Pattern>
  std::vector<Pattern> apply(const std::vector<Pattern>& patterns) const
  {
    std::vector<Pattern> res;
    res.reserve(items.size());
    for(const auto& item : items)
    {
      auto& p = res.emplace_back(patterns[item.from]);
      if(p.id != item.id)
        p.name.clear();
      p.id = item.id;
    }
    return res;
  }
};

//! For the scenes to go on with their patterns, and for each new one to have its
//! own: a copy. `current`: the pattern chosen without scenes. Empty when nothing
//! changes. Also while something else sets the inlet, for when it does not anymore.
SCORE_LIB_PROCESS_EXPORT std::optional<PatternsEdit>
editPatterns(const ControlInlet& inlet, int current, const SceneChange& change);

//! The scenes take the patterns of those with the same name, and a copy of the one before
//! them if there is none. The other patterns stay, and go back to their scene if there is
//! one with its name later. Empty when nothing changes.
SCORE_LIB_PROCESS_EXPORT std::optional<PatternsEdit>
changeLevel(const ControlInlet& inlet, int current, const SceneLevelChange& change);

//! The sequencer follows the scenes from now on: they take its patterns in order,
//! and the ones without have a copy of the last.
SCORE_LIB_PROCESS_EXPORT PatternsEdit followScenes(
    const ControlInlet& inlet, int current, const ObjectPath& interval,
    const SceneSettings& scenes);
//! Its patterns are a list of its own, in the order that the scenes had.
SCORE_LIB_PROCESS_EXPORT PatternsEdit leaveScenes(
    const ControlInlet& inlet, int current, const ObjectPath& interval,
    const SceneSettings& scenes);

//! This pattern for a scene, whether others have it or not. The one that it had
//! goes, if no other has it.
SCORE_LIB_PROCESS_EXPORT std::optional<PatternsEdit> sharePattern(
    const ControlInlet& inlet, int current, const ObjectPath& interval,
    const SceneSettings& scenes, const Id<Scene>& scene, int pattern);
//! A copy for this scene only
SCORE_LIB_PROCESS_EXPORT std::optional<PatternsEdit> separatePattern(
    const ControlInlet& inlet, int current, const ObjectPath& interval,
    const SceneSettings& scenes, const Id<Scene>& scene);
}
