#pragma once
#include <QStringList>
#include <QToolButton>
#include <QWidget>

#include <score_plugin_dataset_export.h>

#include <verdigris>

#include <functional>
#include <vector>

class QButtonGroup;
namespace Dataset
{
/**
 * @brief A tool button drawn as the pattern editor draws its own: framed and
 * filled at rest, so that it reads as a button, the skin's accent when down
 * or checked, so that a checked option reads as one under every style.
 */
class SCORE_PLUGIN_DATASET_EXPORT ChipButton final : public QToolButton
{
public:
  explicit ChipButton(const QString& text, QWidget* parent);
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

  //! Centred by default; a long text is elided in its middle either way
  void setTextAlignment(Qt::Alignment a);
  Qt::Alignment textAlignment() const noexcept { return m_align; }

  //! The colours it is painted with at rest, not hovered: frame and fill
  static QColor restFrame();
  static QColor restFill();

  //! A close mark after the text, as score's other close buttons draw it: a
  //! cross in the skin's colours, highlighted with the chip under the mouse
  void setCloseMark(bool on);
  bool closeMark() const noexcept { return m_closeMark; }
  //! Where it is drawn, in the button
  QRectF closeMarkRect() const noexcept;
  //! Its side, and the room it takes after the text
  static constexpr double closeMarkSide = 7.;
  static constexpr int closeMarkRoom = 7 + 8;

private:
  void paintEvent(QPaintEvent*) override;
  Qt::Alignment m_align{Qt::AlignCenter};
  bool m_closeMark{};
};

/**
 * @brief A choice of a few options as adjacent toggle buttons, one of them
 * down: the checkable tool buttons in a group that score's editors use, in
 * the skin's colours.
 */
class SCORE_PLUGIN_DATASET_EXPORT Segmented final : public QWidget
{
  W_OBJECT(Segmented)
public:
  Segmented(const QStringList& labels, QWidget* parent);
  ~Segmented() override;

  int currentIndex() const noexcept;
  //! Does not call onChanged.
  void setCurrentIndex(int i);
  void setItemEnabled(int i, bool enabled);
  bool itemEnabled(int i) const;
  ChipButton* button(int i) const { return m_buttons[i]; }
  int count() const noexcept { return int(m_buttons.size()); }

  //! An option chosen by the user
  std::function<void(int)> onChanged;

private:
  QButtonGroup* m_group{};
  std::vector<ChipButton*> m_buttons;
};
}
