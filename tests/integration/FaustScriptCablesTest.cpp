// A Faust program edited so that one of its ports is rebuilt as another
// object (a slider that becomes a knob) keeps that port's cables: the cable
// follows the new port, and no port lists a cable the document does not have.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Scenario/Commands/LoadPresetCommand.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Faust/Commands.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Execution/ExecutionController.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Execution/ProcessComponent.hpp>

#include <score/model/ComponentUtils.hpp>
#include <score_test/Played.hpp>
#include <score_test/Recording.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

namespace
{
const QString faust_uuid = QStringLiteral("5354c61a-1649-4f59-b952-5c2f1b79c1bd");

void requireConsistentCables(
    const Scenario::ScenarioDocumentModel& sm,
    std::initializer_list<const Process::ProcessModel*> procs,
    const score::DocumentContext& ctx)
{
  for(auto* proc : procs)
  {
    auto check = [&](const Process::Port& port) {
      for(auto& path : port.cables())
      {
        INFO("port " << port.name().toStdString());
        auto* c = path.try_find(ctx);
        REQUIRE(c != nullptr);
        const bool is_end = c->source().try_find(ctx) == &port
                            || c->sink().try_find(ctx) == &port;
        CHECK(is_end);
      }
    };
    for(auto* p : proc->inlets())
      check(*p);
    for(auto* p : proc->outlets())
      check(*p);
  }
  for(auto& c : sm.cables)
  {
    auto* src = c.source().try_find(ctx);
    auto* snk = c.sink().try_find(ctx);
    REQUIRE(src);
    REQUIRE(snk);
    auto lists = [&](const Process::Port& p) {
      return ossia::any_of(p.cables(), [&](auto& path) {
        return path.unsafePath().vec().back().id() == c.id().val();
      });
    };
    CHECK(lists(*src));
    CHECK(lists(*snk));
  }
}
}

TEST_CASE(
    "A Faust port rebuilt by a program edit keeps its cables",
    "[integration][faust][cable]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* src = score::test::add_process(
        *doc, faust_uuid, QStringLiteral("process = hbargraph(\"level\", 0, 1);"));
    if(!src)
      SKIP("the Faust plug-in is not in this build");
    auto* fx = score::test::add_process(
        *doc, faust_uuid,
        QStringLiteral("process = _ * hslider(\"gain\", 0.5, 0, 1, 0.01);"));
    REQUIRE(fx);
    auto& faust = static_cast<Faust::FaustEffectModel&>(*fx);

    REQUIRE(src->outlets().size() == 2);
    REQUIRE(fx->inlets().size() == 2);
    const Process::Outlet& level = *src->outlets()[1];
    const auto* slider = fx->inlets()[1];
    REQUIRE(level.type() == slider->type());

    auto& dc = doc->context();
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    CommandDispatcher<> disp{dc.commandStack};

    const auto cable_id = getStrongId(sm.cables);
    disp.submit(new Dataflow::CreateCable{
        sm, cable_id, Process::CableType::ImmediateGlutton, level, *slider});
    REQUIRE(sm.cables.find(cable_id) != sm.cables.end());

    // The same control, now drawn as a knob: a new port object with another id.
    disp.submit(new Faust::EditScript{
        faust,
        QStringLiteral("process = _ * hslider(\"gain[style:knob]\", 0.5, 0, 1, 0.01);"),
        dc});
    REQUIRE(fx->inlets().size() == 2);
    const auto* knob = fx->inlets()[1];
    REQUIRE(knob != slider);
    REQUIRE(knob->id() != slider->id());

    requireConsistentCables(sm, {src, fx}, dc);
    {
      auto it = sm.cables.find(cable_id);
      REQUIRE(it != sm.cables.end());
      CHECK(it->source().try_find(dc) == &level);
      CHECK(it->sink().try_find(dc) == knob);
    }

    // A new cable to the knob gets a fresh id and lands on both ends.
    const auto second_id = getStrongId(sm.cables);
    disp.submit(new Dataflow::CreateCable{
        sm, second_id, Process::CableType::ImmediateGlutton, *src->outlets()[0],
        *fx->inlets()[0]});
    disp.submit(new Dataflow::CreateCable{
        sm, getStrongId(sm.cables), Process::CableType::ImmediateGlutton, level, *knob});
    requireConsistentCables(sm, {src, fx}, dc);
    CHECK(knob->cables().size() == 2);

    // Back to before the program edit: the slider has its cable again.
    auto& stack = doc->commandStack();
    stack.undo();
    stack.undo();
    stack.undo();
    REQUIRE(fx->inlets().size() == 2);
    requireConsistentCables(sm, {src, fx}, dc);
    {
      auto it = sm.cables.find(cable_id);
      REQUIRE(it != sm.cables.end());
      CHECK(it->sink().try_find(dc) == fx->inlets()[1]);
      CHECK(fx->inlets()[1]->cables().size() == 1);
    }

    stack.redo();
    requireConsistentCables(sm, {src, fx}, dc);
    {
      auto it = sm.cables.find(cable_id);
      REQUIRE(it != sm.cables.end());
      CHECK(it->sink().try_find(dc) == fx->inlets()[1]);
    }
  });
}

