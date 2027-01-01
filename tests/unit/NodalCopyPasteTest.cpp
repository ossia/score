// Nodes of a Nodal process are copied as processes anywhere are, and pasted
// back in the Nodal process, with the cables between them.

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/CableCopy.hpp>
#include <Process/Dataflow/Port.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Automation/AutomationModel.hpp>
#include <Media/Step/Model.hpp>
#include <Nodal/Process.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/ObjectEditor.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <QMimeData>

#include <score_test/PlayedBy.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>

TEST_CASE(
    "Nodes copied in a Nodal process paste back in it, with their cables", "[nodal]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenario = score::test::base_scenario(*doc);
    auto& document
        = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc->context().document);

    // A box with a Nodal process holding an automation driving a step sequencer.
    Nodal::Model* nodal{};
    Scenario::IntervalModel* box{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      box = &m.createBox(
          scenario, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(5000), 0.2);
      nodal = qobject_cast<Nodal::Model*>(m.createProcessInNewSlot(
          *box, UuidKey<Process::ProcessModel>{"f5678806-c431-45c5-ae3a-fae5183380fb"},
          {}, QPointF{}));
      m.commit();
    }
    REQUIRE(nodal);
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Scenario::Command::AddChildProcess{
        *nodal, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {},
        QPointF{0., 0.}, Id<Process::ProcessModel>{1}});
    disp.submit(new Scenario::Command::AddChildProcess{
        *nodal, Metadata<ConcreteKey_k, Media::Step::Model>::get(), {},
        QPointF{300., 0.}, Id<Process::ProcessModel>{2}});
    disp.submit(new Scenario::Command::AddChildProcess{
        *nodal, Metadata<ConcreteKey_k, Media::Step::Model>::get(), {},
        QPointF{600., 0.}, Id<Process::ProcessModel>{3}});
    REQUIRE(score::test::added_in(nodal->nodes) == 3);
    auto& autom = nodal->nodes.at(Id<Process::ProcessModel>{1});
    auto& step = nodal->nodes.at(Id<Process::ProcessModel>{2});
    auto& last = nodal->nodes.at(Id<Process::ProcessModel>{3});
    {
      // Two cables: they take two identifiers on paste.
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      m.createCable(
          document, *autom.outlets().front(), *step.inlets().front(),
          Process::CableType::ImmediateGlutton);
      m.createCable(
          document, *step.outlets().front(), *last.inlets().front(),
          Process::CableType::ImmediateGlutton);
      m.commit();
    }
    const auto cables_before = document.cables.size();
    const auto box_processes = box->processes.size();

    // Copied as Copy does it.
    doc->context().selectionStack.pushNewSelection(Selection{&autom, &step, &last});
    JSONReader r;
    bool copied = false;
    for(auto& ed : ctx.interfaces<score::ObjectEditorList>())
      if((copied = ed.copy(r, doc->context().selectionStack.currentSelection(), doc->context())))
        break;
    REQUIRE(copied);
    QMimeData mime;
    mime.setData("text/plain", r.toByteArray());

    // Pasted with a node of it selected: in it, not in its box.
    doc->context().selectionStack.pushNewSelection(Selection{&step});
    bool pasted = false;
    for(auto& ed : ctx.interfaces<score::ObjectEditorList>())
      if((pasted = ed.paste(QPoint{}, nullptr, mime, doc->context())))
        break;
    REQUIRE(pasted);

    CHECK(box->processes.size() == box_processes);
    REQUIRE(score::test::added_in(nodal->nodes) == 6);
    CHECK(document.cables.size() == cables_before + 2);

    // The new automation, and the copy of the step sequencer it is cabled to
    const Process::ProcessModel* new_autom{};
    for(auto& n : nodal->nodes)
      if(&n != &autom && qobject_cast<const Automation::ProcessModel*>(&n))
        new_autom = &n;
    REQUIRE(new_autom);
    REQUIRE(new_autom->outlets().front()->cables().size() == 1);
    const auto& c = new_autom->outlets().front()->cables().front().find(doc->context());
    const auto* new_step = Process::parentProcess(&c.sink().find(doc->context()));
    REQUIRE(new_step);
    CHECK(new_step != &step);
    CHECK(new_step != &last);
    CHECK(new_step->parent() == nodal);
    // Next to what was copied
    CHECK(new_autom->position() == QPointF{40., 40.});
    CHECK(new_step->position() == QPointF{340., 40.});

    doc->commandStack().undo();
    CHECK(score::test::added_in(nodal->nodes) == 3);
    CHECK(document.cables.size() == cables_before);

    // Its preset, loaded in another Nodal process: every cable comes along.
    Nodal::Model* other{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      other = qobject_cast<Nodal::Model*>(m.createProcessInNewSlot(
          *box, UuidKey<Process::ProcessModel>{"f5678806-c431-45c5-ae3a-fae5183380fb"},
          {}, QPointF{}));
      m.commit();
    }
    REQUIRE(other);
    const auto preset = static_cast<const Process::ProcessModel&>(*nodal).savePreset();
    static_cast<Process::ProcessModel&>(*other).loadPreset(preset);
    CHECK(score::test::added_in(other->nodes) == 3);
    CHECK(document.cables.size() == cables_before + 2);
  });
}

