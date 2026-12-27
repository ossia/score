// Beside the timeline, in place of its vertical scroll bar: the whole score
// from top to bottom, with the part shown framed. Dragging the frame,
// clicking elsewhere or turning the wheel over it scrolls the timeline; each
// slot is a band, and the scenario draws its intervals in it at their height.
#include <Process/Style/ScenarioStyle.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/MoveBaseEvent.hpp>
#include <Scenario/Document/BaseScenario/BaseScenario.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/Rack/Slot/ResizeSlotVertically.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Document/Interval/FullView/FullViewIntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Minimap/Minimap.hpp>
#include <Scenario/Document/Minimap/VerticalMinimap.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Document/ScenarioDocument/ZoomPolicy.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Media/MediaFileHandle.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Media/WaveformSummary.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/LayerView.hpp>
#include <Process/Schematic.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/Skin.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentView.hpp>

#include <QApplication>
#include <QGraphicsSceneMouseEvent>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>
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

//! As drawn at one pixel per point, whatever the screen's scale
QImage grabbed(QWidget& w)
{
  QImage img{w.size(), QImage::Format_RGB32};
  w.render(&img);
  return img;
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
    const double above = strip.contentRect().top() - gv.sceneRect().top();
    const double ratio
        = (gv.viewport()->height() - above) / strip.contentRect().height();
    CHECK(
        strip.frameRect().height()
        == Approx((strip.height() - strip.toStrip(strip.contentRect().top())) * ratio).margin(2.));

    SECTION("A click below the frame takes the timeline to the bottom")
    {
      score::test::mouseClick(strip, QPoint{strip.width() / 2, strip.height() - 2});
      CHECK(vsb->value() == vsb->maximum());
      score::test::mouseClick(strip, QPoint{strip.width() / 2, 1});
      CHECK(vsb->value() == vsb->minimum());
    }

    SECTION("Pressing the frame without moving it scrolls nothing")
    {
      for(const int value : {vsb->maximum() - 10, vsb->minimum() + 5})
      {
        vsb->setValue(value);
        QApplication::processEvents();
        score::test::mouseClick(strip, strip.frameRect().center().toPoint());
        CHECK(vsb->value() == value);
      }
    }

    SECTION("Dragging the frame scrolls by as much, in the score's units")
    {
      vsb->setValue(vsb->minimum());
      QApplication::processEvents();
      const QRectF f = strip.frameRect();
      const QPoint from{strip.width() / 2, int(f.center().y())};
      drag(strip, from, from + QPoint{0, 40});
      // The margin above the score, which is not in the strip, is on the way
      const double expected = 40. / strip.verticalScale();
      CHECK(
          vsb->value() - vsb->minimum()
          == Approx(expected).margin(above + 2. / strip.verticalScale()));
      CHECK(
          strip.frameRect().top()
          == Approx(f.top() + 40.).margin(2. + above * strip.verticalScale()));
    }

    SECTION("Dragging the frame from the top or the bottom does not jump")
    {
      // The scroll for one pixel of the strip, all along
      const double step = (vsb->maximum() - vsb->minimum())
                          / (strip.height() - strip.toStrip(strip.contentRect().top())
                             - gv.viewport()->height() * strip.verticalScale());
      for(const bool down : {true, false})
      {
        vsb->setValue(down ? vsb->minimum() : vsb->maximum());
        QApplication::processEvents();
        QPoint at{strip.width() / 2, int(strip.frameRect().center().y())};
        score::test::mouseEvent(
            strip, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton,
            Qt::NoModifier);
        int before = vsb->value();
        for(int i = 0; i < 12; i++)
        {
          at.ry() += down ? 1 : -1;
          score::test::mouseEvent(
              strip, QEvent::MouseMove, at, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
          CHECK(std::abs(vsb->value() - before) == Approx(step).margin(1.5));
          before = vsb->value();
        }
        score::test::mouseEvent(
            strip, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton,
            Qt::NoModifier);
      }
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
      const double y = strip.toStrip(
          band.top() + scenar.interval(id).heightPercentage() * band.height());
      REQUIRE(y > strip.frameRect().bottom() + 4);

      const QImage img = grabbed(strip);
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

TEST_CASE("Pulling the overview past its end gets to a sensible length", "[minimap][zoom]")
{
  const auto s = [](double v) { return TimeVal::fromMsecs(1000. * v); };
  const auto pull = [&](TimeVal shown, TimeVal content, double pixels, double seconds) {
    constexpr double frame = 1. / 60.;
    for(double t = 0.; t < seconds - frame / 2.; t += frame)
      shown = ZoomPolicy::pulledPastEnd(shown, content, pixels, frame);
    return shown.msec() / 1000.;
  };
  // By some pixels, it already goes on; faster when it is further, up to twice as long
  // after a second
  CHECK(pull(s(10), s(10), 1., 1.) > 11.5);
  CHECK(pull(s(10), s(10), 50., 1.) > pull(s(10), s(10), 10., 1.));
  CHECK(pull(s(10), s(10), 200., 1.) == Approx(20.).epsilon(0.02));
  CHECK(pull(s(10), s(10), 100000., 1.) == Approx(20.).epsilon(0.02));
  // The same whatever the rate of the frames
  auto slow = s(10);
  for(int i = 0; i < 20; i++)
    slow = ZoomPolicy::pulledPastEnd(slow, s(10), 40., 0.05);
  CHECK(slow.msec() / 1000. == Approx(pull(s(10), s(10), 40., 1.)).epsilon(0.02));
  // Five seconds, then a minute
  CHECK(pull(s(10), s(10), 3000., 5.) <= 325.);
  CHECK(pull(s(10), s(10), 3000., 60.) == Approx(86400.));
  CHECK(pull(s(36000), s(36000), 3000., 60.) == Approx(86400.));
  // As long as a day already: up to twice what the score holds
  CHECK(pull(s(100000), s(100000), 3000., 60.) == Approx(200000.));
  CHECK(pull(s(300000), s(100000), 3000., 1.) == Approx(300000.));
  // A pause is no pull
  CHECK(ZoomPolicy::pulledPastEnd(s(10), s(10), 5., 30.).msec() / 1000. <= 10.8);
}

TEST_CASE(
    "Dragging the minimap past its end shows more than the score holds",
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
    auto& itv = p.displayedInterval();
    auto& map = p.view().minimap();
    const auto drag = [&](QPointF from, QPointF by) {
      const auto send = [&](QEvent::Type type, QPointF at, QPointF last) {
        QGraphicsSceneMouseEvent ev{type};
        ev.setPos(at);
        ev.setScenePos(map.mapToScene(at));
        ev.setScreenPos((QPointF{500., 500.} + at).toPoint());
        ev.setLastScreenPos((QPointF{500., 500.} + last).toPoint());
        ev.setButtonDownScreenPos(Qt::LeftButton, (QPointF{500., 500.} + from).toPoint());
        ev.setButton(Qt::LeftButton);
        ev.setButtons(Qt::LeftButton);
        map.scene()->sendEvent(&map, &ev);
      };
      send(QEvent::GraphicsSceneMousePress, from, from);
      send(QEvent::GraphicsSceneMouseMove, from + by, from);
      send(QEvent::GraphicsSceneMouseRelease, from + by, from + by);
      score::test::settle();
    };

    map.setLargeView();
    score::test::settle();
    const double steps = doc->commandStack().size();
    auto shown = itv.duration.guiDuration();
    auto zoom = p.zoomRatio();

    // By its right end
    drag({map.rightHandle() - 1., 10.}, {map.width() / 10., 0.});
    const auto grown = [&] {
      return itv.duration.guiDuration().impl / double(shown.impl);
    };
    CHECK(grown() > 1.);
    // One move, however far, is not more than a tenth of a second of pulling
    CHECK(grown() <= 1.08);
    CHECK(p.zoomRatio() / zoom == Approx(grown()).margin(0.01));
    CHECK(map.leftHandle() == Approx(0.).margin(1.));
    CHECK(map.rightHandle() == Approx(map.width()).margin(1.));

    // Or zooming out by its middle
    shown = itv.duration.guiDuration();
    drag({map.width() / 2., 10.}, {0., map.width() / 10.});
    CHECK(grown() > 1.);
    CHECK(grown() <= 1.08);

    // Zoomed in, the start of what is shown stays
    map.modifyHandles(map.width() / 2., map.width());
    score::test::settle();
    shown = itv.duration.guiDuration();
    const double start = map.leftHandle() / map.width() * shown.impl;
    drag({map.rightHandle() - 1., 10.}, {map.width() / 10., 0.});
    CHECK(itv.duration.guiDuration() > shown);
    CHECK(
        map.leftHandle() / map.width() * itv.duration.guiDuration().impl
        == Approx(start).epsilon(0.01));
    CHECK(doc->commandStack().size() == steps);
  });
}

namespace
{
//! The mouse on the overview, held until release()
struct Pull
{
  Scenario::Minimap& map;
  QPointF at{};
  QPointF from{};

  void send(QEvent::Type type, QPointF pos)
  {
    QGraphicsSceneMouseEvent ev{type};
    const auto screen = [](QPointF p) { return (QPointF{500., 500.} + p).toPoint(); };
    ev.setPos(pos);
    ev.setScenePos(map.mapToScene(pos));
    ev.setScreenPos(screen(pos));
    ev.setLastScreenPos(screen(at));
    ev.setButtonDownScreenPos(Qt::LeftButton, screen(from));
    ev.setButton(Qt::LeftButton);
    ev.setButtons(Qt::LeftButton);
    at = pos;
    map.scene()->sendEvent(&map, &ev);
  }
  void press(double x)
  {
    at = from = QPointF{x, 10.};
    send(QEvent::GraphicsSceneMousePress, at);
  }
  void move(double dx, double dy = 0.)
  {
    send(QEvent::GraphicsSceneMouseMove, at + QPointF{dx, dy});
  }
  void release()
  {
    send(QEvent::GraphicsSceneMouseRelease, at);
    score::test::settle();
  }
};
}

TEST_CASE("The end of the overview can always be pulled", "[integration][gui][minimap][zoom]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    QWidget* w = doc->view()->widget();
    w->window()->resize(1400, 900);
    w->window()->show();
    score::test::settle();
    auto& p = presenterOf(*doc);
    auto& map = p.view().minimap();
    const auto length = [&] {
      return p.displayedInterval().duration.guiDuration().msec();
    };
    Pull mouse{map};
    const auto goesOn = [&](int ms = 300) {
      const double before = length();
      score::test::run_events_for(ms);
      return length() > before * 1.02;
    };

    SECTION("held still, by some pixels only")
    {
      map.setLargeView();
      mouse.press(map.rightHandle() - 1.);
      mouse.move(3.);
      CHECK(goesOn());
      CHECK(goesOn());
      // It comes back at once, wherever it was pulled to
      mouse.move(5000.);
      CHECK(goesOn());
      mouse.move(-230.);
      const double right = map.rightHandle();
      CHECK(right < map.width() - 10.);
      CHECK(!goesOn());
      // And goes on again
      mouse.move(400.);
      CHECK(goesOn());
      mouse.release();
      CHECK(!goesOn());
      CHECK(map.rightHandle() == Approx(map.width()).margin(1.));
    }

    SECTION("the mouse taken by something else")
    {
      map.setLargeView();
      mouse.press(map.rightHandle() - 1.);
      mouse.move(50.);
      CHECK(goesOn());
      QEvent taken{QEvent::UngrabMouse};
      map.scene()->sendEvent(&map, &taken);
      CHECK(!goesOn());
      mouse.press(map.rightHandle() - 1.);
      mouse.move(50.);
      CHECK(goesOn());
      mouse.release();
    }

    SECTION("zoomed in")
    {
      for(const double part : {0.5, 0.05, 0.0005})
      {
        CAPTURE(part);
        map.setLargeView();
        map.modifyHandles(map.width() * (1. - part), map.width());
        score::test::settle();
        mouse.press(map.rightHandle() - 0.5);
        mouse.move(60.);
        CHECK(goesOn());
        CHECK(goesOn());
        mouse.release();
      }
    }

    SECTION("both ends of what is shown at the same place")
    {
      for(const double at : {0., 0.4, 1.})
        for(const double by : {-40., 40.})
        {
          CAPTURE(at, by);
          map.setLargeView();
          map.setHandles(at * map.width() - 1., at * map.width() + 1.);
          score::test::settle();
          const double l = map.leftHandle(), r = map.rightHandle();
          mouse.press((l + r) / 2.);
          mouse.move(by);
          if(by < 0. && at > 0.)
            CHECK(map.leftHandle() == Approx(l + by).margin(2.));
          if(by > 0. && at < 1.)
            CHECK(map.rightHandle() == Approx(r + by).margin(2.));
          if(by > 0. && at == 1.)
            CHECK(goesOn());
          mouse.release();
        }
    }

    SECTION("by its middle, up and down")
    {
      // From the start, from the end, then of everything
      for(const auto& [l, r] : {std::pair{0., 0.5}, {0.5, 1.}, {0.25, 0.75}})
      {
        CAPTURE(l, r);
        map.setLargeView();
        map.modifyHandles(l * map.width(), r * map.width());
        score::test::settle();
        const double before = map.rightHandle() - map.leftHandle();
        mouse.press((map.leftHandle() + map.rightHandle()) / 2.);
        mouse.move(0., 100.);
        CHECK(map.rightHandle() - map.leftHandle() > before + 90.);
        for(int i = 0; i < 10; i++)
          mouse.move(0., 100.);
        CHECK(map.leftHandle() == Approx(0.).margin(1.));
        CHECK(map.rightHandle() == Approx(map.width()).margin(1.));
        CHECK(goesOn());
        mouse.move(0., -400.);
        CHECK(!goesOn());
        CHECK(map.rightHandle() - map.leftHandle() < map.width() - 100.);
        mouse.release();
      }
      // Moved against an end, it keeps its length
      map.setLargeView();
      map.modifyHandles(100., 300.);
      score::test::settle();
      const double before = map.rightHandle() - map.leftHandle();
      mouse.press((map.leftHandle() + map.rightHandle()) / 2.);
      for(int i = 0; i < 5; i++)
        mouse.move(-100.);
      CHECK(map.leftHandle() == Approx(0.).margin(1.));
      CHECK(map.rightHandle() - map.leftHandle() == Approx(before).margin(2.));
      for(int i = 0; i < 20; i++)
        mouse.move(100.);
      CHECK(map.rightHandle() == Approx(map.width()).margin(1.));
      CHECK(map.rightHandle() - map.leftHandle() == Approx(before).margin(2.));
      mouse.release();
    }

    SECTION("short and long scores, in a box, and after an undo")
    {
      auto& base = p.displayedInterval();
      CommandDispatcher<> disp{doc->context().commandStack};
      const auto check = [&] {
        score::test::settle();
        map.setLargeView();
        score::test::settle();
        mouse.press(map.rightHandle() - 1.);
        mouse.move(80.);
        // Up to a day, or twice what it holds
        if(length() < 24. * 3600. * 1000. * 0.9
           || length() < 1.8 * base.duration.defaultDuration().msec())
        {
          CHECK(goesOn());
          CHECK(goesOn());
        }
        mouse.release();
      };
      for(const double seconds : {0.1, 5., 7200., 200000.})
      {
        CAPTURE(seconds);
        disp.submit(new Scenario::Command::MoveBaseEvent<Scenario::BaseScenario>{
            static_cast<Scenario::BaseScenario&>(*base.parent()),
            static_cast<Scenario::BaseScenario&>(*base.parent()).endEvent().id(),
            TimeVal::fromMsecs(1000. * seconds), 0.2, ExpandMode::GrowShrink,
            LockMode::Free});
        check();
        doc->commandStack().undo();
        check();
      }
      auto& scenar = score::test::base_scenario(*doc);
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto [t, e, st] = m.createDot(scenar, {TimeVal::fromMsecs(100), 0.2});
      auto& box = m.createIntervalAfter(scenar, st.id(), {TimeVal::fromMsecs(3000), 0.2});
      m.commit();
      p.setDisplayedInterval(&box);
      check();
    }

    SECTION("with the wheel, at its left border too")
    {
      map.setLargeView();
      score::test::settle();
      const auto visible = p.view().visibleSceneRect();
      for(const double x : {visible.left(), visible.center().x(), visible.right()})
      {
        CAPTURE(x);
        const double before = length();
        for(int i = 0; i < 5; i++)
          p.view().view().horizontalZoom({0., -120.}, {x, 0.});
        CHECK(length() > before * 1.02);
      }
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

namespace
{
const auto automationKey
    = UuidKey<Process::ProcessModel>{"d2a67bd8-5d3f-404e-b6e9-e350cf2a833f"};
// The piano roll has no drawing of its own in the overview
const auto midiKey
    = UuidKey<Process::ProcessModel>{"c189e507-3afa-4a53-9369-e38860e6bb2d"};

void resizeSlot(score::Document& doc, Scenario::IntervalModel& itv, int slot, double h)
{
  CommandDispatcher<>{doc.context().commandStack}
      .submit<Scenario::Command::ResizeSlotVertically>(
          itv, Scenario::SlotPath{itv, slot, Scenario::Slot::FullView}, h);
}

bool near(QRgb p, QColor c, int tolerance = 24)
{
  return std::abs(qRed(p) - c.red()) <= tolerance
         && std::abs(qGreen(p) - c.green()) <= tolerance
         && std::abs(qBlue(p) - c.blue()) <= tolerance;
}

//! Pixels of the strip within `tolerance` of `c`, per channel
int pixelsOf(QWidget& strip, QColor c, int tolerance = 24)
{
  const QImage img = grabbed(strip);
  int n = 0;
  for(int y = 0; y < img.height(); y++)
    for(int x = 0; x < img.width(); x++)
    {
      const QRgb p = img.pixel(x, y);
      if(near(p, c, tolerance))
        n++;
    }
  return n;
}
}

TEST_CASE(
    "The overview draws the processes of the timeline and of its boxes, small",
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
    auto& strip = p.view().verticalMinimap();
    // An automation as in the timeline, and the notes of a piano roll
    const QColor curve = score::Skin::instance().Tender1.color();
    const QColor notes = score::Skin::instance().Base4.color();
    const auto refreshed = [&] {
      score::test::settle();
      strip.refresh();
      QApplication::processEvents();
    };
    refreshed();
    const int before = pixelsOf(strip, curve);

    SECTION("An automation in a slot of the timeline: its curve")
    {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
      if(!m.createProcessInNewSlot(root, automationKey, {}))
        SKIP("Automation not built");
      m.commit();
      refreshed();
      CHECK(pixelsOf(strip, curve) > before + 10);
    }

    SECTION("An automation in a box: its curve, in the box")
    {
      auto& scenar = score::test::base_scenario(*doc);
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& box = m.createBox(
          scenar, TimeVal::fromMsecs(0),
          TimeVal{root.duration.defaultDuration().impl / 2}, 0.3);
      if(!m.createProcessInNewSlot(box, automationKey, {}))
        SKIP("Automation not built");
      m.commit();
      refreshed();
      CHECK(pixelsOf(strip, curve) > before + 10);
    }

    SECTION("Any other process: a block edged in its colour in the timeline")
    {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
      if(!m.createProcessInNewSlot(root, midiKey, {}))
        SKIP("Piano roll not built");
      m.commit();
      refreshed();
      // Its edge: a line across the interval's duration
      CHECK(pixelsOf(strip, notes, 8) >= strip.width() / 2);
    }
  });
}

TEST_CASE(
    "The overview is always beside the timeline, and filled",
    "[integration][gui][minimap]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    doc->view()->widget()->window()->resize(1400, 900);
    doc->view()->widget()->window()->show();
    score::test::settle();
    auto& p = presenterOf(*doc);
    auto& root = p.displayedInterval();
    auto& gv = p.view().view();
    auto& strip = p.view().verticalMinimap();

    const auto intervalInScene
        = [&] { return p.displayedIntervalPresenter()->view()->scenePos(); };
    // The main interval goes on from the timeline, scrolled to its top
    const auto mainInterval = [&] {
      gv.verticalScrollBar()->setValue(gv.verticalScrollBar()->minimum());
      return gv.mapFromScene(intervalInScene()).y();
    };
    const QColor line = p.displayedIntervalPresenter()
                            ->view()
                            ->intervalColor(Process::Style::instance())
                            .color();
    const auto check = [&] {
      REQUIRE(strip.isVisible());
      const int y = mainInterval();
      CHECK(y > 1);
      CHECK(std::abs(strip.toStrip(intervalInScene().y()) - y) <= 1.);
      CHECK(grabbed(strip).pixelColor(strip.width() / 2, y) == line);
    };
    const auto filled = [&] {
      // The last slot ends with the strip
      const QImage img = grabbed(strip);
      return img.pixelColor(img.width() - 3, img.height() - 4)
             != Process::Style::instance().MinimapBackground().color();
    };

    for(const double height : {4000., gv.viewport()->height() - 100., 80.})
    {
      INFO(height);
      resizeSlot(*doc, root, 0, height);
      score::test::settle();
      check();
      CHECK(filled());
    }

    // Nothing in the interval any more
    const int width = gv.width();
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Scenario::Command::RemoveProcessFromInterval{
            root, root.processes.begin()->id()});
    score::test::settle();
    REQUIRE(root.processes.empty());
    check();
    CHECK(gv.width() == width);

    p.setNodalMode(true);
    score::test::settle();
    CHECK(!strip.isVisible());
    p.setNodalMode(false);
    score::test::settle();
    check();

    doc->context().document.commandStack().undo();
    score::test::settle();
    check();
    CHECK(filled());
  });
}

