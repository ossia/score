// A Javascript process hosting other processes: the children are created and
// removed by commands, survive both save formats and presets, get execution
// components, and are ticked by the JS process.

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ExecutionTransaction.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Execution/ProcessHostExecution.hpp>
#include <Scenario/Process/ScenarioExecution.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Execution/DocumentPlugin.hpp>
#include <Execution/Settings/ExecutorModel.hpp>
#include <JS/Executor/CPUNode.hpp>
#include <JS/Executor/Component.hpp>
#include <JS/Commands/EditScript.hpp>
#include <JS/JSProcessModel.hpp>
#include <JS/Qml/EditContext.hpp>
#include <LocalTree/LocalTreeDocumentPlugin.hpp>

#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/osc_address.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QCoreApplication>
#include <QJSEngine>


#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/ComponentUtils.hpp>
#include <score/plugins/UuidKey.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/editor/expression/expression.hpp>
#include <ossia/editor/scenario/scenario.hpp>
#include <ossia/editor/scenario/time_event.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/scenario/time_sync.hpp>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

namespace
{
const QString jsUuid = QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0");
const QString scenarioUuid = QStringLiteral("de035912-5b03-49a8-bc4d-b2cba68e21d9");
const QString nodalUuid = QStringLiteral("f5678806-c431-45c5-ae3a-fae5183380fb");

JS::ProcessModel* findJs(score::Document& doc)
{
  for(auto& p : score::test::base_interval(doc).processes)
    if(auto js = qobject_cast<JS::ProcessModel*>(&p))
      return js;
  return nullptr;
}

void setScript(JS::ProcessModel& js, const char* qml)
{
  REQUIRE(js.setProgram(JS::QmlSource{qml, {}}).valid);
  js.programChanged();
  js.inletsChanged();
  js.outletsChanged();
}

//! A script that starts and stops what its process hosts by itself.
const char* drivingScript = R"_(import Score
Script {
  autoStartChildren: false
  tick: function(token, state) { }
})_";

//! A JS process in the root interval, hosting a Scenario whose first box
//! starts with it.
struct Hosted
{
  JS::ProcessModel* js{};
  Scenario::ProcessModel* scenario{};
  Scenario::IntervalModel* box{};
};

Hosted makeHosted(score::Document& doc)
{
  Hosted h;
  h.js = qobject_cast<JS::ProcessModel*>(score::test::add_process(doc, jsUuid, {}));
  REQUIRE(h.js);

  const auto& dctx = doc.context();
  CommandDispatcher<> disp{dctx.commandStack};
  auto add = new Scenario::Command::AddChildProcess{
      *h.js, UuidKey<Process::ProcessModel>::fromString(scenarioUuid), {}, QPointF{}};
  disp.submit(add);
  h.scenario = qobject_cast<Scenario::ProcessModel*>(&h.js->children.at(add->processId()));
  REQUIRE(h.scenario);

  Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, dctx};
  const auto& start = *h.scenario->startEvent().states().begin();
  h.box = &m.createIntervalAfter(
      *h.scenario, start, Scenario::Point{TimeVal::fromMsecs(2000), 0.3});
  m.commit();
  return h;
}
}

TEST_CASE("A JS process hosts processes", "[integration][js][host]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto h = makeHosted(*doc);
    auto& stack = doc->commandStack();

    CHECK(h.js->asHost() != nullptr);
    CHECK(Process::asHost(h.js) == h.js->asHost());
    CHECK(h.scenario->parent() == h.js);
    CHECK(Scenario::closestParentInterval(h.scenario) == &score::test::base_interval(*doc));

    // The box's interval was made through the hosted scenario's path.
    CHECK(Scenario::closestParentInterval(h.box->parent()) == &score::test::base_interval(*doc));

    // Undo the box, then the child; redo both.
    stack.undo();
    stack.undo();
    CHECK(h.js->children.empty());
    stack.redo();
    stack.redo();
    REQUIRE(h.js->children.size() == 1);
    auto scen = qobject_cast<Scenario::ProcessModel*>(&*h.js->children.begin());
    REQUIRE(scen);
    CHECK(scen->intervals.size() == 1);

    // Removing a child goes through the host too.
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Scenario::Command::RemoveChildProcess{*h.js, *scen});
    CHECK(h.js->children.empty());
    stack.undo();
    REQUIRE(h.js->children.size() == 1);
    CHECK(qobject_cast<Scenario::ProcessModel*>(&*h.js->children.begin())->intervals.size() == 1);
  });
}

TEST_CASE("Hosted processes survive saving", "[integration][js][host]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    makeHosted(*doc);

    for(auto reload : {&score::test::reload_via_json, &score::test::reload_via_bytes})
    {
      auto copy = reload(ctx, *doc, QStringLiteral("host-roundtrip"));
      REQUIRE(copy);
      auto js = findJs(*copy);
      REQUIRE(js);
      REQUIRE(js->children.size() == 1);
      auto scen = qobject_cast<Scenario::ProcessModel*>(&*js->children.begin());
      REQUIRE(scen);
      CHECK(scen->parent() == js);
      CHECK(scen->intervals.size() == 1);
    }
  });
}

TEST_CASE("A JS preset carries its hosted processes", "[integration][js][host]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto h = makeHosted(*doc);
    const auto preset = static_cast<Process::ProcessModel*>(h.js)->savePreset();

    // A second JS process with nothing hosted takes the preset.
    auto other = qobject_cast<JS::ProcessModel*>(score::test::add_process(*doc, jsUuid, {}));
    REQUIRE(other);
    REQUIRE(other->children.empty());
    static_cast<Process::ProcessModel*>(other)->loadPreset(preset);
    REQUIRE(other->children.size() == 1);
    auto scen = qobject_cast<Scenario::ProcessModel*>(&*other->children.begin());
    REQUIRE(scen);
    CHECK(scen->parent() == other);
    CHECK(scen->intervals.size() == 1);
  });
}

