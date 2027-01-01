// Editing what a process hosts (Process::ProcessHost: a Javascript process,
// Nodal): removing children, copy and paste, script edits and presets, and
// what each does to the cables of the children.

#include <Effect/EffectLayer.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Preset.hpp>
#include <Process/Process.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessList.hpp>

#include <Process/ProcessMimeSerialization.hpp>
#include <Process/Scene/Scene.hpp>

#include <Scenario/Application/Drops/DropLayerInInterval.hpp>
#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalPresenter.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalView.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessFocusManager.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Inspector/ObjectTree/ObjectItemModel.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <JS/Commands/EditScript.hpp>
#include <JS/JSProcessModel.hpp>

#include <score/command/CommandData.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/ColorReference.hpp>
#include <score/model/ObjectEditor.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/network/value/value_conversion.hpp>

#include <QCoreApplication>
#include <QMimeData>
#include <QPointer>

#include <score_test/PlayedBy.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Box.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <functional>
#include <initializer_list>
#include <memory>
#include <set>
#include <utility>

using namespace std::literals;

namespace
{
const QString jsUuid = QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0");
const QString nodalUuid = QStringLiteral("f5678806-c431-45c5-ae3a-fae5183380fb");

const QString passThrough = QStringLiteral(R"QML(import Score
Script {
  ValueInlet { objectName: "in" }
  ValueOutlet { objectName: "out" }
}
)QML");

//! As passThrough, with a control whose value a preset carries.
const QString withLevel = QStringLiteral(R"QML(import Score
Script {
  ValueInlet { objectName: "in" }
  ValueOutlet { objectName: "out" }
  FloatSlider { objectName: "level"; min: 0; max: 1; init: 0.25 }
}
)QML");

//! As passThrough, with one more outlet: its ports change.
const QString twoOutlets = QStringLiteral(R"QML(import Score
Script {
  ValueInlet { objectName: "in" }
  ValueOutlet { objectName: "out" }
  ValueOutlet { objectName: "more" }
}
)QML");

struct Doc
{
  score::Document& doc;
  const score::DocumentContext& ctx{doc.context()};
  Scenario::ScenarioDocumentModel& model{
      score::IDocument::get<Scenario::ScenarioDocumentModel>(doc)};
  Scenario::IntervalModel& base{score::test::base_interval(doc)};
  CommandDispatcher<> disp{ctx.commandStack};

  Process::ProcessModel& js(const QString& script)
  {
    auto p = score::test::add_process(doc, jsUuid, script);
    REQUIRE(p);
    return *p;
  }

  Process::ProcessModel& child(Process::ProcessModel& host, const QString& script)
  {
    auto cmd = new Scenario::Command::AddChildProcess{
        host, UuidKey<Process::ProcessModel>::fromString(jsUuid), script,
        QPointF{100. * host.asHost()->childProcesses().size(), 0.}};
    const auto id = cmd->processId();
    disp.submit(cmd);
    return host.asHost()->childProcesses().at(id);
  }

  void cable(const Process::Port& from, const Process::Port& to)
  {
    disp.submit<Dataflow::CreateCable>(
        model, getStrongId(model.cables), Process::CableType::ImmediateGlutton, from, to);
  }
  void cable(const Process::ProcessModel& from, const Process::ProcessModel& to)
  {
    cable(*from.outlets().front(), *to.inlets().front());
  }

  //! Whether a cable goes from the first outlet of one to the first inlet of
  //! the other.
  bool linked(const Process::ProcessModel& from, const Process::ProcessModel& to) const
  {
    for(auto& c : model.cables)
      if(c.source().try_find(ctx) == from.outlets().front()
         && c.sink().try_find(ctx) == to.inlets().front())
        return true;
    return false;
  }

  //! Every cable has both its ends, and both ends list it.
  bool cablesAreSound() const
  {
    for(auto& c : model.cables)
    {
      auto src = c.source().try_find(ctx);
      auto snk = c.sink().try_find(ctx);
      if(!src || !snk)
        return false;
      for(const Process::Port* port : std::initializer_list<const Process::Port*>{src, snk})
      {
        bool listed = false;
        for(auto& path : port->cables())
          listed |= path.try_find(ctx) == &c;
        if(!listed)
          return false;
      }
    }
    return true;
  }

  bool remove(const Selection& sel, score::RemovalLinks links)
  {
    for(auto& iface : ctx.app.interfaces<score::ObjectEditorList>())
      if(iface.remove(sel, ctx, links))
        return true;
    return false;
  }

  std::unique_ptr<QMimeData> copy(IdentifiedObjectAbstract& obj)
  {
    return copy(Selection{&obj});
  }
  std::unique_ptr<QMimeData> copy(const Selection& sel)
  {
    ctx.selectionStack.pushNewSelection(sel);
    JSONReader r;
    bool copied = false;
    for(auto& iface : ctx.app.interfaces<score::ObjectEditorList>())
      if((copied = iface.copy(r, ctx.selectionStack.currentSelection(), ctx)))
        break;
    REQUIRE(copied);
    auto mime = std::make_unique<QMimeData>();
    mime->setData("text/plain", QByteArray{r.buffer.GetString(), (int)r.buffer.GetSize()});
    return mime;
  }