TEST_CASE(
    "The overview spans what the score holds, as soon as it is edited",
    "[integration][gui][minimap]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    doc->view()->widget()->window()->resize(1400, 900);
    doc->view()->widget()->window()->show();
    score::test::settle();
    auto& p = presenterOf(*doc);
    auto& root = p.displayedInterval();
    auto& scenar = score::test::base_scenario(*doc);
    auto& strip = p.view().verticalMinimap();
    resizeSlot(*doc, root, 0, 2000.);

    const auto addInterval = [&](TimeVal end, double y) {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      m.createBox(scenar, TimeVal{end.impl / 10}, end, y);
      m.commit();
      doc->context().selectionStack.clear();
      score::test::settle();
    };
    const QColor line = score::Skin::instance().Base1.color();
    // How far right a line goes, in the strip's lower or upper half
    const auto extent = [&](double from, double to) {
      const QImage img = grabbed(strip);
      int right = 0;
      // Under the main interval, which goes all the way
      const int first = std::max(int(img.height() * from), int(strip.toStrip(strip.contentRect().top())) + 3);
      for(int y = first; y < img.height() * to; y++)
        for(int x = 0; x < img.width(); x++)
          if(near(img.pixel(x, y), line))
            right = std::max(right, x);
      return double(right) / img.width();
    };
    const TimeVal duration = root.duration.defaultDuration();

    SECTION("An interval past the last one: the others are drawn again shorter")
    {
      addInterval(TimeVal{duration.impl / 8}, 0.8);
      CHECK(extent(0.6, 1.) > 0.9);
      addInterval(TimeVal{duration.impl / 2}, 0.45);
      CHECK(extent(0.3, 0.6) > 0.9);
      CHECK(extent(0.6, 1.) == Approx(0.25).margin(0.06));
    }

    SECTION("A process in a slot of the timeline: whole, even past the intervals")
    {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
      if(!m.createProcessInNewSlot(root, automationKey, {}))
        SKIP("Automation not built");
      m.commit();
      addInterval(TimeVal{duration.impl / 4}, 0.8);
      CHECK(extent(0., 1.) == Approx(0.25).margin(0.06));
      // The ramp goes from one side of the strip to the other
      const QImage img = grabbed(strip);
      const QColor curve = score::Skin::instance().Tender1.color();
      int left = img.width(), right = 0;
      for(int y = 0; y < img.height(); y++)
        for(int x = 0; x < img.width(); x++)
          if(near(img.pixel(x, y), curve, 60))
          {
            left = std::min(left, x);
            right = std::max(right, x);
          }
      CHECK(left < img.width() / 8);
      CHECK(right > img.width() * 7 / 8);
      // up to its end at the top of the slot, not halfway
      const auto topOf = [&](int column) {
        for(int y = 0; y < img.height(); y++)
          if(near(img.pixel(column, y), curve, 60))
            return y;
        return -1;
      };
      CHECK(topOf(right) < topOf(left));
    }
  });
}

