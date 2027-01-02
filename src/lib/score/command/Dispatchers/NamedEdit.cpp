#include "NamedEdit.hpp"

#include <score/command/CommandStackFacade.hpp>
#include <score/document/DocumentContext.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <utility>

namespace score
{
NamedEdit::NamedEdit(const CommandStackFacade& stack)
    : m_stack{stack}
    , m_commands{&stack.context().document.commandStack()}
    , m_gesture{stack}
{
  QObject::connect(m_commands, &CommandStack::aboutToChange, &m_listener, [this] {
    if(!m_commands->changing())
      finish();
  });
}

NamedEdit::~NamedEdit()
{
  endStep();
}

void NamedEdit::endStep()
{
  if(std::exchange(m_open, false) && m_commands)
    m_commands->endPendingStep();
}

void NamedEdit::add(std::unique_ptr<Command> cmd)
{
  m_commands->aboutToChange();
  m_current++;
  const auto description = cmd->description();
  m_gesture.begin(std::move(cmd));
  m_gesture.applyNew();
  m_open = true;
  m_commands->beginPendingStep(description);
}

void NamedEdit::name(int32_t added, std::unique_ptr<Command> cmd)
{
  if(added != m_current || !m_gesture.last())
  {
    m_stack.redoAndPush(cmd.release());
    return;
  }
  m_gesture.begin(std::move(cmd));
  m_gesture.applyNew();
  finish();
}

void NamedEdit::finish()
{
  if(m_gesture.applying())
    return;
  endStep();
  m_gesture.commit();
}

void NamedEdit::finishWith(const QObject& editor)
{
  QObject::connect(
      &editor, &QObject::destroyed, &m_listener, [this, added = m_current] {
    if(added == m_current)
      finish();
  });
}
}
