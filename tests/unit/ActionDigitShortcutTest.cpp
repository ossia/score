// An action reached with a digit shows the keys the keyboard types it with:
// on AZERTY, digits come with Shift
#include <score/actions/Action.hpp>
#include <score/actions/KeyboardLayout.hpp>

#include <QAction>
#include <QGuiApplication>
#include <QInputMethod>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>

TEST_CASE("A digit's shortcut is shown as the keyboard types it", "[actions]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto territory = QGuiApplication::inputMethod()->locale().territory();
    if(territory == QLocale::AnyTerritory)
      territory = QLocale::system().territory();
    const auto layout = score::layoutDigitsNeedShift();
    const bool azerty = layout.value_or(
        territory == QLocale::France || territory == QLocale::Belgium
        || territory == QLocale::Monaco);
    INFO(QLocale::territoryToString(territory).toStdString());
    // Run by ctest with a French locale: that branch is the one exercised
    if(!layout && qEnvironmentVariableIsSet("SCORE_TEST_EXPECT_AZERTY"))
      CHECK(azerty);

    QAction act;
    score::Action a{
        &act,
        QStringLiteral("Nodes"),
        score::ActionKey{"TestNodes"},
        score::ActionGroupKey{"Test"},
        QKeySequence{QStringLiteral("Ctrl+2")},
        QKeySequence{QStringLiteral("Ctrl+Shift+2")}};
    // Both are taken, the one typed first
    REQUIRE(act.shortcuts().size() == 2);
    CHECK(
        act.shortcut()
        == QKeySequence{azerty ? QStringLiteral("Ctrl+Shift+2") : QStringLiteral("Ctrl+2")});

    // Not a digit: in the order given
    QAction other;
    score::Action b{
        &other,
        QStringLiteral("Other"),
        score::ActionKey{"TestOther"},
        score::ActionGroupKey{"Test"},
        QKeySequence{QStringLiteral("Ctrl+K")},
        QKeySequence{QStringLiteral("Ctrl+Shift+K")}};
    CHECK(other.shortcut() == QKeySequence{QStringLiteral("Ctrl+K")});
  });
}

#if defined(__APPLE__)
TEST_CASE("A layout tells whether its digits need Shift, whatever its language", "[actions]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    CHECK(score::layoutDigitsNeedShift("com.apple.keylayout.French") == true);
    CHECK(score::layoutDigitsNeedShift("com.apple.keylayout.US") == false);
    // French, to Qt
    CHECK(score::layoutDigitsNeedShift("com.apple.keylayout.Canadian-CSA") == false);
    CHECK(score::layoutDigitsNeedShift("com.apple.keylayout.SwissFrench") == false);
    CHECK(score::layoutDigitsNeedShift("no.such.layout") == std::nullopt);
  });
}
#endif
