// Integration test: where a node lands when score picks its position.
//
// Double-clicking a library entry while a process is selected chains a new
// process after it. The position was computed from Process::ProcessModel::size(),
// which stays null until a Process::NodeItem writes the laid-out size back, so
// the new node landed 40px to the right of the previous one's top-left corner -
// on top of it. These tests cover both halves of the fix: the placement helpers
// never overlap an existing node, and a NodeItem publishes its size.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Scenario/Application/Drops/DropProcessInInterval.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/FullView/NodalIntervalView.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <Library/Panel/LibraryPanelDelegate.hpp>
#include <Library/ProcessTreeView.hpp>
#include <Library/ProcessWidget.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <QElapsedTimer>
#include <QGraphicsRectItem>
#include <QStandardPaths>
#include <QFileInfo>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QLineF>
#include <QMimeData>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

namespace
{
Scenario::IntervalModel& baseInterval(score::Document& doc)
{
  return static_cast<Scenario::ScenarioDocumentModel&>(doc.model().modelDelegate())
      .baseInterval();
}

//! Node geometry is settled through short QTimers: let them fire.
void spin(int ms)
{
  QElapsedTimer t;
  t.start();
  do
  {
    QApplication::processEvents(QEventLoop::AllEvents, 5);
  } while(t.elapsed() < ms);
}

QRectF nodeRect(const Process::ProcessModel& p)
{
  return QRectF{p.position(), Scenario::nodeFootprint(p)};
}

//! The library entry every score build has: an automation curve.
Process::ProcessData automationData()
{
  return Process::ProcessData{
      UuidKey<Process::ProcessModel>{"d2a67bd8-5d3f-404e-b6e9-e350cf2a833f"},
      QStringLiteral("Automation"), {}};
}

Process::ProcessModel* createProcess(
    score::Document& doc, Scenario::IntervalModel& itv, const Process::ProcessData& dat,
    QPointF pos)
{
  Scenario::Command::Macro m{
      new Scenario::Command::DropProcessInIntervalMacro, doc.context()};
  auto p = m.createProcessInNewSlot(itv, dat, pos);
  m.commit();
  return p;
}
}