TEST_CASE(
    "A muted process stays muted when a program edit replaces its node",
    "[integration][faust][mute]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* fx = score::test::add_process(
        *doc, faust_uuid, QStringLiteral("process = _ * 0.5;"));
    if(!fx)
      SKIP("the Faust plug-in is not in this build");
    auto& faust = static_cast<Faust::FaustEffectModel&>(*fx);
    auto& dc = doc->context();
    CommandDispatcher<> disp{dc.commandStack};
    disp.submit(new Process::SetProcessMuted{*fx, true});

    auto& engine = ctx.guiApplicationPlugin<Engine::ApplicationPlugin>();
    auto& exec = dc.plugin<Execution::DocumentPlugin>();
    engine.execution().request_play_global(true);
    REQUIRE(score::test::spin_until([&] { return exec.isPlaying(); }));
    score::test::spin(300);
    auto* comp = score::findComponent<Execution::ProcessComponent>(fx->components());
    REQUIRE(comp);
    const auto before = comp->OSSIAProcess().node;
    REQUIRE(before);
    CHECK(before->muted());

    // Another program: another node, as muted
    disp.submit(new Faust::EditScript{faust, QStringLiteral("process = _ * 0.25;"), dc});
    REQUIRE(score::test::spin_until(
        [&] { return comp->OSSIAProcess().node && comp->OSSIAProcess().node != before; },
        5000));
    score::test::spin(200);
    CHECK(comp->OSSIAProcess().node->muted());
    engine.execution().request_stop();
    score::test::spin(300);
  });
}

TEST_CASE(
    "A Faust process keeps the name that the user gave when its script is edited",
    "[integration][faust][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = static_cast<Faust::FaustEffectModel*>(score::test::add_process(
        *doc, faust_uuid, QStringLiteral("process = _;")));
    if(!proc)
      SKIP("the Faust plug-in is not in this build");
    auto& meta = proc->metadata();
    const auto script = [](const char* name) {
      return QStringLiteral("declare name \"%1\";\nprocess = _ * 0.5;").arg(name);
    };
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    CommandDispatcher<> disp{dc.commandStack};
    const auto edit = [&](const char* name) {
      disp.submit(new Faust::EditScript{*proc, script(name), dc});
    };

    // Automatic: that of the script
    const QString created = meta.getName();
    const QString createdLabel = meta.getLabel();
    meta.restoreName(created, false);
    edit("First");
    CHECK(meta.getName() == "First");
    edit("Second");
    CHECK(meta.getName() == "Second");
    CHECK(meta.getLabel() == "Second");
    stack.undo();
    CHECK(meta.getName() == "First");
    stack.undo();
    CHECK(meta.getName() == created);
    CHECK(meta.getLabel() == createdLabel);
    CHECK(!meta.touchedName());
    stack.redo();
    CHECK(meta.getName() == "First");

    // Chosen by the user
    disp.submit(new Process::RenameProcess{*proc, QStringLiteral("Kick")});
    meta.setLabel("The kick");
    edit("Third");
    CHECK(meta.getName() == "Kick");
    CHECK(meta.getLabel() == "The kick");
    CHECK(meta.touchedName());
    stack.undo();
    CHECK(meta.getName() == "Kick");
    CHECK(meta.getLabel() == "The kick");
    CHECK(meta.touchedName());
  });
}

