// Bypass and mute as they are used: the button of a node and of a process
// header, a document saved before the bypass existed, and a Nodal process whose
// content is bypassed with it.

#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/HeaderDelegate.hpp>
#include <Process/NodeStateButton.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Execution/ProcessHostExecution.hpp>

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/dataflow/bypass.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_utils.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/editor/scenario/time_interval.hpp>

#include <QApplication>
#include <QContextMenuEvent>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QImage>
#include <QMainWindow>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QStatusTipEvent>
#include <QStyleOptionGraphicsItem>
#include <QTimer>

#include <algorithm>
#include <array>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Platform.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

namespace
{
const QString nodal_uuid = QStringLiteral("f5678806-c431-45c5-ae3a-fae5183380fb");
const QString lfo_uuid = QStringLiteral("0b1b1816-c33e-4796-a16d-5aab27fe600f");
const QString merger_uuid = QStringLiteral("fa02fc21-80ab-41e7-a3c9-5d2fa34ecda7");
// These have a timeline, hence a slot of their own
const QString automation_uuid = QStringLiteral("d2a67bd8-5d3f-404e-b6e9-e350cf2a833f");
const QString scenario_uuid = QStringLiteral("de035912-5b03-49a8-bc4d-b2cba68e21d9");

void spin()
{
  for(int i = 0; i < 20; i++)
    QApplication::processEvents();
}

template <typename T>
std::vector<T*> items(QGraphicsScene& scene, const Process::ProcessModel& proc)
{
  std::vector<T*> v;
  for(auto* item : scene.items())
    if(auto* t = dynamic_cast<T*>(item); t && &t->model() == &proc)
      v.push_back(t);
  return v;
}

//! In a box of the scenario, with its slots open
Process::ProcessModel* add_in_slot(score::Document& doc, const QString& uuid)
{
  auto& scenar = score::test::base_scenario(doc);
  Scenario::Command::Macro m{
      new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
  auto [t, e, st] = m.createDot(scenar, {TimeVal::fromMsecs(100), 0.2});
  auto& itv = m.createIntervalAfter(scenar, st.id(), {TimeVal::fromMsecs(5000), 0.2});
  Process::ProcessData data;
  data.key = UuidKey<Process::ProcessModel>::fromString(uuid);
  auto* proc = m.createProcessInNewSlot(itv, data);
  m.showRack(itv);
  m.commit();
  return proc;
}

void click(QGraphicsScene& scene, QGraphicsItem& item, Qt::KeyboardModifiers mods)
{
  for(auto type :
      {QEvent::GraphicsSceneMousePress, QEvent::GraphicsSceneMouseRelease})
  {
    QGraphicsSceneMouseEvent ev{type};
    ev.setButton(Qt::LeftButton);
    ev.setButtons(
        type == QEvent::GraphicsSceneMousePress ? Qt::LeftButton : Qt::NoButton);
    ev.setModifiers(mods);
    scene.sendEvent(&item, &ev);
  }
}

void check_button(
    score::Document& doc, QGraphicsScene& scene, const Process::ProcessModel& proc,
    bool passes)
{
  using enum Process::NodeState;
  auto& stack = doc.commandStack();
  const auto buttons = items<Process::NodeStateItem>(scene, proc);
  REQUIRE_FALSE(buttons.empty());
  const auto lines = items<Process::PassThroughItem>(scene, proc);
  REQUIRE_FALSE(lines.empty());
  const auto lines_shown = [&] {
    return std::ranges::count_if(lines, [](auto* l) { return l->isVisible(); });
  };
  CHECK(lines_shown() == 0);

  for(auto* button : buttons)
  {
    const auto steps = stack.size();
    click(scene, *button, Qt::NoModifier);
    CHECK(proc.nodeState() == Bypassed);
    CHECK(stack.size() == steps + 1);
    CHECK(lines_shown() == (passes ? std::ssize(lines) : 0));
    for(auto* b : buttons)
      CHECK(b->toolTip().contains("silent") == !passes);
    CHECK(lines[0]->effectiveOpacity() < 1.);
    CHECK(button->effectiveOpacity() == 1.);

    click(scene, *button, Qt::ShiftModifier);
    CHECK(proc.nodeState() == Muted);
    CHECK(stack.size() == steps + 2);
    CHECK(lines_shown() == 0);

    // From mute, a click runs it
    click(scene, *button, Qt::NoModifier);
    CHECK(proc.nodeState() == On);
    CHECK(lines[0]->effectiveOpacity() == 1.);

    stack.undo();
    CHECK(proc.nodeState() == Muted);
    stack.undo();
    CHECK(proc.nodeState() == Bypassed);
    stack.undo();
    CHECK(proc.nodeState() == On);
  }
}
}

TEST_CASE("The button of a node bypasses it, or mutes it", "[integration][bypass][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    for(const bool nodal : {true, false})
    {
      for(const QString& uuid :
          nodal ? std::array{merger_uuid, lfo_uuid}
                : std::array{scenario_uuid, automation_uuid})
      {
        CAPTURE(nodal, uuid.toStdString());
        auto* doc = score::test::new_document(ctx);
        REQUIRE(doc);
        auto* proc = nodal ? score::test::add_process(*doc, uuid, {})
                           : add_in_slot(*doc, uuid);
        if(!proc)
          SKIP("process not built");
        auto* presenter
            = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
                *doc);
        REQUIRE(presenter);
        spin();
        auto& scene = presenter->view().scene();
        // In a slot, its header has the button
        const auto headers = std::ranges::count_if(
            items<Process::NodeStateItem>(scene, *proc), [](auto* b) {
          return dynamic_cast<Process::HeaderDelegate*>(b->parentItem()) != nullptr;
        });
        CHECK(headers == (nodal ? 0 : 1));
        check_button(*doc, scene, *proc, proc->bypassPorts().has_value());
      }
    }
  });
}