TEST_CASE("Hosted processes run with their JS process", "[integration][js][host][execution]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto h = makeHosted(*doc);
    auto& root = score::test::base_interval(*doc);
    setScript(*h.js, drivingScript);

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, root);
    score::test::run_exec(plug);

    auto jsComp = score::findComponent<JS::Executor::Component>(h.js->components());
    REQUIRE(jsComp);
    auto scenComp
        = score::findComponent<Execution::ScenarioComponent>(h.scenario->components());
    REQUIRE(scenComp);

    auto& host = static_cast<ossia::hosting_node_process&>(jsComp->OSSIAProcess());
    CHECK(host.children.processes.contains(scenComp->OSSIAProcessPtr()));
    CHECK(host.children.nodes.contains(scenComp->node));

    // This script starts what it hosts itself: the hosted scenario does not
    // run with the JS process until then; then it is ticked in its own time,
    // and its first box starts.
    auto itvComp = score::findComponent<Execution::IntervalComponent>(h.box->components());
    REQUIRE(itvComp);
    auto& scen = *scenComp->OSSIAProcessPtr();
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    host.start();
    ossia::token_request tk{};
    tk.prev_date = ossia::time_value{0};
    tk.date = ossia::time_value{1000};
    tk.parent_duration = ossia::time_value{100000000};
    tk.speed = 1.;
    host.state(tk);
    CHECK_FALSE(itvComp->OSSIAInterval()->running());
    CHECK_FALSE(host.children.child_running(scen));

    CHECK(host.children.start_child(scen));
    CHECK(host.children.child_running(scen));
    tk.prev_date = ossia::time_value{1000};
    tk.date = ossia::time_value{2000};
    host.state(tk);
    CHECK(itvComp->OSSIAInterval()->running());
    CHECK(host.children.child_date(scen) == ossia::time_value{1000});

    // The GUI shows the child where it is in its own time.
    auto showDates = [&] {
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
      jsComp->hostedProcesses().showDates();
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    };
    showDates();
    REQUIRE(h.js->asHost()->childDate(*h.scenario));
    CHECK(*h.js->asHost()->childDate(*h.scenario) == plug.context().reverseTime(ossia::time_value{1000}));

    // Stopped by the script: from the next tick on.
    CHECK(host.children.stop_child(scen));
    CHECK_FALSE(host.children.child_running(scen));
    tk.prev_date = ossia::time_value{2000};
    tk.date = ossia::time_value{3000};
    host.state(tk);
    CHECK_FALSE(itvComp->OSSIAInterval()->running());
    showDates();
    CHECK_FALSE(h.js->asHost()->childDate(*h.scenario));
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);

    // A child added while playing joins the running host.
    CommandDispatcher<> disp{doc->context().commandStack};
    auto add = new Scenario::Command::AddChildProcess{
        *h.js, UuidKey<Process::ProcessModel>::fromString(scenarioUuid), {}, QPointF{}};
    disp.submit(add);
    auto& second = h.js->children.at(add->processId());
    score::test::run_exec(plug);
    auto secondComp = score::findComponent<Execution::ScenarioComponent>(second.components());
    REQUIRE(secondComp);
    CHECK(host.children.processes.contains(secondComp->OSSIAProcessPtr()));

    // And leaves it when removed.
    auto secondProc = secondComp->OSSIAProcessPtr();
    disp.submit(new Scenario::Command::RemoveChildProcess{*h.js, second});
    score::test::run_exec(plug);
    CHECK(!host.children.processes.contains(secondProc));

    plug.clear();
  });
}

TEST_CASE("Hosted processes keep their own time when their host loops", "[integration][js][host][execution]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto h = makeHosted(*doc);
    auto& root = score::test::base_interval(*doc);
    setScript(*h.js, drivingScript);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, root);
    score::test::run_exec(plug);

    auto jsComp = score::findComponent<JS::Executor::Component>(h.js->components());
    REQUIRE(jsComp);
    auto scenComp
        = score::findComponent<Execution::ScenarioComponent>(h.scenario->components());
    REQUIRE(scenComp);
    auto& host = static_cast<ossia::hosting_node_process&>(jsComp->OSSIAProcess());
    auto& scen = *scenComp->OSSIAProcessPtr();

    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    host.set_loops(true);
    host.set_loop_duration(ossia::time_value{1500});
    host.start();
    ossia::token_request tk{};
    tk.prev_date = ossia::time_value{0};
    tk.date = ossia::time_value{1000};
    tk.parent_duration = ossia::time_value{100000000};
    tk.speed = 1.;
    host.state(tk);
    CHECK(host.children.start_child(scen));

    // The host wraps at 1500; the child, started at 1000, goes on to 1000.
    tk.prev_date = ossia::time_value{1000};
    tk.date = ossia::time_value{2000};
    host.state(tk);
    CHECK(host.children.child_running(scen));
    CHECK(host.children.child_date(scen) == ossia::time_value{1000});

    // Stopped and started again in one tick: it restarts from its beginning.
    CHECK(host.children.stop_child(scen));
    CHECK(host.children.start_child(scen));
    CHECK(host.children.child_running(scen));
    tk.prev_date = ossia::time_value{500};
    tk.date = ossia::time_value{800};
    host.state(tk);
    CHECK(host.children.child_running(scen));
    CHECK(host.children.child_date(scen) == ossia::time_value{300});
    host.stop();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    plug.clear();
  });
}

TEST_CASE("Scripts create, list and remove hosted processes", "[integration][js][host]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto js = qobject_cast<JS::ProcessModel*>(score::test::add_process(*doc, jsUuid, {}));
    REQUIRE(js);

    QJSEngine engine;
    auto api = new JS::EditJsContext;
    engine.globalObject().setProperty("Score", engine.newQObject(api));
    engine.globalObject().setProperty("host", engine.newQObject(js));

    auto eval = [&](const QString& code) {
      auto v = engine.evaluate(code);
      INFO(code.toStdString() << " -> " << v.toString().toStdString());
      REQUIRE(!v.isError());
      return v;
    };

    CHECK(eval("Score.processes(host)").toInt() == 0);
    eval("var s = Score.createProcess(host, 'Scenario', ''); "
         "var n = Score.createProcess(host, 'Nodal', '');");
    REQUIRE(js->children.size() == 2);
    CHECK(eval("Score.processes(host)").toInt() == 2);
    CHECK(eval("Score.process(host, 0) === s").toBool());
    // Beside each other, whatever the width of the first one
    {
      auto s = qobject_cast<Process::ProcessModel*>(eval("s").toQObject());
      auto n = qobject_cast<Process::ProcessModel*>(eval("n").toQObject());
      REQUIRE(s);
      REQUIRE(n);
      CHECK(n->position().x() >= s->position().x() + 277.);
      n->setSize({500., 100.});
      auto w = qobject_cast<Process::ProcessModel*>(
          eval("Score.createProcess(host, 'Scenario', '')").toQObject());
      REQUIRE(w);
      CHECK(w->position().x() > n->position().x() + 500.);
      doc->commandStack().undo();
    }
    CHECK(eval("Score.handle(host).processes.length").toInt() == 2);

    // A process inside a hosted Nodal: hosts nest.
    eval("var inner = Score.createProcess(n, 'Javascript', '')");
    auto nodal = qobject_cast<Process::ProcessModel*>(eval("n").toQObject());
    REQUIRE(nodal);
    REQUIRE(nodal->asHost());
    CHECK(nodal->asHost()->childProcesses().size() == 1);

    eval("Score.remove(s)");
    CHECK(js->children.size() == 1);
    doc->commandStack().undo();
    CHECK(js->children.size() == 2);

    delete api;
  });
}

TEST_CASE("Hosted processes are published in score:/", "[integration][js][host]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto h = makeHosted(*doc);
    QApplication::processEvents();

    auto& dev = doc->context().plugin<LocalTree::DocumentPlugin>().device();
    std::vector<std::string> addresses;
    for(auto n : ossia::net::list_all_children(&dev.get_root_node()))
      addresses.push_back(ossia::net::osc_parameter_string(*n));

    const auto expected = "/processes/" + h.js->metadata().getName().toStdString()
                          + "/processes/" + h.scenario->metadata().getName().toStdString()
                          + "/intervals/" + h.box->metadata().getName().toStdString();
    INFO("looking for " << expected);
    CHECK(ossia::any_of(addresses, [&](const std::string& a) {
      return a.find(expected) != std::string::npos;
    }));

    // Removed with its host's child.
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Scenario::Command::RemoveChildProcess{*h.js, *h.scenario});
    addresses.clear();
    for(auto n : ossia::net::list_all_children(&dev.get_root_node()))
      addresses.push_back(ossia::net::osc_parameter_string(*n));
    CHECK(!ossia::any_of(addresses, [&](const std::string& a) {
      return a.find(expected) != std::string::npos;
    }));
  });
}

