// A box in a scenario has one line at its left and one at its right, that of the
// events it is between: nothing beside it inside its layers.

#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/IntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalView.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/document/DocumentInterface.hpp>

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

#include <algorithm>
#include <cmath>

TEST_CASE("The sides of a box are one line", "[integration][gui][paint][border]")
{
  const char* kind = GENERATE("d2a67bd8-5d3f-404e-b6e9-e350cf2a833f");
  const double start = GENERATE(1000., 1003.7, 1231.1);
  const double scale = GENERATE(1., 2.);
  CAPTURE(kind, start, scale);
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto [t, e, st] = m.createDot(scenar, {TimeVal::fromMsecs(start), 0.2});
    auto& box
        = m.createIntervalAfter(scenar, st.id(), {TimeVal::fromMsecs(start + 4000.), 0.2});
    const auto key = UuidKey<Process::ProcessModel>::fromString(QString{kind});
    m.createProcessInNewSlot(box, {key, {}, {}});
    m.createProcessInNewSlot(box, {key, {}, {}});
    m.showRack(box);
    m.commit();

    auto* pres = score::IDocument::try_presenterDelegate<
        Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(pres);
    auto& view = pres->view().view();
    view.window()->resize(1400, 900);
    score::test::run_events_for(300);
    const Scenario::IntervalView* item{};
    for(auto* i : view.scene()->items())
      if(auto* v = dynamic_cast<Scenario::IntervalView*>(i);
         v && &v->presenter().model() == &box)
        item = v;
    REQUIRE(item);

    const QPointF origin = item->mapToScene(QPointF{});
    const double w = item->defaultWidth(), h = item->intervalAndRackHeight();
    REQUIRE(w > 40.);
    const QRectF area{
        std::floor(origin.x()) - 10., std::floor(origin.y()), std::ceil(w) + 20.,
        std::ceil(h) + 10.};
    QImage img{(area.size() * scale).toSize(), QImage::Format_RGB32};
    img.fill(Qt::black);
    {
      QPainter p{&img};
      view.scene()->render(&p, QRectF{img.rect()}, area);
    }
    if(qEnvironmentVariableIsSet("SCORE_TEST_PICTURES"))
      img.save(QStringLiteral("%1/box-%2-%3.png")
                   .arg(qEnvironmentVariable("SCORE_TEST_PICTURES"))
                   .arg(start)
                   .arg(scale));

    const auto line = scenar.events.at(e.id()).color(Process::Style::instance()).color();
    const auto isLine = [&](int x, int y) {
      const auto c = img.pixelColor(x, y);
      return std::abs(c.red() - line.red()) + std::abs(c.green() - line.green())
                 + std::abs(c.blue() - line.blue())
             < 260;
    };
    // Under its own line, down to the last one of its slots
    const int from = int(8. * scale), to = int((h - 2.) * scale);
    const int one = int(scale);
    const auto check = [&](double edge, bool left) {
      const int at = int(std::round((edge - area.x()) * scale));
      // The first and the last points of the curves are over it
      int covered = 0;
      for(int y = from; y < to; y++)
      {
        int first = -1, n = 0;
        // The line of the slots goes to the edge
        for(int x = at - 2 * one; x < at + 2 * one; x++)
          if(isLine(x, y))
          {
            if(first < 0)
              first = x;
            n++;
          }
        CAPTURE(left, y, first - at, n);
        if(n == 0 && covered++ < 20 * one)
          continue;
        if(n >= 3 * one)
          continue;
        REQUIRE(n == one);
        REQUIRE(first == at - one);
      }
    };
    check(origin.x(), true);
    check(origin.x() + w, false);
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
    auto* pres = score::IDocument::try_presenterDelegate<
        Scenario::ScenarioDocumentPresenter>(*doc);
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