namespace
{
//! With the mouse: the scene finds what is under it
void press_at(QGraphicsView& view, QPointF scene_pos, Qt::KeyboardModifiers mods = {})
{
  auto* vp = view.viewport();
  const QPoint at = view.mapFromScene(scene_pos);
  for(auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
  {
    QMouseEvent ev{
        type,
        QPointF{at},
        QPointF{vp->mapToGlobal(at)},
        Qt::LeftButton,
        type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
        mods};
    QApplication::sendEvent(vp, &ev);
  }
}

struct ThreeNodes
{
  score::Document* doc{};
  std::array<Process::ProcessModel*, 3> procs{};
  QGraphicsView* view{};

  explicit ThreeNodes(const score::GUIApplicationContext& ctx)
  {
    doc = score::test::new_document(ctx);
    REQUIRE(doc);
    for(std::size_t i = 0; i < procs.size(); i++)
    {
      procs[i] = score::test::add_process(*doc, merger_uuid, {});
      REQUIRE(procs[i]);
      procs[i]->setPosition({50. + 250. * i, 50.});
    }
    auto* p
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(p);
    p->setDisplayedInterval(&score::test::base_interval(*doc));
    p->setNodalMode(true);
    view = &p->view().view();
    score::test::run_events_for(200);
  }

  QPointF button(int i)
  {
    const auto b = items<Process::NodeStateItem>(*view->scene(), *procs[i]);
    REQUIRE(b.size() == 1);
    view->ensureVisible(b[0]->sceneBoundingRect());
    return b[0]->sceneBoundingRect().center();
  }

  void select(std::initializer_list<int> which)
  {
    Selection sel;
    for(int i : which)
      sel.append(procs[i]);
    score::SelectionDispatcher{doc->context().selectionStack}.select(sel);
    spin();
  }

  std::array<Process::NodeState, 3> states() const
  {
    return {procs[0]->nodeState(), procs[1]->nodeState(), procs[2]->nodeState()};
  }
};
using States = std::array<Process::NodeState, 3>;
}

TEST_CASE("The states of a node can be told apart", "[integration][bypass][gui][icons]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    ThreeNodes n{ctx};
    using enum Process::NodeState;
    const auto button = items<Process::NodeStateItem>(*n.view->scene(), *n.procs[0]);
    REQUIRE(button.size() == 1);
    for(const double scale : {1., 2.})
    {
      std::vector<QImage> seen;
      for(auto [bypassed, muted] :
          {std::pair{false, false}, {true, false}, {false, true}})
      {
        n.procs[0]->setBypassed(bypassed);
        n.procs[0]->setMuted(muted);
        const auto r = button[0]->boundingRect();
        QImage img{(r.size() * scale).toSize(), QImage::Format_ARGB32_Premultiplied};
        img.setDevicePixelRatio(scale);
        img.fill(Qt::black);
        {
          QPainter p{&img};
          p.translate(-r.topLeft());
          QStyleOptionGraphicsItem opt;
          button[0]->paint(&p, &opt, nullptr);
        }
        int lit = 0;
        for(int y = 0; y < img.height(); y++)
          for(int x = 0; x < img.width(); x++)
            lit += img.pixelColor(x, y).value() > 110;
        CAPTURE(scale, bypassed, muted);
        // A tenth of the button at least
        CHECK(10 * lit >= img.width() * img.height());
        for(const auto& other : seen)
          CHECK(img != other);
        seen.push_back(img);
      }
    }
  });
}

