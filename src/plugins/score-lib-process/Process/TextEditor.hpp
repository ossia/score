#pragma once
#include <QBasicTimer>
#include <QColor>
#include <QFont>
#include <QGraphicsObject>
#include <QRectF>
#include <QString>

#include <score_lib_process_export.h>

#include <functional>
#include <memory>

class QLineEdit;
class QTextLayout;

namespace Process
{
//! How a text is while it is edited. By default as in the headers of a grid.
struct SCORE_LIB_PROCESS_EXPORT EditedText
{
  EditedText();

  QFont font;
  QColor color;
  //! Of a text that its item does not draw: what is behind it
  QColor ground;
  //! The item draws it, with TextEditor::draw, in the place of its own
  bool drawnByItem{};
};

/**
 * A line of text which is typed in an item: has the keyboard, and the mouse where the
 * text is. The item draws it where it draws the text otherwise, so that there is
 * nothing over it.
 *
 * It ends, and deletes itself, with Return, Escape, a click elsewhere, or when it loses
 * the keyboard.
 */
class SCORE_LIB_PROCESS_EXPORT TextEditor final : public QGraphicsObject
{
public:
  TextEditor(
      QGraphicsItem& over, QRectF where, const QString& text,
      std::function<void(QString)> done, const EditedText& look);
  ~TextEditor() override;

  //! What is typed, never shown itself
  [[nodiscard]] QLineEdit& line() const noexcept { return *m_line; }

  //! Of the text, in the item: it starts at its left, its capitals are in the middle
  [[nodiscard]] const QRectF& place() const noexcept { return m_place; }
  void setPlace(const QRectF& where);

  //! The text with the caret and what is selected, in the coordinates of the item.
  //! `where`: its place, now
  void draw(QPainter& p, const QRectF& where, const QColor& ink);

  //! Leaves it, with or without what was typed
  void finish(bool validated);

  [[nodiscard]] QRectF boundingRect() const override;

private:
  void paint(QPainter*, const QStyleOptionGraphicsItem*, QWidget*) override;
  bool sceneEvent(QEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;
  void timerEvent(QTimerEvent* event) override;
  void focusInEvent(QFocusEvent* event) override;
  void focusOutEvent(QFocusEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void inputMethodEvent(QInputMethodEvent* event) override;
  QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
  void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;

  void lay(QTextLayout& layout) const;
  [[nodiscard]] int positionAt(double x) const;
  [[nodiscard]] double caretX(const QTextLayout& layout) const;
  //! Scrolls no more than it has to
  void showCaret(const QTextLayout& layout, double width);
  void changed();
  void refresh();

  // The edits, the keys of the platform and the clipboard are those of a line edit,
  // which is not shown.
  std::unique_ptr<QLineEdit> m_line;
  std::function<void(QString)> m_done;
  EditedText m_look;
  QRectF m_place;
  QString m_preedit;
  int m_preeditCaret{};
  //! What does not fit at the left
  double m_scroll{};
  QBasicTimer m_blink;
  bool m_caretShown{true};
};

//! `where` is the place of the text, in the coordinates of the item. `done` gets it when
//! it is validated or left, and is not called after Escape.
SCORE_LIB_PROCESS_EXPORT TextEditor* editText(
    QGraphicsItem& over, QRectF where, const QString& text,
    std::function<void(QString)> done, const EditedText& look = {});

//! Whether something is typed there, in the coordinates of the scene
[[nodiscard]] SCORE_LIB_PROCESS_EXPORT bool
isTextEdited(const QGraphicsScene& scene, const QRectF& where);
}