TEST_CASE("Automatic node positions never overlap", "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& itv = baseInterval(*doc);

    // The document starts with the root scenario, already placed.
    REQUIRE(itv.processes.size() == 1);
    const auto& root = *itv.processes.begin();

    SECTION("a new node lands close to the others, however wide they are")
    {
      std::vector<Process::ProcessModel*> nodes;
      for(const QRectF r :
          {QRectF{288., 168., 646., 261.}, QRectF{-62., 43., 200., 100.},
           QRectF{382., -98., 500., 190.}, QRectF{-267., -178., 437., 175.}})
      {
        auto p = createProcess(*doc, itv, automationData(), r.topLeft());
        REQUIRE(p);
        p->setSize(r.size());
        nodes.push_back(p);
      }
      for(int i = 0; i < 4; i++)
      {
        QRectF others;
        for(const auto& p : itv.processes)
          others |= nodeRect(p);
        const auto pos = Scenario::newProcessPosition(itv);
        const QRectF created{pos, QSizeF{200., 100.}};
        CHECK(others.adjusted(-260., -160., 260., 160.).contains(created));
        for(const auto& p : itv.processes)
          CHECK(!created.intersects(nodeRect(p)));
        auto p = createProcess(*doc, itv, automationData(), pos);
        REQUIRE(p);
        p->setSize(created.size());
      }
    }

    SECTION("in the middle of a column of nodes, a new one lands beside it")
    {
      for(int i = -10; i < 10; i++)
      {
        auto p = createProcess(*doc, itv, automationData(), QPointF{0., i * 130.});
        REQUIRE(p);
        p->setSize({200., 100.});
      }
      const auto pos = Scenario::newProcessPositionAround(itv, QPointF{100., 0.});
      CHECK(QLineF{pos + QPointF{100., 50.}, QPointF{100., 0.}}.length() < 400.);
      // Not on the title of another node either, nor with its own under one
      const auto drawn = [](QRectF r) { return r.adjusted(0., -20., 0., 0.); };
      const QRectF created = drawn({pos, QSizeF{200., 100.}});
      for(const auto& p : itv.processes)
        CHECK(!created.intersects(drawn(nodeRect(p))));
    }

    SECTION("a position is not on a node")
    {
      const auto pos = Scenario::newProcessPosition(itv);
      CHECK(!QRectF(pos, Scenario::nodeFootprint(root)).intersects(nodeRect(root)));
    }

    SECTION("a node chained after another one clears it entirely")
    {
      auto first = createProcess(*doc, itv, automationData(), QPointF{400., 400.});
      REQUIRE(first);
      // As if it had been laid out on screen
      first->setSize({420., 90.});

      const auto pos = Scenario::newProcessPositionAfter(itv, *first);
      CHECK(pos.x() >= first->position().x() + 420.);
      CHECK(pos.y() == first->position().y());
      CHECK(!QRectF(pos, Scenario::nodeFootprint(*first)).intersects(nodeRect(*first)));
    }

    SECTION("a node with no size yet is still not covered")
    {
      auto first = createProcess(*doc, itv, automationData(), QPointF{400., 400.});
      REQUIRE(first);
      first->setSize({});
      REQUIRE(first->size().isEmpty());

      const auto pos = Scenario::newProcessPositionAfter(itv, *first);
      CHECK(pos.x() > first->position().x());
      CHECK(!QRectF(pos, Scenario::nodeFootprint(*first)).intersects(nodeRect(*first)));
    }

    SECTION("chaining several nodes from the same one fans them out")
    {
      auto first = createProcess(*doc, itv, automationData(), QPointF{400., 400.});
      REQUIRE(first);
      first->setSize({200., 80.});

      std::vector<Process::ProcessModel*> chained;
      for(int i = 0; i < 4; i++)
      {
        auto p = createProcess(
            *doc, itv, automationData(), Scenario::newProcessPositionAfter(itv, *first));
        REQUIRE(p);
        p->setSize({200., 80.});
        chained.push_back(p);
      }

      // No two nodes on top of each other
      for(const Process::ProcessModel& a : itv.processes)
        for(const Process::ProcessModel& b : itv.processes)
          if(&a != &b)
          {
            INFO(
                a.metadata().getName().toStdString() << " at " << a.position().x() << ","
                << a.position().y() << " vs " << b.metadata().getName().toStdString()
                << " at " << b.position().x() << "," << b.position().y());
            CHECK(!nodeRect(a).intersects(nodeRect(b)));
          }
    }

    // A node added at the head of a chain used to slide right past every
    // process it overlapped, one after the other, and land beyond the far end
    // of the chain: "most of the time it puts the objects very far".
    SECTION("a node chained after the head of a chain stays next to its source")
    {
      std::vector<Process::ProcessModel*> chain;
      double x = 400.;
      for(int i = 0; i < 5; i++)
      {
        auto p = createProcess(*doc, itv, automationData(), QPointF{x, 400.});
        REQUIRE(p);
        p->setSize({200., 80.});
        chain.push_back(p);
        x += 240.;
      }

      const auto pos = Scenario::newProcessPositionAfter(itv, *chain.front());

      // Just past its own source, not past the tail of what follows it.
      CHECK(pos.x() == Catch::Approx(400. + 200. + Scenario::nodeHorizontalMargin));
      CHECK(pos.x() < chain.back()->position().x());

      // ... and still on top of nothing.
      for(const Process::ProcessModel& p : itv.processes)
      {
        INFO("against a node at " << p.position().x() << "," << p.position().y());
        CHECK(!QRectF(pos, Scenario::nodeFootprint(*chain.front()))
                   .intersects(nodeRect(p)));
      }
    }

    SECTION("a node chained before the tail of a chain stays next to its source")
    {
      std::vector<Process::ProcessModel*> chain;
      double x = 400.;
      for(int i = 0; i < 5; i++)
      {
        auto p = createProcess(*doc, itv, automationData(), QPointF{x, 400.});
        REQUIRE(p);
        p->setSize({200., 80.});
        chain.push_back(p);
        x += 240.;
      }

      auto created = createProcess(*doc, itv, automationData(), QPointF{5000., 5000.});
      REQUIRE(created);
      created->setSize({200., 80.});

      const auto pos
          = Scenario::newProcessPositionBefore(itv, *chain.back(), created);
      CHECK(pos.x() == Catch::Approx(
                           chain.back()->position().x() - 200.
                           - Scenario::nodeHorizontalMargin));
      CHECK(pos.x() > chain.front()->position().x());
    }

    SECTION("a node chained before another one clears it on the left")
    {
      auto next = createProcess(*doc, itv, automationData(), QPointF{900., 400.});
      REQUIRE(next);
      next->setSize({150., 80.});

      auto created = createProcess(*doc, itv, automationData(), QPointF{2000., 2000.});
      REQUIRE(created);
      created->setSize({300., 80.});

      const auto pos = Scenario::newProcessPositionBefore(itv, *next, created);
      CHECK(pos.x() + 300. <= next->position().x());
      created->setPosition(pos);
      CHECK(!nodeRect(*created).intersects(nodeRect(*next)));
    }
  });
}