  //! Ctrl+V with the pointer away from every view.
  bool paste(const QMimeData& mime)
  {
    auto fm = Process::ProcessFocusManager::get(ctx);
    QObject* focused = fm ? fm->focusedPresenter() : nullptr;
    for(auto& iface : ctx.app.interfaces<score::ObjectEditorList>())
      if(iface.paste(QPoint{-100000, -100000}, focused, mime, ctx))
        return true;
    return false;
  }

  score::Command* presetCommand(const Process::ProcessModel& proc, Process::Preset p)
  {
    auto& factories = ctx.app.interfaces<Process::LoadPresetCommandFactoryList>();
    auto cmd = factories.make(&Process::LoadPresetCommandFactory::make, proc, p, ctx);
    REQUIRE(cmd);
    return cmd;
  }
};

Process::ControlInlet& level(Process::ProcessModel& p)
{
  for(auto in : p.inlets())
    if(auto c = qobject_cast<Process::ControlInlet*>(in))
      return *c;
  FAIL("no control");
  throw;
}

float levelOf(Process::ProcessModel& p)
{
  return ossia::convert<float>(level(p).value());
}

std::vector<QPointer<Process::ProcessModel>> childrenOf(Process::ProcessModel& host)
{
  std::vector<QPointer<Process::ProcessModel>> res;
  for(auto& c : host.asHost()->childProcesses())
    res.emplace_back(&c);
  return res;
}

bool allAlive(const std::vector<QPointer<Process::ProcessModel>>& v)
{
  for(auto& p : v)
    if(!p)
      return false;
  return true;
}

Process::ProcessModel& childWithId(Process::ProcessModel& host, int id)
{
  auto& children = host.asHost()->childProcesses();
  auto it = children.find(Id<Process::ProcessModel>{id});
  REQUIRE(it != children.end());
  return *it;
}
}

TEST_CASE(
    "Removing a hosted process and one inside it removes both in one step",
    "[integration][js][host]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto document = score::test::new_document(app);
    Doc d{*document};
    auto& host = d.js(passThrough);
    auto& inner = d.child(host, passThrough);
    auto& innermost = d.child(inner, passThrough);
    auto& sibling = d.child(host, passThrough);
    d.cable(innermost, sibling);
    const auto cables = d.model.cables.size();
    const auto steps = document->commandStack().undoable().size();

    // The outer one first: removing it takes the inner one away.
    REQUIRE(d.remove(Selection{&inner, &innermost}, score::RemovalLinks::Disconnect));
    CHECK(host.asHost()->childProcesses().size() == 1);
    CHECK(d.model.cables.size() == cables - 1);
    CHECK(document->commandStack().undoable().size() == steps + 1);

    document->commandStack().undo();
    REQUIRE(host.asHost()->childProcesses().size() == 2);
    CHECK(d.model.cables.size() == cables);
    CHECK(d.cablesAreSound());
    bool found = false;
    for(auto& c : host.asHost()->childProcesses())
      if(c.asHost() && c.asHost()->childProcesses().size() == 1)
        found = true;
    CHECK(found);
  });
}

TEST_CASE(
    "Delete keeps a hosted chain connected, Shift+Delete takes the cables along",
    "[integration][js][host]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto document = score::test::new_document(app);
    Doc d{*document};
    for(const QString& kind : {jsUuid, nodalUuid})
    {
      auto hostp = score::test::add_process(
          *document, kind, kind == jsUuid ? passThrough : QString{});
      REQUIRE(hostp);
      auto& host = *hostp;
      auto& a = d.child(host, passThrough);
      auto& b = d.child(host, passThrough);
      auto& c = d.child(host, passThrough);
      const auto bId = b.id().val();
      d.cable(a, b);
      d.cable(b, c);
      const auto cables = d.model.cables.size();
      auto& stack = document->commandStack();

      auto steps = stack.undoable().size();
      REQUIRE(d.remove(Selection{&b}, score::RemovalLinks::Reconnect));
      CHECK(host.asHost()->childProcesses().size() == 2);
      CHECK(d.linked(a, c));
      CHECK(d.model.cables.size() == cables - 1);
      CHECK(stack.undoable().size() == steps + 1);
      stack.undo();
      REQUIRE(host.asHost()->childProcesses().size() == 3);
      CHECK(!d.linked(a, c));
      CHECK(d.linked(a, childWithId(host, bId)));
      CHECK(d.linked(childWithId(host, bId), c));
      CHECK(d.model.cables.size() == cables);
      CHECK(d.cablesAreSound());

      steps = stack.undoable().size();
      REQUIRE(d.remove(Selection{&childWithId(host, bId)}, score::RemovalLinks::Disconnect));
      CHECK(host.asHost()->childProcesses().size() == 2);
      CHECK(!d.linked(a, c));
      CHECK(d.model.cables.size() == cables - 2);
      CHECK(stack.undoable().size() == steps + 1);
      stack.undo();
      CHECK(d.model.cables.size() == cables);
      CHECK(d.cablesAreSound());
    }
  });
}

TEST_CASE("A copied host is pasted next to itself, not in itself", "[integration][js][host][paste]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto document = score::test::new_document(app);
    Doc d{*document};
    for(const QString& kind : {jsUuid, nodalUuid})
    {
      auto hostp = score::test::add_process(
          *document, kind, kind == jsUuid ? passThrough : QString{});
      REQUIRE(hostp);
      auto& host = *hostp;
      auto& a = d.child(host, passThrough);

      // Selected from outside: the copy is its sibling.
      const auto processes = d.base.processes.size();
      auto mime = d.copy(host);
      REQUIRE(d.paste(*mime));
      CHECK(d.base.processes.size() == processes + 1);
      CHECK(host.asHost()->childProcesses().size() == 1);

      // From one of its children: the copy of the child is hosted too.
      mime = d.copy(a);
      REQUIRE(d.paste(*mime));
      CHECK(d.base.processes.size() == processes + 1);
      CHECK(host.asHost()->childProcesses().size() == 2);
    }
  });
}

