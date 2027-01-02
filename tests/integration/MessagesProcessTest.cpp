// The Messages process: what its edits change and undo, what it saves, the
// messages it shares with States both ways, and what it sends when it plays.

#include <State/Message.hpp>
#include <State/MessageListSerialization.hpp>

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/Preset.hpp>
#include <Process/State/MessageNode.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <LocalTree/LocalTreeDocumentPlugin.hpp>
#include <LocalTree/ScriptableProcessComponent.hpp>
#include <LocalTree/ScriptableScenarioComponent.hpp>
#include <Messages/MessagesCommands.hpp>
#include <Messages/MessagesEdit.hpp>
#include <Messages/MessagesExecution.hpp>
#include <Messages/MessagesModel.hpp>
#include <Scenario/Application/Menus/ScenarioCopy.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Scenario/PasteAnchors.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Execution/score2OSSIA.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/selection/SelectionDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/editor/state/message.hpp>
#include <ossia/editor/state/state.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/generic/generic_device.hpp>

#include <QMimeData>

#include <catch2/catch_all.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Scriptable.hpp>

namespace
{
using namespace Messages;

State::AddressAccessor address(const QString& s)
{
  auto a = State::parseAddressAccessor(s);
  REQUIRE(a);
  return *a;
}

TimeVal ms(double t)
{
  return TimeVal::fromMsecs(t);
}

DatedMessage at(double t, const QString& a, ossia::value v)
{
  return {ms(t), State::Message{address(a), std::move(v)}, {}};
}

ProcessModel& messagesIn(score::Document& doc)
{
  auto* p = score::test::add_process(
      doc, QStringLiteral("6c1f2a0e-93f4-4d0b-8a57-51f0c7de8e2b"), {});
  REQUIRE(p);
  return *safe_cast<ProcessModel*>(p);
}

struct Content
{
  std::vector<Lane> lanes;
  std::vector<TimedMessage> messages;
  explicit Content(const ProcessModel& p)
      : lanes{p.lanes()}
      , messages{p.messages()}
  {
  }
  bool operator==(const Content&) const = default;
};

//! Submits an edit, and checks that undo and redo give both sides of it back,
//! also from the command as the crash recovery reads it
void edit(score::Document& doc, ProcessModel& p, Change c)
{
  REQUIRE(!c.empty());
  const Content before{p};
  CommandDispatcher<>{doc.context().commandStack}.submit<EditMessages>(p, std::move(c));
  const Content after{p};
  CHECK(!(before == after));
  doc.commandStack().undo();
  CHECK(before == Content{p});
  doc.commandStack().redo();
  CHECK(after == Content{p});
  score::test::replay_last_command(doc);
  CHECK(after == Content{p});
}

State::MessageList everyType()
{
  return {
      {address("dev:/float"), 0.25f},
      {address("dev:/int"), 12},
      {address("dev:/bool"), true},
      {address("dev:/string"), std::string{"a \"cue\"\nof two lines"}},
      {address("dev:/vec2"), ossia::vec2f{1.f, 2.f}},
      {address("dev:/vec3@[1]"), 0.5f},
      {address("dev:/vec4"), ossia::vec4f{1.f, 2.f, 3.f, 4.f}},
      {address("dev:/color@[color.rgb]"), ossia::vec3f{0.1f, 0.2f, 0.3f}},
      {address("dev:/bang"), ossia::impulse{}},
      {address("dev:/list"),
       std::vector<ossia::value>{1, 2.5f, std::string{"x"}, std::vector<ossia::value>{}}},
      {address("dev:/map"), ossia::value_map_type{{"k", 1}, {"l", std::string{"v"}}}}};
}

State::MessageList sorted(State::MessageList l)
{
  std::sort(l.begin(), l.end(), [](const auto& a, const auto& b) {
    return a.address.toString() < b.address.toString();
  });
  return l;
}
}

