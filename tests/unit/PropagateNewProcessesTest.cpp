// The "Propagate new processes" audio setting: the processes created while it
// is off do not propagate their audio. The processes of a document keep what
// they were saved with.

#include <Process/Dataflow/Port.hpp>
#include <Process/ProcessList.hpp>
#include <Process/PropagationSettings.hpp>

#include <Audio/Settings/Model.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <QPointF>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

namespace
{
Scenario::IntervalModel& baseInterval(score::Document& doc)
{
  return static_cast<Scenario::ScenarioDocumentModel&>(doc.model().modelDelegate())
      .baseInterval();
}

Process::ProcessModel& addSound(score::Document& doc)
{
  auto& itv = baseInterval(doc);
  auto key = Metadata<ConcreteKey_k, Media::Sound::ProcessModel>::get();
  auto& factories = doc.context().app.interfaces<Process::ProcessFactoryList>();
  auto* factory = factories.get(key);
  REQUIRE(factory);
  CommandDispatcher<>{doc.context().commandStack}
      .submit<Scenario::Command::AddOnlyProcessToInterval>(
          itv, key, factory->customConstructionData(), QPointF{});
  Process::ProcessModel* last{};
  for(auto& p : itv.processes)
    if(p.concreteKey() == key)
      last = &p;
  REQUIRE(last);
  return *last;
}

bool propagates(const Process::ProcessModel& proc)
{
  for(auto* outlet : proc.outlets())
    if(auto* audio = qobject_cast<Process::AudioOutlet*>(outlet))
      return audio->propagate();
  FAIL("no audio outlet");
  return false;
}
}

TEST_CASE("New processes follow the Propagate new processes setting", "[audio][settings]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto& settings = ctx.settings<Audio::Settings::Model>();
    const bool saved = settings.getPropagateNewProcesses();
    struct Restore
    {
      Audio::Settings::Model& m;
      bool v;
      ~Restore() { m.setPropagateNewProcesses(v); }
    } restore{settings, saved};

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);

    settings.setPropagateNewProcesses(true);
    CHECK(Process::propagateNewProcesses());
    auto& first = addSound(*doc);
    CHECK(propagates(first));

    settings.setPropagateNewProcesses(false);
    CHECK(!Process::propagateNewProcesses());
    auto& second = addSound(*doc);
    CHECK(!propagates(second));

    SECTION("an undone and redone creation keeps it")
    {
      const auto id = second.id();
      doc->commandStack().undo();
      doc->commandStack().redo();
      auto& itv = baseInterval(*doc);
      REQUIRE(itv.processes.find(id) != itv.processes.end());
      CHECK(!propagates(itv.processes.at(id)));
    }

    SECTION("a saved process keeps its own state")
    {
      auto* reloaded = score::test::reload_via_bytes(ctx, *doc);
      REQUIRE(reloaded);
      auto& itv = baseInterval(*reloaded);
      REQUIRE(itv.processes.find(first.id()) != itv.processes.end());
      CHECK(propagates(itv.processes.at(first.id())));
      CHECK(!propagates(itv.processes.at(second.id())));
    }
  });
}
