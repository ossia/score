// The layers of processes with a start offset: a view is moved back by it, in the
// slot that shows its process now.
#include <Process/Commands/Properties.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>

#include <Automation/AutomationModel.hpp>
#include <Midi/Commands/AddNote.hpp>
#include <Midi/MidiProcess.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddLayerInNewSlot.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/IntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalView.hpp>
#include <Scenario/Document/Interval/LayerData.hpp>
#include <Scenario/Document/Interval/SlotPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QElapsedTimer>
#include <QGraphicsScene>
#include <QImage>
#include <QPixmap>

#include <catch2/catch_test_macros.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace
{
using score::test::settle;

Scenario::ScenarioDocumentPresenter& presenterOf(score::Document& doc)
{
  auto* presenter
      = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc);
  REQUIRE(presenter);
  return *presenter;
}

//! The box as it is shown: in its parent, or alone in the window for the root one
const Scenario::IntervalPresenter&
shownBox(score::Document& doc, const Scenario::IntervalModel& box)
{
  const Scenario::IntervalPresenter* res{};
  for(auto* item : presenterOf(doc).view().scene().items())
    if(auto* v = dynamic_cast<Scenario::IntervalView*>(item);
       v && &v->presenter().model() == &box)
      res = &v->presenter();
  REQUIRE(res);
  return *res;
}

const Scenario::LayerData&
layerOf(const Scenario::IntervalPresenter& box, const Process::ProcessModel& proc)
{
  const Scenario::LayerData* res{};
  for(const auto& slot : box.getSlots())
    if(auto* s = ossia::get_if<Scenario::LayerSlotPresenter>(&slot))
      for(const auto& ld : s->layers)
        if(&ld.model() == &proc)
          res = &ld;
  REQUIRE(res);
  REQUIRE(res->mainView());
  return *res;
}

void setOffset(score::Document& doc, const Process::ProcessModel& proc, TimeVal offset)
{
  CommandDispatcher<>{doc.context().commandStack}.submit(
      new Process::SetStartOffset{const_cast<Process::ProcessModel&>(proc), offset});
}

Process::ProcessModel&
addPianoRoll(score::Document& doc, const Scenario::IntervalModel& box, int count)
{
  Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
  auto& roll = m.createProcessInNewSlot<Midi::ProcessModel>(box, {});
  std::vector<Midi::NoteData> notes;
  notes.reserve(count);
  for(int i = 0; i < count; i++)
    notes.emplace_back((i + 0.25) / count, 0.5 / count, 60 + i % 12, 100);
  m.submit(new Midi::ReplaceNotes{roll, notes, 55, 75, roll.duration()});
  m.commit();
  return roll;
}

std::vector<QGraphicsItem*> notesOf(const Process::LayerView& view)
{
  auto items = view.childItems();
  std::vector<QGraphicsItem*> r;
  for(auto* i : items)
    if(i->flags() & QGraphicsItem::ItemIsMovable)
      r.push_back(i);
  return r;
}
}

TEST_CASE(
    "A scenario and a piano roll with a start offset are seen up to the end",
    "[scenario][fullview][offset]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& box = score::test::base_interval(*doc);
    const auto& roll = addPianoRoll(*doc, box, 4);
    settle();

    const auto shown = [&](const Process::ProcessModel& p) {
      return layerOf(shownBox(*doc, box), p).mainView();
    };
    const auto places = [&](const Process::ProcessModel& p) {
      std::vector<QPointF> r;
      for(auto* item : notesOf(*shown(p)))
        r.push_back(item->pos());
      return r;
    };
    const auto notes = places(roll);
    REQUIRE(notes.size() == 4);

    for(const Process::ProcessModel* proc :
        {(const Process::ProcessModel*)&score::test::base_scenario(*doc), &roll})
    {
      const double end = shown(*proc)->pos().x() + shown(*proc)->width();
      for(int ms : {2000, 500, 0})
      {
        setOffset(*doc, *proc, TimeVal::fromMsecs(ms));
        settle();
        CAPTURE(ms, proc->metadata().getName().toStdString());
        CHECK((shown(*proc)->pos().x() < 0.) == (ms > 0));
        CHECK(std::abs(shown(*proc)->pos().x() + shown(*proc)->width() - end) < 1.);
        // Their place is in the process: its view moves, not them in it
        CHECK(places(roll) == notes);
      }
    }
  });
}

