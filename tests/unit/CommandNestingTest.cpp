// What a command submits while it is applied is a part of it, whatever the
// dispatcher that applies it.
#include <score/application/ApplicationComponents.hpp>
#include <score/command/AggregateCommand.hpp>
#include <score/command/Command.hpp>
#include <score/command/CommandData.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/command/Dispatchers/MultiOngoingCommandDispatcher.hpp>
#include <score/command/Dispatchers/OngoingCommandDispatcher.hpp>
#include <score/command/Dispatchers/SingleOngoingCommandDispatcher.hpp>
#include <score/command/NestedEdits.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <QPointer>

#include <array>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace
{
const CommandGroupKey& nestingTestKey()
{
  static const CommandGroupKey k{"test"};
  return k;
}

class NestingGroup final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(nestingTestKey(), NestingGroup, "Group")
};

//! Runs what it is given
class NestingCommand final : public score::Command
{
  SCORE_COMMAND_DECL(nestingTestKey(), NestingCommand, "Outer")
public:
  NestingCommand(std::function<void()> redo, std::function<void()> undo)
      : m_redo{std::move(redo)}
      , m_undo{std::move(undo)}
  {
  }
  void undo(const score::DocumentContext&) const override { m_undo(); }
  void redo(const score::DocumentContext&) const override { m_redo(); }

protected:
  void serializeImpl(DataStreamInput&) const override { }
  void deserializeImpl(DataStreamOutput&) override { }

private:
  std::function<void()> m_redo, m_undo;
};

//! A value that others follow
struct NestingControl : QObject
{
  int value{100};
  std::function<void()> changed;
  void set(int v)
  {
    if(std::exchange(value, v) != v && changed)
      changed();
  }
};

class SetNestingControl final : public score::Command
{
  SCORE_COMMAND_DECL(nestingTestKey(), SetNestingControl, "Set")
public:
  SetNestingControl(NestingControl& c, int v)
      : m_control{&c}
      , m_old{c.value}
      , m_new{v}
  {
  }
  bool compatible(NestingControl& c, int) const { return &c == m_control; }
  void update(NestingControl&, int v) { m_new = v; }
  void undo(const score::DocumentContext&) const override { m_control->set(m_old); }
  void redo(const score::DocumentContext&) const override { m_control->set(m_new); }

protected:
  void serializeImpl(DataStreamInput&) const override { }
  void deserializeImpl(DataStreamOutput&) override { }

private:
  NestingControl* m_control{};
  int m_old{}, m_new{};
};

struct NestingFixture
{
  score::Document& doc;
  score::CommandStack& stack{doc.commandStack()};
  const score::CommandStackFacade& facade{doc.context().commandStack};
  std::string log;
  std::function<void()> inner;

  std::function<void()> say(char c)
  {
    return [this, c] { log += c; };
  }
  // A copy, as it may replace itself
  void callInner()
  {
    if(const auto f = inner)
      f();
  }
  //! "A" and "a", each followed by what `inner` does
  score::Command* outer()
  {
    return new NestingCommand{
        [this] {
      log += 'A';
      callInner();
    },
        [this] {
      log += 'a';
      callInner();
    }};
  }
  score::Command* other() { return new NestingCommand{say('B'), say('b')}; }
};

template <typename F>
void withNesting(F&& f)
{
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    NestingFixture fix{*doc};
    f(fix);
  });
}
}

