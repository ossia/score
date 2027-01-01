// Messages converted to automations and back: the same values at the same dates,
// in one undo step.
#include <Process/Commands/Properties.hpp>

#include <Automation/AutomationModel.hpp>
#include <Curve/CurveModel.hpp>
#include <Curve/Segment/CurveSegmentModel.hpp>
#include <Dataflow/Commands/EditConnection.hpp>
#include <Messages/MessagesCommands.hpp>
#include <Messages/MessagesEdit.hpp>
#include <Recording/Takes/ConvertMessages.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <array>

namespace
{
using namespace Messages;

State::AddressAccessor address(const QString& s)
{
  auto a = State::parseAddressAccessor(s);
  REQUIRE(a);
  return *a;
}
DatedMessage at(double t, const QString& a, ossia::value v)
{
  return {TimeVal::fromMsecs(t), State::Message{address(a), std::move(v)}, {}};
}

ProcessModel& messagesIn(score::Document& doc)
{
  auto* p = score::test::add_process(
      doc, QStringLiteral("6c1f2a0e-93f4-4d0b-8a57-51f0c7de8e2b"), {});
  REQUIRE(p);
  return *safe_cast<ProcessModel*>(p);
}

template <typename T>
std::vector<T*> all(const Scenario::IntervalModel& box)
{
  std::vector<T*> r;
  for(auto& p : box.processes)
    if(auto* a = qobject_cast<T*>(&p))
      r.push_back(a);
  return r;
}

Recording::CurveOptions steps()
{
  Recording::CurveOptions c;
  c.stepped = true;
  c.simplify = false;
  return c;
}
}

TEST_CASE("messages become automations and come back the same", "[messages][automation]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    auto& box = score::test::base_interval(*doc);
    auto& p = messagesIn(*doc);
    p.apply(addMessages(
        p, {at(0, "dev:/a", 1.f), at(0, "dev:/v", ossia::vec2f{1.f, 10.f}),
            at(100, "dev:/s", std::string{"x"}), at(250, "dev:/a", 5.f),
            at(500, "dev:/v", ossia::vec2f{2.f, 20.f}), at(1000, "dev:/a", -2.f),
            at(1000, "dev:/bang", ossia::impulse{})}));
    p.setStartOffset(TimeVal::fromMsecs(-20));
    const auto lanes = p.lanes();
    const auto messages = p.messages();
    const auto id = p.id();
    std::vector<int32_t> ids;
    for(const auto& l : lanes)
      ids.push_back(l.id);
    const int before = doc->commandStack().currentIndex();

    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      REQUIRE(Recording::messagesToAutomations(m, box, p, ids, steps()));
      m.commit();
    }
    CHECK(doc->commandStack().currentIndex() == before + 1);
    // The string and the impulse stay
    CHECK(p.lanes().size() == 2);
    CHECK(p.messages().size() == 2);
    auto automations = all<Automation::ProcessModel>(box);
    REQUIRE(automations.size() == 3);
    const auto of = [&](const QString& a) -> Automation::ProcessModel& {
      for(auto* x : automations)
        if(x->address() == address(a))
          return *x;
      FAIL(a.toStdString());
      std::abort();
    };
    CHECK(of("dev:/a").min() == -2.);
    CHECK(of("dev:/a").max() == 5.);
    CHECK(of("dev:/a").startOffset() == TimeVal::fromMsecs(-20));

    const auto back = Recording::messagesOf(of("dev:/a"));
    REQUIRE(back.size() == 3);
    for(auto [i, t, v] : {std::tuple{0, 0., 1.f}, {1, 250., 5.f}, {2, 1000., -2.f}})
    {
      INFO(i);
      CHECK(std::abs(back[i].date.msec() - t) < 1e-3);
      CHECK(std::abs(back[i].message.value.get<float>() - v) < 1e-5f);
    }
    CHECK(Recording::messagesOf(of("dev:/v@[1]")).size() == 2);

    {
      auto& a = of("dev:/a");
      const auto converts = [&] {
        Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
        return bool(Recording::automationToMessages(m, box, a));
      };
      a.setTween(true);
      CHECK(!converts());
      a.setTween(false);

      auto* fed = score::test::add_process(
          *doc, QStringLiteral("12a5d9b8-823e-4303-99f8-34db37c448b4"), {});
      REQUIRE(fed);
      REQUIRE(!fed->inlets().empty());
      auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
      CommandDispatcher<> disp{doc->context().commandStack};
      disp.submit(new Dataflow::CreateCable{
          model, getStrongId(model.cables), Process::CableType::ImmediateGlutton,
          *a.outlet, *fed->inlets().front()});
      CHECK(!a.outlet->cables().empty());
      CHECK(!converts());
      while(doc->commandStack().currentIndex() > before + 1)
        doc->commandStack().undo();
      CHECK(Recording::canBeMessages(a));
    }

    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto* q = Recording::automationToMessages(m, box, of("dev:/a"));
      REQUIRE(q);
      m.commit();
      CHECK(q->messages().size() == 3);
      CHECK(q->lanes().front().address == address("dev:/a"));
      CHECK(q->startOffset() == TimeVal::fromMsecs(-20));
    }
    CHECK(all<Automation::ProcessModel>(box).size() == 2);

    doc->commandStack().undo();
    CHECK(all<Automation::ProcessModel>(box).size() == 3);
    doc->commandStack().undo();
    CHECK(all<Automation::ProcessModel>(box).empty());
    auto found = all<ProcessModel>(box);
    REQUIRE(found.size() == 1);
    CHECK(found.front()->id() == id);
    CHECK(found.front()->lanes() == lanes);
    CHECK(found.front()->messages() == messages);
    doc->commandStack().redo();
    doc->commandStack().redo();
    CHECK(all<Automation::ProcessModel>(box).size() == 2);
  });
}

