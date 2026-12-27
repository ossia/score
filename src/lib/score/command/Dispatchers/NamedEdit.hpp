#pragma once
#include <score/command/Command.hpp>
#include <score/command/Dispatchers/OpenGesture.hpp>

#include <QObject>
#include <QPointer>

#include <cstdint>
#include <memory>

namespace score
{
class CommandStack;

//! What is added, then gets the name typed for it: a single undo step, unless
//! something else changes in between.
class SCORE_LIB_BASE_EXPORT NamedEdit
{
public:
  explicit NamedEdit(const CommandStackFacade& stack);
  ~NamedEdit();
  NamedEdit(const NamedEdit&) = delete;
  NamedEdit& operator=(const NamedEdit&) = delete;

  //! Until it is named, or finish()
  void add(std::unique_ptr<Command> cmd);
  //! Changes with each add()
  int32_t current() const noexcept { return m_current; }
  //! A step of its own if `added` is not what waits for its name
  void name(int32_t added, std::unique_ptr<Command> cmd);
  void finish();
  //! Along with what asks for the name
  void finishWith(const QObject& editor);

private:
  void endStep();

  const CommandStackFacade& m_stack;
  const QPointer<CommandStack> m_commands;
  OpenGesture m_gesture;
  int32_t m_current{};
  bool m_open{};
  QObject m_listener;
};
}
