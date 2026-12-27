// In a corner of the Nodes view: all the nodes, small, with the part shown
// framed. By default it shows while some nodes are out of the view; clicking
// in it brings that part of the canvas to the middle of the view.
#include <Scenario/Document/Interval/FullView/NodalIntervalView.hpp>
#include <Scenario/Document/ScenarioDocument/CentralNodalDisplay.hpp>
#include <Scenario/Document/ScenarioDocument/NodalOverview.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortType.hpp>
#include <Process/Process.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentView.hpp>

#include <QApplication>
#include <QGraphicsView>
#include <QMouseEvent>
#include <QPointer>
#include <QWheelEvent>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/Project.hpp>

namespace
{
// Any effect: avnd's Counter (Control/Mappings) is always built
const QString counter = QStringLiteral("acdc0a7e-676f-462c-b46d-c6cd99fa74a2");

struct ModeGuard
{
  Scenario::NodalOverview::Mode before = Scenario::NodalOverview::mode();
  ~ModeGuard() { Scenario::NodalOverview::setMode(before); }
};
}

TEST_CASE(
    "The Nodes view shows an overview while some nodes are out of view",
    "[integration][gui][nodal][minimap]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    ModeGuard guard;
    Scenario::NodalOverview::setMode(Scenario::NodalOverview::Automatic);

    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    QWidget* w = doc->view()->widget();
    w->window()->resize(1400, 900);
    w->window()->show();
    score::test::settle();

    auto near = score::test::add_process(*doc, counter, {});
    if(!near)
      SKIP("avnd Counter not built");
    auto far = score::test::add_process(*doc, counter, {});
    REQUIRE(far);
    near->setPosition({0., 0.});
    far->setPosition({6000., 4000.});

    auto p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        *doc);
    REQUIRE(p);
    p->setNodalMode(true);
    score::test::settle();
    auto& gv = p->view().view();
    auto overview = static_cast<Scenario::NodalOverview*>(
        gv.findChild<QWidget*>(QStringLiteral("NodalOverview")));
    REQUIRE(overview);

    // The canvas fitted on the near node: the far one is out of view
    Scenario::NodalIntervalView* canvas{};
    for(auto item : gv.scene()->items())
      if((canvas = dynamic_cast<Scenario::NodalIntervalView*>(item)))
        break;
    REQUIRE(canvas);
    const auto nodeRect = [&](const Process::ProcessModel& proc) {
      for(const QGraphicsItem* n : canvas->nodeItems())
        if(&static_cast<const Process::NodeItem*>(n)->model() == &proc)
          return n->mapRectToParent(n->boundingRect());
      FAIL("no node for the process");
      return QRectF{};
    };
    canvas->rescale();
    canvas->panBy(
        canvas->mapFromScene(gv.mapToScene(gv.viewport()->rect().center()))
        - canvas->mapFromScene(canvas->nodeContainer().mapToScene(nodeRect(*near).center())));
    score::test::settle();
    REQUIRE(!overview->shownRect().contains(nodeRect(*far)));
    CHECK(overview->isVisible());
    // In the view's bottom-right corner
    CHECK(overview->geometry().right() > gv.viewport()->width() * 3 / 4);
    CHECK(overview->geometry().bottom() > gv.viewport()->height() * 3 / 4);

    SECTION("A click on a node in it brings that node to the middle of the view")
    {
      const QPoint at = overview->toOverview(nodeRect(*far).center()).toPoint();
      score::test::mouseClick(*overview, at);
      score::test::settle();
      const QPointF middle
          = canvas->nodeContainer().mapFromScene(gv.mapToScene(gv.viewport()->rect().center()));
      // Within what an overview pixel covers
      const double tolerance = 2. / (overview->toOverview({1., 0.}) - overview->toOverview({0., 0.})).x();
      CHECK(std::abs(middle.x() - nodeRect(*far).center().x()) <= tolerance);
      CHECK(std::abs(middle.y() - nodeRect(*far).center().y()) <= tolerance);
      CHECK(overview->shownRect().intersects(nodeRect(*far)));
    }

    SECTION("Everything in view: no overview, unless asked for always")
    {
      canvas->recenter();
      score::test::settle();
      REQUIRE(overview->shownRect().contains(nodeRect(*far)));
      REQUIRE(overview->shownRect().contains(nodeRect(*near)));
      CHECK(!overview->isVisible());

      // Setting it is enough: the choice is the same for every document
      Scenario::NodalOverview::setMode(Scenario::NodalOverview::Always);
      CHECK(overview->isVisible());
    }

    SECTION("Never: not even with nodes out of view")
    {
      Scenario::NodalOverview::setMode(Scenario::NodalOverview::Hidden);
      CHECK(!overview->isVisible());
    }

    const auto pixelNear = [&](QPointF at, QColor c) {
      // At one pixel per point, whatever the screen's scale
      QImage img{overview->size(), QImage::Format_RGB32};
      overview->render(&img);
      for(int y = at.y() - 6; y <= at.y() + 6; y++)
        for(int x = at.x() - 6; x <= at.x() + 6; x++)
          if(img.rect().contains(x, y))
            if(const QRgb p = img.pixel(x, y);
               std::abs(qRed(p) - c.red()) < 12 && std::abs(qGreen(p) - c.green()) < 12
               && std::abs(qBlue(p) - c.blue()) < 12)
              return true;
      return false;
    };

    SECTION("A selected node is edged in the accent, and in its output's colour")
    {
      const QPointF at = overview->toOverview(nodeRect(*far).center());
      const QColor accent = overview->palette().color(QPalette::Highlight);
      REQUIRE(!far->outlets().empty());
      const QColor type = Process::portBrush(far->outlets().front()->type()).color();
      doc->context().selectionStack.clear();
      score::test::settle();
      CHECK(!pixelNear(at, accent));
      doc->context().selectionStack.pushNewSelection({far});
      score::test::settle();
      CHECK(pixelNear(at, accent));
      CHECK(pixelNear(at, type));
    }

    SECTION("The cables are drawn between the nodes")
    {
      const auto shot = [&] {
        QImage img{overview->size(), QImage::Format_RGB32};
        // Seen through the panel
        img.fill(Qt::black);
        overview->render(&img);
        return img;
      };
      const auto before = shot();
      auto& model = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(*doc);
      CommandDispatcher<>{doc->context().commandStack}.submit(new Dataflow::CreateCable{
          model, getStrongId(model.cables), Process::CableType::ImmediateGlutton,
          *near->outlets().front(), *far->inlets().front()});
      score::test::settle();
      const auto after = shot();
      // Half way, where there is no node
      const int x = (overview->toOverview(nodeRect(*near).center()).x()
                     + overview->toOverview(nodeRect(*far).center()).x())
                    / 2.;
      const auto line = [&](const QImage& img) {
        int res = 0;
        for(int y = 0; y < img.height(); y++)
          res += img.pixel(x, y) != before.pixel(x, y);
        return res;
      };
      CHECK(line(after) > 0);
      doc->commandStack().undo();
      score::test::settle();
      CHECK(shot() == before);
    }

    SECTION("The view getting another viewport, as OpenGL does on play, keeps it")
    {
      QPointer<QWidget> guard = overview;
      gv.setViewport(new QWidget);
      score::test::settle();
      REQUIRE(guard);
      CHECK(overview->isVisible());
      // and over it: what is at its middle is the overview
      CHECK(gv.childAt(overview->geometry().center()) == overview);
    }

    SECTION("It stays in the corner when the view is resized")
    {
      const QSize before = gv.viewport()->size();
      w->window()->resize(1700, 1000);
      score::test::settle();
      REQUIRE(gv.viewport()->size() != before);
      const QRect vp = gv.viewport()->geometry();
      CHECK(vp.right() - overview->geometry().right() < 20);
      CHECK(vp.bottom() - overview->geometry().bottom() < 20);
      CHECK(vp.contains(overview->geometry()));
    }

    SECTION("The wheel over it zooms around the middle of the view")
    {
      const auto middle = [&] {
        return canvas->nodeContainer().mapFromScene(
            gv.mapToScene(gv.viewport()->rect().center()));
      };
      const QPointF before = middle();
      const double zoom = canvas->zoom();
      const QPointF at{overview->width() / 2., overview->height() / 2.};
      QWheelEvent wheel{
          at, overview->mapToGlobal(at), QPoint{}, QPoint{0, 120}, Qt::NoButton,
          Qt::NoModifier, Qt::NoScrollPhase, false};
      QApplication::sendEvent(overview, &wheel);
      score::test::settle();
      CHECK(canvas->zoom() > zoom);
      CHECK(QLineF{middle(), before}.length() < 5.);
    }

    SECTION("Moving the pointer over it does not reach what is below")
    {
      CHECK(overview->hasMouseTracking());
      QMouseEvent move{
          QEvent::MouseMove, QPointF{20, 20}, overview->mapToGlobal(QPointF{20, 20}),
          Qt::NoButton, Qt::NoButton, Qt::NoModifier};
      move.ignore();
      QApplication::sendEvent(overview, &move);
      CHECK(move.isAccepted());
    }
  });
}