#include <Effect/EffectLayer.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>

namespace
{
const UuidKey<Process::ProcessModel> nodal_key{"f5678806-c431-45c5-ae3a-fae5183380fb"};

//! A box holding a Nodal process: an automation driving a step sequencer
//! driving another one.
struct ThreeNodes
{
  explicit ThreeNodes(const score::GUIApplicationContext& ctx, int boxMsecs = 4000)
      : doc{score::test::new_document(ctx)}
  {
    REQUIRE(doc);
    auto& scenario = score::test::base_scenario(*doc);
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      box = &m.createBox(
          scenario, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(1000 + boxMsecs), 0.2);
      nodal = qobject_cast<Nodal::Model*>(
          m.createProcessInNewSlot(*box, nodal_key, {}, QPointF{}));
      m.commit();
    }
    REQUIRE(nodal);
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new Scenario::Command::AddChildProcess{
        *nodal, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {},
        QPointF{0., 0.}, Id<Process::ProcessModel>{1}});
    disp.submit(new Scenario::Command::AddChildProcess{
        *nodal, Metadata<ConcreteKey_k, Media::Step::Model>::get(), {},
        QPointF{300., 0.}, Id<Process::ProcessModel>{2}});
    disp.submit(new Scenario::Command::AddChildProcess{
        *nodal, Metadata<ConcreteKey_k, Media::Step::Model>::get(), {},
        QPointF{600., 0.}, Id<Process::ProcessModel>{3}});
    auto& autom = node(1);
    auto& step = node(2);
    auto& last = node(3);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    m.createCable(
        document(), *autom.outlets().front(), *step.inlets().front(),
        Process::CableType::ImmediateGlutton);
    m.createCable(
        document(), *step.outlets().front(), *last.inlets().front(),
        Process::CableType::ImmediateGlutton);
    m.commit();
  }

  Scenario::ScenarioDocumentModel& document() const
  {
    return score::IDocument::get<Scenario::ScenarioDocumentModel>(doc->context().document);
  }
  Process::ProcessModel& node(int id) const
  {
    return nodal->nodes.at(Id<Process::ProcessModel>{id});
  }

  //! The three nodes as Copy copies them
  rapidjson::Document copy() const
  {
    JSONReader r;
    r.stream.StartObject();
    Process::copyProcesses(r, {&node(1), &node(2), &node(3)}, doc->context());
    r.stream.EndObject();
    return readJson(r.toByteArray());
  }

  score::Document* doc{};
  Scenario::IntervalModel* box{};
  Nodal::Model* nodal{};
};

//! The editor of that type, asked alone
template <typename Editor>
score::ObjectEditor& editor(const score::GUIApplicationContext& ctx)
{
  for(auto& ed : ctx.interfaces<score::ObjectEditorList>())
    if(ed.concreteKey() == Editor::static_concreteKey())
      return ed;
  FAIL("no such editor");
  throw;
}

std::unique_ptr<QMimeData> mimeOf(const rapidjson::Document& json)
{
  auto mime = std::make_unique<QMimeData>();
  mime->setData("text/plain", jsonToByteArray(json));
  return mime;
}
}

TEST_CASE(
    "A pasted node that cannot be made here is left out, with its cables, and undo "
    "goes back",
    "[nodal]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    ThreeNodes t{ctx};
    auto json = t.copy();
    // The step sequencer in the middle is of a kind not installed here
    auto& procs = json["Processes"];
    REQUIRE(procs.Size() == 3);
    for(auto& p : procs.GetArray())
      if(p["id"].GetInt() == 2)
        p[score::StringConstant().uuid] = "0b0f0c3c-1d2e-4f5a-8b6c-7d8e9f0a1b2c";

    const auto nodes = score::test::added_in(t.nodal->nodes);
    const auto cables = t.document().cables.size();
    auto cmd = new Scenario::Command::PasteChildProcesses{json, *t.nodal, QPointF{}};
    CHECK(cmd->processIds().size() == 2);
    CommandDispatcher<>{t.doc->context().commandStack}.submit(cmd);
    CHECK(score::test::added_in(t.nodal->nodes) == nodes + 2);
    // Both cables had an end on it
    CHECK(t.document().cables.size() == cables);

    t.doc->commandStack().undo();
    CHECK(score::test::added_in(t.nodal->nodes) == nodes);
    t.doc->commandStack().redo();
    CHECK(score::test::added_in(t.nodal->nodes) == nodes + 2);
    t.doc->commandStack().undo();
    CHECK(score::test::added_in(t.nodal->nodes) == nodes);
  });
}

