#pragma once
#include <Clips/Commands/Edit.hpp>

#include <score_plugin_clips_export.h>

#include <vector>

// What can be done to clips, on top of moving them: each of these adds to an
// edit, and changes nothing else.

namespace Clips
{
using ClipIds = std::vector<Id<TrackClip>>;
//! Clips of any number of tracks
using ClipRefs = std::vector<std::pair<const Track::Model*, Id<TrackClip>>>;

//! `p` with its start put at `date`: what `clip` plays at any date stays the
//! same.
SCORE_PLUGIN_CLIPS_EXPORT Placement
trimmedStart(const Placement& p, TimeVal date, const ClipModel& clip) noexcept;
SCORE_PLUGIN_CLIPS_EXPORT Placement
trimmedEnd(const Placement& p, TimeVal date) noexcept;
//! Where a loop starts in its content, from 0 to `contentDuration`, which is not null.

//! How far the content can go under the window when it is dragged `by` this much:
//! not out of it, unless it loops or already was.
[[nodiscard]] TimeVal
withinContent(const ClipModel& clip, const ClipSettings& s, TimeVal by);
//! The content is that much later under the window.
[[nodiscard]] ClipSettings
slipped(const ClipSettings& s, TimeVal by, const ClipModel& clip) noexcept;

//! Cuts a clip in two at `date`. What was heard and sent stays the same. The
//! part after the date is a new clip, whose identifier is returned; none if
//! the date is not inside of the clip.
SCORE_PLUGIN_CLIPS_EXPORT std::optional<Id<TrackClip>>
split(EditBuilder& edit, const Track::Model& track, const Id<TrackClip>& id, TimeVal date);

//! Raises these clips above those they overlap. They stay the same among them.
SCORE_PLUGIN_CLIPS_EXPORT void
placeAbove(EditBuilder& edit, const Track::Model& track, const ClipIds& clips);
SCORE_PLUGIN_CLIPS_EXPORT void placeAbove(EditBuilder& edit, const ClipRefs& clips);

//! Nothing is left of the clips which are under these.
SCORE_PLUGIN_CLIPS_EXPORT void
trimBelow(EditBuilder& edit, const Track::Model& track, const ClipIds& above);

//! What a drop on a clip makes of it
enum class DropMode : int8_t
{
  //! Above everything
  Free,
  //! One layer above it, or below. Without a clip: above, or below, all of them.
  Above,
  Below,
  Replace,
  //! It is cut where the drop starts, and goes on once it has ended. Without a
  //! clip: all those which the drop meets.
  Cut
};
struct DropPlace
{
  DropMode mode{};
  Id<TrackClip> clip{};
  friend bool operator==(const DropPlace&, const DropPlace&) noexcept = default;
};

//! Puts clips that were just added where a drop goes. They start at its date, or
//! at that of the clip which they replace.
SCORE_PLUGIN_CLIPS_EXPORT void placeDropped(
    EditBuilder& edit, const Track::Model& track, const ClipIds& dropped,
    const DropPlace& place);

//! Where one of these clips starts before another ends, one fades out while
//! the other fades in. Those that cannot fade are left as they are.
SCORE_PLUGIN_CLIPS_EXPORT void
crossfade(EditBuilder& edit, const Track::Model& track, const ClipIds& clips);

//! Makes room: what plays from `date` on, but `except`, is `length` later. A
//! clip which plays at `date` is cut there.
SCORE_PLUGIN_CLIPS_EXPORT void makeRoom(
    EditBuilder& edit, const Track::Model& track, TimeVal date, TimeVal length,
    const ClipIds& except);

//! The same clips again, right after themselves.
SCORE_PLUGIN_CLIPS_EXPORT ClipIds
duplicate(EditBuilder& edit, const Track::Model& track, const ClipIds& clips);
//! The same, for clips of several tracks which stay together.
SCORE_PLUGIN_CLIPS_EXPORT ClipRefs duplicate(EditBuilder& edit, const ClipRefs& clips);
}
