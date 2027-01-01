// The header of a node: the propagation of its outlets, what its host's ports
// do not have, and the double click on its name.

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/HeaderDelegate.hpp>
#include <Process/NodeStateButton.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/graphics/GraphicWidgets.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsSceneMouseEvent>
#include <QImage>
#include <QMimeData>
#include <QPainter>
#include <QStyleOptionGraphicsItem>

#include <score_test/PlayedBy.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/DropChooser.hpp>
#include <score_test/Events.hpp>
#include <score_test/Platform.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <cmath>

namespace
{
const QString automation_uuid = QStringLiteral("d2a67bd8-5d3f-404e-b6e9-e350cf2a833f");
const QString nodal_uuid = QStringLiteral("f5678806-c431-45c5-ae3a-fae5183380fb");
const QString ports_uuid = QStringLiteral("5b1b7d0c-0a51-4a3b-9c55-5d1a6f8c3e27");
const QString midi_uuid = QStringLiteral("c189e507-3afa-4a53-9369-e38860e6bb2d");

Scenario::ScenarioDocumentPresenter& presenterOf(score::Document& doc)
{
  auto* p
      = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc);
  REQUIRE(p);
  return *p;
}

Process::NodeItem*
nodeOf(Scenario::ScenarioDocumentPresenter& p, const Process::ProcessModel& proc)
{
  for(auto* item : p.view().scene().items())
    if(auto* n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == &proc)
      return n;
  return nullptr;
}

//! What is drawn over a port, which says where it goes
int indicator(const Dataflow::PortItem& port)
{
  int ink = 0;
  for(auto* child : port.childItems())
  {
    QImage img{40, 40, QImage::Format_ARGB32};
    img.fill(Qt::transparent);
    QPainter p{&img};
    p.translate(15, 15);
    QStyleOptionGraphicsItem opt;
    child->paint(&p, &opt, nullptr);
    p.end();
    for(int y = 0; y < img.height(); y++)
      for(int x = 0; x < img.width(); x++)
        ink += qAlpha(img.pixel(x, y)) > 40;
  }
  return ink;
}

void doubleClick(QGraphicsScene& scene, QGraphicsItem& item, QPointF pos)
{
  for(auto type :
      {QEvent::GraphicsSceneMousePress, QEvent::GraphicsSceneMouseRelease,
       QEvent::GraphicsSceneMouseDoubleClick, QEvent::GraphicsSceneMouseRelease})
  {
    QGraphicsSceneMouseEvent ev{type};
    ev.setPos(pos);
    ev.setScenePos(item.mapToScene(pos));
    ev.setButtonDownPos(Qt::LeftButton, pos);
    ev.setButton(Qt::LeftButton);
    ev.setButtons(
        type == QEvent::GraphicsSceneMouseRelease ? Qt::NoButton : Qt::LeftButton);
    scene.sendEvent(&item, &ev);
  }
  score::test::settle();
}
}

TEST_CASE(
    "An outlet that propagates says so on its port, whatever its type",
    "[integration][gui][port]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = score::test::add_process(*doc, midi_uuid, {});
    REQUIRE(proc);
    auto& pres = presenterOf(*doc);
    pres.setNodalMode(true);
    score::test::settle();

    auto* node = nodeOf(pres, *proc);
    REQUIRE(node);
    REQUIRE(!node->outletItems().empty());
    auto& item = *node->outletItems().front();
    auto& outlet = *proc->outlets()[0];
    REQUIRE(outlet.type() == Process::PortType::Midi);

    outlet.setPropagate(false);
    CHECK(indicator(item) == 0);
    outlet.setPropagate(true);
    CHECK(indicator(item) > 0);
    outlet.setPropagate(false);
    CHECK(indicator(item) == 0);
  });
}

TEST_CASE(
    "The preset of a host dropped on the title of a node of its kind goes inside",
    "[integration][gui][nodal][presets]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& root = score::test::base_interval(*doc);
    auto* nodal = score::test::add_process(*doc, nodal_uuid, {});
    if(!nodal)
      SKIP("Nodal not built");
    auto& pres = presenterOf(*doc);
    pres.setNodalMode(true);
    score::test::settle();
    auto& children = nodal->asHost()->childProcesses();
    const auto own = score::test::added_in(children);
    const auto processes = root.processes.size();
    auto& stack = doc->commandStack();
    const auto steps = stack.size();

    auto preset = nodal->savePreset();
    preset.name = "Inner";
    QMimeData mime;
    mime.setData(score::mime::processpreset(), preset.toJson());
    const auto drop = [&] {
      auto* node = nodeOf(pres, *nodal);
      REQUIRE(node);
      const QPointF at = node->nameRect().center();
      for(auto type : {QEvent::GraphicsSceneDragEnter, QEvent::GraphicsSceneDrop})
      {
        QGraphicsSceneDragDropEvent ev{type};
        ev.setPos(at);
        ev.setScenePos(node->mapToScene(at));
        ev.setMimeData(&mime);
        ev.setPossibleActions(Qt::CopyAction);
        ev.setProposedAction(Qt::CopyAction);
        ev.setDropAction(Qt::CopyAction);
        pres.view().scene().sendEvent(node, &ev);
      }
      score::test::settle();
    };

    drop();
    CHECK(root.processes.size() == processes);
    CHECK(score::test::added_in(children) == own + 1);
    CHECK(stack.size() == steps + 1);
    stack.undo();
    score::test::settle();
    CHECK(score::test::added_in(children) == own);

    if(!score::test::popups_open_on_synthesized_input())
      return;
    const auto withCtrl = [&](const QString& entry) {
      const score::test::HeldCtrl ctrl;
      score::test::MenuDriver menu;
      menu.answer = [&](QMenu& m) {
        entry.isEmpty() ? score::test::press_escape(m) : score::test::click(m, entry);
      };
      drop();
      CHECK(menu.shown == 1);
      CHECK(
          menu.items
          == QStringList{"Add it inside", "Replace the content of this one"});
    };
    withCtrl({});
    CHECK(score::test::added_in(children) == own);
    withCtrl("Add it inside");
    CHECK(score::test::added_in(children) == own + 1);
    withCtrl("Replace the content of this one");
    CHECK(score::test::added_in(children) == own);
    CHECK(root.processes.size() == processes);
    stack.undo();
    score::test::settle();
    CHECK(score::test::added_in(children) == own + 1);
  });
}

