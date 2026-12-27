#pragma once
#include <score/widgets/TimeMode.hpp>

#include <ossia-qt/time.hpp>

#include <QPointer>
#include <QWidget>

#include <optional>

#include <score_lib_base_export.h>

class QStyleOptionFrame;

namespace score
{
/**
 * @brief The TimeSpinBox class
 *
 * Adapted for the score usage in various duration widgets.
 */

struct BarSpinBox;
struct SecondSpinBox;
struct FlicksSpinBox;

class SCORE_LIB_BASE_EXPORT TimeSpinBox final : public QWidget
{
  W_OBJECT(TimeSpinBox)
public:
  TimeSpinBox(QWidget* parent = nullptr);
  ~TimeSpinBox();

  //! 0 by default; a negative minimum lets the box show and edit times
  //! before zero, e.g. a start offset delaying a process.
  void setMinimumTime(ossia::time_value t);
  void setMaximumTime(ossia::time_value t);
  void setTime(ossia::time_value t);
  ossia::time_value time() const noexcept;
  //! Shown instead of the time until it is edited: what the box is about does
  //! not have a single one.
  void setPlaceholder(const QString& text);
  [[nodiscard]] bool hasPlaceholder() const noexcept { return !m_placeholder.isEmpty(); }
  void timeChanged(ossia::time_value t) E_SIGNAL(SCORE_LIB_BASE_EXPORT, timeChanged, t)
  void editingFinished() E_SIGNAL(SCORE_LIB_BASE_EXPORT, editingFinished)
  //! The editor is closed, after the signals of the edit: `confirmed` with
  //! Return on a time, which can be the one it had
  void editorClosed(bool confirmed)
      E_SIGNAL(SCORE_LIB_BASE_EXPORT, editorClosed, confirmed)
  void wheelEvent(QWheelEvent* event) override;

  //! Types the time, as a double click or F2 does. With `confirm`, leaving
  //! without Return changes nothing.
  void openEditor(bool confirm = false);

  void mousePressEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void paintEvent(QPaintEvent* event) override;
  void initStyleOption(QStyleOptionFrame* option) const noexcept;
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

private:
  void updateTime();
  void clampTime() noexcept;
  QString editedText() const;
  std::optional<int64_t> parseEdited(const QString& text, TimeMode mode) const;

  QPointer<QWidget> m_editor;
  QString m_placeholder;
  QPoint m_startPos{};
  int64_t m_prevY{};
  int64_t m_travelledY{};

  int64_t m_origFlicks{};
  int64_t m_flicks{};
  int64_t m_minimum{};
  int64_t m_maximum{ossia::time_value::infinite_min};

  ossia::bar_time m_barTime{};

  enum GrabbedHandle
  {
    None,
    Bar,
    Quarter,
    Semiquaver,
    Cent
  } m_grab{None};
  //! The pointer went up or down since the press
  bool m_dragged{};

  friend struct BarSpinBox;
  friend struct SecondSpinBox;
  friend struct FlicksSpinBox;
};
}
