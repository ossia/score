// Edits that are applied before the command that holds them is pushed, as
// those of a script's macro: what the history says of them, and when they are
// asked for.

#include <score/command/AggregateCommand.hpp>
#include <score/command/Command.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

namespace
{
struct State
{
  int value{};
  bool replaying{};
};

class Add final : public score::Command
{
public:
  Add(State& s, const score::CommandStack& stack, int by)
      : m_state{s}
      , m_stack{stack}
      , m_by{by}
  {
  }

  const CommandGroupKey& parentKey() const noexcept override
  {
    static const CommandGroupKey k{"test"};
    return k;
  }
  const CommandKey& key() const noexcept override
  {
    static const CommandKey k{"Add"};
    return k;
  }
  QString description() const override { return QStringLiteral("Add"); }
  void undo(const score::DocumentContext&) const override
  {
    m_state.replaying = m_stack.isReplaying();
    m_state.value -= m_by;
  }
  void redo(const score::DocumentContext&) const override { m_state.value += m_by; }

protected:
  void serializeImpl(DataStreamInput&) const override { }
  void deserializeImpl(DataStreamOutput&) override { }

private:
  State& m_state;
  const score::CommandStack& m_stack;
  int m_by{};
};

class Group final : public score::AggregateCommand
{
public:
  using AggregateCommand::AggregateCommand;
  const CommandGroupKey& parentKey() const noexcept override
  {
    static const CommandGroupKey k{"test"};
    return k;
  }
  const CommandKey& key() const noexcept override
  {
    static const CommandKey k{"Group"};
    return k;
  }
  QString description() const override { return QStringLiteral("Group"); }
};
}

TEST_CASE("A step that is not pushed yet can be undone", "[unit][command]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& stack = doc->commandStack();
    State s;

    stack.redoAndPush(new Add{s, stack, 1});
    stack.undo();
    REQUIRE(stack.canRedo());
    REQUIRE_FALSE(stack.canUndo());

    // Applied, then held back.
    s.value += 10;
    score::Command* held = new Add{s, stack, 10};
    stack.beginPendingStep(QStringLiteral("Held"));
    CHECK(stack.canUndo());
    CHECK_FALSE(stack.canRedo());
    CHECK(stack.undoText() == "Held");
    CHECK_FALSE(stack.isAtSavedIndex());

    QObject::connect(&stack, &score::CommandStack::aboutToChange, &stack, [&] {
      if(!held)
        return;
      auto cmd = std::exchange(held, nullptr);
      stack.endPendingStep();
      stack.push(cmd);
    });

    SECTION("undo")
    {
      stack.undo();
      CHECK(s.value == 0);
      CHECK(s.replaying);
      CHECK(stack.size() == 1);
      stack.redo();
      CHECK(s.value == 10);
    }
    SECTION("redo has nothing left to redo")
    {
      stack.redo();
      CHECK(s.value == 10);
      CHECK(stack.currentIndex() == 1);
      CHECK(stack.size() == 1);
    }
    SECTION("saving")
    {
      stack.markCurrentIndexAsSaved();
      CHECK_FALSE(held);
      CHECK(stack.currentIndex() == 1);
      CHECK(stack.isAtSavedIndex());
    }
    SECTION("a locked history leaves it alone")
    {
      stack.lockHistory();
      CHECK_FALSE(stack.canUndo());
      stack.undo();
      CHECK(held);
      stack.unlockHistory();
      CHECK(stack.canUndo());
    }
    if(held)
    {
      stack.endPendingStep();
      delete std::exchange(held, nullptr);
    }
  });
}

TEST_CASE("Commands that were never pushed are reverted as an undo", "[unit][command]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& stack = doc->commandStack();
    State s;
    Group all{new Add{s, stack, 1}, new Add{s, stack, 10}, new Add{s, stack, 100}};
    all.redo(doc->context());
    REQUIRE(s.value == 111);

    auto last = all.takeLast();
    REQUIRE(last);
    stack.revert(*last);
    CHECK(s.value == 11);
    CHECK(s.replaying);
    CHECK_FALSE(stack.isReplaying());
    CHECK(all.count() == 2);
    CHECK(stack.size() == 0);

    while(all.takeLast())
      ;
    CHECK(all.count() == 0);
    CHECK(s.value == 11);
  });
}