TEST_CASE("What a command submits is undone and redone with it", "[unit][command]")
{
  withNesting([](NestingFixture& f) {
    const int before = f.stack.currentIndex();
    const auto once = [&f](auto edit) {
      f.inner = [&f, edit] {
        f.inner = {};
        edit();
      };
    };
    const auto submitInner = [&f] { CommandDispatcher<>{f.facade}.submit(f.other()); };

    SECTION("a command alone")
    {
      once(submitInner);
      CommandDispatcher<>{f.facade}.submit(f.outer());
      CHECK(f.stack.undoText() == "Outer");
    }
    SECTION("a macro applied as it is made")
    {
      once(submitInner);
      RedoMacroCommandDispatcher<NestingGroup> macro{f.facade};
      macro.submit(f.outer());
      macro.commit();
    }
    SECTION("commands of a gesture")
    {
      once(submitInner);
      MultiOngoingCommandDispatcher gesture{f.facade};
      gesture.submit(f.outer());
      gesture.commit<NestingGroup>();
    }
    SECTION("submitted in the same gesture")
    {
      MultiOngoingCommandDispatcher gesture{f.facade};
      once([&] { gesture.submit(f.other()); });
      gesture.submit(f.outer());
      gesture.commit<NestingGroup>();
    }

    CHECK(f.log == "AB");
    REQUIRE(f.stack.currentIndex() == before + 1);
    f.stack.undo();
    CHECK(f.log == "ABba");
    f.stack.redo();
    CHECK(f.log == "ABbaAB");
  });
}

TEST_CASE("Undo and redo go back to the values that were seen", "[unit][command]")
{
  enum Dispatch
  {
    Ongoing,
    Single,
    Multi,
    Macro
  };
  enum Reaction
  {
    OnceOnTheOther,
    OnceOnTheSame,
    FollowsOnTheOther,
    FollowsOnBoth,
    WithTheGesture,
    PushedLater
  };
  const auto dispatch = GENERATE(Ongoing, Single, Multi, Macro);
  const auto reaction = GENERATE(
      OnceOnTheOther, OnceOnTheSame, FollowsOnTheOther, FollowsOnBoth, WithTheGesture,
      PushedLater);
  const bool commits = GENERATE(true, false);
  CAPTURE(dispatch, reaction, commits);

  withNesting([&](NestingFixture& f) {
    NestingControl a, b;
    const auto values = [&] { return std::array{a.value, b.value}; };
    const auto initial = values();
    const int before = f.stack.currentIndex();

    auto& ongoing = f.doc.context().dispatcher;
    SingleOngoingCommandDispatcher<SetNestingControl> single{f.facade};
    MultiOngoingCommandDispatcher multi{f.facade};
    RedoMacroCommandDispatcher<NestingGroup> macro{f.facade};
    const auto gesture = [&](NestingControl& c, int v) {
      switch(dispatch)
      {
        case Ongoing:
          ongoing.submit<SetNestingControl>(c, v);
          break;
        case Single:
          // Only for one object
          if(&c == &a)
            single.submit(c, v);
          else
            CommandDispatcher<>{f.facade}.submit<SetNestingControl>(c, v);
          break;
        case Multi:
          multi.submit<SetNestingControl>(c, v);
          break;
        case Macro:
          macro.submit(new SetNestingControl{c, v});
          break;
      }
    };
    const auto end = [&] {
      ongoing.commit();
      single.commit();
      multi.commit<NestingGroup>();
    };

    const auto set = [&](NestingControl& c, int v) {
      CommandDispatcher<>{f.facade}.submit<SetNestingControl>(c, v);
    };
    std::unique_ptr<score::Command> pending;
    const auto pushPending = [&] {
      if(pending)
        f.facade.push(pending.release());
    };
    const auto connection = QObject::connect(
        &f.stack, &score::CommandStack::aboutToChange, &f.stack, pushPending);

    int times = 0;
    a.changed = [&] {
      times++;
      switch(reaction)
      {
        case OnceOnTheOther:
          if(times == 1)
            set(b, 25);
          break;
        case OnceOnTheSame:
          if(times == 1)
            set(a, 25);
          break;
        case FollowsOnTheOther:
          set(b, a.value / 2);
          break;
        case FollowsOnBoth:
          set(b, a.value * 2);
          if(a.value % 2)
            set(a, a.value - 1);
          break;
        case WithTheGesture:
          set(b, a.value + 1);
          gesture(b, a.value + 2);
          end();
          set(b, a.value + 3);
          break;
        case PushedLater:
          if(!f.stack.isReplaying())
          {
            pending = std::make_unique<SetNestingControl>(b, a.value + 1);
            pending->redo(f.doc.context());
          }
          break;
      }
    };

    gesture(a, 51);
    gesture(a, 75);
    if(dispatch == Multi || dispatch == Macro)
    {
      gesture(b, 60);
      gesture(a, 33);
      gesture(b, 70);
      CHECK(b.value == 70);
    }
    else
    {
      gesture(a, 33);
    }
    const auto seen = values();

    if(commits)
    {
      end();
      macro.commit();
      CHECK(values() == seen);
      REQUIRE(f.stack.currentIndex() == before + 1);
      for(int i = 0; i < 2; i++)
      {
        f.stack.undo();
        CHECK(values() == initial);
        REQUIRE(f.stack.canRedo());
        f.stack.redo();
        CHECK(values() == seen);
      }
      CHECK(f.stack.currentIndex() == before + 1);
    }
    else
    {
      ongoing.rollback();
      single.rollback();
      multi.rollback();
      macro.rollback();
      CHECK(values() == initial);
      CHECK(f.stack.currentIndex() == before);
    }
    QObject::disconnect(connection);
    a.changed = {};
  });
}

