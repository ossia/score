// The tab buttons of the side panes: a click on the shown tab's button folds a
// pane that can fold, and changes nothing in one that cannot, which keeps it
// checked rather than showing a pane with no tab chosen. Names on the buttons
// of a column read the same way on either edge of the window.

#include <core/view/FixedTabWidget.hpp>

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QImage>
#include <QToolBar>
#include <QToolButton>

#include <catch2/catch_test_macros.hpp>


namespace
{
QApplication& app()
{
  qputenv("QT_QPA_PLATFORM", "offscreen");
  static int argc = 1;
  static char arg0[] = "test_unit_fixed_tab_widget";
  static char* argv[] = {arg0, nullptr};
  static auto* a = new QApplication{argc, argv};
  return *a;
}

score::PanelStatus status(const QString& name)
{
  return {true, false, Qt::LeftDockWidgetArea, 0, name, {}, {}};
}

struct Tabs
{
  // Before the widgets
  QApplication& application = app();
  score::FixedTabWidget tabs;
  QWidget* first = new QWidget;
  QWidget* second = new QWidget;
  QAction* firstAct{};
  QAction* secondAct{};

  explicit Tabs(bool foldable)
  {
    tabs.setFoldable(foldable);
    firstAct = tabs.addTab(first, status("First")).second;
    secondAct = tabs.addTab(second, status("Second")).second;
    tabs.setTab(0);
  }
};
}

TEST_CASE("a pane that does not fold always has a tab checked", "[panels]")
{
  Tabs t{false};
  REQUIRE(t.firstAct->isChecked());

  // The shown tab's button, clicked again: still shown, still checked
  t.firstAct->trigger();
  CHECK(t.firstAct->isChecked());
  CHECK(t.tabs.actionGroup()->checkedAction() == t.firstAct);
  CHECK(t.tabs.currentWidget() == t.first);

  // Another tab, then that one again
  t.secondAct->trigger();
  t.secondAct->trigger();
  CHECK(t.secondAct->isChecked());
  CHECK_FALSE(t.firstAct->isChecked());
  CHECK(t.tabs.currentWidget() == t.second);
}

TEST_CASE("a pane that folds unchecks the shown tab to fold", "[panels]")
{
  Tabs t{true};
  REQUIRE(t.firstAct->isChecked());

  t.firstAct->trigger();
  CHECK_FALSE(t.firstAct->isChecked());
  // Nothing checked: the window folds the pane away
  CHECK(t.tabs.actionGroup()->checkedAction() == nullptr);

  // And showTab brings it back
  t.tabs.showTab(t.first);
  CHECK(t.firstAct->isChecked());
}

TEST_CASE("panel names read the same way on both edges", "[panels]")
{
  Tabs left{false}, right{false};
  auto leftBar = left.tabs.detachButtons(Qt::LeftEdge);
  auto rightBar = right.tabs.detachButtons(Qt::RightEdge);
  left.tabs.setShowNames(true);
  right.tabs.setShowNames(true);
  auto l = leftBar->widgetForAction(left.firstAct);
  auto r = rightBar->widgetForAction(right.firstAct);
  REQUIRE(l);
  REQUIRE(r);
  l->resize(l->sizeHint());
  r->resize(r->sizeHint());
  REQUIRE(l->size() == r->size());
  // Taller than the icon: the name is drawn
  CHECK(l->height() > l->width());
  const QImage a = l->grab().toImage().convertToFormat(QImage::Format_ARGB32);
  const QImage b = r->grab().toImage().convertToFormat(QImage::Format_ARGB32);
  CHECK(a == b);
  delete leftBar;
  delete rightBar;
}