TEST_CASE("a curve that moves is sampled up to its last value", "[messages][automation]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    auto* a = safe_cast<Automation::ProcessModel*>(score::test::add_process(
        *doc, QStringLiteral("d2a67bd8-5d3f-404e-b6e9-e350cf2a833f"), {}));
    REQUIRE(a);
    CHECK(Recording::messagesOf(*a).empty());
    a->setAddress(address("dev:/a"));
    a->setMin(0.);
    a->setMax(10.);
    const double seconds = a->duration().sec();
    const auto m = Recording::messagesOf(*a, 100.);
    CHECK(std::abs(double(m.size()) - seconds * 100.) < 3.);
    CHECK(m.front().message.value == ossia::value{0.f});
    CHECK(m.back().message.value == ossia::value{10.f});
    CHECK(m.back().date == a->duration());
    for(std::size_t i = 1; i < m.size(); i++)
      CHECK(m[i - 1].date < m[i].date);
  });
}

TEST_CASE("a conversion keeps what is at the end", "[messages][automation]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    auto& box = score::test::base_interval(*doc);
    auto& p = messagesIn(*doc);
    const bool loops = GENERATE(false, true);
    CAPTURE(loops);
    const auto end = p.duration();
    p.setLoops(loops);
    p.setLoopDuration(end);
    p.apply(addMessages(
        p, {at(0, "dev:/a", 1.f), at(250, "dev:/a", 5.f),
            {end, State::Message{address("dev:/a"), 3.f}, {}},
            {end + TimeVal::fromMsecs(1), State::Message{address("dev:/a"), 4.f}, {}}}));

    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    REQUIRE(Recording::messagesToAutomations(
        m, box, p, std::array{p.lanes()[0].id}, steps()));
    const auto automations = all<Automation::ProcessModel>(box);
    REQUIRE(automations.size() == 1);
    // What does not play is not lost
    CHECK(p.messages().size() == (loops ? 2 : 1));
    CHECK(p.messages().back().value == ossia::value{4.f});
    CHECK(!p.lanes()[0].muted);
    auto* back = Recording::automationToMessages(m, box, *automations.front());
    REQUIRE(back);
    m.commit();

    const auto& messages = back->messages();
    REQUIRE(messages.size() == (loops ? 2 : 3));
    CHECK(messages[0].value == ossia::value{1.f});
    CHECK(std::abs(messages[1].date.msec() - 250.) < 1e-3);
    if(!loops)
    {
      CHECK(messages[2].date == end);
      CHECK(std::abs(messages[2].value.get<float>() - 3.f) < 1e-5f);
      CHECK(back->isPlayed(messages[2].date));
    }
  });
}

