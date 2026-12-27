#pragma once
#include <score_plugin_midi_export.h>
#include <Process/LayerView.hpp>
#include <Process/StepGrid/StepLayout.hpp>
#include <Process/Style/MuteSolo.hpp>
#include <Process/ZoomHelper.hpp>

#include <Scenario/Document/Interval/PatternRow.hpp>

#include <score/tools/BarsDrag.hpp>

#include <Patternist/PatternEdit.hpp>
#include <Patternist/PatternGrid.hpp>
#include <Patternist/PatternModel.hpp>

#include <functional>
#include <optional>

namespace score
{
class QGraphicsNoteChooser;
}
namespace Patternist
{
class ProcessModel;
class SCORE_PLUGIN_MIDI_EXPORT View final : public Process::LayerView
{
  W_OBJECT(View)
public:
  enum class Mode
  {
    //! The steps share the whole layer: in a node, or in the editor.
    Fit,
    //! The steps fall where they play, on the parent's bar grid.
    Timeline
  };

  explicit View(const Patternist::ProcessModel& model, QGraphicsItem* parent);
  //! The pattern whose tab is there, or -1.
  int patternAt(QPointF pos) const noexcept;
  QRectF patternRect(int index) const noexcept;
  void typePatternName(int index, std::function<void(QString)> done);
  ~View() override;

  void setMode(Mode m);
  //! Mute and solo buttons, step numbers, the selected lane and its parameter
  //! bars, a step menu on right-click.
  void setAdvanced(bool b);
  bool advanced() const noexcept { return m_advanced; }
  //! Set by what has a field for the name of the pattern
  std::function<void()> rename;
  void setTimeGrid(const TimeGrid& g);
  void setZoom(ZoomRatio z);
  void setField(StepField f);
  void setSelectedLane(int lane);
  int selectedLane() const noexcept { return m_selectedLane; }

  //! Lane whose header is at `pos`, or -1.
  int headerLaneAt(QPointF pos) const noexcept;

  struct Cell
  {
    int lane{-1};
    int step{-1};
  };
  //! Steps selected by dragging in the select mode, or with Ctrl: in every
  //! lane, those under the stretch of time dragged over.
  const StepSelection& selection() const;
  //! What an edit of a parameter of the whole selected lane is for: its steps
  //! that are selected, all of them when none is.
  std::vector<int> editedSteps() const;
  //! Lanes picked whole, with Ctrl-click on their header or the All lanes
  //! button: what Copy, Paste and Clear act on when no step is selected.
  //! Picking lanes drops the steps selected, and the other way round.
  const std::vector<int>& selectedLanes() const noexcept { return m_selectedLanes; }
  void setSelectedLanes(std::vector<int> lanes);
  //! Both the steps and the lanes.
  //! Whether something was selected
  bool clearSelection();
  void selectAll();
  void setSelectMode(bool b);
  //! In the editor: the lanes as concentric rings, each its own loop.
  void setRings(bool b);
  bool rings() const noexcept { return m_rings; }

  //! Where copied steps go: the lane under the mouse, or the selection's
  //! first, or the selected lane; and in it and the lanes below, the step at
  //! that time.
  struct PasteTarget
  {
    int lane{-1};
    std::vector<int> starts;
  };
  PasteTarget pasteTarget(int lanes) const;
  //! The parameter the bars show: the one chosen, unless the selected lane is
  //! an accent or a slide that has no use for it.
  StepField field() const noexcept;
  //! The height under which the editor's lanes would get too low to use.
  double minimumHeight() const noexcept;
  //! What a Shift- or Alt-drag in the parameter bars sets, for every step.
  const std::vector<float>& draggedValues() const noexcept { return m_dragValues; }
  //! What the mouse changes stays as it is now, and is no click
  void finishEdit();

  //! Set a step while painting: emitted for every step the mouse enters.
  void paintStep(int lane, int step, Patternist::Note n)
      W_SIGNAL(paintStep, lane, step, n);
  void paintFinished() W_SIGNAL(paintFinished);
  void paintCancelled() W_SIGNAL(paintCancelled);
  void noteChanged(int lane, int note) W_SIGNAL(noteChanged, lane, note);
  void noteChangeFinished() W_SIGNAL(noteChangeFinished);
  void muteToggled(int lane) W_SIGNAL(muteToggled, lane);
  void soloToggled(int lane) W_SIGNAL(soloToggled, lane);
  void duplicateAsked() W_SIGNAL(duplicateAsked);
  //! From the tabs over the lanes
  void patternSelected(int index) W_SIGNAL(patternSelected, index);
  void patternLaunched(int index) W_SIGNAL(patternLaunched, index);
  void patternDuplicated() W_SIGNAL(patternDuplicated);
  void laneSelected(int lane) W_SIGNAL(laneSelected, lane);
  //! A bar of the parameter lane was dragged to `value`.
  void fieldEdited(int lane, int step, int field, float value)
      W_SIGNAL(fieldEdited, lane, step, field, value);
  void fieldEditFinished() W_SIGNAL(fieldEditFinished);
  //! The values of a parameter for every step of a lane changed, while
  //! Shift- or Alt-dragging in the parameter bars: see draggedValues().
  void fieldValuesEdited(int lane, int field) W_SIGNAL(fieldValuesEdited, lane, field);
  void stepMenuRequested(int lane, int step, QPoint screen)
      W_SIGNAL(stepMenuRequested, lane, step, screen);

