#pragma once
#include <Process/FullViewIcon.hpp>
#include <Process/LayerView.hpp>
#include <Process/TextEditor.hpp>
#include <Process/TimeValue.hpp>
#include <Process/ZoomHelper.hpp>

#include <Clips/ClipGraphs.hpp>
#include <Clips/Commands/Operations.hpp>
#include <Clips/FadeLine.hpp>
#include <Clips/Track/Rows.hpp>
#include <Clips/Track/TrackClip.hpp>

#include <QPointer>

#include <nano_observer.hpp>

#include <cmath>
#include <functional>
#include <optional>
#include <score_plugin_clips_export.h>
#include <vector>
#include <verdigris>

namespace Process
{
class ThumbnailPainterList;
struct Context;
}

namespace Clips::Track
{
class Model;

enum class Part : int8_t
{
  Nothing,
  Body,
  Start,
  End,
  FadeIn,
  FadeOut,
  FadeInBend,
  FadeOutBend,
  Volume,
  //! Of a crossfade: where one comes, where both cross, where the other is gone
  CrossStart,
  Cross,
  CrossEnd,
  Loop
};
//! What it is on the gain of a clip; that of a crossfade is of two clips.
[[nodiscard]] FadePoint fadePoint(Part part) noexcept;

struct Hit
{
  TrackClip* clip{};
  Part part{Part::Nothing};
  //! With the parts of a crossfade: the one which goes, as `clip` comes
  TrackClip* other{};
};

/**
 * @brief All the clips of a track, in a single item.
 *
 * It draws the clips which are on screen, and tells what is under the mouse;
 * the presenter does the rest.
 */
class SCORE_PLUGIN_CLIPS_TEST_EXPORT View final
    : public Process::LayerView
    , public Nano::Observer
{
  W_OBJECT(View)
public:
  View(const Model& track, const Process::Context& ctx, QGraphicsItem* parent);
  ~View() override;

  [[nodiscard]] const Model& track() const noexcept { return m_track; }
  //! Where the mouse is, when it is over it
  [[nodiscard]] const std::optional<QPointF>& mouse() const noexcept { return m_mouse; }

  void setZoomRatio(ZoomRatio ratio);
  //! How far the interval has played: the lines of the clips are filled up to there.
  void setPlayed(TimeVal date);
  [[nodiscard]] ZoomRatio zoomRatio() const noexcept { return m_zoom; }

  [[nodiscard]] TimeVal date(double x) const noexcept;
  //! After any change of the clips
  void layoutChanged();
  void showHelp();
  //! Where a clip is drawn. Those which overlap share the height of the track.
  [[nodiscard]] QRectF rect(const TrackClip& clip) const;
  //! The top and the height of one that would be made there, above the others
  [[nodiscard]] std::pair<double, double> rowOfNew(TimeVal start, TimeVal end) const;
  //! What toggles its loop, in its title. Empty when there is no room.
  [[nodiscard]] QRectF loopRect(const TrackClip& clip) const;
  //! The part of a clip which can be grabbed at that point
  //! `bends`: a slope is taken before the edges of the clip, and its point bends it.
  [[nodiscard]] Hit hit(QPointF pos, bool bends = false) const;
  //! The gain of a clip as it is drawn, with these settings. None when it has none.
  [[nodiscard]] std::optional<FadeLine>
  fadeLine(const TrackClip& clip, const ClipSettings& s) const;
  [[nodiscard]] std::vector<TrackClip*> clipsIn(const QRectF& rect) const;

  //! Where clips of another track, or copies, would go
  void setGhosts(std::vector<Placement> ghosts, const DropPlace& place = {});
  //! What is moved lands in this track: the rows that there can be are shown.
  void setLanding(bool lands);
  //! From now on these clips are moved, and all the others stay where they are. None
  //! of them for the end of it.
  void setMoving(const std::vector<Id<TrackClip>>& clips);
  //! Where they would go: a row above, or below, or `up` rows from theirs
  void setMovingTo(const DropPlace& place, int up);
  //! What is dragged from outside: at its place among the clips
  struct Drop
  {
    DropPlace place;
    TimeVal start{};
    //! Until it is known, only where it starts is shown
    std::optional<TimeVal> length;
    friend bool operator==(const Drop& a, const Drop& b) noexcept
    {
      return a.place.mode == b.place.mode && a.place.clip == b.place.clip
             && a.start == b.start && a.length == b.length;
    }
  };
  void setDrop(std::optional<Drop> drop);
  [[nodiscard]] const std::optional<Drop>& drop() const noexcept { return m_drop; }
  //! On the title of a clip, at the top or the bottom of the track, or inside. It does
  //! not depend on what is dropped: the clips stay where they are meanwhile.
  [[nodiscard]] DropPlace dropPlace(QPointF pos) const;
  void setSelectionArea(std::optional<QRectF> rect);
  //! A point which is dragged, of all the clips selected. `value` is next to
  //! the one that the mouse has.
  struct Fading
  {
    Part part;
    QPointer<const TrackClip> clip;
    QString value;
  };
  void setFading(std::optional<Fading> fading);
  //! The fade that was clicked last, or its slope: lit as long as its clip is
  //! selected, as the segment of an automation
  struct Picked
  {
    QPointer<const TrackClip> clip;
    FadePoint point{};
  };
  void setPicked(Picked picked);
  [[nodiscard]] const Picked& picked() const noexcept { return m_picked; }
  //! Where a click would cut: this clip, or without one those selected
  struct Cut
  {
    TimeVal date;
    std::optional<Id<TrackClip>> clip;
    friend bool operator==(const Cut&, const Cut&) noexcept = default;
  };
  void setCut(std::optional<Cut> cut);

  //! Where a double click opens a clip. The title is all there is of a low or of a
  //! very short one.
  [[nodiscard]] bool isOnTitle(const TrackClip& clip, QPointF pos) const;

  //! Has the name of a clip typed over it. Nothing is called when abandoned.
  void rename(const TrackClip& clip, std::function<void(QString)> done);

  void rightPressed(QPointF pos) E_SIGNAL(SCORE_PLUGIN_CLIPS_TEST_EXPORT, rightPressed, pos)
  void hovered(QPointF pos) E_SIGNAL(SCORE_PLUGIN_CLIPS_TEST_EXPORT, hovered, pos)
  void unhovered() E_SIGNAL(SCORE_PLUGIN_CLIPS_TEST_EXPORT, unhovered)
  //! The mouse is not followed anymore, with or without a release.
  void ungrabbed() E_SIGNAL(SCORE_PLUGIN_CLIPS_TEST_EXPORT, ungrabbed)

private:
  void on_clipRemoved(const TrackClip& clip);

  void paint_impl(QPainter* painter) const override;
  void paintBackground(QPainter& p, const RowItem& item, const QRectF& seen) const;
  void paintClip(
      QPainter& p, const RowItem& item, const QRectF& seen, const QRectF& view) const;
  void paintFrame(QPainter& p, const RowItem& item) const;
  [[nodiscard]] bool isTyped(const TrackClip& clip) const noexcept;
  //! Of the name that is typed, wide enough for it
  [[nodiscard]] QRectF typedPlace(const RowItem& item, const QRectF& view) const;
  void paintTyped(QPainter& p, const QRectF& view) const;
  void paintSilence(QPainter& p, const RowItem& item, const QRectF& seen) const;
  void paintFades(QPainter& p, const RowItem& item, const QRectF& seen) const;
  [[nodiscard]] std::optional<FadeLine> fadeLine(const RowItem& item) const;
  [[nodiscard]] std::optional<FadeLine>
  fadeLine(const RowItem& item, const ClipSettings& s) const;
  //! The one that a clip crossfades with, if it is only that
  [[nodiscard]] const RowItem* goingOut(const RowItem& item) const;
  [[nodiscard]] const RowItem* comingIn(const RowItem& item) const;
  //! Each point there is room for: f(part, where, the clip it is of, the other)
  template <typename F>
  void eachPoint(const RowItem& item, const F& f) const;
  //! The other one, where two clips crossfade
  [[nodiscard]] const TrackClip* crossedAt(QPointF pos) const;

  //! The clips as they are shown
  [[nodiscard]] const std::vector<RowItem>& items() const;
  [[nodiscard]] QRectF rect(const RowItem& item) const noexcept;
  [[nodiscard]] double lineTop(const QRectF& r) const noexcept;
  [[nodiscard]] QRectF title(const RowItem& item) const noexcept;
  [[nodiscard]] QRectF loopRect(const RowItem& item) const noexcept;

  void paintCut(QPainter& p) const;
  void paintDrop(QPainter& p, const QRectF& view) const;
  //! The rows that there can be, over all of the track
  void paintZones(QPainter& p, const QRectF& view) const;
  //! From top to bottom, what this place takes of the track
  [[nodiscard]] std::pair<double, double> zone(const DropPlace& place) const;
  [[nodiscard]] const TrackClip* stillAt(QPointF pos) const;

  //! What is left for the name of a clip in its title, with its state before it
  [[nodiscard]] QRectF nameRect(const RowItem& item, const QRectF& view) const;
  //! The clip whose title is pointed at
  [[nodiscard]] std::optional<Process::TitleLine> openTitle() const;

  [[nodiscard]] QString tip(const Hit& h) const;
  [[nodiscard]] QString helpAt(QPointF pos) const;

  bool sceneEvent(QEvent* event) override;
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
  void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void dragEnterEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragMoveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragLeaveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dropEvent(QGraphicsSceneDragDropEvent* event) override;

  const Model& m_track;
  const Process::Context& m_context;
  const Process::ThumbnailPainterList& m_painters;
  mutable ClipGraphs m_graphs;
  std::vector<Placement> m_ghosts;
  DropPlace m_ghostsPlace;
  //! The clips as they were before some of them moved
  std::vector<RowItem> m_before;
  DropPlace m_movingPlace;
  int m_movingUp{};
  mutable std::optional<Drop> m_drop;
  mutable std::vector<RowItem> m_items;
  //! Reused while something records in the track
  mutable std::vector<RowItem> m_withNew;
  mutable RowLayout m_layout;
  Picked m_picked;
  std::optional<QRectF> m_area;
  std::optional<QPointF> m_mouse;
  //! As of the last time it was painted: the names stay in it.
  mutable QRectF m_shown;
  //! The pixels of the screen, as of then: what is drawn of a clip begins and ends
  //! on them, whatever the zoom, the scroll and the scale
  struct Pixels
  {
    double scale{1.};
    QPointF origin;

    [[nodiscard]] double x(double v) const noexcept
    {
      return (std::round(v * scale + origin.x()) - origin.x()) / scale;
    }
    [[nodiscard]] double y(double v) const noexcept
    {
      return (std::round(v * scale + origin.y()) - origin.y()) / scale;
    }
    //! What is left between two clips: one, as thin as the border
    [[nodiscard]] double one() const noexcept
    {
      return std::max(1., std::floor(scale)) / scale;
    }
  };
  mutable Pixels m_pixels;
  std::optional<Cut> m_cut;
  QPointer<const TrackClip> m_hovered;
  //! The other one, where two crossfade
  QPointer<const TrackClip> m_hoveredToo;
  std::optional<Fading> m_fading;
  QPointer<Process::TextEditor> m_editor;
  //! Whose name it is
  QPointer<const TrackClip> m_typed;
  ZoomRatio m_zoom{};
  TimeVal m_played{};
  Part m_hoveredPart{Part::Nothing};
  Process::FullViewIcon m_open;
  mutable bool m_refreshing{};
  mutable bool m_dirty{true};
  //! What is dragged over it is a preset for the whole track.
  bool m_presetOver{};
  bool m_lands{};
};
}
