// The layers of processes with a start offset: a view is moved back by it, in the
// slot that shows its process now.
#include <Process/Commands/Properties.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>

#include <Automation/AutomationModel.hpp>
#include <Midi/Commands/AddNote.hpp>
#include <Midi/MidiProcess.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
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
