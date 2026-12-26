// An interval's nodal slot goes with its last node, and only then, whatever
// the slot's own list of processes says; undoing a move of a node gives both
// intervals their slots back.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Document/Interval/FullView/NodalIntervalView.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QElapsedTimer>

#include <catch2/catch_test_macros.hpp>

namespace
{
const QString lfo_uuid = QStringLiteral("0b1b1816-c33e-4796-a16d-5aab27fe600f");
const QString scenario_uuid = QStringLiteral("de035912-5b03-49a8-bc4d-b2cba68e21d9");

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

void spin(int ms)
{
  QElapsedTimer t;
  t.start();
  do
  {
    QApplication::processEvents(QEventLoop::AllEvents, 5);
  } while(t.elapsed() < ms);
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
    "undoing a move between intervals gives both their slots back",
    "[integration][scenario][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dctx = doc->context();
    auto& itv = score::test::base_interval(*doc);
    if(!dctx.app.interfaces<Process::ProcessFactoryList>().get(
           UuidKey<Process::ProcessModel>::fromString(lfo_uuid)))
      SKIP("LFO not built");
    Scenario::ProcessModel* top{};
    for(auto& p : itv.processes)
      if(auto s = qobject_cast<Scenario::ProcessModel*>(&p))
        top = s;
    REQUIRE(top);
    Scenario::IntervalModel* box{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, dctx};
      box = &m.createBox(*top, TimeVal::fromMsecs(500), TimeVal::fromMsecs(4500), 0.2);
      m.commit();
    }
    CommandDispatcher<> disp{dctx.commandStack};

    // In the box: the LFO, alone in its nodal slot, then a slot with a scenario.
    auto addLfo = new Scenario::Command::AddOnlyProcessToInterval{
        *box, UuidKey<Process::ProcessModel>::fromString(lfo_uuid), {}, QPointF{}};
    disp.submit(addLfo);
    const auto lfoId = addLfo->processId();
    auto addS = new Scenario::Command::AddOnlyProcessToInterval{
        *box, UuidKey<Process::ProcessModel>::fromString(scenario_uuid), {}, QPointF{}};
    disp.submit(addS);
    box->addSlot(Scenario::Slot{{addS->processId()}, addS->processId(), 50});
    const auto srcSmall = box->smallView();
    REQUIRE(srcSmall.size() == 2);
    REQUIRE(srcSmall.front().nodal);
    const auto tgtSmall = itv.smallView();
    const QPointF center{120., -40.};
    box->setNodalCenter(center);
    box->setNodalScale(0.5);
    // Left by a canvas it no longer has
    itv.setNodalCenter(QPointF{7., 8.});
    itv.setNodalScale(0.25);
    const bool tgtVisible = itv.smallViewVisible();

    {
      // As a drop moves it.
      Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, dctx};
      m.moveProcess(*box, itv, lfoId);
      m.commit();
    }
    // It was the box's only process without a time axis: its slot went.
    CHECK(box->smallView().size() == 1);
    doc->commandStack().undo();

    CHECK(box->smallView() == srcSmall);
    CHECK(itv.smallView() == tgtSmall);
    CHECK(itv.smallViewVisible() == tgtVisible);
    // Once the views are laid out too
    spin(100);
    CHECK(box->nodalCenter() == center);
    CHECK(box->nodalScale() == 0.5);
    CHECK(itv.nodalCenter() == QPointF{7., 8.});
    CHECK(itv.nodalScale() == 0.25);
  });
}

TEST_CASE(
    "undoing the removal of the last node gives its canvas the same viewport",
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
    spin(100);

    // The user moves in the canvas.
    const auto pan = [&](QPointF by) {
      auto p = score::IDocument::try_presenterDelegate<
          Scenario::ScenarioDocumentPresenter>(*doc);
      REQUIRE(p);
      Scenario::NodalIntervalView* view{};
      for(auto item : p->view().scene().items())
        if(auto n = dynamic_cast<Scenario::NodalIntervalView*>(item))
          view = n;
      REQUIRE(view);
      view->zoomTo(-2.);
      view->panBy(by);
      spin(20);
    };
    pan({-30., 12.});

    // A canvas that stays is left where it was moved since.
    remove(*doc, itv, *b);
    pan({50., -20.});
    const auto center = itv.nodalCenter();
    const auto scale = itv.nodalScale();
    REQUIRE(center);
    REQUIRE(scale != 1.);
    doc->commandStack().undo();
    spin(100);
    CHECK((itv.nodalCenter() == center));
    CHECK(itv.nodalScale() == scale);
    doc->commandStack().redo();

    remove(*doc, itv, *a);
    CHECK(nodalSlot(itv) == -1);
    doc->commandStack().undo();
    spin(100);
    CHECK(nodalSlot(itv) >= 0);
    CHECK((itv.nodalCenter() == center));
    CHECK(itv.nodalScale() == scale);
  });
}