TEST_CASE(
    "Changing the start offset of a piano roll does not place its notes again",
    "[scenario][fullview][offset][midi]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& box = score::test::base_interval(*doc);
    const auto& roll = addPianoRoll(*doc, box, 5000);
    settle();
    auto* view = layerOf(shownBox(*doc, box), roll).mainView();
    const auto notes = notesOf(*view);
    REQUIRE(notes.size() == 5000);

    // As one that the mouse holds
    const QPointF held = notes[10]->pos() + QPointF{3., 4.};
    notes[10]->setPos(held);
    QElapsedTimer t;
    t.start();
    for(int i = 1; i <= 100; i++)
      const_cast<Process::ProcessModel&>(roll).setStartOffset(TimeVal::fromMsecs(10 * i));
    UNSCOPED_INFO("100 offsets with 5000 notes: " << t.nsecsElapsed() / 1e6 << " ms");
    CHECK(view->pos().x() < 0.);
    CHECK(notes[10]->pos() == held);
  });
}

TEST_CASE(
    "The picture of a dragged slot is what is seen of it, however long the start offset is",
    "[scenario][fullview][offset][drag]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& box = score::test::base_interval(*doc);
    const auto& roll = addPianoRoll(*doc, box, 40);
    auto& presenter = presenterOf(*doc);
    settle();

    const auto picture = [&] {
      settle();
      const auto& layer = layerOf(shownBox(*doc, box), roll);
      QElapsedTimer t;
      t.start();
      const auto p = layer.pixmap();
      const double ms = t.nsecsElapsed() / 1e6;
      UNSCOPED_INFO(
          "layer " << layer.mainView()->width() << " px, picture " << p.width() << "x"
                   << p.height() << " in " << ms << " ms");
      return p.toImage();
    };
    const int window = presenter.view().view().viewport()->width();

    const auto whole = picture();
    REQUIRE(!whole.isNull());
    CHECK(std::abs(
              whole.width() - layerOf(shownBox(*doc, box), roll).mainView()->width())
          <= 1.);

    // About a pixel per millisecond
    presenter.setZoomRatio(TimeVal::fromMsecs(1).impl);
    setOffset(*doc, roll, TimeVal::fromMsecs(120000));
    const auto far = picture();
    REQUIRE(layerOf(shownBox(*doc, box), roll).mainView()->width() > 100000.);
    REQUIRE(!far.isNull());
    CHECK(far.width() > 50);
    CHECK(far.width() <= window + 1);
    CHECK(far.height() == whole.height());
  });
}