TEST_CASE(
    "A box in the overview hides those it is over", "[integration][gui][minimap]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    doc->view()->widget()->window()->resize(1400, 900);
    doc->view()->widget()->window()->show();
    score::test::settle();
    auto& p = presenterOf(*doc);
    auto& scenar = score::test::base_scenario(*doc);
    auto& strip = p.view().verticalMinimap();
    resizeSlot(*doc, p.displayedInterval(), 0, 2000.);
    const auto addBox = [&] {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& box = m.createBox(
          scenar, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(4000), 0.3);
      if(!m.createProcessInNewSlot(box, automationKey, {}))
        SKIP("Automation not built");
      m.commit();
      doc->context().selectionStack.clear();
      score::test::settle();
      strip.refresh();
      QApplication::processEvents();
    };
    addBox();
    const QImage one = grabbed(strip);
    addBox();
    addBox();
    // Blended, each box over the same place would show brighter
    CHECK(grabbed(strip) == one);
  });
}

TEST_CASE(
    "A sound in the overview shows the part of its file that plays",
    "[integration][gui][minimap]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    // 6 s: silent, then loud for the last two
    const QString path = dir.path() + "/late.wav";
    score::test::write_wav(path, 6., 0);
    {
      QFile f{path};
      REQUIRE(f.open(QIODevice::ReadWrite));
      const qint64 loud = 2 * 44100 * 2;
      REQUIRE(f.seek(f.size() - loud));
      f.write(QByteArray(loud, char(0x70)));
    }
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto sound = qobject_cast<Media::Sound::ProcessModel*>(
        score::test::add_process(*doc, score::test::sound_process_uuid, path));
    REQUIRE(sound);
    for(int i = 0; i < 100 && !sound->file()->finishedDecoding(); i++)
      score::test::settle();
    REQUIRE(sound->file()->finishedDecoding());
    // As the waveform threads do
    REQUIRE(sound->file()->waveformSummary());

    // A file at 60 bpm in a score at 120: twice as fast
    sound->setLoops(false);
    sound->setStretchMode(ossia::audio_stretch_mode::RubberBandStandard);
    sound->setNativeTempo(60.);
    REQUIRE(sound->fileTempoRatio() == Approx(2.));

    QImage img{90, 40, QImage::Format_RGB32};
    img.fill(Qt::black);
    {
      QPainter p{&img};
      Process::paintSchematic(p, *sound, QRectF{0, 0, 90, 40}, TimeVal::fromMsecs(3000));
    }
    const QColor wave = score::Skin::instance().Waveform1.color();
    // Off the middle line, where a silence is drawn too
    CHECK(!near(img.pixel(30, 15), wave));
    CHECK(!near(img.pixel(55, 15), wave));
    CHECK(near(img.pixel(65, 15), wave));
    CHECK(near(img.pixel(85, 15), wave));
  });
}

