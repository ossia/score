// Integration test: dropping an effect (a time-independent process) on an
// interval of a scenario creates a nodal slot for it. The node shows up
// centered in that slot, and the slot is as tall as the node. The nodes of a
// snippet dropped on an interval all show in its nodal slot, whether it is
// new or held nodes already.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Platform.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Document/Interval/FullView/NodalIntervalView.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Library/Snippets.hpp>

#include <Effect/EffectLayer.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/graphics/ZoomItem.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QContextMenuEvent>
#include <QGraphicsSceneWheelEvent>
#include <QMenu>
#include <QTemporaryDir>
#include <QTimer>

#include <QScrollBar>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <optional>

using Catch::Approx;

namespace
{
using score::test::run_events_for;

Process::NodeItem* nodeOf(Scenario::NodalIntervalView& v, const Process::ProcessModel& p)
{
  for(auto item : v.nodeContainer().childItems())
    if(auto n = dynamic_cast<Process::NodeItem*>(item))
      if(&n->model() == &p)
        return n;
  return nullptr;
}

//! The nodal canvas showing `p`: the only one, the interval's nodal slot.
Scenario::NodalIntervalView* nodalViewOf(score::Document& doc, const Process::ProcessModel& p)
{
  auto pr = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc);
  REQUIRE(pr);
  for(auto item : pr->view().scene().items())
    if(auto n = dynamic_cast<Scenario::NodalIntervalView*>(item))
      if(nodeOf(*n, p))
        return n;
  return nullptr;
}

//! The part of the nodal slot that the document's view shows, in scene
//! coordinates.
QRectF visibleSlot(score::Document& doc, Scenario::NodalIntervalView& v)
{
  auto p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc);
  auto& gv = p->view().view();
  const QRectF viewRect
      = gv.mapToScene(gv.viewport()->rect()).boundingRect();
  return v.sceneBoundingRect().intersected(viewRect);
}

// Any effect: avnd's Counter (Control/Mappings) is always built.
const auto effect_key
    = UuidKey<Process::ProcessModel>{"acdc0a7e-676f-462c-b46d-c6cd99fa74a2"};
const auto float_key
    = UuidKey<Process::ProcessModel>{"ee3a50c0-a202-4f51-a26d-be57a939997d"};

//! After \p previous, or at the start.
Scenario::IntervalModel& newInterval(
    score::Document& doc, double msecs = 10000.,
    const Scenario::IntervalModel* previous = nullptr)
{
  auto& scenar = score::test::base_scenario(doc);
  auto create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
      scenar, previous ? previous->endState() : scenar.states.begin()->id(),
      (previous ? previous->date() + previous->duration.defaultDuration()
                : TimeVal::zero())
          + TimeVal::fromMsecs(msecs),
      0.1, false};
  const auto id = create->createdInterval();
  CommandDispatcher<>{doc.context().commandStack}.submit(create);
  score::test::settle();
  return scenar.interval(id);
}

//! Drops the effect \p key on \p itv as the library does, in a new nodal slot,
//! and lets its node settle on the size it only reaches some time after being
//! created. Null when the effect is not built.
Process::ProcessModel* dropEffect(
    score::Document& doc, Scenario::IntervalModel& itv,
    const UuidKey<Process::ProcessModel>& key)
{
  Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, doc.context()};
  auto proc = m.createProcessInNewSlot(itv, key, {}, QPointF{});
  if(!proc)
    return nullptr;
  m.commit();
  run_events_for(300);
  return proc;
}

}

TEST_CASE(
    "An effect dropped on an interval is centered in its new nodal slot, which fits it",
    "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = newInterval(*doc);
    auto proc = dropEffect(*doc, itv, effect_key);
    if(!proc)
      SKIP("avnd Counter not built");
    REQUIRE(proc->flags() & Process::ProcessFlags::TimeIndependent);

    auto& sv = itv.smallView();
    auto slot = std::find_if(sv.begin(), sv.end(), [](auto& s) { return s.nodal; });
    REQUIRE(slot != sv.end());

    auto nodal = nodalViewOf(*doc, *proc);
    REQUIRE(nodal);
    auto node = nodeOf(*nodal, *proc);
    REQUIRE(node);

    const QRectF nodeRect = node->sceneBoundingRect();
    const QRectF visible = visibleSlot(*doc, *nodal);
    INFO("node " << nodeRect.x() << "," << nodeRect.y() << " " << nodeRect.width() << "x"
                 << nodeRect.height());
    INFO("visible slot " << visible.x() << "," << visible.y() << " " << visible.width()
                         << "x" << visible.height());
    INFO("slot height " << slot->height);

    // The whole node is visible
    CHECK(visible.contains(nodeRect));
    // Centered
    CHECK(nodeRect.center().x() == Approx(visible.center().x()).margin(2.));
    CHECK(nodeRect.center().y() == Approx(visible.center().y()).margin(2.));
    // The slot fits the node: a small margin above and below
    CHECK(slot->height >= nodeRect.height());
    CHECK(slot->height <= nodeRect.height() + 40.);
    const double fitted = slot->height;

    // Undo the drop, redo it: the same slot again
    doc->commandStack().undo();
    run_events_for(100);
    CHECK(std::none_of(
        itv.smallView().begin(), itv.smallView().end(), [](auto& s) { return s.nodal; }));
    doc->commandStack().redo();
    run_events_for(300);
    REQUIRE(!itv.processes.empty());
    auto& sv2 = itv.smallView();
    auto slot2 = std::find_if(sv2.begin(), sv2.end(), [](auto& s) { return s.nodal; });
    REQUIRE(slot2 != sv2.end());
    CHECK(slot2->height == Approx(fitted));
    auto& redone = *itv.processes.begin();
    auto nodal2 = nodalViewOf(*doc, redone);
    REQUIRE(nodal2);
    auto node2 = nodeOf(*nodal2, redone);
    REQUIRE(node2);
    const QRectF nodeRect2 = node2->sceneBoundingRect();
    const QRectF visible2 = visibleSlot(*doc, *nodal2);
    CHECK(visible2.contains(nodeRect2));
    CHECK(nodeRect2.center().x() == Approx(visible2.center().x()).margin(2.));
    CHECK(nodeRect2.center().y() == Approx(visible2.center().y()).margin(2.));
  });
}

