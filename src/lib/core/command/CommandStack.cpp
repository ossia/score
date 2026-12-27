// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Command.hpp>
#include <score/command/Dispatchers/SendStrategy.hpp>
#include <score/command/Validity/ValidityCheckerList.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/IdentifiedObjectAbstract.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/widgets/MessageBox.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QScopeGuard>

#include <utility>

#include <wobjectimpl.h>

#include <optional>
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
  for(auto& gesture : m_gestures)
  {
    gesture->stack = nullptr;
    gesture->edits.clear();
  }
  qDeleteAll(m_undoable);
  qDeleteAll(m_redoable);
}

void CommandStack::opened(std::shared_ptr<OpenGesture::State> gesture)
{
  gesture->stack = this;
  std::erase_if(m_gestures, [&](const auto& other) {
    return other == gesture || other->edits.empty();
  });
  m_gestures.push_back(std::move(gesture));
}

const void* CommandStack::currentCause() const noexcept
{
  if(m_applying)
    return m_applying;
  return m_replaying ? &m_replaying : nullptr;
}

void CommandStack::settle(Gestures which)
{
  if(which == Gestures::All)
    aboutToSettle();
  if(m_gestures.empty())
    return;
  const auto destroyed = IdentifiedObjectAbstract::destroyedCount();
  const auto cause = currentCause();
  // Pushing them calls this again
  const auto gestures = m_gestures;
  for(const auto& gesture : gestures)
  {
    if(gesture->edits.empty() || gesture->applying())
      continue;
    const bool ends
        = which == Gestures::All || (which == Gestures::Caused && gesture->cause == cause)
          || (which == Gestures::Outdated
              && (gesture->abandoned || gesture->destroyedObjects != destroyed));
    if(ends)
      gesture->push();
  }
  std::erase_if(m_gestures, [](const auto& gesture) { return gesture->edits.empty(); });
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
  if(!changing())
    settle(Gestures::All);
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
  if(changing())
    return;
  settle(Gestures::All);
  aboutToChange();
  // What commits on aboutToChange pushes a command, which replaces the redo
  // history: the index may be out of reach
  while(index >= 0 && currentIndex() != index)
  {
    if(index < currentIndex())
    {
      if(!canUndo() || !undoQuiet())
        break;
    }
    else
    {
      if(!canRedo() || !redoQuiet())
        break;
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

bool CommandStack::replay(bool undoing)
{
  if(changing())
    return false;
  settle(Gestures::All);
  aboutToChange();
  auto& from = undoing ? m_undoable : m_redoable;
  auto& to = undoing ? m_redoable : m_undoable;
  // An edit committed on aboutToChange replaces the redo history
  if(historyLocked() || from.empty())
    return false;

  std::optional<QString> error;
  updateStack([&] {
    const auto cmd = from.pop();
    try
    {
      Replaying r{m_replaying};
      SelectionStack::Batch b{m_ctx.selectionStack};
      undoing ? cmd->undo(m_ctx) : cmd->redo(m_ctx);
      settle(Gestures::Caused);
    }
    catch(const std::exception& e)
    {
      error = QString::fromUtf8(e.what());
    }
    catch(...)
    {
      error = tr("unknown error");
    }

    if(error)
    {
      from.push(cmd);
      return;
    }

    to.push(cmd);
    saveIndexChanged(isAtSavedIndex());
    undoing ? sig_undo() : sig_redo();
  });

  if(!error)
    return true;

  const auto text = undoing ? tr("\"%1\" could not be undone: %2")
                            : tr("\"%1\" could not be redone: %2");
  score::warning(
      qApp ? QApplication::activeWindow() : nullptr, tr("Error"),
      text.arg(from.top()->description(), *error));
  return false;
}

bool CommandStack::undoQuiet()
{
  return replay(true);
}

bool CommandStack::redoQuiet()
{
  return replay(false);
}

struct CommandStack::Applying
{
  CommandStack& stack;
  const NestedSink& sink;
  Applying* const enclosing{std::exchange(stack.m_applying, this)};
  ~Applying() { stack.m_applying = enclosing; }
};

void CommandStack::apply(const Command& cmd, const NestedSink& nested)
{
  // What was edited until now is before `cmd`
  if(!m_replaying)
    aboutToChange();

  const auto settleOutdated = [this] {
    if(!changing())
      settle(Gestures::Outdated);
  };
  try
  {
    Applying a{*this, nested};
    {
      SelectionStack::Batch b{m_ctx.selectionStack};
      cmd.redo(m_ctx);
    }
    // What it caused is after
    if(!m_replaying)
    {
      settle(Gestures::Caused);
      aboutToChange();
    }
  }
  catch(...)
  {
    settleOutdated();
    throw;
  }
  settleOutdated();
}

void CommandStack::apply(const Command& cmd, NestedCommands& nested)
{
  if(std::exchange(nested.applied, true))
    collectPending(nested);
  nested.before = int(nested.commands.size());

  const auto restore
      = qScopeGuard([&, was = std::exchange(nested.applying, true)] {
    nested.applying = was;
  });
  apply(cmd, [&nested](Command* edit) { nested.commands.emplace_back(edit); });
}

void CommandStack::collectPending(NestedCommands& nested)
{
  if(m_replaying)
    return;
  const NestedSink sink
      = [&nested](Command* edit) { nested.commands.emplace_back(edit); };
  Applying a{*this, sink};
  aboutToChange();
}

void CommandStack::revert(NestedCommands&& nested, const std::function<void()>& undo)
{
  Replaying r{m_replaying};
  SelectionStack::Batch b{m_ctx.selectionStack};
  while(!nested.commands.empty())
  {
    const auto last = std::move(nested.commands.back());
    nested.commands.pop_back();
    ifStillThere([&] { last->undo(m_ctx); });
  }
  nested = {};
  undo();
  settle(Gestures::Caused);
}

bool CommandStack::pushNested(Command* cmd)
{
  if(m_replaying)
  {
    const std::unique_ptr<Command> discarded{cmd};
    // What undoing it causes in turn stays as it is, or it could go on forever
    if(!m_discarding)
    {
      m_discarding = true;
      const auto restore = qScopeGuard([&] { m_discarding = false; });
      SelectionStack::Batch b{m_ctx.selectionStack};
      ifStillThere([&] { cmd->undo(m_ctx); });
    }
    return true;
  }

  if(m_applying)
  {
    // What the sink pushes goes to the enclosing one
    const auto current = std::exchange(m_applying, m_applying->enclosing);
    const auto restore = qScopeGuard([&] { m_applying = current; });
    current->sink(cmd);
    return true;
  }
  return false;
}

void CommandStack::redoAndPushStep(Command* cmd, bool local)
{
  aboutToChange();
  std::unique_ptr<Command> step{cmd};
  if(m_replaying)
    return;

  NestedCommands nested;
  try
  {
    apply(*cmd, nested);
  }
  catch(...)
  {
    // They were made, and stay
    for(auto& edit : nested.commands)
      pushStep(edit.release(), local);
    throw;
  }
  if(!nested.commands.empty())
    step = std::make_unique<NestedEdits>(step.release(), std::move(nested));
  pushStep(step.release(), local);
}

void CommandStack::redoAndPush(Command* cmd)
{
  redoAndPushStep(cmd, true);
}

void CommandStack::redoAndPushQuiet(Command* cmd)
{
  redoAndPushStep(cmd, false);
}

void CommandStack::push(Command* cmd)
{
  pushStep(cmd, true);
}

void CommandStack::pushQuiet(Command* cmd)
{
  pushStep(cmd, false);
}

void CommandStack::push(Command* cmd, NestedCommands&& nested)
{
  collectPending(nested);
  if(nested.commands.empty())
    push(cmd);
  else
    push(new NestedEdits{cmd, std::move(nested)});
  nested = {};
}

void CommandStack::pushStep(Command* cmd, bool local)
{
  aboutToChange();
  if(pushNested(cmd))
    return;
  settle(Gestures::Outdated);

  updateStack([&]() {
    if(local)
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

void CommandStackFacade::apply(const Command& cmd, NestedCommands& nested) const
{
  m_stack.apply(cmd, nested);
}

void CommandStackFacade::apply(const Command& cmd, const NestedSink& nested) const
{
  m_stack.apply(cmd, nested);
}

void CommandStackFacade::revert(
    NestedCommands&& nested, const std::function<void()>& undo) const
{
  m_stack.revert(std::move(nested), undo);
}

void CommandStackFacade::push(Command* cmd, NestedCommands&& nested) const
{
  m_stack.push(cmd, std::move(nested));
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
  stack.revert({}, [&] { other->undo(stack.context()); });
  stack.redoAndPush(other);
}
