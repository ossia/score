#pragma once
#include <Process/TimeValue.hpp>

#include <Scenario/Document/BaseScenario/BaseScenarioContainer.hpp>

#include <score/model/IdentifiedObject.hpp>
#include <score/selection/Selectable.hpp>
#include <score/serialization/VisitorInterface.hpp>
#include <score/tools/Metadata.hpp>

#include <QObject>

#include <score_plugin_clips_export.h>

#include <cstdint>
#include <memory>
#include <verdigris>

namespace score
{
struct DocumentContext;
}
namespace Process
{
class ProcessModel;
}

namespace Clips
{
//! What a clip does when it is longer than what is left of its content.
enum class EndMode : int32_t
{
  Stop,
  Loop,
  Hold
};

//! What loops of a content, in its time: see ossia::clip_loop.
struct ContentLoop
{
  TimeVal start{};
  TimeVal end{};

  [[nodiscard]] TimeVal length() const noexcept { return end - start; }
  //! Where the content is for a date past the end of the loop. What is before
  //! the loop plays once.
  [[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT TimeVal fold(TimeVal date) const noexcept;

  friend bool operator==(const ContentLoop&, const ContentLoop&) noexcept = default;
};

//! The window of a clip onto its content.
struct ClipSettings
{
  //! Where the window starts, in the time of the content. Before zero, the
  //! window starts before the content does.
  TimeVal contentStart{};
  TimeVal length{};
  //! In the time of the content. Without a length, the whole content loops in a
  //! track, and the window in a launcher.
  TimeVal loopStart{};
  TimeVal loopLength{};
  TimeVal fadeIn{};
  TimeVal fadeOut{};
  //! Of the fades, what is not in the window anymore: they go on as before the
  //! clip was cut there.
  TimeVal fadeInBefore{};
  TimeVal fadeInAfter{};
  TimeVal fadeOutBefore{};
  TimeVal fadeOutAfter{};
  //! In [-1; 1], as the curves of the automations: 0 is a straight line, and
  //! above it the sound is there sooner.
  double fadeInBend{};
  double fadeOutBend{};
  //! In a clip, that of the audio outlet of its interval, which is where it is saved
  double gain{1.};
  EndMode end{EndMode::Stop};
  //! The fade in is one with the fade out of a clip that it overlaps, as long as
  //! both last as long as the overlap: their pictures are mixed.
  bool crossfade{};

  friend bool operator==(const ClipSettings&, const ClipSettings&) noexcept = default;

  //! The closest settings a clip can have.
  [[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT ClipSettings bounded() const noexcept;

  [[nodiscard]] bool hasLoop() const noexcept { return loopLength > TimeVal::zero(); }
  //! Never empty, unless the content is
  [[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT ContentLoop
  loop(TimeVal contentDuration) const noexcept;

  //! Between two dates of the window: the fades keep their course. The start of
  //! the content does not change.
  [[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT ClipSettings
  part(TimeVal from, TimeVal to) const noexcept;
  //! Where both fades are, the one at the end goes on under the other.
  SCORE_PLUGIN_CLIPS_EXPORT void crossFades() noexcept;

  //! The gain of a fade is the part of it that is done, to this power.
  [[nodiscard]] static SCORE_PLUGIN_CLIPS_EXPORT double fadePower(double bend) noexcept;

  //! Whole fades
  void setFadeIn(TimeVal t) noexcept
  {
    fadeIn = t;
    fadeInBefore = fadeInAfter = TimeVal::zero();
  }
  void setFadeOut(TimeVal t) noexcept
  {
    fadeOut = t;
    fadeOutBefore = fadeOutAfter = TimeVal::zero();
  }
};

/**
 * @brief An interval, and the window onto it that is played.
 *
 * Whatever places clips (a track, a launcher) owns one of these per clip. The
 * window never changes the interval: a shorter clip has the same content.
 *
 * What is played is only reached with content().
 */
class SCORE_PLUGIN_CLIPS_EXPORT ClipModel final
    : public IdentifiedObject<ClipModel>
    , public Scenario::BaseScenarioContainer
{
  W_OBJECT(ClipModel)
  SCORE_SERIALIZE_FRIENDS

public:
  Selectable selection{this};

  //! A clip whose window is the whole of an empty content.
  ClipModel(
      const Id<ClipModel>& id, TimeVal contentDuration,
      const score::DocumentContext& ctx, QObject* parent);

  template <IsDeserializer DeserializerVisitor>
  ClipModel(
      DeserializerVisitor&& vis, const score::DocumentContext& ctx, QObject* parent)
      : IdentifiedObject{vis, parent}
      , BaseScenarioContainer{BaseScenarioContainer::no_init{}, ctx, this}
  {
    vis.writeTo(*this);
    init();
  }

  //! With the same content, its cables excepted.
  [[nodiscard]] static std::unique_ptr<ClipModel>
  clone(const ClipModel& source, const score::DocumentContext& ctx, QObject* parent);

  ~ClipModel() override;

  using BaseScenarioContainer::event;
  using QObject::event;

  [[nodiscard]] Scenario::IntervalModel& content() const noexcept
  {
    return interval();
  }
  //! What it shows of its execution goes
  void resetExecution();
  [[nodiscard]] const TimeVal& contentDuration() const noexcept;
  //! Without scaling anything: for content that is being made.
  void setContentDuration(const TimeVal& t);

  [[nodiscard]] const ClipSettings& settings() const noexcept { return m_settings; }
  void setSettings(const ClipSettings& s);
  void settingsChanged() E_SIGNAL(SCORE_PLUGIN_CLIPS_EXPORT, settingsChanged)

  //! What loops when it does, for these settings: they are those of the clip, or
  //! what an edit makes of them.
  [[nodiscard]] ContentLoop loop(const ClipSettings& s) const noexcept;
  [[nodiscard]] ContentLoop loop() const noexcept { return loop(m_settings); }
  //! Inside of the content; all that would loop without it is the same as none.
  void setLoop(ClipSettings& s, ContentLoop l) const noexcept;
  //! From then on it loops: what it shows, if it is in a track and had no loop.
  void startLooping(ClipSettings& s) const noexcept;
  //! In a launcher: how long it lasts until its loop plays again.
  [[nodiscard]] TimeVal firstPass(const ClipSettings& s) const noexcept;

  //! Whether fades and gain do something: not for values, notes and geometry
  //! alone, unless something in the clip can hear the fades.
  [[nodiscard]] bool canFade() const noexcept;

  //! Null without any: the node of what comes in the clip is not one.
  [[nodiscard]] const Process::ProcessModel* firstProcess() const noexcept;

  //! It sends its first state, and has no process.
  [[nodiscard]] bool isCue() const noexcept;

  TimeVal contentShift() const noexcept override;
  std::optional<TimeVal> dateAround(TimeVal date) const noexcept override;
  std::vector<std::pair<TimeVal, TimeVal>> unplayed() const override;

  //! What is drawn of what it plays: its processes, their files, notes, curves
  void contentChanged() E_SIGNAL(SCORE_PLUGIN_CLIPS_EXPORT, contentChanged)

private:
  void init();
  void watch(Process::ProcessModel& proc);
  void on_processAdded(Process::ProcessModel& proc);
  void on_processRemoved(const Process::ProcessModel& proc);

  ClipSettings m_settings;
};

//! The cables of a copy are not those of what it was copied from.
void forgetCables(const QObject& copy);
}

Q_DECLARE_METATYPE(Clips::EndMode)
W_REGISTER_ARGTYPE(Clips::EndMode)

DEFAULT_MODEL_METADATA(Clips::ClipModel, "Clip content")
UNDO_NAME_METADATA(EMPTY_MACRO, Clips::ClipModel, "clip")