TEST_CASE(
    "A node dropped on a box smaller than it is zoomed out to fit in it",
    "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    for(double msecs : {5000., 2000.})
    {
      INFO(msecs);
      auto doc = score::test::new_document(app);
      REQUIRE(doc);
      auto proc = dropEffect(*doc, newInterval(*doc, msecs), effect_key);
      if(!proc)
        SKIP("avnd Counter not built");
      auto nodal = nodalViewOf(*doc, *proc);
      REQUIRE(nodal);
      auto node = nodeOf(*nodal, *proc);
      REQUIRE(node);

      const QRectF visible = visibleSlot(*doc, *nodal);
      const QRectF nodeRect = node->sceneBoundingRect();
      CAPTURE(nodeRect.left(), nodeRect.right(), visible.left(), visible.right());
      CHECK(nodal->zoom() < 1.);
      CHECK(visible.adjusted(-1., -1., 1., 1.).contains(nodeRect));
      // Right of the zoom buttons, which end at 25
      CHECK(nodeRect.left() >= visible.left() + 25.);
    }
  });
}

TEST_CASE(
    "A node larger than its slot shows its start when the slot is first shown",
    "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto pr = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        *doc);
    REQUIRE(pr);
    auto& itv = newInterval(*doc, 2000.);
    auto& other = newInterval(*doc, 2000., &itv);
    pr->setDisplayedInterval(&other);
    run_events_for(100);
    auto proc = dropEffect(*doc, itv, effect_key);
    if(!proc)
      SKIP("avnd Counter not built");
    pr->setDisplayedInterval(&score::test::base_interval(*doc));
    run_events_for(300);
    auto nodal = nodalViewOf(*doc, *proc);
    REQUIRE(nodal);
    auto node = nodeOf(*nodal, *proc);
    REQUIRE(node);

    const QRectF visible = visibleSlot(*doc, *nodal);
    const QRectF nodeRect = node->sceneBoundingRect();
    REQUIRE(nodeRect.width() > visible.width());
    CHECK(nodeRect.left() >= visible.left() + 25.);
    CHECK(nodeRect.left() <= visible.left() + 40.);
    CHECK(nodeRect.top() >= visible.top() - 1.);
    CHECK(nodal->zoom() == 1.);
  });
}

TEST_CASE(
    "A snippet dropped on an interval shows all its nodes in the nodal slot",
    "[integration][nodal][gui][snippets]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    // Two effects, one under the other, saved as a snippet
    auto& source = newInterval(*doc);
    auto first = dropEffect(*doc, source, effect_key);
    if(!first)
      SKIP("avnd Counter not built");
    Scenario::Command::Macro m{
        new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
    auto second = m.createProcessInNewSlot(source, effect_key, {}, QPointF{});
    REQUIRE(second);
    m.commit();
    run_events_for(300);
    first->setPosition({0., 0.});
    second->setPosition({0., first->size().height() + 300.});
    JSONReader r;
    r.stream.StartObject();
    Process::copyProcesses(r, {first, second}, doc->context());
    r.stream.EndObject();
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto file = Scenario::writeSnippet(r.toByteArray(), dir.path(), "Pair", nullptr);
    REQUIRE(file);

    // Every node of the interval within the part of its slot the view shows
    // The nodes of the interval's processes but `before`
    const auto allShown = [&](score::Document& target, Scenario::IntervalModel& itv,
                              const Process::ProcessModel* before = nullptr) {
      bool ok = !itv.processes.empty();
      for(auto& proc : itv.processes)
      {
        if(&proc == before)
          continue;
        auto nodal = nodalViewOf(target, proc);
        REQUIRE(nodal);
        auto node = nodeOf(*nodal, proc);
        REQUIRE(node);
        // In the slot, and across in the part of it the view shows (the
        // timeline scrolls to what was added)
        const QRectF nodeRect = node->sceneBoundingRect();
        const QRectF slot = nodal->sceneBoundingRect();
        const QRectF visible = visibleSlot(target, *nodal);
        const QRectF area{visible.left(), slot.top(), visible.width(), slot.height()};
        INFO("node " << nodeRect.x() << "," << nodeRect.y() << " " << nodeRect.width() << "x"
                     << nodeRect.height() << " in " << area.x() << "," << area.y() << " "
                     << area.width() << "x" << area.height());
        const bool in = area.adjusted(-1, -1, 1, 1).contains(nodeRect);
        CHECK(in);
        ok = ok && in;
      }
      return ok;
    };

    // In another document: a scenario's start state begins one interval only
    auto target = score::test::new_document(app);
    REQUIRE(target);
    auto& itv = newInterval(*target);

    SECTION("in a new slot")
    {
      REQUIRE(Scenario::insertSnippetInInterval(target->context(), itv, QPointF{}, *file));
      run_events_for(300);
      REQUIRE(itv.processes.size() == 2);
      CHECK(allShown(*target, itv));
    }

    SECTION("in a slot with a node already")
    {
      // The view brings in what was dropped, as for a single node
      auto already = dropEffect(*target, itv, effect_key);
      REQUIRE(already);
      const auto nodalSlot = [&]() -> const Scenario::Slot& {
        auto& sv = itv.smallView();
        return *std::find_if(sv.begin(), sv.end(), [](auto& s) { return s.nodal; });
      };
      const double height = nodalSlot().height;
      REQUIRE(Scenario::insertSnippetInInterval(
          target->context(), itv, QPointF{0., 200.}, *file));
      run_events_for(300);
      REQUIRE(itv.processes.size() == 3);
      CHECK(allShown(*target, itv, already));
      // The slot is the user's: the canvas zooms out instead, the drop's
      // undo has no height to give back
      CHECK(nodalSlot().height == height);
    }
  });
}

