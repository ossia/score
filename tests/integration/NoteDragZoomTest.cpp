// A note of a piano roll dragged in a zoomed node view follows the mouse:
// the node view zooms by scaling its items, so the drag is measured in the
// piano roll's own coordinates, not the scene's.
#include <Process/Commands/Properties.hpp>
#include <Process/Process.hpp>

#include <Midi/Commands/AddNote.hpp>
#include <Midi/MidiProcess.hpp>
#include <Midi/MidiView.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/FullView/NodalIntervalView.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>

#include <QGraphicsSceneMouseEvent>
#include <QGuiApplication>
#include <QWindow>
#include <qpa/qwindowsysteminterface.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>

namespace
{
void mouse(
    QGraphicsScene& scene, QGraphicsItem& item, QEvent::Type type, QPointF at,
    QPointF down)
{
  QGraphicsSceneMouseEvent e{type};
  e.setScenePos(at);
  e.setPos(item.mapFromScene(at));
  e.setButtonDownScenePos(Qt::LeftButton, down);
  e.setButtonDownPos(Qt::LeftButton, item.mapFromScene(down));
  // A view showing the scene at 1:1: what the drag threshold measures
  e.setScreenPos(at.toPoint());
  e.setButtonDownScreenPos(Qt::LeftButton, down.toPoint());
  e.setButton(Qt::LeftButton);
  e.setButtons(type == QEvent::GraphicsSceneMouseRelease ? Qt::NoButton : Qt::LeftButton);
  scene.sendEvent(&item, &e);
}
}

TEST_CASE("A note dragged in a zoomed node view follows the mouse", "[midi][nodal][zoom][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(presenter);
    presenter->setNodalMode(true);
    score::test::settle();

    auto& root = score::test::base_interval(*doc);
    Midi::ProcessModel* roll{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      roll = static_cast<Midi::ProcessModel*>(m.createProcessInNewSlot(
          root, Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}, QPointF{0., 0.}));
      REQUIRE(roll);
      m.submit(new Process::ResizeNode{*roll, QSizeF{800., 300.}});
      std::vector<Midi::NoteData> notes{{0.1, 0.1, 60, 100}};
      m.submit(new Midi::ReplaceNotes{*roll, notes, 55, 66, roll->duration()});
      m.commit();
    }
    score::test::settle();

    auto& scene = presenter->view().scene();
    Scenario::NodalIntervalView* nodal{};
    for(auto* item : scene.items())
      if(auto* n = dynamic_cast<Scenario::NodalIntervalView*>(item))
        nodal = n;
    REQUIRE(nodal);

    const auto noteItem = [&]() -> QGraphicsItem* {
      for(auto* item : scene.items())
        if(dynamic_cast<Midi::View*>(item))
          for(auto* child : item->childItems())
            if(child->flags() & QGraphicsItem::ItemIsMovable)
              return child;
      return nullptr;
    };

    for(double level : {-3.8, 0., 3.8}) // about x0.5, x1, x2
    {
      nodal->zoomTo(level);
      score::test::settle();
      auto* note = noteItem();
      REQUIRE(note);
      const double scale = note->sceneTransform().m11();
      INFO("zoom " << scale);
      const QPointF start = note->mapToScene(note->boundingRect().center());
      const QPointF end = start + QPointF{160., 0.};
      mouse(scene, *note, QEvent::GraphicsSceneMousePress, start, start);
      mouse(scene, *note, QEvent::GraphicsSceneMouseMove, end, start);
      const double moved = note->mapToScene(note->boundingRect().center()).x() - start.x();
      INFO("moved " << moved << " for 160 of the mouse");
      // As far as the mouse, give or take the snapping to the grid
      CHECK(moved > 160. * 0.75);
      CHECK(moved < 160. * 1.25);
      mouse(scene, *note, QEvent::GraphicsSceneMouseRelease, end, start);
      score::test::settle();
      doc->commandStack().undo();
      score::test::settle();
    }
  });
}

TEST_CASE("A note clicked without being dragged stays where it is", "[midi][click][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(presenter);
    auto& root = score::test::base_interval(*doc);
    Midi::ProcessModel* roll{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      roll = static_cast<Midi::ProcessModel*>(m.createProcessInNewSlot(
          root, Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}));
      REQUIRE(roll);
      // Off any line of a grid
      std::vector<Midi::NoteData> notes{{0.1013, 0.1, 60, 100}};
      m.submit(new Midi::ReplaceNotes{*roll, notes, 55, 66, roll->duration()});
      m.commit();
    }
    score::test::settle();
    auto& scene = presenter->view().scene();
    QGraphicsItem* note{};
    for(auto* item : scene.items())
      if(dynamic_cast<Midi::View*>(item))
        for(auto* child : item->childItems())
          if(child->flags() & QGraphicsItem::ItemIsMovable)
            note = child;
    REQUIRE(note);
    const auto& model = *roll->notes.begin();
    const double start = model.start();
    const auto undo = doc->commandStack().size();
    const QPointF at = note->mapToScene(note->boundingRect().center());
    const QPointF x0 = note->scenePos();

    // Pressed, the hand shaking a pixel, released where it was pressed
    mouse(scene, *note, QEvent::GraphicsSceneMousePress, at, at);
    mouse(scene, *note, QEvent::GraphicsSceneMouseMove, at + QPointF{1., 0.}, at);
    mouse(scene, *note, QEvent::GraphicsSceneMouseRelease, at, at);
    score::test::settle();
    CHECK(model.start() == start);
    CHECK(note->scenePos() == x0);
    CHECK(doc->commandStack().size() == undo);

    // Dragged: moved, and that is one undo step
    const QPointF distant = at + QPointF{80., 0.};
    mouse(scene, *note, QEvent::GraphicsSceneMousePress, at, at);
    mouse(scene, *note, QEvent::GraphicsSceneMouseMove, distant, at);
    mouse(scene, *note, QEvent::GraphicsSceneMouseRelease, distant, at);
    score::test::settle();
    CHECK(model.start() != start);
    REQUIRE(doc->commandStack().size() == undo + 1);
    doc->commandStack().undo();
    score::test::settle();
    CHECK(roll->notes.begin()->start() == start);
  });
}

