#pragma once
#include <Process/StepGrid/ShownPattern.hpp>

#include <score_plugin_midi_export.h>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <array>
#include <vector>

class QGraphicsScene;
class QGraphicsView;
class QAction;
class QCheckBox;
class QComboBox;
class QFormLayout;
class QHBoxLayout;
class QPushButton;
class QLabel;
class QLineEdit;
class QSpacerItem;
class QSpinBox;
class QToolButton;
namespace score
{
struct DocumentContext;
}
namespace Patternist
{
class ProcessModel;
class View;
class Controller;

//! The full editor: the pattern bank, the pattern tools, the grid with mute
//! and solo per lane, and the lane panel.
//!
//! Without `grid` it is the process's UI, in a window or docked, with a grid of
//! its own.
//! With the `grid` of the process's full view, it is the tools above it and
//! lanePanel() the panel beside it: the grid and the main view's actions
//! (copy, paste and the others) are the full view's.
class SCORE_PLUGIN_MIDI_TEST_EXPORT Editor final : public QWidget
{
public:
  Editor(
      ProcessModel& model, const score::DocumentContext& ctx, QWidget* parent,
      View* grid = nullptr);
  ~Editor() override;

  QWidget* lanePanel() const noexcept { return m_lanePanel; }

private:
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;
  QWidget* makeLanePanel();
  void fitLanePanel();
  void updateLanePanel();
  void showStepMenu(int lane, int step, QPoint screen);
  void updateBank();
  void updatePatternControls();
  void fitGrid();
  //! The selected steps when there are some, the whole pattern otherwise.
  void setRings(bool b);
  void copy();
  void paste();
  void clear();
  void addShortcuts();

  QPointer<ProcessModel> m_model;
  Controller* m_controller{};

  QHBoxLayout* m_bank{};
  std::vector<QToolButton*> m_bankButtons;
  QToolButton* m_addPattern{};
  QToolButton* m_removePattern{};
  //! Whether the scenes choose the pattern
  QToolButton* m_follow{};
  QToolButton* m_paste{};
  QLabel* m_status{};
  QToolButton* m_select{};

  QSpinBox* m_laneLength{};
  QSpinBox* m_laneDivision{};
  QSpinBox* m_laneVelocity{};
  QCheckBox* m_perHit[4]{};
  std::array<QWidget*, 2> m_perHitRows{};
  QFormLayout* m_laneForm{};
  QAction* m_addAccent{};
  QAction* m_addSlide{};
  QSpinBox* m_pulses{};
  QSpinBox* m_rotation{};
  QComboBox* m_combine{};
  QLineEdit* m_name{};
  //! What plays does not replace the pattern in an editor that is seen
  Process::ShownPattern::Hold m_held;
  QSpinBox* m_steps{};
  QSpinBox* m_rate{};
  int m_playing{-1};
  int m_pending{-1};
  int m_waiting{-1};
  QTimer m_blinking;

  QWidget* m_lanePanel{};
  QToolButton* m_showLanePanel{};
  //! As wide as the grid and the panel need, once it is asked for
  QSpacerItem* m_room{};
  QLabel* m_bankLabel{};
  QGraphicsScene* m_scene{};
  QGraphicsView* m_graphics{};
  View* m_view{};
};
}