TEST_CASE("replaced messages keep the lanes of their addresses", "[messages][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    auto& p = messagesIn(*doc);
    edit(*doc, p, addMessages(p, {at(100, "dev:/a", 1.f), at(50, "dev:/b", 2.f),
                                  at(200, "dev:/c", 3.f)}));
    edit(*doc, p, addLane(p, address("dev:/empty"), Kind::Event));
    const auto lanes = p.lanes();
    edit(*doc, p, setMuted(p, std::vector<int32_t>{lanes[1].id, lanes[2].id}, true));
    const auto muted = p.lanes();

    // The same ones, in another order
    CHECK(replaceMessages(p, {at(200, "dev:/c", 3.f), at(50, "dev:/b", 2.f),
                              at(100, "dev:/a", 1.f)})
              .empty());

    edit(*doc, p, replaceMessages(p, {at(10, "dev:/d", 1.f), at(70, "dev:/b", 4.f),
                                      at(20, "dev:/c", 1.f)}));
    REQUIRE(p.lanes().size() == 4);
    CHECK(!p.lane(address("dev:/a")));
    CHECK(p.lanes()[0] == muted[1]);
    CHECK(p.lanes()[1] == muted[2]);
    CHECK(p.lanes()[2] == muted[3]);
    CHECK(p.lanes()[3].address == address("dev:/d"));
    CHECK(!p.lanes()[3].muted);
    CHECK(p.dates() == std::vector<TimeVal>{ms(10), ms(20), ms(70)});

    // What says its kind gives it to the lane
    auto event = at(70, "dev:/b", 4.f);
    event.kind = Kind::Event;
    edit(*doc, p, replaceMessages(p, {event}));
    REQUIRE(p.lanes().size() == 2);
    CHECK(p.lanes()[0].kind == Kind::Event);
    CHECK(p.lanes()[0].muted);
    edit(*doc, p, replaceMessages(p, {}));
    CHECK(p.lanes() == std::vector<Lane>{muted[3]});
  });
}

TEST_CASE("each edit of messages is one undo step", "[messages][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    auto& p = messagesIn(*doc);

    edit(*doc, p, addMessages(p, {at(100, "dev:/a", 1.f), at(50, "dev:/b", 2.f),
                                  at(100, "dev:/b", 3.f), at(20, "dev:/bang", ossia::impulse{})}));
    REQUIRE(p.lanes().size() == 3);
    REQUIRE(p.messages().size() == 4);
    CHECK(std::is_sorted(
        p.messages().begin(), p.messages().end(),
        [](const auto& a, const auto& b) { return a.date < b.date; }));
    CHECK(p.lane(address("dev:/a"))->kind == Kind::State);
    CHECK(p.lane(address("dev:/bang"))->kind == Kind::Event);
    CHECK(p.dates() == std::vector<TimeVal>{ms(20), ms(50), ms(100)});

    // A second value of an address at a date replaces the first
    edit(*doc, p, addMessages(p, {at(100, "dev:/a", 5.f)}));
    CHECK(p.messages().size() == 4);
    CHECK(p.stateAt(ms(100)).size() == 2);

    const auto a = p.lane(address("dev:/a"))->id;
    const auto b = p.lane(address("dev:/b"))->id;
    const auto bang = p.lane(address("dev:/bang"))->id;

    // Moved as far as the start allows, all by the same
    const std::vector<int64_t> all{0, 1, 2, 3};
    CHECK(boundedDelta(p, all, ms(-1000)) == ms(-20));
    edit(*doc, p, moveMessages(p, all, ms(10), false));
    CHECK(p.dates() == std::vector<TimeVal>{ms(30), ms(60), ms(110)});
    edit(*doc, p, moveMessages(p, std::vector<int64_t>{0, 1}, ms(200), true));
    CHECK(p.messages().size() == 6);
    // On another message of its address
    edit(*doc, p, moveMessages(p, std::vector<int64_t>{1}, ms(50), false));
    CHECK(p.messages().size() == 5);
    CHECK(p.stateAt(ms(110)).size() == 2);

    edit(*doc, p, setValue(p, std::vector<int64_t>{1, 2}, ossia::value{9.f}));
    CHECK(p.messages()[1].value == ossia::value{9.f});
    edit(*doc, p, setKind(p, std::vector<int32_t>{a, bang}, Kind::Event));
    CHECK(p.lane(a)->kind == Kind::Event);
    edit(*doc, p, setMuted(p, std::vector<int32_t>{b}, true));
    CHECK(p.lane(b)->muted);
    edit(*doc, p, setAddress(p, a, address("dev:/z")));
    CHECK(p.lane(a)->address == address("dev:/z"));
    CHECK(setAddress(p, a, address("dev:/b")).empty());
    edit(*doc, p, addLane(p, address("dev:/empty"), Kind::State));
    edit(*doc, p, removeMessages(p, std::vector<int64_t>{0, 2}));
    edit(*doc, p, removeLanes(p, std::vector<int32_t>{b}));
    CHECK(!p.lane(b));
    CHECK(ossia::none_of(p.messages(), [&](const auto& m) { return m.lane == b; }));

    while(doc->commandStack().canUndo())
      doc->commandStack().undo();
  });
}