namespace
{
const QString passThrough = QStringLiteral(R"QML(import Score
Script {
  ValueInlet { objectName: "in" }
  ValueOutlet { objectName: "out" }
}
)QML");

Process::ProcessModel* childById(QObject& parent, const Id<Process::ProcessModel>& id)
{
  for(auto c : parent.findChildren<Process::ProcessModel*>(QString{}, Qt::FindDirectChildrenOnly))
    if(c->id() == id)
      return c;
  return nullptr;
}

//! The process at the other end of the first cable of @p port.
const Process::ProcessModel* peer(
    const Process::Port& port, bool sink, const score::DocumentContext& ctx)
{
  if(port.cables().empty())
    return nullptr;
  auto& cbl = port.cables().front().find(ctx);
  QObject* other = sink ? static_cast<QObject*>(&cbl.sink().find(ctx))
                        : static_cast<QObject*>(&cbl.source().find(ctx));
  return qobject_cast<const Process::ProcessModel*>(other->parent());
}
}

TEST_CASE("Processes move into and out of hosts with their cables", "[integration][js][host]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto h = makeHosted(*doc);
    auto& dctx = doc->context();
    auto& itv = score::test::base_interval(*doc);
    auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    const auto js = UuidKey<Process::ProcessModel>::fromString(jsUuid);
    CommandDispatcher<> disp{dctx.commandStack};

    auto addChild = [&](QPointF pos) {
      auto cmd = new Scenario::Command::AddChildProcess{*h.js, js, passThrough, pos};
      disp.submit(cmd);
      return &h.js->children.at(cmd->processId());
    };
    auto cable = [&](const Process::ProcessModel& a, const Process::ProcessModel& b) {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, dctx};
      m.createCable(
          model, *a.outlets().front(), *b.inlets().front(),
          Process::CableType::ImmediateGlutton);
      m.commit();
    };

    // In the interval: D feeds C.
    auto c = score::test::add_process(*doc, jsUuid, passThrough);
    auto d = score::test::add_process(*doc, jsUuid, passThrough);
    REQUIRE(c);
    REQUIRE(d);
    REQUIRE(c->inlets().size() == 1);
    REQUIRE(c->outlets().size() >= 1);
    cable(*d, *c);
    const auto cables = model.cables.size();
    const auto cId = c->id();
    // Its own duration and place, unlike the host's.
    c->setDuration(TimeVal::fromMsecs(1234));
    c->setPosition({7, 8});
    const auto cSize = c->size();
    const bool visible = itv.smallViewVisible();

    // Into the host: C keeps the cable from D, now crossing into the host.
    CHECK(Scenario::Command::ReparentProcess::canMove(*c, *h.js));
    CHECK_FALSE(Scenario::Command::ReparentProcess::canMove(*h.js, *h.js));
    CHECK_FALSE(Scenario::Command::ReparentProcess::canMove(*h.js, *h.scenario));
    auto into = new Scenario::Command::ReparentProcess{*c, *h.js, QPointF{40, 50}};
    const auto newId = into->newProcessId();
    disp.submit(into);
    auto moved = childById(*h.js, newId);
    REQUIRE(moved);
    CHECK(itv.processes.find(cId) == itv.processes.end());
    CHECK(moved->position() == QPointF{40, 50});
    CHECK(model.cables.size() == cables);
    CHECK(peer(*moved->inlets().front(), false, dctx) == d);

    CHECK(moved->duration() == h.js->duration());

    // Undone: back in its interval, with its id, its slot and its cable.
    doc->commandStack().undo();
    REQUIRE(itv.processes.find(cId) != itv.processes.end());
    auto& back = itv.processes.at(cId);
    CHECK(back.duration() == TimeVal::fromMsecs(1234));
    CHECK(back.position() == QPointF{7, 8});
    CHECK(back.size() == cSize);
    CHECK(itv.smallViewVisible() == visible);
    CHECK(childById(*h.js, newId) == nullptr);
    CHECK(peer(*back.inlets().front(), false, dctx) == d);
    CHECK(ossia::any_of(itv.smallView(), [&](const Scenario::Slot& s) {
      return ossia::contains(s.processes, cId);
    }));
    doc->commandStack().redo();
    moved = childById(*h.js, newId);
    REQUIRE(moved);

    // A host moves with what it holds: undone, its children have their own
    // durations again, not the ones its moves gave them.
    {
      auto host = addChild({500, 0});
      auto inner = new Scenario::Command::AddChildProcess{
          *static_cast<JS::ProcessModel*>(host), js, passThrough, QPointF{}};
      disp.submit(inner);
      auto& grandchild = static_cast<JS::ProcessModel*>(host)->children.at(inner->processId());
      host->setDuration(TimeVal::fromMsecs(10000));
      grandchild.setDuration(TimeVal::fromMsecs(2000));
      itv.duration.setDefaultDuration(TimeVal::fromMsecs(20000));
      auto out = new Scenario::Command::ReparentProcess{*host, itv, std::nullopt};
      const auto outId = out->newProcessId();
      disp.submit(out);
      auto& there = itv.processes.at(outId);
      CHECK(there.duration() == TimeVal::fromMsecs(20000));
      doc->commandStack().undo();
      auto back = childById(*h.js, host->id());
      REQUIRE(back);
      CHECK(back->duration() == TimeVal::fromMsecs(10000));
      auto& backInner = static_cast<JS::ProcessModel*>(back)->children.at(inner->processId());
      CHECK(backInner.duration() == TimeVal::fromMsecs(2000));
    }

    // And out again, into the interval, with a slot.
    disp.submit(new Scenario::Command::ReparentProcess{*moved, itv, {}});
    CHECK(childById(*h.js, newId) == nullptr);
    CHECK(itv.processes.size() >= 3);

    // Inserted in a cable between two children: it moves into the host, in
    // between.
    auto a = addChild({0, 0});
    auto b = addChild({300, 0});
    cable(*a, *b);
    auto e = score::test::add_process(*doc, jsUuid, passThrough);
    REQUIRE(e);
    const auto& ab = a->outlets().front()->cables().front().find(dctx);
    auto pres = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(pres);
    Scenario::moveProcessInCable(pres->context(), model, *e, ab);
    Process::ProcessModel* inserted{};
    for(auto& child : h.js->children)
      if(&child != a && &child != b && qobject_cast<JS::ProcessModel*>(&child))
        inserted = &child;
    REQUIRE(inserted);
    CHECK(peer(*a->outlets().front(), true, dctx) == inserted);
    CHECK(peer(*inserted->outlets().front(), true, dctx) == b);
    // One undo puts everything back.
    doc->commandStack().undo();
    CHECK(peer(*a->outlets().front(), true, dctx) == b);
  });
}

