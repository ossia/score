// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Command.hpp>
#include <score/command/Dispatchers/SendStrategy.hpp>
#include <score/command/Validity/ValidityCheckerList.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/selection/SelectionStack.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <wobjectimpl.h>
W_OBJECT_IMPL(score::CommandStack)
namespace score
{
CommandStack::CommandStack(const score::Document& ctx, QObject* parent)
    : m_checker{score::AppComponents().interfaces<ValidityCheckerList>(), ctx}
    , m_ctx{ctx.context()}
{
  this->setObjectName("CommandStack");
  this->setParent(parent);
}

CommandStack::~CommandStack()
{
  qDeleteAll(m_undoable);
  qDeleteAll(m_redoable);
}

void CommandStack::enableActions()
{
  canUndoChanged(canUndo());
  canRedoChanged(canRedo());
}

void CommandStack::disableActions()
{
  canUndoChanged(false);
  canRedoChanged(false);
}

void CommandStack::lockHistory()
{
  m_historyLocked++;
  disableActions();
}

void CommandStack::unlockHistory()
{
  SCORE_ASSERT(m_historyLocked > 0);
  if(--m_historyLocked == 0)
    enableActions();
}

bool CommandStack::canUndo() const
{
  return !historyLocked() && (m_pendingSteps > 0 || !m_undoable.empty());
}

bool CommandStack::canRedo() const
{
  return !historyLocked() && m_pendingSteps == 0 && !m_redoable.empty();
}

QString CommandStack::undoText() const
{
  if(!canUndo())
    return tr("Nothing to undo");
  return m_pendingSteps > 0 ? m_pendingStep : m_undoable.top()->description();
}

QString CommandStack::redoText() const
{
  return canRedo() ? m_redoable.top()->description() : tr("Nothing to redo");
}

int CommandStack::size() const
{
  return m_undoable.size() + m_redoable.size();
}

const Command* CommandStack::command(int index) const
{
  if(index < m_undoable.size())
  {
    return m_undoable[index];
  }
  else if((index - m_undoable.size()) < m_redoable.size())
  {
    return m_redoable[m_redoable.size() - (index - m_undoable.size()) - 1];
  }
  else
  {
    return nullptr;
  }
}

int CommandStack::currentIndex() const
{
  return m_undoable.size();
}

void CommandStack::markCurrentIndexAsSaved()
{
  aboutToChange();
  m_pendingEdits = 0;
  setSavedIndex(currentIndex());
  saveIndexChanged(isAtSavedIndex());
}

void CommandStack::documentSaved()
{
  if(m_pendingSteps > 0)
  {
    setSavedIndex(-1);
    return;
  }
  // What pending edits changed is in the saved document
  m_pendingEdits = 0;
  setSavedIndex(currentIndex());
  saveIndexChanged(isAtSavedIndex());
}

bool CommandStack::isAtSavedIndex() const
{
  return m_pendingEdits == 0 && currentIndex() == m_savedIndex;
}

void CommandStack::beginPendingEdit()
{
  if(m_pendingEdits++ == 0)
    saveIndexChanged(isAtSavedIndex());
}

void CommandStack::endPendingEdit()
{
  if(m_pendingEdits > 0 && --m_pendingEdits == 0)
    saveIndexChanged(isAtSavedIndex());
}

void CommandStack::beginPendingStep(const QString& description)
{
  m_pendingStep = description;
  if(m_pendingSteps++ == 0)
  {
    enableActions();
    undoTextChanged(canUndo() ? undoText() : QString{});
    redoTextChanged({});
  }
  beginPendingEdit();
}

void CommandStack::endPendingStep()
{
  SCORE_ASSERT(m_pendingSteps > 0);
  if(--m_pendingSteps == 0)
  {
    m_pendingStep.clear();
    enableActions();
    undoTextChanged(canUndo() ? undoText() : QString{});
    redoTextChanged(canRedo() ? redoText() : QString{});
  }
  endPendingEdit();
}

void CommandStack::setIndexQuiet(int index)
{
  aboutToChange();
  // What commits on aboutToChange pushes a command, which replaces the redo
  // history: the index may be out of reach
  while(index >= 0 && currentIndex() != index)
  {
    if(index < currentIndex())
    {
      if(!canUndo())
        break;
      undoQuiet();
    }
    else
    {
      if(!canRedo())
        break;
      redoQuiet();
    }
  }

  saveIndexChanged(isAtSavedIndex());
  sig_indexChanged();
}

void CommandStack::setIndex(int index)
{
  if(index != currentIndex())
  {
    const int before = currentIndex();
    setIndexQuiet(index);
    // Where it went, if it moved: a locked history does not
    if(currentIndex() != before)
      localIndexChanged(currentIndex());
  }
}

namespace
{
struct Replaying
{
  bool& flag;
  const bool previous;
  explicit Replaying(bool& f)
      : flag{f}
      , previous{f}
  {
    flag = true;
  }
  ~Replaying() { flag = previous; }
};
}

void CommandStack::revert(const Command& cmd)
{
  Replaying r{m_replaying};
  SelectionStack::Batch b{m_ctx.selectionStack};
  cmd.undo(m_ctx);
}

void CommandStack::undoQuiet()
{
  aboutToChange();
  if(historyLocked() || m_undoable.empty())
    return;
  updateStack([&]() {
    auto cmd = m_undoable.pop();
    {
      Replaying r{m_replaying};
      SelectionStack::Batch b{m_ctx.selectionStack};
      cmd->undo(m_ctx);
    }
    m_redoable.push(cmd);

    saveIndexChanged(isAtSavedIndex());
    sig_undo();
  });
}

void CommandStack::redoQuiet()
{
  aboutToChange();
  // An edit committed on aboutToChange replaces the redo history
  if(historyLocked() || m_redoable.empty())
    return;
  updateStack([&]() {
    auto cmd = m_redoable.pop();
    {
      Replaying r{m_replaying};
      SelectionStack::Batch b{m_ctx.selectionStack};
      cmd->redo(m_ctx);
    }

    m_undoable.push(cmd);

    saveIndexChanged(isAtSavedIndex());
    sig_redo();
  });
}

void CommandStack::redoAndPush(Command* cmd)
{
  aboutToChange();
  {
    SelectionStack::Batch b{m_ctx.selectionStack};
    cmd->redo(m_ctx);
  }
  push(cmd);
}

void CommandStack::push(Command* cmd)
{
  aboutToChange();
  updateStack([&]() {
    localCommand(cmd);

    // We lose the state we saved
    if(currentIndex() < m_savedIndex)
      setSavedIndex(-1);

    // Push operation
    m_undoable.push(cmd);
    saveIndexChanged(isAtSavedIndex());

    if(!m_redoable.empty())
    {
      qDeleteAll(m_redoable);
      m_redoable.clear();
    }

    sig_push();
  });
}

void CommandStack::redoAndPushQuiet(Command* cmd)
{
  aboutToChange();
  {
    SelectionStack::Batch b{m_ctx.selectionStack};
    cmd->redo(m_ctx);
  }
  pushQuiet(cmd);
}

void CommandStack::pushQuiet(Command* cmd)
{
  aboutToChange();
  updateStack([&]() {
    // We lose the state we saved
    if(currentIndex() < m_savedIndex)
      setSavedIndex(-1);

    // Push operation
    m_undoable.push(cmd);
    saveIndexChanged(isAtSavedIndex());

    if(!m_redoable.empty())
    {
      qDeleteAll(m_redoable);
      m_redoable.clear();
    }

    sig_push();
  });
}

void CommandStack::setSavedIndex(int index)
{
  if(index != m_savedIndex)
  {
    m_savedIndex = index;
    saveIndexChanged(isAtSavedIndex());
  }
}

void CommandStack::validateDocument() const
{
  m_checker();
}

CommandStackFacade::CommandStackFacade(CommandStack& stack)
    : m_stack{stack}
{
}

const DocumentContext& CommandStackFacade::context() const
{
  return m_stack.context();
}

SelectionStack& CommandStackFacade::selectionStack() const
{
  return m_stack.context().selectionStack;
}

void CommandStackFacade::push(Command* cmd) const
{
  m_stack.push(cmd);
}

void CommandStackFacade::redoAndPush(Command* cmd) const
{
  m_stack.redoAndPush(cmd);
}

void CommandStackFacade::disableActions() const
{
  m_stack.disableActions();
}

void CommandStackFacade::enableActions() const
{
  m_stack.enableActions();
}

}

void SendStrategy::UndoRedo::send(
    const score::CommandStackFacade& stack, score::Command* other)
{
  {
    score::SelectionStack::Batch b{stack.selectionStack()};
    other->undo(stack.context());
  }
  stack.redoAndPush(other);
}
