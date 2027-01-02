// The editor of the effect sequencers, with the mouse, as the full view of the
// process: the grid, the headers of the lanes, and the graph of the selected
// lane under them.

#include <Process/Style/Level.hpp>
#include <Process/Style/ScenarioStyle.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/Dataflow/PortListWidget.hpp>
#include <Process/ApplicationPlugin.hpp>
#include <Effect/EffectLayer.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/CableItem.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Process/Commands/SetControlValue.hpp>
#include <Process/Style/GridStyle.hpp>
#include <Process/Style/NumberedLabel.hpp>

#include <Scenario/Execution/ScenarioExecution.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Document/Interval/PatternRow.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Dataflow/HostLayer.hpp>
#include <Scenario/Document/ScenarioDocument/AddressBarWidget.hpp>
#include <core/document/DocumentView.hpp>
#include <core/view/CentralViewStack.hpp>
#include <Library/LibrarySettings.hpp>
#include <Library/ProcessPicker.hpp>
#include <Nodal/Process.hpp>

#include <score/tools/GainScale.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/actions/ActionManager.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/Skin.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QLabel>
#include <QLineEdit>
#include <QApplication>
#include <QElapsedTimer>
#include <QDir>
#include <QDrag>
#include <QEventLoop>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QGraphicsScene>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsSceneWheelEvent>
#include <QGraphicsView>
#include <QClipboard>
#include <QImage>
#include <QKeyEvent>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QGraphicsSceneContextMenuEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QPointer>
#include <QTemporaryDir>
#include <QUrl>
#include <QTimer>
#include <QToolButton>

#include <score/graphics/ZoomItem.hpp>
#include <EffectSequencer/Inspector.hpp>
#include <Inspector/InspectorWidgetList.hpp>
#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/LaneSeam.hpp>
#include <EffectSequencer/Presenter.hpp>
#include <EffectSequencer/View.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/PlayedBy.hpp>
#include <score_test/App.hpp>
#include <score_test/Box.hpp>
#include <score_test/Document.hpp>
#include <score_test/EffectSequencer.hpp>
#include <score_test/ExposedPaint.hpp>
#include <score_test/Platform.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/PatternTabs.hpp>
#include <score_test/Keyboard.hpp>
#include <score_test/Movie.hpp>
#include <score_test/Clipboard.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>
#include <score_test/Signals.hpp>
#include <score_test/TwoProjects.hpp>

#include <algorithm>

#include <cmath>
#include <ranges>

using namespace EffectSequencer;
using namespace score::test::effects;
using Part = View::Part;

namespace
{
const auto expression_fx = UuidKey<Process::ProcessModel>::fromString(
    QStringLiteral("13e1f4b0-1c2c-40e6-93ad-dfc91aac5335"));
const auto midi_scale = UuidKey<Process::ProcessModel>::fromString(
    QStringLiteral("06b33b83-bb67-4f7a-9980-f5d66e4266c5"));
const auto value_filter = UuidKey<Process::ProcessModel>::fromString(
    QStringLiteral("ae84e8b6-74ff-4259-aeeb-305d95cdfcab"));

void spin(int ms = 50)
{
  QElapsedTimer t;
  t.start();
  do
  {
    QApplication::processEvents(QEventLoop::AllEvents, 5);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  } while(t.elapsed() < ms);
}

struct Editor
{
  score::Document& doc;
  Model& m;
  View* view{};
  Presenter* presenter{};

  Editor(score::Document& d, Model& model)
      : doc{d}
      , m{model}
  {
    auto p = score::IDocument::try_presenterDelegate<
        Scenario::ScenarioDocumentPresenter>(doc);
    REQUIRE(p);
    p->setDisplayedProcess(&m);
    spin(200);
    if(auto d = ossia::get_if<Scenario::CentralProcessDisplay>(&p->display()))
      presenter = dynamic_cast<Presenter*>(d->presenter);
    REQUIRE(presenter);
    for(auto* item : p->view().scene().items())
      if(auto v = dynamic_cast<View*>(item))
        view = v;
    REQUIRE(view);
    REQUIRE(view->width() > 500.);
  }

  //! Not in the full view
  struct Small
  {
  };
  Editor(score::Document& d, Model& model, Small)
      : doc{d}
      , m{model}
  {
    auto p = score::IDocument::try_presenterDelegate<
        Scenario::ScenarioDocumentPresenter>(doc);
    REQUIRE(p);
    auto factory = doc.context().app.interfaces<Process::LayerFactoryList>().get(
        m.concreteKey());
    REQUIRE(factory);
    view = static_cast<View*>(
        factory->makeLayerView(m, p->context(), &p->view().baseItem()));
    presenter = static_cast<Presenter*>(
        factory->makeLayerPresenter(m, view, p->context(), nullptr));
    presenter->setWidth(800., 800.);
    presenter->setHeight(300.);
    own.reset(presenter);
  }
  std::unique_ptr<Presenter> own;

  void mouse(
      QEvent::Type t, QPointF pos, Qt::KeyboardModifiers mods = {},
      Qt::MouseButton b = Qt::LeftButton)
  {
    QGraphicsSceneMouseEvent ev{t};
    ev.setPos(pos);
    ev.setScenePos(view->mapToScene(pos));
    ev.setButton(b);
    ev.setButtons(b);
    ev.setModifiers(mods);
    view->scene()->sendEvent(view, &ev);
  }
  void drag(std::vector<QPointF> path, Qt::KeyboardModifiers mods = {})
  {
    mouse(QEvent::GraphicsSceneMousePress, path.front(), mods);
    for(std::size_t i = 1; i < path.size(); i++)
      mouse(QEvent::GraphicsSceneMouseMove, path[i], mods);
    mouse(QEvent::GraphicsSceneMouseRelease, path.back(), mods);
  }
  QPointF at(Part p, int lane = -1, int step = -1) const
  {
    return view->rect({p, lane, step}).center();
  }
  void click(Part p, int lane = -1, int step = -1, Qt::KeyboardModifiers mods = {})
  {
    drag({at(p, lane, step)}, mods);
  }
  QPointF edge(int lane, int step) const
  {
    const auto r = view->rect({Part::Step, lane, step});
    return {r.x(), r.center().y()};
  }

  std::string row(int lane) const
  {
    std::string res;
    auto l = m.pattern().find(m.lanes()[lane].id);
    for(int i = 0; i < m.pattern().length; i++)
      res += !l || i >= std::ssize(l->steps)             ? '-'
             : l->steps[i] == Process::StepState::On  ? '1'
             : l->steps[i] == Process::StepState::Tie ? '2'
                                                      : '-';
    return res;
  }
  void fillMenu(QMenu& menu, QPointF pos)
  {
    presenter->fillContextMenu(
        menu, {}, view->mapToScene(pos),
        doc.context()
            .app.applicationPlugin<Process::ApplicationPlugin>()
            .layerContextMenuRegistrar());
  }
  QStringList entries(QPointF pos)
  {
    QMenu menu;
    fillMenu(menu, pos);
    QStringList res;
    for(auto act : menu.actions())
      res << act->text();
    return res;
  }
  void menu(const char* action) { menu(action, at(Part::NewLane)); }
  void menu(const char* action, QPointF pos)
  {
    QMenu menu;
    fillMenu(menu, pos);
    for(auto act : menu.actions())
      if(act->text() == QLatin1String(action))
        return act->trigger();
    FAIL("no such action: " << action);
  }
  struct Entry
  {
    const char* menu;
    const char* action;
    QPointF pos;
  };
  static Entry submenu(const char* menu, const char* action, QPointF pos)
  {
    return {menu, action, pos};
  }
  void menu(const Entry& entry)
  {
    QMenu menu;
    fillMenu(menu, entry.pos);
    for(auto act : menu.actions())
      if(act->menu() && act->text() == QLatin1String(entry.menu))
        for(auto in : act->menu()->actions())
          if(in->text() == QLatin1String(entry.action))
            return in->trigger();
    FAIL("no such action: " << entry.menu << ", " << entry.action);
  }
  int commands() const { return doc.commandStack().size(); }

  //! As the scene gets it; false if it is left to the shortcuts and ignored.
  bool key(int k, Qt::KeyboardModifiers mods = {})
  {
    auto on = view->scene()->focusItem();
    REQUIRE(on);
    QKeyEvent shortcut{QEvent::ShortcutOverride, k, mods};
    shortcut.ignore();
    view->scene()->sendEvent(on, &shortcut);
    QKeyEvent ev{QEvent::KeyPress, k, mods};
    ev.ignore();
    view->scene()->sendEvent(on, &ev);
    return shortcut.isAccepted() && ev.isAccepted();
  }
  //! In the line that is open over an item.
  void type(const QString& text, int end = Qt::Key_Return)
  {
    Process::TextEditor* editor{};
    for(auto item : view->childItems())
      if(auto e = dynamic_cast<Process::TextEditor*>(item); e && e->isVisible())
        editor = e;
    REQUIRE(editor);
    editor->line().setText(text);
    QKeyEvent ev{QEvent::KeyPress, end, Qt::NoModifier};
    view->scene()->sendEvent(editor, &ev);
    spin();
  }

  //! What a drag with it over this item does; false if it is refused.
  bool drop(QGraphicsItem& on, QPointF pos, const QMimeData& mime)
  {
    const auto send = [&](QEvent::Type t) {
      QGraphicsSceneDragDropEvent ev{t};
      ev.setPos(pos);
      ev.setScenePos(on.mapToScene(pos));
      ev.setMimeData(&mime);
      ev.setPossibleActions(Qt::CopyAction);
      ev.setProposedAction(Qt::CopyAction);
      ev.setDropAction(Qt::CopyAction);
      ev.setAccepted(false);
      on.scene()->sendEvent(&on, &ev);
      return ev.isAccepted();
    };
    if(!send(QEvent::GraphicsSceneDragEnter))
      return false;
    send(QEvent::GraphicsSceneDragMove);
    send(QEvent::GraphicsSceneDrop);
    spin();
    return true;
  }
  Process::NodeItem* node(const Process::ProcessModel& p) const
  {
    for(auto item : view->scene()->items())
      if(auto n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == &p)
        return n;
    return nullptr;
  }
};
}

TEST_CASE("Effect sequencer editor: blocks", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(m, -1, expression_fx, {}, doc->context());
    addLane(m, -1, expression_fx, {}, doc->context());
    setPattern(m, doc->context(), pattern(m, {}, 8));
    Editor e{*doc, m};
    auto& stack = doc->commandStack();

    // Every part is where it says.
    for(auto part : {Part::Bypass, Part::Name})
      for(int lane : {0, 1})
        CHECK(e.view->hit(e.at(part, lane)) == View::Hit{part, lane});
    for(auto part : {Part::NewPattern, Part::Length, Part::Routing, Part::Input, Part::NewLane})
      CHECK(e.view->hit(e.at(part)) == View::Hit{part});
    CHECK(e.view->hit(e.at(Part::Step, 1, 5)) == View::Hit{Part::Step, 1, 5});

    int n = e.commands();
    e.drag({e.at(Part::Step, 0, 1), e.at(Part::Step, 0, 2), e.at(Part::Step, 0, 3)});
    CHECK(e.row(0) == "-111----");
    CHECK(e.row(1) == "--------");
    CHECK(e.commands() == n + 1);
    CHECK(e.view->selectedLane() == m.lanes()[0].id);

    e.drag({e.at(Part::Step, 0, 2), e.at(Part::Step, 0, 3)}, Qt::ShiftModifier);
    CHECK(e.row(0) == "-122----");
    e.click(Part::Step, 0, 2);
    CHECK(e.row(0) == "-1-1----");
    CHECK(e.commands() == n + 3);
    stack.undo();
    CHECK(e.row(0) == "-122----");
    stack.undo();
    CHECK(e.row(0) == "-111----");
    stack.undo();
    CHECK(e.row(0) == "--------");
    for(int i = 0; i < 3; i++)
      stack.redo();
    CHECK(e.row(0) == "-1-1----");

    // The length, the patterns.
    n = e.commands();
    const auto len = e.at(Part::Length);
    e.drag({len, len - QPointF{0., 12.}, len - QPointF{0., 24.}});
    CHECK(m.pattern().length == 12);
    stack.undo();
    CHECK(m.pattern().length == 8);
    // Both as in the pattern sequencer: after the one shown
    e.click(Part::NewPattern);
    REQUIRE(m.patterns().size() == 2);
    CHECK(m.currentPattern() == 1);
    CHECK(m.patterns()[1].lanes == m.patterns()[0].lanes);
    CHECK(m.patterns()[1].id != m.patterns()[0].id);
    stack.undo();
    CHECK(m.patterns().size() == 1);
    stack.redo();
    e.menu("Add an empty pattern", e.at(Part::PatternTab, 0));
    REQUIRE(m.patterns().size() == 3);
    CHECK(m.currentPattern() == 1);
    CHECK(m.patterns()[1].lanes != m.patterns()[0].lanes);
    CHECK(e.row(0) == "--------");
    CHECK(m.patterns()[1].length == 8);
    CHECK(m.patterns()[2].lanes == m.patterns()[0].lanes);
    e.click(Part::PatternTab, 0);
    CHECK(m.currentPattern() == 0);
  });
}

TEST_CASE("Effect sequencer editor: lanes and their graphs", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    Editor e{*doc, m};
    CHECK(!e.presenter->graphPresenter());
    const int before = stack.currentIndex();

    e.menu("Add an empty lane");
    REQUIRE(m.lanes().size() == 1);
    e.menu("Add an empty lane");
    REQUIRE(m.lanes().size() == 2);
    spin();
    const auto a = m.lanes()[0].id, b = m.lanes()[1].id;
    CHECK(e.view->selectedLane() == b);
    REQUIRE(e.presenter->graphPresenter());
    CHECK(&e.presenter->graphPresenter()->model() == m.graph(*m.lane(b)));

    e.click(Part::Bypass, 0);
    CHECK(m.lanes()[0].bypassed);
    CHECK(e.view->selectedLane() == a);
    spin();
    REQUIRE(e.presenter->graphPresenter());
    CHECK(&e.presenter->graphPresenter()->model() == m.graph(*m.lane(a)));
    // Only shown while it is on
    CHECK(!e.view->has(Part::Solo, 1));
    e.click(Part::Bypass, 1, -1, Qt::AltModifier);
    CHECK(m.lanes()[1].solo);
    CHECK(!m.lanes()[1].bypassed);
    CHECK(e.view->hit(e.at(Part::Solo, 1)) == View::Hit{Part::Solo, 1});
    e.click(Part::Solo, 1);
    CHECK(!m.lanes()[1].solo);
    e.menu("Solo", e.at(Part::Name, 1));
    CHECK(m.lanes()[1].solo);

    // An empty lane gives nothing to mix
    const auto mixes = [&](int lane) {
      return e.entries(e.at(Part::Name, lane)).contains("Mix: 100 %");
    };
    CHECK(!mixes(0));
    REQUIRE(insertEffect(*m.graph(*m.lane(a)), expression_fx, {}, doc->context()));
    CHECK(mixes(0));
    CHECK(!mixes(1));

    e.click(Part::Routing);
    CHECK(m.routing() == Routing::Parallel);
    for(auto routing : {Routing::Parallel, Routing::Series})
    {
      m.setRouting(routing);
      const int before = e.commands();
      e.click(Part::Input);
      CHECK(e.view->inputLevel() == 0.);
      CHECK(e.commands() == before + 1);
      e.click(Part::Input);
      CHECK(e.view->inputLevel() == 1.);
      CHECK(e.commands() == before + 2);
    }
    m.setRouting(Routing::Parallel);

    const auto name = e.at(Part::Name, 0);
    e.drag({name, name + QPointF{0., 20.}, e.at(Part::Name, 1) + QPointF{0., 18.}});
    CHECK(m.lanes()[0].id == b);
    CHECK(m.lanes()[1].id == a);
    stack.undo();
    CHECK(m.lanes()[0].id == a);

    // The graph shown goes with its lane.
    e.click(Part::Name, 1);
    spin();
    removeLane(m, b, doc->context());
    spin();
    CHECK(m.lanes().size() == 1);
    if(auto g = e.presenter->graphPresenter())
      CHECK(&g->model() == m.graph(m.lanes()[0]));
    stack.undo();
    spin();
    CHECK(m.lanes().size() == 2);
    while(stack.currentIndex() > before)
      stack.undo();
    spin();
    CHECK(m.lanes().empty());
    CHECK(!e.presenter->graphPresenter());
    while(stack.canRedo())
      stack.redo();
    spin();
  });
}

namespace
{
QEventLoop* drag_loop{};

//! Cables pulled with the mouse in the document's view, up to the platform's
//! part: a loop of ours gets what it would send.
struct CableMouse
{
  QGraphicsView& view;
  QGraphicsScene& scene{*view.scene()};

  explicit CableMouse(score::Document& doc)
      : view{score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc)
                 ->view()
                 .view()}
  {
    Dataflow::setPortDragLoop([](QDrag&) {
      QEventLoop loop;
      drag_loop = &loop;
      loop.exec();
      drag_loop = nullptr;
    });
  }
  ~CableMouse() { Dataflow::setPortDragLoop(nullptr); }

  Dataflow::PortItem& item(const Process::Port& p)
  {
    Dataflow::PortItem* res{};
    for(auto it : scene.items())
      if(auto pi = qgraphicsitem_cast<Dataflow::PortItem*>(it); pi && &pi->port() == &p)
        res = pi;
    REQUIRE(res);
    return *res;
  }

  //! Not out of the lane nor of the window
  bool shown(const Process::Port& p)
  {
    auto& port = item(p);
    return view.viewport()->rect().contains(view.mapFromScene(port.sceneCenter()))
           && scene.items(port.sceneCenter()).contains(&port);
  }

  void send(QEvent::Type t, QPointF at, Qt::MouseButtons buttons)
  {
    auto vp = view.viewport();
    const QPointF pos = view.mapFromScene(at);
    QMouseEvent ev{t, pos, vp->mapToGlobal(pos),
                   t == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, buttons,
                   Qt::NoModifier};
    QApplication::sendEvent(vp, &ev);
  }

  void drop(QPointF at)
  {
    QMimeData mime;
    mime.setData(score::mime::port(), {});
    for(auto type : {QEvent::GraphicsSceneDragEnter, QEvent::GraphicsSceneDragMove,
                     QEvent::GraphicsSceneDrop})
    {
      QGraphicsSceneDragDropEvent ev{type};
      ev.setScenePos(at);
      ev.setScreenPos(view.viewport()->mapToGlobal(view.mapFromScene(at)));
      ev.setWidget(view.viewport());
      ev.setMimeData(&mime);
      ev.setPossibleActions(Qt::CopyAction | Qt::MoveAction);
      ev.setProposedAction(Qt::CopyAction);
      ev.setDropAction(Qt::CopyAction);
      QApplication::sendEvent(&scene, &ev);
    }
  }

  void cable(const Process::Port& from, const Process::Port& to)
  {
    cable(from, item(to).sceneCenter());
  }
  void cable(const Process::Port& from, QPointF b)
  {
    const auto a = item(from).sceneCenter();
    bool dragged = false;
    QTimer::singleShot(30, &scene, [&] {
      if(!drag_loop)
        return;
      dragged = true;
      drop(b);
      drag_loop->quit();
    });
    send(QEvent::MouseButtonPress, a, Qt::LeftButton);
    send(QEvent::MouseMove, a + QPointF{40., 25.}, Qt::LeftButton);
    spin(60);
    send(QEvent::MouseButtonRelease, b, Qt::NoButton);
    spin(20);
    CHECK(dragged);
  }
};
}

TEST_CASE(
    "Effect sequencer editor: an effect cabled in a lane with the mouse is heard",
    "[effects][ui][gui][exec]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    Editor e{*doc, m};
    e.menu("Add an empty lane");
    REQUIRE(m.lanes().size() == 1);
    // Another one uses audio: this one has ports for it
    addLane(m, -1, expression_fx, {}, dc);
    e.view->selectLane(m.lanes()[0].id);
    setPattern(m, dc, pattern(m, {"-1-1"}));
    auto& nodal = safe_cast<Nodal::Model&>(*m.graph(m.lanes()[0]));
    REQUIRE(nodal.portsNode(true));
    REQUIRE(nodal.portsNode(false));
    const auto& in = *nodal.portsNode(true)->outlets()[0];
    const auto& out = *nodal.portsNode(false)->inlets()[0];

    REQUIRE(in.cables().empty());
    REQUIRE(in.type() == Process::PortType::Audio);
    auto add = new Scenario::Command::AddChildProcess{
        nodal,
        UuidKey<Process::ProcessModel>::fromString(
            QStringLiteral("13e1f4b0-1c2c-40e6-93ad-dfc91aac5335")),
        {}, QPointF{150., 40.}};
    const auto id = add->processId();
    CommandDispatcher<>{dc.commandStack}.submit(add);
    auto& gain = nodal.nodes.at(id);
    score::test::control_named(gain, "Expression")
        .setValue(std::string("for (var i := 0; i < x[]; i += 1) { out[i] := x[i] * 0.5; }"));
    nodal.portsNode(false)->setPosition({430., 40.});
    spin(200);
    const auto lane = lanePorts(gain);
    REQUIRE(lane.in[audio]);
    REQUIRE(lane.out[audio]);

    if(const auto dir = qEnvironmentVariable("SCORE_TEST_SHOT_DIR"); !dir.isEmpty())
    {
      QDir{}.mkpath(dir);
      CableMouse{*doc}.view.grab().save(dir + "/lane.png");
    }
    CableMouse mouse{*doc};
    for(const auto port :
        std::initializer_list<const Process::Port*>{&in, &out, lane.in[audio], lane.out[audio]})
      REQUIRE(mouse.shown(*port));
    SECTION("From the blocks")
    {
      mouse.cable(in, *lane.in[audio]);
      mouse.cable(*lane.out[audio], out);
    }
    SECTION("From the effect")
    {
      mouse.cable(*lane.in[audio], in);
      mouse.cable(out, *lane.out[audio]);
    }
    // The blocks have them: not on the edges of the view as well.
    for(auto it : mouse.scene.items())
      if(auto pi = qgraphicsitem_cast<Dataflow::PortItem*>(it))
        CHECK(pi->port().parent() != &nodal);
    REQUIRE(in.cables().size() == 1);
    REQUIRE(out.cables().size() == 1);
    CHECK(&in.cables()[0].find(dc).sink().find(dc) == lane.in[audio]);
    CHECK(&out.cables()[0].find(dc).source().find(dc) == lane.out[audio]);

    player<ossia::audio_inlet, ossia::audio_outlet> p{*doc, m};
    std::vector<double> heard;
    p.source->f = [&](auto&, ossia::audio_outlet& o, const auto&) {
      o->set_channels(2);
      for(int c = 0; c < 2; c++)
        o->channel(c).assign(p.buffer, 1.);
    };
    p.sink->f = [&](ossia::audio_inlet& i, auto&, const auto&) {
      for(int k = 0; k < p.buffer; k++)
        heard.push_back(i->channels() ? i->channel(0)[k] : 0.);
    };
    p.run(4 * step);
    CHECK(heard.at(p.at(0.5 * step)) == 1.);
    CHECK(heard.at(p.at(1.5 * step)) == 0.5);
    CHECK(heard.at(p.at(2.5 * step)) == 1.);
    CHECK(heard.at(p.at(3.5 * step)) == 0.5);
  });
}

