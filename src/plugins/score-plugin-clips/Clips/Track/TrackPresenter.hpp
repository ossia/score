#pragma once
#include <Process/LayerPresenter.hpp>
#include <Process/LiveTake.hpp>
#include <Process/ZoomHelper.hpp>

#include <Clips/Commands/OngoingEdit.hpp>
#include <Clips/Commands/Operations.hpp>
#include <Clips/Launcher/LauncherView.hpp>
#include <Clips/Track/TrackView.hpp>

#include <QMimeData>
#include <QTimer>
#include <QPointer>

#include <optional>
#include <score_plugin_clips_export.h>
#include <vector>
#include <verdigris>

namespace Clips::Track
{
//! Turns what is done with the mouse and the keyboard on a track into commands.
class SCORE_PLUGIN_CLIPS_TEST_EXPORT Presenter final : public Process::LayerPresenter
{
  W_OBJECT(Presenter)
public:
  Presenter(
      const Model& track, View* view, const Process::Context& ctx, QObject* parent);
  ~Presenter() override;

  static constexpr double recommendedHeight = 90.;

  void setWidth(qreal width, qreal defaultWidth) override;
  bool goesOnAfterEnd() const noexcept override { return true; }
  void setHeight(qreal height) override;
  std::optional<std::pair<double, double>>
  takeRow(const TimeVal& start, const TimeVal& end) const override;
  void putToFront() override;
  void putBehind() override;
  void on_zoomRatioChanged(ZoomRatio ratio) override;
  void parentGeometryChanged() override;

  bool copy() override;
  bool cut() override;
  bool paste() override;
  bool remove() override;
  bool removeClips();
  //! The fade which is lit, before its clip. False when there is nothing of it.
  bool removePicked();
  bool selectAll() override;
  bool deselectAll() override;
  bool edits(const QObject& selected) const override;

  void fillContextMenu(
      QMenu& menu, QPoint pos, QPointF scenepos,
      const Process::LayerContextMenuManager&) override;

private:
  //! What records in the track, in a node
  void showTake(Process::LiveTake* take);
  void layoutTakes();

  enum class Gesture : int8_t
  {
    None,
    Area,
    Move,
    Copy,
    Slip,
    TrimStart,
    TrimEnd,
    //! A point of the gain of the clips, or of a crossfade
    Fade
  };
  struct Grabbed
  {
    QPointer<TrackClip> clip;
    Placement placement;
  };

  void on_pressed(QPointF pos);
  void on_moved(QPointF pos);
  void on_released(QPointF pos);
  void on_doubleClicked(QPointF pos);
  void on_key(int key);
  void on_drag(QPointF pos, const QMimeData& mime);
  void on_drop(QPointF pos, const QMimeData& mime);
  //! What a drop there makes of the clip under it, and when it starts
  [[nodiscard]] std::pair<DropPlace, TimeVal> dropAt(QPointF pos) const;

  void begin(Gesture gesture);
  void apply(QPointF pos);
  void applyFade(EditBuilder& edit, QPointF pos, TimeVal raw);
  void resetFade(const Hit& hit);
  void cancel();
  //! No other edit starts until the gesture ends: it was made for a document
  //! which may not stay so.
  [[nodiscard]] bool editing() const noexcept { return m_gesture != Gesture::None; }

  //! What clips can be dragged to, from the front to the back
  struct Shown
  {
    std::vector<QPointer<View>> tracks;
    std::vector<QPointer<Launcher::View>> launchers;
  };
  [[nodiscard]] Shown shown() const;
  //! Those of the tracks of the interval of `from`, from top to bottom.
  [[nodiscard]] static std::vector<QPointer<View>>
  rows(View& from, const std::vector<QPointer<View>>& tracks);
  [[nodiscard]] std::vector<QPointer<View>> rows() const
  {
    return rows(*m_view, shown().tracks);
  }
  [[nodiscard]] static int
  rowOf(const std::vector<QPointer<View>>& rows, const Model& track) noexcept;
  //! How many tracks below this one the mouse is, 0 when there is none there.
  [[nodiscard]] int rowsTo(QPointF pos) const;
  //! The track of another interval which is under the mouse
  [[nodiscard]] View* elsewhere(QPointF pos) const;
  //! Finds where what is dragged goes.
  void locate(QPointF pos);
  [[nodiscard]] bool leaves() const noexcept { return m_shift != 0 || !m_away.empty(); }
  //! Where a clip goes from where the mouse is, null if nowhere.
  [[nodiscard]] View* target(const TrackClip& clip) const;
  //! Where what is moved goes: in which track, and in which of its rows
  void land(QPointF pos);
  //! As many as the mouse went, for a clip which was over or under others
  [[nodiscard]] std::optional<int> rowsUp(QPointF pos) const;
  void placeLanded(EditBuilder& edit, const ClipRefs& clips) const;
  //! Puts what is dragged above what it comes over, in that place or that many rows
  //! higher.
  void restackGrabbed(EditBuilder& edit, const DropPlace& place, int rowsUp);
  //! Those selected go `up` that many rows. False if there is nothing to pass.
  bool restackSelected(EditBuilder& edit, int up) const;
  void moveGrabbed(TimeVal delta);
  void copyGrabbed(TimeVal delta);
  [[nodiscard]] Launcher::View* launcherUnder(QPointF pos) const;
  //! They stay in the track too.
  void copyTo(
      Launcher::View& launcher, QPointF pos, const std::vector<TrackClip*>& clips,
      const std::vector<int>& rows);
  //! The clips which are dragged, by track then by date, and how far below the
  //! first track each of them is.
  [[nodiscard]] std::pair<std::vector<TrackClip*>, std::vector<int>> grabbedByRow() const;