  void selectionChanged() W_SIGNAL(selectionChanged);
  void fieldSelected(int field) W_SIGNAL(fieldSelected, field);
  //! For `lane`, or every lane when it is -1.
  void fieldRandomized(int lane, int field) W_SIGNAL(fieldRandomized, lane, field);
  void fieldReset(int lane, int field) W_SIGNAL(fieldReset, lane, field);
  //! A lane's steps (0) or rate (1) dragged in its header; 0 follows the
  //! pattern.
  void laneValueEdited(int lane, int which, int value)
      W_SIGNAL(laneValueEdited, lane, which, value);
  void laneValueEditFinished() W_SIGNAL(laneValueEditFinished);

  double headerWidth() const noexcept;
  double laneHeight() const noexcept;
  QRectF laneRect(int lane) const noexcept;
  //! Those that are shown: all of them, or only the ones that are on
  Process::MuteSolo muteSolo(int lane) const noexcept;

private:
  static constexpr StepField allFields[]
      = {StepField::Velocity, StepField::VelocityRandom, StepField::Chance,
         StepField::Offset,   StepField::OffsetRandom,   StepField::Gate,
         StepField::GateRandom, StepField::Ratchet,      StepField::Pace,
         StepField::Pitch,    StepField::PitchRandom};
  //! The parameter buttons, a row each, with the random spread beside the
  //! value it spreads.
  struct FieldRow
  {
    StepField value;
    std::optional<StepField> random;
  };
  static constexpr FieldRow fieldRows[]
      = {{StepField::Velocity, StepField::VelocityRandom},
         {StepField::Chance, {}},
         {StepField::Offset, StepField::OffsetRandom},
         {StepField::Gate, StepField::GateRandom},
         {StepField::Ratchet, {}},
         {StepField::Pace, {}},
         {StepField::Pitch, StepField::PitchRandom}};
  //! Whether the selected lane uses a parameter.
  bool fieldUsed(StepField f) const noexcept;
  QString fieldLabel(StepField f) const;
  double randomButtonWidth() const noexcept;
  //! Ids of the buttons the editor draws, for the hover.
  static constexpr int all_button = 999;
  static constexpr int mute_button = 1000;
  static constexpr int solo_button = 2000;
  static constexpr int field_button = 3000;
  static constexpr int steps_button = 5000;
  static constexpr int rate_button = 6000;

  QFont nameFont() const;
  const QFont& smallFont() const;
  bool stackedHeader() const noexcept;
  bool laneValues() const noexcept;
  bool ringsMode() const noexcept;
  struct Ring
  {
    double inner{}, outer{};
  };
  QRectF ringArea() const noexcept;
  QPointF ringCenter() const noexcept;
  Ring ring(int lane) const noexcept;
  std::pair<double, double> slotTurns(const StepSlot& sl) const noexcept;
  Cell ringCellAt(QPointF pos) const noexcept;
  void paintRings(QPainter*, const Pattern&) const;
  void paintRingCenter(QPainter*, const Pattern&, QRectF box) const;
  double cellHeight() const noexcept;
  QRectF valueRect(int lane, int which) const noexcept;
  void paintValue(
      QPainter* painter, QRectF r, const QString& text, bool inherited, int id) const;
  QRectF nameRect(int lane) const noexcept;
  QRectF fieldButtonRect(int i) const noexcept;
  QRectF allButtonRect() const noexcept;
  void toggleLane(int lane);
  void pickLane(int lane, Qt::KeyboardModifiers mods);
  int buttonAt(QPointF pos) const noexcept;
  void pressButton(int id, Qt::KeyboardModifiers mods);
  void paintButton(
      QPainter* painter, QRectF r, const QString& text, bool on, const QColor& onColor,
      int id) const;

  const Pattern* pattern() const noexcept;
  void updateLanes();
  void layoutLanes();
  //! The editor has them beside its tools.
  bool hasPatternRow() const noexcept;
  void invalidateSlots();
  const std::vector<StepSlot>& slots(int lane) const;
  //! Position in slots(lane) of the step that plays, or -1.
  int playingSlot(int lane) const noexcept;