TEST_CASE("Adding a process after a selected one chains it", "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& itv = baseInterval(*doc);

    auto presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter != nullptr);

    const auto dat = automationData();
    auto first = createProcess(*doc, itv, dat, QPointF{400., 400.});
    REQUIRE(first);
    REQUIRE(!first->outlets().empty());
    first->setSize({380., 120.});

    const auto before = itv.processes.size();
    Scenario::createProcessAfterPort(
        *presenter, dat, {}, {}, *first, *first->outlets().front());
    REQUIRE(itv.processes.size() == before + 1);

    const Process::ProcessModel* added{};
    for(const Process::ProcessModel& p : itv.processes)
      if(&p != first && p.concreteKey() == dat.key)
        added = &p;
    REQUIRE(added != nullptr);

    // The whole point: it is *after*, not on top of, the selected process.
    CHECK(added->position().x() >= first->position().x() + 380.);
    CHECK(!nodeRect(*added).intersects(nodeRect(*first)));
  });
}

TEST_CASE(
    "Double-clicking the library with a process selected chains after it",
    "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto panel = ctx.findPanel<Library::ProcessPanel>();
    if(!panel)
    {
      WARN("no library panel: score_plugin_library not loaded");
      return;
    }

    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& itv = baseInterval(*doc);

    auto presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter != nullptr);
    presenter->setNodalMode(true);
    spin(50);

    Library::ProcessData dat;
    static_cast<Process::ProcessData&>(dat) = automationData();

    auto first = createProcess(*doc, itv, dat, QPointF{400., 400.});
    REQUIRE(first);
    spin(200);

    score::SelectionDispatcher{doc->context().selectionStack}.select(*first);
    spin(20);

    const auto before = itv.processes.size();
    // What a double-click in the library panel emits.
    panel->processWidget().processView().doubleClicked(dat);
    spin(50);

    REQUIRE(itv.processes.size() == before + 1);

    const Process::ProcessModel* added{};
    for(const Process::ProcessModel& p : itv.processes)
      if(&p != first && p.concreteKey() == dat.key)
        added = &p;
    REQUIRE(added != nullptr);

    CHECK(added->position().x() >= first->position().x() + first->size().width());
    CHECK(!nodeRect(*added).intersects(nodeRect(*first)));
  });
}

TEST_CASE(
    "A node wider than its stored size is not covered by the next one",
    "[integration][nodal][gui]")
{
  // A process starts out 200x100 in the model; a plug-in node with a bank of
  // controls draws much wider than that. Placing the next node from the stored
  // size dropped it right on top - what the library double-click used to do.
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    const UuidKey<Process::ProcessModel> faustKey{"5354c61a-1649-4f59-b952-5c2f1b79c1bd"};
    if(!ctx.interfaces<Process::ProcessFactoryList>().get(faustKey))
    {
      WARN("no Faust support in this build");
      return;
    }

    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& itv = baseInterval(*doc);

    auto presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter != nullptr);
    presenter->setNodalMode(true);
    spin(50);

    QString sliders;
    for(int i = 0; i < 24; i++)
    {
      if(i > 0)
        sliders += " + ";
      sliders += QStringLiteral("hslider(\"p%1\", 0.5, 0, 1, 0.01)").arg(i);
    }
    const Process::ProcessData faust{
        faustKey, QStringLiteral("Faust"),
        QStringLiteral("process = _ * ((%1) / 24);").arg(sliders)};

    auto first = createProcess(*doc, itv, faust, QPointF{400., 400.});
    REQUIRE(first);
    spin(400);

    // The node grew past the 200x100 default while laying its controls out
    INFO("node size: " << first->size().width() << "x" << first->size().height());
    REQUIRE(first->size().width() > 200.);

    const auto pos = Scenario::newProcessPositionAfter(itv, *first);
    CHECK(pos.x() >= first->position().x() + first->size().width());
    CHECK(!QRectF(pos, Scenario::nodeFootprint(*first)).intersects(nodeRect(*first)));
  });
}