TEST_CASE("an edit keeps only what it changes", "[messages][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    auto& p = messagesIn(*doc);
    DatedMessages many;
    for(int i = 0; i < 10000; i++)
      many.push_back(at(i, "dev:/a", float(i)));
    p.apply(addMessages(p, many));

    const auto moved = moveMessages(p, std::vector<int64_t>{5000}, ms(100.5), false);
    CHECK(moved.removed.size() == 1);
    CHECK(moved.added.size() == 1);
    CHECK(moved.lanesAdded.empty());
    const auto byteSize = [](const EditMessages& cmd) { return cmd.serialize().size(); };
    CHECK(byteSize(EditMessages{p, moved}) < 1000);
  });
}

TEST_CASE("thinning out keeps the last value and the events", "[messages]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    auto& p = messagesIn(*doc);
    DatedMessages many;
    for(int i = 0; i < 1000; i++)
    {
      many.push_back(at(i, "dev:/a", float(i)));
      many.push_back(at(i, "dev:/same", 1.f));
      many.push_back(at(i, "dev:/bang", ossia::impulse{}));
    }
    p.apply(addMessages(p, many));
    std::vector<int32_t> lanes;
    for(const auto& l : p.lanes())
      lanes.push_back(l.id);

    edit(*doc, p, thinOut(p, lanes, 10.));
    std::vector<int> counts(3);
    for(const auto& m : p.messages())
      counts[p.laneIndex(m.lane)]++;
    CHECK(counts == std::vector<int>{10, 1, 1000});
    CHECK(p.stateAt(ms(999)).front().value == ossia::value{999.f});
    CHECK(thinOut(p, lanes, 10.).empty());
  });
}

TEST_CASE("messages are saved as they are", "[messages][serialization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    auto& p = messagesIn(*doc);
    p.apply(addState(p, ms(10), everyType()));
    p.apply(addState(p, ms(500), everyType()));
    p.apply(setMuted(p, std::vector<int32_t>{2, 4}, true));
    p.apply(setKind(p, std::vector<int32_t>{1}, Kind::Event));
    const Content before{p};

    auto check = [&](score::Document* other) {
      REQUIRE(other);
      ProcessModel* q{};
      for(auto& proc : score::test::base_interval(*other).processes)
        if(auto* m = qobject_cast<ProcessModel*>(&proc))
          q = m;
      REQUIRE(q);
      CHECK(before == Content{*q});
      CHECK(q->laneIndex(p.lanes().back().id) == int(p.lanes().size()) - 1);
    };
    check(score::test::reload_via_json(app, *doc));
    check(score::test::reload_via_bytes(app, *doc));

    auto& copy = messagesIn(*doc);
    static_cast<Process::ProcessModel&>(copy).loadPreset(
        static_cast<Process::ProcessModel&>(p).savePreset());
    CHECK(before == Content{copy});

    // From another document: what is at the same place there is another object
    auto lanes = p.lanes();
    lanes[0].address.address.anchor = std::make_shared<const State::Anchor>(
        State::Anchor{score::IDocument::unsafe_path(p), {}});
    p.setContent(lanes, p.messages());
    static_cast<Process::ProcessModel&>(copy).loadPreset(
        static_cast<Process::ProcessModel&>(p).savePreset());
    CHECK(copy.lanes()[0].address == lanes[0].address);
    CHECK(!copy.lanes()[0].address.address.anchored());
  });
}

