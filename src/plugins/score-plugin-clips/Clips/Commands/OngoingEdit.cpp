#include "OngoingEdit.hpp"

#include <score/command/NestedEdits.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QScopedValueRollback>

#include <utility>
#include <vector>

namespace Clips
{
struct OngoingEdit::Gesture
{
  struct Step
  {
    std::unique_ptr<Command::ClipsCommand> command;
    score::NestedCommands nested;
  };
  std::vector<Step> steps;
  bool applying{};
  bool reverted{};
  bool abandoned{};
};

OngoingEdit::OngoingEdit(
    const score::DocumentContext& ctx, std::function<void()> interrupted)
    : m_ctx{ctx}
    , m_gesture{std::make_shared<Gesture>()}
{
  QObject::connect(
      &ctx.document.commandStack(), &score::CommandStack::aboutToChange, &m_listener,
      [this, interrupted = std::move(interrupted)] {
    if(!applying())
      interrupted();
  });
}

OngoingEdit::~OngoingEdit()
{
  if(applying())
    m_gesture->abandoned = true;
  else
    revert();
}

bool OngoingEdit::applying() const noexcept
{
  return m_gesture->applying;
}

bool OngoingEdit::continues(const Edit& next)
{
  if(m_gesture->steps.empty())
    return false;
  auto& [command, nested] = m_gesture->steps.back();
  // What it would start to change may have been changed by the nested edits:
  // its old state would not be that of before them.
  if(!nested.commands.empty() && !command->changesTheSameAs(next))
    return false;
  command->update(next);
  return true;
}

void OngoingEdit::begin(std::unique_ptr<Command::ClipsCommand> command)
{
  if(m_gesture->steps.empty())
    m_ctx.commandStack.disableActions();
  m_gesture->steps.push_back({std::move(command), {}});
}

void OngoingEdit::apply()
{
  const auto gesture = m_gesture;
  const auto& ctx = m_ctx;
  {
    QScopedValueRollback applying{gesture->applying, true};
    auto& [command, nested] = gesture->steps.back();
    ctx.commandStack.apply(*command, nested);
  }
  if(gesture->abandoned)
    push(ctx, *gesture);
  else if(std::exchange(gesture->reverted, false))
    revert();
}

void OngoingEdit::push(const score::DocumentContext& ctx, Gesture& gesture)
{
  auto steps = std::exchange(gesture.steps, {});
  for(auto i = steps.size() - 1; i > 0; i--)
  {
    auto& [command, nested] = steps[i];
    auto& previous = steps[i - 1].nested.commands;
    if(nested.commands.empty())
      previous.push_back(std::move(command));
    else
      previous.push_back(
          std::make_unique<score::NestedEdits>(command.release(), std::move(nested)));
  }
  auto& [command, nested] = steps.front();
  ctx.commandStack.push(command.release(), std::move(nested));
  ctx.commandStack.enableActions();
}

bool OngoingEdit::commit()
{
  const auto& steps = m_gesture->steps;
  if(steps.empty() || applying())
    return false;
  if(steps.size() == 1 && steps.front().nested.commands.empty()
     && steps.front().command->edit().changesNothing())
  {
    revert();
    return false;
  }
  push(m_ctx, *m_gesture);
  return true;
}

void OngoingEdit::revert()
{
  if(applying())
  {
    m_gesture->reverted = true;
    return;
  }
  auto steps = std::exchange(m_gesture->steps, {});
  if(steps.empty())
    return;
  const auto& stack = m_ctx.commandStack;
  stack.revert({}, [&] {
    for(auto it = steps.rbegin(); it != steps.rend(); ++it)
      stack.revert(std::move(it->nested), [&] { it->command->undo(m_ctx); });
  });
  stack.enableActions();
}
}