TEST_CASE(
    "The layer of a process follows its offset and its loops when slots were removed, "
    "moved or shared",
    "[scenario][smallview][offset]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Scenario::IntervalModel* box{};
    std::vector<const Process::ProcessModel*> procs;
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      box = &m.createBox(
          score::test::base_scenario(*doc), TimeVal::fromMsecs(1000),
          TimeVal::fromMsecs(9000), 0.1);
      // Three slots, the last one with two processes
      for(int i = 0; i < 3; i++)
      {
        procs.push_back(&m.createProcess<Automation::ProcessModel>(*box, {}, {}));
        m.addLayerInNewSlot(*box, *procs.back());
      }
      procs.push_back(&m.createProcess<Automation::ProcessModel>(*box, {}, {}));
      m.addLayer(*box, 2, *procs[3]);
      m.showRack(*box);
      m.commit();
    }
    settle();
    REQUIRE(box->smallViewVisible());
    REQUIRE(box->smallView().size() == 3);
    REQUIRE(box->smallView()[2].processes.size() == 2);

    // Each one alone moves and is repeated
    const auto check = [&](const std::string& step) {
      INFO(step);
      const auto layer = [&](const Process::ProcessModel* p) -> auto& {
        return layerOf(shownBox(*doc, *box), *p);
      };
      const auto state = [&] {
        std::vector<std::pair<double, std::size_t>> r;
        for(auto* p : procs)
          r.emplace_back(layer(p).mainView()->pos().x(), layer(p).count());
        return r;
      };
      CommandDispatcher<> disp{doc->context().commandStack};
      for(std::size_t i = 0; i < procs.size(); i++)
      {
        CAPTURE(i);
        auto& proc = const_cast<Process::ProcessModel&>(*procs[i]);
        auto expected = state();
        REQUIRE(expected[i] == std::pair{0., std::size_t(1)});

        setOffset(*doc, proc, TimeVal::fromMsecs(500));
        CHECK(layer(&proc).mainView()->pos().x() < -1.);
        expected[i].first = layer(&proc).mainView()->pos().x();
        CHECK(state() == expected);

        disp.submit(new Process::SetLoopDuration{proc, TimeVal::fromMsecs(2000)});
        disp.submit(new Process::SetLoop{proc, true});
        CHECK(layer(&proc).count() == 4);
        disp.submit(new Process::SetLoopDuration{proc, TimeVal::fromMsecs(4000)});
        CHECK(layer(&proc).count() == 2);
        expected[i].second = 2;
        expected[i].first = layer(&proc).mainView()->pos().x();
        CHECK(state() == expected);

        disp.submit(new Process::SetLoop{proc, false});
        setOffset(*doc, proc, TimeVal::zero());
        expected[i] = {0., 1};
        CHECK(state() == expected);
      }
    };
    check("as added");

    box->swapSlots(0, 2, Scenario::Slot::SmallView);
    settle();
    check("the first slot moved after the second");

    const auto removeSlot = [&](int slot) {
      const auto gone = box->smallView()[slot].processes;
      std::erase_if(procs, [&](auto* p) { return ossia::contains(gone, p->id()); });
      box->removeSlot(slot);
      settle();
    };
    removeSlot(0);
    REQUIRE(procs.size() == 3);
    check("the first slot removed");

    box->swapSlots(1, 0, Scenario::Slot::SmallView);
    settle();
    check("the shared slot moved to the front");

    removeSlot(1);
    REQUIRE(procs.size() == 2);
    check("the slot that two processes share is the only one left");
  });
}

namespace
{
//! How many slots are connected to a signal of an object
int receivers(const QObject& object, const char* signal)
{
  struct Access : QObject
  {
    using QObject::receivers;
  };
  return (object.*(&Access::receivers))(signal);
}
}

