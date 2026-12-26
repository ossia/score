#include "OpenGesture.hpp"

#include <score/command/CommandStackFacade.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/IdentifiedObjectAbstract.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <utility>

namespace score
{
bool OpenGesture::State::applying() const noexcept
{
  return !edits.empty() && edits.back().nested.applying;
}

void OpenGesture::State::push()
{
  auto steps = std::exchange(edits, {});
  if(steps.empty())
    return;
  auto& [first, step] = steps.front();
  const auto merged = [](Edit& e) -> std::unique_ptr<Command> {
    if(e.nested.commands.empty())
      return std::move(e.cmd);
    return std::make_unique<NestedEdits>(e.cmd.release(), std::move(e.nested));
  };
  if(steps.size() > 1)
  {
    first = merged(steps.front());
    step = {};
    step.commands.reserve(steps.size() - 1);
    for(std::size_t i = 1; i < steps.size(); i++)
      step.commands.push_back(merged(steps[i]));
  }
  stack->push(first.release(), std::move(step));
  stack->enableActions();
}

OpenGesture::OpenGesture(const CommandStackFacade& stack)
    : m_stack{stack}
{
}

OpenGesture::~OpenGesture()
{
  // Without a stack, the document is gone
  if(m_state->edits.empty() || !m_state->stack)
    return;
  auto& stack = *m_state->stack;
  if(stack.signalsBlocked() || stack.isReplaying())
    m_state->edits.clear();
  else if(stack.changing())
    m_state->abandoned = true;
  else
    m_state->push();
}

Command* OpenGesture::last() const noexcept
{
  return m_state->edits.empty() ? nullptr : m_state->edits.back().cmd.get();
}

bool OpenGesture::applying() const noexcept
{
  return m_state->applying();
}

void OpenGesture::begin(std::unique_ptr<Command> cmd)
{
  auto& stack = m_stack.context().document.commandStack();
  if(m_state->edits.empty())
  {
    m_state->cause = stack.currentCause();
    m_state->destroyedObjects = IdentifiedObjectAbstract::destroyedCount();
    stack.opened(m_state);
  }
  m_state->edits.push_back({std::move(cmd), {}});
}

void OpenGesture::apply()
{
  const auto state = m_state;
  auto& [cmd, nested] = state->edits.back();
  state->stack->apply(*cmd, nested);
  state->destroyedObjects = IdentifiedObjectAbstract::destroyedCount();
  if(state->abandoned)
    state->push();
}

void OpenGesture::applyNew()
{
  const auto state = m_state;
  try
  {
    apply();
  }
  catch(...)
  {
    if(!state->edits.empty())
    {
      auto made = std::move(state->edits.back().nested.commands);
      state->edits.pop_back();
      for(auto& cmd : made)
        state->edits.push_back({std::move(cmd), {}});
    }
    throw;
  }
}

std::vector<OpenGesture::Edit> OpenGesture::take()
{
  if(applying())
    return {};
  return std::exchange(m_state->edits, {});
}

void OpenGesture::commit()
{
  if(!applying())
    m_state->push();
}

void OpenGesture::targetDestroyed()
{
  if(m_state->edits.empty() || applying())
    return;
  auto& stack = *m_state->stack;
  // Otherwise it is pushed before the command that deleted the object
  if(stack.changing() && !stack.isReplaying())
    return;
  auto edits = take();
  if(!stack.isReplaying() && !stack.signalsBlocked())
    for(auto& edit : edits)
      for(auto& cmd : edit.nested.commands)
        stack.push(cmd.release());
  stack.enableActions();
}
}
