// The order of the commands of a macro when one submits another in its redo.
#include <score/command/AggregateCommand.hpp>
#include <score/command/Command.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <functional>
#include <stdexcept>
#include <string>
#include <utility>

namespace
{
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

//! Submits another command, then maybe throws, in its redo
class Reentrant final : public score::Command
{
public:
  Reentrant(std::function<void()> redo, std::function<void()> undo)
      : m_redo{std::move(redo)}
      , m_undo{std::move(undo)}
  {
  }

  const CommandGroupKey& parentKey() const noexcept override
  {
    static const CommandGroupKey k{"test"};
    return k;
  }
  const CommandKey& key() const noexcept override
  {
    static const CommandKey k{"Reentrant"};
    return k;
  }
  QString description() const override { return QStringLiteral("Reentrant"); }
  void undo(const score::DocumentContext&) const override { m_undo(); }
  void redo(const score::DocumentContext&) const override { m_redo(); }

protected:
  void serializeImpl(DataStreamInput&) const override { }
  void deserializeImpl(DataStreamOutput&) override { }

private:
  std::function<void()> m_redo, m_undo;
};
}

TEST_CASE("A command submitted by another one goes after it in a macro", "[unit][command]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& stack = doc->commandStack();
    std::string log;
    const auto say = [&](const char* s) { return [&log, s] { log += s; }; };

    RedoMacroCommandDispatcher<Group> macro{doc->context().commandStack};
    bool first = true, throws = false;
    auto outer = [&] {
      log += "A";
      if(std::exchange(first, false))
        macro.submit(new Reentrant{say("B"), say("b")});
      if(throws)
        throw std::runtime_error("no");
    };

    SECTION("in the order in which they started")
    {
      macro.submit(new Reentrant{outer, say("a")});
      macro.submit(new Reentrant{say("C"), say("c")});
      CHECK(log == "ABC");
      macro.commit();
      stack.undo();
      CHECK(log == "ABCcba");
      stack.redo();
      CHECK(log == "ABCcbaABC");
    }

    SECTION("and stays when the other one throws")
    {
      throws = true;
      CHECK_THROWS_AS(macro.submit(new Reentrant{outer, say("a")}), std::runtime_error);
      CHECK(macro.command()->count() == 1);
      macro.rollback();
      CHECK(log == "ABb");
    }
  });
}
