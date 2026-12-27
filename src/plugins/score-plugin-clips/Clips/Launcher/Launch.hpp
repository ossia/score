#pragma once
#include <State/Expression.hpp>

#include <Process/Scene/Scene.hpp>

#include <Clips/ClipModel.hpp>

#include <score/model/ColorReference.hpp>
#include <score/model/Identifier.hpp>
#include <score/serialization/DataStreamFwd.hpp>

#include <QStringList>

#include <score_plugin_clips_export.h>

#include <chrono>
#include <optional>
#include <utility>
#include <vector>

namespace Clips
{
class LauncherClip;

//! What pressing and releasing a clip does. Same values as ossia::launch_mode
enum class LaunchMode : int32_t
{
  Trigger,
  Toggle,
  Gate,
  Retrigger
};

//! Pressed again, a clip that plays starts again on time: its stop button stops it.
inline constexpr auto default_launch_mode = LaunchMode::Retrigger;

//! Same values as ossia::follow_kind
enum class FollowKind : int32_t
{
  None,
  Stop,
  Next,
  Previous,
  First,
  Last,
  Random,
  Clip
};

//! What comes after a clip has played a number of times.
struct FollowAction
{
  std::optional<Id<LauncherClip>> clip;
  double chance{1.};
  int32_t loops{1};
  FollowKind kind{FollowKind::None};

  friend bool operator==(const FollowAction&, const FollowAction&) noexcept = default;
};

//! What presses a clip besides the hand: as the one of a sync. Nothing if empty.
struct LaunchTrigger
{
  State::Expression expression;

  [[nodiscard]] bool empty() const noexcept { return !expression.hasChildren(); }
  friend bool operator==(const LaunchTrigger& a, const LaunchTrigger& b) noexcept
  {
    return State::identical(a.expression, b.expression);
  }
};

struct LaunchSettings
{
  //! The musical rate a launch waits for. Empty: the one of its scene.
  std::optional<double> quantization;
  //! A launch this late after a point of the grid does not wait for the next.
  //! Empty: as for its scene.
  std::optional<std::chrono::milliseconds> lateTolerance;
  FollowAction follow;
  LaunchTrigger trigger;
  //! What ends a gate which the trigger began. If empty, the trigger when it is
  //! false again: a key of a MIDI device is another address when it goes up.
  LaunchTrigger release;
  LaunchMode mode{default_launch_mode};
  //! Waits for the end of what plays in the lane instead of the quantization
  bool atClipEnd{};
  bool legato{};

  friend bool operator==(const LaunchSettings&, const LaunchSettings&) noexcept = default;

  [[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT LaunchSettings bounded() const noexcept;
};

//! What the interface proposes, in order: names and musical rates
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT std::vector<std::pair<QString, double>>
quantizations();
//! In the order of LaunchMode
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT QStringList launchModes();
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT QString launchModeHelp(LaunchMode mode);
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT std::vector<std::pair<QString, FollowKind>>
followKinds();

//! Unlike seconds, right at any tempo
[[nodiscard]] SCORE_PLUGIN_CLIPS_TEST_EXPORT QString beats(TimeVal t);

//! A column of a launcher.
struct Lane
{
  Id<Lane> id;
  QString name;
  score::ColorRef color;
  double gain{1.};
  //! The scenes for which the lane has no clip but plays on
  std::vector<Id<Process::Scene>> kept;
  //! Track::Model::lane() of the track its last record made
  QString track;
  bool ignoresScenes{};

  friend bool operator==(const Lane& a, const Lane& b) noexcept
  {
    return a.id == b.id && a.name == b.name && a.color == b.color && a.gain == b.gain
           && a.kept == b.kept && a.track == b.track && a.ignoresScenes == b.ignoresScenes;
  }
};

//! Where a clip is in a launcher, and how it is played.
struct CellPlacement
{
  Id<Lane> lane;
  Id<Process::Scene> scene;
  ClipSettings settings;
  LaunchSettings launch;
  //! Launched as the others, and silent
  bool muted{};

  friend bool operator==(const CellPlacement&, const CellPlacement&) noexcept = default;
};
}

SCORE_SERIALIZE_DATASTREAM_DECLARE(SCORE_PLUGIN_CLIPS_EXPORT, Clips::LaunchSettings)
SCORE_SERIALIZE_DATASTREAM_DECLARE(SCORE_PLUGIN_CLIPS_EXPORT, Clips::Lane)
Q_DECLARE_METATYPE(Clips::LaunchMode)
W_REGISTER_ARGTYPE(Clips::LaunchMode)
Q_DECLARE_METATYPE(Clips::FollowKind)
W_REGISTER_ARGTYPE(Clips::FollowKind)