TEST_CASE("a State dropped in the process and dragged out is the same", "[messages][state]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    const auto& ctx = doc->context();
    auto& p = messagesIn(*doc);
    auto& scenar = score::test::base_scenario(*doc);

    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, ctx};
    auto [ts, ev, st] = m.createDot(scenar, {ms(1000), 0.3});
    auto [ts2, ev2, st2] = m.createDot(scenar, {ms(3000), 0.3});
    m.commit();
    const auto content = everyType();
    CommandDispatcher<>{ctx.commandStack}.submit<Scenario::Command::AddMessagesToState>(
        st, content);
    CommandDispatcher<>{ctx.commandStack}.submit<Scenario::Command::AddMessagesToState>(
        st2, State::MessageList{{address("dev:/float"), 0.75f}});
    const auto held = Process::flatten(st.messages().rootNode());
    REQUIRE(sorted(held) == sorted(content));

    // As the view of a State drags it
    score::SelectionDispatcher{ctx.selectionStack}.select(st);
    score::test::process_events();
    QMimeData drag;
    {
      JSONReader r;
      Scenario::copySelectedElementsToJson(r, scenar, ctx);
      drag.setData(score::mime::scenariodata(), r.toByteArray());
    }
    REQUIRE(canRead(drag));
    auto dropped = fromMimeData(drag);
    REQUIRE(dropped.size() == held.size());
    for(auto& d : dropped)
    {
      CHECK(d.date == TimeVal::zero());
      d.date = ms(250);
    }
    edit(*doc, p, addMessages(p, dropped));
    CHECK(p.dates() == std::vector<TimeVal>{ms(250)});
    CHECK(p.stateAt(ms(250)) == held);

    // Out of it, as a State in the scenario takes a drop
    std::vector<int64_t> all;
    for(int64_t i = 0; i < std::ssize(p.messages()); i++)
      all.push_back(i);
    QMimeData out;
    toMimeData(p, all, out);
    const auto list = Mime<State::MessageList>::Deserializer{out}.deserialize();
    CHECK(list == held);
    auto [ts3, ev3, st3] = [&] {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, ctx};
      auto r = m.createDot(scenar, {ms(4000), 0.3});
      m.addMessages(std::get<2>(r), list);
      m.commit();
      return r;
    }();
    CHECK(Process::flatten(st3.messages().rootNode()) == held);

    // Several states keep the time between them
    score::SelectionDispatcher{ctx.selectionStack}.select(Selection{&st, &st2});
    score::test::process_events();
    QMimeData two;
    {
      JSONReader r;
      Scenario::copySelectedElementsToJson(r, scenar, ctx);
      two.setData(score::mime::scenariodata(), r.toByteArray());
    }
    const auto both = fromMimeData(two);
    REQUIRE(both.size() == held.size() + 1);
    CHECK(both.front().date == TimeVal::zero());
    CHECK(both.back().date == ms(2000));
  });
}

TEST_CASE("copied messages keep their dates, addresses and kinds", "[messages][clipboard]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    auto& p = messagesIn(*doc);
    auto& q = messagesIn(*doc);
    p.apply(addMessages(
        p, {at(100, "dev:/a", 1.f), at(150, "dev:/b", 2.f), at(300, "dev:/a", 3.f)}));
    p.apply(setKind(p, std::vector<int32_t>{0}, Kind::Event));
    QMimeData mime;
    toMimeData(p, std::vector<int64_t>{0, 1, 2}, mime);
    CHECK(!mime.hasFormat(score::mime::messagelist()));
    auto pasted = fromMimeData(mime);
    for(auto& m : pasted)
      m.date = m.date + ms(1000);
    edit(*doc, q, addMessages(q, pasted));
    CHECK(q.dates() == std::vector<TimeVal>{ms(1000), ms(1050), ms(1200)});
    CHECK(q.lane(address("dev:/a"))->kind == Kind::Event);
    CHECK(q.lane(address("dev:/b"))->kind == Kind::State);
  });
}

TEST_CASE("messages pasted in another document leave their objects", "[messages][clipboard]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    auto& p = messagesIn(*doc);
    auto m = at(100, "score:/a", 1.f);
    m.message.address.address.anchor
        = std::make_shared<const State::Anchor>(State::Anchor{
            score::IDocument::unsafe_path(score::test::base_interval(*doc)), {}});
    p.apply(addMessages(p, {m}));
    REQUIRE(p.lanes()[0].address.address.anchored());
    QMimeData mime;
    toMimeData(p, std::vector<int64_t>{0}, mime);

    const auto here = fromMimeData(mime, doc->context());
    REQUIRE(here.size() == 1);
    CHECK(here[0].message.address.address.anchored());
    auto* other = score::test::new_document(app);
    const auto there = fromMimeData(mime, other->context());
    REQUIRE(there.size() == 1);
    CHECK(!there[0].message.address.address.anchored());
    CHECK(there[0].message.address == here[0].message.address);
  });
}

