#pragma once
#include <score/command/CommandStackFacade.hpp>

namespace SendStrategy
{
struct Simple
{
  static void send(const score::CommandStackFacade& stack, score::Command* other)
  {
    stack.redoAndPush(other);
  }
};

struct Quiet
{
  static void send(const score::CommandStackFacade& stack, score::Command* other)
  {
    stack.push(other);
  }
};

struct UndoRedo
{
  SCORE_LIB_BASE_EXPORT static void
  send(const score::CommandStackFacade& stack, score::Command* other);
};
}
namespace RedoStrategy
{
struct Redo
{
  static void redo(
      const score::CommandStackFacade& stack, score::Command& cmd,
      const score::NestedSink& nested)
  {
    stack.apply(cmd, nested);
  }
};

struct Quiet
{
  static void
  redo(const score::CommandStackFacade&, score::Command&, const score::NestedSink&)
  {
  }
};
}