TEST_CASE("What undo and redo cause is not a new edit", "[unit][command]")
{
  withNesting([](NestingFixture& f) {
    const int before = f.stack.currentIndex();

    SECTION("submitted")
    {
      f.inner = [&f] { CommandDispatcher<>{f.facade}.submit(f.other()); };
      CommandDispatcher<>{f.facade}.submit(f.outer());
      f.stack.undo();
      CHECK(f.log == "ABba");
      f.stack.redo();
      CHECK(f.log == "ABbaAB");
    }
    SECTION("applied, then pushed")
    {
      f.inner = [&f] {
        RedoMacroCommandDispatcher<NestingGroup> macro{f.facade};
        macro.submit(f.other());
        macro.commit();
      };
      CommandDispatcher<>{f.facade}.submit(f.outer());
      f.stack.undo();
      CHECK(f.log == "ABbaBb");
      f.stack.redo();
      CHECK(f.log == "ABbaBbABbB");
    }

    CHECK(f.stack.currentIndex() == before + 1);
    f.stack.undo();
    CHECK(f.stack.currentIndex() == before);
    CHECK(f.stack.canRedo());
  });
}

TEST_CASE("What a command submitted before it failed can be undone", "[unit][command]")
{
  withNesting([](NestingFixture& f) {
    const int before = f.stack.currentIndex();
    f.inner = [&f] {
      CommandDispatcher<>{f.facade}.submit(f.other());
      throw std::runtime_error("no");
    };
    CHECK_THROWS_AS(
        CommandDispatcher<>{f.facade}.submit(f.outer()), std::runtime_error);
    REQUIRE(f.stack.currentIndex() == before + 1);
    f.stack.undo();
    CHECK(f.log == "ABb");
  });
}

TEST_CASE("An edit with others in it can be read from a backup", "[unit][command]")
{
  withNesting([](NestingFixture& f) {
    const auto group = [](int count) {
      auto cmd = std::make_unique<score::NestedEdits>();
      for(int i = 0; i < count; i++)
        cmd->addCommand(new score::NestedEdits);
      return cmd;
    };
    score::NestedCommands nested;
    nested.commands.push_back(group(2));
    nested.commands.push_back(group(3));
    nested.before = 1;
    score::NestedEdits edits{group(1).release(), std::move(nested)};
    const score::CommandData data{edits};
    const std::unique_ptr<score::Command> read{
        f.doc.context().app.components.instantiateUndoCommand(data)};
    const auto same = dynamic_cast<score::NestedEdits*>(read.get());
    REQUIRE(same);
    std::vector<int> counts;
    for(const auto* cmd : same->commands())
    {
      const auto child = dynamic_cast<const score::NestedEdits*>(cmd);
      REQUIRE(child);
      counts.push_back(child->count());
    }
    CHECK(counts == std::vector{1, 2, 3});
    CHECK(score::CommandData{*same}.data == data.data);
  });
}
