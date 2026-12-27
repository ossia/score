#pragma once
#include <Scenario/Document/Interval/PatternRow.hpp>

#include <Process/FullViewIcon.hpp>
#include <Process/LayerView.hpp>
#include <Process/StepGrid/StepFields.hpp>
#include <Process/StepGrid/StepLayout.hpp>
#include <Process/Style/Level.hpp>
#include <Process/TextEditor.hpp>

#include <score/tools/BarsDrag.hpp>

#include <ossia/editor/scenario/time_signature.hpp>

#include <EffectSequencer/LaneDrop.hpp>
#include <EffectSequencer/Model.hpp>

#include <QPointer>

#include <functional>
#include <optional>

namespace EffectSequencer
{
/**
 * @brief The grid of an effect sequencer: its patterns above, a header and the
 * steps of the current pattern for each lane.
 *
 * It only asks for edits; the presenter makes the commands. A gesture is a
 * series of edits ended by a call to `editFinished`.
 */
class SCORE_PLUGIN_NODAL_EXPORT View final
    : public Process::LayerView
    , public Nano::Observer
{
  W_OBJECT(View)
public:
  enum class Part : uint8_t
  {
    Nothing,
    //! index: the pattern.
    PatternTab,
    //! What launches it, in the tab
    PatternLaunch,
    NewPattern,
    //! Whether the scenes choose the pattern
    FollowScenes,
    Length,
    Rate,
    Routing,
    //! The level of the input
    Input,
    //! Shows the values of the steps.
    Values,
    //! Shows the controls of the lanes.
    Mixer,
    //! index: the field, see fieldAt.
    Field,
    RandomField,
    ResetField,
    //! step: that of the selected lane, as for Step.
    Bar,
    //! index: the lane, for all of those below.
    Bypass,
    //! Shown while the lane is in solo.
    Solo,
    Name,
    //! The sign of one of the ports it uses. step: see portOf.
    Port,
    //! Shown when the lane has one of its own.
    LaneLength,
    LaneRate,
    //! In the mixer
    Mix,
    Pan,
    Volume,
    Cut,
    //! step: the one drawn there. From the length of the lane on, it repeats
    //! those before.
    Step,
    NewLane
  };
  struct Hit
  {
    Part part{};
    int index{-1};
    int step{-1};
    bool operator==(const Hit&) const noexcept = default;
  };

  View(const Model& model, QGraphicsItem* parent);
  ~View() override;

  //! What is there, and where it is.
  Hit hit(QPointF pos) const noexcept;
  QRectF rect(Hit h) const noexcept;
  double fieldColumn() const noexcept;

  //! The port of the sequencer that a sign is about.
  const Process::Port* portOf(Hit h) const noexcept;

  //! Whether a setting is there.
  bool has(Part, int lane = -1) const noexcept;
  //! What a drop there does: on a lane, or between two.
  LanePlace placeAt(QPointF pos) const noexcept;

  int selectedLane() const noexcept { return m_selected; }
  int selectedIndex() const noexcept;
  void selectLane(int32_t id);
  //! In a full view of its own
  void setAlone();

  //! A stretch of time of consecutive lanes, picked with Ctrl: in quarters from
  //! the start of the steps drawn.
  struct Selection
  {
    double from{}, to{};
    int lane0{-1}, lane1{-1};
    explicit operator bool() const noexcept { return lane0 >= 0; }
    bool operator==(const Selection&) const noexcept = default;
  };
  //! Consecutive steps of a lane, over the end of its loop too.
  struct StepRange
  {
    int from{}, count{};
    bool contains(int step, int length) const noexcept
    {
      return (step - from + length) % length < count;
    }
    bool operator==(const StepRange&) const noexcept = default;
  };
  const Selection& selection() const noexcept { return m_selection; }
  //! Those of the lane which have their middle in the selection.
  StepRange selectedSteps(int lane) const noexcept;
  //! When a step of a lane starts, and the step of a lane at a time.
  double timeOf(int lane, int step) const noexcept;
  int stepAt(int lane, double time) const noexcept;
  void clearSelection();
  //! The pattern shown is what was clicked last, on its tab: the edit actions are
  //! for it.
  bool patternPicked() const noexcept { return m_patternPicked; }
  const std::vector<Scenario::PatternTab>& patternTabs() const noexcept;

  double inputLevel() const noexcept;
  //! How much of the input remains at this time of the steps, in quarters.
  double dryAt(double time) const noexcept;
  //! The settings of the pattern do not fit under the patterns.
  bool isCompact() const noexcept { return width() < compact_width; }
  static constexpr double compact_width = 248.;

  //! The bars of a setting of the steps, under the lanes.
  void showValues(bool b);
  bool valuesShown() const noexcept { return m_showsValues; }
  //! What each lane has besides its steps, before them. Not in the document.
  void showMixer(bool b);
  bool mixerShown() const noexcept { return m_showsMixer; }
  static std::optional<Process::Level> levelOf(Part part) noexcept;
  double levelIn(int lane, Process::Level level) const noexcept;
  //! In one step
  void enterLevel(int lane, Process::Level level, double value);
  //! For all the lanes; false without any.
  bool selectAll();

  //! A press that may still change something, and its end without any change.
  bool inGesture() const noexcept { return m_drag != Drag::None; }
  void cancelGesture();
  //! As it is now
  void finishGesture();

  //! Types a name over the one that is there.
  void editName(Hit h, const QString& name, std::function<void(QString)> done);
  Process::StepField field() const noexcept { return m_field; }
  void setField(Process::StepField f);
  static Process::StepField fieldAt(int index) noexcept;

  //! What the beats and the bars of the steps are drawn by.
  void setSignature(ossia::time_signature sig);

  //! Leaves this much of the bottom to something else.
  void setBottom(double h);
  //! Where the grid ends, and the least height it can be read at.
  double gridBottom() const noexcept;
  double valuesTop() const noexcept;
  double minimumGridHeight() const noexcept;

  void laneSelected(int32_t id) E_SIGNAL(SCORE_PLUGIN_NODAL_EXPORT, laneSelected, id)
  //! Not from the lanes: the settings are shown or hidden.
  void gridHeightChanged() E_SIGNAL(SCORE_PLUGIN_NODAL_EXPORT, gridHeightChanged)

  //! Set by the presenter.
  struct Actions
  {
    std::function<void(std::vector<Lane>)> editLanes;
    std::function<void(Pattern)> editPattern;
    std::function<void()> editFinished;
    std::function<void()> editCancelled;
    std::function<void(int)> selectPattern;
    std::function<void(int)> launchPattern;
    std::function<void()> duplicatePattern;
    std::function<void(Routing)> setRouting;
    std::function<void(float)> setInputLevel;
    std::function<void(int32_t, int)> moveLane;
    std::function<void(int32_t)> open;
    std::function<void(const Process::Port&)> selectPort;
    //! What the lane does while its steps are off
    std::function<void(int32_t)> chooseCut;
    std::function<void()> newLane;
    std::function<bool(const QMimeData&)> canDrop;
    std::function<void()> renameSelected;
    std::function<void()> bypassSelected;
    std::function<void()> duplicateSelected;
  } actions;

private:
  void paint_impl(QPainter*) const override;
  bool sceneEvent(QEvent* event) override;
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
  void dragEnterEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragMoveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragLeaveEvent(QGraphicsSceneDragDropEvent* event) override;
  bool isOnAdd(QPointF pos) const noexcept;
  void dropEvent(QGraphicsSceneDragDropEvent* event) override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;
  void wheelEvent(QGraphicsSceneWheelEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void heightChanged(qreal) override;
  void widthChanged(qreal) override;

  double nameX() const noexcept { return m_layout.nameX; }
  double nameWidth() const noexcept { return m_layout.nameWidth; }
  //! The names of the lanes, then the mixer if it is shown
  double headerWidth() const noexcept { return m_layout.header; }
  double namesWidth() const noexcept { return m_layout.names; }
  bool mixerHasTwoRows() const noexcept;
  double mixerWidth() const noexcept;
  void setLevel(int lane, Process::Level level, double value);
  void paintMixer(QPainter&, int lane) const;
  //! Whether there is room for a second line in the header of each lane.
  bool twoLines() const noexcept { return m_layout.twoLines; }
  //! Of what remains of the input, under the settings and the patterns
  double dryTop() const noexcept;
  double lanesTop() const noexcept;
  double rowHeight() const noexcept { return m_layout.row; }
  double rowGap() const noexcept;
  //! The steps drawn for a lane, with its repeats.
  struct Cells
  {
    //! In quarters, and in pixels
    double unit{1.}, width{1.};
    int length{1}, shown{1};
    Process::StepBeats beats;
  };
  Process::StepLoop loopOf(int lane) const noexcept;
  Cells cellsOf(int lane) const noexcept;
  int cellAt(double x, const Cells&) const noexcept;
  QRectF cellRect(int cell, const Cells&, double top, double height) const noexcept;
  //! The lanes that do not fit scroll, by whole lanes.
  double laneTop(int lane) const noexcept;
  double lanesBottom() const noexcept;
  void scrollTo(int lane);
  void showLane(int lane);
  //! The arrows: to another lane, or to another step of the selected one
  void moveCursor(int steps, int lanes);
  static bool isKey(const QKeyEvent& event) noexcept;
  //! While something is dragged over the first or the last one.
  void scrollUnder(QPointF pos);
  //! To do again when what it comes from changes.
  void updateLayout();
  void relayout();
  int laneAt(double y) const noexcept;
  //! The one of a lane that plays, among those it shows, or -1.
  int playedCell(int lane) const noexcept;
  void updatePlaying();
  void setInputLevel(double value);
  void switchInput();
  //! Up and down, from a step that is on
  void startHeights(Hit h, Qt::KeyboardModifiers mods);
  void dragHeights(QPointF pos);
  void drawSteps(QPointF pos);
  //! Null unless this is on the right edge of a block.
  Process::BlockEndDrag<Process::StepState> blockEndAt(Hit h, QPointF pos) const;
  void dragBlockEnd(QPointF pos);
  void selectTo(QPointF pos);
  void dragValue(QPointF pos);
  void startBars(QPointF pos, Qt::KeyboardModifiers mods);
  void dragBars(QPointF pos);
  //! The steps of the selected lane that hold what Random, Reset and drags
  //! change of the selected ones.
  std::vector<int> editedSteps(const Pattern& p, const Process::StepLane& l) const;
  template <typename F>
  void editField(F value);

  QString toolTipOf(Hit h) const;
  void followHelp();
  void paintSettings(QPainter&) const;
  void paintInputLevel(QPainter&) const;
  void paintHeader(QPainter&, int lane) const;
  //! How wide the name of a lane is, before the signs of its ports
  double nameTextWidth(int lane) const;
  //! What is left for the name of a lane, before the signs of its ports
  QRectF nameLine(int lane) const;
  //! The lane whose title is pointed at, if it opens
  std::optional<Process::TitleLine> title() const;
  bool hasSignals() const noexcept;
  void paintSteps(QPainter&, int lane) const;
  void paintSelectedSteps(QPainter&, int lane) const;
  void paintDry(QPainter&) const;
  //! How much of the effect is heard in a step.
  double heightOf(int lane, const Process::StepTrig& block) const noexcept;
  void findDry();
  std::optional<std::size_t> dryKind() const noexcept;
  void paintValues(QPainter&) const;
  void paintDrop(QPainter&, LanePlace at) const;

  const Model& m_model;

  struct Layout
  {
    double row{}, nameX{}, nameWidth{}, names{}, header{};
    //! Of the longest loop, in quarters, and the width of one.
    double span{4.}, quarter{1.};
    //! How many lanes fit.
    int shown{};
    //! aligned: the lanes line up in time.
    bool twoLines{}, aligned{true};
  };
  Layout m_layout;
  //! What remains of the input: in quarters, in order.
  struct Dry
  {
    double from{}, to{};
    double height{};
  };
  std::vector<Dry> m_dry;
  //! What is lit, as it was drawn.
  struct Lit
  {
    int step{-1};
    bool on{};
    bool operator==(const Lit&) const noexcept = default;
  };
  std::vector<Lit> m_lit;
  //! The first lane shown, and what the wheel did of the next one.
  int m_first{};
  int m_wheel{};

  enum class Drag : uint8_t
  {
    None,
    //! Every step under the mouse becomes m_drawing.
    Draw,
    BlockEnd,
    //! On a step that is on: up or down, or along the steps
    Step,
    Height,
    Input,
    //! A level of a lane
    Level,
    //! A number, upwards.
    Value,
    //! A bar under the mouse, or all of them.
    Bar,
    Bars,
    Select,
    Reorder
  };
  //! What was there when the gesture started: each move edits it anew.
  Pattern m_before;
  Scenario::PatternRow* m_patterns{};
  Process::LevelDrag m_level;
  Process::StepHeightDrag m_heights;
  Hit m_pressed;
  Hit m_hover;
  void showCursor(Qt::CursorShape shape);
  std::optional<Qt::CursorShape> m_cursorShape;
  std::optional<QPointF> m_mouse;
  Process::FullViewIcon m_open;
  //! Of the name of this lane
  QPointer<Process::TextEditor> m_editor;
  int32_t m_typedLane{};
  QPointF m_origin;
  double m_bottom{};
  int32_t m_selected{};
  int m_dropAt{-1};
  std::optional<LanePlace> m_dropPlace;
  Selection m_selection;
  //! What the gesture went over: lanes, by index, and their steps
  std::vector<std::pair<int, int>> m_drawn;
  QPointF m_drawnTo;
  Process::BlockEndDrag<Process::StepState> m_blockEnd;
  score::BarsDrag m_bars;
  int m_value{};
  ossia::time_signature m_signature{4, 4};
  Process::StepField m_field{Process::StepField::Velocity};
  //! The pattern stays the same during a gesture
  Process::ShownPattern::Hold m_held;
  Drag m_drag{};
  Process::StepState m_drawing{};
  bool m_edited{};
  bool m_onAdd{};
  bool m_patternPicked{};
  bool m_alone{};
  //! The selected lane stays in view when the size changes, until it is scrolled
  bool m_keepsSelected{};
  bool m_showsValues{};
  bool m_showsMixer{};
};
}
