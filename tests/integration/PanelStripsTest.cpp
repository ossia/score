// The panel buttons run in a column along each window edge, outside the
// splitter; the bottom panel's stay in the transport strip, above which it
// opens. The panels opened less often go to the far end of the left
// column; a pane folded with the splitter handle unchecks its button, and the
// panels' names can be written along the columns.

#include <score/widgets/ApplicationStyle.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentView.hpp>
#include <core/view/CentralViewStack.hpp>
#include <core/view/FixedTabWidget.hpp>
#include <core/view/Window.hpp>

#include <QAbstractItemView>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QMouseEvent>
#include <QSettings>
#include <QSplitter>
#include <QToolBar>
#include <QVBoxLayout>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Mouse.hpp>

namespace
{
// The button of the panel of that name
QWidget* button(score::FixedTabWidget& tabs, const QString& name)
{
  for(auto act : tabs.actionGroup()->actions())
    if(act->text() == name)
      return tabs.toolbar()->widgetForAction(act);
  return nullptr;
}

// Drags a splitter handle by dx, as the mouse does: QSplitterHandle reads the
// global positions.
void dragHandle(QWidget* handle, int dx)
{
  const QPoint from = handle->rect().center();
  const QPoint to = from + QPoint{dx, 0};
  const auto send = [&](QEvent::Type t, QPoint local, Qt::MouseButtons buttons) {
    QMouseEvent ev{
        t,       QPointF(local), QPointF(handle->mapToGlobal(local)), Qt::LeftButton,
        buttons, Qt::NoModifier};
    QApplication::sendEvent(handle, &ev);
  };
  send(QEvent::MouseButtonPress, from, Qt::LeftButton);
  for(int i = 1; i <= 10; i++)
    send(QEvent::MouseMove, from + (to - from) * i / 10, Qt::LeftButton);
  send(QEvent::MouseButtonRelease, to, Qt::NoButton);
  score::test::settle();
}
}