TEST_CASE(
    "Several nodes copied in the focused layer of a host paste in it",
    "[integration][js][host][paste]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto document = score::test::new_document(app);
    Doc d{*document};
    auto pres
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *document);
    REQUIRE(pres);
    for(const QString& kind : {jsUuid, nodalUuid})
    {
      // The layer of the host, in the slot of a box
      Scenario::IntervalModel* box{};
      Process::ProcessModel* hostp{};
      {
        Scenario::Command::Macro m{
            new Scenario::Command::AddProcessInNewBoxMacro, d.ctx};
        box = &m.createBox(
            score::test::base_scenario(*document), TimeVal::fromMsecs(100),
            TimeVal::fromMsecs(5000), kind == jsUuid ? 0.1 : 0.5);
        hostp = m.createProcess(
            *box, UuidKey<Process::ProcessModel>::fromString(kind),
            kind == jsUuid ? passThrough : QString{}, QPointF{});
        REQUIRE(hostp);
        m.addLayerInNewSlot(*box, *hostp);
        m.commit();
      }
      auto& host = *hostp;
      auto& a = d.child(host, passThrough);
      auto& b = d.child(host, passThrough);
      d.cable(a, b);

      box->setSmallViewVisible(true);
      score::test::settle(30);
      Process::LayerPresenter* layer{};
      for(auto item : pres->view().scene().items())
        if(auto v = dynamic_cast<Scenario::TemporalIntervalView*>(item);
           v && &v->presenter().model() == box)
          for(const auto& slot : v->presenter().getSlots())
            if(auto layers = slot.getLayerSlot())
              for(const auto& l : layers->layers)
                if(&l.model() == &host)
                  layer = l.mainPresenter();
      REQUIRE(layer);

      // Ctrl and a drag over the background: the press focuses the layer
      pres->focusManager().focus(QPointer{layer});
      const auto cables = d.model.cables.size();
      auto mime = d.copy(Selection{&a, &b});
      REQUIRE(pres->focusManager().focusedPresenter() == layer);
      REQUIRE(d.paste(*mime));
      CHECK(box->processes.size() == 1);
      CHECK(score::test::added_in(host.asHost()->childProcesses()) == 4);
      CHECK(d.model.cables.size() == cables + 1);
      CHECK(d.cablesAreSound());

      // The copies are selected: pasted again, they go there too.
      REQUIRE(d.paste(*mime));
      CHECK(box->processes.size() == 1);
      CHECK(score::test::added_in(host.asHost()->childProcesses()) == 6);
      pres->focusManager().focusNothing();
    }
  });
}

TEST_CASE(
    "Editing the script of a host keeps the cables of what it hosts",
    "[integration][js][host]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto document = score::test::new_document(app);
    Doc d{*document};
    auto& host = d.js(passThrough);
    auto& outside = d.js(passThrough);
    auto& a = d.child(host, passThrough);
    auto& b = d.child(host, passThrough);
    d.cable(a, b);       // between children
    d.cable(b, outside); // from a child to the rest of the document
    d.cable(b, host);    // from a child to the script
    d.cable(outside, host);
    const auto cables = d.model.cables.size();
    REQUIRE(cables == 4);

    auto check = [&] {
      CHECK(d.model.cables.size() == cables);
      CHECK(d.linked(a, b));
      CHECK(d.linked(b, outside));
      CHECK(d.linked(b, host));
      CHECK(d.linked(outside, host));
      CHECK(d.cablesAreSound());
    };

    auto& js = static_cast<JS::ProcessModel&>(host);
    d.disp.submit(new JS::EditScript{js, JS::QmlSource{twoOutlets, {}}, d.ctx});
    REQUIRE(host.outlets().size() == 2);
    check();
    document->commandStack().undo();
    REQUIRE(host.outlets().size() == 1);
    check();
    document->commandStack().redo();
    check();
  });
}

