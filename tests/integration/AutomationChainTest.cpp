// Two automations of the same address meeting at a state keep each other's
// end points in sync: the one that ends there sets the start of the one that
// follows, and the other way around. The values go through each curve's
// [min, max] scaling in float, and are stored as doubles, so an exact
// comparison always sees a difference while SegmentModel::setStart / setEnd
// (fuzzy, as QPointF's operator!=) change nothing. A side that announces a
// change anyway makes the two call each other until the stack overflows.
#include <State/Address.hpp>

#include <Process/Process.hpp>

#include <Automation/AutomationModel.hpp>
#include <Curve/CurveModel.hpp>
#include <Curve/Segment/CurveSegmentData.hpp>
#include <Curve/Segment/CurveSegmentModel.hpp>
#include <Curve/Segment/Power/PowerSegment.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <catch2/catch_all.hpp>

namespace
{
using score::test::base_scenario;

Automation::ProcessModel& addAutomation(score::Document& doc, Scenario::IntervalModel& itv)
{
  auto cmd = new Scenario::Command::AddOnlyProcessToInterval{
      itv, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {}, QPointF{}};
  CommandDispatcher<>{doc.context().commandStack}.submit(cmd);
  auto& p = itv.processes.at(cmd->processId());
  return *safe_cast<Automation::ProcessModel*>(&p);
}

Automation::ProcessModel* automationIn(Scenario::IntervalModel& itv)
{
  for(auto& p : itv.processes)
    if(auto a = qobject_cast<Automation::ProcessModel*>(&p))
      return a;
  return nullptr;
}

double endY(Automation::ProcessModel& a)
{
  return a.curve().sortedSegments().back()->end().y();
}
double startY(Automation::ProcessModel& a)
{
  return a.curve().sortedSegments().front()->start().y();
}
}

TEST_CASE(
    "automations of one address around a state settle on the value they share",
    "[integration][automation]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& ctx = doc->context();
    auto& scenar = base_scenario(*doc);

    auto create1 = new Scenario::Command::CreateInterval_State_Event_TimeSync{
        scenar, scenar.states.begin()->id(), TimeVal::fromMsecs(2000), 0.3, false};
    const auto id1 = create1->createdInterval();
    CommandDispatcher<>{ctx.commandStack}.submit(create1);
    auto& itv1 = scenar.interval(id1);
    auto create2 = new Scenario::Command::CreateInterval_State_Event_TimeSync{
        scenar, itv1.endState(), TimeVal::fromMsecs(4000), 0.3, false};
    const auto id2 = create2->createdInterval();
    CommandDispatcher<>{ctx.commandStack}.submit(create2);
    auto& itv2 = scenar.interval(id2);

    // 0.1 is 0.0125 in the first range and (0.1 - 0.001) / 7.999 in the
    // second, neither exact in float.
    const auto addr = *State::parseAddressAccessor("score:/controls/op/decay");
    auto& a = addAutomation(*doc, itv1);
    auto& b = addAutomation(*doc, itv2);
    a.setMin(0.);
    a.setMax(8.);
    b.setMin(0.001);
    b.setMax(8.);
    a.curve().sortedSegments().back()->setEnd({1., 0.1 / 8.});
    b.curve().sortedSegments().front()->setStart({0., (0.1 - 0.001) / 7.999});
    a.setAddress(addr);
    b.setAddress(addr);

    // Editing either curve must not recurse.
    a.curve().changed();
    b.curve().changed();
    QApplication::processEvents();
    CHECK(endY(a) == Catch::Approx(0.0125));
    CHECK(startY(b) == Catch::Approx((0.1 - 0.001) / 7.999));

    // Loading the document connects them again, which must not recurse either.
    for(auto reloaded :
        {score::test::reload_via_json(app, *doc), score::test::reload_via_bytes(app, *doc)})
    {
      REQUIRE(reloaded);
      auto& rs = base_scenario(*reloaded);
      auto ra = automationIn(rs.interval(id1));
      auto rb = automationIn(rs.interval(id2));
      REQUIRE(ra);
      REQUIRE(rb);
      CHECK(endY(*ra) == Catch::Approx(0.0125));
      CHECK(startY(*rb) == Catch::Approx((0.1 - 0.001) / 7.999));

      // A real change still reaches the other automation.
      ra->curve().sortedSegments().back()->setEnd({1., 0.5});
      ra->curve().changed();
      QApplication::processEvents();
      CHECK(startY(*rb) == Catch::Approx((4. - 0.001) / 7.999).epsilon(1e-5));
    }
  });
}