TEST_CASE(
    "Effect sequencer editor: an added effect is a node of its lane, with its controls",
    "[effects][ui][gui][exec]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    using Key = UuidKey<Process::ProcessModel>;
    struct Effect
    {
      const char* name;
      Key key;
      QString data;
    };
    const Effect effects[]{
        {"avendish", Key::fromString(QStringLiteral("13e1f4b0-1c2c-40e6-93ad-dfc91aac5335")), {}},
        {"faust", Key::fromString(QStringLiteral("5354c61a-1649-4f59-b952-5c2f1b79c1bd")),
         QStringLiteral("import(\"stdfaust.lib\");\ng = hslider(\"Gain\", 0.5, 0, 1, 0.01);\n"
                        "process = _*g, _*g;")}};
    for(const auto& fx : effects)
    {
      const auto factory = ctx.interfaces<Process::ProcessFactoryList>().get(fx.key);
      if(!factory)
        continue;
      enum Route
      {
        FromButton,
        FromMenu,
        Dropped
      };
      for(const auto route : {FromButton, FromMenu, Dropped})
      {
        const bool dropped = route == Dropped;
        if(!dropped && (!fx.data.isEmpty() || !score::test::popups_open_on_synthesized_input()))
          continue;
        INFO(fx.name << " route " << int(route));
        auto doc = score::test::new_document(ctx);
        REQUIRE(doc);
        auto& dc = doc->context();
        auto& stack = doc->commandStack();
        auto& m = make(*doc);
        Editor e{*doc, m};
        const auto before = stack.currentIndex();

        if(dropped)
        {
          QMimeData mime;
          Process::ProcessData data;
          data.key = fx.key;
          data.customData = fx.data;
          Mime<Process::ProcessData>::Serializer{mime}.serialize(data);
          QGraphicsSceneDragDropEvent ev{QEvent::GraphicsSceneDrop};
          ev.setPos(e.at(Part::NewLane));
          ev.setScenePos(e.view->mapToScene(ev.pos()));
          ev.setMimeData(&mime);
          ev.setPossibleActions(Qt::CopyAction);
          ev.setProposedAction(Qt::CopyAction);
          ev.setDropAction(Qt::CopyAction);
          e.view->scene()->sendEvent(e.view, &ev);
        }
        else
        {
          const auto open = [&] {
            if(route == FromMenu)
              e.menu("Add an effect...");
            else
              e.click(Part::NewLane);
            spin();
            return dynamic_cast<Library::ProcessPicker*>(QApplication::activePopupWidget());
          };
          {
            QPointer picker = open();
            REQUIRE(picker);
            QKeyEvent escape{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
            QApplication::sendEvent(
                QApplication::focusWidget() ? QApplication::focusWidget() : picker.data(),
                &escape);
            spin();
            CHECK(!QApplication::activePopupWidget());
            CHECK(m.lanes().empty());
            CHECK(stack.currentIndex() == before);
          }
          auto picker = open();
          REQUIRE(picker);
          // Effects of any type
          picker->setSearch("Float");
          CHECK(picker->processes().contains("Float"));
          picker->setSearch(factory->prettyName());
          REQUIRE(picker->accept());
        }
        spin(200);

        CHECK(stack.currentIndex() == before + 1);
        REQUIRE(m.lanes().size() == 1);
        auto& effect = effect_in(m, m.lanes()[0]);
        CHECK(effect.concreteKey() == fx.key);
        CHECK(m.laneName(m.lanes()[0]) == effect.prettyShortName());

        // Its controls are there to see
        REQUIRE(e.presenter->graphPresenter());
        int controls = 0, shown = 0;
        for(auto inlet : effect.inlets())
          if(qobject_cast<Process::ControlInlet*>(inlet))
            controls++;
        Process::NodeItem* node{};
        for(auto item : e.view->scene()->items())
        {
          if(auto n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == &effect)
            node = n;
          if(auto p = qgraphicsitem_cast<Dataflow::PortItem*>(item))
            if(auto c = qobject_cast<const Process::ControlInlet*>(&p->port());
               c && c->parent() == &effect && p->isVisible())
              shown++;
        }
        REQUIRE(node);
        CHECK(node->isVisible());
        CHECK(controls > 0);
        CHECK(shown == controls);
        {
          auto graph = safe_cast<Nodal::Model*>(m.graph(m.lanes()[0]));
          for(auto item : e.view->scene()->items())
            if(auto n = dynamic_cast<Process::NodeItem*>(item);
               n && &n->model() == graph->portsNode(false))
              CHECK(!n->sceneBoundingRect().intersects(node->sceneBoundingRect()));
        }
        CHECK(e.view->sceneBoundingRect().contains(node->sceneBoundingRect().topLeft()));
        if(const auto dir = qEnvironmentVariable("SCORE_TEST_SHOT_DIR"); !dir.isEmpty())
        {
          QDir{}.mkpath(dir);
          CableMouse{*doc}.view.grab().save(
              dir + "/added-" + fx.name + QString::number(int(route)) + ".png");
        }

        if(fx.data.isEmpty())
          score::test::control_named(effect, "Expression")
              .setValue(std::string(
                  "for (var i := 0; i < x[]; i += 1) { out[i] := x[i] * 0.5; }"));
        setPattern(m, dc, pattern(m, {"-1"}, 2));
        {
          player<ossia::audio_inlet, ossia::audio_outlet> p{*doc, m};
          std::vector<double> heard;
          p.source->f = [&](auto&, ossia::audio_outlet& o, const auto&) {
            o->set_channels(2);
            for(int c = 0; c < 2; c++)
              o->channel(c).assign(p.buffer, 1.);
          };
          p.sink->f = [&](ossia::audio_inlet& i, auto&, const auto&) {
            for(int k = 0; k < p.buffer; k++)
              heard.push_back(i->channels() ? i->channel(0)[k] : 0.);
          };
          p.run(2 * step);
          CHECK(heard.at(p.at(0.5 * step)) == 1.);
          CHECK(heard.at(p.at(1.5 * step)) == Catch::Approx(0.5).margin(1e-5));
        }

        stack.undo();
        stack.undo();
        while(stack.currentIndex() > before)
          stack.undo();
        spin();
        CHECK(m.lanes().empty());
        CHECK(m.nodes.empty());
        CHECK(score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc).cables.empty());
      }
    }
  });
}

TEST_CASE("Effect sequencer editor: a lane that is only a node has no graph to show", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    Editor e{*doc, m};
    auto add = new Scenario::Command::AddChildProcess{
        m,
        UuidKey<Process::ProcessModel>::fromString(
            QStringLiteral("13e1f4b0-1c2c-40e6-93ad-dfc91aac5335")),
        {}, QPointF{}};
    Lane l;
    l.id = m.newLaneId();
    l.graph = add->processId();
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(add);
    disp.submit(new EditLanes{m, {l}});
    spin();
    REQUIRE(m.graph(m.lanes()[0]));
    CHECK(!e.presenter->graphPresenter());
    e.menu("Add an empty lane");
    spin();
    CHECK(e.presenter->graphPresenter());
  });
}

TEST_CASE("Effect sequencer editor: effects are dropped in the chain of a lane", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    const auto fx = UuidKey<Process::ProcessModel>::fromString(
        QStringLiteral("13e1f4b0-1c2c-40e6-93ad-dfc91aac5335"));
    addLane(m, -1, fx, {}, dc);
    Editor e{*doc, m};
    auto& nodal = safe_cast<Nodal::Model&>(*m.graph(m.lanes()[0]));
    auto& first = effect_in(m, m.lanes()[0]);
    auto host = dynamic_cast<Dataflow::HostPresenter*>(e.presenter->graphPresenter());
    REQUIRE(host);

    const auto drop = [&](QPointF at) -> Process::ProcessModel& {
      std::vector<const Process::ProcessModel*> old;
      for(auto& p : nodal.nodes)
        old.push_back(&p);
      QMimeData mime;
      Process::ProcessData data;
      data.key = fx;
      Mime<Process::ProcessData>::Serializer{mime}.serialize(data);
      const auto before = stack.currentIndex();
      host->on_drop(at, mime);
      CHECK(stack.currentIndex() == before + 1);
      for(auto& p : nodal.nodes)
        if(!ossia::contains(old, &p))
          return p;
      FAIL("nothing was dropped");
      throw;
    };
    // The names of the way from the input to the output
    const auto way = [&] {
      std::vector<const Process::ProcessModel*> res;
      const Process::Port* port = nodal.portsNode(true)->outlets()[0];
      while(port && port->cables().size() == 1 && res.size() < 10)
      {
        auto p = qobject_cast<Process::ProcessModel*>(
            port->cables()[0].find(dc).sink().find(dc).parent());
        res.push_back(p);
        port = p == nodal.portsNode(false) ? nullptr : lanePorts(*p).out[audio];
      }
      return res;
    };
    using W = std::vector<const Process::ProcessModel*>;
    const W initial{&first, nodal.portsNode(false)};
    CHECK(way() == initial);

    // What gives a sound by itself is always heard
    const auto isBeside = [&](const Process::ProcessModel& p) {
      const auto ports = lanePorts(p);
      return ports.in[audio]->cables().empty() && ports.out[audio]->cables().size() == 1
             && &ports.out[audio]->cables()[0].find(dc).sink().find(dc)
                    == nodal.portsNode(false)->inlets()[0];
    };
    const auto uncable = [&](const Process::Port& port) {
      CommandDispatcher<>{dc.commandStack}.submit(new Dataflow::RemoveCable{
          score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc),
          port.cables()[0].find(dc)});
    };

    SECTION("Beside what is cabled")
    {
      for(const auto at :
          {first.position() - QPointF{20., 0.},
           nodal.portsNode(false)->position() + QPointF{500., 0.}})
      {
        auto& p = drop(at);
        CHECK(way() == initial);
        CHECK(isBeside(p));
        for(auto o : p.outlets())
          CHECK_FALSE(o->propagate());
        stack.undo();
        CHECK(way() == initial);
      }
    }
    SECTION("Each side is cabled where nothing is")
    {
      const auto in = nodal.portsNode(true)->outlets()[0];
      const auto out = nodal.portsNode(false)->inlets()[0];
      uncable(*out);
      {
        auto& p = drop({400., 300.});
        CHECK(lanePorts(p).in[audio]->cables().empty());
        CHECK(lanePorts(p).out[audio]->cables().size() == 1);
        CHECK(out->cables().size() == 1);
        CHECK(lanePorts(first).in[audio]->cables().size() == 1);
      }
      stack.undo();
      stack.undo();
      CHECK(way() == initial);
      uncable(*in);
      auto& p = drop({100., 300.});
      CHECK(lanePorts(p).in[audio]->cables().size() == 1);
      CHECK(lanePorts(p).out[audio]->cables().size() == 1);
      CHECK(out->cables().size() == 2);
    }
    SECTION("On a way with nothing on it")
    {
      Scenario::removeIntervalProcesses(
          {&first}, score::RemovalLinks::Reconnect, dc);
      CHECK(way() == W{nodal.portsNode(false)});
      auto& p = drop({100., 100.});
      CHECK(way() == W{&p, nodal.portsNode(false)});
      CHECK(isBeside(drop({100., 300.})));
      CHECK(way() == W{&p, nodal.portsNode(false)});
    }
    SECTION("Where the way splits, it is left alone")
    {
      auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
      CommandDispatcher<>{dc.commandStack}.submit(new Dataflow::CreateCable{
          model, getStrongId(model.cables), Process::CableType::ImmediateGlutton,
          *nodal.portsNode(true)->outlets()[0], *nodal.portsNode(false)->inlets()[0]});
      auto& p = drop({100., 300.});
      CHECK(isBeside(p));
      CHECK(p.position() == QPointF{100., 300.});
    }
    SECTION("What it moves without a chain goes back with it")
    {
      auto& model = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
      CommandDispatcher<>{dc.commandStack}.submit(new Dataflow::CreateCable{
          model, getStrongId(model.cables), Process::CableType::ImmediateGlutton,
          *nodal.portsNode(true)->outlets()[0], *nodal.portsNode(false)->inlets()[0]});
      const auto at = first.position();
      const auto end = nodal.portsNode(false)->position();
      auto& p = drop(at - QPointF{20., 0.});
      spin();
      CHECK(lanePorts(p).in[audio]->cables().empty());
      CHECK(first.position().x() > p.position().x() + p.size().width());
      const auto moved = first.position();
      stack.undo();
      spin();
      CHECK(first.position() == at);
      CHECK(nodal.portsNode(false)->position() == end);
      stack.redo();
      spin();
      CHECK(first.position() == moved);
    }
    SECTION("Of files dropped together, the first one is cabled where nothing is")
    {
      if(!ctx.interfaces<Process::ProcessFactoryList>().get(
             UuidKey<Process::ProcessModel>::fromString(
                 QStringLiteral("5354c61a-1649-4f59-b952-5c2f1b79c1bd"))))
        SKIP("no Faust");
      QTemporaryDir dir;
      QList<QUrl> urls;
      const QStringList names{"first", "second", "third"};
      for(const auto& name : names)
      {
        QFile f{dir.filePath(name + ".dsp")};
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.write("declare name \"" + name.toUtf8() + "\"; process = _,_;");
        urls.push_back(QUrl::fromLocalFile(f.fileName()));
      }
      QMimeData mime;
      mime.setUrls(urls);
      const auto at = first.position();
      Scenario::removeIntervalProcesses({&first}, score::RemovalLinks::Reconnect, dc);
      const auto before = stack.currentIndex();
      host->on_drop(at - QPointF{20., 0.}, mime);
      CHECK(stack.currentIndex() == before + 1);
      spin();
      const auto all = way();
      REQUIRE(all.size() == 2);
      CHECK(all[0]->prettyName() == names[0]);
      std::vector<double> x;
      for(auto& p : nodal.nodes)
        if(names.contains(p.prettyName()))
          x.push_back(p.position().x());
      CHECK(x.size() == 3);
      std::ranges::sort(x);
      CHECK(std::ranges::adjacent_find(x) == x.end());
      stack.undo();
      CHECK(way() == W{nodal.portsNode(false)});
    }
  });
}

TEST_CASE("Effect sequencer editor: all of a lane is shown", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    const auto fx = UuidKey<Process::ProcessModel>::fromString(
        QStringLiteral("13e1f4b0-1c2c-40e6-93ad-dfc91aac5335"));
    addLane(m, -1, fx, {}, dc);
    Editor e{*doc, m};
    auto& nodal = safe_cast<Nodal::Model&>(*m.graph(m.lanes()[0]));
    Dataflow::HostView* graph{};
    for(auto item : e.view->scene()->items())
      if(auto v = dynamic_cast<Dataflow::HostView*>(item))
        graph = v;
    REQUIRE(graph);
    REQUIRE(graph->presenter());
    const auto& canvas = *graph->presenter();
    const auto shown = [&] {
      int out = 0;
      for(auto item : e.view->scene()->items())
        if(auto n = dynamic_cast<Process::NodeItem*>(item))
          if(!graph->sceneBoundingRect().contains(n->sceneBoundingRect()))
            out++;
      return out == 0;
    };
    // The nodes fit in the part of the editor that the window shows
    auto docView = score::IDocument::try_get<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(docView);
    auto& gv = docView->view().view();
    gv.window()->resize(2800, 1000);
    gv.window()->show();
    spin();
    REQUIRE(gv.viewport()->width() >= 1000);
    CAPTURE(gv.viewport()->width(), gv.window()->width(), e.view->scene()->views().size());
    e.presenter->setHeight(700.);
    e.presenter->setWidth(1400., 1400.);
    spin();
    CHECK(canvas.zoom() == 1.);
    CHECK(shown());
    e.presenter->setWidth(520., 520.);
    spin();
    CHECK(canvas.zoom() < 1.);
    CHECK(shown());
    // One more, at the end
    e.presenter->setWidth(900., 900.);
    spin();
    CHECK(shown());
    insertEffect(nodal, fx, {}, dc);
    spin();
    CHECK(shown());

    // Not once the user chose what to see
    const auto at = graph->mapToScene(QPointF{300., 100.});
    const auto under = graph->content()->mapFromScene(at);
    const double zoom = canvas.zoom();
    QGraphicsSceneWheelEvent wheel{QEvent::GraphicsSceneWheel};
    wheel.setPos({300., 100.});
    wheel.setScenePos(at);
    wheel.setDelta(120);
    graph->scene()->sendEvent(graph, &wheel);
    CHECK(wheel.isAccepted());
    CHECK(canvas.zoom() == Catch::Approx(zoom * 1.2));
    CHECK(QLineF{graph->content()->mapFromScene(at), under}.length() < 0.01);
    e.presenter->setWidth(520., 520.);
    spin();
    CHECK(canvas.zoom() == Catch::Approx(zoom * 1.2));
  });
}

TEST_CASE("Effect sequencer editor: the graph of a lane is a node view", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    if(!score::test::popups_open_on_synthesized_input())
      SKIP("Wayland maps a popup only for a client the compositor sent input to");
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(m, -1, expression_fx, {}, doc->context());
    auto& effect = effect_in(m, m.lanes()[0]);
    Editor e{*doc, m};
    auto& canvas
        = *dynamic_cast<Dataflow::HostPresenter*>(e.presenter->graphPresenter());
    auto* graph = dynamic_cast<Dataflow::HostView*>(&canvas.canvasItem());
    REQUIRE(graph);
    // Its ports are the nodes at both ends, not strips on the edges
    CHECK(graph->contentRect().size() == graph->boundingRect().size());
    REQUIRE(canvas.nodeItems().size() == m.graph(m.lanes()[0])->asHost()->childProcesses().size());
    CHECK(ossia::count_if(canvas.nodeItems(), [](auto* node) {
            return Process::ownedByHost(node->model());
          }) >= 2);

    score::ZoomItem* tools{};
    for(auto item : graph->childItems())
      if(auto t = dynamic_cast<score::ZoomItem*>(item))
        tools = t;
    REQUIRE(tools);
    const double zoom = canvas.zoom();
    tools->zoom();
    CHECK(canvas.zoom() > zoom);
    tools->rescale();
    CHECK(canvas.zoom() == 1.);
    tools->recenter();
    CHECK(canvas.zoom() == Catch::Approx(zoom));

    const auto menuOn = [&](QPointF scenePos) {
      QStringList res;
      QTimer::singleShot(50, [&] {
        if(auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget()))
        {
          for(auto act : menu->actions())
            if(!act->isSeparator())
              res << act->text();
          menu->close();
        }
      });
      QGraphicsSceneContextMenuEvent ev{QEvent::GraphicsSceneContextMenu};
      ev.setPos(graph->mapFromScene(scenePos));
      ev.setScenePos(scenePos);
      ev.setScreenPos({200, 200});
      graph->scene()->sendEvent(graph, &ev);
      spin(100);
      return res;
    };
    const auto background
        = menuOn(graph->mapToScene(graph->boundingRect().bottomRight() - QPointF{8., 8.}));
    CHECK(background.contains("Add process"));
    CHECK(background.contains("Auto-layout"));
    for(auto* node : canvas.nodeItems())
    {
      doc->context().selectionStack.pushNewSelection(
          {const_cast<Process::ProcessModel*>(&node->model())});
      // On its title: elsewhere a cable may pass over it, and takes the selection
      const auto entries
          = menuOn(node->mapToScene(node->contentRect().topLeft() + QPointF{4., 4.}));
      CHECK(entries.contains("Add process"));
      CHECK(entries.contains("Replace") == (&node->model() == &effect));
      CHECK(entries.contains("Bypass") == (&node->model() == &effect));
      CHECK(
          entries.contains("Save selection as snippet") == (&node->model() == &effect));
    }
  });
}

TEST_CASE("Effect sequencer editor: Escape cancels, then goes back", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    setPattern(m, dc, pattern(m, {"1-------"}, 8));
    Editor e{*doc, m};
    auto p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        *doc);
    const auto escape = [&] {
      QKeyEvent ev{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
      QApplication::sendEvent(&p->view().view(), &ev);
      spin();
    };
    const auto on = [&](int step) { return e.at(Part::Step, 0, step); };
    const int n = e.commands();
    e.mouse(QEvent::GraphicsSceneMousePress, on(1));
    e.mouse(QEvent::GraphicsSceneMouseMove, on(3));
    REQUIRE(e.view->inGesture());
    escape();
    REQUIRE(p->displayedProcess() == &m);
    CHECK(!e.view->inGesture());
    CHECK(e.row(0) == "1-------");
    e.mouse(QEvent::GraphicsSceneMouseRelease, on(3));
    CHECK(e.commands() == n);

    e.drag({on(0), on(2)}, Qt::ControlModifier);
    REQUIRE(e.view->selection());
    escape();
    REQUIRE(p->displayedProcess() == &m);
    CHECK(!e.view->selection());

    dc.selectionStack.pushNewSelection({&m});
    escape();
    CHECK(p->displayedProcess() == nullptr);
  });
}

TEST_CASE(
    "Effect sequencer editor: the headers of the lanes are narrow and complete",
    "[effects][ui][gui][headers]")
{
  const auto type = GENERATE(audio, midi, message, texture);
  score::test::run_in_gui_app([=](const score::GUIApplicationContext& ctx) {
    INFO(int(type));
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    const std::array keys{
        expression_fx, midi_scale, value_filter,
        // An image filter
        UuidKey<Process::ProcessModel>::fromString(
            QStringLiteral("74ca45ff-92c9-44a0-8f1a-754dea05ee1b"))};
    if(!ctx.interfaces<Process::ProcessFactoryList>().get(keys[type]))
      return;
    for(int i = 0; i < 4; i++)
      addLane(m, -1, keys[type], {}, doc->context());
    REQUIRE(m.lanes().size() == 4);
    CHECK(m.signals(0).gives == 1 << type);
    Editor e{*doc, m};
    const auto check = [&](double width, double height, double most) {
      e.presenter->setHeight(height);
      e.presenter->setWidth(width, width);
      spin();
      const auto header = e.edge(0, 0).x();
      INFO(width << "x" << height << ": header " << header << ", lane "
                 << e.view->rect({Part::Step, 0, 0}).height());
      CHECK(header <= most);
      for(int lane = 0; lane < 4; lane++)
      {
        std::vector<QRectF> parts;
        for(auto part :
            {Part::Bypass, Part::Solo, Part::Name, Part::LaneLength, Part::LaneRate})
        {
          if(part != Part::Name && !e.view->has(part, lane))
            continue;
          const auto r = e.view->rect({part, lane});
          INFO("part " << int(part) << " of lane " << lane);
          CHECK(r.left() >= 0.);
          CHECK(r.right() <= header);
          CHECK(r.width() >= 14.);
          CHECK(e.view->hit(r.center()).part == part);
          for(const auto& other : parts)
            CHECK(!r.intersects(other));
          parts.push_back(r);
        }
        CHECK(parts.size() == 2);
        CHECK(e.view->rect({Part::Name, lane}).width() >= 50.);
      }
    };
    check(705., 700., 185.);
    check(1400., 700., 210.);
    // Half of it for the lanes and the settings of the steps
    check(500., 430., 185.);
  });
}

