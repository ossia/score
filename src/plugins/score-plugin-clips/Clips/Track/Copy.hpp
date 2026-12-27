#pragma once
#include <Process/Dataflow/CableData.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/Scene/Scene.hpp>
#include <Process/TimeValue.hpp>

#include <Clips/Track/TrackClip.hpp>

#include <score/model/ColorReference.hpp>
#include <score/model/Identifier.hpp>
#include <score/serialization/DataStreamFwd.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <score_plugin_clips_export.h>

#include <span>
#include <utility>
#include <vector>

class QObject;

namespace Clips
{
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

//! The clips themselves when they are dragged, as written by copyClips and
//! copyCells.
inline constexpr auto clipsMimeType = score::mime::clips();

class EditBuilder;
namespace Track
{
class Model;
}

//! In an order which does not depend on how they were added.
SCORE_PLUGIN_CLIPS_EXPORT std::vector<TrackClip*> byId(const Track::Model& track);

//! What goes in the clipboard and in presets: clips of any number of tracks,
//! with the cables between them. Their dates are counted from `origin`. `rows` has
//! for each clip how far its track is below the first; empty for a single one.
SCORE_PLUGIN_CLIPS_EXPORT void copyClips(
    JSONReader& r, const std::vector<TrackClip*>& clips, TimeVal origin,
    const std::vector<int>& rows = {});

//! Where the objects are, the cables between them, and the document they are
//! of. In an object.
void writeCopied(JSONReader& r, const std::vector<QObject*>& clips);
//! The cables which were written by writeCopied.
[[nodiscard]] std::vector<Process::CableData> copiedCables(const rapidjson::Value& copy);

//! Whose cables a preset has: its own, or none if it is loaded with that of a
//! host, which has them all.
enum class PresetCables
{
  Own,
  OfHost
};
//! What replaces the clips of a track or of a launcher by those of a copy with
//! the same identifiers: those that are the same are only placed. Returns the
//! copy without them. Without their cables too if they are not `OfHost`.
template <typename Owner>
[[nodiscard]] rapidjson::Document keepSame(
    EditBuilder& edit, const Owner& owner, const rapidjson::Value& copy,
    PresetCables cables);

//! Clips of a track or of a launcher
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT bool isCopy(const rapidjson::Value& copy);
//! How far below the first track this copied clip was; of a launcher, its lane
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT int
copiedRow(const rapidjson::Value& copy, std::size_t clip);
//! From the first of the copied clips to the end of the last
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT TimeVal
copiedLength(const rapidjson::Value& copy);
//! On how many tracks, one below the other, the copied clips go.
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT int copiedRows(const rapidjson::Value& copy);

//! Whether it was given one: the others take that of their lane or track.
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT bool
hasOwnColor(const score::ModelMetadata& clip) noexcept;

//! Adds copied clips at `date`. The rows of a launcher go one after the other,
//! with the colors of the lanes. Returns their identifiers.
SCORE_PLUGIN_CLIPS_EXPORT std::vector<Id<TrackClip>> loadCopy(
    EditBuilder& edit, const Track::Model& track, const rapidjson::Value& copy,
    TimeVal date, bool keepIds = false);
//! The same on several tracks: nothing if there are not as many as copied.
SCORE_PLUGIN_CLIPS_EXPORT
std::vector<std::pair<const Track::Model*, Id<TrackClip>>> loadCopy(
    EditBuilder& edit, std::span<const Track::Model* const> tracks,
    const rapidjson::Value& copy, TimeVal date);
}

SCORE_SERIALIZE_DATASTREAM_DECLARE(SCORE_PLUGIN_CLIPS_EXPORT, Clips::Lane)