namespace
{
//! @p script: null for the script a new process comes with.
void checkHostedPlay(const char* script, bool plays)
{
  score::test::run_in_gui_app([=](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto h = makeHosted(*doc);
    auto& root = score::test::base_interval(*doc);
    if(script)
      setScript(*h.js, script);

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, root);
    score::test::run_exec(plug);

    auto jsComp = score::findComponent<JS::Executor::Component>(h.js->components());
    REQUIRE(jsComp);
    auto scenComp
        = score::findComponent<Execution::ScenarioComponent>(h.scenario->components());
    REQUIRE(scenComp);
    auto boxComp = score::findComponent<Execution::IntervalComponent>(h.box->components());
    REQUIRE(boxComp);
    auto& host = static_cast<ossia::hosting_node_process&>(jsComp->OSSIAProcess());
    auto& scen = *scenComp->OSSIAProcessPtr();
    CHECK(host.children.auto_start == plays);

    // The process plays: so does what it hosts, and it shows.
    h.js->setExecuting(true);
    h.js->startExecution();
    CHECK(h.scenario->executing() == plays);

    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    host.start();
    ossia::token_request tk{};
    tk.prev_date = ossia::time_value{0};
    tk.date = ossia::time_value{1000};
    tk.parent_duration = ossia::time_value{100000000};
    tk.speed = 1.;
    host.state(tk);
    CHECK(host.children.child_running(scen) == plays);
    CHECK(boxComp->OSSIAInterval()->running() == plays);

    // Either way a script stops and starts each of them.
    CHECK(host.children.stop_child(scen));
    tk.prev_date = ossia::time_value{1000};
    tk.date = ossia::time_value{2000};
    host.state(tk);
    CHECK_FALSE(host.children.child_running(scen));
    CHECK_FALSE(boxComp->OSSIAInterval()->running());
    CHECK(host.children.start_child(scen));
    tk.prev_date = ossia::time_value{2000};
    tk.date = ossia::time_value{3000};
    host.state(tk);
    CHECK(host.children.child_running(scen));
    CHECK(boxComp->OSSIAInterval()->running());
    // Started by the script, in its own time.
    CHECK(host.children.child_date(scen) == ossia::time_value{1000});

    host.stop();
    CHECK_FALSE(host.children.child_running(scen));
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    plug.clear();
  });
}
}

TEST_CASE("What a new JS process hosts plays with it", "[integration][js][host][execution]")
{
  checkHostedPlay(nullptr, true);
}

TEST_CASE("What a JS process hosts plays with it when its script says nothing of it", "[integration][js][host][execution]")
{
  checkHostedPlay("import Score\nScript { }", true);
}

TEST_CASE("What a JS process hosts waits for a script that says it drives its children", "[integration][js][host][execution]")
{
  checkHostedPlay(drivingScript, false);
}

TEST_CASE("What a JS process hosts plays with it when its script does not load", "[integration][js][host][execution]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto h = makeHosted(*doc);
    auto& root = score::test::base_interval(*doc);

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, root);
    score::test::run_exec(plug);

    auto jsComp = score::findComponent<JS::Executor::Component>(h.js->components());
    REQUIRE(jsComp);
    auto node = std::dynamic_pointer_cast<JS::js_node>(jsComp->node);
    REQUIRE(node);
    auto scenComp
        = score::findComponent<Execution::ScenarioComponent>(h.scenario->components());
    REQUIRE(scenComp);
    auto& host = static_cast<ossia::hosting_node_process&>(jsComp->OSSIAProcess());
    auto& scen = *scenComp->OSSIAProcessPtr();

    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    // A script that drives its children, then one the engine refuses.
    node->setScript({}, QString::fromUtf8(drivingScript));
    REQUIRE(node->m_object);
    CHECK_FALSE(host.children.auto_start);
    node->setScript({}, QStringLiteral("import Score\nScript { ((( }"));
    REQUIRE_FALSE(node->m_object);
    CHECK(host.children.auto_start);

    host.start();
    ossia::token_request tk{};
    tk.prev_date = ossia::time_value{0};
    tk.date = ossia::time_value{1000};
    tk.parent_duration = ossia::time_value{100000000};
    tk.speed = 1.;
    host.state(tk);
    CHECK(host.children.child_running(scen));
    host.stop();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    plug.clear();
  });
}

TEST_CASE("The script a new JS process comes with runs without error", "[integration][js][execution]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto h = makeHosted(*doc);
    auto& root = score::test::base_interval(*doc);
    // The same text under a name of its own: scripts are compiled from a
    // cache shared with the other tests, which all have this one.
    const QByteArray text = h.js->qmlData() + QByteArray{"\n// on its own\n"};
    REQUIRE(text.contains("Value In"));
    setScript(*h.js, text.constData());
    QCoreApplication::processEvents();

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, root);
    score::test::run_exec(plug);
    auto jsComp = score::findComponent<JS::Executor::Component>(h.js->components());
    REQUIRE(jsComp);
    auto node = std::dynamic_pointer_cast<JS::js_node>(jsComp->node);
    REQUIRE(node);
    REQUIRE(node->m_object);
    REQUIRE(node->m_valInlets.size() == 1);
    REQUIRE(node->m_ctrlInlets.size() == 1);

    // "Value In" receives a value: "Value Out" gets it scaled by the control.
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    node->m_valInlets[0].second->target<ossia::value_port>()->write_value(2., 0);
    node->m_ctrlInlets[0].second->target<ossia::value_port>()->write_value(10., 0);
    ossia::token_request tk{};
    tk.prev_date = ossia::time_value{0};
    tk.date = ossia::time_value{1000};
    tk.parent_duration = ossia::time_value{100000000};
    tk.speed = 1.;
    node->run(tk, ossia::exec_state_facade{plug.context().execState.get()});
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    auto port = node->root_outputs()[0]->target<ossia::value_port>();
    REQUIRE(port);
    REQUIRE_FALSE(port->get_data().empty());
    CHECK(ossia::convert<float>(port->get_data().back().value) == 20.f);

    plug.clear();
  });
}

namespace
{
struct counting_process final : ossia::time_process
{
  int starts{};
  ossia::time_value transported{-1};
  void start() override { starts++; }
  void state(const ossia::token_request&) override { }
  void offset_impl(ossia::time_value) override { }
  void transport_impl(ossia::time_value t) override { transported = t; }
};
}

