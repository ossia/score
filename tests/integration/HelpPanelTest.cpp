// The help panel at the bottom right: what is under the mouse, or a strategy
#include <core/view/HelperPanelDelegate.hpp>
#include <core/view/Window.hpp>

#include <QCoreApplication>
#include <QLabel>
#include <QStatusTipEvent>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Events.hpp>

TEST_CASE(
    "The help panel shows its strategy again when nothing has help to give",
    "[integration][gui][help]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto window = qobject_cast<score::View*>(ctx.mainWindow);
    REQUIRE(window);
    window->show();
    score::test::settle();
    const QString strategy = score::HelperPanelDelegate::defaultText();
    // Whatever an earlier test left under the mouse: nothing now
    {
      QStatusTipEvent none{QString{}};
      QCoreApplication::sendEvent(window, &none);
    }
    QLabel* panel{};
    for(auto* l : window->findChildren<QLabel*>())
      if(l->text() == strategy)
        panel = l;
    REQUIRE(panel);

    // A widget's help while the mouse is over it
    QStatusTipEvent over{QStringLiteral("Loop\nEnable looping")};
    QCoreApplication::sendEvent(window, &over);
    CHECK(panel->text().contains(QStringLiteral("Enable looping")));

    // Qt's empty tip when the mouse leaves it
    QStatusTipEvent left{QString{}};
    QCoreApplication::sendEvent(window, &left);
    CHECK(panel->text() == strategy);
  });
}
