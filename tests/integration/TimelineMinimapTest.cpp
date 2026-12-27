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
#include <Scenario/Document/Minimap/OverviewButton.hpp>
#include <Scenario/Document/Minimap/Minimap.hpp>
#include <Scenario/Document/Minimap/VerticalMinimap.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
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
#include <QStatusTipEvent>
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

TEST_CASE("The button after the overview shows half as much again", "[integration][gui][minimap][zoom]")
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
    auto& button = p.view().extendButton();
    const auto shown = [&] { return itv.duration.guiDuration().msec(); };
    const auto steps = doc->commandStack().size();
    const auto length = itv.duration.defaultDuration();

    // After the end that can be dragged, on the line of the overview
    REQUIRE(button.isVisible());
    CHECK(button.mapTo(w, QPoint{}).x() >= p.view().verticalMinimap().mapTo(w, QPoint{}).x());
    CHECK(
        button.width() + p.view().fitButton().width() == p.view().verticalMinimap().width());
    CHECK(button.height() == 20);

    map.setLargeView();
    score::test::settle();
    for(int i = 0; i < 3; i++)
    {
      const double before = shown();
      score::test::mouseClick(button, button.rect().center());
      score::test::settle();
      CHECK(shown() == Approx(1.5 * before));
      CHECK(map.leftHandle() == Approx(0.).margin(1.));
      CHECK(map.rightHandle() == Approx(map.width()).margin(1.));
    }

    // Its help says the length of the next click, without leaving it
    {
      struct Tips final : QObject
      {
        QString last;
        bool eventFilter(QObject*, QEvent* ev) override
        {
          if(ev->type() == QEvent::StatusTip)
            last = static_cast<QStatusTipEvent*>(ev)->tip();
          return false;
        }
      } tips;
      button.installEventFilter(&tips);
      button.setAttribute(Qt::WA_UnderMouse);
      score::test::mouseClick(button, button.rect().center());
      CHECK(tips.last.contains(TimeVal{itv.duration.guiDuration() * 1.5}.toString()));
      button.setAttribute(Qt::WA_UnderMouse, false);
      button.removeEventFilter(&tips);
      score::test::settle();
    }

    // Zoomed in, from the same date to the new end
    map.modifyHandles(map.width() / 2., map.width() * 0.75);
    score::test::settle();
    const double start = map.leftHandle() / map.width() * shown();
    score::test::mouseClick(button, button.rect().center());
    score::test::settle();
    CHECK(map.leftHandle() / map.width() * shown() == Approx(start).epsilon(0.01));
    CHECK(map.rightHandle() == Approx(map.width()).margin(1.));

    // The score stays as it is
    CHECK(itv.duration.defaultDuration() == length);
    CHECK(doc->commandStack().size() == steps);

    // The other one goes back to the end of the score, or to that of what is after it
    const auto fit = [&] {
      score::test::mouseClick(p.view().fitButton(), p.view().fitButton().rect().center());
      score::test::settle();
      CHECK(map.leftHandle() == Approx(0.).margin(1.));
      CHECK(map.rightHandle() == Approx(map.width()).margin(1.));
    };
    fit();
    CHECK(shown() == Approx(1.1 * length.msec()));
    CHECK(itv.duration.defaultDuration() == length);
    CHECK(doc->commandStack().size() == steps);
    {
      auto& scenar = score::test::base_scenario(*doc);
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      m.createDot(scenar, {TimeVal{length * 3.}, 0.2});
      m.commit();
    }
    fit();
    CHECK(shown() == Approx(3.3 * length.msec()));
    doc->commandStack().undo();
    fit();

    // Dragging the end does not go further
    const double before = shown();
    map.setHandles(0., map.width());
    map.visibleRectChanged(0., map.width());
    score::test::settle();
    CHECK(shown() == before);

    p.setNodalMode(true);
    score::test::settle();
    CHECK(!button.isVisible());
  });
}

TEST_CASE("The overview is drawn again whatever moves its handles", "[integration][gui][minimap]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    QWidget* w = doc->view()->widget();
    w->window()->resize(1400, 900);
    w->window()->show();
    score::test::settle();
    auto& map = presenterOf(*doc).view().minimap();
    bool drawn{};
    QObject::connect(
        map.scene(), &QGraphicsScene::changed, &map, [&](const QList<QRectF>& region) {
      for(const auto& r : region)
        drawn |= r.contains(map.mapRectToScene(QRectF{map.leftHandle(), 5., 4., 5.}));
    });
    const auto moves = [&](auto f) {
      map.setLargeView();
      score::test::settle();
      drawn = false;
      f();
      score::test::settle();
      return drawn && map.leftHandle() > 100.;
    };
    const double width = map.width();
    CHECK(moves([&] { map.setLeftHandle(width / 2.); }));
    CHECK(moves([&] { map.setHandles(width / 2., width * 0.75); }));
    CHECK(moves([&] { map.modifyHandles(width / 2., width * 0.75); }));
    // As a zoom that is saved, boxes that are dropped, and what was recorded do
    CHECK(moves([&] { map.restoreHandles(width / 2., width * 0.75); }));
  });
}

TEST_CASE("Both ends of the overview are as easy to take", "[integration][gui][minimap]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    QWidget* w = doc->view()->widget();
    w->window()->resize(1400, 900);
    w->window()->show();
    score::test::settle();
    auto& map = presenterOf(*doc).view().minimap();
    // By how much a press at x and a move inside make what is shown shorter
    const auto moved = [&](double x, double by) {
      map.setLargeView();
      const double before = map.rightHandle() - map.leftHandle();
      const auto send = [&](QEvent::Type type, double at) {
        QGraphicsSceneMouseEvent ev{type};
        ev.setButton(type == QEvent::GraphicsSceneMouseMove ? Qt::NoButton : Qt::LeftButton);
        ev.setButtons(Qt::LeftButton);
        ev.setPos({at, 10.});
        ev.setLastPos({x, 10.});
        ev.setScenePos(map.mapToScene(ev.pos()));
        ev.setLastScenePos(map.mapToScene(ev.lastPos()));
        ev.setScreenPos(QPoint(int(at), 10));
        ev.setLastScreenPos(QPoint(int(x), 10));
        map.scene()->sendEvent(&map, &ev);
      };
      send(QEvent::GraphicsSceneMousePress, x);
      send(QEvent::GraphicsSceneMouseMove, x + by);
      send(QEvent::GraphicsSceneMouseRelease, x + by);
      return before - (map.rightHandle() - map.leftHandle());
    };
    // As many pixels as around a handle in the middle
    for(int i = 0; i <= 6; i++)
    {
      CAPTURE(i);
      CHECK(moved(i, 100.) > 50.);
      CHECK(moved(map.width() - i, -100.) > 50.);
    }
    CHECK(moved(20., 100.) == Approx(0.).margin(1.));
    CHECK(moved(map.width() - 20., -100.) == Approx(0.).margin(1.));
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