// A node is at least 75 wide whatever its title, so a short one leaves the
// width decided by something other than the text.
TEST_CASE("An outlet is drawn inside the node it belongs to", "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& itv = baseInterval(*doc);

    auto presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter != nullptr);

    auto proc = createProcess(*doc, itv, automationData(), QPointF{400., 400.});
    REQUIRE(proc);
    REQUIRE(!proc->outlets().empty());

    QGraphicsScene scene;
    auto root = new QGraphicsRectItem;
    scene.addItem(root);

    auto item = new Process::NodeItem{
        *proc, presenter->context(), itv.duration.defaultDuration(), root};
    spin(100);

    const QRectF node = item->contentRect();
    for(auto* child : item->childItems())
    {
      auto* port = qgraphicsitem_cast<Dataflow::PortItem*>(child);
      if(!port)
        continue;
      // The bounding rect is deliberately generous for repaints, so compare
      // against what is actually drawn.
      const QRectF drawn = port->mapRectToParent(port->drawnRect());
      INFO("port right " << drawn.right() << " node right " << node.right());
      CHECK(drawn.right() <= node.right());
      CHECK(drawn.left() >= node.left());
    }

    delete item;
    spin(20);
  });
}

//! The vertex-shader-art object the reported case came from: its name is the
//! file's, so a short file name gives a short title.
Process::ProcessData vsaData(const QString& file)
{
  return Process::ProcessData{
      UuidKey<Process::ProcessModel>{"ea13ed06-d21c-4c84-8d0f-83ce0027b81c"},
      QStringLiteral("cubes"), file};
}

QString libraryShader()
{
  const QString p = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)
                    + "/ossia/score/packages/default/Presets/Vertex Shader Art/basic/"
                      "cubes.vs";
  return QFileInfo{p}.isFile() ? p : QString{};
}

// A fully-custom item draws its own contents and places its own ports. The
// node has to be at least as wide, or the border is drawn inside the item and
// whatever the item put on its right edge -- a texture outlet, in the case
// this came from -- sits outside the node. A short title is what exposes it:
// that is when the title is not what decides the width.
TEST_CASE("A node is at least as wide as the item it draws", "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& itv = baseInterval(*doc);

    auto presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter != nullptr);

    auto proc = createProcess(*doc, itv, automationData(), QPointF{400., 400.});
    REQUIRE(proc);
    proc->metadata().setName("ab");

    QGraphicsScene scene;
    auto root = new QGraphicsRectItem;
    scene.addItem(root);

    auto item = new Process::NodeItem{
        *proc, presenter->context(), itv.duration.defaultDuration(), root};
    spin(100);

    // Whatever the node draws inside itself has to fit in what it publishes as
    // its own box.
    const QRectF content = item->contentRect();
    for(auto* child : item->childItems())
    {
      // Ports have a deliberately generous bounding rect and are checked on
      // what they draw, in the case above.
      if(qgraphicsitem_cast<Dataflow::PortItem*>(child))
        continue;
      const QRectF drawn = child->mapRectToParent(child->boundingRect());
      if(drawn.isEmpty())
        continue;
      INFO("child right " << drawn.right() << " content right " << content.right());
      CHECK(drawn.right() <= content.right() + 1.);
    }

    delete item;
    spin(20);
  });
}