TEST_CASE(
    "Once the user acts in the view, a node changing size leaves the canvas where it is",
    "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = newInterval(*doc);
    auto proc = dropEffect(*doc, itv, effect_key);
    if(!proc)
      SKIP("avnd Counter not built");

    auto nodal = nodalViewOf(*doc, *proc);
    REQUIRE(nodal);
    auto& container = nodal->nodeContainer();

    // A new node settling on its size: the canvas follows it.
    const QSizeF sz = proc->size();
    // Followed: the slot grows to it, or the canvas zooms out
    const auto followed = [&] {
      auto& sv = itv.smallView();
      return std::pair{
          std::find_if(sv.begin(), sv.end(), [](auto& s) { return s.nodal; })->height,
          nodal->zoom()};
    };
    const auto fitted = followed();
    proc->setSize(QSizeF{sz.width() + 600., sz.height() + 400.});
    REQUIRE(score::test::wait_until([&] { return followed() != fitted; }, 3000));
    const double followedScale = nodal->zoom();

    // The user presses in the view (to resize the node, say): from then on the
    // canvas stays put under the cursor, whatever the node's size does.
    auto pr = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    auto* vp = pr->view().view().viewport();
    const QPoint at = pr->view().view().mapFromScene(nodal->sceneBoundingRect().center());
    QMouseEvent press{
        QEvent::MouseButtonPress, QPointF(at), vp->mapToGlobal(QPointF(at)), Qt::LeftButton,
        Qt::LeftButton, Qt::NoModifier};
    QApplication::sendEvent(vp, &press);
    QMouseEvent release{
        QEvent::MouseButtonRelease, QPointF(at), vp->mapToGlobal(QPointF(at)),
        Qt::LeftButton, Qt::NoButton, Qt::NoModifier};
    QApplication::sendEvent(vp, &release);
    run_events_for(50);
    const QPointF pinned = container.pos();

    const auto slotHeight = [&] {
      auto& sv = itv.smallView();
      return std::find_if(sv.begin(), sv.end(), [](auto& s) { return s.nodal; })->height;
    };
    const double slotBefore = slotHeight();
    proc->setSize(QSizeF{sz.width() + 400., sz.height() + 300.});
    run_events_for(50);
    // Neither the canvas nor the slot around it follow the node any more.
    CHECK(slotHeight() == slotBefore);
    CHECK(container.pos() == pinned);
    CHECK(nodal->zoom() == Approx(followedScale));
    proc->setSize(sz);
    run_events_for(50);
    CHECK(container.pos() == pinned);
    CHECK(nodal->zoom() == Approx(followedScale));
  });
}

#include <score/model/Skin.hpp>

#include <QGraphicsView>
#include <QMouseEvent>

// The cursor Qt really shows: mouse moves sent to the document's view,
// approaching a Float node's Out port from below.
TEST_CASE("The hand cursor shows over a port only, in the document's view", "[integration][nodal][gui][cursor]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = newInterval(*doc);
    auto proc = dropEffect(*doc, itv, float_key);
    if(!proc)
      SKIP("avnd Float not built");

    auto nodal = nodalViewOf(*doc, *proc);
    REQUIRE(nodal);
    auto node = nodeOf(*nodal, *proc);
    REQUIRE(node);
    Dataflow::PortItem* out{};
    for(auto item : node->scene()->items())
      if(auto p = dynamic_cast<Dataflow::PortItem*>(item))
        if(&p->port() == proc->outlets()[0])
          out = p;
    REQUIRE(out);

    auto pr = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    auto& gv = pr->view().view();
    auto* vp = gv.viewport();
    for(double z : {1., 2., 4.})
    {
      CAPTURE(z);
      gv.setTransform(QTransform::fromScale(z, z));
      gv.centerOn(out->sceneCenter());
      run_events_for(30);
      const QPoint c = gv.mapFromScene(out->sceneCenter());
      const auto hand = score::Skin::instance().CursorPointingHand;
      auto isHand = [&] {
        const auto cur = vp->cursor();
        return cur.shape() == hand.shape()
               && cur.pixmap().cacheKey() == hand.pixmap().cacheKey();
      };
      // Every view pixel within 30 px of the port: the hand, and a click on the
      // port, over the drawn circle only (radius 3 and a 1.5 px pen), and over all
      // of its inside. The view hit-tests a pixel as its whole square: measured
      // from the port's exact center to the nearest and farthest points of that
      // square, not from a pixel center, which would move with the port's
      // position below the pixel.
      const double zoom = gv.transform().m11();
      const QPointF exact = gv.viewportTransform().map(out->sceneCenter());
      const double drawn = (3. + 0.75 + 0.5) * zoom;
      int handOutside = 0, grabOutside = 0, missedInside = 0;
      std::string worst;
      for(int dy = -30; dy <= 30; dy++)
        for(int dx = -30; dx <= 30; dx++)
        {
          const QPoint p = c + QPoint{dx, dy};
          QMouseEvent ev{
              QEvent::MouseMove, QPointF(p), vp->mapToGlobal(QPointF(p)), Qt::NoButton,
              Qt::NoButton, Qt::NoModifier};
          QApplication::sendEvent(vp, &ev);
          auto axis = [](double lo, double v) {
            const double hi = lo + 1.;
            const double nearest = v < lo ? lo - v : v > hi ? v - hi : 0.;
            const double farthest = std::max(std::abs(v - lo), std::abs(v - hi));
            return std::pair{nearest, farthest};
          };
          const auto [nx, fx] = axis(p.x(), exact.x());
          const auto [ny, fy] = axis(p.y(), exact.y());
          const double nearest = std::hypot(nx, ny);
          const double farthest = std::hypot(fx, fy);
          const bool hand = isHand();
          const bool grabs = gv.itemAt(p) == out;
          if(nearest > drawn && hand)
          {
            handOutside++;
            worst = std::to_string(dx) + "," + std::to_string(dy);
          }
          if(nearest > drawn && grabs)
            grabOutside++;
          if(farthest <= 3. * zoom && (!hand || !grabs))
            missedInside++;
        }
      INFO("zoom " << zoom << ", e.g. hand at " << worst);
      CHECK(handOutside == 0);
      CHECK(grabOutside == 0);
      CHECK(missedInside == 0);
    }
  });
}