TEST_CASE(
    "undoing messages added to a state gives the automations around it their ranges and "
    "their curves back",
    "[integration][automation][undo]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& ctx = doc->context();
    auto& scenar = base_scenario(*doc);

    // Three intervals one after the other, automated on one address, and the
    // second one also on another
    std::vector<Scenario::IntervalModel*> intervals;
    auto from = scenar.states.begin()->id();
    for(int i = 0; i < 3; i++)
    {
      auto cmd = new Scenario::Command::CreateInterval_State_Event_TimeSync{
          scenar, from, TimeVal::fromMsecs(2000 * (i + 1)), 0.3, false};
      const auto id = cmd->createdInterval();
      CommandDispatcher<>{ctx.commandStack}.submit(cmd);
      intervals.push_back(&scenar.interval(id));
      from = intervals.back()->endState();
    }
    const auto x = *State::parseAddressAccessor("dev:/x");
    const auto y = *State::parseAddressAccessor("dev:/y");
    const auto automate = [&](int i, const State::AddressAccessor& address, double min,
                              double max) {
      auto& a = addAutomation(*doc, *intervals[i]);
      a.setMin(min);
      a.setMax(max);
      // Points in the middle too
      a.curve().fromCurveData([] {
        std::vector<Curve::SegmentData> segments(2);
        for(int k = 0; k < 2; k++)
        {
          segments[k].id = Id<Curve::SegmentModel>{k + 1};
          segments[k].type = Metadata<ConcreteKey_k, Curve::PowerSegment>::get();
          segments[k].specificSegmentData = QVariant::fromValue(Curve::PowerSegmentData{});
        }
        segments[0].start = {0., 0.1};
        segments[0].end = segments[1].start = {0.4, 0.9};
        segments[1].end = {1., 0.3};
        segments[0].following = segments[1].id;
        segments[1].previous = segments[0].id;
        return segments;
      }());
      a.setAddress(address);
      return &a;
    };
    const std::vector<Automation::ProcessModel*> automations{
        automate(0, x, 0., 1.), automate(1, x, -0.1, 0.7), automate(1, y, 0.1, 1.3),
        automate(2, x, 0., 8.)};
    for(auto* a : automations)
      a->curve().changed();
    QApplication::processEvents();

    struct Shape
    {
      double min{}, max{};
      std::vector<std::pair<Curve::Point, Curve::Point>> segments;
      bool operator==(const Shape&) const = default;
    };
    const auto shapes = [&] {
      std::vector<Shape> r;
      for(auto* a : automations)
      {
        Shape s{a->min(), a->max(), {}};
        for(auto* seg : a->curve().sortedSegments())
          s.segments.emplace_back(seg->start(), seg->end());
        r.push_back(std::move(s));
      }
      return r;
    };
    const auto messages = [&] {
      std::vector<State::MessageList> r;
      for(auto* itv : intervals)
        for(const auto& id : {itv->startState(), itv->endState()})
          r.push_back(Process::flatten(scenar.state(id).messages().rootNode()));
      return r;
    };
    const auto oldShapes = shapes();
    const auto oldMessages = messages();

    for(const float value : {50.f, -20.f, 0.5f})
    {
      CAPTURE(value);
      auto& stack = doc->commandStack();
      auto cmd = new Scenario::Command::AddMessagesToState{
          scenar.state(intervals[1]->endState()), {{x, value}, {y, value}}};
      CommandDispatcher<>{ctx.commandStack}.submit(cmd);
      const auto newShapes = shapes();
      const auto newMessages = messages();
      CHECK(newShapes != oldShapes);
      if(value == 50.f)
      {
        CHECK(automations[1]->max() == 50.);
        CHECK(automations[2]->max() == 50.);
        CHECK(automations[3]->max() == 50.);
      }

      // As saved for the recovery of a crash
      Scenario::Command::AddMessagesToState saved;
      saved.deserialize(cmd->serialize());

      for(int i = 0; i < 2; i++)
      {
        stack.undo();
        CHECK(shapes() == oldShapes);
        CHECK(messages() == oldMessages);
        stack.redo();
        CHECK(shapes() == newShapes);
        CHECK(messages() == newMessages);
      }
      saved.undo(ctx);
      CHECK(shapes() == oldShapes);
      saved.redo(ctx);
      CHECK(shapes() == newShapes);
      stack.undo();
      CHECK(shapes() == oldShapes);
    }
  });
}
