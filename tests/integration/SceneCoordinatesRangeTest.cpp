// The scenario view keeps every item it draws within the int range of the
// coordinates QGraphicsView paints in: QGraphicsScene maps each item's rect
// to the viewport and rounds it to a QRect. A box of years at the default
// zoom, or a zoom far into a long box, put items billions of pixels away and
// the conversion overflowed (a debug Qt asserts in qFloor; a release Qt wraps).

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/Process.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/SetMaxDuration.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/IntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalView.hpp>
#include <Scenario/Document/Minimap/Minimap.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Document/ScenarioDocument/ZoomPolicy.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>
#include <core/command/CommandStack.hpp>

#include <QGraphicsView>
#include <QGuiApplication>
#include <QImage>
#include <QPixmap>
#include <QScreen>
#include <QScrollBar>
#include <QWindow>
#include <qpa/qwindowsysteminterface.h>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>

namespace
{
using Presenter = Scenario::ScenarioDocumentPresenter;

// Half of the int range: what is left is the margin for the extent of an item
// and for the view's own offsets.
constexpr double safe = std::numeric_limits<int>::max() / 2.;

constexpr double year_ms = 365.25 * 86400. * 1000.;

Presenter& showDocument(score::Document& doc)
{
  auto p = score::IDocument::try_presenterDelegate<Presenter>(doc);
  REQUIRE(p);
  QWidget* w = &p->view().view();
  while(w->parentWidget())
    w = w->parentWidget();
  w->resize(1800, 1100);
  w->show();
  REQUIRE(score::test::wait_until(
      [&] { return p->zoomRatio() > 0. && p->view().viewportRect().width() > 0.; }));
  score::test::settle();
  return *p;
}

QWidget& window(Presenter& p)
{
  QWidget* w = &p.view().view();
  while(w->parentWidget())
    w = w->parentWidget();
  return *w;
}

//! A box of @p years from the start of the base scenario, through a command
const Scenario::IntervalModel& addBox(score::Document& doc, double years)
{
  auto& sc = score::test::base_scenario(doc);
  Scenario::Command::Macro m{
      new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
  auto& itv = m.createBox(
      sc, TimeVal::fromMsecs(1000.), TimeVal::fromMsecs(1000. + years * year_ms), 0.3);
  m.commit();
  return itv;
}

//! Where every item of the scene lands in the viewport, as QGraphicsScene
//! computes it before rounding it to a QRect
void checkItemsInRange(Presenter& p)
{
  auto& gv = p.view().view();
  const QTransform t = gv.viewportTransform();
  double worst = 0.;
  QString worstType;
  for(auto* item : p.view().scene().items())
  {
    const QRectF r = t.mapRect(item->sceneBoundingRect());
    for(double v : {r.left(), r.right(), r.top(), r.bottom()})
      if(std::abs(v) > worst)
      {
        worst = std::abs(v);
        worstType = typeid(*item).name();
      }
  }
  INFO("farthest item: " << worstType.toStdString() << " at " << worst);
  CHECK(worst < safe);

  const QRectF scene = gv.sceneRect();
  INFO("scene rect " << scene.left() << " " << scene.width());
  CHECK(std::abs(scene.left()) < safe);
  CHECK(scene.width() < safe);
}

//! A frame of the window, as the application paints it; saved under
//! SCORE_TEST_SCREENSHOT_DIR with @p name if both are given
void paint(Presenter& p, const QString& name = {})
{
  auto& w = window(p);
  QImage img{w.size(), QImage::Format_ARGB32_Premultiplied};
  w.render(&img);
  // What the display shows: the view may paint through OpenGL, which
  // render() does not capture
  const auto dir = qEnvironmentVariable("SCORE_TEST_SCREENSHOT_DIR");
  if(!dir.isEmpty() && !name.isEmpty())
  {
    score::test::settle();
    w.screen()->grabWindow(w.winId()).save(dir + "/" + name + ".png");
  }
}

//! The zoom the minimap handles stand for, as the presenter reads them
double handlesZoom(Presenter& p)
{
  auto& map = p.view().minimap();
  const double vw = p.view().viewportRect().width();
  const double dur = p.displayedInterval().duration.guiDuration().impl;
  return dur * ((map.rightHandle() - map.leftHandle()) / map.width()) / vw;
}

//! A wheel notch over the middle of the viewport, as the platform sends it
void wheel(Presenter& p, int delta, Qt::KeyboardModifiers mods)
{
  auto& gv = p.view().view();
  auto& w = window(p);
  const QPointF at = gv.viewport()->mapTo(&w, gv.viewport()->rect().center());
  QWindowSystemInterface::handleWheelEvent(
      w.windowHandle(), at, w.mapToGlobal(at), QPoint{}, QPoint{0, delta}, mods);
  QWindowSystemInterface::flushWindowSystemEvents();
  // The view takes one zoom per 16 ms
  score::test::run_events_for(20);
}

void key(Presenter& p, int key, Qt::KeyboardModifiers mods)
{
  auto* win = window(p).windowHandle();
  QWindowSystemInterface::handleKeyEvent<QWindowSystemInterface::SynchronousDelivery>(
      win, QEvent::KeyPress, key, mods);
  QWindowSystemInterface::handleKeyEvent<QWindowSystemInterface::SynchronousDelivery>(
      win, QEvent::KeyRelease, key, mods);
  score::test::settle(2);
}
}

TEST_CASE(
    "A box of 13 years at the default zoom keeps the scene in int range",
    "[integration][gui][zoom]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& p = showDocument(*doc);
    const double zoomBefore = p.zoomRatio();
    const auto undoBefore = doc->commandStack().size();

    auto& box = addBox(*doc, 13.);
    score::test::settle();

    // The view zoomed out by itself: no command for it
    CHECK(doc->commandStack().size() == undoBefore + 1);
    CHECK(p.zoomRatio() > zoomBefore);
    checkItemsInRange(p);
    paint(p, "scene-range-13-years");

    // The scroll bar reaches the end of the box
    auto& gv = p.view().view();
    auto* hsb = gv.horizontalScrollBar();
    hsb->setValue(hsb->maximum());
    score::test::settle();
    const double end = box.date().impl + box.duration.defaultDuration().impl;
    const double visibleEnd
        = gv.mapToScene(gv.viewport()->rect().topRight()).x() * p.zoomRatio();
    INFO("box end " << end << ", visible up to " << visibleEnd);
    CHECK(visibleEnd >= end);
    checkItemsInRange(p);
    paint(p, "scene-range-13-years-end");

    // Undoing the box keeps the view as it is, in range
    doc->commandStack().undo();
    score::test::settle();
    checkItemsInRange(p);
    paint(p);
  });
}