// The reported case: a shader whose name is short enough that the title is not
// what decides the node's width. Its texture outlet was drawn past the node.
TEST_CASE("A short-named shader keeps its outlet inside the node",
          "[integration][nodal][gui]")
{
  const QString shader = libraryShader();
  if(shader.isEmpty())
    SKIP("the shader library is not installed");

  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& itv = baseInterval(*doc);

    auto presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter != nullptr);

    auto proc = createProcess(*doc, itv, vsaData(shader), QPointF{400., 400.});
    if(!proc)
      SKIP("the vertex-shader-art process is not in this build");

    // Dropping cubes.vs is what gives the object this name, and a short name
    // is the whole point: it is when the title stops deciding the width.
    proc->metadata().setName("cubes");

    QGraphicsScene scene;
    auto root = new QGraphicsRectItem;
    scene.addItem(root);

    auto item = new Process::NodeItem{
        *proc, presenter->context(), itv.duration.defaultDuration(), root};
    spin(200);

    const QRectF content = item->contentRect();
    int ports = 0;
    for(auto* child : item->childItems())
    {
      auto* port = qgraphicsitem_cast<Dataflow::PortItem*>(child);
      if(!port)
        continue;
      ++ports;
      const QRectF drawn = port->mapRectToParent(port->drawnRect());
      INFO("port right " << drawn.right() << " node right " << content.right());
      CHECK(drawn.right() <= content.right());
    }
    INFO("ports laid out by the node: " << ports);

    delete item;
    spin(20);
  });
}

TEST_CASE("A node item publishes the size it draws", "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& itv = baseInterval(*doc);

    auto presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter != nullptr);

    auto proc = createProcess(*doc, itv, automationData(), QPointF{400., 400.});
    REQUIRE(proc);
    proc->setSize({});
    REQUIRE(proc->size().isEmpty());

    // Layer presenters expect to be built inside a scene.
    QGraphicsScene scene;
    auto root = new QGraphicsRectItem;
    scene.addItem(root);

    auto item = new Process::NodeItem{
        *proc, presenter->context(), itv.duration.defaultDuration(), root};
    spin(100);

    // The placement helpers read this back.
    CHECK(proc->size().width() > 0.);
    CHECK(proc->size().height() > 0.);

    delete item;
    spin(20);
  });
}

namespace
{
QGraphicsScene& documentScene(score::Document& doc)
{
  auto pr = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc);
  REQUIRE(pr);
  return pr->view().scene();
}

Process::NodeItem* nodeOf(score::Document& doc, const Process::ProcessModel& p)
{
  for(auto item : documentScene(doc).items())
    if(auto node = dynamic_cast<Process::NodeItem*>(item); node && &node->model() == &p)
      return node;
  return nullptr;
}

Scenario::NodalIntervalView* nodalViewOf(score::Document& doc, const Process::ProcessModel& p)
{
  for(auto item : documentScene(doc).items())
    if(auto n = dynamic_cast<Scenario::NodalIntervalView*>(item))
      for(auto child : n->nodeContainer().childItems())
        if(auto node = dynamic_cast<Process::NodeItem*>(child); node && &node->model() == &p)
          return n;
  return nullptr;
}

//! Part of `view` shown in the document's view, in `view` coordinates
QRectF shownPart(score::Document& doc, Scenario::NodalIntervalView& view)
{
  auto& gv = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc)
                 ->view()
                 .view();
  const QRectF r{
      view.mapFromScene(gv.mapToScene(0, 0)),
      view.mapFromScene(gv.mapToScene(gv.width(), gv.height()))};
  return r.intersected(view.boundingRect());
}
}