TEST_CASE("Undoing the load of a preset gives the name back", "[integration][faust][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = score::test::add_process(
        *doc, faust_uuid, QStringLiteral("declare name \"Other\";\nprocess = _;"));
    if(!proc)
      SKIP("the Faust plug-in is not in this build");
    const auto other = proc->savePreset();
    auto* fx = score::test::add_process(*doc, faust_uuid, QStringLiteral("process = _, _;"));
    REQUIRE(fx);
    auto& meta = fx->metadata();
    const QString name = meta.getName();
    const QString label = meta.getLabel();
    meta.restoreName(name, false);

    const Scenario::Command::LoadPresetCommandFactory factory;
    CommandDispatcher<>{doc->context().commandStack}.submit(
        factory.make(*fx, other, doc->context()));
    CHECK(meta.getLabel() == "Other");
    CHECK(meta.touchedName());
    doc->commandStack().undo();
    CHECK(meta.getName() == name);
    CHECK(meta.getLabel() == label);
    CHECK(!meta.touchedName());
  });
}

TEST_CASE(
    "A control moved while its process is bypassed is as set once it runs",
    "[integration][faust][bypass]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* fx = score::test::add_process(
        *doc, faust_uuid,
        QStringLiteral("process = _ * hslider(\"gain\", 0.5, 0, 1, 0.01);"));
    if(!fx)
      SKIP("the Faust plug-in is not in this build");
    REQUIRE(fx->inlets().size() == 2);
    auto& gain = *qobject_cast<Process::ControlInlet*>(fx->inlets()[1]);
    CommandDispatcher<> disp{doc->context().commandStack};

    score::test::Played play{*doc};
    auto src = play.add<score::test::source_node>();
    src->level = 0.8;
    play.feed(src, *fx->inlets()[0]);
    auto out = play.probe(*fx->outlets()[0]);
    const auto level = [&](int buffers = 20) {
      play.sync();
      play.buffers(buffers);
      return out->samples.back();
    };
    using Catch::Approx;
    CHECK(level() == Approx(0.4));
    disp.submit(new Process::SetNodeState{*fx, Process::NodeState::Bypassed});
    CHECK(level() == Approx(0.8));
    gain.setValue(0.75f);
    CHECK(level() == Approx(0.8));
    gain.setValue(0.25f);
    CHECK(level() == Approx(0.8));
    disp.submit(new Process::SetNodeState{*fx, Process::NodeState::On});
    CHECK(level() == Approx(0.2));

    // Moved while it fades
    disp.submit(new Process::SetNodeState{*fx, Process::NodeState::Bypassed});
    level(1);
    gain.setValue(0.5f);
    CHECK(level() == Approx(0.8));
    disp.submit(new Process::SetNodeState{*fx, Process::NodeState::On});
    level(1);
    CHECK(level() == Approx(0.4));
    disp.submit(new Process::SetNodeState{*fx, Process::NodeState::Bypassed});
    level();
    disp.submit(new Process::SetNodeState{*fx, Process::NodeState::On});
    level(1);
    gain.setValue(1.f);
    CHECK(level() == Approx(0.8));
  });
}