TEST_CASE("Effect sequencer editor: the menus", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    const auto fx = UuidKey<Process::ProcessModel>::fromString(
        QStringLiteral("13e1f4b0-1c2c-40e6-93ad-dfc91aac5335"));
    const auto a = addLane(m, -1, fx, {}, dc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    setPattern(m, dc, pattern(m, {"12--"}));
    Editor e{*doc, m};

    // What was clicked first, then what it is in
    const auto in_order = [](const QStringList& entries, const QStringList& expected) {
      qsizetype from = 0;
      for(auto& text : expected)
      {
        INFO(text.toStdString() << " in " << entries.join(", ").toStdString());
        from = entries.indexOf(text, from);
        REQUIRE(from >= 0);
      }
    };
    in_order(
        e.entries(e.at(Part::Step, 0, 1)),
        {"Chance", "Split here", "Steps of the lane", "Remove the effect",
         "Add an effect...", "Step length of the pattern", "Rename the pattern"});
    in_order(
        e.entries(e.at(Part::Name, 0)),
        {"Rename the effect", "Steps of the lane", "Add an effect...",
         "Step length of the pattern"});
    in_order(
        e.entries(e.at(Part::PatternTab, 0)),
        {"Step length of the pattern", "Duplicate the pattern", "Add an empty pattern",
         "Add an effect..."});
    // It is open already
    CHECK(!e.entries(e.at(Part::Name, 0)).contains("Open the effect"));
    CHECK(!e.entries(e.at(Part::Step, 0, 3)).contains("Chance"));
    CHECK(!e.entries(e.at(Part::Name, 0)).contains("Paste the effect"));

    score::test::control_named(effect_in(m, m.lanes()[0]), "Expression")
        .setValue(std::string("out[0] := 0.25;"));
    const auto same = [&](const Lane& l) {
      REQUIRE(m.graph(l) != m.graph(*m.lane(a)));
      auto& copy = effect_in(m, l);
      CHECK(
          score::test::control_named(copy, "Expression").value()
          == ossia::value{std::string("out[0] := 0.25;")});
      const auto ports = lanePorts(copy);
      CHECK(ports.in[audio]->cables().size() == 1);
      CHECK(ports.out[audio]->cables().size() == 1);
      CHECK(m.laneName(l) == m.laneName(*m.lane(a)));
    };
    int before = stack.currentIndex();
    e.menu("Duplicate the effect", e.at(Part::Name, 0));
    CHECK(stack.currentIndex() == before + 1);
    REQUIRE(m.lanes().size() == 3);
    CHECK(m.lanes()[0].id == a);
    same(m.lanes()[1]);
    CHECK(e.view->selectedLane() == m.lanes()[1].id);
    stack.undo();
    CHECK(m.lanes().size() == 2);

    before = stack.currentIndex();
    e.menu("Copy the effect", e.at(Part::Name, 0));
    CHECK(stack.currentIndex() == before);
    e.menu("Paste the effect", e.at(Part::Name, 1));
    CHECK(stack.currentIndex() == before + 1);
    REQUIRE(m.lanes().size() == 3);
    same(m.lanes()[2]);
    // In another sequencer, that has nothing for audio yet
    auto& other = make(*doc);
    Editor e2{*doc, other};
    e2.menu("Paste the effect");
    REQUIRE(other.lanes().size() == 1);
    CHECK(
        score::test::control_named(effect_in(other, other.lanes()[0]), "Expression").value()
        == ossia::value{std::string("out[0] := 0.25;")});
    CHECK(other.outlets().size() == 1);

    // The pattern that was clicked, not the current one
    Editor e4{*doc, m};
    e4.click(Part::NewPattern);
    REQUIRE(m.currentPattern() == 1);
    e4.menu("Duplicate the pattern", e4.at(Part::PatternTab, 0));
    REQUIRE(m.patterns().size() == 3);
    CHECK(m.currentPattern() == 1);
    CHECK(m.patterns()[1].lanes == m.patterns()[0].lanes);
    e4.menu("Remove the pattern", e4.at(Part::PatternTab, 0));
    CHECK(m.patterns().size() == 2);
    CHECK(m.currentPattern() == 0);

    // No room for one more
    {
      auto full = std::vector<Pattern>(Model::maxPatterns, m.patterns()[0]);
      full.back().name = "Last";
      CommandDispatcher<>{dc.commandStack}.submit(new EditPatterns{m, full, 0});
      spin();
      const auto at = stack.currentIndex();
      for(auto action : {"Duplicate the pattern", "Add an empty pattern"})
        e4.menu(action, e4.at(Part::PatternTab, 0));
      e4.click(Part::NewPattern);
      CHECK(stack.currentIndex() == at);
      CHECK(m.patterns().back().name == "Last");
      stack.undo();
    }

    // One that went away while its menu was open
    for(const char* action :
        {"Step length of the pattern", "Rename the pattern", "Duplicate the pattern",
         "Add an empty pattern", "Remove the pattern"})
    {
      INFO(action);
      CommandDispatcher<>{dc.commandStack}.submit(
          new EditPatterns{m, std::vector<Pattern>(3, m.patterns()[0]), 0});
      spin();
      QMenu menu;
      e4.fillMenu(menu, e4.at(Part::PatternTab, 2));
      CommandDispatcher<>{dc.commandStack}.submit(
          new EditPatterns{m, std::vector<Pattern>(1, m.patterns()[0]), 0});
      const auto patterns = m.patterns();
      const auto at = stack.currentIndex();
      for(auto act : menu.actions())
        if(act->text() == QLatin1String(action))
        {
          (act->menu() ? act->menu()->actions()[0] : act)->trigger();
          break;
        }
      CHECK(stack.currentIndex() == at);
      CHECK(m.patterns() == patterns);
    }
  });
}

TEST_CASE("Effect sequencer editor: the length and the rate of a lane", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    for(int i = 0; i < 2; i++)
      addLane(m, -1, laneGraphKey(), {}, dc);
    setPattern(m, dc, pattern(m, {"12--12--", "1-------"}, 8));
    Editor e{*doc, m};
    const auto lane = [&] { return *m.pattern().find(m.lanes()[1].id); };
    const auto up = [&](Part part, int index, double by) {
      const auto from = e.at(part, index);
      e.drag({from, from - QPointF{0., by / 2.}, from - QPointF{0., by}});
    };

    // Nothing in the header until it has one of its own
    CHECK(!e.view->has(Part::LaneLength, 1));
    e.menu(e.submenu("Steps of the lane", "8", e.at(Part::Name, 1)));
    CHECK(lane().length == 8);
    REQUIRE(e.view->has(Part::LaneLength, 1));
    CHECK(!e.view->has(Part::LaneLength, 0));

    int n = e.commands();
    up(Part::LaneLength, 1, -18.);
    CHECK(lane().length == 5);
    CHECK(e.commands() == n + 1);
    CHECK(m.pattern().length == 8);
    up(Part::LaneRate, 1, 6. * (20 - m.pattern().division));
    CHECK(lane().division == 20);
    up(Part::Rate, -1, 6.);
    CHECK(m.pattern().division == 17);
    CHECK(lane().division == 20);
    up(Part::LaneLength, 1, -1000.);
    CHECK(lane().length == 1);

    // Again as the pattern
    e.menu(e.submenu("Step length of the lane", "As the pattern", e.at(Part::Name, 1)));
    CHECK(lane().division == 0);
    n = e.commands();
    e.mouse(QEvent::GraphicsSceneMouseDoubleClick, e.at(Part::LaneLength, 1));
    e.mouse(QEvent::GraphicsSceneMouseRelease, e.at(Part::LaneLength, 1));
    CHECK(lane().length == 0);
    CHECK(e.commands() == n + 1);
    CHECK(!e.view->has(Part::LaneLength, 1));
  });
}

TEST_CASE("Effect sequencer editor: the settings of the steps", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    for(int i = 0; i < 2; i++)
      addLane(m, -1, laneGraphKey(), {}, dc);
    setPattern(m, dc, pattern(m, {"12--1-1-", "1-------"}, 8));
    Editor e{*doc, m};
    e.view->selectLane(m.lanes()[0].id);
    using F = Process::StepField;
    const auto trig = [&](int step, int lane = 0) {
      return m.pattern().find(m.lanes()[lane].id)->trigs[step];
    };
    const auto choose = [&](F f) {
      for(int i = 0; i < 9; i++)
        if(View::fieldAt(i) == f)
          e.click(Part::Field, i);
      REQUIRE(e.view->field() == f);
    };
    //! Where a value is in the bar of a step
    const auto bar = [&](int step, double height) {
      const auto r = e.view->rect({Part::Bar, -1, step});
      return QPointF{r.center().x(), r.bottom() - height * r.height()};
    };

    // Shown in full view, all of it within reach
    REQUIRE(e.view->valuesShown());
    for(int i = 0; i < 9; i++)
      CHECK(e.view->hit(e.at(Part::Field, i)) == View::Hit{Part::Field, i});
    for(auto part : {Part::RandomField, Part::ResetField, Part::Values})
      CHECK(e.view->hit(e.at(part)) == View::Hit{part});
    CHECK(e.view->hit(e.at(Part::Bar, -1, 3)) == View::Hit{Part::Bar, -1, 3});

    {
      QGraphicsSceneHoverEvent ev{QEvent::GraphicsSceneHoverMove};
      ev.setPos(e.at(Part::Values));
      e.view->scene()->sendEvent(e.view, &ev);
      CHECK(e.view->toolTip().startsWith("Values"));
    }

    // Drawn over several steps in one go
    int n = e.commands();
    choose(F::Velocity);
    e.drag({bar(4, 0.5), bar(5, 0.4), bar(6, 0.25)});
    CHECK(e.commands() == n + 1);
    CHECK(trig(4).velocity == Catch::Approx(0.5f));
    CHECK(trig(6).velocity == Catch::Approx(0.25f));
    CHECK(trig(0).velocity == 1.f);
    CHECK(trig(4, 1).velocity == 1.f);
    // A tie is as loud as its block
    e.drag({bar(1, 0.5)});
    CHECK(trig(0).velocity == Catch::Approx(0.5f));
    CHECK(trig(1).velocity == 1.f);

    // The hits of a ratchet are apart from the start
    choose(F::Ratchet);
    n = e.commands();
    e.drag({bar(4, 0.), bar(4, 3. / 7.)});
    CHECK(trig(4).ratchet == 4);
    CHECK(trig(4).gate == 0.5f);
    CHECK(e.commands() == n + 1);
    e.click(Part::ResetField);
    CHECK(trig(4).ratchet == 1);
    CHECK(trig(4).gate == 1.f);
    stack.undo();
    CHECK(trig(4).ratchet == 4);

    // Every step, or those that are selected
    choose(F::Offset);
    e.drag({bar(0, 0.5), bar(0, 0.75)}, Qt::ShiftModifier);
    CHECK(trig(0).offset == Catch::Approx(0.25f).margin(0.01));
    CHECK(trig(7).offset == Catch::Approx(0.25f).margin(0.01));
    e.click(Part::ResetField);
    CHECK(trig(0).offset == 0.f);
    n = e.commands();
    e.drag({e.at(Part::Step, 0, 4), e.at(Part::Step, 0, 6)}, Qt::ControlModifier);
    CHECK(e.commands() == n);
    CHECK(e.view->selectedSteps(0) == View::StepRange{4, 3});
    CHECK(!e.view->selectedSteps(1).count);
    e.drag({bar(0, 0.5), bar(0, 0.)}, Qt::ShiftModifier);
    CHECK(trig(3).offset == 0.f);
    CHECK(trig(4).offset == -0.5f);
    CHECK(trig(6).offset == -0.5f);
    CHECK(trig(7).offset == 0.f);
    e.click(Part::RandomField);
    CHECK(trig(4).offset != -0.5f);
    CHECK(trig(3).offset == 0.f);

    score::test::check_exposed_parts(*e.view);

    // Hidden: the lanes have the room
    const double bottom = e.view->gridBottom();
    e.click(Part::Values);
    CHECK(!e.view->valuesShown());
    CHECK(e.view->hit({e.view->width() - 5., bottom - 5.}).part != Part::Bar);
    CHECK(e.view->gridBottom() < bottom);
  });
}

TEST_CASE("Effect sequencer editor: steps are copied, moved and generated", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    for(int i = 0; i < 2; i++)
      addLane(m, -1, laneGraphKey(), {}, dc);
    auto p = pattern(m, {"12--1---", "--------"}, 8);
    p.lanes[0].trigs[0].ratchet = 3;
    setPattern(m, dc, p);
    Editor e{*doc, m};
    const auto on = [&](int lane, int step) { return e.at(Part::Step, lane, step); };
    const auto trig = [&](int lane, int step) {
      return m.pattern().find(m.lanes()[lane].id)->trigs[step];
    };

    e.menu("Copy the steps of the lane", on(0, 0));
    e.menu("Paste the steps here", on(1, 2));
    CHECK(e.row(1) == "--12--1-");
    CHECK(trig(1, 2).ratchet == 3);

    e.drag({on(0, 0), on(1, 2)}, Qt::ControlModifier);
    e.menu("Copy the selected steps", on(0, 1));
    e.menu("Clear the selected steps", on(0, 1));
    CHECK(e.row(0) == "----1---");
    CHECK(e.row(1) == "---1--1-");
    e.menu("Paste the steps", e.at(Part::Name, 0));
    CHECK(e.row(0) == "12--1---");
    CHECK(e.row(1) == "--11--1-");

    e.menu("Rotate right", on(0, 0));
    CHECK(e.row(0) == "-12--1--");
    CHECK(trig(0, 1).ratchet == 3);
    e.menu("Rotate left", on(0, 0));
    CHECK(e.row(0) == "12--1---");

    QMenu menu;
    e.fillMenu(menu, e.at(Part::Name, 0));
    for(auto act : menu.actions())
      if(act->text() == "Euclidean fill")
        for(auto sub : act->menu()->actions())
          if(sub->text() == "Add to the steps")
            sub->menu()->actions()[3]->trigger();
    CHECK(e.row(0) == "121-1-1-");

    // The conditions of the pattern sequencer
    QMenu step;
    e.fillMenu(step, on(0, 0));
    for(auto act : step.actions())
      if(act->text() == "Plays")
        for(auto sub : act->menu()->actions())
          if(sub->text() == "Except the first time")
            sub->trigger();
    CHECK(trig(0, 0).condition == Process::StepCondition::NotFirst);
    e.menu("Reset the settings of the step", on(0, 0));
    CHECK(trig(0, 0) == Process::StepTrig{});

    // What is chosen already is not a step to undo
    const auto tab = e.at(Part::PatternTab, 0);
    const QByteArray division = "1/" + QByteArray::number(m.pattern().division);
    const int steps = e.commands();
    e.menu("Reset the settings of the step", on(0, 0));
    e.menu(Editor::submenu("Chance", "100 %", on(0, 0)));
    e.menu(Editor::submenu("Step length of the pattern", division.constData(), tab));
    CHECK(e.commands() == steps);
    e.menu(Editor::submenu("Chance", "50 %", on(0, 0)));
    e.menu(Editor::submenu("Step length of the pattern", "1/5", tab));
    CHECK(e.commands() == steps + 2);
  });
}

TEST_CASE("Effect sequencer editor: the settings of a tied step", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    auto p = pattern(m, {"1222-12-"}, 8);
    const Process::StepTrig head{.velocity = 0.25f, .chance = 0.5f, .ratchet = 2};
    p.lanes[0].trigs[0] = head;
    p.lanes[0].trigs[2] = {.offset = 0.25f, .ratchet = 3};
    setPattern(m, dc, p);
    Editor e{*doc, m};
    const auto on = [&](int step) { return e.at(Part::Step, 0, step); };
    const auto trig = [&](int step) {
      return m.pattern().find(m.lanes()[0].id)->trigs[step];
    };
    using F = Process::StepField;

    SECTION("reset leaves the ratchet of the other steps")
    {
      e.menu("Reset the settings of the step", on(2));
      CHECK(trig(2) == Process::StepTrig{});
      CHECK(trig(0) == Process::StepTrig{.ratchet = 2});
      e.menu("Reset the settings of the step", on(0));
      CHECK(trig(0) == Process::StepTrig{});
    }
    SECTION("what is common to a block is edited from any of its steps")
    {
      e.drag({on(2), on(3)}, Qt::ControlModifier);
      REQUIRE(e.view->selectedSteps(0) == View::StepRange{2, 2});
      e.view->setField(F::Velocity);
      const int n = e.commands();
      SECTION("reset")
      {
        e.click(Part::ResetField);
        CHECK(trig(0).velocity == 1.f);
      }
      SECTION("random")
      {
        e.click(Part::RandomField);
        CHECK(trig(0).velocity != 0.25f);
      }
      SECTION("dragged")
      {
        const auto r = e.view->rect({Part::Bar, -1, 2});
        const QPointF from{r.center().x(), r.bottom() - 0.25 * r.height()};
        e.drag({from, from - QPointF{0., 0.5 * r.height()}}, Qt::ShiftModifier);
        CHECK(trig(0).velocity == Catch::Approx(0.75f).margin(0.02));
      }
      CHECK(e.commands() == n + 1);
      CHECK(trig(0).chance == 0.5f);
      CHECK(trig(2).velocity == 1.f);
      CHECK(trig(5).velocity == 1.f);
      doc->commandStack().undo();
      CHECK(trig(0) == head);
    }
  });
}

TEST_CASE("Effect sequencer editor: gestures on lanes of several rates", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    for(int i = 0; i < 3; i++)
      addLane(m, -1, laneGraphKey(), {}, dc);
    // A bar of sixteenths, a bar of eighths, half a bar of sixteenths
    auto p = pattern(m, {"----1111--------", "--12----", "1-------"}, 16);
    p.lanes[1].length = 8;
    p.lanes[1].division = 8;
    p.lanes[2].length = 8;
    setPattern(m, dc, p);
    Editor e{*doc, m};
    const auto on = [&](int lane, int step) { return e.at(Part::Step, lane, step); };
    using Range = View::StepRange;

    // Steps are drawn where they are seen
    e.drag({on(1, 5), on(1, 6)});
    CHECK(e.row(1).substr(0, 8) == "--12-11-");
    e.drag({on(1, 6), on(1, 7)}, Qt::ShiftModifier);
    CHECK(e.row(1).substr(0, 8) == "--12-122");
    doc->commandStack().undo();
    doc->commandStack().undo();

    // The second beat of all of them
    e.drag({on(0, 4), on(0, 7), on(1, 3), on(2, 7)}, Qt::ControlModifier);
    CHECK(e.view->selectedSteps(0) == Range{4, 4});
    CHECK(e.view->selectedSteps(1) == Range{2, 2});
    CHECK(e.view->selectedSteps(2) == Range{4, 4});
    e.menu("Copy the selected steps", on(0, 4));
    e.menu("Clear the selected steps", on(0, 4));
    CHECK(e.row(0) == "----------------");
    CHECK(e.row(1).substr(0, 8) == "--------");
    CHECK(e.row(2).substr(0, 8) == "1-------");
    // Into the fourth one
    e.menu("Paste the steps here", on(0, 12));
    CHECK(e.row(0) == "------------1111");
    CHECK(e.row(1).substr(0, 8) == "------12");
    CHECK(e.row(2).substr(0, 8) == "1-------");

    // In the second half, the short lane is at its start again
    e.view->clearSelection();
    e.drag({on(0, 6), on(0, 9)}, Qt::ControlModifier);
    e.drag({on(0, 6), {on(0, 9).x(), on(2, 0).y()}}, Qt::ControlModifier);
    CHECK(e.view->selectedSteps(2) == Range{6, 4});
    e.menu("Clear the selected steps", on(0, 6));
    CHECK(e.row(2).substr(0, 8) == "--------");

    // What plays there too
    Model::Playing now;
    now.pattern = 0;
    now.lanes.assign(3, {9, true});
    m.setPlaying(now);
    score::test::check_exposed_parts(*e.view);
  });
}

TEST_CASE("Effect sequencer editor: what plays does not change the pattern under the hand", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    auto p = pattern(m, {"--------"}, 8);
    CommandDispatcher<>{dc.commandStack}.submit(new EditPatterns{m, {p, p}, 0});
    Editor e{*doc, m, Editor::Small{}};
    const auto row = [&](int pattern) {
      return std::ranges::count_if(m.patterns()[pattern].lanes[0].steps, [](auto s) {
        return s != Process::StepState::Off;
      });
    };
    const auto plays = [&](int pattern) {
      Model::Playing now;
      now.pattern = pattern;
      m.setPlaying(now);
    };

    const auto from = e.at(Part::Step, 0, 1), to = e.at(Part::Step, 0, 3);
    e.mouse(QEvent::GraphicsSceneMousePress, from);
    plays(1);
    CHECK(m.shownPattern() == 0);
    e.mouse(QEvent::GraphicsSceneMouseMove, to);
    e.mouse(QEvent::GraphicsSceneMouseRelease, to);
    CHECK(row(0) == 3);
    CHECK(row(1) == 0);
    CHECK(m.shownPattern() == 1);
    {
      QMenu menu;
      e.fillMenu(menu, e.at(Part::Step, 0, 0));
      plays(0);
      CHECK(m.shownPattern() == 1);
    }
    CHECK(m.shownPattern() == 0);
    plays(1);
    plays(-1);
    CHECK(m.shownPattern() == m.currentPattern());
  });
}

TEST_CASE("Effect sequencer editor: a new lane can be put in all the room that is left", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    View view{m, nullptr};
    view.setWidth(500.);
    const auto check = [&] {
      for(const double h : {120., 131., 154., 187., 400.})
      {
        CAPTURE(m.lanes().size(), h);
        view.setHeight(h);
        const auto r = view.rect({Part::NewLane});
        CHECK(r.y() >= view.gridBottom() - 20.);
        CHECK(r.bottom() == h);
        CHECK(view.hit({250., h - 1.}) == View::Hit{Part::NewLane});
      }
    };
    check();
    for(int i = 0; i < 3; i++)
      addLane(m, -1, laneGraphKey(), {}, doc->context());
    check();
    // Over the values it is a row like the others
    view.showValues(true);
    CHECK(view.rect({Part::NewLane}).bottom() < view.valuesTop());
  });
}

TEST_CASE("Effect sequencer editor: only the plus adds a lane", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    Editor e{*doc, m};
    int asked = 0;
    e.view->actions.newLane = [&] { asked++; };
    const auto sign = e.at(Part::NewLane);
    const auto beside = sign + QPointF{20., 0.};
    REQUIRE(e.view->hit(beside).part == Part::NewLane);
    e.drag({beside});
    CHECK(asked == 0);
    e.drag({beside, sign});
    CHECK(asked == 0);
    e.drag({sign, beside});
    CHECK(asked == 0);
    e.drag({sign});
    CHECK(asked == 1);
  });
}

TEST_CASE("Effect sequencer editor: the sign of a port selects it", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    for(int i = 0; i < 2; i++)
      addLane(m, -1, expression_fx, {}, doc->context());
    auto lanes = m.lanes();
    for(auto& l : lanes)
      l.name = "A";
    CommandDispatcher<>{doc->context().commandStack}.submit(new EditLanes{m, lanes});
    Editor e{*doc, m};
    e.view->showValues(false);
    const int n = e.commands();
    const auto name = e.view->rect({Part::Name, 1});
    std::vector<const Process::Port*> found;
    std::vector<QPointF> places;
    for(double x = name.left(); x < name.right(); x += 1.)
    {
      const QPointF at{x, name.center().y()};
      const auto h = e.view->hit(at);
      if(h.part != Part::Port)
        continue;
      CHECK(h.index == 1);
      const auto port = e.view->portOf(h);
      REQUIRE(port);
      if(found.empty() || found.back() != port)
      {
        found.push_back(port);
        places.push_back(at + QPointF{3., 0.});
      }
    }
    // What it hears, then what it gives
    REQUIRE(found.size() == 2);
    CHECK(ossia::contains(m.inlets(), found[0]));
    CHECK(ossia::contains(m.outlets(), found[1]));
    const auto& stack = doc->context().selectionStack;
    for(int i = 0; i < 2; i++)
    {
      e.drag({places[i]});
      spin();
      const auto selected = stack.currentSelection();
      REQUIRE(selected.size() == 1);
      CHECK(selected.contains(found[i]));
      CHECK(e.view->selectedLane() == m.lanes()[1].id);
    }
    CHECK(e.commands() == n);
    // Beside them it is still the lane
    CHECK(e.view->hit({name.left() + 2., name.center().y()}).part == Part::Name);
  });
}