TEST_CASE(
    "A node added after a folded one lands beside it, in view",
    "[integration][nodal][gui][reveal]")
{
  // A folded node keeps its unfolded size in the model, to unfold back to it:
  // a plug-in with a bank of controls is drawn as a small box of its ports
  // while its stored size is several times larger. Chaining after it from the
  // stored size dropped the new node far to the right of what is drawn, and
  // scrolled the view away from the selected node to show it.
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto panel = ctx.findPanel<Library::ProcessPanel>();
    if(!panel)
    {
      WARN("no library panel: score_plugin_library not loaded");
      return;
    }

    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& itv = baseInterval(*doc);

    auto presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter != nullptr);
    presenter->setNodalMode(true);
    spin(50);

    Library::ProcessData dat;
    static_cast<Process::ProcessData&>(dat) = automationData();

    auto first = createProcess(*doc, itv, dat, QPointF{52., -27.});
    REQUIRE(first);
    first->setFoldMode(Process::FoldMode::Folded);
    spin(200);
    // The size a large unfolded node published before it was folded
    first->setSize({791., 388.});
    spin(50);

    auto* view = nodalViewOf(*doc, *first);
    REQUIRE(view);
    auto* firstNode = nodeOf(*doc, *first);
    REQUIRE(firstNode);

    // Zoomed in, the folded node on the left of the view, with room after it
    view->zoomTo(1.1);
    spin(50);
    const QRectF shown = shownPart(*doc, *view);
    REQUIRE(!shown.isEmpty());
    {
      const QRectF r = view->mapRectFromScene(firstNode->sceneBoundingRect());
      view->panBy(QPointF{shown.left() + 0.2 * shown.width(), shown.center().y()}
                  - r.center());
      spin(50);
    }
    const QRectF firstRect = view->mapRectFromScene(firstNode->sceneBoundingRect());
    REQUIRE(firstRect.width() < 0.5 * first->size().width() * view->zoom());
    REQUIRE(shown.contains(firstRect));

    const double zoom = view->zoom();
    const QPointF containerPos = view->nodeContainer().pos();

    score::SelectionDispatcher{doc->context().selectionStack}.select(*first);
    spin(20);

    const auto before = itv.processes.size();
    // What a double-click in the library panel emits.
    panel->processWidget().processView().doubleClicked(dat);
    spin(300);
    REQUIRE(itv.processes.size() == before + 1);

    const Process::ProcessModel* added{};
    for(const Process::ProcessModel& p : itv.processes)
      if(&p != first && p.concreteKey() == dat.key)
        added = &p;
    REQUIRE(added != nullptr);
    auto* addedNode = nodeOf(*doc, *added);
    REQUIRE(addedNode);

    const QRectF drawnFirst = view->mapRectFromScene(firstNode->sceneBoundingRect());
    const QRectF drawnAdded = view->mapRectFromScene(addedNode->sceneBoundingRect());
    const QRectF shownAfter = shownPart(*doc, *view);
    INFO("first " << drawnFirst.x() << " " << drawnFirst.y() << " " << drawnFirst.width()
                  << "x" << drawnFirst.height() << ", added " << drawnAdded.x() << " "
                  << drawnAdded.y() << " " << drawnAdded.width() << "x"
                  << drawnAdded.height() << ", shown " << shownAfter.x() << " "
                  << shownAfter.y() << " " << shownAfter.width() << "x"
                  << shownAfter.height());

    // Beside what is drawn: past its right edge, by no more than the margin
    // between chained nodes.
    CHECK(!drawnAdded.intersects(drawnFirst));
    CHECK(drawnAdded.left() >= drawnFirst.right());
    CHECK(
        drawnAdded.left() - drawnFirst.right()
        <= (Scenario::nodeHorizontalMargin + 10.) * zoom);
    CHECK(std::abs(drawnAdded.top() - drawnFirst.top()) < 1.);

    // There was room for it in the view: neither node moved off screen.
    CHECK(view->zoom() == zoom);
    CHECK(QLineF{view->nodeContainer().pos(), containerPos}.length() < 0.5);
    CHECK(shownAfter.contains(drawnFirst));
    CHECK(shownAfter.contains(drawnAdded));
  });
}