TEST_CASE(
    "Curves and gradients in the overview start and loop as in the timeline",
    "[integration][gui][minimap]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    const auto gradientKey
        = UuidKey<Process::ProcessModel>{"b5da735b-a76d-4314-8853-3e8a96486fb9"};

    for(const auto& key : {automationKey, gradientKey})
    {
      CAPTURE(key == gradientKey);
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
      auto proc = m.createProcessInNewSlot(score::test::base_interval(*doc), key, {});
      m.commit();
      REQUIRE(proc);
      const TimeVal whole = proc->duration();
      REQUIRE(whole > TimeVal::zero());

      const auto paint = [&](int width, TimeVal duration) {
        QImage img{width, 40, QImage::Format_RGB32};
        img.fill(Qt::black);
        QPainter p{&img};
        Process::paintSchematic(p, *proc, QRectF(img.rect()), duration);
        return img;
      };
      // Columns of `a` from `ax` unlike those of `b` from `bx`. The ends of
      // the part drawn are left out: a line's caps differ there
      const auto unlike
          = [](const QImage& a, int ax, const QImage& b, int bx, int width) {
        int n = 0;
        for(int x = 2; x < width - 2; x++)
          for(int y = 0; y < a.height(); y++)
            if(!near(a.pixel(ax + x, y), QColor{b.pixel(bx + x, y)}))
            {
              n++;
              break;
            }
        return n;
      };

      proc->setLoops(false);
      proc->setStartOffset(TimeVal::zero());
      const QImage full = paint(200, whole);
      // Something to tell apart
      REQUIRE(unlike(full, 0, full, 100, 100) > 50);

      // An interval longer than the process: not stretched to it
      CHECK(unlike(paint(400, TimeVal{whole.impl * 2}), 0, full, 0, 200) == 0);

      // Loops of its first quarter
      proc->setLoops(true);
      proc->setLoopDuration(TimeVal{whole.impl / 4});
      const QImage looped = paint(200, whole);
      for(int i = 0; i < 4; i++)
        CHECK(unlike(looped, i * 50, full, 0, 50) == 0);

      // From its middle
      proc->setLoops(false);
      proc->setStartOffset(TimeVal{whole.impl / 2});
      CHECK(unlike(paint(100, TimeVal{whole.impl / 2}), 0, full, 100, 100) == 0);
    }
  });
}