TEST_CASE("Playing an interval starts the hosts above its scenario that do not play", "[integration][js][host][execution]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& root = score::test::base_interval(*doc);
    const auto& dctx = doc->context();
    CommandDispatcher<> disp{dctx.commandStack};

    // A Javascript process that drives its children hosts a Nodal process,
    // which hosts a Scenario with a box.
    auto js = qobject_cast<JS::ProcessModel*>(score::test::add_process(*doc, jsUuid, {}));
    REQUIRE(js);
    setScript(*js, drivingScript);
    auto addNodal = new Scenario::Command::AddChildProcess{
        *js, UuidKey<Process::ProcessModel>::fromString(nodalUuid), {}, QPointF{}};
    disp.submit(addNodal);
    auto& nodal = js->children.at(addNodal->processId());
    REQUIRE(Process::asHost(&nodal));
    auto addScenario = new Scenario::Command::AddChildProcess{
        nodal, UuidKey<Process::ProcessModel>::fromString(scenarioUuid), {}, QPointF{}};
    disp.submit(addScenario);
    auto scenario = qobject_cast<Scenario::ProcessModel*>(
        &Process::asHost(&nodal)->childProcesses().at(addScenario->processId()));
    REQUIRE(scenario);
    Scenario::IntervalModel* box{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, dctx};
      auto& from = m.createState(*scenario, scenario->startEvent().id(), 0.6);
      box = &m.createIntervalAfter(
          *scenario, from.id(), Scenario::Point{TimeVal::fromMsecs(2000), 0.6});
      m.commit();
    }

    auto& plug = dctx.plugin<Execution::DocumentPlugin>();
    plug.reload(true, root);
    score::test::run_exec(plug);

    auto jsComp = score::findComponent<JS::Executor::Component>(js->components());
    REQUIRE(jsComp);
    auto nodalComp = score::findComponent<Execution::ProcessComponent>(nodal.components());
    REQUIRE(nodalComp);
    auto scenComp
        = score::findComponent<Execution::ScenarioComponent>(scenario->components());
    REQUIRE(scenComp);
    auto boxComp = score::findComponent<Execution::IntervalComponent>(box->components());
    REQUIRE(boxComp);
    auto& host = static_cast<ossia::hosting_node_process&>(jsComp->OSSIAProcess());
    auto& nodalProc = *nodalComp->OSSIAProcessPtr();
    auto& boxItv = *boxComp->OSSIAInterval();
    auto& scen = static_cast<ossia::scenario&>(*scenComp->OSSIAProcessPtr());

    // Asked in a document that plays, but not yet where the outermost host
    // is: nothing is kept for when it gets there.
    auto& played = plug.context().execState->samples_since_start;
    played = 512;
    scenComp->playInterval(*box, TimeVal::zero());
    scenComp->launchInterval(*box, {});
    scenComp->playIntervalFrom(*box, TimeVal::fromMsecs(500));
    score::test::run_exec(plug);
    CHECK_FALSE(host.children.child_start_pending(nodalProc));
    CHECK_FALSE(scen.start_pending(boxItv));

    // In one that is starting, it waits for the host.
    played = 0;
    scenComp->playInterval(*box, TimeVal::zero());
    score::test::run_exec(plug);
    CHECK(host.children.child_start_pending(nodalProc));
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    host.stop();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    scen.cancel_requests();

    ossia::token_request tk{};
    tk.parent_duration = ossia::time_value{100000000};
    tk.speed = 1.;
    const auto tick = [&] {
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      tk.prev_date = tk.date;
      tk.date += ossia::time_value{1000};
      host.state(tk);
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    };
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    host.start();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    tick();
    REQUIRE_FALSE(host.children.child_running(nodalProc));
    REQUIRE_FALSE(boxComp->OSSIAInterval()->running());

    // As the play button of the box does while the score plays.
    scenComp->playInterval(*box, TimeVal::zero());
    score::test::run_exec(plug);
    tick();
    CHECK(host.children.child_running(nodalProc));
    tick();
    tick();
    CHECK(boxComp->OSSIAInterval()->running());

    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    host.stop();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    plug.clear();
  });
}

TEST_CASE("A child joining a host that plays with its children starts where the host is", "[unit][host]")
{
  ossia::child_processes children;
  children.auto_start = true;
  children.start();
  ossia::token_request tk{};
  tk.prev_date = ossia::time_value{0};
  tk.date = ossia::time_value{1000};
  children.state(tk);
  children.mute(true);

  auto p = std::make_shared<counting_process>();
  auto raw = p.get();
  std::shared_ptr<ossia::graph_node> n = std::make_shared<ossia::nodes::forward_node>();
  auto node = n.get();
  children.add_process(std::move(p), std::move(n));
  CHECK(raw->starts == 1);
  CHECK(raw->transported == ossia::time_value{1000});
  CHECK(node->muted());
}

TEST_CASE("A child started while its host does not play starts when the host does, unless the host stops first", "[unit][host]")
{
  ossia::token_request tk{};
  tk.prev_date = ossia::time_value{0};
  tk.date = ossia::time_value{1000};
  {
    ossia::child_processes children;
    children.auto_start = false;
    auto p = std::make_shared<counting_process>();
    auto raw = p.get();
    children.add_process(std::move(p), std::make_shared<ossia::nodes::forward_node>());
    REQUIRE(children.start_child(*raw));
    CHECK(raw->starts == 0);
    children.start();
    children.state(tk);
    CHECK(raw->starts == 1);
    CHECK(children.child_running(*raw));
  }
  {
    ossia::child_processes children;
    children.auto_start = false;
    auto p = std::make_shared<counting_process>();
    auto raw = p.get();
    children.add_process(std::move(p), std::make_shared<ossia::nodes::forward_node>());
    REQUIRE(children.start_child(*raw));
    children.stop();
    children.start();
    children.state(tk);
    CHECK(raw->starts == 0);
  }
}

TEST_CASE("A child asked to start while its host does not play is not running until it starts", "[unit][host]")
{
  ossia::child_processes children;
  children.auto_start = false;
  auto p = std::make_shared<counting_process>();
  auto raw = p.get();
  children.add_process(std::move(p), std::make_shared<ossia::nodes::forward_node>());
  std::vector<bool> reported;
  children.on_child_running
      = [&](const ossia::time_process*, bool running) { reported.push_back(running); };

  REQUIRE(children.start_child(*raw));
  CHECK(reported.empty());
  CHECK_FALSE(children.child_running(*raw));
  CHECK(children.child_start_pending(*raw));

  children.start();
  CHECK(reported.empty());
  ossia::token_request tk{};
  tk.prev_date = ossia::time_value{0};
  tk.date = ossia::time_value{1000};
  children.state(tk);
  CHECK(reported == std::vector<bool>{true});
  CHECK(children.child_running(*raw));
  CHECK_FALSE(children.child_start_pending(*raw));

  // Asked of a host that plays, the start is for the next tick.
  REQUIRE(children.stop_child(*raw));
  REQUIRE(children.start_child(*raw));
  CHECK(children.child_running(*raw));
  CHECK(reported == std::vector<bool>{true, false});
  tk.prev_date = tk.date;
  tk.date = ossia::time_value{2000};
  children.state(tk);
  CHECK(reported == std::vector<bool>{true, false, true});
  CHECK(raw->starts == 2);
}