TEST_CASE(
    "A process shown in two slots follows its offset and its loops in both",
    "[scenario][smallview][offset]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Scenario::IntervalModel* box{};
    Process::ProcessModel* proc{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      box = &m.createBox(
          score::test::base_scenario(*doc), TimeVal::fromMsecs(1000),
          TimeVal::fromMsecs(9000), 0.1);
      proc = &m.createProcess<Automation::ProcessModel>(*box, {}, {});
      m.addLayerInNewSlot(*box, *proc);
      m.showRack(*box);
      m.commit();
    }
    // The loops are whole pixels long: 8 s are 800 pixels
    presenterOf(*doc).setZoomRatio(TimeVal::fromMsecs(10).impl);
    settle();
    REQUIRE(box->smallViewVisible());

    // Where each layer of the process is and how many times it is repeated
    using State = std::pair<double, std::size_t>;
    const auto layers = [&] {
      std::vector<State> r;
      for(const auto& slot : shownBox(*doc, *box).getSlots())
        if(auto* s = ossia::get_if<Scenario::LayerSlotPresenter>(&slot))
          for(const auto& ld : s->layers)
            if(&ld.model() == proc)
              r.emplace_back(ld.mainView()->pos().x(), ld.count());
      return r;
    };
    // Every layer follows; the process is then as before
    const auto check = [&](const char* step, std::size_t count) {
      INFO(step);
      const auto all = [&](double x, std::size_t repeated) {
        return std::vector<State>(count, {x, repeated});
      };
      REQUIRE(layers() == all(0., 1));
      proc->setStartOffset(TimeVal::fromMsecs(500));
      CHECK(layers() == all(-50., 1));
      proc->setLoopDuration(TimeVal::fromMsecs(2000));
      proc->setLoops(true);
      CHECK(layers() == all(-50., 4));
      proc->setLoopDuration(TimeVal::fromMsecs(4000));
      CHECK(layers() == all(-50., 2));
      proc->setLoops(false);
      proc->setStartOffset(TimeVal::zero());
      CHECK(layers() == all(0., 1));
    };
    check("one slot", 1);
    const auto connected = [&] {
      return std::array{
          receivers(*proc, SIGNAL(startOffsetChanged(TimeVal))),
          receivers(*proc, SIGNAL(loopsChanged(bool))),
          receivers(*proc, SIGNAL(loopDurationChanged(TimeVal)))};
    };
    const auto one_slot = connected();
    REQUIRE(std::ranges::all_of(one_slot, [](int n) { return n > 0; }));

    // What a drop of the process from the Objects panel onto its interval does
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Scenario::Command::AddLayerInNewSlot{*box, proc->id()});
    settle();
    check("two slots", 2);
    // Once for the process, not for each of its layers
    CHECK(connected() == one_slot);

    for(int i = 0; i < 3; i++)
    {
      box->swapSlots(0, 1, Scenario::Slot::SmallView);
      settle();
    }
    CHECK(connected() == one_slot);
    check("two slots made again", 2);

    doc->commandStack().undo();
    settle();
    check("the drop undone", 1);
    doc->commandStack().redo();
    settle();
    check("the drop redone", 2);
    CHECK(connected() == one_slot);

    // What dragging a slot onto the other does: a slot with the process twice
    auto rack = box->smallView();
    REQUIRE(rack.size() == 2);
    rack[1].processes.push_back(proc->id());
    rack.erase(rack.begin());
    box->replaceSmallView(rack);
    settle();
    check("the slots merged", 2);
    CHECK(connected() == one_slot);

    // Its ports are in the footer of the slot, once
    const auto id = proc->id();
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Scenario::Command::RemoveProcessFromInterval{*box, id});
    settle();
    CHECK(box->processes.find(id) == box->processes.end());
    doc->commandStack().undo();
    settle();
    proc = &box->processes.at(id);
    check("deleted from the merged slot, then undone", 2);
  });
}

TEST_CASE(
    "A layer removed from a slot stays in the others",
    "[scenario][smallview][offset]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Scenario::IntervalModel* box{};
    Process::ProcessModel* proc{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      box = &m.createBox(
          score::test::base_scenario(*doc), TimeVal::fromMsecs(1000),
          TimeVal::fromMsecs(9000), 0.1);
      proc = &m.createProcess<Automation::ProcessModel>(*box, {}, {});
      m.addLayerInNewSlot(*box, *proc);
      m.addLayerInNewSlot(*box, m.createProcess<Automation::ProcessModel>(*box, {}, {}));
      m.showRack(*box);
      m.commit();
    }
    settle();

    // In which slots the process is seen, all moved by its offset
    const auto shown = [&] {
      proc->setStartOffset(TimeVal::fromMsecs(500));
      std::vector<std::size_t> r;
      const auto& slots = shownBox(*doc, *box).getSlots();
      for(std::size_t i = 0; i < slots.size(); i++)
        if(auto* s = ossia::get_if<Scenario::LayerSlotPresenter>(&slots[i]))
          for(const auto& ld : s->layers)
            if(&ld.model() == proc)
            {
              r.push_back(i);
              CHECK(ld.mainView()->pos().x() < -1.);
            }
      proc->setStartOffset(TimeVal::zero());
      return r;
    };
    using Slots = std::vector<std::size_t>;
    REQUIRE(shown() == Slots{0});
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      m.addLayer(*box, 1, *proc);
      m.commit();
    }
    settle();
    CHECK(shown() == Slots{0, 1});
    doc->commandStack().undo();
    settle();
    CHECK(shown() == Slots{0});
    doc->commandStack().redo();
    settle();
    CHECK(shown() == Slots{0, 1});
  });
}
