// Beside the timeline, in place of its vertical scroll bar: the whole score
// from top to bottom, with the part shown framed. Dragging the frame,
// clicking elsewhere or turning the wheel over it scrolls the timeline; each
// slot is a band, and the scenario draws its intervals in it at their height.
#include <Scenario/Commands/Interval/Rack/Slot/ResizeSlotVertically.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Document/Interval/FullView/FullViewIntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Minimap/VerticalMinimap.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Process/LayerView.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentView.hpp>

#include <QApplication>
#include <QImage>
#include <QScrollBar>
#include <QWheelEvent>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

using Catch::Approx;

namespace
{
Scenario::ScenarioDocumentPresenter& presenterOf(score::Document& doc)
{
  auto p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
      doc);
  REQUIRE(p);
  return *p;
}

//! A press, a move and a release at strip coordinates
void drag(QWidget& w, QPoint from, QPoint to)
{
  score::test::mouseEvent(
      w, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  score::test::mouseEvent(
      w, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  score::test::mouseEvent(
      w, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::processEvents();
}
}

TEST_CASE(
    "The timeline scrolls up and down with the overview beside it",
    "[integration][gui][minimap]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    QWidget* w = doc->view()->widget();
    w->window()->resize(1400, 900);
    w->window()->show();
    score::test::settle();

    auto& p = presenterOf(*doc);
    auto& root = p.displayedInterval();
    auto& scenar = score::test::base_scenario(*doc);
    // A score much taller than the view, with an interval near its bottom,
    // most of the way across
    CommandDispatcher<>{doc->context().commandStack}
        .submit<Scenario::Command::ResizeSlotVertically>(
            root, Scenario::SlotPath{root, 0, Scenario::Slot::FullView}, 4000.);
    auto create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
        scenar, scenar.states.begin()->id(),
        TimeVal{root.duration.guiDuration().impl * 8 / 10}, 0.9, false};
    const auto id = create->createdInterval();
    CommandDispatcher<>{doc->context().commandStack}.submit(create);
    score::test::settle();

    auto& gv = p.view().view();
    auto& strip = p.view().verticalMinimap();
    auto vsb = gv.verticalScrollBar();
    CHECK(gv.verticalScrollBarPolicy() == Qt::ScrollBarAlwaysOff);
    REQUIRE(strip.isVisible());
    REQUIRE(vsb->maximum() > vsb->minimum());

    // The frame is as much of the strip as the view is of the score
    const double ratio = gv.viewport()->height() / strip.contentRect().height();
    CHECK(strip.frameRect().height() == Approx(strip.height() * ratio).margin(2.));

    SECTION("A click below the frame takes the timeline to the bottom")
    {
      score::test::mouseClick(strip, QPoint{strip.width() / 2, strip.height() - 2});
      CHECK(vsb->value() == vsb->maximum());
      score::test::mouseClick(strip, QPoint{strip.width() / 2, 1});
      CHECK(vsb->value() == vsb->minimum());
    }

    SECTION("Dragging the frame scrolls by as much, in the score's units")
    {
      vsb->setValue(vsb->minimum());
      QApplication::processEvents();
      const QRectF f = strip.frameRect();
      const QPoint from{strip.width() / 2, int(f.center().y())};
      drag(strip, from, from + QPoint{0, 40});
      const double expected = 40. / strip.verticalScale();
      CHECK(vsb->value() - vsb->minimum() == Approx(expected).margin(2. / strip.verticalScale()));
      CHECK(strip.frameRect().top() == Approx(f.top() + 40.).margin(2.));
    }

    SECTION("The wheel over it scrolls as over a scroll bar")
    {
      vsb->setValue(vsb->minimum());
      const QPointF at{strip.width() / 2., strip.height() / 2.};
      QWheelEvent wheel{
          at, strip.mapToGlobal(at), QPoint{}, QPoint{0, -120}, Qt::NoButton,
          Qt::NoModifier, Qt::NoScrollPhase, false};
      // Where the pointer is: over its viewport, as for any scroll area
      QApplication::sendEvent(strip.viewport(), &wheel);
      CHECK(vsb->value() > vsb->minimum());
    }

    SECTION("The interval is drawn at its height, across its duration")
    {
      vsb->setValue(vsb->minimum());
      score::test::settle();
      auto itv = qobject_cast<Scenario::FullViewIntervalPresenter*>(
          p.displayedIntervalPresenter());
      REQUIRE(itv);
      REQUIRE(!itv->getSlots().empty());
      auto layer = itv->getSlots().front().getLayerSlot();
      REQUIRE(layer);
      auto lv = layer->layers.front().mainView();
      REQUIRE(lv);
      const QRectF band = lv->mapRectToScene(lv->boundingRect());
      const double y = (band.top() + scenar.interval(id).heightPercentage() * band.height()
                        - strip.contentRect().top())
                       * strip.verticalScale();
      REQUIRE(y > strip.frameRect().bottom() + 4);

      const QImage img = strip.grab().toImage().convertToFormat(QImage::Format_RGB32);
      const auto inkedAcross = [&](int row) {
        // Unlike the band's own colour, above it: the interval goes to the end
        const QRgb bg = img.pixel(img.width() - 2, int(y) - 30);
        int n = 0;
        for(int x = 0; x < img.width(); x++)
          if(std::abs(qGray(img.pixel(x, row)) - qGray(bg)) > 30)
            n++;
        return n;
      };
      int best = 0;
      for(int row = int(y) - 2; row <= int(y) + 2; row++)
        if(row >= 0 && row < img.height())
          best = std::max(best, inkedAcross(row));
      // Most of the way across: the interval spans 80 % of the duration
      CHECK(best > img.width() / 2);
      // And not where it isn't
      CHECK(inkedAcross(int(y) - 30) < img.width() / 4);
    }
  });
}

TEST_CASE(
    "The overview beside the timeline is not shown with the nodes",
    "[integration][gui][minimap]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    QWidget* w = doc->view()->widget();
    w->window()->resize(1400, 900);
    w->window()->show();
    score::test::settle();
    auto& p = presenterOf(*doc);
    auto& gv = p.view().view();
    REQUIRE(p.view().verticalMinimap().isVisible());

    p.setNodalMode(true);
    score::test::settle();
    CHECK(!p.view().verticalMinimap().isVisible());
    CHECK(gv.verticalScrollBarPolicy() == Qt::ScrollBarAlwaysOff);

    p.setNodalMode(false);
    score::test::settle();
    CHECK(p.view().verticalMinimap().isVisible());
    CHECK(gv.verticalScrollBarPolicy() == Qt::ScrollBarAlwaysOff);
    CHECK(gv.horizontalScrollBarPolicy() == Qt::ScrollBarAlwaysOn);
  });
}