TEST_CASE("Effect sequencer editor: a last lane says what remains of the input", "[effects][ui][gui][dry]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    Editor e{*doc, m};
    e.view->showValues(false);
    const auto is = [&](std::vector<double> expected) {
      for(std::size_t i = 0; i < expected.size(); i++)
      {
        CAPTURE(i);
        CHECK(e.view->dryAt((i + 0.25) * 0.5) == Catch::Approx(expected[i]).margin(1e-6));
      }
    };
    is({1., 1., 1., 1.});

    for(int i = 0; i < 2; i++)
      addLane(m, -1, expression_fx, {}, dc);
    auto p = pattern(m, {"1-1-", "--11"});
    p.division = 8;
    setPattern(m, dc, p);
    const auto edit = [&](auto f) {
      auto lanes = m.lanes();
      f(lanes);
      CommandDispatcher<>{dc.commandStack}.submit(new EditLanes{m, lanes});
    };
    const auto input = [&](float v) {
      CommandDispatcher<>{dc.commandStack}.submit(
          new Process::SetControlValue{*m.inputLevel, v});
    };
    is({0., 1., 0., 0.});

    // In series, what each lets through of what the one before did
    edit([](auto& l) { l[0].mix = 0.6f; l[1].mix = 0.5f; });
    is({0.4, 1., 0.2, 0.5});
    input(0.3f);
    is({0.4, 0.3, 0.2, 0.5});
    // In parallel, the sum, no more than all of it
    CommandDispatcher<>{dc.commandStack}.submit(new SetRouting{m, Routing::Parallel});
    is({0.4, 0.3, 0.9, 0.5});
    edit([](auto& l) { l[0].mix = 0.2f; });
    is({0.8, 0.3, 1., 0.5});
    stack.undo();
    stack.undo();
    is({0.4, 0.3, 0.2, 0.5});

    // How much a step lets in, and for how long
    p.lanes[0].trigs[0].velocity = 0.5f;
    p.lanes[1].trigs[3].gate = 0.5f;
    setPattern(m, dc, p);
    is({0.7, 0.3, 0.2, 0.5});
    CHECK(e.view->dryAt(3.75 * 0.5) == Catch::Approx(0.3));
    edit([](auto& l) { l[1].bypassed = true; });
    is({0.7, 0.3, 0.4, 0.3});

    // Above the lanes, with its level, and nothing of it in them
    const auto level = e.view->rect({Part::Input});
    CHECK(level.y() > e.view->rect({Part::Length}).bottom());
    CHECK(level.bottom() < e.view->rect({Part::Step, 0, 0}).y());
    CHECK(level.right() < e.edge(0, 0).x());
    // On the line of the lane beside it
    CHECK(level.x() == 0.);
    CHECK(level.height() == 20.);
    CHECK(e.view->hit(level.center()) == View::Hit{Part::Input});
    input(1.f);
    QImage img{e.view->boundingRect().size().toSize(), QImage::Format_ARGB32_Premultiplied};
    img.fill(Qt::black);
    {
      QPainter painter{&img};
      e.view->paint(&painter, nullptr, nullptr);
    }
    const auto dry = Process::GridStyle::instance().input[0].rgb();
    const int x = int(e.view->rect({Part::Step, 0, 1}).center().x());
    const int lanes = int(e.view->rect({Part::Step, 0, 0}).y());
    int above = 0, in = 0;
    for(int y = 0; y < int(e.view->rect({Part::NewLane}).y()); y++)
      (y < lanes ? above : in) += img.pixel(x, y) == dry;
    CHECK(above > 15);
    CHECK(in == 0);
  });
}

TEST_CASE("Effect sequencer editor: the mixer has the levels of all the lanes", "[effects][ui][gui][mixer]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    for(int i = 0; i < 2; i++)
      addLane(m, -1, expression_fx, {}, doc->context());
    addLane(m, -1, laneGraphKey(), {}, doc->context());
    Editor e{*doc, m};
    e.view->showValues(false);
    int n = stack.currentIndex();
    const auto saved = score::test::save_as_json(*doc);
    const double steps = e.edge(0, 0).x();
    const double end = e.view->rect({Part::Step, 0, 15}).right();
    const std::array parts{Part::Mix, Part::Pan, Part::Volume, Part::Cut};
    for(auto part : parts)
      CHECK(!e.view->has(part, 0));

    e.click(Part::Mixer);
    CHECK(e.view->mixerShown());
    CHECK(e.edge(0, 0).x() > steps + 100.);
    CHECK(e.view->rect({Part::Step, 0, 15}).right() <= end + 1.);
    // Not in the document
    CHECK(stack.currentIndex() == n);
    CHECK(score::test::save_as_json(*doc) == saved);

    const auto check_places = [&](const View& view) {
      for(int lane : {0, 1})
        for(auto part : parts)
        {
          CAPTURE(lane, int(part));
          REQUIRE(view.has(part, lane));
          const auto r = view.rect({part, lane});
          CHECK(r.height() >= 12.);
          CHECK(r.right() < view.rect({Part::Step, lane, 0}).x());
          CHECK(r.x() > view.rect({Part::Name, lane}).right());
          CHECK(view.hit(r.center()) == View::Hit{part, lane});
          for(auto other : parts)
            CHECK((other == part || !r.intersects(view.rect({other, lane}))));
        }
    };
    check_places(*e.view);
    // An empty lane has nothing to mix
    CHECK(!e.view->has(Part::Mix, 2));
    CHECK(!e.view->has(Part::Volume, 2));
    CHECK(e.view->has(Part::Cut, 2));

    // One step for a drag, none for one that comes back
    const auto mix = e.at(Part::Mix, 1);
    e.drag({mix, mix - QPointF{20., 0.}, mix - QPointF{40., 0.}});
    CHECK(m.lanes()[1].mix < 0.9f);
    CHECK(m.lanes()[0].mix == 1.f);
    CHECK(e.view->selectedLane() == m.lanes()[1].id);
    CHECK(stack.currentIndex() == n + 1);
    e.mouse(QEvent::GraphicsSceneMouseDoubleClick, mix);
    e.mouse(QEvent::GraphicsSceneMouseRelease, mix);
    CHECK(m.lanes()[1].mix == 1.f);
    CHECK(stack.currentIndex() == n + 2);
    e.drag({mix, mix - QPointF{40., 0.}, mix});
    CHECK(stack.currentIndex() == n + 2);
    e.mouse(QEvent::GraphicsSceneMousePress, mix);
    e.mouse(QEvent::GraphicsSceneMouseMove, mix - QPointF{40., 0.});
    CHECK(m.lanes()[1].mix < 1.f);
    CHECK(e.presenter->deselectAll());
    CHECK(m.lanes()[1].mix == 1.f);
    e.mouse(QEvent::GraphicsSceneMouseRelease, mix);
    CHECK(stack.currentIndex() == n + 2);

    const auto pan = e.at(Part::Pan, 0);
    e.drag({pan, pan + QPointF{300., 0.}});
    CHECK(m.lanes()[0].pan == 1.f);
    e.menu("Type a value...", e.at(Part::Volume, 0));
    e.type("-6 dB");
    CHECK(m.lanes()[0].volume == Catch::Approx(0.501).margin(0.001));

    // What it does while its steps are off
    n = stack.currentIndex();
    e.click(Part::Cut, 0);
    REQUIRE(score::test::wait_until([] { return QApplication::activePopupWidget(); }, 3000));
    auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    REQUIRE(menu);
    REQUIRE(menu->actions().size() == 3);
    CHECK(menu->actions()[0]->isChecked());
    menu->actions()[1]->trigger();
    menu->close();
    spin();
    CHECK(m.lanes()[0].cut == CutMode::Input);
    CHECK(stack.currentIndex() == n + 1);
    stack.undo();
    CHECK(m.lanes()[0].cut == CutMode::Both);

    // In low lanes, on a line; without room for the steps, it goes
    {
      View low{m, nullptr};
      CHECK(!low.mixerShown());
      low.showMixer(true);
      low.setWidth(700.);
      low.setHeight(low.minimumGridHeight() - 45.);
      REQUIRE(low.rect({Part::Name, 0}).height() < 36.);
      check_places(low);
    }
    e.presenter->setWidth(330., 330.);
    CHECK(!e.view->has(Part::Mixer));
    CHECK(!e.view->has(Part::Mix, 0));
    CHECK(e.edge(0, 0).x() < 150.);
  });
}

TEST_CASE("Effect sequencer editor: many patterns, and their names", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    Editor e{*doc, m};
    const double unnamed = e.view->rect({Part::PatternTab, 0}).width();
    auto patterns = m.patterns();
    patterns.resize(60, patterns[0]);
    patterns[1].name = "Chorus";
    CommandDispatcher<>{dc.commandStack}.submit(new EditPatterns{m, patterns, 0});
    CHECK(e.view->rect({Part::PatternTab, 1}).width() > unnamed);

    const auto view = e.view->boundingRect();
    for(int n : {0, 1, 30, 59})
    {
      CommandDispatcher<>{dc.commandStack}.submit(new SetCurrentPattern{m, n});
      INFO(n);
      const View::Hit h{Part::PatternTab, n};
      CHECK(view.contains(e.view->rect(h)));
      CHECK(e.view->hit(e.at(Part::PatternTab, n)) == h);
      for(auto part :
          {Part::NewPattern, Part::Length, Part::Rate, Part::Routing, Part::Input,
           Part::Values})
      {
        CHECK(view.contains(e.view->rect({part})));
        CHECK(e.view->hit(e.at(part)) == View::Hit{part});
      }
    }
    e.click(Part::PatternTab, 58);
    CHECK(m.currentPattern() == 58);
  });
}

TEST_CASE("Effect sequencer editor: the effects of a lane do not hide each other", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    // Wider than what the command that adds it leaves it.
    const Process::ProcessModelFactory* wide{};
    for(auto& f : ctx.interfaces<Process::ProcessFactoryList>())
      if(f.prettyName() == "Midi filter")
        wide = &f;
    REQUIRE(wide);
    addLane(m, -1, wide->concreteKey(), {}, dc);
    auto& nodal = safe_cast<Nodal::Model&>(*m.graph(m.lanes()[0]));
    const auto positions = [&] {
      std::vector<QPointF> res;
      for(auto& p : nodal.nodes)
        res.push_back(p.position());
      return res;
    };
    // To show it is not to edit it
    const auto unshown = positions();
    Editor e{*doc, m};
    CHECK(positions() == unshown);
    const auto nodes = [&] {
      std::vector<Process::NodeItem*> res;
      for(auto item : e.view->scene()->items())
        if(auto n = dynamic_cast<Process::NodeItem*>(item))
          res.push_back(n);
      return res;
    };
    const auto apart = [&] {
      const auto all = nodes();
      for(auto a : all)
        for(auto b : all)
          if(a != b && a->sceneBoundingRect().intersects(b->sceneBoundingRect()))
            return false;
      return true;
    };
    REQUIRE(nodes().size() == 3);
    double width = 0.;
    for(auto n : nodes())
      width = std::max(width, n->contentRect().width());
    REQUIRE(width > 320.);
    CHECK(apart());
    insertEffect(nodal, wide->concreteKey(), {}, dc);
    const auto inserted = positions();
    spin();
    CHECK(positions() == inserted);
    REQUIRE(nodes().size() == 4);
    CHECK(apart());
    int cables = 0;
    for(auto item : e.view->scene()->items())
      if(auto c = dynamic_cast<Dataflow::CableItem*>(item))
      {
        cables++;
        CHECK(c->source());
        CHECK(c->target());
      }
    // The notes through both, the value that each gives, and the mix
    CHECK(cables == 6);
    doc->commandStack().undo();
    spin();
    CHECK(positions() == unshown);
    doc->commandStack().redo();
    spin();
    CHECK(apart());

    // Where the user puts it, it stays, also when it is shown again.
    auto& p = effect_in(m, m.lanes()[0]);
    const auto on_top = nodal.portsNode(true)->position() + QPointF{10., 5.};
    p.setPosition(on_top);
    spin();
    Editor{*doc, make(*doc)};
    Editor again{*doc, m};
    CHECK(p.position() == on_top);
  });
}

TEST_CASE("Effect sequencer editor: a preset is an effect with its settings", "[effects][ui][gui][preset]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    Editor e{*doc, m};
    const auto fx = UuidKey<Process::ProcessModel>::fromString(
        QStringLiteral("13e1f4b0-1c2c-40e6-93ad-dfc91aac5335"));
    const std::string half = "out := x * 0.5;";

    addLane(m, -1, fx, {}, doc->context());
    auto& made = effect_in(m, m.lanes()[0]);
    CHECK(m.laneName(m.lanes()[0]) == made.prettyShortName());
    score::test::control_named(made, "Expression").setValue(half);
    auto preset = made.savePreset();
    preset.name = "Half";
    stack.undo();
    spin();
    REQUIRE(m.lanes().empty());

    const auto drop = [&](QPointF pos) {
      QMimeData mime;
      mime.setData(score::mime::processpreset(), preset.toJson());
      QGraphicsSceneDragDropEvent ev{QEvent::GraphicsSceneDrop};
      ev.setPos(pos);
      ev.setScenePos(e.view->mapToScene(pos));
      ev.setMimeData(&mime);
      ev.setPossibleActions(Qt::CopyAction);
      ev.setProposedAction(Qt::CopyAction);
      ev.setDropAction(Qt::CopyAction);
      const auto before = stack.currentIndex();
      e.view->scene()->sendEvent(e.view, &ev);
      spin();
      CHECK(stack.currentIndex() == before + 1);
    };
    drop(e.at(Part::NewLane));
    REQUIRE(m.lanes().size() == 1);
    auto& effect = effect_in(m, m.lanes()[0]);
    CHECK(effect.concreteKey() == fx);
    CHECK(score::test::control_named(effect, "Expression").value() == ossia::value{half});
    CHECK(m.laneName(m.lanes()[0]) == "Half");
    const auto ports = lanePorts(effect);
    CHECK(ports.in[audio]->cables().size() == 1);
    CHECK(ports.out[audio]->cables().size() == 1);

    // On a lane, in place of its effect
    const auto before = m.nodes.size();
    drop(e.at(Part::Name, 0));
    CHECK(m.lanes().size() == 1);
    CHECK(m.nodes.size() == before);
    CHECK(safe_cast<Nodal::Model*>(m.graph(m.lanes()[0]))->nodes.size() == 3);

    effect_in(m, m.lanes()[0]).metadata().setName("Softer");
    CHECK(m.laneName(m.lanes()[0]) == "Softer");
    stack.undo();
    stack.undo();
    CHECK(m.lanes().empty());
  });
}

namespace
{
QMimeData* processDrag(const UuidKey<Process::ProcessModel>& key, QMimeData& mime)
{
  Process::ProcessData data;
  data.key = key;
  Mime<Process::ProcessData>::Serializer{mime}.serialize(data);
  return &mime;
}

//! 16 bits, stereo, a constant.
QByteArray wav(int frames, int16_t value)
{
  QByteArray res;
  QDataStream s{&res, QIODevice::WriteOnly};
  s.setByteOrder(QDataStream::LittleEndian);
  const quint32 bytes = frames * 4;
  s.writeRawData("RIFF", 4);
  s << quint32(36 + bytes);
  s.writeRawData("WAVEfmt ", 8);
  s << quint32(16) << quint16(1) << quint16(2) << quint32(44100) << quint32(44100 * 4)
    << quint16(4) << quint16(16);
  s.writeRawData("data", 4);
  s << bytes;
  for(int i = 0; i < 2 * frames; i++)
    s << value;
  return res;
}
}

TEST_CASE("Effect sequencer editor: what is dropped replaces a lane, or adds one", "[effects][ui][gui][drop]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    addLane(m, -1, expression_fx, {}, dc);
    addLane(m, -1, expression_fx, {}, dc);
    auto lanes = m.lanes();
    lanes[0].mix = 0.25f;
    lanes[0].cut = CutMode::Output;
    lanes[0].name = "Mine";
    CommandDispatcher<>{dc.commandStack}.submit(new EditLanes{m, lanes});
    setPattern(m, dc, pattern(m, {"1-1-", "-1-1"}));
    Editor e{*doc, m};
    const auto before = stack.currentIndex();
    const auto old = &effect_in(m, m.lanes()[0]);
    const auto id = [&](int i) { return m.lanes()[i].id; };
    const int32_t a = id(0), b = id(1);
    QMimeData mime;
    processDrag(expression_fx, mime);

    SECTION("On a lane")
    {
      REQUIRE(e.drop(*e.view, e.at(Part::Step, 0, 2), mime));
      CHECK(stack.currentIndex() == before + 1);
      REQUIRE(m.lanes().size() == 2);
      CHECK(id(0) == a);
      CHECK(m.lanes()[0].mix == 0.25f);
      CHECK(m.lanes()[0].cut == CutMode::Output);
      CHECK(m.lanes()[0].name.isEmpty());
      CHECK(e.row(0) == "1-1-");
      CHECK(m.nodes.size() == 2);
      CHECK(&effect_in(m, m.lanes()[0]) != old);
      CHECK(e.view->selectedLane() == a);
      stack.undo();
      CHECK(m.lanes() == lanes);
      CHECK(m.nodes.size() == 2);
      stack.redo();
      CHECK(m.lanes()[0].name.isEmpty());
    }
    SECTION("Between two")
    {
      const auto r = e.view->rect({Part::Name, 1});
      REQUIRE(e.drop(*e.view, {r.center().x(), r.y() + 1.}, mime));
      REQUIRE(m.lanes().size() == 3);
      CHECK(id(0) == a);
      CHECK(id(2) == b);
      CHECK(e.view->selectedLane() == id(1));
    }
    SECTION("Under them")
    {
      REQUIRE(e.drop(*e.view, e.at(Part::NewLane), mime));
      REQUIRE(m.lanes().size() == 3);
      CHECK(id(1) == b);
      CHECK(stack.currentIndex() == before + 1);
    }
    SECTION("On its node")
    {
      const auto factory = ctx.interfaces<Process::LayerFactoryList>().get(
          static_cast<Model&>(m).concreteKey());
      REQUIRE(factory);
      CHECK(factory->dropOnNode(m, mime, dc));
      CHECK(m.lanes().size() == 3);
      QMimeData preset;
      preset.setData(score::mime::processpreset(), m.savePreset().toJson());
      CHECK_FALSE(factory->dropOnNode(m, preset, dc));
    }
    SECTION("Sounds")
    {
      QTemporaryDir dir;
      QList<QUrl> urls;
      for(auto name : {"one.wav", "two.wav"})
      {
        QFile f{dir.filePath(name)};
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.write(wav(4410, 16384));
        urls.push_back(QUrl::fromLocalFile(f.fileName()));
      }
      QMimeData files;
      files.setUrls(urls);
      REQUIRE(e.drop(*e.view, e.at(Part::Name, 0), files));
      CHECK(stack.currentIndex() == before + 1);
      REQUIRE(m.lanes().size() == 3);
      CHECK(id(0) == a);
      CHECK(id(2) == b);
      CHECK(m.laneName(m.lanes()[0]).contains("one"));
      CHECK(m.laneName(m.lanes()[1]).contains("two"));
      auto& sound = effect_in(m, m.lanes()[0]);
      CHECK(sound.loops());
      CHECK(std::abs(sound.loopDuration().msec() - 100.) < 1.);
      CHECK(lanePorts(sound).out[audio]->cables().size() == 1);
      spin(300);

      auto all = m.lanes();
      all[0].mix = 1.f;
      all[0].cut = CutMode::Both;
      CommandDispatcher<>{dc.commandStack}.submit(new EditLanes{m, all});
      setPattern(m, dc, pattern(m, {"-1--", "----", "----"}));
      player<ossia::audio_inlet, ossia::audio_outlet> p{*doc, m};
      std::vector<double> heard;
      p.sink->f = [&](ossia::audio_inlet& i, auto&, const auto&) {
        for(int k = 0; k < p.buffer; k++)
          heard.push_back(i->channels() ? i->channel(0)[k] : 0.);
      };
      p.run(3 * step);
      CHECK(heard.at(p.at(0.5 * step)) == 0.);
      CHECK(heard.at(p.at(1.5 * step)) == Catch::Approx(0.5).margin(0.01));
      CHECK(heard.at(p.at(2.5 * step)) == 0.);
    }
    SECTION("Movies with their sound")
    {
      QTemporaryDir dir;
      const auto one = score::test::movieWithSound(dir.path(), "one.mov");
      const auto two = score::test::movieWithSound(dir.path(), "two.mov");
      if(one.isEmpty() || two.isEmpty())
        SKIP("no ffmpeg");
      QMimeData files;
      files.setUrls({QUrl::fromLocalFile(one), QUrl::fromLocalFile(two)});
      REQUIRE(e.drop(*e.view, e.at(Part::Name, 0), files));
      CHECK(stack.currentIndex() == before + 1);
      const auto check = [&] {
        REQUIRE(m.lanes().size() == 3);
        CHECK(id(0) == a);
        CHECK(id(2) == b);
        for(int i : {0, 1})
        {
          const auto s = laneSignals(*m.graph(m.lanes()[i]));
          CHECK(s.hasOut(Process::PortType::Audio));
          CHECK(s.hasOut(Process::PortType::Texture));
        }
      };
      check();
      stack.undo();
      CHECK(m.lanes() == lanes);
      stack.redo();
      check();
    }
    SECTION("A process of the document")
    {
      auto& itv = score::test::base_interval(*doc);
      auto moved = score::test::add_process(
          *doc, "13e1f4b0-1c2c-40e6-93ad-dfc91aac5335", {});
      REQUIRE(moved);
      score::test::control_named(*moved, "Expression").setValue(std::string{"moved"});
      const auto index = stack.currentIndex();
      const auto drag = [](const Process::ProcessModel& p) {
        JSONReader r;
        r.stream.StartObject();
        Process::copyProcess(r, p);
        r.obj["Path"] = score::IDocument::path(p);
        r.obj["Duration"] = p.duration().msec();
        r.stream.EndObject();
        return r.toByteArray();
      };
      QMimeData layer;
      layer.setData(score::mime::layerdata(), drag(*moved));
      const auto count = itv.processes.size();
      REQUIRE(e.drop(*e.view, e.at(Part::Name, 1), layer));
      spin();
      CHECK(stack.currentIndex() == index + 1);
      CHECK(itv.processes.size() == count - 1);
      REQUIRE(m.lanes().size() == 2);
      auto& fx = effect_in(m, m.lanes()[1]);
      CHECK(
          score::test::control_named(fx, "Expression").value()
          == ossia::value{std::string{"moved"}});
      CHECK(lanePorts(fx).in[audio]->cables().size() == 1);
      CHECK(lanePorts(fx).out[audio]->cables().size() == 1);

      // From a lane to a new one: what it leaves is still a way
      QMimeData inner;
      inner.setData(score::mime::layerdata(), drag(fx));
      REQUIRE(e.drop(*e.view, e.at(Part::NewLane), inner));
      spin();
      REQUIRE(m.lanes().size() == 3);
      auto& left = safe_cast<Nodal::Model&>(*m.graph(m.lanes()[1]));
      CHECK(left.nodes.size() == 2);
      CHECK(left.portsNode(true)->outlets()[0]->cables().size() == 1);
      auto& there = effect_in(m, m.lanes()[2]);
      CHECK(lanePorts(there).in[audio]->cables().size() == 1);
      CHECK(lanePorts(there).out[audio]->cables().size() == 1);
      stack.undo();
      stack.undo();
      spin();
      CHECK(stack.currentIndex() == index);
      CHECK(itv.processes.size() == count);
      CHECK(m.lanes().size() == 2);

      // The box it was alone in goes with it when it was dragged by its slot
      const auto lane = [&](const QMimeData& mime) {
        const bool res = e.drop(*e.view, e.at(Part::Name, 1), mime);
        spin();
        return res;
      };
      const auto key = moved->concreteKey();
      CHECK(score::test::box_stays(
          *doc, score::test::box_with_process(*doc, key, {}), false, lane));
      CHECK_FALSE(score::test::box_stays(
          *doc, score::test::box_with_process(*doc, key, {}, "Intro"), true, lane));

      // Not in itself
      QMimeData self;
      self.setData(score::mime::layerdata(), drag(m));
      CHECK_FALSE(e.drop(*e.view, e.at(Part::Name, 0), self));
    }
  });
}

