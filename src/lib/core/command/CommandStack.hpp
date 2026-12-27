#pragma once
#include <score/tools/Debug.hpp>
#include <score/command/Command.hpp>
#include <score/command/Dispatchers/OpenGesture.hpp>
#include <score/command/NestedEdits.hpp>
#include <score/command/Validity/ValidityChecker.hpp>

#include <QObject>
#include <QStack>
#include <QString>

#include <memory>
#include <vector>

#include <verdigris>

namespace score
{
class Document;

/**
 * \class score::CommandStack
 *
 * Mostly equivalent to QUndoStack, but has added signals / slots.
 * They are used to send & receive the commands to the network, for instance.
 *
 * This class should never be used directly to send commands.
 * Instead, the various command dispatchers, in score/command/Dispatchers
 * should be used.
 */
class SCORE_LIB_BASE_EXPORT CommandStack final : public QObject
{
  W_OBJECT(CommandStack)

  friend class CommandBackupFile;
  friend struct CommandStackBackup;

public:
  explicit CommandStack(const score::Document& ctx, QObject* parent = nullptr);
  ~CommandStack();

  /**
   * @brief Enable the "undo" and "redo" user actions.
   *
   * Allows blocking of undo and redo.
   * Used in ongoing command classes, to prevent doing undo-redo
   * while performing an ongoing action (moving something for instance).
   */
  void enableActions();

  /**
   * @brief Disable the "undo" and "redo" user actions.
   * @see enableActions
   */
  void disableActions();

  /**
   * @brief Nothing is undone or redone until unlockHistory()
   *
   * Unlike disableActions(), which only greys the user actions out, this
   * holds for every way to undo: canUndo() and canRedo() are false and the
   * stack does not move. Commands can still be pushed. Calls nest.
   */
  void lockHistory();
  void unlockHistory();
  bool historyLocked() const noexcept { return m_historyLocked > 0; }

  bool canUndo() const;

  bool canRedo() const;

  //! Text shown currently in the undo action
  QString undoText() const;

  //! Text shown currently in the redo action
  QString redoText() const;

  int size() const;

  const score::Command* command(int index) const;
  int currentIndex() const;

  void markCurrentIndexAsSaved();

  //! The document as it is now was written to its file. With a pending step,
  //! which can still be reverted, no index is the one of the file.
  void documentSaved();

  bool isAtSavedIndex() const;

  //! Whether a command is being undone or redone
  bool isReplaying() const noexcept { return m_replaying; }

  //! Whether a command is being applied, undone or redone: what this causes
  //! cannot undo nor redo, as the history does not have it yet.
  bool changing() const noexcept { return m_applying || m_replaying; }

  //! An edit applied before its command is pushed: the document counts as
  //! modified until endPendingEdit().
  void beginPendingEdit();
  void endPendingEdit();

  //! Edits that will be pushed as one command later, e.g. those of a macro.
  //! They can be undone already: who holds them pushes them on aboutToChange().
  //! What was undone before them cannot be redone anymore.
  void beginPendingStep(const QString& description);
  void endPendingStep();

  //! Undoes `cmd`, which was applied but never pushed, as undo() would.
  void revert(const score::Command& cmd);

  QStack<score::Command*>& undoable() { return m_undoable; }
  QStack<score::Command*>& redoable() { return m_redoable; }
  const QStack<score::Command*>& undoable() const { return m_undoable; }
  const QStack<score::Command*>& redoable() const { return m_redoable; }

  const score::DocumentContext& context() const { return m_ctx; }

  /**
   * @brief Emitted when a command was pushed on the stack
   * @param cmd the command that was pushed
   */
  void localCommand(score::Command* cmd)
      E_SIGNAL(SCORE_LIB_BASE_EXPORT, localCommand, cmd)

  /**
   * @brief Emitted when the user calls "Undo"
   */
  void localUndo() E_SIGNAL(SCORE_LIB_BASE_EXPORT, localUndo)

  /**
   * @brief Emitted when the user calls "Redo"
   */
  void localRedo() E_SIGNAL(SCORE_LIB_BASE_EXPORT, localRedo)

  void localIndexChanged(int v) E_SIGNAL(SCORE_LIB_BASE_EXPORT, localIndexChanged, v)

  void canUndoChanged(bool b) E_SIGNAL(SCORE_LIB_BASE_EXPORT, canUndoChanged, b)
  void canRedoChanged(bool b) E_SIGNAL(SCORE_LIB_BASE_EXPORT, canRedoChanged, b)

  void undoTextChanged(QString b) E_SIGNAL(SCORE_LIB_BASE_EXPORT, undoTextChanged, b)
  void redoTextChanged(QString b) E_SIGNAL(SCORE_LIB_BASE_EXPORT, redoTextChanged, b)

  void indexChanged(int b) E_SIGNAL(SCORE_LIB_BASE_EXPORT, indexChanged, b)

  void stackChanged() E_SIGNAL(SCORE_LIB_BASE_EXPORT, stackChanged)

  void saveIndexChanged(bool b) E_SIGNAL(SCORE_LIB_BASE_EXPORT, saveIndexChanged, b)

