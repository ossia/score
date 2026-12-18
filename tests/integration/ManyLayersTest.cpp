// Many processes added to a box at once, as the takes of a recording: what the
// box shows ends up as when they are added one at a time.
//
// What has to hold, with the box shown: its slots, headers, footers and
// layers are where they are when the same processes are added one command at
// a time; undo and redo too.

#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/LayerData.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>
#include <Scenario/Document/Interval/SlotPresenter.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalPresenter.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalView.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Automation/AutomationModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <catch2/catch_test_macros.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

namespace
{
using score::test::settle;

const Scenario::TemporalIntervalPresenter*
presenterOf(score::Document& doc, const Scenario::IntervalModel& box)
{
  auto* presenter
      = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc);
  if(!presenter)
    return nullptr;
  for(auto* item : presenter->view().scene().items())
    if(auto* v = dynamic_cast<Scenario::TemporalIntervalView*>(item);
       v && &v->presenter().model() == &box)
      return &v->presenter();
  return nullptr;
}

//! Where each part of the box's rack is, in the box
struct Layout
{
  double height{};
  std::vector<int> slotIndices;
  std::vector<QPointF> headers, footers;
  std::vector<std::vector<int>> layers; // the index of each layer's process
  std::vector<QRectF> layerRects;
  std::vector<double> layerZ;
};

void checkSame(const Layout& got, const Layout& expected)
{
  CHECK(got.height == expected.height);
  CHECK(got.slotIndices == expected.slotIndices);
  REQUIRE(got.headers.size() == expected.headers.size());
  for(std::size_t i = 0; i < got.headers.size(); i++)
  {
    INFO("slot " << i);
    CHECK(got.headers[i] == expected.headers[i]);
    CHECK(got.footers[i] == expected.footers[i]);
    CHECK(got.layers[i] == expected.layers[i]);
  }
  REQUIRE(got.layerRects.size() == expected.layerRects.size());
  for(std::size_t i = 0; i < got.layerRects.size(); i++)
  {
    INFO("layer " << i);
    CHECK(got.layerRects[i] == expected.layerRects[i]);
    CHECK(got.layerZ[i] == expected.layerZ[i]);
  }
}

Layout layoutOf(
    const Scenario::TemporalIntervalPresenter& p, const Scenario::IntervalModel& box,
    const std::vector<const Process::ProcessModel*>& order)
{
  Layout l;
  l.height = p.view()->height();
  for(const auto& slot : p.getSlots())
  {
    auto* s = ossia::get_if<Scenario::LayerSlotPresenter>(&slot);
    REQUIRE(s);
    l.slotIndices.push_back(s->header->slotIndex());
    l.headers.push_back(s->header->pos());
    l.footers.push_back(s->footer->pos());
    auto& indices = l.layers.emplace_back();
    for(const auto& ld : s->layers)
    {
      const auto it = std::find(order.begin(), order.end(), &ld.model());
      REQUIRE(it != order.end());
      indices.push_back(int(it - order.begin()));
      auto* v = ld.mainView();
      REQUIRE(v);
      l.layerRects.push_back(v->mapRectToItem(p.view(), v->boundingRect()));
      l.layerZ.push_back(v->zValue());
    }
  }
  return l;
}

//! Every other process in a slot of its own, the others in the first one
void addProcess(
    Scenario::Command::Macro& m, const Scenario::IntervalModel& box, int i,
    std::vector<const Process::ProcessModel*>& order)
{
  const auto key = Metadata<ConcreteKey_k, Automation::ProcessModel>::get();
  Process::ProcessModel* p{};
  if(i % 2)
  {
    p = m.createProcess(box, key, {}, QPointF{});
    REQUIRE(p);
    m.addLayerInNewSlot(box, *p);
  }
  else
  {
    p = m.createProcessInNewSlot(box, key, {});
    REQUIRE(p);
  }
  order.push_back(p);
}

}

TEST_CASE(
    "A box shows the layers a macro adds as when they are added one at a time",
    "[scenario][layout]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenar = score::test::base_scenario(*doc);
    Scenario::IntervalModel* single{};
    Scenario::IntervalModel* batch{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      single = &m.createBox(scenar, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(6000), 0.1);
      batch = &m.createBox(scenar, TimeVal::fromMsecs(7000), TimeVal::fromMsecs(12000), 0.5);
      m.commit();
    }
    settle();
    auto* singleView = presenterOf(*doc, *single);
    auto* batchView = presenterOf(*doc, *batch);
    REQUIRE(singleView);
    REQUIRE(batchView);

    // More than a command lays out at once
    constexpr int count = 60;
    std::vector<const Process::ProcessModel*> singleOrder, batchOrder;
    for(int i = 0; i < count; i++)
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      addProcess(m, *single, i, singleOrder);
      if(i == 0)
        m.showRack(*single);
      m.commit();
      settle(1);
    }
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      for(int i = 0; i < count; i++)
      {
        addProcess(m, *batch, i, batchOrder);
        if(i == 0)
          m.showRack(*batch);
      }
      m.commit();
    }
    settle();

    const auto reference = layoutOf(*singleView, *single, singleOrder);
    REQUIRE(reference.headers.size() == count / 2 + 1);
    // Laid out: one slot under the other
    for(std::size_t i = 1; i < reference.headers.size(); i++)
      CHECK(reference.headers[i].y() > reference.footers[i - 1].y());
    checkSame(layoutOf(*batchView, *batch, batchOrder), reference);

    // Undone and redone at once
    std::vector<Id<Process::ProcessModel>> batchIds;
    for(auto* p : batchOrder)
      batchIds.push_back(p->id());
    doc->commandStack().undo();
    settle();
    CHECK(batchView->getSlots().empty());
    doc->commandStack().redo();
    settle();
    // The processes are made again, with the same ids
    for(auto& p : batchOrder)
      p = &batch->processes.at(batchIds[&p - batchOrder.data()]);
    checkSame(layoutOf(*batchView, *batch, batchOrder), reference);
  });
}