TEST_CASE("Effect sequencer editor: an effect dropped on another takes its place", "[effects][ui][gui][drop]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    addLane(m, -1, expression_fx, {}, dc);
    auto& nodal = safe_cast<Nodal::Model&>(*m.graph(m.lanes()[0]));
    insertEffect(nodal, expression_fx, {}, dc);
    Editor e{*doc, m};
    auto& first = effect_in(m, m.lanes()[0]);
    const auto at = first.position();
    const auto next = lanePorts(first).out[audio]->cables()[0].find(dc).sink();
    auto preset = first.savePreset();
    const auto before = stack.currentIndex();

    QMimeData mime;
    SECTION("A process")
    {
      processDrag(expression_fx, mime);
    }
    SECTION("A preset")
    {
      mime.setData(score::mime::processpreset(), preset.toJson());
    }
    std::vector<const Process::ProcessModel*> old;
    for(auto& p : nodal.nodes)
      old.push_back(&p);
    auto node = e.node(first);
    REQUIRE(node);
    REQUIRE(e.drop(*node, static_cast<QGraphicsItem*>(node)->boundingRect().topLeft() + QPointF{3., 3.}, mime));

    CHECK(stack.currentIndex() == before + 1);
    REQUIRE(nodal.nodes.size() == 4);
    const Process::ProcessModel* made{};
    for(auto& p : nodal.nodes)
      if(!ossia::contains(old, &p))
        made = &p;
    REQUIRE(made);
    CHECK(made->position() == at);
    const auto ports = lanePorts(*made);
    REQUIRE(ports.in[audio]->cables().size() == 1);
    REQUIRE(ports.out[audio]->cables().size() == 1);
    CHECK(
        ports.in[audio]->cables()[0].find(dc).source().find(dc).parent()
        == nodal.portsNode(true));
    CHECK(ports.out[audio]->cables()[0].find(dc).sink() == next);
    CHECK(score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc).cables.size() == 4);
    stack.undo();
    spin();
    CHECK(nodal.nodes.size() == 4);
    CHECK(effect_in(m, m.lanes()[0]).position() == at);
  });
}

TEST_CASE("Effect sequencer editor: the + of a lane makes a port for a cable", "[effects][ui][gui][types]")
{
  using Process::PortType;
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    addLane(m, -1, expression_fx, {}, dc);
    addLane(m, -1, expression_fx, {}, dc);
    auto& g = safe_cast<Nodal::Model&>(*m.graph(m.lanes()[0]));
    // Not cabled: as it is added by a script
    auto add = new Scenario::Command::AddChildProcess{
        g, value_filter, {}, QPointF{200., 250.}};
    const auto id = add->processId();
    CommandDispatcher<>{dc.commandStack}.submit(add);
    auto& fx = g.nodes.at(id);
    Process::Outlet* out{};
    Process::Inlet* in{};
    for(auto o : fx.outlets())
      if(!out && o->type() == PortType::Message && !qobject_cast<Process::ControlOutlet*>(o))
        out = o;
    for(auto i : fx.inlets())
      if(!in && i->type() == PortType::Message && !qobject_cast<Process::ControlInlet*>(i))
        in = i;
    REQUIRE(out);
    REQUIRE(in);

    auto p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        *doc);
    p->setDisplayedProcess(&g);
    spin(300);
    auto& gv = p->view().view();
    // Large enough for the + not to be next to a port
    gv.window()->resize(1900, 1000);
    gv.window()->show();
    spin(300);
    const auto nodeOf = [&](const Process::ProcessModel* of) -> QGraphicsItem* {
      for(auto item : gv.scene()->items())
        if(auto n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == of)
          return n;
      return nullptr;
    };
    const auto plus = [&](bool inputs) -> Dataflow::CableDropItem* {
      auto node = nodeOf(g.portsNode(inputs));
      REQUIRE(node);
      for(auto item : gv.scene()->items())
        if(item->type() == Dataflow::CableDropItem::Type && node->isAncestorOf(item))
          return static_cast<Dataflow::CableDropItem*>(item);
      return nullptr;
    };
    // One row under the ports, on the column of their circles
    const auto checkPlus = [&](bool inputs) {
      const auto node = nodeOf(g.portsNode(inputs));
      std::vector<QPointF> circles;
      for(auto item : gv.scene()->items())
        if(item->type() == Dataflow::PortItem::Type && node->isAncestorOf(item))
          circles.push_back(
              node->mapFromScene(static_cast<Dataflow::PortItem*>(item)->sceneCenter()));
      std::ranges::sort(circles, {}, &QPointF::y);
      REQUIRE(circles.size() >= 2);
      const auto last = circles.back(), before = circles[circles.size() - 2];
      const auto at = node->mapFromScene(plus(inputs)->cableEnd());
      CAPTURE(inputs, last.x(), last.y(), before.y(), at.x(), at.y());
      CHECK(at.x() == Catch::Approx(last.x()));
      CHECK(at.y() - last.y() == Catch::Approx(last.y() - before.y()));
      CHECK(node->boundingRect().contains(at + QPointF{0., 7.}));
    };
    checkPlus(true);
    checkPlus(false);
    for(bool input : {true, false})
    {
      const auto& port = input ? *g.userPortList().inlets()[0]
                               : static_cast<const Process::Port&>(
                                     *g.userPortList().outlets()[0]);
      CommandDispatcher<>{dc.commandStack}.submit(
          g.userPorts()->makeRename(port, "A name that is wider than all the others"));
      spin(200);
      checkPlus(input);
      stack.undo();
      spin(200);
      checkPlus(input);
    }

    const auto drag = [&](const Process::Port& from, bool to_inputs) {
      auto to = plus(to_inputs);
      REQUIRE(to);
      CableMouse{*doc}.cable(from, to->cableEnd());
      spin(200);
    };

    const auto before = stack.currentIndex();
    drag(*out, false);
    CHECK(stack.currentIndex() == before + 1);
    CHECK(m.signals(0) == LaneSignals{1 << audio, (1 << audio) | (1 << message)});
    CHECK(m.hasOutlet(PortType::Message));
    CHECK(!m.hasInlet(PortType::Message));
    // At the inputs from the inlet
    drag(*in, true);
    CHECK(stack.currentIndex() == before + 2);
    CHECK(m.hasInlet(PortType::Message));
    // An outlet does not go there
    drag(*out, true);
    CHECK(stack.currentIndex() == before + 2);

    // The other lane has the port, dimmed
    CHECK(lanePorts(*m.graph(m.lanes()[1])).out[message]);
    const auto opacity = [&](const Process::Port& of) {
      spin(100);
      return p->context().dataflow.ports().at(&of)->effectiveOpacity();
    };
    const auto end = [&](PortType t) -> const Process::Port& {
      return *g.chainEnd(t, false);
    };
    CHECK(opacity(end(PortType::Message)) == 1.);
    stack.undo();
    stack.undo();
    spin(200);
    CHECK(!m.hasOutlet(PortType::Message));
    CHECK(!g.chainEnd(PortType::Message, false));
    addLanePorts(m, PortType::Message, dc);
    CHECK(opacity(end(PortType::Message)) < 1.);
    CHECK(opacity(end(PortType::Audio)) == 1.);
  });
}

//! The last one of the path in the title bar, by a click on it
static const Process::ProcessModel* endOfPath(score::Document& doc)
{
  auto bar = qobject_cast<Scenario::AddressBarWidget*>(
      doc.view()->centralViews().navigationWidget());
  REQUIRE(bar);
  QWidget* last{};
  for(auto w : bar->findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
    if((w->focusPolicy() & Qt::TabFocus) && !w->isHidden())
      last = w;
  REQUIRE(last);
  const Process::ProcessModel* res{};
  auto c = QObject::connect(
      bar, &Scenario::AddressBarWidget::processSelected, bar,
      [&](Process::ProcessModel* p) { res = p; });
  score::test::keyClick(*last, Qt::Key_Return);
  QObject::disconnect(c);
  return res;
}

TEST_CASE("Effect sequencer editor: a lane opens in the view of its sequencer", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(m, -1, expression_fx, {}, doc->context());
    for(int i = 0; i < 40; i++)
      addLane(m, -1, expression_fx, {}, doc->context());
    const auto graph = [&](int i) { return m.graph(m.lanes()[i]); };
    auto p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        *doc);
    const int commands = doc->commandStack().size();

    // As from its icon, a menu, the inspector or the list of the objects
    Process::showFullView(*graph(38));
    spin(300);
    CHECK(p->displayedProcess() == &m);
    CHECK(m.shownChild() == graph(38));
    const auto viewOf = [&] {
      View* res{};
      for(auto* item : p->view().scene().items())
        if(auto v = dynamic_cast<View*>(item))
          res = v;
      REQUIRE(res);
      return res;
    };
    const auto isSeen = [&](int lane) {
      const auto v = viewOf();
      const auto r = v->rect({Part::Name, lane});
      return !r.isEmpty() && v->hit(r.center()) == View::Hit{Part::Name, lane}
             && r.bottom() < v->gridBottom();
    };
    CHECK(viewOf()->selectedLane() == m.lanes()[38].id);
    // Where they do not all fit
    const auto shown = ossia::get_if<Scenario::CentralProcessDisplay>(&p->display());
    REQUIRE(shown);
    shown->presenter->setHeight(400.);
    CHECK(isSeen(38));
    CHECK(!isSeen(0));
    CHECK(endOfPath(*doc) == graph(38));
    CHECK(p->displayedProcess() == &m);
    CHECK(doc->context().selectionStack.currentSelection().contains(graph(38)));

    // Another one while the sequencer is shown, and by a click in it
    Process::showFullView(*graph(2));
    spin(100);
    CHECK(p->displayedProcess() == &m);
    CHECK(isSeen(2));
    CHECK(endOfPath(*doc) == graph(2));
    viewOf()->selectLane(m.lanes()[3].id);
    spin(100);
    CHECK(endOfPath(*doc) == graph(3));

    // Out of it in one step
    p->goUpALevel();
    spin(100);
    CHECK(!p->displayedProcess());
    CHECK(doc->commandStack().size() == commands);
  });
}

TEST_CASE(
    "Effect sequencer editor: Tab in a lane offers everything, but after its input or "
    "before its output",
    "[effects][ui][gui][picker]")
{
  const auto type = GENERATE(Process::PortType::Audio, Process::PortType::Midi);
  score::test::run_in_gui_app([=](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(
        m, -1, type == Process::PortType::Audio ? expression_fx : midi_scale, {},
        doc->context());
    auto p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        *doc);
    REQUIRE(p);
    auto graph = m.graph(m.lanes()[0]);
    REQUIRE(graph);
    p->setDisplayedProcess(graph);
    spin(200);
    auto& host = *graph->asHost();
    auto& sel = doc->context().selectionStack;

    const auto tab = [&] {
      QKeyEvent press{QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier};
      QApplication::sendEvent(&p->view().view(), &press);
      spin();
      auto picker = dynamic_cast<Library::ProcessPicker*>(QApplication::activePopupWidget());
      REQUIRE(picker);
      picker->setSearch("LFO");
      return picker;
    };
    const auto offered = [&] {
      auto picker = tab();
      const bool res = picker->processes().contains("LFO");
      picker->close();
      spin();
      return res;
    };
    const auto end = [&](const auto& ports) -> const Process::ProcessModel* {
      for(auto port : ports)
        if(port->type() == type)
          if(auto inner = host.innerPort(*port))
            return qobject_cast<const Process::ProcessModel*>(inner->parent());
      return nullptr;
    };
    const auto input = end(graph->inlets()), output = end(graph->outlets());
    REQUIRE(input);
    REQUIRE(output);

    sel.pushNewSelection({});
    CHECK(offered());
    sel.pushNewSelection({const_cast<Process::ProcessModel*>(input)});
    CHECK_FALSE(offered());
    sel.pushNewSelection({const_cast<Process::ProcessModel*>(output)});
    CHECK_FALSE(offered());

    // The effect, selected as it is when it was just added
    for(auto& child : host.childProcesses())
      if(&child != input && &child != output)
        sel.pushNewSelection({&const_cast<Process::ProcessModel&>(child)});
    CHECK(offered());

    // What a click in the emptiness selects
    sel.pushNewSelection({graph});
    CHECK(offered());

    const auto cables = [&] {
      return score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc).cables.size();
    };
    const auto before = cables();
    const auto count = host.childProcesses().size();
    const int commands = doc->commandStack().currentIndex();
    auto picker = tab();
    REQUIRE(picker->accept());
    spin(200);
    CHECK(host.childProcesses().size() == count + 1);
    // Its value goes out
    CHECK(cables() == before + 1);
    CHECK(m.signals(0).hasOut(Process::PortType::Message));
    CHECK(m.hasOutlet(Process::PortType::Message));
    CHECK(doc->commandStack().currentIndex() == commands + 1);
    doc->commandStack().undo();
    CHECK(host.childProcesses().size() == count);
    CHECK(cables() == before);
    CHECK(!m.hasOutlet(Process::PortType::Message));
  });
}

TEST_CASE("Effect sequencer editor: the level of the input", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(m, -1, expression_fx, {}, doc->context());
    Editor e{*doc, m};
    auto& stack = doc->commandStack();
    const auto bar = e.at(Part::Input);
    const int n = stack.currentIndex();
    const double travel = std::max(e.view->rect({Part::Input}).width(), 120.);
    e.drag({bar, bar - QPointF{9., 0.}, bar - QPointF{3. + 0.6 * travel, 0.}});
    CHECK(e.view->inputLevel() == Catch::Approx(0.4));
    CHECK(stack.currentIndex() == n + 1);

    // A click goes to 0, and back to what it was
    e.click(Part::Input);
    CHECK(e.view->inputLevel() == 0.);
    e.click(Part::Input);
    CHECK(e.view->inputLevel() == Catch::Approx(0.4));
    // A drag to 0 too
    e.drag({bar, bar - QPointF{40., 0.}, bar - QPointF{200., 0.}});
    CHECK(e.view->inputLevel() == 0.);
    e.click(Part::Input);
    CHECK(e.view->inputLevel() == Catch::Approx(0.4));
    CHECK(stack.currentIndex() == n + 5);
    // Back where it was: nothing to undo
    e.drag({bar, bar - QPointF{40., 0.}, bar});
    CHECK(stack.currentIndex() == n + 5);
    while(stack.currentIndex() > n)
      stack.undo();
    CHECK(e.view->inputLevel() == 1.);

    e.mouse(QEvent::GraphicsSceneMousePress, bar);
    e.mouse(QEvent::GraphicsSceneMouseMove, bar - QPointF{30., 0.});
    CHECK(e.view->inputLevel() < 1.);
    CHECK(e.presenter->deselectAll());
    CHECK(e.view->inputLevel() == 1.);
    e.mouse(QEvent::GraphicsSceneMouseRelease, bar - QPointF{30., 0.});
    CHECK(e.view->inputLevel() == 1.);
    CHECK(stack.currentIndex() == n);
    e.menu("Type a value...", bar);
    e.type("35 %");
    CHECK(e.view->inputLevel() == Catch::Approx(0.35));
    stack.undo();

    e.view->showValues(false);
    e.presenter->setWidth(200., 200.);
    CHECK(e.view->isCompact());
    CHECK(!e.view->has(Part::Values));
    CHECK(e.view->rect({Part::Input}).right() <= 200.);
    CHECK(e.view->hit(e.at(Part::Input)) == View::Hit{Part::Input});
    CHECK(e.edge(0, 0).x() == 84.);
    e.menu(e.submenu("Effects", "Parallel", e.at(Part::Name, 0)));
    CHECK(m.routing() == Routing::Parallel);
  });
}

TEST_CASE("Effect sequencer editor: the height of the steps", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    for(int i = 0; i < 2; i++)
      addLane(m, -1, expression_fx, {}, doc->context());
    setPattern(m, doc->context(), pattern(m, {"-12-1-1-", "1-------"}, 8));
    Editor e{*doc, m};
    const auto height
        = [&](int step) { return m.pattern().find(m.lanes()[0].id)->trigs[step].velocity; };
    const auto up = [&](int step, double by, Qt::KeyboardModifiers mods = {}) {
      const auto from = e.at(Part::Step, 0, step);
      e.drag({from, from - QPointF{0., by / 2.}, from - QPointF{0., by}}, mods);
    };
    int n = e.commands();
    up(1, -24.);
    CHECK(height(1) == Catch::Approx(0.6));
    CHECK(height(4) == 1.f);
    CHECK(e.row(0) == "-12-1-1-");
    CHECK(e.commands() == n + 1);
    // A tie is as high as its block
    up(2, 12.);
    CHECK(height(1) == Catch::Approx(0.8));
    up(1, -500.);
    CHECK(height(1) == 0.f);
    doc->commandStack().undo();

    // From its end too, where a drag sideways changes its length
    const auto end = e.view->rect({Part::Step, 0, 4});
    const QPointF from{end.right() - 2., end.center().y()};
    e.drag({from, from + QPointF{0., 12.}, from + QPointF{0., 30.}});
    CHECK(height(4) == Catch::Approx(0.5));
    CHECK(e.row(0) == "-12-1-1-");
    doc->commandStack().undo();

    // All of the lane, which keep their differences
    up(4, -30., Qt::AltModifier);
    CHECK(height(1) == Catch::Approx(0.3));
    CHECK(height(4) == Catch::Approx(0.5));
    CHECK(height(6) == Catch::Approx(0.5));
    // Those which are selected
    e.drag({e.at(Part::Step, 0, 4), e.at(Part::Step, 0, 6)}, Qt::ControlModifier);
    up(4, 12.);
    CHECK(height(1) == Catch::Approx(0.3));
    CHECK(height(4) == Catch::Approx(0.7));
    CHECK(height(6) == Catch::Approx(0.7));
    CHECK(e.view->selection());

    // Sideways, it erases as before
    n = e.commands();
    e.drag({e.at(Part::Step, 0, 4), e.at(Part::Step, 0, 5), e.at(Part::Step, 0, 6)});
    CHECK(e.row(0) == "-12-----");
    CHECK(e.commands() == n + 1);
    e.click(Part::Step, 0, 1);
    CHECK(e.row(0) == "--1-----");
  });
}

TEST_CASE("Effect sequencer editor: what the inspector sets", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(m, -1, expression_fx, {}, doc->context());
    addLane(m, -1, value_filter, {}, doc->context());
    Editor e{*doc, m};
    const auto a = m.lanes()[0].id, b = m.lanes()[1].id;
    LaneWidget w{m, m.lanes()[0].graph, doc->context(), nullptr};
    LaneWidget other{m, m.lanes()[1].graph, doc->context(), nullptr};
    w.show();
    other.show();
    const auto child = []<typename T>(QWidget& w, const char* name, T*) {
      auto res = w.findChild<T*>(QLatin1String(name));
      REQUIRE(res);
      return res;
    };
    auto mix = child(w, "Mix", (QDoubleSpinBox*)nullptr);
    auto cut = child(w, "Cut", (QComboBox*)nullptr);
    auto steps = child(w, "Length", (QSpinBox*)nullptr);
    auto plays = child(w, "Plays", (QComboBox*)nullptr);
    auto restarts = child(w, "Restarts", (QCheckBox*)nullptr);

    CHECK(mix->isVisible());
    CHECK(cut->count() == 3);
    CHECK(!child(other, "Mix", (QDoubleSpinBox*)nullptr)->isVisible());
    CHECK(child(other, "Cut", (QComboBox*)nullptr)->count() == 2);

    const int n = e.commands();
    mix->setValue(0.8);
    mix->setValue(0.6);
    mix->editingFinished();
    CHECK(m.lanes()[0].mix == Catch::Approx(0.6));
    CHECK(mix->text() == "60 %");
    cut->setCurrentIndex(cut->findData(int(CutMode::Input)));
    CHECK(m.lanes()[0].cut == CutMode::Input);
    CHECK(e.commands() == n + 2);
    steps->setValue(4);
    steps->setValue(5);
    // Of its lane, whichever is selected
    e.view->selectLane(b);
    CHECK(score::test::wait_until([&] {
      const auto l = m.pattern().find(a);
      return l && l->length == 5;
    }));
    CHECK((!m.pattern().find(b) || m.pattern().find(b)->length == 0));
    CHECK(e.commands() == n + 3);
    CHECK(e.view->has(Part::LaneLength, 0));
    plays->setCurrentIndex(int(Plays::DuringSteps));
    restarts->click();
    CHECK(m.lanes()[0].plays == Plays::DuringSteps);
    CHECK(m.lanes()[0].restarts);
    CHECK_FALSE(m.lanes()[1].restarts);
    CHECK(!cut->isVisible());
    for(int i = 0; i < 5; i++)
      doc->commandStack().undo();
    CHECK(mix->text() == "100 %");
    CHECK(steps->value() == 0);
    CHECK(cut->currentIndex() == 0);
    CHECK(plays->currentIndex() == 0);
    CHECK(!restarts->isChecked());
  });
}

TEST_CASE("Effect sequencer editor: a lane has its settings in its inspector", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, doc->context());
    const auto graph = m.graph(m.lanes()[0]);
    REQUIRE(graph);
    const auto& list = ctx.interfaces<Inspector::InspectorWidgetList>();
    const auto inspect = [&](const Process::ProcessModel& p) {
      QWidget parent;
      auto made = list.make(doc->context(), {&p}, &parent);
      REQUIRE(made.size() == 1);
      return made[0]->findChildren<QCheckBox*>(QStringLiteral("Restarts")).size();
    };
    CHECK(inspect(*graph) == 1);
    CHECK(inspect(m) == 0);

    InspectorWidget w{m, doc->context(), nullptr};
    auto routing = w.findChild<QComboBox*>(QStringLiteral("Routing"));
    REQUIRE(routing);
    routing->setCurrentIndex(1);
    CHECK(m.routing() == Routing::Parallel);
    doc->commandStack().undo();
    CHECK(routing->currentIndex() == 0);
  });
}