TEST_CASE(
    "A scenario in the overview starts and loops as in the timeline",
    "[integration][gui][minimap]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    doc->view()->widget()->window()->resize(1400, 900);
    doc->view()->widget()->window()->show();
    score::test::settle();
    auto& p = presenterOf(*doc);
    auto& root = p.displayedInterval();
    auto& scenar = score::test::base_scenario(*doc);
    auto& strip = p.view().verticalMinimap();
    resizeSlot(*doc, root, 0, 2000.);
    const TimeVal whole = root.duration.defaultDuration();

    // One interval, in the second eighth of the score
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      m.createBox(scenar, TimeVal{whole.impl / 8}, TimeVal{whole.impl / 4}, 0.5);
      m.commit();
      doc->context().selectionStack.clear();
      score::test::settle();
    }
    REQUIRE(strip.isVisible());

    // Whether the interval's line is at this part of the strip's width
    const QColor line = score::Skin::instance().Base1.color();
    const auto at = [&](double part) {
      const QImage img = grabbed(strip);
      const int x = int(part * img.width());
      // Under the main interval, which goes all the way
      for(int y = int(strip.toStrip(strip.contentRect().top())) + 3; y < img.height(); y++)
        if(near(img.pixel(x, y), line))
          return true;
      return false;
    };
    CommandDispatcher<> disp{doc->context().commandStack};
    CHECK(!at(0.25));
    CHECK(at(0.75));

    SECTION("Loops: once in each, up to the end of the score")
    {
      disp.submit(new Process::SetLoopDuration{scenar, TimeVal{whole.impl / 4}});
      disp.submit(new Process::SetLoop{scenar, true});
      score::test::settle();
      for(int i = 0; i < 4; i++)
      {
        CAPTURE(i);
        CHECK(!at((i + 0.25) / 4.));
        CHECK(at((i + 0.75) / 4.));
      }

      // From the interval's start: it is first in each loop
      disp.submit(new Process::SetStartOffset{scenar, TimeVal{whole.impl / 8}});
      score::test::settle();
      for(int i = 0; i < 4; i++)
      {
        CAPTURE(i);
        CHECK(at((i + 0.25) / 4.));
        CHECK(!at((i + 0.75) / 4.));
      }
    }

    SECTION("From later in it: the interval is all there is")
    {
      disp.submit(new Process::SetStartOffset{scenar, TimeVal{whole.impl / 8}});
      score::test::settle();
      CHECK(at(0.1));
      CHECK(at(0.9));
    }

    SECTION("Starting after its interval does: empty until then")
    {
      disp.submit(new Process::SetStartOffset{scenar, TimeVal{-(whole.impl / 4)}});
      score::test::settle();
      CHECK(!at(0.6));
      CHECK(at(0.85));
    }
  });
}