  // These signals are low-level and are sent on each operation that
  // affects the stacks
  void sig_undo() E_SIGNAL(SCORE_LIB_BASE_EXPORT, sig_undo)
  void sig_redo() E_SIGNAL(SCORE_LIB_BASE_EXPORT, sig_redo)
  void sig_push() E_SIGNAL(SCORE_LIB_BASE_EXPORT, sig_push)
  void sig_indexChanged() E_SIGNAL(SCORE_LIB_BASE_EXPORT, sig_indexChanged)
  //! Before a command is pushed, undone or redone, or the document marked as
  //! saved, while the stack is still as it was: what holds an uncommitted edit
  //! commits it there
  void aboutToChange() E_SIGNAL(SCORE_LIB_BASE_EXPORT, aboutToChange)
  //! Before an undo, a redo or a save: what waits for the end of an edit to
  //! make it makes it now
  void aboutToSettle() E_SIGNAL(SCORE_LIB_BASE_EXPORT, aboutToSettle)

  void setIndex(int index);
  W_INVOKABLE(setIndex)
  void setIndexQuiet(int index);
  W_INVOKABLE(setIndexQuiet)

  // These ones do not send signals. False if nothing was undone or redone: a
  // command that throws stays where it was, and the user is told.
  bool undoQuiet();
  W_INVOKABLE(undoQuiet)
  bool redoQuiet();
  W_INVOKABLE(redoQuiet)

  /**
   * @brief push Pushes a command on the stack
   * @param cmd The command
   *
   * Calls cmd::redo()
   */
  void redoAndPush(score::Command* cmd);
  W_INVOKABLE(redoAndPush)

  /**
   * @brief quietPush Pushes a command on the stack
   * @param cmd The command
   *
   * Does NOT call cmd::redo()
   *
   * While another command is undone or redone, `cmd` is undone and deleted: the
   * history already has what the other one caused.
   */
  void push(score::Command* cmd);
  W_INVOKABLE(push, (score::Command*))

  /**
   * @brief pushAndEmit Pushes a command on the stack and emit relevant signals
   * @param cmd The command
   */
  void redoAndPushQuiet(score::Command* cmd);
  W_INVOKABLE(redoAndPushQuiet)
  void pushQuiet(score::Command* cmd);
  W_INVOKABLE(pushQuiet)

  //! Redoes `cmd`. The commands pushed meanwhile are added to `nested` and not
  //! to the history, where they would be before the one that caused them. For a
  //! command that is updated and applied again, `nested` is the same each time.
  void apply(const score::Command& cmd, NestedCommands& nested);
  void apply(const score::Command& cmd, const NestedSink& nested);

  //! Undoes what was applied but never pushed: `nested`, then what `undo` does.
  void revert(NestedCommands&& nested, const std::function<void()>& undo);

  //! Pushes `cmd` and `nested` as one step.
  void push(score::Command* cmd, NestedCommands&& nested);

  //! Nothing happens, nor is said, while the history is locked or changing()
  void undo()
  {
    if(historyLocked() || changing())
      return;
    settle(Gestures::All);
    aboutToChange();
    if(!canUndo())
      return;
    if(undoQuiet())
      localUndo();
  }
  W_INVOKABLE(undo)

  void redo()
  {
    if(historyLocked() || changing())
      return;
    settle(Gestures::All);
    aboutToChange();
    if(!canRedo())
      return;
    if(redoQuiet())
      localRedo();
  }
  W_INVOKABLE(redo)

public:
  template <typename Callable>
  /**
   * @brief updateStack Updates the undo / redo stack
   * @param c A function object of prototype void(void)
   *
   * This function takes care of keeping everything synced
   * in the GUI.
   */
  void updateStack(Callable&& c)
  {
    bool pre_canUndo{canUndo()}, pre_canRedo{canRedo()};

    m_checker();
    c();
    m_checker();

    if(pre_canUndo != canUndo())
      canUndoChanged(canUndo());

    if(pre_canRedo != canRedo())
      canRedoChanged(canRedo());

    if(canUndo())
      undoTextChanged(undoText());
    else
      undoTextChanged("");

    if(canRedo())
      redoTextChanged(redoText());
    else
      redoTextChanged("");

    indexChanged(m_undoable.size() - 1);
    stackChanged();
  }

  void setSavedIndex(int index);

  void validateDocument() const;

private:
  friend class OpenGesture;
  enum class Gestures
  {
    //! Those that the current command caused
    Caused,
    //! Those that may be about an object that is gone
    Outdated,
    All
  };
  void opened(std::shared_ptr<OpenGesture::State> gesture);
  void settle(Gestures which);
  const void* currentCause() const noexcept;

  bool replay(bool undoing);

  struct Applying;

  //! What is edited but not pushed goes to `nested`: it was edited after the
  //! command that `nested` is about.
  void collectPending(NestedCommands& nested);
  bool pushNested(score::Command* cmd);
  void pushStep(score::Command* cmd, bool local);
  void redoAndPushStep(score::Command* cmd, bool local);

  QStack<score::Command*> m_undoable;
  QStack<score::Command*> m_redoable;

  QString m_pendingStep;

  int m_savedIndex{};
  int m_pendingEdits{};
  int m_pendingSteps{};
  int m_historyLocked{};
  bool m_replaying{};
  bool m_discarding{};

  DocumentValidator m_checker;
  const score::DocumentContext& m_ctx;

  Applying* m_applying{};

  std::vector<std::shared_ptr<OpenGesture::State>> m_gestures;
};
}
W_REGISTER_ARGTYPE(score::Command*)