TEST_CASE("Pasting nodes is redone, and reloaded, under the same identifiers", "[nodal]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    ThreeNodes t{ctx};
    auto json = t.copy();
    Scenario::Command::PasteChildProcesses cmd{json, *t.nodal, QPointF{}};
    REQUIRE(cmd.processIds().size() == 3);
    const auto ids = cmd.processIds();
    const auto cables = t.document().cables.size();

    // As the command stack keeps it, reloading a session
    Scenario::Command::PasteChildProcesses reloaded;
    reloaded.deserialize(cmd.serialize());
    CHECK(reloaded.processIds() == ids);

    for(int round = 0; round < 2; round++)
    {
      reloaded.redo(t.doc->context());
      for(const auto& id : ids)
        CHECK(t.nodal->nodes.find(id) != t.nodal->nodes.end());
      CHECK(t.document().cables.size() == cables + 2);
      reloaded.undo(t.doc->context());
      CHECK(score::test::added_in(t.nodal->nodes) == 3);
      CHECK(t.document().cables.size() == cables);
    }
  });
}

TEST_CASE("Pasted nodes last as the Nodal process does, and are selected", "[nodal]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    ThreeNodes from{ctx, 4000};
    ThreeNodes to{ctx, 10000};
    REQUIRE(from.node(1).duration() != to.nodal->duration());

    // In the other document's Nodal process, a node of it selected
    auto& sel = to.doc->context().selectionStack;
    sel.pushNewSelection(Selection{&to.node(1)});
    const auto mime = mimeOf(from.copy());
    REQUIRE(editor<Scenario::ScenarioEditor>(ctx).paste(QPoint{}, nullptr, *mime, to.doc->context()));
    REQUIRE(score::test::added_in(to.nodal->nodes) == 6);

    for(auto& n : to.nodal->nodes)
      CHECK(n.duration() == to.nodal->duration());
    const auto selected = sel.currentSelection();
    CHECK(selected.size() == 3);
    for(const auto& obj : selected)
      CHECK(qobject_cast<const Process::ProcessModel*>(obj.data())->parent() == to.nodal);

    // Nothing that loads: nothing pasted, nothing to undo
    rapidjson::Document empty;
    empty.SetObject();
    empty.AddMember("Processes", rapidjson::Value(rapidjson::kArrayType), empty.GetAllocator());
    empty.AddMember("Cables", rapidjson::Value(rapidjson::kArrayType), empty.GetAllocator());
    const auto steps = to.doc->commandStack().size();
    CHECK_FALSE(editor<Scenario::ScenarioEditor>(ctx).paste(
        QPoint{}, nullptr, *mimeOf(empty), to.doc->context()));
    CHECK(to.doc->commandStack().size() == steps);
  });
}

TEST_CASE(
    "Of a box and a Nodal process, the closest one takes what is pasted", "[nodal]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    ThreeNodes t{ctx};
    const auto mime = mimeOf(t.copy());
    auto& sel = t.doc->context().selectionStack;
    auto& editor = ::editor<Scenario::ScenarioEditor>(ctx);

    // A node selected: the Nodal process takes it, the box does not
    const auto boxProcesses = t.box->processes.size();
    sel.pushNewSelection(Selection{&t.node(2)});
    CHECK(editor.paste(QPoint{}, nullptr, *mime, t.doc->context()));
    CHECK(score::test::added_in(t.nodal->nodes) == 6);
    CHECK(t.box->processes.size() == boxProcesses);
    t.doc->commandStack().undo();

    // The box selected: the box takes it, the Nodal process in it does not
    sel.pushNewSelection(Selection{t.box});
    CHECK(editor.paste(QPoint{}, nullptr, *mime, t.doc->context()));
    CHECK(t.box->processes.size() == boxProcesses + 3);
    CHECK(score::test::added_in(t.nodal->nodes) == 3);
  });
}

