// The actions with a shortcut show it in their tooltip, which their toolbar
// button takes: once, and the one that is set, also after it is changed in the
// settings.

#include <Scenario/Application/ScenarioActions.hpp>

#include <score/actions/Action.hpp>
#include <score/actions/ActionManager.hpp>

#include <core/presenter/CoreActions.hpp>

#include <QAction>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>

namespace
{
QString nameLine(const QString& tip)
{
  return tip.section(QLatin1Char('\n'), 0, 0);
}

QString native(const QKeySequence& keys)
{
  return keys.toString(QKeySequence::NativeText);
}

//! The keys at the end of the name: "Do it (S, M)" gives S and M
QStringList shownKeys(const QString& tip)
{
  const QString name = nameLine(tip);
  const auto open = name.lastIndexOf(QLatin1String(" ("));
  if(open < 0 || !name.endsWith(QLatin1Char(')')))
    return {};
  return name.mid(open + 2, name.size() - open - 3).split(QStringLiteral(", "));
}

score::Action makeAction(QAction& act, const QKeySequence& keys)
{
  return score::Action{&act, "&Do it", "ActionTooltipsTest", "Common", keys};
}
}

TEST_CASE("Every action with a shortcut shows it in its tooltip", "[integration][gui][actions]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    score::test::settle();

    int checked = 0;
    for(const auto& [key, action] : ctx.actions.get())
    {
      const auto* act = action.action();
      if(!act || act->shortcut().isEmpty())
        continue;
      const QString tip = act->toolTip();
      INFO(tip.toStdString());
      CHECK(shownKeys(tip).contains(native(act->shortcut())));
      checked++;
    }
    CHECK(checked > 30);

    const auto* create = ctx.actions.action<Actions::CreateTool>().action();
    REQUIRE(create);
    CHECK(create->shortcut() == QKeySequence{Qt::Key_A});
    CHECK(create->toolTip() == QStringLiteral("Create (A)"));

    // The keys that are shown are those that work, once
    for(const auto* act :
        {ctx.actions.action<Actions::Undo>().action(),
         ctx.actions.action<Actions::Redo>().action(),
         ctx.actions.action<Actions::SelectTool>().action()})
    {
      REQUIRE(act);
      INFO(act->toolTip().toStdString());
      QStringList keys;
      for(const auto& key : act->shortcuts())
        keys.push_back(native(key));
      REQUIRE(!keys.empty());
      CHECK(shownKeys(act->toolTip()) == QStringList{keys.front()});
      CHECK(nameLine(act->toolTip()).count(QLatin1Char('(')) == 1);
    }
    CHECK(
        ctx.actions.action<Actions::SelectTool>().action()->shortcuts()
        == QList<QKeySequence>{Qt::Key_S});
  });
}

TEST_CASE("The keys in an action's tooltip follow its shortcut", "[integration][gui][actions]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    const QKeySequence first{Qt::CTRL | Qt::Key_J}, second{Qt::ALT | Qt::Key_J};

    SECTION("Without a tooltip of its own, the action's name")
    {
      QAction act{QStringLiteral("Do it")};
      auto action = makeAction(act, first);
      CHECK(act.toolTip() == "Do it (" + native(first) + ")");
      action.setShortcut(second);
      CHECK(act.toolTip() == "Do it (" + native(second) + ")");
      action.setShortcut({});
      CHECK(act.toolTip() == "Do it");
    }

    SECTION("With help under the name")
    {
      QAction act;
      act.setToolTip("Do it\nWhat it does (at last)");
      auto action = makeAction(act, first);
      CHECK(act.toolTip() == "Do it (" + native(first) + ")\nWhat it does (at last)");
      action.setShortcut(second);
      CHECK(act.toolTip() == "Do it (" + native(second) + ")\nWhat it does (at last)");
    }

    SECTION("Already written in the tooltip, alone or with others")
    {
      for(const QString& end : {QStringLiteral(")"), QStringLiteral(", X)")})
      {
        const QString tip = "Do it (" + native(first) + end;
        QAction act;
        act.setToolTip(tip);
        makeAction(act, first);
        CHECK(act.toolTip() == tip);
      }
    }

    SECTION("After a name that ends with a parenthesis")
    {
      QAction act;
      act.setToolTip("Do it (again)");
      makeAction(act, first);
      CHECK(act.toolTip() == "Do it (again) (" + native(first) + ")");
    }

    SECTION("Without a shortcut, nothing is added")
    {
      QAction act{QStringLiteral("Do it")};
      makeAction(act, {});
      CHECK(act.toolTip() == "Do it");
      CHECK(act.statusTip() == "Do it");
    }
  });
}