TEST_CASE("Effect sequencer editor: a new lane is offered what goes with the others", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    using enum Process::PortType;
    using Types = std::vector<Process::PortType>;
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    const auto suits = [&](Types in, Types out) {
      Process::Descriptor d;
      d.inlets = std::move(in);
      d.outlets = std::move(out);
      return suitsLane(m, d);
    };
    CHECK(suitsLane(m, {}) == 0);
    CHECK(suits({Audio}, {Audio}) == 1);
    CHECK(suits({Texture}, {Texture}) == 1);
    CHECK(suits({Midi}, {Audio}) == 0);

    addLane(m, -1, expression_fx, {}, doc->context());
    REQUIRE(m.hasInlet(Audio));
    CHECK(suits({Audio}, {Audio}) == 2);
    CHECK(suits({Texture, Audio}, {Texture, Audio}) == 2);
    CHECK(suits({Texture}, {Texture}) == 1);
    CHECK(suits({Midi}, {Audio}) == 0);
    doc->commandStack().undo();
    CHECK(suits({Audio}, {Audio}) == 1);
  });
}

TEST_CASE("Effect sequencer editor: a lane shown alone has its name and its ports", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    addLane(m, -1, expression_fx, {}, dc);
    auto& g = safe_cast<Nodal::Model&>(*m.graph(m.lanes()[0]));
    REQUIRE(!m.laneName(m.lanes()[0]).isEmpty());
    CHECK(Process::asHost(&m)->childName(g) == m.laneName(m.lanes()[0]));
    auto lanes = m.lanes();
    lanes[0].name = "Drums";
    CommandDispatcher<>{dc.commandStack}.submit(new EditLanes{m, lanes});
    CHECK(Process::asHost(&m)->childName(g) == "Drums");
    CHECK(static_cast<const Process::ProcessModel&>(g).prettyName() == "Drums");

    // Once each: those that the graph has by itself are of no use there
    Process::PortListWidget w{g, dc, nullptr};
    const auto count = [&](const QString& name) {
      return ossia::count_if(
          w.findChildren<QLabel*>(), [&](auto l) { return l->text() == name; });
    };
    CHECK(count("Audio In") == 1);
    CHECK(count("Audio Out") == 1);
    CHECK(count("Step intensity") == 1);
  });
}

static void stack_back(score::Document& doc, int n)
{
  while(n-- > 0)
    doc.commandStack().undo();
  spin();
}

TEST_CASE("Effect sequencer editor: the edit actions are for its steps", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& other = make(*doc);
    auto& m = make(*doc);
    for(int i = 0; i < 2; i++)
      addLane(m, -1, laneGraphKey(), {}, dc);
    setPattern(m, dc, pattern(m, {"12--1---", "1-------"}, 8));
    Editor e{*doc, m};
    auto p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        *doc);
    if(!score::test::showAndActivate(*p->view().view().window()))
      SKIP("the window cannot be activated here");
    const auto on = [&](int lane, int step) { return e.at(Part::Step, lane, step); };
    const auto act = [&]<typename A>(std::type_identity<A>) {
      p->view().view().setFocus();
      ctx.actions.action<A>().action()->trigger();
      spin();
    };
    const auto del = std::type_identity<Actions::RemoveElements>{};
    const auto alive = [&] {
      return p->displayedProcess() == &m && m.parent() == other.parent()
             && qobject_cast<Scenario::IntervalModel*>(m.parent())->processes.size() == 3;
    };
    REQUIRE(alive());

    // What was selected before is not what they act on
    dc.selectionStack.pushNewSelection({&other});
    spin();
    e.drag({on(0, 0), on(0, 1)}, Qt::ControlModifier);
    spin();
    act(std::type_identity<Actions::CopyContent>{});
    act(del);
    CHECK(alive());
    CHECK(e.row(0) == "----1---");
    CHECK(e.row(1) == "1-------");
    e.drag({on(1, 2)}, Qt::ControlModifier);
    act(std::type_identity<Actions::PasteElements>{});
    CHECK(e.row(1) == "1-12----");
    e.drag({on(1, 2), on(1, 3)}, Qt::ControlModifier);
    act(std::type_identity<Actions::CutContent>{});
    CHECK(e.row(1) == "1-------");
    act(std::type_identity<Actions::PasteElements>{});
    CHECK(e.row(1) == "1-12----");
    act(std::type_identity<Actions::SelectAll>{});
    CHECK(e.view->selectedSteps(0) == View::StepRange{0, 8});
    CHECK(e.view->selectedSteps(1) == View::StepRange{0, 8});
    act(std::type_identity<Actions::DeselectAll>{});
    CHECK(!e.view->selection());

    // Without steps, the lane that was clicked
    e.click(Part::Name, 1);
    act(std::type_identity<Actions::CutContent>{});
    CHECK(alive());
    CHECK(m.lanes().size() == 1);
    act(del);
    CHECK(alive());
    CHECK(m.lanes().size() == 1);
    act(std::type_identity<Actions::PasteElements>{});
    CHECK(m.lanes().size() == 2);
    stack_back(*doc, 2);
    REQUIRE(e.row(1) == "1-12----");
    int n = e.commands();

    // Not in the middle of a gesture, that Escape cancels
    e.drag({on(0, 4)}, Qt::ControlModifier);
    e.mouse(QEvent::GraphicsSceneMousePress, on(0, 0));
    e.mouse(QEvent::GraphicsSceneMouseMove, on(0, 2));
    CHECK(e.row(0) == "111-1---");
    act(del);
    act(std::type_identity<Actions::PasteElements>{});
    CHECK(e.row(0) == "111-1---");
    CHECK(e.commands() == n);
    CHECK(e.presenter->deselectAll());
    CHECK(e.row(0) == "----1---");
    e.mouse(QEvent::GraphicsSceneMouseMove, on(0, 3));
    e.mouse(QEvent::GraphicsSceneMouseRelease, on(0, 3));
    CHECK(e.row(0) == "----1---");
    CHECK(e.commands() == n);
    CHECK(alive());

    // A lane is moved, or not
    const auto lanes = m.lanes();
    e.mouse(QEvent::GraphicsSceneMousePress, e.at(Part::Name, 0));
    e.mouse(QEvent::GraphicsSceneMouseMove, e.at(Part::Name, 1) + QPointF{0., 20.});
    CHECK(e.presenter->deselectAll());
    e.mouse(QEvent::GraphicsSceneMouseRelease, e.at(Part::Name, 1) + QPointF{0., 20.});
    CHECK(m.lanes() == lanes);
    CHECK(e.commands() == n);

    // Something else was clicked since
    e.view->clearFocus();
    CHECK_FALSE(e.presenter->remove());
    CHECK_FALSE(e.presenter->copy());
    CHECK_FALSE(e.presenter->paste());
  });
}

TEST_CASE("Effect sequencer editor: names are typed in place", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    for(int i = 0; i < 2; i++)
      addLane(m, -1, laneGraphKey(), {}, doc->context());
    Editor e{*doc, m};
    if(!score::test::showAndActivate(*e.view->scene()->views().front()->window()))
      SKIP("the window cannot be activated here");
    e.click(Part::Name, 1);
    int n = e.commands();

    CHECK(e.key(Qt::Key_F2));
    e.type("Echo");
    CHECK(m.lanes()[1].name == "Echo");
    CHECK(e.commands() == n + 1);
    CHECK(e.key(Qt::Key_F2));
    e.type("Other", Qt::Key_Escape);
    CHECK(m.lanes()[1].name == "Echo");

    // The name it has without any is not given to it
    const auto shown = m.laneName(m.lanes()[0]);
    e.menu("Rename the effect", e.at(Part::Name, 0));
    e.type(shown);
    CHECK(m.lanes()[0].name.isEmpty());
    CHECK(e.commands() == n + 1);

    e.menu("Rename the pattern", e.at(Part::PatternTab, 0));
    e.type("Chorus");
    CHECK(m.patterns()[0].name == "Chorus");
    CHECK(e.commands() == n + 2);
  });
}

TEST_CASE("Effect sequencer editor: the keys of the clips are for its lanes", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    for(int i = 0; i < 3; i++)
      addLane(m, -1, laneGraphKey(), {}, doc->context());
    setPattern(m, doc->context(), pattern(m, {"1-1-1-1-", "11111111", "1-------"}, 8));
    {
      auto patterns = m.patterns();
      patterns[0].lane(m.lanes()[1].id).length = 4;
      CommandDispatcher<>{doc->context().commandStack}.submit(
          new EditPatterns{m, std::move(patterns)});
    }
    Editor e{*doc, m};
    if(!score::test::showAndActivate(*e.view->scene()->views().front()->window()))
      SKIP("the window cannot be activated here");
    e.click(Part::Name, 1);
    const auto id = m.lanes()[1].id;
    int n = e.commands();

    CHECK(e.key(Qt::Key_M));
    CHECK(m.lanes()[1].bypassed);
    CHECK(e.commands() == n + 1);
    CHECK(e.key(Qt::Key_M));
    CHECK_FALSE(m.lanes()[1].bypassed);
    CHECK_FALSE(e.key(Qt::Key_M, Qt::ControlModifier));
    CHECK_FALSE(e.key(Qt::Key_D));
    CHECK(e.commands() == n + 2);

    CHECK(e.key(Qt::Key_D, Qt::ControlModifier));
    CHECK(e.commands() == n + 3);
    REQUIRE(m.lanes().size() == 4);
    CHECK(e.view->selectedLane() == m.lanes()[2].id);
    CHECK(e.view->selectedLane() != id);
    doc->commandStack().undo();
    REQUIRE(m.lanes().size() == 3);
    spin();

    // From a lane to the next, and from a step to the next in it
    auto& stack = doc->commandStack();
    n = stack.currentIndex();
    e.click(Part::Name, 0);
    CHECK(e.key(Qt::Key_Up));
    CHECK(e.view->selectedIndex() == 0);
    CHECK(e.key(Qt::Key_Down));
    CHECK(e.view->selectedIndex() == 1);
    CHECK_FALSE(e.view->selection());
    CHECK(e.key(Qt::Key_Down));
    CHECK(e.key(Qt::Key_Down));
    CHECK(e.view->selectedIndex() == 2);
    CHECK(e.key(Qt::Key_Right));
    CHECK(e.view->selectedSteps(2) == View::StepRange{0, 1});
    CHECK(e.key(Qt::Key_Left));
    CHECK(e.view->selectedSteps(2) == View::StepRange{0, 1});
    CHECK(e.key(Qt::Key_Right));
    CHECK(e.view->selectedSteps(2) == View::StepRange{1, 1});
    CHECK(e.key(Qt::Key_Up));
    CHECK(e.key(Qt::Key_Up));
    CHECK(e.view->selectedIndex() == 0);
    CHECK(e.view->selectedSteps(0) == View::StepRange{1, 1});
    CHECK(e.view->selectedSteps(2) == View::StepRange{});
    CHECK(e.key(Qt::Key_Right));
    CHECK(stack.currentIndex() == n);
    CHECK(e.presenter->remove());
    CHECK(e.row(0) == "1---1-1-");
    CHECK(stack.currentIndex() == n + 1);
    CHECK_FALSE(e.key(Qt::Key_Up, Qt::AltModifier));
    e.presenter->deselectAll();
    CHECK(e.key(Qt::Key_Left));
    CHECK(e.view->selectedSteps(0) == View::StepRange{7, 1});

    const auto keyOf = [&](const char* action) {
      QMenu menu;
      e.fillMenu(menu, e.at(Part::Name, 0));
      for(auto act : menu.actions())
        if(act->text() == QLatin1String(action))
          return act->shortcut();
      FAIL("no such action: " << action);
      return QKeySequence{};
    };
    CHECK(keyOf("Rename the effect") == QKeySequence{Qt::Key_F2});
    CHECK(keyOf("Bypass") == QKeySequence{Qt::Key_M});
    CHECK(keyOf("Duplicate the effect") == QKeySequence{Qt::CTRL | Qt::Key_D});
    // What these two do is for the steps, when some are selected
    CHECK(keyOf("Clear the selected steps") == QKeySequence{QKeySequence::Delete});
    CHECK(keyOf("Remove the effect").isEmpty());
    e.presenter->deselectAll();
    CHECK(keyOf("Copy the effect") == QKeySequence{QKeySequence::Copy});
    CHECK(keyOf("Remove the effect") == QKeySequence{QKeySequence::Delete});
  });
}

TEST_CASE("A copied pattern goes to the lanes at the same places in another sequencer", "[effects][app]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& from = make(*doc);
    auto& other = make(*doc);
    for(auto m : {&from, &other})
      for(int i = 0; i < 2; i++)
        addLane(*m, -1, laneGraphKey(), {}, dc);
    setPattern(from, dc, pattern(from, {"1---", "--1-"}));
    moveLane(from, from.lanes()[1].id, 0, dc);
    const auto first = from.lanes()[0].id, second = from.lanes()[1].id;
    // The same ids, in another order
    REQUIRE(other.lanes()[0].id == second);
    REQUIRE(other.lanes()[1].id == first);

    JSONReader r;
    savePattern(r, from, from.pattern());
    const auto saved = readJson(r.toByteArray());
    const auto steps = [&](const Pattern& p, int32_t lane) {
      const auto l = p.find(lane);
      REQUIRE(l);
      return l->steps;
    };
    const auto there = loadPattern(saved, other);
    REQUIRE(there);
    CHECK(steps(*there, other.lanes()[0].id) == steps(from.pattern(), first));
    CHECK(steps(*there, other.lanes()[1].id) == steps(from.pattern(), second));

    // In the same one they stay with their effects
    moveLane(from, second, 0, dc);
    const auto here = loadPattern(saved, from);
    REQUIRE(here);
    CHECK(here->lanes == from.pattern().lanes);
  });
}

TEST_CASE("Effect sequencer editor: in a node the keys are for its steps", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& nodal = *qobject_cast<Nodal::Model*>(score::test::add_process(
        *doc,
        QString::fromUtf8(score::uuids::toByteArray(
            Metadata<ConcreteKey_k, Nodal::Model>::get().impl())),
        {}));
    CommandDispatcher<>{dc.commandStack}.submit(new Scenario::Command::AddChildProcess{
        nodal, Metadata<ConcreteKey_k, Model>::get(), {}, QPointF{10., 10.}});
    REQUIRE(score::test::added_in(nodal.nodes) == 1);
    auto& m = const_cast<Model&>(
        safe_cast<const Model&>(score::test::first_in(nodal.nodes)));
    addLane(m, -1, laneGraphKey(), {}, dc);
    setPattern(m, dc, pattern(m, {"11--"}));

    auto p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        *doc);
    p->setDisplayedProcess(&nodal);
    if(!score::test::showAndActivate(*p->view().view().window()))
      SKIP("the window cannot be activated here");
    spin(200);
    View* view{};
    for(auto* item : p->view().scene().items())
      if(auto v = dynamic_cast<View*>(item))
        view = v;
    REQUIRE(view);
    const auto send = [&](QEvent::Type t, int step, Qt::KeyboardModifiers mods = {}) {
      QGraphicsSceneMouseEvent ev{t};
      ev.setPos(view->rect({Part::Step, 0, step}).center());
      ev.setScenePos(view->mapToScene(ev.pos()));
      ev.setButton(Qt::LeftButton);
      ev.setButtons(Qt::LeftButton);
      ev.setModifiers(mods);
      view->scene()->sendEvent(view, &ev);
    };
    const auto steps = [&] { return m.pattern().find(m.lanes()[0].id)->steps; };
    using enum Process::StepState;

    send(QEvent::GraphicsSceneMousePress, 0, Qt::ControlModifier);
    send(QEvent::GraphicsSceneMouseRelease, 0, Qt::ControlModifier);
    REQUIRE(view->editor() == p->editedLayer());
    CHECK(view->editor()->remove());
    spin();
    REQUIRE(score::test::added_in(nodal.nodes) == 1);
    CHECK(steps() == std::vector{Off, On, Off, Off});

    send(QEvent::GraphicsSceneMousePress, 2);
    send(QEvent::GraphicsSceneMouseMove, 3);
    CHECK(steps() == std::vector{Off, On, On, On});
    p->deselectAll();
    CHECK(steps() == std::vector{Off, On, Off, Off});
    send(QEvent::GraphicsSceneMouseRelease, 3);
    CHECK(steps() == std::vector{Off, On, Off, Off});
  });
}

TEST_CASE("Effect sequencer editor: the lanes that do not fit scroll", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    for(int i = 0; i < 20; i++)
      addLane(m, -1, laneGraphKey(), {}, doc->context());
    // As in a small slot
    View view{m, nullptr};
    view.setWidth(800.);
    view.setHeight(120.);
    QGraphicsScene scene;
    scene.addItem(&view);
    const auto lanes = [&] {
      std::vector<int> res;
      for(int i = 0; i < 20; i++)
        if(view.hit(view.rect({Part::Name, i}).center()) == View::Hit{Part::Name, i})
          res.push_back(i);
      return res;
    };
    const auto wheel = [&](int delta, QPointF pos = {300., 50.}) {
      QGraphicsSceneWheelEvent ev{QEvent::GraphicsSceneWheel};
      ev.setPos(pos);
      ev.setScenePos(pos);
      ev.setOrientation(Qt::Vertical);
      ev.setDelta(delta);
      scene.sendEvent(&view, &ev);
      return ev.isAccepted();
    };
    auto shown = lanes();
    REQUIRE(!shown.empty());
    REQUIRE(shown.size() < 20);
    CHECK(shown.front() == 0);
    // The rest of the editor stays where it is
    CHECK(view.gridBottom() <= view.height());
    CHECK(view.hit(view.rect({Part::NewLane}).center()) == View::Hit{Part::NewLane});

    CHECK(wheel(-120));
    CHECK(lanes().front() == 1);
    CHECK(lanes().size() == shown.size());
    CHECK(view.hit(view.rect({Part::Step, 1, 0}).center()) == View::Hit{Part::Step, 1, 0});
    CHECK(wheel(-120 * 100));
    CHECK(lanes().back() == 19);
    score::test::check_exposed_parts(view);
    CHECK(wheel(120 * 100));
    CHECK(lanes() == shown);
    // By a touchpad
    for(int i = 0; i < 12; i++)
      wheel(-10);
    CHECK(lanes().front() == 1);

    view.selectLane(m.lanes()[12].id);
    CHECK(ossia::contains(lanes(), 12));
    // Once they all fit there is nothing to scroll
    view.setHeight(2000.);
    CHECK(lanes().size() == 20);
    CHECK_FALSE(wheel(-120));
    scene.removeItem(&view);
  });
}

TEST_CASE("Effect sequencer editor: only the steps that change are painted again", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    for(int i = 0; i < 2; i++)
      addLane(m, -1, laneGraphKey(), {}, dc);
    setPattern(m, dc, pattern(m, {"--------", "122-----"}, 8));
    View view{m, nullptr};
    view.setWidth(800.);
    view.setHeight(200.);
    QGraphicsScene scene;
    scene.addItem(&view);
    //! What is painted, in the coordinates of the scene
    struct Painted final : QGraphicsView
    {
      using QGraphicsView::QGraphicsView;
      QRectF seen;
      void paintEvent(QPaintEvent* ev) override
      {
        seen |= QRectF{ev->region().boundingRect()};
        QGraphicsView::paintEvent(ev);
      }
    } widget{&scene};
    widget.setFrameShape(QFrame::NoFrame);
    widget.setAlignment(Qt::AlignLeft | Qt::AlignTop);
    widget.setSceneRect(0., 0., 800., 200.);
    widget.resize(800, 200);
    widget.show();
    spin(200);
    auto& seen = widget.seen;
    REQUIRE(seen.width() >= 800.);
    const auto changed = [&](std::vector<Model::Playing::LaneState> lanes, int pattern = 0) {
      spin();
      seen = {};
      Model::Playing now;
      now.pattern = pattern;
      now.lanes.assign(lanes.begin(), lanes.end());
      m.setPlaying(now);
      spin();
      return seen;
    };
    const auto step = [&](int lane, int n) { return view.rect({Part::Step, lane, n}); };
    const auto near = [](const QRectF& r) { return r.adjusted(-3., -3., 3., 3.); };

    changed({{0, false}, {0, true}});
    auto r = changed({{1, false}, {0, true}});
    CHECK(r.contains(step(0, 0).center()));
    CHECK(r.contains(step(0, 1).center()));
    CHECK(near(step(0, 0) | step(0, 1)).contains(r));
    // The whole block is lit
    r = changed({{1, false}, {3, false}});
    CHECK(r.contains(step(1, 0).center()));
    CHECK(r.contains(step(1, 2).center()));
    CHECK(near(step(1, 0) | step(1, 3)).contains(r));
    // The same again, one turn later
    CHECK(changed({{9, false}, {11, false}}).isEmpty());
    // Nothing plays any more: the tabs and the steps
    CHECK(changed({}, -1).height() > 0.);
    scene.removeItem(&view);
  });
}

TEST_CASE("Effect sequencer editor: an effect that cannot be saved says so", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, doc->context());
    Editor e{*doc, m};

    QTemporaryDir dir;
    auto& lib = ctx.settings<Library::Settings::Model>();
    const auto before = lib.getRootPath();
    static QStringList said;
    said.clear();
    const auto save = [&] {
      static QtMessageHandler old;
      old = qInstallMessageHandler([](auto type, auto& where, const QString& text) {
        said << text;
        old(type, where, text);
      });
      e.menu("Save the effect in the library", e.at(Part::Name, 0));
      qInstallMessageHandler(old);
      return said.filter("The preset is not saved").size();
    };
    // A file where the folder goes
    QFile f{dir.filePath("packages")};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.close();
    lib.setRootPath(dir.path());
    CHECK(save() == 1);
    REQUIRE(f.remove());
    said.clear();
    CHECK(save() == 0);
    CHECK(QDir{lib.getUserPresetsPath()}.exists());
    lib.setRootPath(before);
  });
}

TEST_CASE("Effect sequencer editor: a click in small steps still erases", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, doc->context());
    for(int length : {128, 32, 16})
    {
      INFO(length);
      std::string row(length, '-');
      row[5] = row[6] = row[9] = '1';
      setPattern(m, doc->context(), pattern(m, {row}, length));
      Editor e{*doc, m};
      const int n = e.commands();
      e.click(Part::Step, 0, 5);
      row[5] = '-';
      CHECK(e.row(0) == row);
      // On its last pixel
      const auto r = e.view->rect({Part::Step, 0, 9});
      e.drag({QPointF{r.right() - 1., r.center().y()}});
      row[9] = '-';
      CHECK(e.row(0) == row);
      CHECK(e.commands() == n + 2);
    }
  });
}

