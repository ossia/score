// A box in a scenario has one line at its left and one at its right, that of the
// events it is between: nothing beside it inside its layers.

#include <Process/ProcessList.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/IntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalView.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>

#include <core/document/Document.hpp>

#include <QGraphicsScene>
#include <QImage>
#include <QPainter>
#include <QWindow>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <cmath>

#include <algorithm>
#include <optional>
#include <utility>

TEST_CASE("The sides of a box are one line", "[integration][gui][paint][border]")
{
  const char* automation = "d2a67bd8-5d3f-404e-b6e9-e350cf2a833f";
  const bool nodes = GENERATE(false, true);
  const auto [start, length] = GENERATE(
      std::pair{1000., 4000.}, std::pair{1003.7, 3517.3}, std::pair{1231.1, 3517.3});
  enum State
  {
    Rest,
    Played,
    Selected
  };
  const int state = GENERATE(int(Rest), int(Played), int(Selected));
  CAPTURE(nodes, start, length, state);
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    const auto key = [](const char* uuid) {
      return UuidKey<Process::ProcessModel>::fromString(QString{uuid});
    };
    // Shown as a node
    std::optional<UuidKey<Process::ProcessModel>> node;
    for(auto& f : ctx.interfaces<Process::ProcessFactoryList>())
      if(f.prettyName() == "LFO")
        node = f.concreteKey();
    if(nodes && !node)
      SKIP("No LFO");
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto [t, e, st] = m.createDot(scenar, {TimeVal::fromMsecs(start), 0.2});
    auto& box = m.createIntervalAfter(
        scenar, st.id(), {TimeVal::fromMsecs(start + length), 0.2});
    m.createProcessInNewSlot(box, {key(automation), {}, {}});
    if(nodes)
      m.createProcessInNewSlot(box, {*node, {}, {}});
    if(auto* second = m.createProcess(box, key(automation), {}, {}))
      m.addLayerInNewSlot(box, *second);
    m.showRack(box);
    m.commit();
    // Heights between two pixels, as those that fit the nodes are
    if(start == 1231.1)
      box.setSlotHeight(Scenario::SlotId{0, Scenario::Slot::SmallView}, 151.5);
    REQUIRE(box.smallView().size() == (nodes ? 3 : 2));
    CHECK(ossia::any_of(box.smallView(), [](auto& s) { return s.nodal; }) == nodes);

    auto* pres
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(pres);
    auto& view = pres->view().view();
    view.window()->resize(1400, 900);
    score::test::run_events_for(300);
    if(length < 4000.)
    {
      CommandDispatcher<> disp{doc->context().commandStack};
      disp.submit(new Scenario::Command::AddScene{box, "A"});
      score::test::run_events_for(100);
      REQUIRE(box.scenes());
    }
    auto& first = scenar.events.at(e.id());
    auto& last = Scenario::endEvent(box, scenar);
    if(state == Played)
      for(auto* event : {&first, &last})
        event->setStatus(Scenario::ExecutionStatus::Happened, scenar);
    if(state == Selected)
      score::SelectionDispatcher{doc->context().selectionStack}.select(
          *box.processes.begin());
    score::test::run_events_for(state == Played ? 1200 : 50);

    for(const bool folded : {false, true})
    {
      CAPTURE(folded);
      if(folded)
      {
        box.setSmallViewVisible(false);
        score::test::run_events_for(100);
      }
      const Scenario::IntervalView* item{};
      for(auto* i : view.scene()->items())
        if(auto* v = dynamic_cast<Scenario::IntervalView*>(i);
           v && &v->presenter().model() == &box)
          item = v;
      REQUIRE(item);

      const QPointF origin = item->mapToScene(QPointF{});
      const double w = item->defaultWidth(), h = item->intervalAndRackHeight();
      REQUIRE(w > 40.);
      // The events are on whole pixels
      CHECK(origin.x() == std::round(origin.x()));
      CHECK(w == std::round(w));
      const QRectF area{
          origin.x() - 10., std::floor(origin.y()), w + 20., std::ceil(h) + 10.};
      const auto footer = box.metadata().getColor().getBrush().lighter180.brush.color();
      for(const double scale : {1., 1.25, 1.5, 2.})
      {
        CAPTURE(scale);
        QImage img{(area.size() * scale).toSize(), QImage::Format_RGB32};
        img.fill(Qt::black);
        {
          QPainter p{&img};
          view.scene()->render(&p, QRectF{QPointF{}, area.size() * scale}, area);
        }
        if(qEnvironmentVariableIsSet("SCORE_TEST_PICTURES"))
          img.save(QStringLiteral("%1/box-%2-%3-%4-%5-%6-%7.png")
                       .arg(qEnvironmentVariable("SCORE_TEST_PICTURES"))
                       .arg(int(nodes))
                       .arg(start)
                       .arg(length)
                       .arg(state)
                       .arg(int(folded))
                       .arg(int(scale * 100)));

        const auto is = [&](int x, int y, const QColor& c) {
          const auto p = img.pixelColor(x, y);
          return std::abs(p.red() - c.red()) + std::abs(p.green() - c.green())
                     + std::abs(p.blue() - c.blue())
                 < 24;
        };
        // The last line, that of its last slot
        const int middle = img.width() / 2;
        int bottom = img.height() - 1;
        while(bottom > 0 && !is(middle, bottom, footer))
          bottom--;
        REQUIRE(bottom > 40);
        int top = bottom;
        while(is(middle, top - 1, footer))
          top--;

        const auto check = [&](double edge) {
          const int from = int(std::round((edge - area.x() - 1.) * scale));
          const int to = int(std::round((edge - area.x()) * scale));
          CAPTURE(edge, from, to, bottom);
          // Of whatever colour the event is now, but one that is seen
          const auto line = img.pixelColor(from, bottom / 2);
          CHECK(line.lightness() > 100);
          // Under the point of the state. Those of the curves are over the line.
          int other = 0;
          for(int y = int(12. * scale); y <= bottom; y++)
            for(int x = from; x < to; x++)
              other += !is(x, y, line);
          CHECK(other == 0);
          // Not further than the last line, and nothing of its colour beside it
          int beside = 0;
          for(int x = from; x < to; x++)
            beside += is(x, bottom + 1, line);
          for(int y = int(12. * scale); y <= bottom; y++)
            beside += is(from - 1, y, line) + is(to, y, line);
          CHECK(beside == 0);
        };
        check(origin.x());
        check(origin.x() + w);

        // Each horizontal line goes from one to the other
        const int l = int(std::round(10. * scale)),
                  r = int(std::round((9. + w) * scale));
        for(int y = int(12. * scale); y <= bottom; y++)
        {
          if(!is(middle, y, footer))
            continue;
          CAPTURE(y);
          CHECK(is(l, y, footer));
          CHECK(is(r - 1, y, footer));
          CHECK_FALSE(is(r + int(scale) + 1, y, footer));
        }
      }
    }
  });
}

TEST_CASE("The line of a rigid interval is part of it", "[integration][gui][click]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto [t, e, st] = m.createDot(scenar, {TimeVal::fromMsecs(1000.), 0.2});
    auto& itv = m.createIntervalAfter(scenar, st.id(), {TimeVal::fromMsecs(5000.), 0.2});
    m.commit();
    REQUIRE(itv.duration.isRigid());
    auto* pres
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(pres);
    score::test::run_events_for(200);
    const Scenario::IntervalView* item{};
    for(auto* i : pres->view().scene().items())
      if(auto* v = dynamic_cast<Scenario::IntervalView*>(i);
         v && &v->presenter().model() == &itv)
        item = v;
    REQUIRE(item);
    REQUIRE(item->defaultWidth() > 40.);
    const auto clicked = static_cast<const QGraphicsItem*>(item)->shape();
    for(const double part : {0.1, 0.5, 0.9})
      for(const double y : {-2., 0., 2.})
      {
        CAPTURE(part, y);
        CHECK(clicked.contains(QPointF{item->defaultWidth() * part, y}));
      }
    CHECK_FALSE(clicked.contains(QPointF{item->defaultWidth() / 2., -20.}));
  });
}