#include <score/graphics/TextItem.hpp>

#include <QDrag>
#include <QEventLoop>
#include <QTimer>

namespace
{
//! Runs events until endPortDrag(), in place of the platform's drag loop.
QEventLoop* g_portDragLoop{};
void endPortDrag()
{
  if(g_portDragLoop)
    g_portDragLoop->quit();
}
struct ScopedPortDragLoop
{
  ScopedPortDragLoop()
  {
    Dataflow::setPortDragLoop([](QDrag&) {
      QEventLoop loop;
      g_portDragLoop = &loop;
      loop.exec();
      g_portDragLoop = nullptr;
    });
  }
  ~ScopedPortDragLoop() { Dataflow::setPortDragLoop(nullptr); }
};
}

// A cable can be dragged from a port's name too, not only from its circle.
TEST_CASE("Dragging a port's label starts a cable from the port", "[integration][nodal][gui][cable]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    ScopedPortDragLoop dragLoop;
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = newInterval(*doc);
    auto proc = dropEffect(*doc, itv, float_key);
    if(!proc)
      SKIP("avnd Float not built");

    auto nodal = nodalViewOf(*doc, *proc);
    REQUIRE(nodal);
    Dataflow::PortItem* out{};
    for(auto item : nodal->scene()->items())
      if(auto p = dynamic_cast<Dataflow::PortItem*>(item))
        if(&p->port() == proc->outlets()[0])
          out = p;
    REQUIRE(out);
    score::SimpleTextItem* label{};
    for(auto* sibling : out->parentItem()->childItems())
      if(auto* t = dynamic_cast<score::SimpleTextItem*>(sibling))
        label = t;
    REQUIRE(label);

    auto pr = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    auto& gv = pr->view().view();
    auto* vp = gv.viewport();
    gv.centerOn(label->sceneBoundingRect().center());
    run_events_for(30);
    const QPoint at = gv.mapFromScene(label->sceneBoundingRect().center());
    REQUIRE(vp->rect().contains(at));
    REQUIRE(gv.itemAt(at) == label);

    // Seen from inside the drag loop, which is then cancelled.
    Dataflow::PortItem* dragged{};
    QTimer::singleShot(50, [&] {
      dragged = Dataflow::PortItem::clickedPort;
      endPortDrag();
    });

    QMouseEvent press{
        QEvent::MouseButtonPress, QPointF(at), vp->mapToGlobal(QPointF(at)), Qt::LeftButton,
        Qt::LeftButton, Qt::NoModifier};
    QApplication::sendEvent(vp, &press);
    const QPoint to = at + QPoint{40, 10};
    QMouseEvent move{
        QEvent::MouseMove, QPointF(to), vp->mapToGlobal(QPointF(to)), Qt::NoButton,
        Qt::LeftButton, Qt::NoModifier};
    QApplication::sendEvent(vp, &move);
    run_events_for(100);
    QMouseEvent release{
        QEvent::MouseButtonRelease, QPointF(to), vp->mapToGlobal(QPointF(to)),
        Qt::LeftButton, Qt::NoButton, Qt::NoModifier};
    QApplication::sendEvent(vp, &release);

    CHECK(dragged == out);
    CHECK(Dataflow::PortItem::clickedPort == nullptr);
  });
}

#include <score/model/ObjectEditor.hpp>
#include <score/selection/SelectionStack.hpp>

#include <QMimeData>

TEST_CASE(
    "A process pasted in an interval's nodal slot lands under the pointer, else in its middle",
    "[integration][nodal][gui][paste]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& ctx = doc->context();
    auto& itv = newInterval(*doc);
    auto proc = dropEffect(*doc, itv, effect_key);
    if(!proc)
      SKIP("avnd Counter not built");
    auto nodal = nodalViewOf(*doc, *proc);
    REQUIRE(nodal);

    ctx.selectionStack.pushNewSelection(Selection{proc});
    JSONReader r;
    bool copied = false;
    for(auto& iface : app.interfaces<score::ObjectEditorList>())
      if((copied = iface.copy(r, ctx.selectionStack.currentSelection(), ctx)))
        break;
    REQUIRE(copied);
    QMimeData mime;
    mime.setData("text/plain", QByteArray{r.buffer.GetString(), (int)r.buffer.GetSize()});

    auto pres
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    auto& gv = pres->view().view();

    // Pastes with the interval selected and the pointer at `global`; returns
    // where the center of the pasted node is, in the slot's canvas.
    auto pasteAt = [&](QPoint global) -> QPointF {
      std::vector<const Process::ProcessModel*> before;
      for(auto& p : itv.processes)
        before.push_back(&p);
      ctx.selectionStack.pushNewSelection(Selection{&itv});
      bool pasted = false;
      for(auto& iface : app.interfaces<score::ObjectEditorList>())
        if((pasted = iface.paste(global, nullptr, mime, ctx)))
          break;
      REQUIRE(pasted);
      run_events_for(100);
      for(auto& p : itv.processes)
        if(std::find(before.begin(), before.end(), &p) == before.end())
          return p.position() + QPointF{p.size().width() / 2., p.size().height() / 2.};
      FAIL("nothing pasted in the interval");
      return {};
    };

    const QRectF visible = visibleSlot(*doc, *nodal);
    REQUIRE(!visible.isEmpty());

    // Over the slot, away from its middle
    const QPointF target = visible.center() + QPointF{visible.width() / 4., 0.};
    const QPoint global = gv.viewport()->mapToGlobal(gv.mapFromScene(target));
    const QPointF under = nodal->nodeContainer().mapFromScene(target);
    const QPointF got = pasteAt(global);
    CHECK(got.x() == Approx(under.x()).margin(2.));
    CHECK(got.y() == Approx(under.y()).margin(2.));

    // Pointer elsewhere: the middle of what the slot shows
    const QPointF middle = nodal->nodeContainer().mapFromScene(visible.center());
    const QPointF got2 = pasteAt(QPoint{-100000, -100000});
    CHECK(got2.x() == Approx(middle.x()).margin(2.));
    CHECK(got2.y() == Approx(middle.y()).margin(2.));
  });
}