TEST_CASE("Effect sequencer editor: copies of effects and patterns", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    const auto a = addLane(m, -1, laneGraphKey(), {}, dc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    auto p = pattern(m, {"12--1---", "--1-----"}, 8);
    p.name = "Verse";
    p.lanes[0].trigs[0].velocity = 0.25f;
    auto q = pattern(m, {"----11--"}, 8);
    CommandDispatcher<>{dc.commandStack}.submit(new EditPatterns{m, {p, q}, 0});
    Editor e{*doc, m};

    // With its steps, in all patterns
    const auto patterns = m.patterns();
    int n = e.commands();
    e.menu("Duplicate the effect", e.at(Part::Name, 0));
    spin();
    REQUIRE(m.lanes().size() == 3);
    CHECK(e.commands() == n + 1);
    const auto copy = m.lanes()[1].id;
    CHECK(copy != a);
    for(auto& pattern : m.patterns())
    {
      const auto from = pattern.find(a), to = pattern.find(copy);
      REQUIRE(from);
      REQUIRE(to);
      CHECK(to->steps == from->steps);
      CHECK(to->trigs == from->trigs);
    }
    stack.undo();
    CHECK(m.patterns() == patterns);
    CHECK(m.lanes().size() == 2);

    // The scenes find a pattern by its name: the copy has none
    e.menu("Duplicate the pattern", e.at(Part::PatternTab, 0));
    REQUIRE(m.patterns().size() == 3);
    CHECK(m.patterns()[0].name == "Verse");
    CHECK(m.patterns()[1].name.isEmpty());
    CHECK(m.patterns()[1].lanes == m.patterns()[0].lanes);
    stack.undo();

    // From the end of a block, the settings are those of the block
    CommandDispatcher<>{dc.commandStack}.submit(new SetCurrentPattern{m, 0});
    e.menu("Reset the settings of the step", e.at(Part::Step, 0, 1));
    CHECK(m.pattern().find(a)->trigs[0] == Process::StepTrig{});
  });
}

TEST_CASE("Effect sequencer editor: the history says what was done", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    setPattern(m, dc, pattern(m, {"--------"}, 8));
    Editor e{*doc, m};
    const auto last = [&] { return doc->commandStack().undoText().toStdString(); };
    e.click(Part::Step, 0, 2);
    CHECK(last() == "Draw steps");
    e.click(Part::Step, 0, 2);
    CHECK(last() == "Erase steps");
    e.click(Part::Bypass, 0);
    CHECK(last() == "Bypass an effect lane");
    auto patterns = m.patterns();
    patterns[0].name = "Verse";
    CommandDispatcher<>{dc.commandStack}.submit(new EditPatterns{m, patterns, 0});
    CHECK(last() == "Rename a pattern");
  });
}

TEST_CASE("Effect sequencer editor: a click on the pattern that is there asks for it", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    Editor e{*doc, m};
    std::vector<int> asked;
    QObject::connect(&m, &Model::patternAsked, &m, [&](int n) { asked.push_back(n); });
    const int n = e.commands();
    e.click(Part::PatternTab, 0);
    CHECK(asked == std::vector{0});
    CHECK(e.commands() == n);
  });
}

TEST_CASE("Effect sequencer editor: what is selected shows, lit or not", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    setPattern(m, dc, pattern(m, {"1-1-----"}, 8));
    Editor e{*doc, m};
    const auto middle = [&](int step) {
      const auto r = e.view->rect({Part::Step, 0, step});
      QImage res{1, 1, QImage::Format_ARGB32_Premultiplied};
      QPainter p{&res};
      e.view->scene()->render(
          &p, res.rect(), QRectF{e.view->mapToScene(r.center()), QSizeF{1., 1.}});
      return res.pixelColor(0, 0);
    };
    const auto lit = middle(0), dark = middle(1);
    e.drag({e.at(Part::Step, 0, 0), e.at(Part::Step, 0, 1)}, Qt::ControlModifier);
    e.view->update();
    CHECK(middle(0) != lit);
    CHECK(middle(1) != dark);
    CHECK(middle(2) == lit);
    CHECK(middle(3) == dark);
  });
}

TEST_CASE(
    "Effect sequencer editor: the names of the parameters of the steps are whole",
    "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, doc->context());
    Editor e{*doc, m};
    const QFontMetricsF font{score::Skin::instance().Medium7Pt};
    // In the order of the buttons
    const char* names[]{"Intensity", "Random", "Timing",  "Random", "Gate",
                        "Random",    "Chance", "Ratchet", "Pace"};
    for(int i = 0; i < std::ssize(names); i++)
    {
      const double room = e.view->rect({Part::Field, i}).width() - 4.;
      CAPTURE(names[i], room);
      CHECK(font.horizontalAdvance(QLatin1String(names[i])) <= room);
    }
  });
}

TEST_CASE("Effect sequencer editor: an effect is copied with its steps", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    const auto id = addLane(m, -1, laneGraphKey(), {}, dc);
    auto first = pattern(m, {"----1111--------", "--12----"}, 16);
    first.lanes[1].length = 7;
    first.lanes[1].division = 8;
    first.lanes[1].trigs[3].ratchet = 3;
    first.lanes[1].trigs[2].chance = 0.4f;
    auto second = pattern(m, {"--------", "1-1-1---"}, 8);
    CommandDispatcher<>{dc.commandStack}.submit(new EditPatterns{m, {first, second}, 0});
    const auto steps = [](const Model& m, int pattern, int32_t lane) {
      const auto l = m.patterns()[pattern].find(lane);
      REQUIRE(l);
      auto res = *l;
      res.lane = 0;
      return res;
    };
    const auto before = std::array{steps(m, 0, id), steps(m, 1, id)};
    Editor e{*doc, m};
    const QPointF name = e.at(Part::Name, 1);
    e.menu("Copy the effect", name);
    removeLane(m, id, dc);
    REQUIRE(m.lanes().size() == 1);
    const int n = doc->commandStack().size();
    e.menu("Paste the effect", e.at(Part::Name, 0));
    REQUIRE(m.lanes().size() == 2);
    CHECK(doc->commandStack().size() == n + 1);
    const auto pasted = m.lanes()[1].id;
    REQUIRE(m.patterns()[0].find(pasted));
    CHECK(steps(m, 0, pasted) == before[0]);
    CHECK(steps(m, 1, pasted) == before[1]);
    doc->commandStack().undo();
    CHECK(m.lanes().size() == 1);
    CHECK(!m.patterns()[0].find(pasted));
    doc->commandStack().redo();
    CHECK(steps(m, 0, pasted) == before[0]);

    // Where there are fewer patterns, and more
    auto& other = make(*doc);
    Editor o{*doc, other};
    o.menu("Paste the effect", {5., o.view->gridBottom() - 5.});
    REQUIRE(other.lanes().size() == 1);
    CHECK(steps(other, 0, other.lanes()[0].id) == before[0]);
    doc->commandStack().undo();
    CommandDispatcher<>{dc.commandStack}.submit(
        new EditPatterns{other, {first, second, second}, 0});
    o.menu("Paste the effect", {5., o.view->gridBottom() - 5.});
    REQUIRE(other.lanes().size() == 1);
    CHECK(steps(other, 1, other.lanes()[0].id) == before[1]);
  });
}

TEST_CASE("Effect sequencer editor: a lane that is cut goes back to its place", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    for(int i = 0; i < 3; i++)
      addLane(m, -1, laneGraphKey(), {}, dc);
    CommandDispatcher<>{dc.commandStack}.submit(
        new EditPatterns{m, {pattern(m, {"1---", "--1-", "1111"}, 4)}, 0});
    Editor e{*doc, m};
    const auto all = [&] {
      std::vector<decltype(m.pattern().lanes)::value_type> res;
      for(const auto& l : m.lanes())
      {
        const auto steps = m.pattern().find(l.id);
        REQUIRE(steps);
        res.push_back(*steps);
        res.back().lane = 0;
      }
      return res;
    };
    const auto before = all();
    const int at = GENERATE(0, 1, 2);
    CAPTURE(at);
    e.click(Part::Name, at);
    REQUIRE(e.presenter->cut());
    REQUIRE(m.lanes().size() == 2);
    REQUIRE(e.presenter->paste());
    CHECK(all() == before);
  });
}

TEST_CASE("Effect sequencer editor: a pattern is copied from its tab", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    const auto one = pattern(m, {"1---", "--1-"}, 4), two = pattern(m, {"-12-", "1111"}, 4);
    CommandDispatcher<>{dc.commandStack}.submit(new EditPatterns{m, {one, two}, 0});
    {
      auto list = m.patterns();
      list[0].name = "Intro";
      list[1].name = "Fill";
      CommandDispatcher<>{dc.commandStack}.submit(new EditPatterns{m, list, 0});
    }
    Editor e{*doc, m};
    const auto names = [](const Model& m) {
      QStringList res;
      for(auto& p : m.patterns())
        res.push_back(p.name);
      return res;
    };
    const auto lanes = m.lanes().size();
    const int n = e.commands();
    e.click(Part::PatternTab, 0);
    REQUIRE(e.presenter->copy());
    CHECK(e.commands() == n);
    REQUIRE(e.presenter->paste());
    CHECK(e.commands() == n + 1);
    CHECK(names(m) == QStringList{"Intro", "", "Fill"});
    CHECK(m.patterns()[1].lanes == m.patterns()[0].lanes);
    CHECK(m.patterns()[1].id != m.patterns()[0].id);
    CHECK(m.shownPattern() == 1);
    doc->commandStack().undo();

    // Moved: with its name
    e.click(Part::PatternTab, 0);
    REQUIRE(e.presenter->cut());
    CHECK(names(m) == QStringList{"Fill"});
    CHECK(m.lanes().size() == lanes);
    e.click(Part::PatternTab, 0);
    REQUIRE(e.presenter->paste());
    CHECK(names(m) == QStringList{"Fill", "Intro"});
    // The last one stays
    REQUIRE(e.presenter->cut());
    CHECK(names(m) == QStringList{"Fill"});
    REQUIRE(e.presenter->cut());
    CHECK(names(m) == QStringList{"Fill"});

    // A lane that is clicked is what is copied again
    e.click(Part::Name, 1);
    REQUIRE(e.presenter->copy());
    REQUIRE(e.presenter->paste());
    CHECK(m.lanes().size() == lanes + 1);
    CHECK(m.patterns().size() == 1);

    // In another one, the lanes are those at the same places
    e.click(Part::PatternTab, 0);
    REQUIRE(e.presenter->copy());
    auto& other = make(*doc);
    for(int i = 0; i < 5; i++)
      addLane(other, -1, laneGraphKey(), {}, dc);
    removeLane(other, other.lanes()[0].id, dc);
    removeLane(other, other.lanes()[0].id, dc);
    Editor o{*doc, other};
    o.click(Part::PatternTab, 0);
    REQUIRE(o.presenter->paste());
    REQUIRE(other.patterns().size() == 2);
    const auto to = other.patterns()[1].find(other.lanes()[1].id);
    const auto from = m.patterns()[0].find(m.lanes()[1].id);
    REQUIRE(to);
    REQUIRE(from);
    CHECK(to->trigs == from->trigs);
  });
}

TEST_CASE("Effect sequencer editor: another view shows the same lane", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    const auto a = addLane(m, -1, laneGraphKey(), {}, dc);
    const auto b = addLane(m, -1, laneGraphKey(), {}, dc);
    const int n = doc->commandStack().size();
    {
      View compact{m, nullptr};
      CHECK(compact.selectedLane() == a);
      compact.selectLane(b);
    }
    Editor e{*doc, m};
    CHECK(e.view->selectedLane() == b);
    e.view->selectLane(a);
    View compact{m, nullptr};
    CHECK(compact.selectedLane() == a);
    CHECK(doc->commandStack().size() == n);
    compact.selectLane(b);
    removeLane(m, b, dc);
    View other{m, nullptr};
    CHECK(other.selectedLane() == a);
  });
}

TEST_CASE("Effect sequencer editor: beats and bars follow the signature", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, doc->context());
    setPattern(m, doc->context(), pattern(m, {}, 16));
    auto& base = score::test::base_interval(*doc);
    Editor e{*doc, m};
    const auto same = [&](int a, int b) {
      const auto image = score::test::paint_part(
          *e.view, e.view->boundingRect().toAlignedRect());
      const auto color = [&](int step) {
        const auto p = e.at(Part::Step, 0, step).toPoint();
        return image.pixelColor(p);
      };
      return color(a) == color(b);
    };
    const auto set = [&](ossia::time_signature sig) {
      auto map = base.timeSignatureMap();
      map[TimeVal::zero()] = sig;
      base.setHasTimeSignature(true);
      base.setTimeSignatureMap(map);
      spin();
    };
    set({4, 4});
    CHECK(!same(0, 4));
    CHECK(!same(0, 12));
    // The fourth beat is the first one of the next bar
    set({3, 4});
    CHECK(!same(0, 4));
    CHECK(same(0, 12));
    set({6, 8});
    CHECK(!same(0, 2));
    CHECK(same(0, 12));
  });
}

TEST_CASE("Effect sequencer editor: the help follows a click", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(m, -1, expression_fx, {}, doc->context());
    Editor e{*doc, m};
    const auto over = [&](QPointF pos) {
      QGraphicsSceneHoverEvent ev{QEvent::GraphicsSceneHoverMove};
      ev.setPos(pos);
      e.view->scene()->sendEvent(e.view, &ev);
      return e.view->toolTip();
    };
    for(const auto& [part, lane] : {std::pair{Part::Bypass, 0}, {Part::Routing, -1}})
    {
      const auto pos = e.at(part, lane);
      const auto before = over(pos);
      e.click(part, lane);
      const auto after = e.view->toolTip();
      CHECK(after != before);
      CHECK(over(pos) == after);
      doc->commandStack().undo();
      CHECK(e.view->toolTip() == before);
    }
  });
}

TEST_CASE("Effect sequencer editor: the levels of a lane are typed", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    addLane(m, -1, expression_fx, {}, doc->context());
    Editor e{*doc, m};
    const auto type = [&](const char* menu, const char* text, int end = Qt::Key_Return) {
      e.menu(e.submenu(menu, "Type a value...", e.at(Part::Name, 0)));
      e.type(text, end);
    };
    const auto lane = [&]() -> const Lane& { return m.lanes()[0]; };
    const int n = stack.currentIndex();
    type("Volume: 0.0 dB", "-6");
    CHECK(ossia::detail::LinearGainToDecibels(lane().volume) == Catch::Approx(-6.));
    type("Volume: -6.0 dB", "-1,5 dB");
    CHECK(ossia::detail::LinearGainToDecibels(lane().volume) == Catch::Approx(-1.5));
    type("Volume: -1.5 dB", "loud");
    type("Volume: -1.5 dB", "-3", Qt::Key_Escape);
    CHECK(stack.currentIndex() == n + 2);
    type("Volume: -1.5 dB", "-inf");
    CHECK(lane().volume == 0.f);
    type("Pan: C", "R 30");
    CHECK(lane().pan == Catch::Approx(0.3));
    type("Pan: R 30", "L 400");
    CHECK(lane().pan == -1.f);
    type("Mix: 100 %", "42,5 %");
    CHECK(lane().mix == Catch::Approx(0.425));
    type("Mix: 43 %", "-20");
    CHECK(lane().mix == 0.f);
    e.menu(e.submenu("Mix: 0 %", "100 %", e.at(Part::Name, 0)));
    CHECK(lane().mix == 1.f);
    CHECK(stack.currentIndex() == n + 8);
  });
}

TEST_CASE(
    "Effect sequencer editor: a fast drag draws the steps it goes over",
    "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    for(int i = 0; i < 3; i++)
      addLane(m, -1, expression_fx, {}, doc->context());
    setPattern(m, doc->context(), pattern(m, {}, 8));
    Editor e{*doc, m};
    const auto rows = [&] { return e.row(0) + " " + e.row(1) + " " + e.row(2); };
    const auto step = [&](int lane, int i) { return e.at(Part::Step, lane, i); };

    int n = e.commands();
    e.drag({step(0, 1), step(0, 6)});
    CHECK(rows() == "-111111- -------- --------");
    CHECK(e.commands() == n + 1);
    e.drag({step(0, 5), step(0, 2)});
    CHECK(rows() == "-1----1- -------- --------");
    CHECK(e.commands() == n + 2);
    e.drag({step(0, 1), step(0, 6)}, Qt::ShiftModifier);
    CHECK(rows() == "-122222- -------- --------");
    CHECK(e.commands() == n + 3);
    for(int i = 0; i < 3; i++)
      doc->commandStack().undo();
    CHECK(rows() == "-------- -------- --------");

    // Across the lanes, as a slow one does
    std::vector<QPointF> slow;
    const QPointF from = step(0, 0), to = step(2, 7);
    for(int i = 0; i <= 2000; i++)
      slow.push_back(from + (to - from) * (i / 2000.));
    e.drag(slow);
    const auto expected = rows();
    CHECK(std::ranges::count(expected, '1') >= 8);
    doc->commandStack().undo();
    n = doc->commandStack().currentIndex();
    e.drag({from, to});
    CHECK(rows() == expected);
    CHECK(doc->commandStack().currentIndex() == n + 1);
  });
}

TEST_CASE(
    "Effect sequencer editor: a fast drag draws the values it goes over",
    "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, doc->context());
    setPattern(m, doc->context(), pattern(m, {"11111111"}, 8));
    Editor e{*doc, m};
    e.view->selectLane(m.lanes()[0].id);
    REQUIRE(e.view->valuesShown());
    auto& stack = doc->commandStack();
    const auto values = [&] {
      std::vector<float> res;
      for(const auto& t : m.pattern().find(m.lanes()[0].id)->trigs)
        res.push_back(t.velocity);
      res.resize(8, 1.f);
      return res;
    };
    const auto check = [&](int from, int to) {
      const auto a = e.view->rect({Part::Bar, -1, from}), b = e.view->rect({Part::Bar, -1, to});
      const QPointF start{a.center().x(), a.bottom() - 2.}, end{b.center().x(), b.y() + 4.};
      const auto before = values();
      const int n = stack.currentIndex();
      e.drag({start, end});
      const auto drawn = values();
      CHECK(stack.currentIndex() == n + 1);
      const float low = 2. / a.height(), high = 1. - 4. / b.height();
      for(int i = 0; i < 8; i++)
      {
        const float t = float(i - from) / (to - from);
        const float expected = t >= 0.f && t <= 1.f ? low + t * (high - low) : before[i];
        CHECK(std::abs(drawn[i] - expected) < 0.01);
      }
      stack.undo();
      CHECK(values() == before);
    };
    check(1, 6);
    check(6, 1);
  });
}

TEST_CASE(
    "Effect sequencer editor: the bar looks as that of the pattern sequencer",
    "[effects][scenes][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, doc->context());
    Editor e{*doc, m};
    const CommandDispatcher<> disp{doc->context().commandStack};
    auto list = m.patterns();
    list.resize(2, list[0]);
    list[1].name = "Fills";
    disp.submit(new EditPatterns{m, list, 0});

    // Its number, then its name
    CHECK(
        e.view->rect({Part::PatternTab, 1}).width()
        == Scenario::scene_launch_width + Process::NumberedLabel{1, "Fills"}.width + 5.);

    for(int i = 0; i < 12; i++)
      disp.submit(new Scenario::Command::AddScene{
          score::test::base_interval(*doc), QStringLiteral("Part %1").arg(i)});
    REQUIRE(e.view->valuesShown());
    spin();
    QImage img{int(e.view->width()), 40, QImage::Format_ARGB32_Premultiplied};
    img.fill(Qt::black);
    {
      QPainter p{&img};
      e.view->paint(&p, nullptr, nullptr);
    }
    const auto on = Process::GridStyle::instance().on.rgb();
    {
      const auto r = e.view->rect({Part::Values});
      CHECK(img.pixelColor(int(r.x()) + 3, int(r.y()) + 3).rgb() == on);
    }
  });
}

TEST_CASE("Effect sequencer editor: the patterns are over their settings and the lanes", "[effects][scenes][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    Editor e{*doc, m};
    auto& stack = doc->commandStack();
    const CommandDispatcher<> disp{dc.commandStack};
    auto list = m.patterns();
    list.resize(3, list[0]);
    disp.submit(new EditPatterns{m, list, 0});

    // From the very left, over the headers of the lanes too
    const auto tab = [&](int i) { return e.view->rect({Part::PatternTab, i}); };
    CHECK(e.view->rect({Part::Length}).x() == 0.);
    CHECK(tab(0).x() == 0.);
    CHECK(tab(0).y() == 1.);
    CHECK(tab(2).bottom() < e.view->rect({Part::Length}).y());
    CHECK(
        e.view->rect({Part::Length}).bottom() < e.view->rect({Part::Step, 0, 0}).y());
    CHECK(e.view->rect({Part::NewPattern}).x() > tab(2).right());
    const auto first = e.view->rect({Part::Bypass, 0});
    const double height = e.view->minimumGridHeight();
    CHECK(!e.entries(e.at(Part::PatternTab, 0)).contains("Follow the scenes"));

    // The scenes add nothing to it: a list of several stays one until it is asked
    auto& itv = score::test::base_interval(*doc);
    for(auto name : {"Verse", "Chorus", "Outro"})
      disp.submit(new Scenario::Command::AddScene{itv, QString{name}});
    CHECK(e.view->rect({Part::Bypass, 0}) == first);
    CHECK(e.view->minimumGridHeight() == height);
    const auto on = [&] { return Scenario::followsScenes(*m.patternSelect); };
    const auto texts = [&] {
      std::vector<std::string> res;
      for(const auto& t : e.view->patternTabs())
        res.push_back(t.text.toStdString());
      return res;
    };
    using strings = std::vector<std::string>;
    CHECK(!on());
    CHECK(texts() == strings{"0", "1", "2"});
    e.menu("Follow the scenes", e.at(Part::PatternTab, 0));
    CHECK(on());
    CHECK(texts() == strings{"0 - Verse", "1 - Chorus", "2 - Outro"});
    CHECK(e.view->rect({Part::Bypass, 0}) == first);

    const auto played = [&] { return Scenario::scenePatterns(*m.patternSelect); };
    CHECK(played() == std::vector{0, 1, 2});

    // The same pattern for two of them
    const int before = stack.currentIndex();
    e.menu(e.submenu("Same as", "1 - Chorus", e.at(Part::PatternTab, 0)));
    CHECK(played() == std::vector{0, 0, 1});
    CHECK(m.patterns().size() == 2);
    CHECK(stack.currentIndex() == before + 1);
    CHECK(texts() == strings{"0 - Verse", "= 1 - Chorus", "2 - Outro"});
    CHECK(
        e.view->patternTabs()[1].toolTip == "1 - Chorus: same pattern as 0 - Verse");
    stack.undo();
    CHECK(played() == std::vector{0, 1, 2});
    stack.redo();
    CHECK(played() == std::vector{0, 0, 1});
    e.menu("Make separate", e.at(Part::PatternTab, 1));
    CHECK(played() == std::vector{0, 2, 1});
    CHECK(!e.entries(e.at(Part::PatternTab, 1)).contains("Make separate"));

    // It goes on with it once the patterns are moved
    list = m.patterns();
    std::swap(list[1], list[2]);
    disp.submit(new EditPatterns{m, list, 0});
    CHECK(played() == std::vector{0, 1, 2});
    stack.undo();

    // A list of its own, in the order of the scenes, and back
    e.menu("Follow the scenes", e.at(Part::PatternTab, 0));
    CHECK(!on());
    CHECK(m.patterns().size() == 3);
    CHECK(played() == std::vector{0, 1, 2});
    e.menu("Follow the scenes", e.at(Part::PatternTab, 0));
    CHECK(on());
    CHECK(played() == std::vector{0, 1, 2});

    // "+": a scene after the one shown
    e.click(Part::PatternTab, 1);
    CHECK(m.shownPattern() == 1);
    CHECK(m.currentPattern() == 0);
    const int added = stack.currentIndex();
    e.click(Part::NewPattern);
    CHECK(stack.currentIndex() == added + 1);
    CHECK(itv.scenes()->scenes.size() == 4);
    CHECK(itv.scenes()->scenes[2].name == "Scene D");
    CHECK(itv.scenes()->scenes[3].name == "Outro");
    CHECK(m.patterns().size() == 4);
    CHECK(m.shownPattern() == played()[2]);
    // The one shown before comes back with an undo, and the new one with a redo
    stack.undo();
    CHECK(m.patterns().size() == 3);
    CHECK(m.shownPattern() == 1);
    stack.redo();
    CHECK(m.shownPattern() == played()[2]);
    stack.undo();
    CHECK(m.shownPattern() == 1);

    // One too many stays at the end
    list = m.patterns();
    list.push_back(list[0]);
    list.back().id = Id<Process::StepPattern>{};
    disp.submit(new EditPatterns{m, list, 0});
    CHECK(texts() == strings{"0 - Verse", "1 - Chorus", "2 - Outro", "(3)"});
    CHECK(e.view->patternTabs()[3].dim);
    e.menu("Remove the pattern", e.at(Part::PatternTab, 3));
    CHECK(m.patterns().size() == 3);

    // Narrow: the patterns are still all there
    e.presenter->setWidth(200., 200.);
    CHECK(e.view->isCompact());
    CHECK(tab(2).right() <= 200.);
    e.click(Part::PatternTab, 1);
    CHECK(m.shownPattern() == 1);
  });
}