TEST_CASE(
    "A preset with the children a host has only sets values",
    "[integration][js][host][preset]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto document = score::test::new_document(app);
    Doc d{*document};
    for(const QString& kind : {jsUuid, nodalUuid})
    {
      auto hostp = score::test::add_process(
          *document, kind, kind == jsUuid ? passThrough : QString{});
      REQUIRE(hostp);
      auto& host = *hostp;
      auto& outside = d.js(passThrough);
      auto& a = d.child(host, withLevel);
      auto& b = d.child(host, withLevel);
      auto& c = d.child(host, withLevel);
      // Something hosted two levels down as well
      auto& deep = d.child(c, withLevel);
      d.cable(a, b);
      d.cable(b, c);
      d.cable(c, outside);
      const auto cables = d.model.cables.size();
      const auto before = childrenOf(host);
      QPointer<Process::ProcessModel> deepAlive = &deep;
      auto& stack = document->commandStack();

      const auto saved = std::as_const(host).savePreset();
      level(a).setValue(0.9f);
      level(deep).setValue(0.8f);
      REQUIRE(levelOf(a) == 0.9f);

      auto same = [&] {
        CHECK(allAlive(before));
        CHECK(deepAlive);
        CHECK(childrenOf(host).size() == 3);
        CHECK(d.model.cables.size() == cables);
        CHECK(d.linked(a, b));
        CHECK(d.linked(b, c));
        CHECK(d.linked(c, outside));
        CHECK(d.cablesAreSound());
      };

      // Only values: it can be auditioned, and nothing is rebuilt
      CHECK(!host.presetChangesPorts(saved));
      CHECK(Scenario::Command::hostPresetKeepsChildren(host, saved));
      d.disp.submit(d.presetCommand(host, saved));
      same();
      REQUIRE(allAlive(before));
      CHECK(levelOf(a) == 0.25f);
      CHECK(levelOf(deep) == 0.25f);

      stack.undo();
      same();
      REQUIRE(allAlive(before));
      CHECK(levelOf(a) == 0.9f);
      CHECK(levelOf(deep) == 0.8f);

      stack.redo();
      same();
      REQUIRE(allAlive(before));
      CHECK(levelOf(a) == 0.25f);
    }
  });
}

TEST_CASE(
    "A preset with other children replaces them and undo gives them back with their cables",
    "[integration][js][host][preset]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto document = score::test::new_document(app);
    Doc d{*document};
    for(const QString& kind : {jsUuid, nodalUuid})
    {
      auto make = [&] {
        auto p = score::test::add_process(
            *document, kind, kind == jsUuid ? passThrough : QString{});
        REQUIRE(p);
        return p;
      };
      // The one the preset is saved from: A -> B -> C, C to the script when
      // there is one, and to the rest of the document.
      auto& source = *make();
      auto& outside = d.js(passThrough);
      auto& a = d.child(source, withLevel);
      auto& b = d.child(source, withLevel);
      auto& c = d.child(source, withLevel);
      d.cable(a, b);
      d.cable(b, c);
      d.cable(c, outside);
      const bool script = kind == jsUuid;
      if(script)
        d.cable(c, source);
      const std::size_t inner = script ? 3 : 2;
      const auto saved = std::as_const(source).savePreset();

      // Loaded on another instance, which has an id of its own
      auto& target = *make();
      REQUIRE(target.id() != source.id());
      auto& stack = document->commandStack();
      const auto cables = d.model.cables.size();

      CHECK(target.presetChangesPorts(saved));
      CHECK(!Scenario::Command::hostPresetKeepsChildren(target, saved));
      d.disp.submit(d.presetCommand(target, saved));

      auto loaded = [&] {
        REQUIRE(target.asHost()->childProcesses().size() == 3);
        auto& ta = childWithId(target, a.id().val());
        auto& tb = childWithId(target, b.id().val());
        auto& tc = childWithId(target, c.id().val());
        CHECK(d.model.cables.size() == cables + inner);
        CHECK(d.linked(ta, tb));
        CHECK(d.linked(tb, tc));
        if(script)
          CHECK(d.linked(tc, target));
        // The cable out of the saved host is not the preset's
        CHECK(!d.linked(tc, outside));
        // Those of the host it was saved from stay there
        CHECK(d.linked(a, b));
        CHECK(d.linked(b, c));
        CHECK(d.linked(c, outside));
        CHECK(d.cablesAreSound());
      };
      loaded();

      stack.undo();
      CHECK(target.asHost()->childProcesses().empty());
      CHECK(d.model.cables.size() == cables);
      CHECK(d.cablesAreSound());
      stack.redo();
      loaded();

      // A preset with other children, on the host that has cables to the
      // rest of the document
      auto& other = *make();
      auto& x = d.child(other, withLevel);
      auto& y = d.child(other, withLevel);
      auto& z = d.child(other, withLevel);
      auto& w = d.child(other, withLevel);
      d.cable(x, y);
      d.cable(z, w);
      d.cable(w, x);
      const auto otherPreset = std::as_const(other).savePreset();
      const auto total = d.model.cables.size();
      const auto aId = a.id().val(), bId = b.id().val(), cId = c.id().val();

      auto original = [&] {
        REQUIRE(source.asHost()->childProcesses().size() == 3);
        auto& sa = childWithId(source, aId);
        auto& sb = childWithId(source, bId);
        auto& sc = childWithId(source, cId);
        CHECK(d.model.cables.size() == total);
        CHECK(d.linked(sa, sb));
        CHECK(d.linked(sb, sc));
        CHECK(d.linked(sc, outside));
        if(script)
          CHECK(d.linked(sc, source));
        CHECK(d.cablesAreSound());
      };
      auto replaced = [&] {
        REQUIRE(source.asHost()->childProcesses().size() == 4);
        // Three cables inside, each with its own ends
        CHECK(d.model.cables.size() == total - inner + 3);
        CHECK(d.linked(childWithId(source, x.id().val()), childWithId(source, y.id().val())));
        CHECK(d.linked(childWithId(source, z.id().val()), childWithId(source, w.id().val())));
        CHECK(d.linked(childWithId(source, w.id().val()), childWithId(source, x.id().val())));
        // The third one is the same in both: it stays with what it is linked to
        CHECK(d.linked(childWithId(source, cId), outside));
        CHECK(outside.inlets().front()->cables().size() == 1);
        CHECK(d.cablesAreSound());
      };

      CHECK(source.presetChangesPorts(otherPreset));
      d.disp.submit(d.presetCommand(source, otherPreset));
      replaced();
      stack.undo();
      original();
      stack.redo();
      replaced();
      stack.undo();
      original();
    }
  });
}