TEST_CASE(
    "A node added outside of what an interval's nodal slot shows is scrolled into view",
    "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = newInterval(*doc);
    auto first = dropEffect(*doc, itv, effect_key);
    if(!first)
      SKIP("avnd Counter not built");
    auto nodal = nodalViewOf(*doc, *first);
    REQUIRE(nodal);
    // The 1:1 button: the canvas no longer follows its nodes by itself
    nodal->rescale();
    run_events_for(100);

    Scenario::Command::Macro m{
        new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
    auto second = m.createProcess(itv, effect_key, {}, QPointF{4000., 3000.});
    REQUIRE(second);
    m.commit();
    run_events_for(300);

    auto n1 = nodeOf(*nodal, *first);
    auto n2 = nodeOf(*nodal, *second);
    REQUIRE(n1);
    REQUIRE(n2);
    const QRectF visible = visibleSlot(*doc, *nodal);
    INFO("visible " << visible.x() << "," << visible.y() << " " << visible.width() << "x"
                    << visible.height());
    INFO("second " << n2->sceneBoundingRect().x() << "," << n2->sceneBoundingRect().y());
    CHECK(visible.contains(n2->sceneBoundingRect()));
    // It fits at this zoom: the view only scrolls to it, it does not zoom
    // out to show every node.
    CHECK(nodal->zoom() == 1.);
    CHECK(!visible.intersects(n1->sceneBoundingRect()));
  });
}

TEST_CASE(
    "A node dropped in an interval's nodal slot near its edge leaves the view alone",
    "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = newInterval(*doc);
    auto first = dropEffect(*doc, itv, effect_key);
    if(!first)
      SKIP("avnd Counter not built");
    auto nodal = nodalViewOf(*doc, *first);
    REQUIRE(nodal);
    nodal->rescale();
    run_events_for(100);
    const auto scaleBefore = nodal->zoom();
    const auto posBefore = nodal->nodeContainer().pos();

    // Dropped just inside the visible corner: the node itself sticks out
    const QRectF visible = visibleSlot(*doc, *nodal);
    const QPointF dropAt = nodal->mapFromScene(visible.bottomRight() - QPointF{10., 10.});
    QMimeData mime;
    Mime<Process::ProcessData>::Serializer{mime}.serialize(
        Process::ProcessData{effect_key, {}, {}});
    nodal->on_drop(dropAt, &mime);
    run_events_for(300);

    REQUIRE(itv.processes.size() == 2);
    CHECK(nodal->zoom() == Approx(scaleBefore));
    CHECK(nodal->nodeContainer().pos() == posBefore);
  });
}

TEST_CASE(
    "An effect dropped in an interval shown alone gets a slot as tall as its node",
    "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = newInterval(*doc);
    auto pr
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(pr);
    pr->setDisplayedInterval(&itv);
    run_events_for(200);
    auto proc = dropEffect(*doc, itv, effect_key);
    if(!proc)
      SKIP("avnd Counter not built");
    auto nodal = nodalViewOf(*doc, *proc);
    REQUIRE(nodal);
    auto node = nodeOf(*nodal, *proc);
    REQUIRE(node);
    const QRectF slot = nodal->sceneBoundingRect();
    CAPTURE(slot.height(), node->sceneBoundingRect().height());
    CHECK(slot.contains(node->sceneBoundingRect()));
    CHECK(slot.height() <= node->sceneBoundingRect().height() + 40.);
  });
}

TEST_CASE("The buttons of a nodal slot are over its nodes", "[integration][nodal][gui]")
{
  const bool alone = GENERATE(false, true);
  score::test::run_in_gui_app([alone](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = newInterval(*doc);
    auto pr
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(pr);
    if(alone)
      pr->setDisplayedInterval(&itv);
    run_events_for(200);
    auto proc = dropEffect(*doc, itv, effect_key);
    if(!proc)
      SKIP("avnd Counter not built");
    auto nodal = nodalViewOf(*doc, *proc);
    REQUIRE(nodal);
    auto node = nodeOf(*nodal, *proc);
    REQUIRE(node);
    auto& gv = pr->view().view();
    int buttons = 0;
    for(auto item : nodal->childItems())
      if(auto zoom = dynamic_cast<score::ZoomItem*>(item))
        for(auto button : zoom->childItems())
        {
          buttons++;
          const QPointF at = button->sceneBoundingRect().center();
          node->setPos(node->pos() + node->mapFromScene(at) - QPointF{60., 60.});
          gv.ensureVisible(QRectF{at, QSizeF{1., 1.}});
          run_events_for(20);
          CHECK(node->sceneBoundingRect().contains(button->sceneBoundingRect().center()));
          CHECK(gv.itemAt(gv.mapFromScene(button->sceneBoundingRect().center())) == button);
        }
    CHECK(buttons == 4);
  });
}

TEST_CASE("The zoom buttons of a slot stay in what is shown of it", "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = newInterval(*doc, 200000.);
    auto proc = dropEffect(*doc, itv, effect_key);
    if(!proc)
      SKIP("avnd Counter not built");
    run_events_for(100);
    auto nodal = nodalViewOf(*doc, *proc);
    REQUIRE(nodal);
    score::ZoomItem* zoom{};
    for(auto item : nodal->childItems())
      if(auto z = dynamic_cast<score::ZoomItem*>(item))
        zoom = z;
    REQUIRE(zoom);
    auto pr = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        *doc);
    REQUIRE(pr);
    auto& gv = pr->view().view();
    REQUIRE(nodal->sceneBoundingRect().width() > 1.5 * visibleSlot(*doc, *nodal).width());
    const QPointF before = zoom->scenePos();
    auto bar = gv.horizontalScrollBar();
    REQUIRE(bar->maximum() > 0);
    bar->setValue(bar->maximum() / 2);
    run_events_for(50);
    CHECK(zoom->scenePos().x() > before.x());
    for(auto button : zoom->childItems())
    {
      const QRectF r = button->sceneBoundingRect();
      const QRectF slot = visibleSlot(*doc, *nodal);
      CAPTURE(r.left(), r.top(), slot.left(), slot.top());
      CHECK(slot.contains(r));
    }
    // Where the view starts, not in the middle of it
    CHECK(
        zoom->scenePos().x() - visibleSlot(*doc, *nodal).left() < 20.);
  });
}

