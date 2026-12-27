#pragma once
#include <Process/ZoomHelper.hpp>

#include <score_plugin_clips_export.h>

#include <QColor>

#include <optional>

class QBrush;
class QPainter;
class QRectF;
class QString;
namespace Process
{
class ThumbnailPainterList;
}

namespace Clips
{
class ClipModel;

struct ThumbnailLook
{
  //! Between the rows of a clip that plays several things
  QColor separator{Qt::transparent};
  //! The opacity of what is played again, once it was all played
  double repeated{1.};
};

//! Draws what a clip plays across `rect`, which starts where the clip does: its
//! window, as many times as it repeats, with a row for each of its processes
//! while there is room. Nothing is done outside of `seen`.
//! False if there will be more to draw soon, without the clip changing.
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT bool paintThumbnail(
    QPainter& p, const Process::ThumbnailPainterList& painters, const ClipModel& clip,
    const QRectF& rect, const QRectF& seen, ZoomRatio zoom, const QBrush& brush,
    const ThumbnailLook& look = {});

//! Whether a clip has something for paintThumbnail to draw
[[nodiscard]] bool
hasThumbnail(const Process::ThumbnailPainterList& painters, const ClipModel& clip);

//! What a clip shows when it starts, for where there is no room for more.
//! Nothing if it has no image, otherwise false if it will be there soon.
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT std::optional<bool> paintFirstImage(
    QPainter& p, const Process::ThumbnailPainterList& painters, const ClipModel& clip,
    const QRectF& rect, Qt::Alignment align = Qt::AlignCenter);
[[nodiscard]] bool
hasImage(const Process::ThumbnailPainterList& painters, const ClipModel& clip);

//! The file that could not be found among those a clip plays, if there is one.
[[nodiscard]] SCORE_PLUGIN_CLIPS_EXPORT QString
missingFile(const Process::ThumbnailPainterList& painters, const ClipModel& clip);

//! Dims what has nothing to play and, with `turns`, marks where a clip starts
//! its content again.
SCORE_PLUGIN_CLIPS_EXPORT void paintPasses(
    QPainter& p, const ClipModel& clip, const QRectF& rect, const QRectF& seen,
    ZoomRatio zoom, bool turns = true);
}