TEST_CASE(
    "A preset without children leaves the children of a host alone",
    "[integration][js][host][preset]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto document = score::test::new_document(app);
    Doc d{*document};
    auto& host = d.js(passThrough);
    auto& outside = d.js(passThrough);
    auto& a = d.child(host, withLevel);
    auto& b = d.child(host, withLevel);
    d.cable(a, b);
    d.cable(b, outside);
    d.cable(b, host);
    const auto cables = d.model.cables.size();
    const auto before = childrenOf(host);
    auto& stack = document->commandStack();

    auto same = [&] {
      REQUIRE(allAlive(before));
      CHECK(childrenOf(host).size() == 2);
      CHECK(d.model.cables.size() == cables);
      CHECK(d.linked(a, b));
      CHECK(d.linked(b, outside));
      CHECK(d.linked(b, host));
      CHECK(d.cablesAreSound());
    };

    // Of the same script, then of another one: its ports change
    for(const QString& script : {passThrough, twoOutlets})
    {
      auto& lone = d.js(script);
      const auto preset = std::as_const(lone).savePreset();
      REQUIRE(!preset.data.contains("Children"));

      d.disp.submit(d.presetCommand(host, preset));
      CHECK(host.outlets().size() == (script == twoOutlets ? 2u : 1u));
      same();
      stack.undo();
      CHECK(host.outlets().size() == 1);
      same();
      stack.redo();
      same();
      stack.undo();
      same();
    }
  });
}

namespace
{
std::vector<int> order(const Process::ProcessModel& host)
{
  std::vector<int> ids;
  for(auto& c : host.asHost()->childProcesses())
    ids.push_back(c.id().val());
  return ids;
}
}

TEST_CASE(
    "Hosted processes keep their order through removal, undo and saving",
    "[integration][js][host]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto document = score::test::new_document(app);
    Doc d{*document};
    for(const QString& kind : {jsUuid, nodalUuid})
    {
      auto hostp = score::test::add_process(
          *document, kind, kind == jsUuid ? passThrough : QString{});
      REQUIRE(hostp);
      auto& host = *hostp;
      std::vector<int> created;
      for(int i = 0; i < 6; i++)
        created.push_back(d.child(host, passThrough).id().val());
      REQUIRE(order(host) == created);
      auto& stack = document->commandStack();

      // The first, one in the middle, then two at once
      for(int index : {0, 3})
      {
        REQUIRE(d.remove(
            Selection{&childWithId(host, created[index])}, score::RemovalLinks::Disconnect));
        REQUIRE(order(host).size() == 5);
        stack.undo();
        CHECK(order(host) == created);
      }
      REQUIRE(d.remove(
          Selection{&childWithId(host, created[1]), &childWithId(host, created[4])},
          score::RemovalLinks::Disconnect));
      REQUIRE(order(host).size() == 4);
      stack.undo();
      CHECK(order(host) == created);

      // Moved out to the interval and back
      auto out = new Scenario::Command::ReparentProcess{
          childWithId(host, created[2]), d.base, std::nullopt};
      d.disp.submit(out);
      REQUIRE(order(host).size() == 5);
      stack.undo();
      CHECK(order(host) == created);
    }

    // Saved and loaded: the same order
    std::vector<std::vector<int>> orders;
    for(auto& p : d.base.processes)
      if(p.asHost())
        orders.push_back(order(p));
    auto copy = score::test::reload_via_json(app, *document, QStringLiteral("host-order"));
    REQUIRE(copy);
    std::vector<std::vector<int>> loaded;
    for(auto& p : score::test::base_interval(*copy).processes)
      if(p.asHost())
        loaded.push_back(order(p));
    CHECK(loaded == orders);
  });
}

namespace
{
struct ProcessRow
{
  Id<Process::ProcessModel> id;
  QString name;
  score::ColorRef color;
};

ProcessRow namedRow(Process::ProcessModel& proc, const QString& name, score::ColorRef color)
{
  proc.metadata().setName(name);
  proc.metadata().setColor(color);
  return {proc.id(), name, color};
}

//! Read the object tree anew: removal and undo replace the process, not its id.
void checkRows(
    const Doc& d, const Process::ProcessModel* host, int first,
    std::initializer_list<ProcessRow> expected)
{
  Scenario::ObjectItemModel tree{d.ctx, nullptr};
  tree.setSelected({&d.base});
  auto parent = tree.index(0, 0, {});
  REQUIRE(parent.isValid());
  if(host)
  {
    parent = tree.index(d.base.processes.map().position(host->id()), 0, parent);
    REQUIRE(parent.isValid());
  }
  const auto& group = host ? host->asHost()->childProcesses() : d.base.processes;
  REQUIRE(tree.rowCount(parent) == first + int(expected.size()));
  REQUIRE(int(group.size()) == tree.rowCount(parent));
  for(const auto& row : expected)
  {
    CAPTURE(first, row.name);
    REQUIRE(group.find(row.id) != group.end());
    const auto& proc = group.at(row.id);
    const auto index = tree.index(first, 0, parent);
    CHECK(group.map().position(row.id) == first);
    CHECK(index.internalPointer() == static_cast<const QObject*>(&proc));
    CHECK(index.data(Qt::DisplayRole).toString() == row.name);
    CHECK(proc.metadata().getName() == row.name);
    CHECK(proc.metadata().getColor() == row.color);
    ++first;
  }
}

void exerciseCommand(
    Doc& d, std::unique_ptr<score::Command> cmd, bool replay, const auto& check)
{
  check(false);
  if(replay)
  {
    const auto bytes = DataStreamReader::marshall(score::CommandData{*cmd});
    const auto saved = DataStreamWriter::unmarshall<score::CommandData>(bytes);
    cmd.reset(d.ctx.app.instantiateUndoCommand(saved));
    REQUIRE(cmd);
  }
  auto& stack = d.doc.commandStack();
  const int before = stack.currentIndex();
  d.disp.submit(std::move(cmd));
  REQUIRE(stack.currentIndex() == before + 1);
  check(true);
  stack.undo();
  REQUIRE(stack.currentIndex() == before);
  check(false);
  stack.redo();
  REQUIRE(stack.currentIndex() == before + 1);
  check(true);
}
}