TEST_CASE("The zoom buttons of a slot are whole at any height of it", "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = newInterval(*doc);
    auto proc = dropEffect(*doc, itv, effect_key);
    if(!proc)
      SKIP("avnd Counter not built");
    auto nodal = nodalViewOf(*doc, *proc);
    REQUIRE(nodal);
    score::ZoomItem* zoom{};
    for(auto item : nodal->childItems())
      if(auto z = dynamic_cast<score::ZoomItem*>(item))
        zoom = z;
    REQUIRE(zoom);
    for(const double height : {300., 110., 80., 60., 40., 80., 300.})
    {
      itv.setSlotHeight({0, Scenario::Slot::SmallView}, height);
      run_events_for(50);
      const QRectF slot = visibleSlot(*doc, *nodal);
      CAPTURE(height, slot.height());
      const auto buttons = zoom->childItems();
      REQUIRE(buttons.size() == 4);
      QRectF all;
      for(auto button : buttons)
      {
        const QRectF r = button->sceneBoundingRect();
        CHECK(slot.contains(r));
        for(auto other : buttons)
          if(other != button)
            CHECK(!r.intersects(other->sceneBoundingRect()));
        all |= r;
      }
      // A column as long as they can be read
      CHECK((all.height() > all.width()) == (height >= 60.));
      CHECK((buttons[0]->boundingRect().width() == 20.) == (height > 100.));
      const QRectF node = nodeOf(*nodal, *proc)->sceneBoundingRect();
      CHECK(node.left() >= all.right());
    }
  });
}

TEST_CASE("The nodes of a slot are in sight when it is shown again", "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = newInterval(*doc);
    auto proc = dropEffect(*doc, itv, effect_key);
    if(!proc)
      SKIP("avnd Counter not built");
    auto nodal = nodalViewOf(*doc, *proc);
    REQUIRE(nodal);
    // No longer follows its nodes by itself
    nodal->reveal(*nodeOf(*nodal, *proc));
    // Saved with another width: the node is out on the left, or on the right
    for(const double off : {400., -400.})
    {
      const QPointF saved = nodal->nodeContainer().mapFromScene(
          nodeOf(*nodal, *proc)->sceneBoundingRect().center() + QPointF{off, 0.});
      itv.setNodalCenter(saved);
      nodal->recenterRelativeToView();
      const QRectF node = nodeOf(*nodal, *proc)->sceneBoundingRect();
      const QRectF slot = visibleSlot(*doc, *nodal);
      CAPTURE(off, node.left(), node.right(), slot.left(), slot.right());
      CHECK(slot.adjusted(-1., -1., 1., 1.).contains(node));
      for(auto item : nodal->childItems())
        if(auto zoom = dynamic_cast<score::ZoomItem*>(item))
          for(auto button : zoom->childItems())
            CHECK(!node.intersects(button->sceneBoundingRect()));
      CHECK(*itv.nodalCenter() == saved);
    }

    // Where the user pans it, it stays
    nodal->panBy({-2000., 0.});
    const QPointF pos = nodal->nodeContainer().pos();
    nodal->recenterRelativeToView();
    CHECK(QLineF{nodal->nodeContainer().pos(), pos}.length() < 1e-3);
  });
}

TEST_CASE(
    "Nodes dropped together on a box wider than the view are shown in the part the view shows",
    "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    // Far longer than the view. Two in one drop, as a snippet's: shown
    // together, not each on its own.
    // Side by side, wider apart than the view shows of the box but not than
    // the box: zoomed out for the part shown, not for the whole box.
    auto& itv = newInterval(*doc, 1000. * 1000.);
    auto already = dropEffect(*doc, itv, effect_key);
    if(!already)
      SKIP("avnd Counter not built");
    Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
    auto first = m.createProcess(itv, effect_key, {}, QPointF{0., 0.});
    REQUIRE(first);
    auto second = m.createProcess(itv, effect_key, {}, QPointF{3000., 0.});
    REQUIRE(second);
    m.commit();
    run_events_for(300);
    auto nodal = nodalViewOf(*doc, *first);
    REQUIRE(nodal);
    const QRectF visible = visibleSlot(*doc, *nodal);
    REQUIRE(visible.width() < nodal->sceneBoundingRect().width() / 2.);
    REQUIRE(nodal->sceneBoundingRect().width() > 3500.);
    INFO("visible " << visible.x() << "," << visible.y() << " " << visible.width() << "x"
                    << visible.height());
    for(auto proc : {first, second})
    {
      auto node = nodeOf(*nodal, *proc);
      REQUIRE(node);
      INFO("node " << node->sceneBoundingRect().x() << "," << node->sceneBoundingRect().y());
      CHECK(visible.left() - 1 <= node->sceneBoundingRect().left());
      CHECK(node->sceneBoundingRect().right() <= visible.right() + 1);
    }
  });
}

#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>