TEST_CASE("The button of a selected node is for the selection", "[integration][bypass][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    using enum Process::NodeState;
    ThreeNodes n{ctx};
    auto& stack = n.doc->commandStack();
    n.procs[1]->setNodeState(Muted);
    n.select({0, 1});

    // All take the state the clicked one gets, in one step
    auto steps = stack.size();
    press_at(*n.view, n.button(0));
    CHECK(n.states() == States{Bypassed, Bypassed, On});
    CHECK(stack.size() == steps + 1);
    stack.undo();
    CHECK(n.states() == States{On, Muted, On});
    stack.redo();
    CHECK(n.states() == States{Bypassed, Bypassed, On});

    press_at(*n.view, n.button(1), Qt::ShiftModifier);
    CHECK(n.states() == States{Muted, Muted, On});

    // Not in the selection: only itself
    press_at(*n.view, n.button(2));
    CHECK(n.states() == States{Muted, Muted, Bypassed});
    n.select({0});
    press_at(*n.view, n.button(1));
    CHECK(n.states() == States{Muted, On, Bypassed});
  });
}

TEST_CASE("The help follows the click on the button of a node", "[integration][bypass][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    struct Tips final : QObject
    {
      QString last;
      bool eventFilter(QObject* o, QEvent* e) override
      {
        if(e->type() == QEvent::StatusTip)
          last = static_cast<QStatusTipEvent*>(e)->tip();
        return QObject::eventFilter(o, e);
      }
    } tips;
    if(!ctx.mainWindow)
      SKIP("no window");
    ThreeNodes n{ctx};
    const auto at = n.button(0);
    ctx.mainWindow->installEventFilter(&tips);
    press_at(*n.view, at);
    CHECK(tips.last.startsWith("Bypassed: "));
    press_at(*n.view, at, Qt::ShiftModifier);
    CHECK(tips.last.startsWith("Muted: "));
    press_at(*n.view, at);
    CHECK(tips.last.startsWith("On."));
    CHECK(tips.last.contains("Click to bypass: "));

    // The mouse stays there while something else changes it.
    const auto over = n.view->mapFromScene(at);
    QCursor::setPos(n.view->viewport()->mapToGlobal(over));
    score::test::run_events_for(50);
    if(QCursor::pos() == n.view->viewport()->mapToGlobal(over))
    {
      n.doc->commandStack().undo();
      CHECK(tips.last.startsWith("Muted: "));
      n.doc->commandStack().undo();
      CHECK(tips.last.startsWith("Bypassed: "));
      n.doc->commandStack().redo();
      CHECK(tips.last.startsWith("Muted: "));
    }
    else
    {
      WARN("the cursor cannot be moved here");
    }
    ctx.mainWindow->removeEventFilter(&tips);
  });
}