TEST_CASE("The ports of a host have no state nor presets", "[integration][gui][nodal]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* ports = score::test::add_process(*doc, ports_uuid, {});
    if(!ports)
      SKIP("Nodal not built");
    REQUIRE(Process::ownedByHost(*ports));
    auto* other = score::test::add_process(*doc, nodal_uuid, {});
    REQUIRE(other);
    auto& pres = presenterOf(*doc);
    pres.setNodalMode(true);
    score::test::settle();
    const auto buttons = [&](const Process::ProcessModel& proc) {
      auto* n = nodeOf(pres, proc);
      REQUIRE(n);
      int res = 0;
      for(auto* c : n->childItems())
        res += dynamic_cast<Process::NodeStateItem*>(c)
               || dynamic_cast<score::QGraphicsDraggablePixmap*>(c);
      return res;
    };
    CHECK(buttons(*ports) == 0);
    CHECK(buttons(*other) == 2);
  });
}

TEST_CASE(
    "A double click on the name of a node shows its process alone",
    "[integration][gui][nodal]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = score::test::add_process(*doc, automation_uuid, {});
    REQUIRE(proc);
    auto& pres = presenterOf(*doc);
    pres.setNodalMode(true);
    score::test::settle();

    auto* node = nodeOf(pres, *proc);
    REQUIRE(node);
    const QRectF name = node->nameRect();
    REQUIRE(name.width() > 10.);
    // Not on what it shows
    doubleClick(
        pres.view().scene(), *node, name.center() + QPointF{0., name.height() * 1.5});
    CHECK(pres.displayedProcess() == nullptr);

    doubleClick(pres.view().scene(), *node, name.center());
    CHECK(pres.displayedProcess() == proc);
  });
}

TEST_CASE("The progress line of a node is over its content", "[integration][gui][nodal][paint]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = score::test::add_process(*doc, midi_uuid, {});
    REQUIRE(proc);
    auto& pres = presenterOf(*doc);
    pres.setNodalMode(true);
    score::test::settle();
    auto* node = nodeOf(pres, *proc);
    REQUIRE(node);
    // Views that fill their background cover what is drawn in their area
    auto* content = new QGraphicsRectItem{QRectF{0., 0., node->width(), 40.}, node};
    content->setBrush(Qt::black);
    content->setPen(Qt::NoPen);

    const auto played
        = Process::Style::instance().IntervalPlayFill().main.brush.color().rgb();
    for(const double y : {0., 0.3, 0.5, 0.7})
    {
      CAPTURE(y);
      node->setPos(0., y);
      const auto columns = [&] {
        QImage img{int(node->width()) + 20, 40, QImage::Format_ARGB32_Premultiplied};
        img.fill(Qt::black);
        {
          QPainter p{&img};
          pres.view().scene().render(
              &p, img.rect(),
              QRectF{std::floor(node->scenePos().x()),
                     std::floor(node->scenePos().y()) - 20., double(img.width()), 40.});
        }
        int n = 0;
        for(int x = 0; x < img.width(); x++)
          for(int row = 15; row < 25; row++)
            if(img.pixel(x, row) == played)
            {
              n++;
              break;
            }
        return n;
      };
      node->setPlayPercentage(0.f, TimeVal::fromMsecs(1000.));
      const int none = columns();
      node->setPlayPercentage(0.5f, TimeVal::fromMsecs(1000.));
      CHECK(columns() - none > (node->width() - 24.) / 2. - 3.);
    }
  });
}

TEST_CASE("A node which shows a curve is measured before it is in a view", "[integration][gui][nodal]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = score::test::add_process(*doc, automation_uuid, {});
    REQUIRE(proc);
    auto& pres = presenterOf(*doc);
    const auto size = Process::NodeItem::measure(*proc, pres.context());
    pres.setNodalMode(true);
    score::test::settle();
    auto* node = nodeOf(pres, *proc);
    REQUIRE(node);
    CHECK(size.width() >= node->width());
    CHECK(size.height() > 20.);
  });
}