TEST_CASE("a muted address stays muted where it is pasted", "[messages][clipboard]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    auto& p = messagesIn(*doc);
    p.apply(addMessages(
        p, {at(100, "dev:/a", 1.f), at(150, "dev:/b", 2.f), at(200, "dev:/c", 3.f)}));
    p.apply(setMuted(p, std::vector<int32_t>{0, 1}, true));
    QMimeData mime;
    toMimeData(p, std::vector<int64_t>{0, 1, 2}, mime);

    auto& q = messagesIn(*doc);
    q.apply(addMessages(q, {at(0, "dev:/b", 0.f), at(0, "dev:/c", 0.f)}));
    q.apply(setMuted(q, std::array{q.lane(address("dev:/c"))->id}, true));
    const Content before{q};
    edit(*doc, q, addMessages(q, fromMimeData(mime)));
    CHECK(q.lane(address("dev:/a"))->muted);
    CHECK_FALSE(q.lane(address("dev:/b"))->muted);
    CHECK(q.lane(address("dev:/c"))->muted);
    doc->commandStack().undo();
    CHECK(before == Content{q});
    doc->commandStack().redo();
    CHECK(q.lane(address("dev:/a"))->muted);
  });
}

TEST_CASE("the first value of an empty address tells whether it holds", "[messages]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    auto& p = messagesIn(*doc);
    edit(*doc, p, addLane(p, address("dev:/x"), Kind::Event));
    for(auto a : {"dev:/go", "dev:/level", "dev:/chosen", "dev:/later"})
      edit(*doc, p, addLane(p, address(a), Kind::State, true));
    const auto id = [&](const char* a) { return p.lane(address(a))->id; };
    const auto kind = [&](const char* a) { return p.lane(address(a))->kind; };
    edit(*doc, p, setKind(p, std::array{id("dev:/chosen")}, Kind::State));

    // Saved before the first value
    auto* other = score::test::reload_via_json(app, *doc);
    REQUIRE(other);
    for(auto& proc : score::test::base_interval(*other).processes)
      if(auto* q = qobject_cast<ProcessModel*>(&proc))
        CHECK(q->lanes() == p.lanes());

    const Content before{p};
    edit(
        *doc, p,
        addMessages(
            p, {at(100, "dev:/level", 0.5f), at(100, "dev:/go", ossia::impulse{}),
                at(100, "dev:/chosen", ossia::impulse{}), at(100, "dev:/x", 1.f),
                at(200, "dev:/go", 1.f), at(100, "dev:/new", ossia::impulse{})}));
    const Content after{p};
    CHECK(kind("dev:/go") == Kind::Event);
    CHECK(kind("dev:/level") == Kind::State);
    CHECK(kind("dev:/chosen") == Kind::State);
    CHECK(kind("dev:/x") == Kind::Event);
    CHECK(kind("dev:/new") == Kind::Event);
    CHECK(p.lane(address("dev:/later"))->provisional);

    // It was decided once
    edit(*doc, p, addMessages(p, {at(300, "dev:/level", ossia::impulse{})}));
    CHECK(kind("dev:/level") == Kind::State);
    doc->commandStack().undo();
    CHECK(after == Content{p});
    doc->commandStack().undo();
    CHECK(before == Content{p});
    doc->commandStack().redo();
    CHECK(after == Content{p});
  });
}

TEST_CASE("an address goes to a value take file and back", "[messages][take]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    auto& p = messagesIn(*doc);
    DatedMessages values;
    double t = 0.;
    for(const auto& m : everyType())
      values.push_back({ms(t += 125.), State::Message{address("dev:/a"), m.value}, {}});
    p.apply(addMessages(p, values));

    const auto json = toValueTake(p, p.lanes().front().id, ms(5000));
    const auto back = fromValueTake(json, address("dev:/b"), ms(10));
    REQUIRE(back.size() == values.size());
    for(std::size_t i = 0; i < back.size(); i++)
    {
      INFO(i);
      CHECK(back[i].date == values[i].date + ms(10));
      CHECK(back[i].message.value == values[i].message.value);
      CHECK(back[i].message.address == address("dev:/b"));
    }
    CHECK(fromValueTake("{}", address("dev:/b"), {}).empty());
    CHECK(fromValueTake("not json", address("dev:/b"), {}).empty());
  });
}