TEST_CASE("The menu of a node runs, bypasses and mutes", "[integration][bypass][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    if(!score::test::popups_open_on_synthesized_input())
      SKIP("Wayland maps a popup only for a client the compositor sent input to");
    using enum Process::NodeState;
    ThreeNodes n{ctx};
    auto& stack = n.doc->commandStack();

    // Right click on the title, then click on the entry
    const auto choose = [&](int node, const QString& entry) {
      const QPointF at = n.button(node) + QPointF{14., 0.};
      const QPoint vp = n.view->mapFromScene(at);
      QString checked;
      QTimer::singleShot(50, [&] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if(!menu)
          return;
        QAction* found{};
        for(auto* act : menu->actions())
        {
          if(act->isChecked())
            checked = act->text();
          if(act->text() == entry)
            found = act;
        }
        if(!found)
        {
          menu->close();
          return;
        }
        const QPointF pos = menu->actionGeometry(found).center();
        for(auto type :
            {QEvent::MouseMove, QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
        {
          QMouseEvent ev{
              type,
              pos,
              menu->mapToGlobal(pos),
              type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
              type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
              Qt::NoModifier};
          QApplication::sendEvent(menu, &ev);
        }
      });
      QContextMenuEvent ev{
          QContextMenuEvent::Mouse, vp, n.view->viewport()->mapToGlobal(vp)};
      QApplication::sendEvent(n.view->viewport(), &ev);
      score::test::run_events_for(100);
      return checked;
    };

    n.select({0, 1});
    const auto steps = stack.size();
    CHECK(choose(0, "Bypass") == "On");
    CHECK(n.states() == States{Bypassed, Bypassed, On});
    CHECK(stack.size() == steps + 1);
    CHECK(choose(1, "Mute") == "Bypass");
    CHECK(n.states() == States{Muted, Muted, On});
    // What it already is: nothing to undo
    CHECK(choose(0, "Mute") == "Mute");
    CHECK(stack.size() == steps + 2);

    // Not in the selection: only itself
    CHECK(choose(2, "Mute") == "On");
    CHECK(n.states() == States{Muted, Muted, Muted});
    CHECK(choose(2, "On") == "Mute");
    CHECK(n.states() == States{Muted, Muted, On});
  });
}

TEST_CASE("The line of a bypassed node goes over its labels", "[integration][bypass][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = score::test::add_process(*doc, merger_uuid, {});
    REQUIRE(proc);
    proc->setNodeState(Process::NodeState::Bypassed);
    spin();
    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter);
    auto& scene = presenter->view().scene();
    const auto lines = items<Process::PassThroughItem>(scene, *proc);
    REQUIRE(lines.size() == 1);
    REQUIRE(lines[0]->isVisible());

    const auto ports = proc->bypassPorts();
    REQUIRE(ports);
    const auto center = [&](const Process::Port& port) {
      for(auto* item : scene.items())
        if(auto* p = dynamic_cast<Dataflow::PortItem*>(item);
           p && &p->port() == &port && p->isVisible())
          return p->mapToItem(lines[0], p->boundingRect().center()).toPoint();
      FAIL("a port is not shown");
      return QPoint{};
    };
    const QPoint in = center(*ports->inlet), out = center(*ports->outlet);
    REQUIRE(out.x() - in.x() > 40);

    QImage image{out.x() + 20, in.y() + 40, QImage::Format_ARGB32_Premultiplied};
    image.fill(Qt::transparent);
    {
      QPainter p{&image};
      const QStyleOptionGraphicsItem opt;
      static_cast<QGraphicsItem*>(lines[0])->paint(&p, &opt, nullptr);
    }
    // The text is on the row of the ports, 5 pixels around
    const int middle = (in.x() + out.x()) / 2;
    int drawn = 0;
    for(int y = 0; y < image.height(); y++)
    {
      if(!qAlpha(image.pixel(middle, y)))
        continue;
      drawn++;
      CHECK(y < in.y() - 5);
    }
    CHECK(drawn > 0);
  });
}

