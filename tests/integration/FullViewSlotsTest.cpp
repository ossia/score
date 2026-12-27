// The full view of a box adds and removes the slot of a process alone: the
// presenters of the other slots are kept, in order, at their place.
//
// What has to hold, with the box shown:
//  - adding processes, in one macro or one by one, keeps the presenters of the
//    slots already there and puts the new ones after them;
//  - removing one, undoing and redoing, leaves the slots in the order of the
//    box's full view, one under the other, their headers numbered in order;
//  - a slot that moved still follows its process (its start offset).

#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/Commands/Properties.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/IntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalView.hpp>
#include <Scenario/Document/Interval/LayerData.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>
#include <Scenario/Document/Interval/SlotPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <Automation/AutomationModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QPointer>

#include <limits>

#include <catch2/catch_test_macros.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>
#include <score_test/Recording.hpp>

namespace
{
using score::test::spin;

const Scenario::IntervalPresenter* fullView(score::Document& doc, Scenario::IntervalModel& box)
{
  auto* presenter
      = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc);
  if(!presenter)
    return nullptr;
  for(auto* item : presenter->view().scene().items())
    if(auto* v = dynamic_cast<Scenario::IntervalView*>(item);
       v && &v->presenter().model() == &box)
      return &v->presenter();
  return nullptr;
}

//! The process each slot shows, and its presenter
std::vector<std::pair<const Process::ProcessModel*, QPointer<Process::LayerPresenter>>>
slotsOf(const Scenario::IntervalPresenter& p)
{
  std::vector<std::pair<const Process::ProcessModel*, QPointer<Process::LayerPresenter>>> r;
  for(const auto& slot : p.getSlots())
    if(auto* s = ossia::get_if<Scenario::LayerSlotPresenter>(&slot); s && !s->layers.empty())
      r.emplace_back(&s->layers.front().model(), s->layers.front().mainPresenter());
  return r;
}

//! The slots are those of the box's full view, in its order, one under the other
void checkLayout(const Scenario::IntervalPresenter& p, const Scenario::IntervalModel& box)
{
  const auto shown = slotsOf(p);
  std::vector<Id<Process::ProcessModel>> expected;
  for(const auto& s : box.fullView())
    if(!s.nodal)
      expected.push_back(s.process);
  REQUIRE(shown.size() == expected.size());
  double y = -1.;
  int index = 0;
  for(const auto& slot : p.getSlots())
  {
    auto* s = ossia::get_if<Scenario::LayerSlotPresenter>(&slot);
    REQUIRE(s);
    REQUIRE(!s->layers.empty());
    CHECK(s->layers.front().model().id() == expected[index]);
    CHECK(s->header->slotIndex() == index);
    const double top = s->header->pos().y();
    CHECK(top > y);
    y = top;
    index++;
  }
}

Process::ProcessModel* addAutomation(score::Document& doc, Scenario::IntervalModel& box)
{
  Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
  auto* p = m.createProcessInNewSlot(
      box, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {});
  m.commit();
  return p;
}
}

TEST_CASE("The full view keeps the slots it has when one is added or removed", "[scenario][fullview]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& box = score::test::base_interval(*doc);
    spin(100);
    auto* full = fullView(*doc, box);
    REQUIRE(full);

    // The box of a new document already shows its scenario
    const std::size_t n0 = slotsOf(*full).size();
    auto* first = addAutomation(*doc, box);
    REQUIRE(first);
    spin(50);
    auto before = slotsOf(*full);
    REQUIRE(before.size() == n0 + 1);
    QPointer<Process::LayerPresenter> firstPresenter = before.back().second;
    std::vector<QPointer<Process::LayerPresenter>> initial;
    for(auto& b : before)
      initial.push_back(b.second);
    REQUIRE(firstPresenter);

    // Many in one step, as the takes of a recording
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      for(int i = 0; i < 50; i++)
        REQUIRE(m.createProcessInNewSlot(
            box, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {}));
      m.commit();
    }
    spin(50);
    CHECK(firstPresenter);
    checkLayout(*full, box);
    const auto all = slotsOf(*full);
    REQUIRE(all.size() == n0 + 51);
    for(std::size_t i = 0; i < initial.size(); i++)
      CHECK(all[i].second == initial[i]);

    // One removed in the middle: the others keep their presenters
    std::vector<QPointer<Process::LayerPresenter>> kept;
    for(std::size_t i = 0; i < all.size(); i++)
      if(i != n0 + 10)
        kept.push_back(all[i].second);
    const auto removed = all[n0 + 10].first->id();
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Scenario::Command::RemoveProcessFromInterval{box, removed});
    spin(50);
    checkLayout(*full, box);
    CHECK(slotsOf(*full).size() == n0 + 50);
    for(auto& k : kept)
      CHECK(k);

    // Back in the box, at its place, and gone again
    doc->commandStack().undo();
    spin(50);
    checkLayout(*full, box);
    const auto back = slotsOf(*full);
    REQUIRE(back.size() == n0 + 51);
    CHECK(back[n0 + 10].first->id() == removed);
    doc->commandStack().redo();
    spin(50);
    checkLayout(*full, box);

    // A slot that moved up still follows its process: its view, not another
    // one's, shifts by its start offset
    auto shown = slotsOf(*full);
    auto* moved = const_cast<Process::ProcessModel*>(shown[n0 + 20].first);
    const auto viewX = [&](const Process::ProcessModel* p) {
      for(const auto& slot : full->getSlots())
        if(auto* s = ossia::get_if<Scenario::LayerSlotPresenter>(&slot);
           s && !s->layers.empty() && &s->layers.front().model() == p)
          return s->layers.front().mainView()->pos().x();
      return std::numeric_limits<double>::quiet_NaN();
    };
    const double xBefore = viewX(moved);
    const double neighbour = viewX(shown[n0 + 21].first);
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Process::SetStartOffset{*moved, TimeVal::fromMsecs(500)});
    spin(50);
    checkLayout(*full, box);
    CHECK(moved->startOffset() == TimeVal::fromMsecs(500));
    CHECK(viewX(moved) < xBefore - 1.);
    CHECK(viewX(shown[n0 + 21].first) == neighbour);
    CHECK(viewX(shown[n0 + 19].first) == neighbour);

    // The macro of 50 undone and redone at once
    doc->commandStack().undo();
    doc->commandStack().undo();
    doc->commandStack().undo();
    spin(50);
    checkLayout(*full, box);
    CHECK(slotsOf(*full).size() == n0 + 1);
    CHECK(firstPresenter);
    doc->commandStack().redo();
    spin(50);
    checkLayout(*full, box);
    CHECK(slotsOf(*full).size() == n0 + 51);
    CHECK(firstPresenter);
  });
}