TEST_CASE(
    "Pasting with an empty Nodal process selected puts the nodes in it", "[nodal]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    ThreeNodes t{ctx};
    auto& scenario = score::test::base_scenario(*t.doc);
    auto& stack = t.doc->commandStack();
    auto& sel = t.doc->context().selectionStack;
    auto& editor = ::editor<Scenario::ScenarioEditor>(ctx);
    const auto mime = mimeOf(t.copy());

    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, t.doc->context()};
    auto& box = m.createBox(
        scenario, TimeVal::fromMsecs(6000), TimeVal::fromMsecs(9000), 0.6);
    auto empty = qobject_cast<Nodal::Model*>(
        m.createProcessInNewSlot(box, nodal_key, {}, QPointF{}));
    m.commit();
    REQUIRE(empty);
    const auto cables = t.document().cables.size();
    const auto steps = stack.size();

    sel.pushNewSelection(Selection{empty});
    REQUIRE(editor.paste(QPoint{}, nullptr, *mime, t.doc->context()));
    CHECK(score::test::added_in(empty->nodes) == 3);
    CHECK(box.processes.size() == 1);
    CHECK(t.document().cables.size() == cables + 2);
    CHECK(sel.currentSelection().size() == 3);
    CHECK(stack.size() == steps + 1);
    for(auto& n : empty->nodes)
      CHECK(n.duration() == empty->duration());

    stack.undo();
    CHECK(score::test::added_in(empty->nodes) == 0);
    CHECK(box.processes.size() == 1);
    CHECK(t.document().cables.size() == cables);
    stack.redo();
    CHECK(score::test::added_in(empty->nodes) == 3);
    CHECK(t.document().cables.size() == cables + 2);
  });
}

TEST_CASE(
    "Pasting with a Nodal process selected that has nodes goes next to it", "[nodal]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    ThreeNodes t{ctx};
    const auto mime = mimeOf(t.copy());
    const auto processes = t.box->processes.size();

    t.doc->context().selectionStack.pushNewSelection(Selection{t.nodal});
    REQUIRE(::editor<Scenario::ScenarioEditor>(ctx).paste(
        QPoint{}, nullptr, *mime, t.doc->context()));
    CHECK(score::test::added_in(t.nodal->nodes) == 3);
    CHECK(t.box->processes.size() == processes + 3);

    t.doc->commandStack().undo();
    CHECK(t.box->processes.size() == processes);
  });
}

TEST_CASE(
    "Copied cables go to the copies, under new identifiers, and those with an end "
    "not copied are left out",
    "[nodal][cables]")
{
  const auto path = [](std::vector<ObjectIdentifier> v) { return ObjectPath{std::move(v)}; };
  const auto cable = [&](int from, int to) {
    Process::CableData cd;
    cd.source = Path<Process::Port>{path({{"Proc", from}, {"Outlet", 0}}), {}};
    cd.sink = Path<Process::Port>{path({{"Proc", to}, {"Inlet", 0}}), {}};
    return cd;
  };
  std::vector<Process::CableData> copied{cable(1, 2), cable(2, 9)};
  const std::vector<std::pair<int32_t, int32_t>> ids{{1, 11}, {2, 12}};
  // The document's cables, as they give their identifiers
  struct Existing
  {
    Id<Process::Cable> i;
    Id<Process::Cable> id() const { return i; }
  };
  std::vector<Existing> existing{{Id<Process::Cable>{0}}, {Id<Process::Cable>{1}}};

  const auto kept = Dataflow::keepCopiedCables(
      copied, [&](ObjectPath& p) { return Dataflow::relocateToCopy(p, ids); }, existing);

  // The cable to process 9, which was not copied, would go to whatever has
  // its id where it is pasted
  REQUIRE(kept.size() == 1);
  CHECK(kept[0].second.source.unsafePath().vec().front().id() == 11);
  CHECK(kept[0].second.sink.unsafePath().vec().front().id() == 12);
  CHECK(kept[0].first != Id<Process::Cable>{0});
  CHECK(kept[0].first != Id<Process::Cable>{1});
}

TEST_CASE("Nodes pasted twice in the same process do not land on each other", "[nodal][paste-position]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    ThreeNodes t{ctx, 4000};
    auto& sel = t.doc->context().selectionStack;
    sel.pushNewSelection(Selection{&t.node(1)});
    const auto mime = mimeOf(t.copy());
    auto& ed = editor<Scenario::ScenarioEditor>(ctx);
    REQUIRE(ed.paste(QPoint{}, nullptr, *mime, t.doc->context()));
    REQUIRE(ed.paste(QPoint{}, nullptr, *mime, t.doc->context()));
    REQUIRE(score::test::added_in(t.nodal->nodes) == 9);
    // Nine places
    std::vector<QPointF> places;
    for(auto& n : t.nodal->nodes)
      places.push_back(n.position());
    for(std::size_t i = 0; i < places.size(); i++)
      for(std::size_t j = i + 1; j < places.size(); j++)
        CHECK(QLineF{places[i], places[j]}.length() >= 1.);
  });
}
