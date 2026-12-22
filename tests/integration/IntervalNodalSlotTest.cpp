// An interval's nodal slot goes with its last node, and only then, whatever
// the slot's own list of processes says.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QThread>

#include <catch2/catch_test_macros.hpp>

namespace
{
const QString lfo_uuid = QStringLiteral("0b1b1816-c33e-4796-a16d-5aab27fe600f");

int nodalSlot(const Scenario::IntervalModel& itv)
{
  const auto& sv = itv.smallView();
  for(int i = 0; i < int(sv.size()); i++)
    if(sv[i].nodal)
      return i;
  return -1;
}

bool hasFullNodalSlot(const Scenario::IntervalModel& itv)
{
  for(const auto& slt : itv.fullView())
    if(slt.nodal)
      return true;
  return false;
}

void remove(score::Document& doc, Scenario::IntervalModel& itv, Process::ProcessModel& p)
{
  CommandDispatcher<>{doc.context().commandStack}.submit(
      new Scenario::Command::RemoveProcessFromInterval{itv, p.id()});
}
}

TEST_CASE(
    "removing the last node removes the interval's nodal slot",
    "[integration][scenario][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = score::test::base_interval(*doc);
    auto* lfo = score::test::add_process(*doc, lfo_uuid, {});
    if(!lfo)
      SKIP("LFO not built");
    const int slot = nodalSlot(itv);
    REQUIRE(slot >= 0);

    // A list that names a process the interval no longer has.
    auto sv = itv.smallView();
    sv[slot].processes.push_back(Id<Process::ProcessModel>{12345});
    itv.replaceSmallView(sv);

    remove(*doc, itv, *lfo);
    CHECK(nodalSlot(itv) == -1);
    CHECK_FALSE(hasFullNodalSlot(itv));

    doc->commandStack().undo();
    CHECK(nodalSlot(itv) >= 0);
  });
}

TEST_CASE(
    "removing a node keeps the nodal slot while others remain",
    "[integration][scenario][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = score::test::base_interval(*doc);
    auto* a = score::test::add_process(*doc, lfo_uuid, {});
    if(!a)
      SKIP("LFO not built");
    auto* b = score::test::add_process(*doc, lfo_uuid, {});
    REQUIRE(b);
    const int slot = nodalSlot(itv);
    REQUIRE(slot >= 0);

    // What undoing a paste does: the slots of before the paste come back first,
    // without the pasted node, which is removed after.
    auto sv = itv.smallView();
    std::erase(sv[slot].processes, b->id());
    itv.replaceSmallView(sv);

    remove(*doc, itv, *b);
    CHECK(nodalSlot(itv) >= 0);
    CHECK(hasFullNodalSlot(itv));

    remove(*doc, itv, *a);
    CHECK(nodalSlot(itv) == -1);
    CHECK_FALSE(hasFullNodalSlot(itv));
  });
}

TEST_CASE(
    "undoing a removal gives the slots and the canvas back as they were",
    "[integration][scenario][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = score::test::base_interval(*doc);
    auto* a = score::test::add_process(*doc, lfo_uuid, {});
    if(!a)
      SKIP("LFO not built");
    auto* b = score::test::add_process(*doc, lfo_uuid, {});
    REQUIRE(b);

    // The slot of the scenario first, the one of the nodes last.
    const auto slots = itv.fullView();
    REQUIRE(slots.size() == 2);
    REQUIRE(slots[1].nodal);
    Process::ProcessModel* scenario{};
    for(auto& p : itv.processes)
      if(p.id() == slots[0].process)
        scenario = &p;
    REQUIRE(scenario);

    itv.setNodalCenter({123., 456.});
    itv.setNodalScale(0.5);

    remove(*doc, itv, *scenario);
    CHECK(itv.fullView() != slots);
    doc->commandStack().undo();
    CHECK(itv.fullView() == slots);

    // All the nodes: their canvas goes too.
    remove(*doc, itv, *a);
    remove(*doc, itv, *b);
    doc->commandStack().undo();
    doc->commandStack().undo();
    QApplication::processEvents();
    CHECK(itv.fullView() == slots);
    CHECK(itv.nodalCenter() == QPointF(123., 456.));
    CHECK(itv.nodalScale() == 0.5);

    // The same in one command, whose undo adds them all back at once.
    {
      MacroCommandDispatcher<Scenario::Command::RemoveMultipleProcessesFromInterval> m{
          doc->context().commandStack};
      std::vector<Id<Process::ProcessModel>> ids;
      for(auto& p : itv.processes)
        ids.push_back(p.id());
      for(auto& id : ids)
        m.submit(new Scenario::Command::RemoveProcessFromInterval{itv, id});
      m.commit();
    }
    REQUIRE(itv.processes.empty());
    doc->commandStack().undo();
    for(int i = 0; i < 20; i++)
    {
      QApplication::processEvents();
      QThread::msleep(5);
    }
    CHECK(itv.fullView() == slots);
    CHECK(itv.nodalScale() == 0.5);

    // One of them: the canvas stays where it was moved in the meantime.
    for(auto& p : itv.processes)
      if(p.flags() & Process::ProcessFlags::TimeIndependent)
      {
        remove(*doc, itv, p);
        break;
      }
    itv.setNodalCenter({7., 8.});
    doc->commandStack().undo();
    CHECK(itv.nodalCenter() == QPointF(7., 8.));
  });
}