namespace
{
using score::test::process_events;

struct Playback
{
  Execution::DocumentPlugin& plug;
  explicit Playback(score::Document& d)
      : plug{d.context().plugin<Execution::DocumentPlugin>()}
  {
    plug.reload(true, score::test::base_interval(d));
    score::test::run_exec(plug);
  }
  ~Playback()
  {
    plug.clear();
    process_events();
  }

  std::shared_ptr<Execution::ProcessComponent> component(const Process::ProcessModel& p)
  {
    auto& all = plug.baseScenario()->baseInterval().processes();
    auto it = all.find(p.id());
    REQUIRE(it != all.end());
    return it->second;
  }

  //! One tick of a process alone, in the box's time
  void tick(Execution::ProcessComponent& c, TimeVal from, TimeVal to)
  {
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    ossia::token_request t;
    t.prev_date = ossia::time_value{from.impl};
    t.date = ossia::time_value{to.impl};
    t.parent_duration = ossia::time_value{ms(100000).impl};
    c.OSSIAProcess().state(t);
    auto& ctx = plug.context();
    ctx.execGraph->state(*ctx.execState);
    ctx.execState->commit();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  }
};
}

TEST_CASE("the process sends to a control what a State sends it", "[messages][execution]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    const auto& ctx = doc->context();
    auto* proc = score::test::add_process(
        *doc, QStringLiteral("bf603921-5a48-4aa5-9bc1-48a762be6467"), {});
    REQUIRE(proc);
    CommandDispatcher<> disp{ctx.commandStack};
    disp.submit<Process::SetProcessScriptable>(*proc, true);
    process_events();
    auto& amount = score::test::control_named(*proc, QStringLiteral("Amount"));
    const State::AddressAccessor addr{LocalTree::scriptableAddress(amount)};
    auto& param = score::test::published(ctx, addr.address);

    auto& p = messagesIn(*doc);
    disp.submit<EditMessages>(
        p, addMessages(p, {{ms(100), {addr, 0.3f}, {}}, {ms(200), {addr, 0.6f}, {}}}));
    auto& state = score::test::some_state(*doc);
    disp.submit<Scenario::Command::AddMessagesToState>(
        state, State::MessageList{{addr, 0.3f}});

    Playback play{*doc};
    // Both go to the same place, by the same function
    const auto& exec = *play.plug.context().execState;
    const auto sent = Engine::score_to_ossia::state(state, exec);
    REQUIRE(sent.size() == 1);
    const auto* msg = sent.begin()->target<ossia::message>();
    REQUIRE(msg);
    const auto list = RecreateOnPlay::makeMessageList(p, play.plug.context());
    REQUIRE(list->targets().size() == 1);
    CHECK(list->targets()[0].destination == msg->dest);
    CHECK(list->size() == 2);

    auto c = play.component(p);
    c->OSSIAProcess().start();
    play.tick(*c, ms(0), ms(100));
    CHECK(param.value() != ossia::value{0.3f});
    play.tick(*c, ms(100), ms(110));
    CHECK(param.value() == ossia::value{0.3f});
    CHECK(amount.value() != ossia::value{0.3f});

    // The interface knows what was sent last
    const auto lane = p.lanes()[0].id;
    CHECK(score::test::wait_until(
        [&] { return p.lastSent() == ProcessModel::Sent{{lane, ms(100)}}; }, 3000));

    // Edits while playing
    disp.submit<EditMessages>(p, setValue(p, std::vector<int64_t>{1}, ossia::value{0.7f}));
    score::test::run_exec(play.plug);
    play.tick(*c, ms(110), ms(210));
    CHECK(param.value() == ossia::value{0.7f});
    CHECK(score::test::wait_until(
        [&] { return p.lastSent() == ProcessModel::Sent{{lane, ms(200)}}; }, 3000));
    disp.submit<EditMessages>(p, setMuted(p, std::vector<int32_t>{p.lanes()[0].id}, true));
    score::test::run_exec(play.plug);
    ossia::time_value back{ms(100).impl};
    c->OSSIAProcess().transport(back);
    play.tick(*c, ms(100), ms(110));
    CHECK(param.value() == ossia::value{0.7f});
    CHECK(p.lastSent() == ProcessModel::Sent{{lane, ms(200)}});

    // Unmuted, an address that holds its value has it again, once
    const std::vector<int32_t> id{lane};
    const auto step = [&](double from, double to) {
      score::test::run_exec(play.plug);
      play.tick(*c, ms(from), ms(to));
      return param.value();
    };
    param.push_value(0.1f);
    CHECK(step(110, 250) == ossia::value{0.1f});
    disp.submit<EditMessages>(p, setMuted(p, id, false));
    CHECK(step(250, 260) == ossia::value{0.7f});
    param.push_value(0.1f);
    CHECK(step(260, 270) == ossia::value{0.1f});
    disp.submit<EditMessages>(p, setMuted(p, id, true));
    CHECK(step(270, 280) == ossia::value{0.1f});
    doc->commandStack().undo();
    CHECK(step(280, 290) == ossia::value{0.7f});
    // Another edit does not send it
    param.push_value(0.1f);
    disp.submit<EditMessages>(p, addMessages(p, {{ms(900), {addr, 0.2f}, {}}}));
    CHECK(step(290, 300) == ossia::value{0.1f});
    // One that does not hold it only happens at its date
    disp.submit<EditMessages>(p, setKind(p, id, Kind::Event));
    disp.submit<EditMessages>(p, setMuted(p, id, true));
    CHECK(step(300, 310) == ossia::value{0.1f});
    disp.submit<EditMessages>(p, setMuted(p, id, false));
    CHECK(step(310, 320) == ossia::value{0.1f});
    c->OSSIAProcess().stop();
    c.reset();
    play.plug.clear();
    process_events();
    CHECK(p.lastSent().empty());
  });
}

