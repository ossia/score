#pragma once
#include <Process/FullViewIcon.hpp>
#include <Process/LayerView.hpp>
#include <Process/Style/Level.hpp>
#include <Process/TextEditor.hpp>

#include <Scenario/DialogWidget/PickProcess.hpp>

#include <ossia/detail/hash_map.hpp>

#include <NoteRack/FilePicture.hpp>
#include <NoteRack/PadDrop.hpp>
#include <NoteRack/Process.hpp>

#include <QBasicTimer>
#include <QPointer>

#include <bitset>
#include <functional>
#include <optional>

namespace NoteRack
{
/**
 * @brief The pads of a note rack, as on a controller: four by four, the lowest
 * note at the bottom left, one bank of 16 notes at a time.
 *
 * Shown alone, a bar under them has what the selected pad has besides its graph
 * and its levels, and separates them from the room of the graph.
 *
 * It only asks for edits; the presenter makes the commands. A gesture is a
 * series of edits ended by a call to `editFinished`.
 */
class SCORE_PLUGIN_NODAL_EXPORT View final
    : public Process::LayerView
    , public Scenario::AddsProcesses
    , public Nano::Observer
{
  W_OBJECT(View)
public:
  enum class Part : uint8_t
  {
    Nothing,
    //! index: the bank.
    Bank,
    //! index: the note, for what follows too.
    Pad,
    //! The sign of a port, see portAt.
    PadPort,
    //! In a small pad, only while they are on.
    PadMute,
    PadSolo,
    PadVolume,
    PadPan,
    //! Between the pads and the bar.
    Split,
    //! Under the bar, while there is no graph to show.
    Nodes,
    //! Those of the selected pad, in the bar.
    Color,
    Name,
    Note,
    UpTo,
    Cuts,
    Sends,
    Gate,
    Outlets,
    Menu
  };
  struct Hit
  {
    Part part{};
    int index{-1};
    //! Several can answer to the same note, 0: none does.
    int32_t pad{};
    bool operator==(const Hit&) const noexcept = default;
  };

  View(const Model& model, QGraphicsItem* parent);
  ~View() override;

  //! What is there, and where it is.
  Hit hit(QPointF pos) const noexcept;
  QRectF rect(Hit h) const noexcept;
  bool has(Part part) const noexcept;

  int bank() const noexcept { return m_bank; }
  void showBank(int bank);
  int32_t selectedPad() const noexcept { return m_selected; }
  //! And its bank.
  void selectPad(int32_t id);
  //! Of a click at this height in a pad: the higher the louder
  [[nodiscard]] static uint8_t velocityAt(const QRectF& pad, double y) noexcept;

  //! A press that may still change something, and its end without any change.
  bool inGesture() const noexcept { return m_drag != Drag::None; }
  void cancelGesture();
  //! As it is now
  void finishGesture();
  bool inEdit() const noexcept { return m_drag == Drag::Value || m_drag == Drag::Level; }

  static std::optional<Process::Level> levelOf(Part part) noexcept;
  //! Of the selected pad, in one step
  void enterLevel(Process::Level level, double value);

  //! Types the name of a pad over the one that is there.
  void editName(int32_t pad, std::function<void(QString)> done);
  Process::TextEditor* editor() const noexcept { return m_editor; }

  void setAlone(bool b);
  double padsHeight() const noexcept;
  //! Where the graph of the selected pad goes, empty when it is closed.
  QRectF nodesRect() const noexcept;
  static double minimumAloneHeight() noexcept;

  //! The place that is selected when no pad is.
  std::optional<uint8_t> selectedPlace() const noexcept;
  //! None of its pads. -1: no place either
  void selectPlace(int note);

  //! The port of the rack that a sign of a pad is about.
  const Process::Port* portAt(QPointF pos) const noexcept;
  //! Whether what was dropped last goes to the notes that the files are named after.
  [[nodiscard]] bool dropsByName() const noexcept { return m_dropByName; }
  //! Where what is dropped there goes first.
  PadPlace placeAt(QPointF pos) const noexcept;

  //! Shown on the pads until the next press or the next change of the pads.
  void setMessage(QString text);
  const QString& message() const noexcept { return m_message; }

  bool addProcessAt(QPointF scenePos) override;

  void padSelected(int32_t id) E_SIGNAL(SCORE_PLUGIN_NODAL_EXPORT, padSelected, id)

  //! Set by the presenter.
  struct Actions
  {
    std::function<void(NoteRack::Pad)> edit;
    std::function<void()> editFinished;
    std::function<void()> editCancelled;
    std::function<void(int32_t, uint8_t)> play;
    //! To another note: with the pad there, if there is one.
    std::function<void(int32_t, int32_t, uint8_t)> move;
    //! It leaves the window it is shown in.
    std::function<void(int32_t)> dragOut;
    //! Ask for a process: for a new pad, or for the graph of one. Without any
    //! note: the next free one.
    std::function<void(std::optional<uint8_t>)> newPad;
    std::function<void(int32_t)> addTo;
    std::function<void(int32_t)> rename;
    std::function<void(int32_t)> chooseColor;
    std::function<void(int32_t)> chooseCuts;
    std::function<void(int32_t)> chooseGate;
    std::function<void(int32_t)> chooseOutlets;
    std::function<void(int32_t)> menu;
    //! The nodes have another room.
    std::function<void()> split;
    std::function<bool(const QMimeData&)> canDrop;
    //! How many pads it fills
    std::function<std::vector<std::optional<uint8_t>>(const QMimeData&)> droppedPads;
    std::function<void()> renameSelected;
    std::function<void()> muteSelected;
    std::function<void()> duplicateSelected;
    //! The graph of the pad.
    std::function<void(int32_t)> open;
    std::function<void(const Process::Port&)> selectPort;
  } actions;

private:
  [[nodiscard]] QColor padBody(const Pad& pad, bool enabled) const;
  void paint_impl(QPainter*) const override;
  bool sceneEvent(QEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
  void dragEnterEvent(QGraphicsSceneDragDropEvent* event) override;
  void dragMoveEvent(QGraphicsSceneDragDropEvent* event) override;
  void timerEvent(QTimerEvent*) override;
  void dragLeaveEvent(QGraphicsSceneDragDropEvent* event) override;
  void dropEvent(QGraphicsSceneDragDropEvent* event) override;
  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;

  QRectF cell(int note) const noexcept;
  double cellWidth() const noexcept;
  double cellHeight() const noexcept;
  double banksWidth() const noexcept;
  double padsBottom() const noexcept;
  double padsRight() const noexcept;
  QRectF barRect() const noexcept;
  //! Empty where there is no room.
  QRectF fieldRect(Part part) const noexcept;
  bool canSplit() const noexcept;
  void dragSplit(double y);
  void padsChanged();
  //! The selected pad does not stay out of sight, where keys would act on it.
  void chooseBank(int bank);

  //! The keys that move from pad to pad and act on them.
  static bool isKey(const QKeyEvent& event) noexcept;
  void moveCursor(int dx, int dy);
  void setCursorNote(int note, bool last);
  void release();
  void play(Hit h, double y);
  void dragValue(QPointF pos);
  void setLevel(Process::Level level, double value);

  QString toolTipOf(Hit h) const;
  void followHelp();
  void paintBanks(QPainter&) const;
  void paintPad(QPainter&, int note, bool markAtRest) const;
  //! Of the pad or of the place that the keys are for
  void paintBorder(QPainter& p, const QRectF& r) const;
  //! The line of the name of a pad that is high enough for two
  QRectF titleRect(const NoteRack::Pad& pad) const noexcept;
  //! What is left for the name of a pad, before its ports or its note
  QRectF nameRect(const NoteRack::Pad& pad) const noexcept;
  QRectF typedPlace(const NoteRack::Pad& pad) const noexcept;
  bool isTyped(int32_t pad, bool inBar) const noexcept;
  //! The pad whose title is pointed at, if it opens
  std::optional<Process::TitleLine> title() const;
  //! All of a small one is its title.
  bool isOnTitle(const NoteRack::Pad& pad, QPointF pos) const noexcept;
  //! What moves a pad: the line of its name, or the left of a small one
  QRectF handleRect(const NoteRack::Pad& pad) const noexcept;
  //! On the + of an empty place
  bool isOnAdd(Hit h, QPointF pos) const noexcept;
  void paintBar(QPainter&) const;
  void paintPicture(
      QPainter&, const NoteRack::Pad& pad, const QRectF& r, const QBrush& brush) const;
  void paintMessage(QPainter&) const;
  void updateLights();
  void dragOver(QPointF pos);

  const Model& m_model;

  enum class Drag : uint8_t
  {
    None,
    //! A pad that may be taken to another note.
    Pad,
    Moving,
    //! Each pad that the mouse goes over
    Playing,
    //! A number, upwards.
    Value,
    Level,
    Split
  };
  Process::LevelDrag m_level;
  mutable ossia::hash_map<int32_t, FilePicture> m_files;
  Hit m_pressed;
  Hit m_hover;
  std::optional<QPointF> m_mouse;
  Process::FullViewIcon m_open;
  //! Of the name of this pad, in the bar or on the pad
  QPointer<Process::TextEditor> m_editor;
  int32_t m_typedPad{};
  bool m_typedInBar{};
  void showCursor(Qt::CursorShape shape);
  std::optional<Qt::CursorShape> m_cursorShape;
  //! True if they changed
  bool readDropKeys(QGraphicsSceneDragDropEvent& event);
  std::optional<Hit> m_drop;
  //! What is dragged fills these ones.
  std::bitset<128> m_filled;
  //! What is dragged, with the notes that it asks for
  std::vector<std::optional<uint8_t>> m_dropped;
  bool m_dropByName{};
  QPointF m_origin;
  QString m_message;
  QBasicTimer m_bankTimer;
  int32_t m_selected{};
  //! The one the mouse plays.
  int32_t m_played{};
  //! What was there when the pads last changed.
  std::vector<int32_t> m_known;
  //! What is drawn
  Model::Lights m_lights;
  int m_selectedNote{-1};
  int m_bank{2};
  //! The note where the keyboard is, when no pad is selected.
  int m_cursor{-1};
  int m_value{};
  //! Of the pads, when the drag of the bar started.
  double m_splitFrom{};
  Drag m_drag{};
  bool m_edited{};
  bool m_onAdd{};
  //! Shown since the last key, until the mouse is used.
  bool m_showCursor{};
  bool m_alone{};
  bool m_isPlaying{};
  mutable bool m_refreshing{};
};
}
