#pragma once
#include <QLabel>
#include <QToolButton>
#include <QWidget>

#include <score_lib_base_export.h>

#include <verdigris>

class QCheckBox;

namespace Inspector
{
/**
 * @brief The label of a row of an inspector: a name, then the slot of a small
 * control, such as a check box or the button of a port.
 *
 * All have the same width in a panel, so that the fields of every form line up
 * in one column whatever the sections they are in. text() is the whole name;
 * it is drawn elided when there is no room for it.
 */
class SCORE_LIB_BASE_EXPORT RowLabel : public QLabel
{
  W_OBJECT(RowLabel)

public:
  explicit RowLabel(
      const QString& text = {}, QWidget* control = nullptr, QWidget* parent = nullptr);
  ~RowLabel() override;

  void setControl(QWidget* control);
  QWidget* control() const noexcept { return m_control; }

  //! Whether the name is cut for lack of room
  bool isElided() const;

  bool event(QEvent* event) override;

protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;

private:
  int nameWidth() const;
  void placeControl();

  QWidget* m_control{};
};

//! One of a few choices side by side: lit while it is the one in use
class SCORE_LIB_BASE_EXPORT ChoiceButton final : public QToolButton
{
  W_OBJECT(ChoiceButton)

public:
  //! `shortText`: what is written when there is no room for `text`
  explicit ChoiceButton(
      const QString& text, const QString& shortText = {}, QWidget* parent = nullptr);
  ~ChoiceButton() override;

protected:
  void paintEvent(QPaintEvent* event) override;

private:
  QString m_short;
};

/**
 * @brief A field, and the reason why the last value given to it was refused.
 *
 * The reason stays under the field until the next edit.
 */
class SCORE_LIB_BASE_EXPORT CheckedField final : public QWidget
{
  W_OBJECT(CheckedField)

public:
  explicit CheckedField(QWidget* field, QWidget* parent = nullptr);
  ~CheckedField() override;

  void refuse(const QString& reason);
  void accept();

private:
  QLabel* m_reason{};
};

//! The columns of the forms in `frame` follow its width: narrower labels in a
//! narrow panel.
SCORE_LIB_BASE_EXPORT void setupColumns(QWidget& frame);

//! The least width of a panel in which `widget` asks for `width` with the
//! columns it has now: it needs less once the labels are the narrow ones.
SCORE_LIB_BASE_EXPORT int minimumPanelWidth(const QWidget& widget, int width);

//! Gives the forms of `root`, made without Inspector::Layout, the columns and
//! spacing of the inspector.
SCORE_LIB_BASE_EXPORT void alignForms(QWidget& root);

//! The box of the skin is as dark as the fields: outlined, it shows when it is
//! not checked
SCORE_LIB_BASE_EXPORT void outlineBox(QCheckBox& box);

//! Space between the edge of the panel and the rows
SCORE_LIB_BASE_EXPORT int sideMargin() noexcept;

//! The window colour moved towards its text: a shade that stands out in both
//! dark and light skins
SCORE_LIB_BASE_EXPORT QColor raised(const QWidget& widget, double amount);
}
