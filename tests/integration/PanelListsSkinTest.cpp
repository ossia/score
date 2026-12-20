// The lists of the side panels follow the skin
#include <score/widgets/ApplicationStyle.hpp>

#include <core/view/Window.hpp>

#include <QAbstractItemView>
#include <QApplication>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Events.hpp>

#include <vector>

TEST_CASE(
    "The panels' lists take the colours of the skin chosen while score runs",
    "[integration][gui][skin]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto window = qobject_cast<score::View*>(ctx.mainWindow);
    REQUIRE(window);
    window->show();
    score::test::settle();
    const auto flat = [window] {
      std::vector<QAbstractItemView*> v;
      for(auto view : window->findChildren<QAbstractItemView*>())
        if(view->property("score_flat").toBool())
          v.push_back(view);
      return v;
    };
    REQUIRE(!flat().empty());

    // A light skin after a dark one
    const QPalette before = QApplication::palette();
    QPalette light = before;
    light.setColor(QPalette::Window, QColor{"#eff1f5"});
    light.setColor(QPalette::Base, QColor{"#ffffff"});
    light.setColor(QPalette::Text, QColor{"#4c4f69"});
    light.setColor(QPalette::WindowText, QColor{"#4c4f69"});
    QApplication::setPalette(light);
    score::test::settle();
    const QColor panel = score::surfaces(QApplication::palette()).panel;
    for(auto view : flat())
    {
      INFO(view->objectName().toStdString() << " " << view->metaObject()->className());
      CHECK(view->palette().color(QPalette::Base) == panel);
    }
    QApplication::setPalette(before);
    score::test::settle();
  });
}