TEST_CASE("A process muted in an old document stays silent", "[integration][bypass][mute]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = score::test::add_process(*doc, merger_uuid, {});
    REQUIRE(proc);
    const auto id = proc->id();

    // What 3.9.1 wrote for a muted process, next to its start offset
    const QByteArray json = score::test::save_as_json(*doc);
    REQUIRE_FALSE(json.contains("\"Muted\""));
    REQUIRE_FALSE(json.contains("\"Bypassed\""));
    const QByteArray key = "\"StartOffset\":";
    REQUIRE(json.contains(key));

    for(const bool muted : {true, false})
    {
      QByteArray old = json;
      if(muted)
        old.replace(key, QByteArray{"\"Muted\":true," + key});

      auto& delegates = ctx.interfaces<score::DocumentDelegateList>();
      auto* loaded = ctx.docManager.loadDocument(
          ctx, "old", old, JSONObject::type(), *delegates.begin());
      REQUIRE(loaded);
      spin();
      auto& itv = score::test::base_interval(*loaded);
      auto it = itv.processes.find(id);
      REQUIRE(it != itv.processes.end());
      CHECK(it->muted() == muted);
      CHECK_FALSE(it->bypassed());

      auto& plug = loaded->context().plugin<Execution::DocumentPlugin>();
      plug.reload(true, itv);
      score::test::run_exec(plug);
      auto& procs = plug.baseScenario()->baseInterval().processes();
      auto exec = procs.find(id);
      REQUIRE(exec != procs.end());
      CHECK(exec->second->OSSIAProcessPtr()->node->muted() == muted);
      plug.clear();
    }
  });
}

TEST_CASE("Bypassing a Nodal process passes its audio", "[integration][bypass][nodal]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* nodal = score::test::add_process(*doc, nodal_uuid, {});
    REQUIRE(nodal);
    CommandDispatcher<> disp{doc->context().commandStack};
    auto* host = Process::asHost(nodal);
    REQUIRE(host);
    auto* add = new Scenario::Command::AddChildProcess{
        *nodal, UuidKey<Process::ProcessModel>::fromString(merger_uuid), {}, QPointF{}};
    disp.submit(add);

    auto& itv = score::test::base_interval(*doc);
    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, itv);
    score::test::run_exec(plug);
    auto& comp = *plug.baseScenario()->baseInterval().processes().at(nodal->id());
    auto& proc = static_cast<ossia::node_graph_process&>(*comp.OSSIAProcessPtr());
    REQUIRE(proc.children.processes.size() == 1);
    auto& child = *(*proc.children.processes.begin())->node;
    auto& node = *proc.node;
    CHECK(node.state() == ossia::node_state::active);
    CHECK(child.state() == ossia::node_state::active);

    disp.submit<Process::SetNodeState>(*nodal, Process::NodeState::Bypassed);
    score::test::run_exec(plug);
    // Its node goes on, to give what the outputs it contains have
    CHECK(node.state() == ossia::node_state::active);
    CHECK(child.state() == ossia::node_state::bypassed);
    CHECK_FALSE(child.bypass_state().passes);

    // Its own state is not the one of its content
    auto& model = *host->childProcesses().begin();
    CHECK(model.nodeState() == Process::NodeState::On);

    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    auto& e = *plug.contextData()->execState;
    auto& in = static_cast<ossia::audio_inlet&>(*node.root_inputs()[0]).data;
    auto& out = static_cast<ossia::audio_outlet&>(*node.root_outputs()[0]).data;
    in.set_channels(3);
    for(int c = 0; c < 3; c++)
    {
      in.channel(c).resize(e.bufferSize);
      for(int i = 0; i < e.bufferSize; i++)
        in.channel(c)[i] = c + i * 0.001;
    }
    ossia::token_request tk;
    tk.date = ossia::time_value{int64_t(e.bufferSize * e.samplesToModelRatio)};
    tk.parent_duration = ossia::time_value{int64_t(1) << 40};
    tk.start_sample = 0;
    tk.length_sample = e.bufferSize;
    node.request(tk);
    REQUIRE(node.bypass_state().engaged);
    ossia::run_bypassed(node, e);
    REQUIRE(out.channels() == 3);
    bool same = true;
    for(int c = 0; c < 3; c++)
      for(int i = 0; i < e.bufferSize; i++)
        same &= out.channel(c)[i] == c + i * 0.001;
    CHECK(same);
    node.requested_tokens.clear();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);

    doc->commandStack().undo();
    score::test::run_exec(plug);
    CHECK_FALSE(node.bypassed());
    CHECK_FALSE(child.bypassed());
    plug.clear();
  });
}