TEST_CASE("A note resized near its start keeps what was dragged", "[midi][resize][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto& settings = ctx.settings<Scenario::Settings::Model>();
    settings.setMeasureBars(true);
    settings.setMagneticMeasures(true);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(presenter);
    auto& root = score::test::base_interval(*doc);
    REQUIRE(root.hasTimeSignature());
    Midi::ProcessModel* roll{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      roll = static_cast<Midi::ProcessModel*>(m.createProcessInNewSlot(
          root, Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}));
      REQUIRE(roll);
      // On the second bar line, a bar long
      const double bar = double(4 * ossia::quarter_duration<int64_t>) / roll->duration().impl;
      std::vector<Midi::NoteData> notes{{bar, bar, 60, 100}};
      m.submit(new Midi::ReplaceNotes{*roll, notes, 55, 66, roll->duration()});
      m.commit();
    }
    score::test::settle();
    auto& scene = presenter->view().scene();
    QGraphicsItem* note{};
    for(auto* item : scene.items())
      if(dynamic_cast<Midi::View*>(item))
        for(auto* child : item->childItems())
          if(child->flags() & QGraphicsItem::ItemIsMovable)
            note = child;
    REQUIRE(note);
    const double width = note->boundingRect().width();
    REQUIRE(width > 20.);

    // Its end, from its right edge to 3 px after its start
    const QPointF edge = note->mapToScene(QPointF{width - 1., 2.});
    const QPointF nearby = note->mapToScene(QPointF{3., 2.});
    mouse(scene, *note, QEvent::GraphicsSceneMousePress, edge, edge);
    mouse(scene, *note, QEvent::GraphicsSceneMouseMove, nearby, edge);
    mouse(scene, *note, QEvent::GraphicsSceneMouseRelease, nearby, edge);
    score::test::settle();
    INFO("width " << note->boundingRect().width());
    CHECK(note->boundingRect().width() > 2.5);
  });
}

TEST_CASE("A note dragged with Ctrl is placed freely", "[midi][snap][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto& settings = ctx.settings<Scenario::Settings::Model>();
    settings.setMeasureBars(true);
    settings.setMagneticMeasures(true);
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(presenter);
    auto& root = score::test::base_interval(*doc);
    Midi::ProcessModel* roll{};
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      roll = static_cast<Midi::ProcessModel*>(m.createProcessInNewSlot(
          root, Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}));
      REQUIRE(roll);
      std::vector<Midi::NoteData> notes{{0.1013, 0.05, 60, 100}};
      m.submit(new Midi::ReplaceNotes{*roll, notes, 55, 66, roll->duration()});
      m.commit();
    }
    score::test::settle();
    auto& scene = presenter->view().scene();
    QGraphicsItem* note{};
    for(auto* item : scene.items())
      if(dynamic_cast<Midi::View*>(item))
        for(auto* child : item->childItems())
          if(child->flags() & QGraphicsItem::ItemIsMovable)
            note = child;
    REQUIRE(note);
    // A window for the key events, which is what tells the application
    QWindow keys;
    keys.show();
    score::test::settle();
    auto* window = &keys;

    // Ctrl held: as far as the mouse, not to a line
    QWindowSystemInterface::handleKeyEvent<QWindowSystemInterface::SynchronousDelivery>(
        window, QEvent::KeyPress, Qt::Key_Control, Qt::ControlModifier);
    REQUIRE(QGuiApplication::keyboardModifiers() & Qt::ControlModifier);
    const double x0 = note->scenePos().x();
    const QPointF at = note->mapToScene(note->boundingRect().center());
    const QPointF to = at + QPointF{37., 0.};
    mouse(scene, *note, QEvent::GraphicsSceneMousePress, at, at);
    mouse(scene, *note, QEvent::GraphicsSceneMouseMove, to, at);
    const double moved = note->scenePos().x() - x0;
    mouse(scene, *note, QEvent::GraphicsSceneMouseRelease, to, at);
    QWindowSystemInterface::handleKeyEvent<QWindowSystemInterface::SynchronousDelivery>(
        window, QEvent::KeyRelease, Qt::Key_Control, Qt::NoModifier);
    score::test::settle();
    CHECK(std::abs(moved - 37.) < 0.5);
  });
}

TEST_CASE("The note names follow where the piano roll is in its slot", "[midi][names][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(presenter);
    auto& root = score::test::base_interval(*doc);
    {
      Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      REQUIRE(m.createProcessInNewSlot(
          root, Metadata<ConcreteKey_k, Midi::ProcessModel>::get(), {}));
      m.commit();
    }
    score::test::settle();
    Midi::View* view{};
    for(auto* item : presenter->view().scene().items())
      if(auto* v = dynamic_cast<Midi::View*>(item))
        view = v;
    REQUIRE(view);
    QGraphicsItem* names{};
    for(auto* child : view->childItems())
      if(child->zValue() >= 1000.)
        names = child;
    REQUIRE(names);
    // Moved in its slot, as a start offset does: the names stay at the slot's
    // left edge, which is where the scene is told they are
    view->setPos(-120., 0.);
    CHECK(names->boundingRect().left() == Catch::Approx(120.));
    view->setPos(0., 0.);
    CHECK(names->boundingRect().left() == Catch::Approx(0.));
  });
}