TEST_CASE("The panel buttons run along the window edges", "[integration][gui][panels]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto view = qobject_cast<score::View*>(ctx.mainWindow);
    REQUIRE(view);
    view->resize(1400, 900);
    view->show();
    score::test::settle();

    auto left = view->findChild<QWidget*>("LeftPanelStrip");
    auto right = view->findChild<QWidget*>("RightPanelStrip");
    REQUIRE(left);
    REQUIRE(right);

    SECTION("A column on each edge, outside the splitter")
    {
      auto content = view->centralWidget();
      CHECK(left->mapTo(content, QPoint{0, 0}).x() == 0);
      CHECK(right->mapTo(content, QPoint{right->width(), 0}).x() == content->width());
      CHECK(left->height() > content->height() / 2);

      CHECK(view->leftTabs->toolbar()->orientation() == Qt::Vertical);
      CHECK(view->leftTabs->toolbar()->parentWidget() == left);
      CHECK(view->rightTabs->toolbar()->parentWidget() == right);
      // The audio mixer's button stays in the transport strip, above which
      // its panel opens
      CHECK(view->transportBar->isAncestorOf(view->bottomTabs->toolbar()));
      CHECK(!right->isAncestorOf(view->bottomTabs->toolbar()));
    }

    SECTION("The panels opened less often go to the far end of the left column")
    {
      auto devices = button(*view->leftTabs, "Device Explorer");
      auto history = button(*view->leftTabs, "History");
      REQUIRE(devices);
      REQUIRE(history);
      const int top = devices->mapTo(left, QPoint{0, 0}).y();
      const int bottom = history->mapTo(left, QPoint{0, history->height()}).y();
      CHECK(top < 3 * devices->height());
      // History (priority 20) sits in the bottom group, past the gap
      CHECK(left->height() - bottom < 5 * history->height());
      CHECK(bottom - top > left->height() / 2);
    }

    SECTION("Folding the right pane with its handle unchecks its button")
    {
      auto splitter = qobject_cast<QSplitter*>(view->leftTabs->parentWidget());
      REQUIRE(splitter);
      REQUIRE(splitter->count() == 3);
      auto group = view->rightTabs->actionGroup();
      REQUIRE(group->checkedAction());

      dragHandle(splitter->handle(2), splitter->sizes()[2] + 50);
      REQUIRE(splitter->sizes()[2] == 0);
      CHECK(!group->checkedAction());
      // The column stays where it is
      CHECK(right->isVisible());
      CHECK(right->width() > 0);

      // Folded, the pane is hidden with its handle: no second line beside the
      // panel column. Its button brings it back.
      CHECK(view->rightTabs->isHidden());
      CHECK(splitter->handle(2)->isHidden());
      auto act = view->rightTabs->actionFor(view->rightTabs->currentWidget());
      REQUIRE(act);
      act->trigger();
      score::test::settle();
      CHECK(splitter->sizes()[2] > 0);
      CHECK(!view->rightTabs->isHidden());
      CHECK(group->checkedAction() == act);
    }

    SECTION("The left pane folds with its shown panel's button, and comes back as wide")
    {
      auto splitter = qobject_cast<QSplitter*>(view->leftTabs->parentWidget());
      REQUIRE(splitter);
      // The window shares its width between the panes a moment after it opens
      score::test::run_events_for(300);
      auto group = view->leftTabs->actionGroup();
      auto shown = group->checkedAction();
      REQUIRE(shown);
      auto button = view->leftTabs->toolbar()->widgetForAction(shown);
      REQUIRE(button);
      const int width = splitter->sizes()[0];
      REQUIRE(width > 1);

      score::test::mouseClick(*button, button->rect().center());
      score::test::settle();
      CHECK(splitter->sizes()[0] == 0);
      CHECK(!group->checkedAction());
      CHECK(view->leftTabs->isHidden());
      CHECK(splitter->handle(1)->isHidden());

      score::test::mouseClick(*button, button->rect().center());
      score::test::settle();
      CHECK(splitter->sizes()[0] == width);
      CHECK(group->checkedAction() == shown);
    }

    SECTION("Header bands of one height, the transport across the window, flat lists")
    {
      auto doc = score::test::new_document(ctx);
      REQUIRE(doc);
      score::test::settle();
      // The document's header and the panes' titles line up
      auto header = doc->view()->centralViews().findChild<QWidget*>("NavigationBar");
      REQUIRE(header);
      CHECK(header->height() == score::headerHeight());
      // The panes' titles: the first child above each pane's panels
      for(auto tabs : {view->leftTabs, view->rightTabs})
      {
        auto title = static_cast<QVBoxLayout*>(tabs->layout())->itemAt(1)->widget();
        if(tabs == view->rightTabs)
          title = static_cast<QVBoxLayout*>(tabs->layout())->itemAt(0)->widget();
        REQUIRE(title);
        CHECK(title->height() == score::headerHeight());
        // Across the whole pane
        CHECK(title->width() == tabs->width());
      }

      // Under the panel columns too
      auto content = view->centralWidget();
      CHECK(view->transportBar->width() == content->width());
      CHECK(view->transportBar->mapTo(content, QPoint{}).x() == 0);

      // The device explorer's list is drawn on the pane
      const auto panel = score::surfaces(QApplication::palette()).panel;
      bool flat = false;
      for(auto list : view->leftTabs->findChildren<QAbstractItemView*>())
        if(list->isVisible())
        {
          flat = true;
          CHECK(list->frameShape() == QFrame::NoFrame);
          CHECK(list->palette().color(QPalette::Base) == panel);
        }
      CHECK(flat);
      score::test::close_all_documents(ctx);
    }

    SECTION("The panels' names can be written along the columns")
    {
      auto history = button(*view->leftTabs, "History");
      REQUIRE(history);
      REQUIRE(view->showPanelNames);
      view->showPanelNames->setChecked(false);
      score::test::settle();
      const auto plain = history->sizeHint();

      view->showPanelNames->setChecked(true);
      score::test::settle();
      const auto named = history->sizeHint();
      // As wide as before, longer by the name
      CHECK(named.width() == plain.width());
      CHECK(
          named.height()
          > plain.height() + history->fontMetrics().horizontalAdvance("Hist"));
      CHECK(QSettings{}.value("Skin/PanelNames").toBool());

      view->showPanelNames->setChecked(false);
      score::test::settle();
      CHECK(history->sizeHint() == plain);
      CHECK(!QSettings{}.value("Skin/PanelNames").toBool());
    }
  });
}