TEST_CASE(
    "Double-clicking the library with nothing selected adds where the view is",
    "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto panel = ctx.findPanel<Library::ProcessPanel>();
    if(!panel)
    {
      WARN("no library panel: score_plugin_library not loaded");
      return;
    }

    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);
    auto& itv = baseInterval(*doc);

    auto presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter != nullptr);
    presenter->setNodalMode(true);
    spin(50);

    Library::ProcessData dat;
    static_cast<Process::ProcessData&>(dat) = automationData();
    auto first = createProcess(*doc, itv, dat, QPointF{400., 400.});
    REQUIRE(first);
    spin(200);

    Scenario::NodalIntervalView* nodal{};
    for(auto item : presenter->view().scene().items())
      if(auto n = dynamic_cast<Scenario::NodalIntervalView*>(item))
        nodal = n;
    REQUIRE(nodal != nullptr);

    // Somewhere else in the canvas, far from the node and from the origin
    nodal->panBy(QPointF{-2500., -1700.});
    spin(20);
    const QPointF center = nodal->viewCenter();
    REQUIRE(QLineF{center, first->position()}.length() > 1000.);

    const auto added_after = [&](std::size_t before) -> const Process::ProcessModel* {
      if(itv.processes.size() != before + 1)
        return nullptr;
      const Process::ProcessModel* last{};
      for(const Process::ProcessModel& p : itv.processes)
        if(!last || p.id().val() > last->id().val())
          last = &p;
      return last;
    };

    doc->context().selectionStack.clear();
    auto before = itv.processes.size();
    panel->processWidget().processView().doubleClicked(dat);
    spin(50);
    const auto* a = added_after(before);
    REQUIRE(a != nullptr);
    // Over the middle of the view, whatever size the node turns out to have
    CHECK(nodeRect(*a).contains(center));
    CHECK(QLineF{nodeRect(*a).center(), center}.length() < 60.);

    // Another one: still there, next to the first rather than on it
    doc->context().selectionStack.clear();
    before = itv.processes.size();
    panel->processWidget().processView().doubleClicked(dat);
    spin(50);
    const auto* b = added_after(before);
    REQUIRE(b != nullptr);
    REQUIRE(b != a);
    CHECK(!nodeRect(*b).intersects(nodeRect(*a)));
    CHECK(QLineF{nodeRect(*b).center(), center}.length() < 400.);
  });
}

TEST_CASE("Nodes made out of sight are not one over the other", "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = baseInterval(*doc);
    const auto& root = *itv.processes.begin();
    // In the timeline, they have no size yet
    for(int i = 0; i < 3; i++)
      REQUIRE(createProcess(
          *doc, itv, automationData(), Scenario::newProcessPositionAfter(itv, root)));
    auto p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        *doc);
    REQUIRE(p);
    p->setNodalMode(true);
    spin(200);
    for(const auto& a : itv.processes)
      for(const auto& b : itv.processes)
        if(&a != &b)
          CHECK_FALSE(nodeRect(a).intersects(nodeRect(b)));
  });
}

TEST_CASE("A process dropped beside a node does not cover it", "[integration][nodal][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = baseInterval(*doc);
    auto p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        *doc);
    REQUIRE(p);
    p->setNodalMode(true);
    spin(100);
    // Without a size until it is drawn
    Process::ProcessData gain;
    for(auto& factory : ctx.interfaces<Process::ProcessFactoryList>())
      if(factory.prettyName() == "Gain")
        gain.key = factory.concreteKey();
    if(gain.key == decltype(gain.key){})
      SKIP("No Gain");
    const auto there = createProcess(*doc, itv, gain, QPointF{2000., 2000.});
    REQUIRE(there);
    spin(100);

    QMimeData mime;
    Mime<Process::ProcessData>::Serializer{mime}.serialize(gain);
    const QPointF a = there->position();
    // All around it: as it is drawn, with its title
    for(double x = -260.; x <= 260.; x += 65.)
      for(double y = -180.; y <= 180.; y += 10.)
        {
          const QPointF by{x, y};
          INFO(by.x() << " " << by.y());
          const auto before = itv.processes.size();
          REQUIRE(Scenario::DropProcessInInterval{}.drop(doc->context(), itv, a + by, mime));
          spin(30);
          REQUIRE(itv.processes.size() == before + 1);
          std::vector<QRectF> nodes;
          for(const auto& proc : itv.processes)
            nodes.push_back(nodeOf(*doc, proc)->sceneBoundingRect().adjusted(1., 1., -1., -1.));
          for(std::size_t i = 0; i < nodes.size(); i++)
            for(std::size_t j = 0; j < i; j++)
              CHECK_FALSE(nodes[i].intersects(nodes[j]));
          doc->commandStack().undo();
          spin(10);
          CHECK(itv.processes.size() == before);
        }
  });
}