TEST_CASE("the addresses of a process follow renames", "[messages][references]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    const auto& ctx = doc->context();
    CommandDispatcher<> disp{ctx.commandStack};
    auto* proc = score::test::add_process(
        *doc, QStringLiteral("bf603921-5a48-4aa5-9bc1-48a762be6467"), {});
    REQUIRE(proc);
    disp.submit<Process::RenameProcess>(*proc, QStringLiteral("fx"));
    auto& ctl = score::test::control_named(*proc, QStringLiteral("Amount"));
    disp.submit<Process::SetPortScriptable>(ctl, true);
    process_events();
    const auto name = LocalTree::scriptableAddress(ctl);
    REQUIRE(name.isSet());

    auto& p = messagesIn(*doc);
    process_events();
    disp.submit<EditMessages>(
        p, addMessages(
               p, {{ms(10), State::Message{State::AddressAccessor{name}, 0.5f}, {}}}));
    process_events();
    CHECK(p.lanes()[0].address.address.anchored());
    CHECK(ossia::contains(ctx.plugin<LocalTree::DocumentPlugin>().referrers(ctl), &p));

    const int steps = doc->commandStack().currentIndex();
    disp.submit<Process::RenameProcess>(*proc, QStringLiteral("reverb"));
    process_events();
    CHECK(p.lanes()[0].address.address.path == LocalTree::scriptableAddress(ctl).path);
    CHECK(p.lanes()[0].address.address.path.contains("reverb"));
    CHECK(doc->commandStack().currentIndex() == steps + 1);
    doc->commandStack().undo();
    process_events();
    CHECK(p.lanes()[0].address.address.path == name.path);
  });
}

