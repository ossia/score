// The node of a Dataset in the nodal view: an outlet beside each lane of its
// data view, the Row and Flags outlets under them, in every mode.

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/PortItem.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/document/Document.hpp>

#include <QGraphicsScene>
#include <QImage>
#include <QPainter>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/LayerView.hpp>
#include <Dataset/Model.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include "SensorsTable.hpp"

using namespace Dataset;
using namespace Dataset::test;
using Catch::Approx;

TEST_CASE("Dataset node: an outlet beside each lane", "[dataset][view][node]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& ctx = doc->context();
    auto& scenar = score::test::base_scenario(*doc);
    auto create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
        scenar, scenar.states.begin()->id(), TimeVal::fromMsecs(10000), 0.1, false};
    const auto id = create->createdInterval();
    CommandDispatcher<>{ctx.commandStack}.submit(create);
    auto& itv = scenar.interval(id);

    Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, ctx};
    auto* p = m.createProcessInNewSlot(
        itv, Metadata<ConcreteKey_k, ProcessModel>::get(), {}, QPointF{100., 100.});
    REQUIRE(p);
    m.commit();
    auto* proc = qobject_cast<ProcessModel*>(p);
    REQUIRE(proc);
    proc->setStorage(StorageMode::Embedded);
    proc->setTable(sensors(500));
    REQUIRE(proc->outlets().size() == 8);
    proc->setSize(QSizeF{360., 260.});

    auto* pr = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(pr);
    pr->setDisplayedInterval(&itv);
    pr->setNodalMode(true);
    score::test::run_events_for(200);

    const auto find = [&] {
      std::pair<Process::NodeItem*, LayerView*> res{};
      for(auto* item : pr->view().scene().items())
      {
        if(auto n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == proc)
          res.first = n;
        if(auto v = dynamic_cast<LayerView*>(item); v && v->inNode())
          res.second = v;
      }
      return res;
    };
    const auto check = [&](int extra) {
      auto [node, view] = find();
      REQUIRE(node);
      REQUIRE(view);
      // The node shows no outlet of its own: the view shows them all
      CHECK(node->outletItems().empty());
      REQUIRE(view->outletItems().size() == proc->outlets().size());
      const auto l = view->currentLayout();
      REQUIRE(l.lanes.size() == 8);
      for(std::size_t i = 0; i < proc->outlets().size(); i++)
      {
        auto* item = view->outletItems()[i];
        INFO("outlet " << i << " " << proc->outlets()[i]->name().toStdString());
        CHECK(item->isVisible());
        const QPointF c = item->sceneCenter();
        // Right of the lanes, inside the node
        CHECK(c.x() > view->mapToScene(l.body.topRight()).x());
        CHECK(node->sceneBoundingRect().contains(c));
        if(int(i) < 8)
        {
          const QPointF lane = view->mapToScene(l.lanes[i].rect.center());
          CHECK(c.y() == Approx(lane.y()).margin(0.5));
        }
        else
        {
          // Under the separator
          CHECK(c.y() > view->mapToScene(l.footer.topLeft()).y());
        }
      }
      CHECK(int(l.footer.height() > 0.) == int(extra > 0));
    };
    check(0);

    // As the nodal view shows it, in each mode, small and large
    if(const auto dir = qEnvironmentVariable("DATASET_NODE_SHOTS"); !dir.isEmpty())
    {
      for(QSizeF size : {QSizeF{200., 100.}, QSizeF{460., 330.}})
        for(auto mode : {ViewMode::Curves, ViewMode::Strip, ViewMode::Rows})
        {
          proc->setSize(size);
          proc->setViewMode(mode);
          score::test::run_events_for(100);
          auto [node, view] = find();
          REQUIRE(node);
          const QRectF r = node->sceneBoundingRect().adjusted(-24., -28., 24., 12.);
          QImage img{(r.size() * 2.).toSize(), QImage::Format_ARGB32_Premultiplied};
          img.fill(QColor(30, 30, 32));
          QPainter p{&img};
          p.setRenderHint(QPainter::Antialiasing);
          pr->view().scene().render(&p, QRectF{QPointF{}, img.size()}, r);
          p.end();
          img.save(QStringLiteral("%1/node_%2x%3_%4.png")
                       .arg(dir)
                       .arg(int(size.width()))
                       .arg(int(size.height()))
                       .arg(int(mode)));
        }
      proc->setSize(QSizeF{360., 260.});
      proc->setViewMode(ViewMode::Curves);
      score::test::run_events_for(100);
    }

    // The Row outlet: under the lanes
    CommandDispatcher<>{ctx.commandStack}.submit(
        new SetRowOutput{*proc, RowOutput::List, ctx});
    score::test::run_events_for(100);
    REQUIRE(proc->outlets().size() == 9);
    check(1);

    // Another mode: the outlets stay beside the lanes
    CommandDispatcher<>{ctx.commandStack}.submit(new SetViewMode{*proc, ViewMode::Rows});
    score::test::run_events_for(50);
    check(1);
  });
}