TEST_CASE(
    "Moving a child out and back restores its color and row from command bytes",
    "[integration][js][host][undo][command-bytes]")
{
  const bool replay = GENERATE(false, true);
  CAPTURE(replay);
  score::test::run_in_gui_app([replay](const score::GUIApplicationContext& app) {
    Doc d{*score::test::new_document(app)};
    d.base.metadata().setColor(&score::Skin::Base4);
    const int first = int(d.base.processes.size());
    auto& host = d.js(passThrough);
    const auto rack = namedRow(host, "Rack", &score::Skin::Base4);
    const auto left = namedRow(d.child(host, passThrough), "Left", &score::Skin::Emphasis1);
    auto& child = d.child(host, passThrough);
    const auto middle = namedRow(child, "Middle", &score::Skin::Warn1);
    const auto right = namedRow(d.child(host, passThrough), "Right", &score::Skin::Emphasis3);
    auto cmd = std::make_unique<Scenario::Command::ReparentProcess>(child, d.base, std::nullopt);
    const ProcessRow moved{cmd->newProcessId(), middle.name, &score::Skin::Base4};
    exerciseCommand(d, std::move(cmd), replay, [&](bool out) {
      if(out)
      {
        checkRows(d, &host, 0, {left, right});
        checkRows(d, nullptr, first, {rack, moved});
      }
      else
      {
        checkRows(d, &host, 0, {left, middle, right});
        checkRows(d, nullptr, first, {rack});
      }
    });
  });
}

TEST_CASE(
    "Removing a process from an interval restores its middle row from command bytes",
    "[integration][js][host][undo][command-bytes]")
{
  const bool replay = GENERATE(false, true);
  CAPTURE(replay);
  score::test::run_in_gui_app([replay](const score::GUIApplicationContext& app) {
    Doc d{*score::test::new_document(app)};
    d.base.metadata().setColor(&score::Skin::Base4);
    const int first = int(d.base.processes.size());
    const auto left = namedRow(d.js(passThrough), "Left", &score::Skin::Emphasis1);
    const auto middle = namedRow(d.js(passThrough), "Middle", &score::Skin::Warn1);
    const auto right = namedRow(d.js(passThrough), "Right", &score::Skin::Emphasis3);
    auto cmd = std::make_unique<Scenario::Command::RemoveProcessFromInterval>(
        d.base, middle.id);
    exerciseCommand(d, std::move(cmd), replay, [&](bool removed) {
      if(removed)
        checkRows(d, nullptr, first, {left, right});
      else
        checkRows(d, nullptr, first, {left, middle, right});
    });
  });
}

TEST_CASE("A process keeps its name when it moves", "[integration][js][host][move]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    using Scenario::Command::ReparentProcess;
    auto document = score::test::new_document(app);
    Doc d{*document};
    auto& stack = document->commandStack();
    auto& host = *score::test::add_process(*document, nodalUuid, {});
    d.child(host, passThrough);
    for(int i = 0; i < 2; i++)
      score::test::add_process(*document, jsUuid, passThrough);
    auto& moved = *score::test::add_process(*document, jsUuid, passThrough);
    const auto title = moved.prettyName();
    const auto name = moved.metadata().getName();
    const auto id = moved.id();

    d.disp.submit(new ReparentProcess{moved, host, QPointF{40., 50.}});
    REQUIRE(moved.parent() == &host);
    REQUIRE(moved.id() != id);
    CHECK(moved.prettyName() == title);
    CHECK(moved.metadata().getName() == name);

    d.disp.submit(new ReparentProcess{moved, d.base, std::nullopt});
    CHECK(moved.prettyName() == title);
    stack.undo();
    stack.undo();
    REQUIRE(moved.parent() == &d.base);
    CHECK(moved.prettyName() == title);
    stack.redo();
    CHECK(moved.prettyName() == title);

    // One there has the name already.
    auto& other = *score::test::add_process(*document, jsUuid, passThrough);
    other.metadata().setName(name);
    const auto taken = other.metadata().getName();
    d.disp.submit(new ReparentProcess{other, host, QPointF{140., 50.}});
    REQUIRE(other.parent() == &host);
    CHECK(other.metadata().getName() != name);
    CHECK(other.prettyName() != title);
    stack.undo();
    CHECK(other.metadata().getName() == taken);
  });
}

