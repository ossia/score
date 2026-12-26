#pragma once
#include <score/command/NestedEdits.hpp>

#include <score_lib_base_export.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace score
{
class CommandStack;
class CommandStackFacade;

/**
 * @brief What a gesture did to the document and has not pushed yet
 *
 * What the gesture causes is a part of it. It is pushed before another edit that
 * deletes objects, which may be those that it is about, and before an undo, a
 * redo or a save: what follows in the gesture is then another step.
 *
 * Another edit that deletes nothing does not end it, or a script that writes
 * now and then would cut a drag in many steps.
 */
class SCORE_LIB_BASE_EXPORT OpenGesture
{
public:
  struct Edit
  {
    std::unique_ptr<Command> cmd;
    NestedCommands nested;
  };

  explicit OpenGesture(const CommandStackFacade& stack);
  //! What was done stays done, and is pushed
  ~OpenGesture();
  OpenGesture(const OpenGesture&) = delete;
  OpenGesture& operator=(const OpenGesture&) = delete;

  //! The command to update, if any
  Command* last() const noexcept;
  bool applying() const noexcept;

  void begin(std::unique_ptr<Command> cmd);
  //! Applies the last command. This may cause the deletion of the gesture.
  void apply();
  //! If it fails, only what it caused before stays
  void applyNew();

  //! For a rollback. Nothing while the gesture is being applied.
  std::vector<Edit> take();
  void commit();

  //! The object of the gesture is gone
  void targetDestroyed();

private:
  friend class CommandStack;
  struct State
  {
    std::vector<Edit> edits;
    CommandStack* stack{};
    int64_t destroyedObjects{};
    //! What was being applied when it was begun, and caused it
    const void* cause{};
    bool abandoned{};

    bool applying() const noexcept;
    void push();
  };

  const CommandStackFacade& m_stack;
  std::shared_ptr<State> m_state{std::make_shared<State>()};
};
}