// The progress of a box playing is its time over its max duration: drawn in
// the scene's pixels, not in those of the max brace, which stops at the
// width of the scene.
TEST_CASE(
    "A box whose max is past the scene's width plays at the pace of its time",
    "[integration][gui][zoom][play]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& p = showDocument(*doc);
    // 10 s, at most a year
    auto& box = addBox(*doc, 10'000. / year_ms);
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Scenario::Command::SetMaxDuration{box, TimeVal::fromMsecs(year_ms), false});
    score::test::settle();
    const double zoom = p.zoomRatio();
    REQUIRE(box.duration.maxDuration().toPixelsRaw(zoom) > ZoomPolicy::maxSceneWidth);

    const Scenario::IntervalView* view{};
    for(auto* item : p.view().scene().items())
      if(auto* v = dynamic_cast<const Scenario::IntervalView*>(item);
         v && &v->presenter().model() == &box)
        view = v;
    REQUIRE(view);
    // The max brace stops at the scene's width
    CHECK(view->maxWidth() == ZoomPolicy::maxSceneWidth);

    // As the execution reports it, then the view on its timer
    auto& itv = const_cast<Scenario::IntervalModel&>(box);
    const auto play = [&](TimeVal t) {
      itv.duration.setPlayPercentage(t / itv.duration.maxDuration());
      auto& timer = doc->context().execTimer;
      timer.start(5);
      score::test::run_events_for(50);
      timer.stop();
      return view->playWidth();
    };
    itv.setExecuting(true);
    const double half = TimeVal::fromMsecs(5000.).toPixelsRaw(zoom);
    INFO("5 s: " << half << " px");
    CHECK(std::abs(play(TimeVal::fromMsecs(5000.)) - half) <= 1.);
    // At its max: the width of the scene
    CHECK(play(itv.duration.maxDuration()) == ZoomPolicy::maxSceneWidth);
    checkItemsInRange(p);
    itv.setExecuting(false);
  });
}

TEST_CASE(
    "Zooming in on a long box stops before the scene leaves int range",
    "[integration][gui][zoom]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& p = showDocument(*doc);
    addBox(*doc, 1.);
    score::test::settle();
    // Fit the whole of it
    p.setLargeView();
    score::test::settle();
    checkItemsInRange(p);
    paint(p);

    // The keyboard zoom reaches the view: its shortcuts need the window active
    REQUIRE(score::test::showAndActivate(window(p)));
    p.view().view().setFocus();
    const double fitted = p.zoomRatio();
    for(int k = 0; k < 3; k++)
      key(p, Qt::Key_Equal, Qt::ControlModifier);
    CHECK(p.zoomRatio() < fitted);

    const double start = p.zoomRatio();
    double last = start;
    int still = 0;
    int i = 0;
    for(; i < 400 && still < 6; i++)
    {
      wheel(p, 120, Qt::ControlModifier);
      paint(p);
      const double r = p.zoomRatio();
      still = (r == last) ? still + 1 : 0;
      last = r;
    }
    INFO("zoom ratio " << start << " -> " << last << " after " << i << " notches");
    // It zoomed in a lot, then stopped
    CHECK(last < start / 1000.);
    CHECK(still >= 6);
    checkItemsInRange(p);

    // The minimap handles show the zoom the view stopped at
    CHECK(std::abs(handlesZoom(p) - last) <= 0.01 * last);

    // The keyboard zoom does not go further either
    p.view().view().setFocus();
    for(int k = 0; k < 20; k++)
      key(p, Qt::Key_Equal, Qt::ControlModifier);
    paint(p, "scene-range-1-year-zoomed-in");
    CHECK(p.zoomRatio() >= last * 0.999);
    CHECK(std::abs(handlesZoom(p) - p.zoomRatio()) <= 0.01 * p.zoomRatio());
    checkItemsInRange(p);

    // Scrolling to the end of the box, zoomed in as far as it goes
    auto* hsb = p.view().view().horizontalScrollBar();
    hsb->setValue(hsb->maximum());
    score::test::settle();
    checkItemsInRange(p);
    paint(p);

    // Zooming out from there, as far as it goes
    for(int k = 0; k < 400; k++)
    {
      wheel(p, -120, Qt::ControlModifier);
      if(k % 20 == 0)
        paint(p);
    }
    paint(p, "scene-range-1-year-zoomed-out");
    const auto gui = p.displayedInterval().duration.guiDuration();
    INFO("gui duration " << gui.impl);
    CHECK(!gui.infinite());
    checkItemsInRange(p);
  });
}
