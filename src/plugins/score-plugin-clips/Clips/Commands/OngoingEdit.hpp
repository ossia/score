#pragma once
#include <Clips/Commands/ClipCommands.hpp>

#include <QObject>

#include <functional>
#include <memory>

namespace Clips
{
/**
 * @brief What a gesture changes in the document as it goes, in one undo step.
 *
 * What else changes the document meanwhile, an undo among others, was made for
 * the document as the gesture has it: it has to come after in the history.
 * `interrupted` is called before, for the gesture to end.
 *
 * What the gesture itself causes, by a script for instance, is a part of it and
 * does not end it.
 */
class SCORE_PLUGIN_CLIPS_TEST_EXPORT OngoingEdit
{
public:
  OngoingEdit(const score::DocumentContext& ctx, std::function<void()> interrupted);
  ~OngoingEdit();
  OngoingEdit(const OngoingEdit&) = delete;
  OngoingEdit& operator=(const OngoingEdit&) = delete;

  //! Only for edits which add and remove nothing. What they cause may delete
  //! the owner of this.
  template <typename Cmd>
  void update(EditBuilder& edit)
  {
    auto next = edit.finish();
    if(next.empty() || applying())
      return;
    if(!continues(next))
      begin(std::make_unique<Cmd>(std::move(next)));
    apply();
  }

  //! False if it leaves everything as it was: there is no undo step then.
  bool commit();
  void revert();

private:
  struct Gesture;

  bool applying() const noexcept;
  bool continues(const Edit& next);
  void begin(std::unique_ptr<Command::ClipsCommand> command);
  void apply();
  static void push(const score::DocumentContext& ctx, Gesture& gesture);

  const score::DocumentContext& m_ctx;
  std::shared_ptr<Gesture> m_gesture;
  QObject m_listener;
};
}
