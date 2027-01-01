// What the inspector shows for a process is made in the inspector: no window of
// its own shows on the desktop, be it for one frame.

#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/LaneSeam.hpp>
#include <EffectSequencer/Model.hpp>
#include <NoteRack/Commands/NoteRackCommands.hpp>
#include <NoteRack/Process.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#if defined(SCORE_TEST_HAS_CLIPS)
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Clips/Track/TrackModel.hpp>
#endif

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/selection/Selectable.hpp>
#include <score/selection/SelectionStack.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <ossia/detail/flat_map.hpp>
#include <QApplication>
#include <QWidget>


#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

namespace
{
struct WindowWatcher final : QObject
{
  WindowWatcher() { qApp->installEventFilter(this); }

  bool eventFilter(QObject* obj, QEvent* ev) override
  {
    if(ev->type() == QEvent::Show)
      if(auto w = qobject_cast<QWidget*>(obj); w && w->isWindow())
        shown.push_back(
            QString{"%1 %2"}.arg(w->metaObject()->className(), w->objectName()));
    return false;
  }

  QStringList shown;
};
}

TEST_CASE(
    "Selecting a process shows no window of its own", "[integration][gui][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    score::test::settle();
    auto& stack = doc->context().selectionStack;
    const auto select = [&](Process::ProcessModel& proc) {
      stack.pushNewSelection({});
      score::test::settle();
      WindowWatcher watcher;
      stack.pushNewSelection({&proc});
      score::test::settle();
      CHECK(watcher.shown.join(", ").toStdString() == "");
    };

    int tried = 0;
    for(const auto& factory : ctx.interfaces<Process::ProcessFactoryList>())
    {
      const auto flags = factory.flags();
      if(!(flags & Process::ProcessFlags::SupportsTemporal)
         || (flags & Process::ProcessFlags::RequiresCustomData))
        continue;
      const auto uuid = score::uuids::toByteArray(factory.concreteKey().impl());
      INFO(factory.prettyName().toStdString());
      auto* proc = score::test::add_process(*doc, QString::fromLatin1(uuid), {});
      if(!proc)
        continue;
      tried++;
      select(*proc);

      // With what their inspector is about
      if(auto s = qobject_cast<EffectSequencer::Model*>(proc))
      {
        REQUIRE(EffectSequencer::addLane(
            *s, -1, EffectSequencer::laneGraphKey(), {}, doc->context()));
        select(*proc);
      }
      else if(auto rack = qobject_cast<NoteRack::Model*>(proc))
      {
        REQUIRE(NoteRack::addPad(*rack, -1, 36, doc->context()));
        select(*proc);
      }
    }
    CHECK(tried > 10);
  });
}

#if defined(SCORE_TEST_HAS_CLIPS)
TEST_CASE(
    "Selecting any object of a score shows no window of its own",
    "[integration][gui][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& root = score::test::base_interval(*doc);
    auto& scenar = score::test::base_scenario(*doc);
    const auto add = [&](const auto& key) -> Process::ProcessModel& {
      auto* p = score::test::add_process(
          *doc, QString::fromLatin1(score::uuids::toByteArray(key.impl())), {});
      REQUIRE(p);
      return *p;
    };

    // Boxes, a trigger, a condition, messages
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, dc};
      auto& from = m.createState(scenar, scenar.startEvent().id(), 0.2);
      auto& box
          = m.createIntervalAfter(scenar, from.id(), {TimeVal::fromMsecs(2000), 0.2});
      const auto end = box.endState();
      m.createIntervalAfter(scenar, end, {TimeVal::fromMsecs(4000), 0.2});
      m.addMessages(
          scenar.state(end),
          {State::Message{State::AddressAccessor{State::Address{"dev", {"a"}}}, 1.f}});
      m.commit();
      const_cast<Scenario::TimeSyncModel&>(
          Scenario::parentTimeSync(scenar.state(end), scenar))
          .setActive(true);
    }
    // Clips and scenes, a lane, a pad, a port, a cable
    auto& track = static_cast<Clips::Track::Model&>(
        add(Metadata<ConcreteKey_k, Clips::Track::Model>::get()));
    {
      Clips::EditBuilder edit{dc};
      edit.create(track, TimeVal::zero(), TimeVal::fromMsecs(1000.));
      edit.create(track, TimeVal::fromMsecs(2000.), TimeVal::fromMsecs(1000.));
      CommandDispatcher<>{dc.commandStack}.submit(
          new Clips::Command::AddClips{edit.finish()});
    }
    auto& launcher = static_cast<Clips::Launcher::Model&>(
        add(Metadata<ConcreteKey_k, Clips::Launcher::Model>::get()));
    {
      Scenario::Command::Macro m{new Clips::Command::EditLauncher, dc};
      Clips::Launcher::Grid g{m, launcher};
      for(int i = 0; i < 2; i++)
      {
        const auto [lane, scene] = g.cell({i, i});
        g.edit.create(launcher, lane, scene, TimeVal::fromMsecs(2000.));
      }
      m.submit(new Clips::Command::AddClips{g.edit.finish()});
      m.commit();
    }
    auto& seq = static_cast<EffectSequencer::Model&>(
        add(Metadata<ConcreteKey_k, EffectSequencer::Model>::get()));
    REQUIRE(EffectSequencer::addLane(
        seq, -1, EffectSequencer::laneGraphKey(), {}, dc));
    auto& rack = static_cast<NoteRack::Model&>(
        add(Metadata<ConcreteKey_k, NoteRack::Model>::get()));
    REQUIRE(NoteRack::addPad(rack, -1, 36, dc));
    {
      auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, dc};
      REQUIRE(!scenar.outlets().empty());
      REQUIRE(!scenar.inlets().empty());
      m.createCable(
          sm, *scenar.outlets().front(), *scenar.inlets().front(),
          Process::CableType::ImmediateGlutton);
      m.commit();
    }
    score::test::settle();

    auto& stack = dc.selectionStack;
    ossia::flat_map<QString, int> kinds;
    QStringList windows;
    const auto objects = doc->model().findChildren<IdentifiedObjectAbstract*>();
    for(const QPointer<IdentifiedObjectAbstract> obj : objects)
    {
      if(!obj
         || !obj->findChild<Selectable*>(QString{}, Qt::FindDirectChildrenOnly))
        continue;
      const QString kind = obj->metaObject()->className();
      // Some of each are enough
      if(kinds[kind]++ >= 4)
        continue;
      WindowWatcher watcher;
      stack.pushNewSelection({obj.data()});
      score::test::settle();
      stack.pushNewSelection({});
      score::test::settle();
      if(!watcher.shown.empty())
        windows.push_back(kind + ": " + watcher.shown.join(", "));
    }
    // Several at once have an inspector of their own
    {
      WindowWatcher watcher;
      Selection sel;
      for(auto& c : track.clips)
        sel.append(c);
      stack.pushNewSelection(sel);
      score::test::settle();
      if(!watcher.shown.empty())
        windows.push_back("clips: " + watcher.shown.join(", "));
    }
    for(const char* kind :
        {"Scenario::IntervalModel", "Scenario::StateModel", "Scenario::EventModel",
         "Scenario::TimeSyncModel", "Clips::TrackClip",
         "Clips::LauncherClip", "Process::Cable"})
    {
      CAPTURE(kind);
      CHECK(kinds[kind] > 0);
    }
    CHECK(windows.join("\n").toStdString() == "");
  });
}
#endif