  double headerWidth() const noexcept;
  double measureHeader() const noexcept;
  double fieldButtonHeight() const noexcept;
  bool laneButtons() const noexcept;
  double gridTop() const noexcept;
  double gridBottom() const noexcept;
  double laneHeight() const noexcept;
  QRectF laneRect(int lane) const noexcept;
  QRectF muteRect(int lane) const noexcept;
  QRectF soloRect(int lane) const noexcept;
  QRectF headerCard(int lane) const noexcept;
  double fieldHeight() const noexcept;
  QRectF fieldRect() const noexcept;
  QRectF barsRect() const noexcept;
  bool canEdit() const noexcept;
  Cell cellAt(QPointF pos) const noexcept;
  int fieldStepAt(QPointF pos) const noexcept;

  void paint_impl(QPainter*) const override;
  void paintCells(QPainter*, const Pattern&) const;
  void paintHeader(QPainter*, const Pattern&) const;
  void paintMuteSolo(QPainter&, int lane) const;
  void paintField(QPainter*, const Pattern&) const;
  void paintStatus(QPainter*) const;

  void heightChanged(qreal) override;
  void widthChanged(qreal) override;

  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;
  void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;
  bool sceneEvent(QEvent* event) override;
  bool isKey(const QKeyEvent& event) const noexcept;
  void keyPressEvent(QKeyEvent* event) override;
  bool sceneEventFilter(QGraphicsItem* watched, QEvent* event) override;
  QVariant itemChange(GraphicsItemChange change, const QVariant& value) override;
  void dragEnterEvent(QGraphicsSceneDragDropEvent* event) override;
  void dropEvent(QGraphicsSceneDragDropEvent* event) override;

  void paintAt(QPointF pos);
  //! Null unless this is on the right edge of a note, with the ties after it.
  Process::BlockEndDrag<Note> blockEndAt(QPointF pos) const;
  void dragBlockEnd(QPointF pos);
  void startHeights(Cell c, Qt::KeyboardModifiers mods);
  void dragHeights(QPointF pos);
  void paintHeights(QPainter*, const Pattern&) const;
  std::vector<Note> writtenNotes(int lane) const;
  void startFieldDrag(QPointF pos, Qt::KeyboardModifiers mods);
  void dragField(QPointF pos);
  void selectOver(QPointF pos);
  struct SelectionArea
  {
    int lane0{-1}, lane1{-1};
    double x0{}, x1{};
    bool operator==(const SelectionArea&) const noexcept = default;
  };
  void setSelectionArea(SelectionArea a);
  void editFieldAt(QPointF pos);
  void endPainting();

  const Patternist::ProcessModel& m_model;

  std::vector<score::QGraphicsNoteChooser*> m_lanes;
  Scenario::PatternRow* m_patterns{};
  Mode m_mode{Mode::Fit};
  bool m_advanced{};
  StepField m_field{StepField::Velocity};
  int m_selectedLane{};
  TimeGrid m_grid;
  ZoomRatio m_zoom{};
  mutable std::vector<std::vector<StepSlot>> m_slots;
  mutable bool m_slotsValid{};
  mutable std::optional<double> m_headerWidth;
  //! Quarters across the width when the lanes line up in a fit layout.
  mutable double m_span{};

  Scenario::PatternRow::Hit m_hoverTab;
  int m_execPattern{-1};
  int m_pendingPattern{-1};

  Cell m_hover;
  int m_hoverButton{-1};
  struct ValueDrag
  {
    int id{};
    int lane{};
    int which{};
    double y{};
    int start{};
  };
  std::optional<ValueDrag> m_valueDrag;
  double m_hoverX{};
  SelectionArea m_selectionArea;
  mutable StepSelection m_selection;
  std::vector<int> m_selectedLanes;
  mutable bool m_selectionValid{};
  QPointF m_selectAnchor;
  bool m_selecting{};
  bool m_selectMode{};
  bool m_rings{};
  //! What the press started painting, until the release.
  std::optional<Note> m_painting;
  //! The pattern stays the same during a gesture
  Process::ShownPattern::Hold m_held;
  Cell m_lastPainted;
  QPointF m_paintedTo;
  Process::BlockEndDrag<Note> m_blockEnd;
  Process::StepHeightDrag m_heights;
  QPointF m_pressedAt;
  //! The press is on a note: until it is known where the mouse goes, and once
  //! it goes up or down.
  bool m_onNote{};
  bool m_draggingHeights{};
  bool m_editingField{};
  score::BarsDrag m_fieldDrag;
  std::vector<float> m_dragValues;
  std::vector<float> m_valuesBefore;
  bool m_swallowContextMenu{};
};
}