TEST_CASE("Pasting nothing in a host is not an undo step", "[integration][js][host][paste]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto document = score::test::new_document(app);
    Doc d{*document};
    auto& host = d.js(passThrough);
    auto& a = d.child(host, passThrough);
    d.ctx.selectionStack.pushNewSelection(Selection{&a});
    const auto steps = document->commandStack().undoable().size();

    QMimeData mime;
    mime.setData("text/plain", R"({"Processes":[],"Cables":[]})");
    d.paste(mime);
    CHECK(document->commandStack().undoable().size() == steps);
    CHECK(host.asHost()->childProcesses().size() == 1);
  });
}

TEST_CASE(
    "A process moved onto a cable leaves its box where it is",
    "[integration][js][host]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto document = score::test::new_document(app);
    Doc d{*document};
    auto& x = d.js(passThrough);
    auto& y = d.js(passThrough);
    d.cable(x, y);

    // A box of the scenario with one process
    auto& scenario = score::test::base_scenario(*document);
    auto create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
        scenario, scenario.states.begin()->id(), TimeVal::fromMsecs(10000), 0.1, false};
    const auto boxId = create->createdInterval();
    d.disp.submit(create);
    auto& box = scenario.interval(boxId);
    auto add = new Scenario::Command::AddOnlyProcessToInterval{
        box, UuidKey<Process::ProcessModel>::fromString(jsUuid), passThrough, QPointF{}};
    const auto procId = add->processId();
    d.disp.submit(add);
    auto& proc = box.processes.at(procId);

    const auto boxes = scenario.intervals.size();
    const auto steps = document->commandStack().undoable().size();
    auto pres
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *document);
    REQUIRE(pres);
    Scenario::moveProcessInCable(pres->context(), d.model, proc, *d.model.cables.begin());

    CHECK(scenario.intervals.size() == boxes);
    CHECK(box.processes.empty());
    CHECK(document->commandStack().undoable().size() == steps + 1);
    Process::ProcessModel* moved{};
    for(auto& p : d.base.processes)
      if(&p != &x && &p != &y && p.concreteKey() == x.concreteKey())
        moved = &p;
    REQUIRE(moved);
    CHECK(d.linked(x, *moved));
    CHECK(d.linked(*moved, y));

    document->commandStack().undo();
    CHECK(scenario.intervals.size() == boxes);
    CHECK(d.linked(x, y));
    CHECK(d.cablesAreSound());
  });
}

TEST_CASE(
    "A host dropped on a cable that ends in it stays where it is",
    "[integration][js][host]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto document = score::test::new_document(app);
    Doc d{*document};
    auto& x = d.js(passThrough);

    // In another box, a host with a child, cabled to a process of the root
    auto& scenario = score::test::base_scenario(*document);
    auto create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
        scenario, scenario.states.begin()->id(), TimeVal::fromMsecs(10000), 0.1, false};
    const auto boxId = create->createdInterval();
    d.disp.submit(create);
    auto& box = scenario.interval(boxId);
    auto add = new Scenario::Command::AddOnlyProcessToInterval{
        box, UuidKey<Process::ProcessModel>::fromString(jsUuid), passThrough, QPointF{}};
    const auto hostId = add->processId();
    d.disp.submit(add);
    auto& host = box.processes.at(hostId);
    auto& child = d.child(host, passThrough);
    auto pres
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *document);
    REQUIRE(pres);

    const auto check = [&](const Process::ProcessModel& from, const Process::ProcessModel& to) {
      d.cable(from, to);
      REQUIRE(d.model.cables.size() == 1);
      const auto steps = document->commandStack().undoable().size();
      CHECK_FALSE(Scenario::canInsertProcessInCable(
          pres->context(), host, *d.model.cables.begin()));
      Scenario::moveProcessInCable(
          pres->context(), d.model, host, *d.model.cables.begin());
      CHECK(host.parent() == &box);
      CHECK(d.linked(from, to));
      CHECK(d.cablesAreSound());
      CHECK(document->commandStack().undoable().size() == steps);
      document->commandStack().undo();
      REQUIRE(d.model.cables.empty());
    };
    check(x, child);
    check(child, x);
  });
}

TEST_CASE(
    "What enters a host lasts as the interval it is in",
    "[integration][js][host]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto document = score::test::new_document(app);
    Doc d{*document};
    auto host = score::test::add_process(*document, nodalUuid, {});
    REQUIRE(host);
    d.base.duration.setDefaultDuration(TimeVal::fromMsecs(20000));
    const auto whole = d.base.duration.defaultDuration();
    // Saved by score 3.9: the interval was resized, not the Nodal process
    host->setDuration(TimeVal::fromMsecs(5000));

    auto& created = d.child(*host, passThrough);
    CHECK(created.duration() == whole);

    auto& p = d.js(passThrough);
    p.setDuration(whole);
    auto move = new Scenario::Command::ReparentProcess{p, *host, std::nullopt};
    const auto id = move->newProcessId();
    d.disp.submit(move);
    CHECK(host->asHost()->childProcesses().at(id).duration() == whole);

    auto mime = d.copy(created);
    REQUIRE(d.paste(*mime));
    for(auto& c : host->asHost()->childProcesses())
      CHECK(c.duration() == whole);
  });
}

