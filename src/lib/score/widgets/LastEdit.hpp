#pragma once
#include <score/document/DocumentContext.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QAbstractSpinBox>
#include <QEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <functional>
#include <utility>

namespace score
{
//! The notches of a wheel on a field, or a key held down in it, are one edit: the
//! last one, once they stop. It can be undone before.
class LastEdit final : public QObject
{
public:
  //! The edits may use `editor`, which owns the field
  LastEdit(QAbstractSpinBox& field, QObject& editor, const DocumentContext& ctx)
      : QObject{&field}
      , m_editor{editor}
      , m_commands{&ctx.document.commandStack()}
  {
    m_wait.setSingleShot(true);
    m_wait.setInterval(250);
    connect(&m_wait, &QTimer::timeout, this, &LastEdit::submit);
    connect(&field, &QAbstractSpinBox::editingFinished, this, &LastEdit::submit);
    connect(m_commands, &CommandStack::aboutToSettle, this, &LastEdit::submit);
    field.installEventFilter(this);
  }
  ~LastEdit() override { take(); }

  //! In place of the one that waits. Nothing is done once `edited` is gone.
  void set(const QObject& edited, std::function<void()> edit)
  {
    m_edited = &edited;
    if(!std::exchange(m_edit, std::move(edit)) && m_commands)
      m_commands->beginPendingStep(tr("Change a value"));
    m_wait.start();
  }

  void submit()
  {
    if(const auto edit = take(); edit && m_edited)
      edit();
  }

private:
  std::function<void()> take()
  {
    m_wait.stop();
    if(m_edit && m_commands)
      m_commands->endPendingStep();
    return std::exchange(m_edit, {});
  }

  //! With nothing typed in the field, the keys are about the document
  bool undoesDocument(QEvent& event) const
  {
    const auto& key = static_cast<const QKeyEvent&>(event);
    if(!key.matches(QKeySequence::Undo) && !key.matches(QKeySequence::Redo))
      return false;
    const auto text = parent()->findChild<const QLineEdit*>();
    return text && !text->isUndoAvailable() && !text->isRedoAvailable();
  }

  bool eventFilter(QObject* watched, QEvent* event) override
  {
    if(event->type() == QEvent::ShortcutOverride && undoesDocument(*event))
    {
      event->ignore();
      return true;
    }
    if(event->type() == QEvent::Hide && m_edit)
    {
      // This may come from a command that removes what is edited
      QMetaObject::invokeMethod(
          &m_editor, [edited = m_edited, edit = take()] {
        if(edited)
          edit();
      }, Qt::QueuedConnection);
    }
    return QObject::eventFilter(watched, event);
  }

  QObject& m_editor;
  const QPointer<CommandStack> m_commands;
  QTimer m_wait;
  QPointer<const QObject> m_edited;
  std::function<void()> m_edit;
};
}
