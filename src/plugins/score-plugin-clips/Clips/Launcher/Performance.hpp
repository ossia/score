#pragma once
#include <Clips/Launcher/LauncherModel.hpp>

#include <score/serialization/JSONVisitor.hpp>

#include <QByteArray>

#include <score_plugin_clips_export.h>

#include <vector>

namespace Scenario::Command
{
class Macro;
}

namespace Clips::Track
{
class Model;
}

namespace Clips::Launcher
{
//! What was launched, and when, since the beginning of a recording.
struct Performance
{
  //! A clip which played, in one go
  struct Played
  {
    //! Index in clips
    int clip{};
    Id<Lane> lane;
    //! From the beginning of the recording
    TimeVal start{};
    TimeVal length{};
    //! Where it was in its window
    TimeVal position{};
    //! After the end
    TimeVal fade{};
    //! Of the lane when it was launched
    double gain{1.};
  };
  struct Source
  {
    Id<LauncherClip> id;
    CellPlacement placement;
    //! The clip itself, if it was removed since
    QByteArray saved;
  };

  std::vector<Source> clips;
  std::vector<Played> played;
  std::vector<Lane> lanes;
  //! Date of the launcher when the recording began
  TimeVal origin{};
  //! What there was no room to write down
  uint32_t lost{};
};

//! A track for each lane which played, next to the launcher.
SCORE_PLUGIN_CLIPS_EXPORT std::vector<Track::Model*> writePerformance(
    Scenario::Command::Macro& macro, const Model& launcher, const Performance& p);
//! Same, as an undo step.
SCORE_PLUGIN_CLIPS_EXPORT std::vector<Track::Model*>
writePerformance(const Model& launcher, const Performance& p);

//! Makes tracks under these, as many as the copied clips are on, with the names
//! and the colors of the lanes they come from.
SCORE_PLUGIN_CLIPS_EXPORT void addMissingTracks(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& interval,
    const rapidjson::Value& copy, std::vector<const Track::Model*>& tracks);

//! In a slot of its own; in the nodes, under the others as the takes of a recording.
Track::Model& createTrack(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& interval,
    const QString& name = {});

//! Clips copied in tracks of the interval of the launcher, one for each lane,
//! each row after the previous one. With a launcher, in the tracks its records
//! made if they have room.
SCORE_PLUGIN_CLIPS_EXPORT std::vector<Track::Model*> toTracks(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& interval,
    const rapidjson::Value& copy, TimeVal date, const Model* launcher = {});
}
