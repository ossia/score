// Integration test for a property command (rename) + undo/redo. Renaming an
// interval only touches metadata, so it runs headless.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Port.hpp>

#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/ModelMetadata.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <QObject>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

TEST_CASE("Renaming the base interval is undoable", "[integration][command][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);

    auto& interval
        = static_cast<Scenario::ScenarioDocumentModel&>(doc->model().modelDelegate())
              .baseInterval();

    const QString original = interval.metadata().getName();
    const QString renamed = QStringLiteral("Test Interval");
    REQUIRE(original != renamed);

    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit<Scenario::Command::ChangeElementName<Scenario::IntervalModel>>(
        interval, renamed);
    CHECK(interval.metadata().getName() == renamed);

    score::CommandStack& stack = doc->commandStack();
    REQUIRE(stack.canUndo());
    stack.undo();
    CHECK(interval.metadata().getName() == original);

    stack.redo();
    CHECK(interval.metadata().getName() == renamed);
  });
}

TEST_CASE("Undoing a rename gives its automatic name back", "[integration][command][undo]")
{
  // In the inspector of the process, or in the object tree
  const bool inspector = GENERATE(false, true);
  score::test::run_in_app([inspector](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    // An automation
    auto* process = score::test::add_process(
        *doc, QStringLiteral("d2a67bd8-5d3f-404e-b6e9-e350cf2a833f"), {});
    REQUIRE(process);
    auto& meta = process->metadata();
    const QString original = meta.getName();
    REQUIRE(!meta.touchedName());
    // Its title is not its name then
    REQUIRE(!process->outlets().empty());
    process->outlets()[0]->setAddress(*State::parseAddressAccessor("dev:/a"));
    REQUIRE(process->prettyName() != original);

    // What a node or a layer writes
    QString shown;
    QObject::connect(
        &meta, &score::ModelMetadata::NameChanged, process,
        [&] { shown = meta.touchedName() ? meta.getName() : process->prettyName(); });
    const auto rename = [&](const QString& name) {
      CommandDispatcher<> disp{doc->context().commandStack};
      if(inspector)
        disp.submit<Process::RenameProcess>(*process, name);
      else
        disp.submit<Scenario::Command::ChangeElementName<Process::ProcessModel>>(
            *process, name);
    };

    auto& stack = doc->commandStack();
    rename("Colours");
    CHECK(shown == "Colours");
    rename("Lights");
    stack.undo();
    CHECK(shown == "Colours");
    stack.undo();
    CHECK(meta.getName() == original);
    CHECK(!meta.touchedName());
    CHECK(shown == process->prettyName());
    stack.redo();
    CHECK(meta.touchedName());
    CHECK(shown == "Colours");
  });
}

TEST_CASE(
    "The saved form of a rename knows that the name was automatic",
    "[integration][command][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* process = score::test::add_process(
        *doc, QStringLiteral("d2a67bd8-5d3f-404e-b6e9-e350cf2a833f"), {});
    REQUIRE(process);
    auto& meta = process->metadata();
    const QString original = meta.getName();
    REQUIRE(!meta.touchedName());

    const Process::RenameProcess rename{*process, QStringLiteral("Colours")};
    const std::unique_ptr<score::Command> copy{
        ctx.components.instantiateUndoCommand(score::CommandData{rename})};
    REQUIRE(copy);
    copy->redo(doc->context());
    CHECK(meta.getName() == "Colours");
    CHECK(meta.touchedName());
    copy->undo(doc->context());
    CHECK(meta.getName() == original);
    CHECK(!meta.touchedName());
  });
}