namespace
{
bool dropIn(
    const score::DocumentContext& ctx, const Scenario::IntervalModel& itv, QPointF pos,
    const QMimeData& mime)
{
  return ctx.app.interfaces<Scenario::IntervalDropHandlerList>().drop(
      ctx, itv, pos, mime);
}

//! A box made in the void for a process, as a drop on the timeline makes it
Scenario::IntervalModel& boxInTheVoid(Doc& d, const QString& name)
{
  auto& scenario = score::test::base_scenario(d.doc);
  Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, d.ctx};
  auto& box = m.createBox(
      scenario, TimeVal::fromMsecs(3000), TimeVal::fromMsecs(8000), 0.5);
  Scenario::addStartOnPlayTrigger(m, Scenario::startTimeSync(box, scenario));
  auto proc = m.createProcess(
      box, UuidKey<Process::ProcessModel>::fromString(jsUuid), passThrough, QPointF{});
  REQUIRE(proc);
  if(!name.isEmpty())
  {
    m.submit(new Scenario::Command::ChangeElementName{*proc, name});
    m.submit(new Scenario::Command::ChangeElementName{box, name});
  }
  m.commit();
  return box;
}
}

TEST_CASE(
    "A moved process is the selection, and nothing else looks selected",
    "[integration][js][host][selection]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto document = score::test::new_document(app);
    Doc d{*document};
    auto& stack = d.ctx.selectionStack;
    auto& host = d.js(passThrough);
    auto& other = d.js(passThrough);
    auto& moved = d.child(host, passThrough);

    // By the command alone: it leaves the selection, and shows it
    stack.pushNewSelection(Selection{&moved});
    REQUIRE(moved.selection.get());
    d.disp.submit(new Scenario::Command::ReparentProcess{moved, d.base, std::nullopt});
    CHECK_FALSE(stack.currentSelection().contains(&moved));
    CHECK_FALSE(moved.selection.get());
    document->commandStack().undo();
    CHECK_FALSE(moved.selection.get());

    // By a drop: out of the host
    stack.pushNewSelection(Selection{&moved});
    REQUIRE(dropIn(
        d.ctx, d.base, QPointF{}, *score::test::process_drag(moved)));
    REQUIRE(moved.parent() == &d.base);
    CHECK(stack.currentSelection() == Selection{&moved});
    CHECK(moved.selection.get());
    stack.pushNewSelection(Selection{&other});
    CHECK_FALSE(moved.selection.get());
    CHECK(other.selection.get());

    // From a box to another
    auto& box = boxInTheVoid(d, {});
    REQUIRE(dropIn(
        d.ctx, box, QPointF{}, *score::test::process_drag(moved)));
    REQUIRE(moved.parent() == &box);
    CHECK(stack.currentSelection() == Selection{&moved});
    CHECK(moved.selection.get());
    CHECK_FALSE(other.selection.get());

    // Taking it back
    document->commandStack().undo();
    REQUIRE(moved.parent() == &d.base);
    CHECK(moved.selection.get() == stack.currentSelection().contains(&moved));
  });
}

TEST_CASE(
    "A box left empty goes away when its process was dragged by the slot",
    "[integration][scenario][drop]")
{
  using namespace Scenario;
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto document = score::test::new_document(app);
    Doc d{*document};
    auto& scenario = score::test::base_scenario(*document);

    // Whether the box is still there once its only process is dropped elsewhere
    const auto stays = [&](IntervalModel& box, bool slot) {
      const auto states = scenario.states.size();
      const bool res = score::test::box_stays(
          *document, box, slot,
          [&](const QMimeData& mime) { return dropIn(d.ctx, d.base, QPointF{}, mime); });
      CHECK(scenario.states.size() == states);
      return res;
    };

    for(const QString& name : {QString{}, QStringLiteral("Slow sine")})
    {
      CHECK(stays(boxInTheVoid(d, name), false));
      CHECK_FALSE(stays(boxInTheVoid(d, name), true));
    }

    // Whatever is written in the box or in the syncs
    {
      auto& box = boxInTheVoid(d, {});
      box.metadata().setComment("slowly");
      box.duration.setSpeed(0.5);
      endTimeSync(box, scenario).setActive(true);
      CHECK(stays(box, false));
      CHECK_FALSE(stays(box, true));
    }

    // But not what its end does, nor what follows
    {
      auto& box = boxInTheVoid(d, {});
      d.disp.submit(new Command::AddMessagesToState{
          endState(box, scenario),
          {{State::AddressAccessor{*State::parseAddress("dev:/a")}, 1.f}}});
      REQUIRE_FALSE(endState(box, scenario).empty());
      CHECK(stays(box, true));
    }
    {
      auto& box = boxInTheVoid(d, {});
      d.disp.submit(new Command::CreateInterval_State_Event_TimeSync{
          scenario, endState(box, scenario).id(), TimeVal::fromMsecs(20000), 0.5, false});
      REQUIRE(endState(box, scenario).nextInterval());
      CHECK(stays(box, true));
    }

    // Two processes: the box is not empty
    auto& box = boxInTheVoid(d, {});
    d.disp.submit(new Command::AddOnlyProcessToInterval{
        box, UuidKey<Process::ProcessModel>::fromString(jsUuid), passThrough, QPointF{}});
    REQUIRE(dropIn(
        d.ctx, d.base, QPointF{},
        *score::test::process_drag(*box.processes.begin(), true)));
    CHECK(box.processes.size() == 1);
  });
}
