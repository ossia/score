// What the inspector shows for a process is made in the inspector: no window of
// its own shows on the desktop, be it for one frame.

#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/LaneSeam.hpp>
#include <EffectSequencer/Model.hpp>
#include <NoteRack/Commands/NoteRackCommands.hpp>
#include <NoteRack/Process.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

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
