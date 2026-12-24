#pragma once
#include <score/command/NestedEdits.hpp>

#include <score_lib_base_export.h>

namespace score
{
class Command;
class CommandStack;
class SelectionStack;
struct DocumentContext;

/**
 * @brief A small abstraction layer over the score::CommandStack
 *
 * This is a restriction of the API of the score::CommandStack, which allows
 * a lot of things that only make sense in the context of the base software,
 * not plugins.
 *
 * It is meant to be used by plug-ins authors.
 */
class SCORE_LIB_BASE_EXPORT CommandStackFacade
{
private:
  score::CommandStack& m_stack;

public:
  explicit CommandStackFacade(score::CommandStack& stack);

  const score::DocumentContext& context() const;
  score::SelectionStack& selectionStack() const;

  void push(score::Command* cmd) const;
  void redoAndPush(score::Command* cmd) const;

  //! For the commands that are applied before they are pushed, see
  //! CommandStack::apply(). Redoing them directly would put in the history,
  //! before them, the edits that they cause.
  void apply(const score::Command& cmd, NestedCommands& nested) const;
  void apply(const score::Command& cmd, const NestedSink& nested) const;
  void revert(NestedCommands&& nested, const std::function<void()>& undo) const;
  void push(score::Command* cmd, NestedCommands&& nested) const;

  void disableActions() const;
  void enableActions() const;
};
}
