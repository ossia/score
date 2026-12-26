#pragma once
#include <score/application/ApplicationComponents.hpp>
#include <score/command/CommandData.hpp>
#include <score/plugins/StringFactoryKeySerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>

#include <core/command/CommandStack.hpp>
namespace score
{
//! Returns false if a command could not be made or replayed: the stack then
//! stops before it.
template <typename RedoFun>
bool loadCommandStack(
    const score::ApplicationComponents& components, DataStreamWriter& writer,
    score::CommandStack& stack, RedoFun redo_fun)
{
  std::vector<score::CommandData> undoStack, redoStack;
  writer.writeTo(undoStack);
  writer.writeTo(redoStack);

  writer.checkDelimiter();

  // The stack owns its commands (see ~CommandStack).
  qDeleteAll(stack.undoable());
  stack.undoable().clear();
  qDeleteAll(stack.redoable());
  stack.redoable().clear();

  bool ok = true;
  stack.updateStack([&]() {
    stack.setSavedIndex(-1);

    // The replay stops at the first command unknown to this build
    auto make = [&](const score::CommandData& elt) -> score::Command* {
      try
      {
        return components.instantiateUndoCommand(elt);
      }
      catch(...)
      {
        return nullptr;
      }
    };

    for(const auto& elt : undoStack)
    {
      auto cmd = make(elt);
      if(cmd && redo_fun(cmd))
      {
        stack.undoable().push(cmd);
      }
      else
      {
        delete cmd;
        ok = false;
        break;
      }
    }

    if(ok)
    {
      for(const auto& elt : redoStack)
      {
        auto cmd = make(elt);
        if(!cmd)
        {
          ok = false;
          break;
        }
        stack.redoable().push(cmd);
      }
    }
  });
  return ok;
}
}