TEST_CASE("A hosted scenario forgets what was asked of it before its stop", "[unit][host]")
{
  auto sc = std::make_shared<ossia::scenario>();
  auto add_event = [](ossia::time_sync& sync) {
    auto e = std::make_shared<ossia::time_event>(
        ossia::time_event::exec_callback{}, sync, ossia::expressions::make_expression_true());
    sync.insert(sync.get_time_events().end(), e);
    return e;
  };
  auto start = std::make_shared<ossia::time_sync>();
  start->set_start(true);
  start->set_expression(ossia::expressions::make_expression_false());
  sc->add_time_sync(start);
  auto end = std::make_shared<ossia::time_sync>();
  sc->add_time_sync(end);
  auto itv = ossia::time_interval::create(
      {}, *add_event(*start), *add_event(*end), ossia::time_value{100000},
      ossia::time_value{100000}, ossia::time_value{100000});
  sc->add_time_interval(itv);

  ossia::child_processes children;
  children.auto_start = false;
  auto raw = sc.get();
  children.add_process(std::move(sc), std::make_shared<ossia::nodes::forward_node>());
  children.start();

  // Asked, then stopped: the launch goes with the stop.
  REQUIRE(raw->request_start_interval(*itv, 0.));
  children.stop_child(*raw);
  CHECK_FALSE(raw->start_pending(*itv));

  // Asked after the stop: kept.
  REQUIRE(raw->request_start_interval(*itv, 0.));
  CHECK(raw->start_pending(*itv));

  // The host stops: nothing is kept for a later play.
  children.stop();
  CHECK_FALSE(raw->start_pending(*itv));
}

TEST_CASE("A host that comes to play all it hosts starts its children at once", "[unit][host]")
{
  ossia::child_processes children;
  children.auto_start = false;
  auto p = std::make_shared<counting_process>();
  auto raw = p.get();
  children.add_process(std::move(p), std::make_shared<ossia::nodes::forward_node>());
  children.start();
  CHECK(raw->starts == 0);
  children.set_auto_start(true);
  CHECK(raw->starts == 1);
  children.set_auto_start(true);
  CHECK(raw->starts == 1);
}

TEST_CASE("A host that comes to play what it hosts plays it from where it is", "[unit][host]")
{
  ossia::child_processes children;
  children.auto_start = false;
  auto p = std::make_shared<counting_process>();
  auto raw = p.get();
  children.add_process(std::move(p), std::make_shared<ossia::nodes::forward_node>());
  children.start();
  ossia::token_request tk{};
  tk.date = ossia::time_value{1000};
  children.state(tk);

  children.set_auto_start(true);
  CHECK(raw->starts == 1);
  CHECK(raw->transported == ossia::time_value{1000});

  // And one that leaves them to its script keeps its own date.
  children.set_auto_start(false);
  REQUIRE(children.start_child(*raw));
  tk.prev_date = tk.date;
  tk.date = ossia::time_value{2500};
  children.state(tk);
  CHECK(children.child_date(*raw) == ossia::time_value{1500});
}

TEST_CASE("A script edited while it plays does not replay the start of what it hosts", "[integration][js][host][execution]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    // Its box plays from 0 to 2 s.
    auto h = makeHosted(*doc);
    setScript(*h.js, drivingScript);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, score::test::base_interval(*doc));
    score::test::run_exec(plug);

    auto jsComp = score::findComponent<JS::Executor::Component>(h.js->components());
    REQUIRE(jsComp);
    auto scenComp
        = score::findComponent<Execution::ScenarioComponent>(h.scenario->components());
    REQUIRE(scenComp);
    auto boxComp = score::findComponent<Execution::IntervalComponent>(h.box->components());
    REQUIRE(boxComp);
    auto& host = static_cast<ossia::hosting_node_process&>(jsComp->OSSIAProcess());
    auto& box = *boxComp->OSSIAInterval();

    const auto second = plug.context().time(TimeVal::fromMsecs(1000));
    ossia::token_request tk{};
    tk.parent_duration = ossia::time_value{100 * second.impl};
    tk.speed = 1.;
    const auto tickTo = [&](ossia::time_value date) {
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      tk.prev_date = tk.date;
      tk.date = date;
      host.state(tk);
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    };
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    host.start();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    tickTo(ossia::time_value{10 * second.impl});
    REQUIRE(box.runs() == 0);

    // The line that says that the script drives them is removed.
    setScript(*h.js, R"_(import Score
Script {
  tick: function(token, state) { }
})_");
    score::test::run_exec(plug);
    REQUIRE(host.children.auto_start);
    CHECK_FALSE(box.running());
    const auto date = tk.date;
    tickTo(date + ossia::time_value{1000});
    CHECK(host.children.child_running(*scenComp->OSSIAProcessPtr()));
    // Its box ended long ago: it is not run to catch up.
    CHECK(box.runs() == 0);
    CHECK(host.children.child_date(*scenComp->OSSIAProcessPtr()) == tk.date);

    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    host.stop();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    plug.clear();
  });
}

TEST_CASE("Undoing a move between intervals gives both their slots back", "[integration][js][host]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto h = makeHosted(*doc);
    auto& dctx = doc->context();
    auto& itv = score::test::base_interval(*doc);
    CommandDispatcher<> disp{dctx.commandStack};

    // In the box: c, alone in its nodal slot, then a slot with a scenario.
    auto addC = new Scenario::Command::AddOnlyProcessToInterval{
        *h.box, UuidKey<Process::ProcessModel>::fromString(jsUuid), passThrough, QPointF{}};
    disp.submit(addC);
    const auto cId = addC->processId();
    auto addS = new Scenario::Command::AddOnlyProcessToInterval{
        *h.box, UuidKey<Process::ProcessModel>::fromString(scenarioUuid), {}, QPointF{}};
    disp.submit(addS);
    h.box->addSlot(Scenario::Slot{{addS->processId()}, addS->processId(), 50});
    const auto srcSmall = h.box->smallView();
    REQUIRE(srcSmall.size() == 2);
    REQUIRE(srcSmall.front().nodal);
    const auto tgtSmall = itv.smallView();
    const bool tgtVisible = itv.smallViewVisible();

    {
      // As a drop moves it.
      Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, dctx};
      m.moveProcess(*h.box, itv, cId);
      m.commit();
    }
    // It was the box's only process without a time axis: its slot went.
    CHECK(h.box->smallView().size() == 1);
    doc->commandStack().undo();

    CHECK(h.box->smallView() == srcSmall);
    CHECK(itv.smallView() == tgtSmall);
    CHECK(itv.smallViewVisible() == tgtVisible);
  });
}

TEST_CASE("Room for children made ahead keeps them and needs no allocation as they join", "[unit][host]")
{
  ossia::child_processes children;
  children.auto_start = false;
  std::vector<counting_process*> raws;
  const auto add = [&] {
    auto p = std::make_shared<counting_process>();
    raws.push_back(p.get());
    children.add_process(std::move(p), std::make_shared<ossia::nodes::forward_node>());
  };
  add();
  add();
  REQUIRE(children.start_child(*raws[0]));

  ossia::child_processes::storage room;
  room.reserve(8);
  children.grow(room);
  // What it had is still there, as it was; the old storage is left behind.
  CHECK(children.processes.size() == 2);
  CHECK(children.nodes.size() == 2);
  CHECK(room.processes.size() == 2);
  children.start();
  ossia::token_request tk{};
  tk.prev_date = ossia::time_value{0};
  tk.date = ossia::time_value{1000};
  children.state(tk);
  CHECK(children.child_running(*raws[0]));
  CHECK_FALSE(children.child_running(*raws[1]));

  const auto capacity = children.processes.capacity();
  CHECK(capacity >= 8);
  while(raws.size() < 8)
    add();
  CHECK(children.processes.capacity() == capacity);
  CHECK(children.nodes.capacity() >= 8);
}