  [[nodiscard]] bool snaps() const;
  [[nodiscard]] double pixelsBetween(TimeVal a, TimeVal b) const;
  //! The start or the end of a clip, if there is one near `date` on screen.
  [[nodiscard]] std::optional<TimeVal> clipEdge(TimeVal date) const;
  //! Of the clips and the fades next to it, a few pixels around, but not the grid
  [[nodiscard]] TimeVal nearFade(TimeVal date) const;
  [[nodiscard]] TimeVal onGrid(TimeVal date) const;
  //! The line of the magnetism is there too
  TimeVal onEdge(TimeVal date) const;
  //! To a clip which is near, else to the grid
  [[nodiscard]] TimeVal snapped(TimeVal date) const;
  //! The same, unless Ctrl is held.
  [[nodiscard]] TimeVal snap(TimeVal date) const;
  //! How long a bar is there
  [[nodiscard]] TimeVal barAt(TimeVal date) const;
  void showGhosts(QPointF pos, TimeVal delta);
  //! How far to go so that one of these dates is on a clip which is near, else
  //! the first one on the grid.
  [[nodiscard]] TimeVal snap(const std::vector<TimeVal>& dates, TimeVal delta) const;

  [[nodiscard]] std::vector<TrackClip*> selectedClips() const;
  //! Of each track which has some
  [[nodiscard]] std::vector<std::pair<const Model*, ClipIds>> selectedIds() const;
  void select(const ClipRefs& clips);
  void toggle(TrackClip& clip);
  //! This one and those below
  [[nodiscard]] std::vector<const Model*> tracksFrom(const View& view) const;
  void select(const std::vector<TrackClip*>& clips);
  //! The keys come here, not to the title of the process.
  [[nodiscard]] bool hasKeys() const;
  void changeSelected(void (*change)(Placement&), auto command);
  void setMuted(bool muted);
  void setLoop(const std::vector<TrackClip*>& clips, bool loop);
  void setEnd(const std::vector<TrackClip*>& clips, EndMode end);
  void toggleLoop(TrackClip& clip);
  void crossfadeSelected(EditBuilder& edit) const;
  //! There is something under those selected
  [[nodiscard]] bool coversSome() const;
  enum PasteMode : int8_t
  {
    PasteOver,
    PasteOverwrite,
    PasteInsert
  };
  //! Tracks are made if there are not enough of them.
  void
  pasteAt(
      const rapidjson::Value& copy, const View& on, TimeVal date, PasteMode mode,
      const DropPlace& place = {});
  void open(const TrackClip& clip);
  void rename(const TrackClip& clip);
  //! In its header
  void renameTrack();
  void splitAt(TimeVal date, const TrackClip* under);
  //! On the grid, or anywhere with Shift.
  void splitUnderMouse(const TrackClip* clip);
  [[nodiscard]] bool splitsOnClick() const;
  [[nodiscard]] TimeVal cutDate(bool freely) const;
  //! With the Split tool: what a click where the mouse is would cut.
  void showCut(bool freely);
  void hideCut();
  void duplicateSelected();
  //! The arrows: `by` clips after the selected one, in the order of time
  void selectAlong(int by);
  //! Same, to the closest clip of the tracks above and below
  void selectAcross(int by);
  void selectOnly(const TrackClip& clip, const std::vector<QPointer<View>>& rows);
  void addEmptyClip(TimeVal date);

  const Model& m_track;
  View* m_view{};

  OngoingEdit m_edit;
  //! Before the press which opens the menu, if that changed it
  std::optional<Selection> m_selectedBefore;
  std::vector<Grabbed> m_grabbed;
  std::vector<QPointer<Process::LiveTakeSpan>> m_takes;
  //! The tracks of what is dragged, as they were
  std::vector<std::pair<const Model*, std::vector<RowItem>>> m_stacks;
  QPointer<TrackClip> m_main;
  QPointer<Launcher::View> m_launcher;
  //! Those which show where a click would cut
  std::vector<QPointer<View>> m_cut;
  //! While something is dragged
  Shown m_shown;
  std::vector<QPointer<View>> m_rows;
  //! Those of the other interval where it goes
  std::vector<QPointer<View>> m_away;
  //! Of what is dragged over the track, once it was read
  std::optional<TimeVal> m_dropLength;
  QTimer m_readDropped;
  QPointer<const QMimeData> m_dropped;
  QPointF m_droppedAt;
  QPointF m_origin;
  QPointF m_last;
  QPointer<View> m_landing;
  DropPlace m_place;
  Gesture m_gesture{Gesture::None};
  Part m_part{Part::Nothing};
  //! Of the crossfade which is dragged, the one that goes
  QPointer<TrackClip> m_other;
  //! How far what is dragged goes, in the dates of where it goes
  TimeVal m_delta{};
  int m_shift{};
  //! One of the clips would have no track to go to
  bool m_refused{};
  bool m_ending{};
  bool m_dragging{};
  //! Pressed with Ctrl: selects one more, unless it is dragged.
  bool m_ctrlPressed{};
  //! Ctrl is still held since it began a copy: it is not to turn snapping off.
  bool m_ctrlCopies{};
  bool m_toggled{};
  //! Pressed on a slope with Shift: bends it, or selects one more.
  bool m_shiftBends{};
};
}