TEST_CASE("Effect sequencer: its node shows how far it has played", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    Process::DataflowManager dfm;
    FocusDispatcher focus;
    const Process::Context pctx{doc->context(), dfm, focus};
    QGraphicsScene scene;
    auto root = new QGraphicsRectItem{QRectF{0., 0., 1000., 1000.}};
    scene.addItem(root);
    auto node = new Process::NodeItem{m, pctx, TimeVal::fromMsecs(1000.), root};
    spin();

    const auto played
        = Process::Style::instance().IntervalPlayFill().main.brush.color().rgb();
    for(double y : {50., 50.3, 50.5, 50.7})
    {
      CAPTURE(y);
      node->setPos(50., y);
      const auto columns = [&] {
        QImage img{1000, 100, QImage::Format_ARGB32_Premultiplied};
        img.fill(Qt::black);
        QPainter p{&img};
        scene.render(&p, img.rect(), img.rect());
        int n = 0;
        for(int x = 0; x < img.width(); x++)
          n += ossia::any_of(std::views::iota(40, 60), [&](int row) {
            return img.pixel(x, row) == played;
          });
        return n;
      };
      node->setPlayPercentage(0.f, TimeVal::fromMsecs(1000.));
      const int none = columns();
      node->setPlayPercentage(0.5f, TimeVal::fromMsecs(1000.));
      CHECK(columns() - none > (node->width() - 24.) / 2. - 3.);
    }
  });
}

TEST_CASE(
    "Effect sequencer editor: the pattern of the scene that waits for Play is marked",
    "[effects][scenes][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, doc->context());
    Editor e{*doc, m};
    const CommandDispatcher<> disp{doc->context().commandStack};
    auto list = m.patterns();
    list.resize(2, list[0]);
    disp.submit(new EditPatterns{m, list, 0});
    auto& itv = score::test::base_interval(*doc);
    for(auto name : {"Verse", "Chorus"})
      disp.submit(new Scenario::Command::AddScene{itv, QString{name}});
    Scenario::toggleFollowsScenes(*m.patternSelect, doc->context());
    spin();

    const auto tab = [&](int i) {
      QImage img{int(e.view->width()), 40, QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::black);
      QPainter p{&img};
      e.view->paint(&p, nullptr, nullptr);
      p.end();
      return img.copy(e.view->rect({Part::PatternTab, i}).toRect());
    };
    const auto first = tab(0), second = tab(1);
    itv.setSceneStatus({.pending = itv.scenes()->scenes[1].id});
    spin();
    CHECK(tab(0) == first);
    CHECK(tab(1) != second);
    itv.setSceneStatus({});
    spin();
    CHECK(tab(1) == second);

    // Keep the scene assignments, but give each pattern a step so neither tab is dimmed.
    REQUIRE(m.patterns().size() == 2);
    auto verse = pattern(m, {"1---"});
    auto chorus = pattern(m, {"-1--"});
    verse.id = m.patterns()[0].id;
    chorus.id = m.patterns()[1].id;
    disp.submit(new EditPatterns{m, {verse, chorus}, 0});
    spin();
    QGraphicsSceneHoverEvent away{QEvent::GraphicsSceneHoverMove};
    away.setPos(e.at(Part::Step, 0, 0));
    e.view->scene()->sendEvent(e.view, &away);
    for(const double width : {double(e.view->width()), 248., 247., 200.})
    {
      CAPTURE(width);
      e.presenter->setWidth(width, width);
      REQUIRE(e.view->isCompact() == (width < 248.));
      score::test::check_scene_tabs(
          m, itv, doc->commandStack(), tab, [&](int i) { e.click(Part::PatternTab, i); });
    }
  });
}

TEST_CASE("Effect sequencer: a tab launches its scene, or its pattern", "[effects][scenes][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, doc->context());
    Editor e{*doc, m};
    auto& stack = doc->commandStack();
    const CommandDispatcher<> disp{doc->context().commandStack};
    auto list = m.patterns();
    list.resize(2, list[0]);
    disp.submit(new EditPatterns{m, list, 0});
    std::vector<int> asked;
    QObject receiver;
    QObject::connect(
        &m, &Model::patternAsked, &receiver, [&](int n) { asked.push_back(n); });
    const auto look = [&](int i) { return e.view->patternTabs()[i].look; };
    using enum Scenario::SceneLook;

    // A list of its own
    for(int i : {0, 1})
    {
      const View::Hit h{Part::PatternLaunch, i};
      CHECK(e.view->hit(e.view->rect(h).center()) == h);
      CHECK(e.view->rect({Part::PatternTab, i}).contains(e.view->rect(h)));
    }
    // The name only shows it, the sign plays it
    auto& exec
        = ctx.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>().execution();
    auto& around = score::test::base_interval(*doc);
    const auto plays = [&](int n) {
      for(int i = 0; i < 100 && m.playing().pattern != n; i++)
        spin(20);
      return m.playing().pattern == n && around.executing();
    };
    e.click(Part::PatternTab, 0);
    spin(200);
    CHECK(!around.executing());
    e.click(Part::PatternLaunch, 1);
    CHECK(m.currentPattern() == 1);
    CHECK(plays(1));
    exec.stopDocument();
    spin(200);
    REQUIRE(!around.executing());
    asked.clear();
    // The one that is current already
    e.click(Part::PatternLaunch, 1);
    CHECK(asked == std::vector{1});
    CHECK(plays(1));
    exec.stopDocument();
    spin(200);
    REQUIRE(!around.executing());
    m.setPlaying({.pattern = 0, .pending = 1});
    CHECK(look(0) == Playing);
    CHECK(look(1) == Waiting);
    m.setPlaying({});
    CHECK(look(0) == None);
    CHECK(look(1) == None);

    // The scenes: their names only show the patterns
    auto& itv = score::test::base_interval(*doc);
    for(auto name : {"Verse", "Chorus"})
      disp.submit(new Scenario::Command::AddScene{itv, QString{name}});
    Scenario::toggleFollowsScenes(*m.patternSelect, doc->context());
    spin();
    const auto& scenes = itv.scenes()->scenes;
    const int commands = stack.size();
    asked.clear();
    e.click(Part::PatternTab, 0);
    CHECK(m.shownPattern() == Scenario::scenePatterns(*m.patternSelect)[0]);
    CHECK(!itv.sceneStatus().pending);

    itv.setSceneStatus({.current = scenes[0].id, .running = true});
    CHECK(look(0) == Playing);
    CHECK(look(1) == None);
    std::vector<int> launched;
    QObject::connect(
        &itv, &Scenario::IntervalModel::sceneRequested, &receiver,
        [&](const Process::SceneRequest& r) { launched.push_back(ossia::convert<int>(r.scene)); });
    e.click(Part::PatternLaunch, 1);
    CHECK(launched == std::vector{1});
    itv.setSceneStatus(
        {.current = scenes[0].id, .pending = scenes[1].id, .running = true});
    CHECK(look(0) == Playing);
    CHECK(look(1) == Waiting);
    itv.setSceneStatus({});
    CHECK(look(1) == None);
    CHECK(asked.empty());
    CHECK(stack.size() == commands);
  });
}

TEST_CASE("Effect sequencer: a lane from the picker has the name chosen there", "[effectsequencer][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    using Key = UuidKey<Process::ProcessModel>;
    const auto& factories = ctx.interfaces<Process::ProcessFactoryList>();
    for(const auto& key :
        {Key{"846a5de5-47f9-46c5-a898-013cb20951d0"}, expression_fx,
         // The image, compute, vertex and geometry shaders
         Key{"74ca45ff-92c9-44a0-8f1a-754dea05ee1b"},
         Key{"a5bbffe0-93d2-4e70-995c-cf46c2c43520"},
         Key{"ea13ed06-d21c-4c84-8d0f-83ce0027b81c"},
         Key{"27d3cc85-a4b0-4924-8fde-71c337b40f59"}})
    {
      const auto factory = factories.get(key);
      if(!factory)
        continue;
      CAPTURE(factory->prettyName().toStdString());
      Library::PickedProcess p;
      p.key = key;
      p.name = "Ping pong";
      REQUIRE(addLane(m, -1, p, dc) != 0);
      p.name = factory->prettyName();
      REQUIRE(addLane(m, -1, p, dc) != 0);
      REQUIRE(m.lanes().size() == 2);
      const auto graph = m.graph(m.lanes()[1]);
      REQUIRE(graph);
      CHECK(!graph->metadata().touchedName());
      for(const auto& child : graph->asHost()->childProcesses())
        CHECK((!child.metadata().touchedName() || graph->asHost()->ownsChild(child)));
      CHECK(m.laneName(m.lanes()[0]) == "Ping pong");
      CHECK(m.laneName(m.lanes()[1]) != "Ping pong");
      doc->commandStack().undo();
      doc->commandStack().undo();
      CHECK(m.lanes().empty());
      doc->commandStack().redo();
      REQUIRE(m.lanes().size() == 1);
      CHECK(m.laneName(m.lanes()[0]) == "Ping pong");
      doc->commandStack().undo();
    }
  });
}

TEST_CASE(
    "Effect sequencer: Tab after a process of any type offers one, cabled",
    "[effectsequencer][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& interval = score::test::base_interval(*doc);
    auto presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter);
    const auto key = Metadata<ConcreteKey_k, Model>::get();
    const auto descriptor
        = ctx.interfaces<Process::ProcessFactoryList>().get(key)->descriptor({});
    CHECK(!descriptor.inlets);
    CHECK(!descriptor.outlets);

    const auto added
        = score::test::add_process(*doc, "13e1f4b0-1c2c-40e6-93ad-dfc91aac5335", {});
    REQUIRE(added);
    auto& source = *added;
    const auto out = Scenario::firstOutletOfType(source, Process::PortType::Audio);
    REQUIRE(out);
    const auto before = interval.processes.size();
    Scenario::createProcessAfterPort(
        *presenter, Process::ProcessData{key, {}, {}}, {}, {}, source, *out);
    REQUIRE(interval.processes.size() == before + 1);
    Model* made{};
    for(auto& p : interval.processes)
      if(auto m = qobject_cast<Model*>(&p))
        made = m;
    REQUIRE(made);
    REQUIRE(out->cables().size() == 1);
    CHECK(made->inlet(Process::PortType::Audio)->cables().size() == 1);
    CHECK(made->hasInlet(Process::PortType::Audio));
    // What came out of the source comes out of the sequencer
    CHECK(made->hasOutlet(Process::PortType::Audio));
    CHECK(static_cast<const Process::AudioOutlet*>(out)->propagate() == false);
    CHECK(
        static_cast<Process::AudioOutlet*>(made->outlet(Process::PortType::Audio))
            ->propagate());
    CHECK(!made->hasOutlet(Process::PortType::Midi));

    doc->commandStack().undo();
    CHECK(out->cables().empty());
    CHECK(static_cast<const Process::AudioOutlet*>(out)->propagate());
    CHECK(interval.processes.size() == before);
    doc->commandStack().redo();
    CHECK(out->cables().size() == 1);
  });
}

TEST_CASE(
    "Effect sequencer editor: nothing is written where there is no lane",
    "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    Editor e{*doc, m};
    QImage img{
        int(e.view->width()), int(e.view->height()),
        QImage::Format_ARGB32_Premultiplied};
    img.fill(Qt::black);
    {
      QPainter p{&img};
      e.view->paint(&p, nullptr, nullptr);
    }
    const int top = int(e.view->gridBottom()) + 2;
    REQUIRE(top + 40 < img.height());
    bool written = false;
    for(int y = top; y < img.height(); y++)
      for(int x = 0; x < img.width(); x++)
        written |= img.pixel(x, y) != img.pixel(0, top);
    CHECK(!written);
  });
}

TEST_CASE(
    "Effect sequencer editor: the ports of a lane are in its header when it has two "
    "lines",
    "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(m, -1, expression_fx, {}, doc->context());
    REQUIRE(m.signals(0).hears != 0);
    Editor e{*doc, m};
    const auto circles = [&] {
      return score::test::port_pixels(
          *e.view, e.view->rect({Part::Name, 0}), Process::PortType::Audio);
    };
    e.presenter->setHeight(600.);
    e.view->setBottom(0.);
    REQUIRE(e.view->rect({Part::Step, 0, 0}).height() >= 32.);
    CHECK(circles() > 0);
    e.view->setBottom(600. - e.view->minimumGridHeight() + 16.);
    REQUIRE(e.view->rect({Part::Step, 0, 0}).height() < 30.);
    CHECK(circles() == 0);
  });
}

TEST_CASE(
    "Effect sequencer editor: another edit ends a drag, and is kept",
    "[effects][ui][gui][gesture]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    setPattern(m, dc, pattern(m, {"1-------", "1-------"}, 8));
    Editor e{*doc, m};
    e.view->selectLane(m.lanes()[0].id);
    const auto before = m.patterns();
    const int index = stack.currentIndex();
    const auto otherEdit = [&] {
      auto p = m.pattern();
      p.lane(m.lanes()[1].id).steps[5] = Process::StepState::On;
      setPattern(m, dc, std::move(p));
    };
    const auto on = [&](int step) { return e.at(Part::Step, 0, step); };
    const auto field = e.view->rect({Part::Bar, -1, 0});
    REQUIRE(!field.isEmpty());
    const auto bar = [&](double x, double y) {
      return QPointF{
          e.view->rect({Part::Step, 0, 0}).center().x() + x,
          field.top() + y * field.height()};
    };
    const std::pair<QPointF, QPointF> drags[]{
        {on(1), on(3)},
        {on(0), on(0) - QPointF{0., 12.}},
        {bar(0., 0.2), bar(0., 0.8)},
        {e.at(Part::LaneLength, 0), e.at(Part::LaneLength, 0) + QPointF{0., 20.}},
        {e.at(Part::Length), e.at(Part::Length) + QPointF{0., 20.}}};
    for(const auto& [from, to] : drags)
    {
      INFO(from.x() << " " << from.y());
      e.mouse(QEvent::GraphicsSceneMousePress, from);
      e.mouse(QEvent::GraphicsSceneMouseMove, (from + to) / 2.);
      REQUIRE(e.view->inGesture());
      otherEdit();
      const auto after = m.patterns();
      CHECK(!e.view->inGesture());
      e.mouse(QEvent::GraphicsSceneMouseMove, to);
      e.mouse(QEvent::GraphicsSceneMouseRelease, to);
      CHECK(m.patterns() == after);
      CHECK(e.row(1).substr(0, 6) == "1----1");
      while(stack.currentIndex() > index)
        stack.undo();
      CHECK(m.patterns() == before);
    }
  });
}

TEST_CASE(
    "Effect sequencer editor: a drag without its mouse or its view",
    "[effects][ui][gui][gesture]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, dc);
    setPattern(m, dc, pattern(m, {"1-------"}, 8));
    Editor e{*doc, m};
    const auto on = [&](int step) { return e.at(Part::Step, 0, step); };
    const int index = stack.currentIndex();

    e.mouse(QEvent::GraphicsSceneMousePress, on(1));
    e.mouse(QEvent::GraphicsSceneMouseMove, on(3));
    REQUIRE(e.row(0) == "1111----");
    QEvent ungrab{QEvent::UngrabMouse};
    e.view->scene()->sendEvent(e.view, &ungrab);
    CHECK(e.row(0) == "1-------");
    CHECK(stack.currentIndex() == index);

    e.mouse(QEvent::GraphicsSceneMousePress, on(1));
    e.mouse(QEvent::GraphicsSceneMouseMove, on(3));
    e.view->grabMouse();
    score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(*doc)
        ->setDisplayedInterval(&score::test::base_interval(*doc));
    spin(100);
    CHECK(stack.currentIndex() == index + 1);
    CHECK(e.row(0) == "1111----");
    stack.undo();
    CHECK(e.row(0) == "1-------");
  });
}

TEST_CASE("An effect sequencer added in a Nodal has room for its lanes", "[integration][effects][nodal]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto* doc = score::test::new_document(app);
    REQUIRE(doc);
    auto* graph = score::test::add_process(
        *doc,
        QString::fromUtf8(score::uuids::toByteArray(
            Metadata<ConcreteKey_k, Nodal::Model>::get().impl())),
        {});
    REQUIRE(graph);
    const auto add = [&](const UuidKey<Process::ProcessModel>& key) {
      CommandDispatcher<>{doc->context().commandStack}.submit(
          new Scenario::Command::AddChildProcess{*graph, key, {}, {}});
    };
    add(Metadata<ConcreteKey_k, EffectSequencer::Model>::get());
    auto& nodes = graph->asHost()->childProcesses();
    REQUIRE(score::test::added_in(nodes) == 1);
    CHECK(score::test::first_in(nodes).size() == QSizeF{500., 190.});
  });
}

TEST_CASE("Effect sequencer editor: an effect pasted in another project keeps its files", "[effects][gui][files]")
{
  using score::test::TwoProjects;
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    const TwoProjects projects;
    const auto key
        = UuidKey<Process::ProcessModel>::fromString(score::test::sound_process_uuid);
    if(!ctx.interfaces<Process::ProcessFactoryList>().get(key))
      SKIP("no sound process");
    auto& doc = *score::test::new_document(ctx);
    projects.move(doc, "a");
    auto& m = make(doc);
    addLane(m, -1, laneGraphKey(), {}, doc.context());
    auto& graph = m.nodes.at(m.lanes().back().graph);
    CommandDispatcher<>{doc.context().commandStack}.submit(
        new Scenario::Command::AddChildProcess{graph, key, TwoProjects::sound, {}});
    REQUIRE(TwoProjects::files(m) == QStringList{TwoProjects::sound});
    {
      Editor e{doc, m};
      e.click(Part::Name, int(m.lanes().size()) - 1);
      REQUIRE(e.presenter->copy());
    }

    auto& elsewhere = *score::test::new_document(ctx);
    projects.move(elsewhere, "b");
    auto& other = make(elsewhere);
    addLane(other, -1, laneGraphKey(), {}, elsewhere.context());
    Editor e{elsewhere, other};
    e.click(Part::Name, 0);
    REQUIRE(e.presenter->paste());
    CHECK(TwoProjects::files(other) == QStringList{projects.file("a")});
  });
}

TEST_CASE("Effect sequencer editor: a process is pasted in the graph that is shown", "[effects][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& m = make(*doc);
    addLane(m, -1, expression_fx, {}, dc);
    addLane(m, -1, expression_fx, {}, dc);
    Editor e{*doc, m};
    QMimeData mime;
    score::test::copy(mime, Selection{&effect_in(m, m.lanes()[0])}, dc);

    const auto nodes = [&](int lane) {
      return m.graph(m.lanes()[lane])->asHost()->childProcesses().size();
    };
    const auto first = nodes(0), second = nodes(1), all = m.nodes.size();
    e.click(Part::Name, 1);
    spin(100);
    // As after a click beside the nodes
    dc.selectionStack.pushNewSelection({&m});
    REQUIRE(score::test::paste(mime, dc));
    CHECK(m.nodes.size() == all);
    CHECK(nodes(0) == first);
    CHECK(nodes(1) == second + 1);
    doc->commandStack().undo();
    CHECK(nodes(1) == second);
  });
}

TEST_CASE("Effect sequencer editor: a click on the name of a lane selects its effect", "[effects][ui][gui][selection]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    for(int i : {0, 1})
      addLane(m, -1, laneGraphKey(), {}, doc->context());
    Editor e{*doc, m};
    const auto& stack = doc->context().selectionStack;
    for(int i : {1, 0})
    {
      e.click(Part::Name, i);
      const auto s = stack.currentSelection();
      REQUIRE(s.size() == 1);
      CHECK(s.contains(m.graph(m.lanes()[i])));
    }
    e.click(Part::Step, 0, 2);
    CHECK(stack.currentSelection().contains(&m));
  });
}

TEST_CASE("Effect sequencer: a lane and its effect have one name", "[effects][undo][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto& m = make(*doc);
    for(int i : {0, 1})
      addLane(m, -1, laneGraphKey(), {}, dc);
    const auto graph = [&](int i) { return m.graph(m.lanes()[i]); };
    const auto name = [&](int i) { return graph(i)->metadata().getName(); };
    const auto first = name(0);
    QString heard;
    QObject::connect(
        graph(1), &Process::ProcessModel::prettyNameChanged, graph(1),
        [&] { heard = Process::nameInHost(*graph(1)); });

    int steps = stack.currentIndex();
    auto lanes = m.lanes();
    lanes[0].name = "Echo";
    CommandDispatcher<>{dc.commandStack}.submit(new EditLanes{m, lanes});
    CHECK(stack.currentIndex() == steps + 1);
    CHECK(name(0) == "Echo");
    stack.undo();
    CHECK(name(0) == first);
    stack.redo();

    CommandDispatcher<>{dc.commandStack}.submit(
        new Scenario::Command::ChangeElementName<Process::ProcessModel>{
            *graph(1), "Drive"});
    CHECK(heard == "Drive");
    CHECK(stack.currentIndex() == steps + 2);
    CHECK(m.lanes()[1].name == "Drive");
    CHECK(m.laneName(m.lanes()[1]) == "Drive");
    stack.undo();
    CHECK(m.lanes()[1].name.isEmpty());
    stack.redo();
    for(const auto copy :
        {score::test::reload_via_bytes(ctx, *doc), score::test::reload_via_json(ctx, *doc)})
    {
      REQUIRE(copy);
      const auto all = copy->findChildren<Model*>();
      REQUIRE(all.size() == 1);
      const auto& n = *all.front();
      REQUIRE(n.lanes().size() == 2);
      CHECK(n.lanes()[0].name == "Echo");
      CHECK(n.graph(n.lanes()[0])->metadata().getName() == "Echo");
      CHECK(n.lanes()[1].name == "Drive");
      CHECK(n.graph(n.lanes()[1])->metadata().getName() == "Drive");
    }
  });
}