TEST_CASE("A hosted process follows its model no longer once it left its host", "[integration][js][host][execution]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto h = makeHosted(*doc);
    auto& root = score::test::base_interval(*doc);
    h.scenario->selection.set(true);

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, root);
    score::test::run_exec(plug);

    auto scenComp
        = score::findComponent<Execution::ScenarioComponent>(h.scenario->components());
    REQUIRE(scenComp);
    const auto node = scenComp->node;
    REQUIRE(node);
    REQUIRE(node->logged());

    // The host goes while it plays, with what it hosts: the child's component
    // is still held by the execution queue when its model is destroyed, which
    // unselects it.
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Scenario::Command::RemoveProcessFromInterval{root, h.js->id()});
    score::test::run_exec(plug);
    CHECK(node->logged());

    plug.clear();
  });
}

TEST_CASE("A hosted process being removed is never ticked without its node", "[integration][js][host][execution]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto h = makeHosted(*doc);
    auto& root = score::test::base_interval(*doc);

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, root);
    score::test::run_exec(plug);

    auto jsComp = score::findComponent<JS::Executor::Component>(h.js->components());
    REQUIRE(jsComp);
    auto hostPtr
        = std::static_pointer_cast<ossia::hosting_node_process>(jsComp->OSSIAProcessPtr());
    auto& host = *hostPtr;

    ossia::token_request tk{};
    tk.prev_date = ossia::time_value{0};
    tk.date = ossia::time_value{1000};
    tk.parent_duration = ossia::time_value{100000000};
    tk.speed = 1.;
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    host.children.set_auto_start(true);
    host.start();
    host.state(tk);
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    REQUIRE(host.children.processes.size() == 1);

    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Scenario::Command::RemoveChildProcess{*h.js, *h.scenario});

    // The audio thread may take any number of the commands of the removal
    // before a tick: whatever it took, the children it ticks have their node.
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    Execution::ExecutionCommand cmd;
    int taken = 0;
    while(plug.context().executionQueue.try_dequeue(cmd))
    {
      cmd();
      taken++;
      const bool all_have_nodes = ossia::all_of(
          host.children.processes, [](const auto& p) { return bool(p->node); });
      INFO("after " << taken << " commands");
      REQUIRE(all_have_nodes);
      tk.prev_date = tk.date;
      tk.date += ossia::time_value{1000};
      host.state(tk);
    }
    CHECK(taken > 1);
    CHECK(host.children.processes.empty());
    host.stop();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);

    plug.clear();
  });
}

namespace
{
const char* valueScript = R"_(import Score
Script {
  ValueOutlet { id: vout; objectName: "vout" }
  tick: function(token, state) { vout.value = 42; }
})_";

//! The value a script wrote on its first outlet when its node ran one token.
ossia::value runOnce(JS::js_node& node, Execution::DocumentPlugin& plug)
{
  ossia::token_request tk{};
  tk.prev_date = ossia::time_value{0};
  tk.date = ossia::time_value{1000};
  tk.parent_duration = ossia::time_value{100000000};
  tk.speed = 1.;
  ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
  node.run(tk, ossia::exec_state_facade{plug.context().execState.get()});
  ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  ossia::value res;
  if(!node.root_outputs().empty())
    if(auto port = node.root_outputs()[0]->target<ossia::value_port>())
      if(!port->get_data().empty())
        res = port->get_data().back().value;
  return res;
}
}

#if defined(SCORE_HAS_GPU_JS)
TEST_CASE("What a playing script hosts plays on when the script gains or loses a texture port", "[integration][js][host][execution]")
{
  static const char* textureScript = R"_(import Score
import QtQuick
Script {
  TextureOutlet { id: tout; objectName: "tex out" }
  tick: function(token, state) { }
})_";

  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto h = makeHosted(*doc);
    auto& root = score::test::base_interval(*doc);
    setScript(*h.js, valueScript);
    REQUIRE_FALSE(h.js->isGpu());
    // What the new document still has to do is done before it executes: the
    // script's node runs the events of its thread, here the GUI's.
    QCoreApplication::processEvents();

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, root);
    score::test::run_exec(plug);

    auto jsComp = score::findComponent<JS::Executor::Component>(h.js->components());
    REQUIRE(jsComp);
    auto scenComp
        = score::findComponent<Execution::ScenarioComponent>(h.scenario->components());
    REQUIRE(scenComp);
    const auto hostPtr
        = std::static_pointer_cast<ossia::hosting_node_process>(jsComp->OSSIAProcessPtr());
    auto& host = *hostPtr;
    const auto child = scenComp->OSSIAProcessPtr();
    const auto firstNode = jsComp->node;

    ossia::token_request tk{};
    tk.parent_duration = ossia::time_value{100000000};
    tk.speed = 1.;
    const auto tick = [&] {
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      tk.prev_date = tk.date;
      tk.date += ossia::time_value{1000};
      host.state(tk);
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    };
    const auto settle = [&] {
      score::test::run_exec(plug);
      QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
      score::test::run_exec(plug);
    };
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    host.start();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    tick();

    // It gains a texture port: this script runs at the next play.
    setScript(*h.js, textureScript);
    REQUIRE(h.js->isGpu());
    settle();
    CHECK(jsComp->node == firstNode);
    CHECK(firstNode->root_outputs().empty());
    CHECK(jsComp->OSSIAProcessPtr() == hostPtr);
    CHECK(host.children.processes.contains(child));
    tick();
    CHECK(host.children.child_running(*child));
    auto boxComp = score::findComponent<Execution::IntervalComponent>(h.box->components());
    REQUIRE(boxComp);
    CHECK(boxComp->OSSIAInterval()->running());

    // It loses it: a script that executes again.
    setScript(*h.js, valueScript);
    REQUIRE_FALSE(h.js->isGpu());
    settle();
    auto cpu = dynamic_cast<JS::js_node*>(jsComp->node.get());
    REQUIRE(cpu);
    CHECK(jsComp->node == firstNode);
    CHECK(jsComp->OSSIAProcessPtr() == hostPtr);
    CHECK(host.children.processes.contains(child));
    tick();
    CHECK(runOnce(*cpu, plug) == ossia::value{42});

    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    host.stop();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    plug.clear();
  });
}
#endif

TEST_CASE("A script's node that was cleared keeps nothing of its script", "[integration][js][execution]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto h = makeHosted(*doc);
    auto& root = score::test::base_interval(*doc);
    setScript(*h.js, R"_(import Score
Script {
  ValueInlet { id: vin; objectName: "vin" }
  ValueOutlet { id: vout; objectName: "vout" }
  tick: function(token, state) { vout.value = 42; }
})_");
    QCoreApplication::processEvents();

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, root);
    score::test::run_exec(plug);
    auto jsComp = score::findComponent<JS::Executor::Component>(h.js->components());
    REQUIRE(jsComp);
    auto node = std::dynamic_pointer_cast<JS::js_node>(jsComp->node);
    REQUIRE(node);
    REQUIRE(node->m_object);
    REQUIRE(node->m_jsInlets.size() == 1);
    CHECK(runOnce(*node, plug) == ossia::value{42});

    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    node->clear();
    // What reaches it afterwards finds no script.
    CHECK(node->m_object == nullptr);
    CHECK(node->m_jsInlets.empty());
    CHECK(node->m_valInlets.empty());
    CHECK(node->m_valOutlets.empty());
    node->setControl(0, 1.);
    node->impulse(0);
    node->uiMessage(QVariant{1});
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);

    plug.clear();
  });
}