TEST_CASE(
    "A process removed while the nodes of its drop are being fitted is left out",
    "[integration][nodal][gui][snippets]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = newInterval(*doc);
    // Two in one drop, the fit of which follows them as they are laid out
    Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
    auto first = m.createProcessInNewSlot(itv, effect_key, {}, QPointF{});
    if(!first)
      SKIP("avnd Counter not built");
    auto second = m.createProcess(itv, effect_key, {}, QPointF{0., 300.});
    REQUIRE(second);
    m.commit();
    // Removed before the fit has run, then the other one moves: the fit must
    // not reach the one removed (run under ASAN to see it)
    CommandDispatcher<>{doc->context().commandStack}
        .submit<Scenario::Command::RemoveProcessFromInterval>(itv, first->id());
    score::test::settle();
    second->setPosition({50., 400.});
    second->setSize(second->size() + QSizeF{40., 40.});
    run_events_for(300);
    REQUIRE(itv.processes.size() == 1);
    auto nodal = nodalViewOf(*doc, *second);
    REQUIRE(nodal);
    auto node = nodeOf(*nodal, *second);
    REQUIRE(node);
    CHECK(visibleSlot(*doc, *nodal).adjusted(-1, -1, 1, 1).contains(node->sceneBoundingRect()));
  });
}
// A box of a reloaded document builds its nodal slot while it lays out all of
// its layers; with enough layers that lay-out is deferred to the next pass of
// the event loop. The slot must show its node either way.
TEST_CASE(
    "A reloaded box shows the node of its nodal slot, next to many layers",
    "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    const auto automation_key
        = UuidKey<Process::ProcessModel>{"d2a67bd8-5d3f-404e-b6e9-e350cf2a833f"};
    for(int layers : {0, 40})
    {
      INFO("temporal layers: " << layers);
      auto doc = score::test::new_document(app);
      REQUIRE(doc);
      auto& itv = newInterval(*doc);
      if(layers > 0)
      {
        Scenario::Command::Macro m{
            new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
        for(int i = 0; i < layers; i++)
          if(!m.createProcessInNewSlot(itv, automation_key, {}, QPointF{}))
            SKIP("Automation not built");
        m.commit();
      }
      // Below the slots of the layers: placed by the last lay-out of the box
      auto proc = dropEffect(*doc, itv, effect_key);
      if(!proc)
        SKIP("avnd Counter not built");
      REQUIRE(itv.processes.size() == std::size_t(1 + layers));

      const auto itvId = itv.id();
      const auto procId = proc->id();
      for(bool json : {true, false})
      {
        INFO((json ? ".score reload" : "binary reload"));
        auto reloaded = json ? score::test::reload_via_json(app, *doc)
                             : score::test::reload_via_bytes(app, *doc);
        REQUIRE(reloaded);
        run_events_for(300);

        auto& itv2 = score::test::base_scenario(*reloaded).interval(itvId);
        auto& proc2 = itv2.processes.at(procId);
        auto& sv = itv2.smallView();
        auto slot = std::find_if(sv.begin(), sv.end(), [](auto& s) { return s.nodal; });
        REQUIRE(slot != sv.end());

        auto nodal = nodalViewOf(*reloaded, proc2);
        REQUIRE(nodal);
        // Under the header of its slot, after the slots above it
        double y = 1.;
        for(auto it = sv.begin(); it != slot; ++it)
          y += Scenario::SlotHeader::headerHeight() + it->height
               + Scenario::SlotFooter::footerHeight();
        y += Scenario::SlotHeader::headerHeight();
        CHECK(nodal->pos().y() == Approx(y));
        CHECK(nodal->isVisible());
        CHECK(nodal->boundingRect().height() == Approx(slot->height));
        CHECK(nodal->boundingRect().width() > 100.);
        auto node = nodeOf(*nodal, proc2);
        REQUIRE(node);
        CHECK(node->isVisible());

        const QRectF nodeRect = node->sceneBoundingRect();
        const QRectF slotRect = nodal->sceneBoundingRect();
        INFO("node " << nodeRect.x() << "," << nodeRect.y() << " " << nodeRect.width()
                     << "x" << nodeRect.height());
        INFO("slot " << slotRect.x() << "," << slotRect.y() << " " << slotRect.width()
                     << "x" << slotRect.height());
        CHECK(nodeRect.height() > 20.);
        CHECK(slotRect.contains(nodeRect));
        // Centered in the slot. Under many layers the slot is below the
        // bottom of the view: only check that it is shown otherwise.
        CHECK(nodeRect.center().y() == Approx(slotRect.center().y()).margin(2.));
        if(layers == 0)
          CHECK(visibleSlot(*reloaded, *nodal).contains(nodeRect));
      }
    }
  });
}

TEST_CASE("The output of an interval is in the footer of the slot of its nodes", "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    const bool alone = GENERATE(false, true);
    CAPTURE(alone);
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = newInterval(*doc);
    auto pr
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(pr);
    if(alone)
      pr->setDisplayedInterval(&itv);
    if(!dropEffect(*doc, itv, effect_key))
      SKIP("avnd Counter not built");
    const auto around = [&](const Process::Port& port) {
      std::vector<int> res;
      for(auto item : pr->view().scene().items())
        if(auto p = dynamic_cast<Dataflow::PortItem*>(item); p && &p->port() == &port)
          for(auto i = item->parentItem(); i; i = i->parentItem())
            if(i->type() == Scenario::ItemType::SlotHeader
               || i->type() == Scenario::ItemType::SlotFooter)
            {
              res.push_back(i->type());
              CHECK(i->mapRectToScene(i->boundingRect()).contains(p->sceneCenter()));
            }
      return res;
    };
    CHECK(around(*itv.inlet) == std::vector<int>{Scenario::ItemType::SlotHeader});
    CHECK(around(*itv.outlet) == std::vector<int>{Scenario::ItemType::SlotFooter});
  });
}

TEST_CASE("Fit shows all the nodes of a slot wider than the view", "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = newInterval(*doc, 200000.);
    auto a = dropEffect(*doc, itv, effect_key);
    if(!a)
      SKIP("avnd Counter not built");
    auto b = dropEffect(*doc, itv, effect_key);
    REQUIRE(b);
    b->setPosition(a->position() + QPointF{3000., 0.});
    run_events_for(100);
    auto nodal = nodalViewOf(*doc, *a);
    REQUIRE(nodal);
    REQUIRE(nodal->sceneBoundingRect().width() > 1.5 * visibleSlot(*doc, *nodal).width());
    const auto inSight = [&](const Process::ProcessModel& p) {
      return visibleSlot(*doc, *nodal).contains(nodeOf(*nodal, p)->sceneBoundingRect());
    };
    REQUIRE_FALSE((inSight(*a) && inSight(*b)));
    for(auto item : nodal->childItems())
      if(auto zoom = dynamic_cast<score::ZoomItem*>(item))
        zoom->recenter();
    for(auto p : {a, b})
    {
      const QRectF node = nodeOf(*nodal, *p)->sceneBoundingRect();
      const QRectF slot = visibleSlot(*doc, *nodal);
      CAPTURE(node.left(), node.right(), slot.left(), slot.right());
      CHECK(slot.contains(node));
    }
    // No smaller than needed
    const QRectF nodes = nodal->enclosingRect();
    const double fit = std::min(
        {visibleSlot(*doc, *nodal).width() / nodes.width(),
         nodal->boundingRect().height() / nodes.height(), 1.});
    CHECK(nodal->zoom() == Approx(fit).epsilon(0.03));
  });
}

