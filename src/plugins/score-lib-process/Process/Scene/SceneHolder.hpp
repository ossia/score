#pragma once
#include <score/model/Identifier.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <score_lib_process_export.h>

#include <functional>

class QObject;
namespace State
{
struct Address;
}
namespace score
{
class Command;
struct DocumentContext;
}
namespace Process
{
class ControlInlet;
struct PatternsEdit;
struct Scene;
struct SceneChange;
struct SceneLevelChange;
struct SceneSettings;

//! An object that has scenes: what is not in the scenario plug-in finds those of
//! an interval through it.
class SCORE_LIB_PROCESS_EXPORT SceneHolder
{
public:
  virtual ~SceneHolder();

  //! Null when it has none
  virtual const SceneSettings* heldScenes() const noexcept = 0;
  //! Whether what is inside never plays the scenes of what is around, even when it has
  //! none
  virtual bool endsSceneSearch() const noexcept = 0;
  virtual void
  onHeldScenesChanged(const QObject& receiver, std::function<void()> f) const = 0;
};

//! A process that has something for each of the scenes it plays in: what copies a
//! scene copies this too.
class SCORE_LIB_PROCESS_EXPORT SceneContent
{
public:
  virtual ~SceneContent();

  //! Gives `to`, a scene which exists already, what there is for `from`. Null
  //! when there is nothing.
  virtual score::Command*
  copyScene(const Id<Scene>& from, const Id<Scene>& to) const = 0;

  //! What there is for this scene, as an object which can go to another document
  virtual void saveScene(JSONReader& r, const Id<Scene>& scene) const;
  //! Gives `to`, a scene which exists already, what was saved. Null when there is
  //! nothing.
  virtual score::Command*
  loadScene(const rapidjson::Value& saved, const Id<Scene>& to) const;
  //! Removes what there is for this scene. Null when there is nothing.
  virtual score::Command* clearScene(const Id<Scene>& scene) const;
  //! It plays other scenes from then on, the command runs once it does: what there is for
  //! a scene goes to the one of the same name. Null when nothing changes.
  virtual score::Command* changeLevel(const SceneLevelChange& change) const;
};

//! A step sequencer: it has a pattern for each scene of the interval it is in.
class SCORE_LIB_PROCESS_EXPORT PatternHolder
{
public:
  virtual ~PatternHolder();

  //! What chooses the pattern that plays
  virtual const ControlInlet& patternInlet() const noexcept = 0;
  //! The one that is chosen in the document, and the one that the views show
  virtual int currentPattern() const noexcept = 0;
  virtual int shownPattern() const noexcept = 0;
  virtual void showPattern(int index) = 0;
  //! See ShownPattern::showAdded
  virtual void showAddedPattern(int index) = 0;
  //! See ShownPattern::showOnceGone
  virtual void showPatternOnceGone(int index) = 0;
  //! Whether nothing plays in a pattern
  virtual bool isPatternEmpty(int index) const noexcept = 0;
  virtual score::Command* makeEdit(const PatternsEdit& edit) const = 0;
};

//! The published object whose scenes this address launches, a SceneHolder. Null
//! when the address is not that of a launch.
SCORE_LIB_PROCESS_EXPORT
QObject* launchedHolder(const State::Address& a, const score::DocumentContext& ctx);
}