TEST_CASE("a conversion has what plays from a start offset", "[messages][automation]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    auto& box = score::test::base_interval(*doc);
    auto& p = messagesIn(*doc);
    const auto length = p.duration();
    const auto offset = TimeVal::fromMsecs(4000);
    const bool loops = GENERATE(false, true);
    CAPTURE(loops);
    p.setStartOffset(offset);
    if(loops)
    {
      p.setLoops(true);
      p.setLoopDuration(length);
    }
    const auto after = [&](double ms) {
      return DatedMessage{
          length + TimeVal::fromMsecs(ms), State::Message{address("dev:/a"), 0.1f}, {}};
    };

    SECTION("what is before the start is held from there")
    {
      p.apply(addMessages(p, {at(2500, "dev:/a", .75f), after(2000)}));
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      const auto r = Recording::messagesToAutomations(
          m, box, p, std::array{p.lanes()[0].id}, steps());
      REQUIRE(r);
      CHECK(r.kept.empty());
      m.commit();
      CHECK(all<ProcessModel>(box).empty());
      const auto automations = all<Automation::ProcessModel>(box);
      REQUIRE(automations.size() == 1);
      const auto& a = *automations.front();
      CHECK(a.startOffset() == TimeVal::zero());
      CHECK(a.loops() == loops);
      const auto back = Recording::messagesOf(a);
      REQUIRE(back.size() == 2);
      CHECK(back[0].date == TimeVal::zero());
      CHECK(std::abs(back[0].message.value.get<float>() - .75f) < 1e-5f);
      CHECK(std::abs((back[1].date - length).msec() + 2000.) < 1e-3);
      CHECK(std::abs(back[1].message.value.get<float>() - .1f) < 1e-5f);
    }
    SECTION("what does not play stays, and is not sent at the start")
    {
      p.apply(addMessages(
          p, {at(1000, "dev:/a", .2f), at(2500, "dev:/a", .75f), after(2000),
              after(5000)}));
      const auto lanes = p.lanes();
      const auto messages = p.messages();
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      const auto r = Recording::messagesToAutomations(
          m, box, p, std::array{p.lanes()[0].id}, steps());
      CHECK(r.kept.size() == 1);
      // It would play after the end, where the muted messages do not
      CHECK(bool(r) == loops);
      if(!loops)
      {
        CHECK(p.messages() == messages);
        CHECK(p.lanes() == lanes);
        CHECK(all<Automation::ProcessModel>(box).empty());
        return;
      }
      m.commit();
      REQUIRE(all<Automation::ProcessModel>(box).size() == 1);
      CHECK(all<Automation::ProcessModel>(box)[0]->nodeState() == Process::NodeState::On);
      REQUIRE(p.messages().size() == 2);
      CHECK(p.messages()[0].value == ossia::value{.2f});
      CHECK(p.messages()[1].date == messages[3].date);
      CHECK(p.lanes()[0].muted);
      doc->commandStack().undo();
      CHECK(p.lanes() == lanes);
      CHECK(p.messages() == messages);
      doc->commandStack().redo();
      CHECK(p.messages().size() == 2);
    }
  });
}

TEST_CASE("what plays after the end of a curve still does", "[messages][automation]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    auto& box = score::test::base_interval(*doc);
    auto& p = messagesIn(*doc);
    box.duration.setRigid(false);
    box.duration.setMaxInfinite(true);
    p.apply(addMessages(
        p, {at(0, "dev:/a", 1.f), at(0, "dev:/b", 1.f), at(0, "dev:/s", std::string{"x"}),
            {p.duration() + TimeVal::fromMsecs(100), {address("dev:/a"), 2.f}, {}}}));
    const auto lanes = p.lanes();
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    const auto r = Recording::messagesToAutomations(
        m, box, p, std::array{lanes[0].id, lanes[1].id, lanes[2].id}, steps());
    CHECK(r);
    CHECK(r.kept.size() == 2);
    m.commit();
    REQUIRE(p.lanes().size() == 2);
    CHECK(p.lanes()[0] == lanes[0]);
    CHECK(p.lanes()[1] == lanes[2]);
    REQUIRE(p.messages().size() == 2);
    CHECK(p.messages().back().value == ossia::value{2.f});
    CHECK(all<Automation::ProcessModel>(box).size() == 2);
  });
}

TEST_CASE("a conversion keeps what is silent silent", "[messages][automation]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    using Process::NodeState;
    auto* doc = score::test::new_document(app);
    auto& box = score::test::base_interval(*doc);
    const auto state
        = GENERATE(NodeState::On, NodeState::Bypassed, NodeState::Muted);
    CAPTURE(int(state));
    auto& p = messagesIn(*doc);
    p.apply(addMessages(
        p, {at(0, "dev:/a", 1.f), at(0, "dev:/b", 2.f), at(100, "dev:/a", 5.f),
            at(100, "dev:/b", 6.f)}));
    p.apply(setMuted(p, std::array{p.lanes()[1].id}, true));
    p.setNodeState(state);

    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      REQUIRE(Recording::messagesToAutomations(
          m, box, p, std::array{p.lanes()[0].id, p.lanes()[1].id}, steps()));
      m.commit();
    }
    const auto automations = all<Automation::ProcessModel>(box);
    REQUIRE(automations.size() == 2);
    for(auto* a : automations)
    {
      const bool muted = a->address() == address("dev:/b");
      CHECK(a->nodeState() == (muted ? NodeState::Muted : state));
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      const auto before = a->nodeState();
      auto* q = Recording::automationToMessages(m, box, *a);
      REQUIRE(q);
      m.commit();
      CHECK(q->nodeState() == before);
    }
  });
}