TEST_CASE("Zooming out after a fit never zooms in", "[integration][nodal][gui]")
{
  const bool slot = GENERATE(true, false);
  CAPTURE(slot);
  score::test::run_in_gui_app([slot](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = newInterval(*doc, 200000.);
    auto a = dropEffect(*doc, itv, effect_key);
    if(!a)
      SKIP("avnd Counter not built");
    auto b = dropEffect(*doc, itv, effect_key);
    REQUIRE(b);
    b->setPosition(a->position() + QPointF{20000., 0.});
    if(!slot)
    {
      auto pr = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
          *doc);
      REQUIRE(pr);
      pr->setDisplayedInterval(&itv);
      pr->setNodalMode(true);
    }
    run_events_for(200);
    auto nodal = nodalViewOf(*doc, *a);
    REQUIRE(nodal);

    nodal->recenter();
    const double fit = nodal->zoom();
    REQUIRE(fit < std::pow(1.2, -10.));
    REQUIRE(fit > 0.02);
    nodal->zoomMinus();
    CHECK(nodal->zoom() == Approx(fit / 1.2));

    if(!slot)
    {
      nodal->recenter();
      REQUIRE(nodal->zoom() == Approx(fit));
      QGraphicsSceneWheelEvent wheel{QEvent::GraphicsSceneWheel};
      wheel.setPos(nodal->boundingRect().center());
      wheel.setDelta(-120);
      nodal->scene()->sendEvent(nodal, &wheel);
      CHECK(nodal->zoom() == Approx(fit / 1.2));
    }

    // One limit, that of the fit too
    for(int i = 0; i < 40; i++)
      nodal->zoomMinus();
    CHECK(nodal->zoom() == Approx(0.01));
    nodal->zoomPlus();
    CHECK(nodal->zoom() == Approx(0.012));
  });
}

TEST_CASE("The menu of a slot recenters its nodes", "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    if(!score::test::popups_open_on_synthesized_input())
      SKIP("Wayland maps a popup only for a client the compositor sent input to");
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = newInterval(*doc, 200000.);
    auto a = dropEffect(*doc, itv, effect_key);
    if(!a)
      SKIP("avnd Counter not built");
    auto b = dropEffect(*doc, itv, effect_key);
    REQUIRE(b);
    b->setPosition(a->position() + QPointF{3000., 0.});
    auto nodal = nodalViewOf(*doc, *a);
    REQUIRE(nodal);
    auto pr = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        *doc);
    REQUIRE(pr);
    auto& gv = pr->view().view();

    // The left end of the slot is out of sight, its buttons are not
    const QRectF all = nodal->sceneBoundingRect();
    gv.centerOn(QPointF{all.center().x(), all.center().y()});
    run_events_for(100);
    const QRectF visible = visibleSlot(*doc, *nodal);
    for(auto item : nodal->childItems())
      if(auto buttons = dynamic_cast<score::ZoomItem*>(item))
        REQUIRE(visible.contains(buttons->sceneBoundingRect()));

    std::optional<QPoint> background;
    for(double x = visible.left() + 5.; x < visible.right() && !background; x += 10.)
      for(double y = visible.top() + 5.; y < visible.bottom() && !background; y += 10.)
        if(auto items = nodal->scene()->items(QPointF{x, y});
           ossia::none_of(items, [](QGraphicsItem* item) {
             return dynamic_cast<Process::NodeItem*>(item)
                    || dynamic_cast<score::ZoomItem*>(item);
           }))
          background = gv.mapFromScene(QPointF{x, y});
    REQUIRE(background);

    bool found = false;
    QTimer::singleShot(50, [&] {
      auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
      if(!menu)
        return;
      for(auto act : menu->actions())
        if(act->text() == Scenario::NodalIntervalView::tr("Recenter"))
        {
          found = true;
          act->trigger();
        }
      menu->close();
    });
    QContextMenuEvent ev{
        QContextMenuEvent::Mouse, *background, gv.viewport()->mapToGlobal(*background)};
    QApplication::sendEvent(gv.viewport(), &ev);
    run_events_for(100);
    CHECK(found);
    for(auto p : {a, b})
      CHECK(visibleSlot(*doc, *nodal).contains(nodeOf(*nodal, *p)->sceneBoundingRect()));
  });
}

TEST_CASE(
    "The node slot of the full view comes back at the height it had",
    "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    auto& itv = newInterval(*doc);
    auto pres
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(pres);
    pres->setDisplayedInterval(&itv);
    run_events_for(100);
    auto proc = dropEffect(*doc, itv, effect_key);
    if(!proc)
      SKIP("avnd Counter not built");
    const auto slot = [&] {
      const auto& full = itv.fullView();
      const auto it = std::ranges::find_if(full, [](auto& s) { return s.nodal; });
      REQUIRE(it != full.end());
      return Scenario::SlotId{std::size_t(it - full.begin()), Scenario::Slot::FullView};
    };
    const double height = itv.getSlotHeight(slot()) + 217.;
    itv.setSlotHeight(slot(), height);
    run_events_for(50);

    auto& stack = doc->commandStack();
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Scenario::Command::RemoveProcessFromInterval{itv, proc->id()});
    run_events_for(50);
    REQUIRE(itv.processes.empty());
    stack.undo();
    run_events_for(300);
    CHECK(itv.getSlotHeight(slot()) == height);
  });
}