TEST_CASE("the addresses of a process are pasted with what they name", "[messages][references]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    const auto& ctx = doc->context();
    auto* target = score::test::add_process(
        *doc, QStringLiteral("d2a67bd8-5d3f-404e-b6e9-e350cf2a833f"), {});
    REQUIRE(target);
    auto& p = messagesIn(*doc);
    p.apply(addMessages(p, {at(10, "score:/a/b", 1.f), at(10, "dev:/a", 1.f)}));

    auto& tree = ctx.plugin<LocalTree::DocumentPlugin>();
    process_events();
    tree.follow(p);
    CHECK(tree.targets(p).empty());

    // An address anchored to an object is found from it
    auto anchored = address("score:/a/b");
    anchored.address.anchor = std::make_shared<const State::Anchor>(
        State::Anchor{score::IDocument::path(*target).unsafePath(), {}});
    p.mapAddresses([&](const State::AddressAccessor& a)
                       -> std::optional<State::AddressAccessor> {
      if(a == address("score:/a/b"))
        return anchored;
      return std::nullopt;
    });
    CHECK(p.lanes()[0].address.address.anchor);
    CHECK(!p.lanes()[1].address.address.anchor);

    // Pasted with its target: to the copy of it
    auto moved = score::IDocument::path(*target).unsafePath().vec();
    moved.back() = ObjectIdentifier{moved.back().objectName(), 777};
    Scenario::CopiedPaths paths;
    paths.sameDocument = true;
    paths.moved.emplace_back(
        score::IDocument::path(*target).unsafePath(), ObjectPath{moved});
    Scenario::remapCopiedAnchors(p, paths);
    REQUIRE(p.lanes()[0].address.address.anchor);
    CHECK(p.lanes()[0].address.address.anchor->target == ObjectPath{moved});

    // What a referrer in the document is listed as
    std::vector<QString> seen;
    p.forEachAddress(
        [&](const State::AddressAccessor& a) { seen.push_back(a.toString()); });
    CHECK(seen == std::vector<QString>{"score:/a/b", "dev:/a"});
  });
}

TEST_CASE("messages that launch a renamed scene follow it", "[messages][scenes]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    using namespace Scenario::Command;
    auto* doc = score::test::new_document(app);
    auto& itv = score::test::base_interval(*doc);
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new AddScene{itv, QStringLiteral("Verse")});
    disp.submit(new AddScene{itv, QStringLiteral("Chorus")});
    score::test::process_events();
    const auto launch = LocalTree::scriptableAddress(itv).toString() + "/scene/launch";

    auto& p = messagesIn(*doc);
    p.apply(addMessages(
        p, {at(0, launch, std::string{"Verse"}), at(100, launch, std::string{"Chorus"}),
            at(100, "dev:/text", std::string{"Verse"}), at(200, launch, 1),
            at(300, launch, std::string{"Verse"}),
            at(400, launch, std::string{"Couplet"})}));
    const Content before{p};
    const auto id = [&](int i) { return itv.scenes()->scenes[i].id; };

    disp.submit(new RenameScene{itv, id(0), QStringLiteral("Couplet")});
    score::test::replay_last_command(*doc);
    auto expected = before;
    expected.messages[0].value = std::string{"Couplet"};
    expected.messages[4].value = std::string{"Couplet"};
    CHECK(Content{p} == expected);
    doc->commandStack().undo();
    CHECK(Content{p} == before);
    doc->commandStack().redo();
    CHECK(Content{p} == expected);

    // The name of the other one is taken: each message still launches its own
    disp.submit(new RenameScene{itv, id(0), QStringLiteral("Chorus")});
    const auto name = itv.sceneSettings()->nameOf(id(0));
    CHECK(name != QStringLiteral("Chorus"));
    CHECK(p.messages()[0].value == ossia::value{name.toStdString()});
    CHECK(p.messages()[1].value == expected.messages[1].value);
  });
}

TEST_CASE("the addresses of a process are found and replaced", "[messages][references]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    auto& p = messagesIn(*doc);
    CommandDispatcher<> stack{doc->context().commandStack};
    stack.submit<EditMessages>(
        p, addMessages(
               p, {at(100, "dev:/a/x", 1.f), at(50, "other:/b", 2.f), at(70, "dev:/a/y", 3.f)}));
    const Content before{p};

    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    std::vector<QObject*> all{&p};
    m.findAndReplace(all, address("dev:/a").address, address("new:/c").address);
    m.commit();

    std::vector<QString> names;
    for(const auto& l : p.lanes())
      names.push_back(l.address.toString());
    std::sort(names.begin(), names.end());
    CHECK(names == std::vector<QString>{"new:/c/x", "new:/c/y", "other:/b"});
    CHECK(p.messages() == before.messages);
    doc->commandStack().undo();
    CHECK(before == Content{p});
  });
}
