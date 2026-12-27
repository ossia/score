#pragma once
#include <QFocusEvent>
#include <QTextDocument>
#include <QTextEdit>

#include <verdigris>

namespace Scenario
{
class CommentEdit final : public QTextEdit
{
  W_OBJECT(CommentEdit)
public:
  CommentEdit(const QString& comment, QWidget* parent)
      : QTextEdit{comment, parent}
  {
    setMouseTracking(true);
  }

  void leaveEvent(QEvent* ev) override
  {
    QTextEdit::leaveEvent(ev);
    finish();
  }

  void focusOutEvent(QFocusEvent* ev) override
  {
    QTextEdit::focusOutEvent(ev);
    if(isEdited() && ev->reason() != Qt::ActiveWindowFocusReason
       && ev->reason() != Qt::PopupFocusReason)
      finish();
  }

  //! What was typed is not told by editingFinished() yet
  bool isEdited() const { return document()->isModified(); }

public:
  void editingFinished() W_SIGNAL(editingFinished);

private:
  void finish()
  {
    editingFinished();
    document()->setModified(false);
  }
};
}