TEST_CASE("Muting a host mutes what its children host", "[unit][host]")
{
  using node = ossia::nodes::forward_node;
  ossia::child_processes children;

  auto inner = std::make_shared<ossia::hosting_node_process>(std::make_shared<node>());
  inner->bus = std::make_shared<node>();
  const auto innerNode = inner->node;
  const auto innerBus = inner->bus;
  auto leaf = std::make_shared<counting_process>();
  leaf->node = std::make_shared<node>();
  const auto leafNode = leaf->node;
  inner->children.add_process(std::move(leaf), std::shared_ptr<ossia::graph_node>{leafNode});
  children.add_process(std::move(inner), std::shared_ptr<ossia::graph_node>{innerNode});

  children.mute(true);
  CHECK(innerNode->muted());
  CHECK(leafNode->muted());
  CHECK(innerBus->muted());
  children.mute(false);
  CHECK_FALSE(innerNode->muted());
  CHECK_FALSE(leafNode->muted());
  CHECK_FALSE(innerBus->muted());
}

TEST_CASE("A script is asked to stop once, and only if it started", "[unit][js]")
{
  ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  ossia::execution_state st;
  auto node = std::make_shared<JS::js_node>(st, nullptr);
  JS::js_process proc{node};

  // Stopped without having started, as every process of a score that stops.
  proc.stop();
  CHECK_FALSE(node->triggerStop);
  CHECK(node->requested_tokens.empty());

  proc.start();
  proc.stop();
  CHECK(node->triggerStop);
  CHECK(node->requested_tokens.size() == 1);

  // The node ran its stop; stopped again.
  node->triggerStop = false;
  node->requested_tokens.clear();
  proc.stop();
  CHECK_FALSE(node->triggerStop);
  CHECK(node->requested_tokens.empty());
}

namespace
{
//! A JS process with @p qml, executing, and its node. The events of the
//! GUI thread are run first: the node runs them otherwise.
struct RunningScript
{
  Hosted h;
  Execution::DocumentPlugin* plug{};
  JS::Executor::Component* comp{};
  std::shared_ptr<JS::js_node> node;
  ossia::hosting_node_process* host{};

  RunningScript(score::Document& doc, const char* qml)
      : h{makeHosted(doc)}
  {
    setScript(*h.js, qml);
    QCoreApplication::processEvents();
    plug = &doc.context().plugin<Execution::DocumentPlugin>();
    plug->reload(true, score::test::base_interval(doc));
    score::test::run_exec(*plug);
    comp = score::findComponent<JS::Executor::Component>(h.js->components());
    REQUIRE(comp);
    node = std::dynamic_pointer_cast<JS::js_node>(comp->node);
    REQUIRE(node);
    REQUIRE(node->m_object);
    host = static_cast<ossia::hosting_node_process*>(&comp->OSSIAProcess());
  }
};
}

TEST_CASE("A looping script is told where its loop wraps to", "[integration][js][execution]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    RunningScript r{*doc, R"_(import Score
Script {
  property real wrapped: -1
  ValueOutlet { id: vout; objectName: "vout" }
  function transport(date) { wrapped = date; }
  tick: function(token, state) { vout.value = wrapped; }
})_"};

    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    r.host->set_loops(true);
    r.host->set_loop_duration(ossia::time_value{1500});
    r.host->start();
    ossia::token_request tk{};
    tk.prev_date = ossia::time_value{0};
    tk.date = ossia::time_value{1000};
    tk.parent_duration = ossia::time_value{100000000};
    tk.speed = 1.;
    r.host->state(tk);
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    r.node->requested_tokens.clear();
    CHECK(runOnce(*r.node, *r.plug) == ossia::value{-1.f});

    // The host wraps at 1500, back to its start.
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    tk.prev_date = ossia::time_value{1000};
    tk.date = ossia::time_value{2000};
    r.host->state(tk);
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    r.node->requested_tokens.clear();
    CHECK(runOnce(*r.node, *r.plug) == ossia::value{0.f});

    r.plug->clear();
  });
}

TEST_CASE("A script started in a cycle its node did not run in starts at the next one", "[integration][js][execution]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    RunningScript r{*doc, R"_(import Score
Script {
  property int starts: 0
  ValueOutlet { id: vout; objectName: "vout" }
  start: function() { starts++; }
  tick: function(token, state) { vout.value = starts; }
})_"};

    ossia::token_request tk{};
    tk.prev_date = ossia::time_value{0};
    tk.date = ossia::time_value{1000};
    tk.parent_duration = ossia::time_value{100000000};
    tk.speed = 1.;
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    // Started after two tokens of a cycle that ends without the node running.
    r.node->request(tk);
    r.node->request(tk);
    r.host->start();
    CHECK(r.node->startBefore == 2);
    r.node->requested_tokens.clear();

    // The next cycle has one token.
    r.node->request(tk);
    r.node->run(
        r.node->requested_tokens[0],
        ossia::exec_state_facade{r.plug->context().execState.get()});
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    auto port = r.node->root_outputs()[0]->target<ossia::value_port>();
    REQUIRE(port);
    REQUIRE_FALSE(port->get_data().empty());
    CHECK(port->get_data().back().value == ossia::value{1});

    r.plug->clear();
  });
}

TEST_CASE("A hosted process is known to the execution by its node, the one it has now", "[integration][js][host][execution]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto h = makeHosted(*doc);
    auto& root = score::test::base_interval(*doc);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, root);
    score::test::run_exec(plug);

    auto jsComp = score::findComponent<JS::Executor::Component>(h.js->components());
    REQUIRE(jsComp);
    auto scenComp
        = score::findComponent<Execution::ScenarioComponent>(h.scenario->components());
    REQUIRE(scenComp);
    auto& host = static_cast<ossia::hosting_node_process&>(jsComp->OSSIAProcess());
    auto& setup = plug.context().setup;

    // What measures the load of each process finds the hosted one.
    const auto oldNode = scenComp->node;
    auto it = setup.proc_map.find(oldNode.get());
    REQUIRE(it != setup.proc_map.end());
    CHECK(it->second == h.scenario);

    // Its component replaces its node, as a process that reloads does.
    REQUIRE(host.children.nodes.contains(oldNode));
    std::shared_ptr<ossia::graph_node> newNode
        = std::make_shared<ossia::nodes::forward_node>();
    {
      Execution::Transaction commands{plug.context()};
      scenComp->node = newNode;
      scenComp->nodeChanged(oldNode, newNode, &commands);
      commands.run_all();
    }
    score::test::run_exec(plug);
    CHECK(host.children.nodes.contains(newNode));
    CHECK_FALSE(host.children.nodes.contains(oldNode));
    CHECK(host.children.nodes.size() == 1);

    // As it was, for the execution to take down what it built.
    {
      Execution::Transaction commands{plug.context()};
      scenComp->node = oldNode;
      scenComp->nodeChanged(newNode, oldNode, &commands);
      commands.run_all();
    }
    score::test::run_exec(plug);
    plug.clear();
  });
}
