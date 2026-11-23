// A process alone in the main view: LayerFactory::makeFullView, shown by
// ScenarioDocumentPresenter::setDisplayedProcess.

#include <Process/LayerPresenter.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/TimeValueSerialization.hpp>
#include <Effect/EffectLayer.hpp>

#include <Library/ProcessPicker.hpp>
#include <Library/Snippet.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/MoveBaseEvent.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateTimeSync_Event_State.hpp>
#include <Scenario/Commands/Scenario/Deletions/RemoveSelection.hpp>
#include <Scenario/Commands/State/AddStateProcess.hpp>
#include <Scenario/Document/BaseScenario/BaseScenario.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/Interval/FullView/FullViewIntervalPresenter.hpp>
#include <Scenario/Document/Interval/FullView/NodeCanvas.hpp>
#include <Process/Inspector/ProcessInspectorWidgetDelegateFactory.hpp>
#include <Inspector/InspectorWidgetList.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/IntervalView.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>
#include <Scenario/Document/Minimap/Minimap.hpp>
#include <Scenario/Document/ScenarioDocument/AddressBarWidget.hpp>
#include <Scenario/Document/ScenarioDocument/CentralNodalDisplay.hpp>
#include <Scenario/Document/ScenarioDocument/NodalOverview.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessFocusManager.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Dataflow/HostLayer.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/CableItem.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Library/Snippets.hpp>
#include <Library/ProcessWidget.hpp>
#include <Library/ProcessTreeView.hpp>
#include <Library/Panel/LibraryPanelDelegate.hpp>
#include <Library/ProcessEntry.hpp>
#include <Patternist/PatternEditor.hpp>
#include <Patternist/PatternView.hpp>
#include <Patternist/PatternModel.hpp>
#include <Patternist/Commands/PatternProperties.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/actions/ToolbarManager.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/graphics/TextItem.hpp>
#include <score/graphics/widgets/QGraphicsPixmapButton.hpp>
#include <score/graphics/widgets/QGraphicsPixmapToggle.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/model/ObjectEditor.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentView.hpp>
#include <core/view/CentralViewStack.hpp>

#include <QApplication>
#include <QContextMenuEvent>
#include <QDrag>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QToolBar>
#include <QToolButton>
#include <QTimer>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsView>
#include <QLineF>
#include <QMenu>
#include <QMimeData>
#include <QPushButton>
#include <QTabBar>
#include <QTemporaryDir>
#include <QScrollBar>
#include <QElapsedTimer>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/DropChooser.hpp>
#include <score_test/Events.hpp>
#include <score_test/Keyboard.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/Platform.hpp>
#include <score_test/Project.hpp>

#include <optional>

// What QTest::keyClick calls: the focused object may keep the key, else it is
// for the shortcuts. True when one of them took it.
Q_GUI_EXPORT bool qt_sendShortcutOverrideEvent(
    QObject* o, ulong timestamp, int k, Qt::KeyboardModifiers mods,
    const QString& text = QString(), bool autorep = false, ushort count = 1);

namespace
{
//! Deferred deletions, timers and layout passes: let them run.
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

UuidKey<Process::ProcessModel> keyNamed(score::Document& doc, const QString& name)
{
  for(auto& f : doc.context().app.interfaces<Process::ProcessFactoryList>())
    if(f.prettyName() == name)
      return f.concreteKey();
  FAIL("no process named " << name.toStdString());
  throw;
}

Process::ProcessModel& addProcess(score::Document& doc, const QString& name)
{
  auto& itv = score::test::base_interval(doc);
  const auto key = keyNamed(doc, name);
  auto* factory
      = doc.context().app.interfaces<Process::ProcessFactoryList>().get(key);
  CommandDispatcher<> disp{doc.context().commandStack};
  disp.submit<Scenario::Command::AddOnlyProcessToInterval>(
      itv, key, factory->customConstructionData(), QPointF{});
  Process::ProcessModel* res{};
  for(auto& p : itv.processes)
    if(p.concreteKey() == key)
      res = &p;
  REQUIRE(res != nullptr);
  return *res;
}

Scenario::ScenarioDocumentPresenter& presenterOf(score::Document& doc)
{
  auto p = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc);
  REQUIRE(p != nullptr);
  return *p;
}

int barItems(score::Document& doc)
{
  auto bar = qobject_cast<Scenario::AddressBarWidget*>(
      doc.view()->centralViews().navigationWidget());
  REQUIRE(bar != nullptr);
  // Less the one that stands for the entries that do not fit
  return bar->findChildren<QWidget*>().size() - 1;
}

//! Patternist::Editor has no Q_OBJECT: findChild cannot look for it.
Patternist::Editor* findEditor(QWidget* w)
{
  for(auto c : w->findChildren<QWidget*>())
    if(auto e = dynamic_cast<Patternist::Editor*>(c))
      return e;
  return nullptr;
}

Scenario::FullViewIntervalPresenter* fullView(Scenario::ScenarioDocumentPresenter& p)
{
  return dynamic_cast<Scenario::FullViewIntervalPresenter*>(p.displayedIntervalPresenter());
}

std::unique_ptr<QMimeData> copy(score::Document& doc, IdentifiedObjectAbstract& obj)
{
  auto& ctx = doc.context();
  ctx.selectionStack.pushNewSelection(Selection{&obj});
  JSONReader r;
  bool copied = false;
  for(auto& iface : ctx.app.interfaces<score::ObjectEditorList>())
    if((copied = iface.copy(r, ctx.selectionStack.currentSelection(), ctx)))
      break;
  REQUIRE(copied);
  auto mime = std::make_unique<QMimeData>();
  mime->setData("text/plain", QByteArray{r.buffer.GetString(), (int)r.buffer.GetSize()});
  return mime;
}

//! Ctrl+V with the pointer away from every view.
bool paste(score::Document& doc, const QMimeData& mime)
{
  auto& ctx = doc.context();
  auto fm = Process::ProcessFocusManager::get(ctx);
  QObject* focused = fm ? fm->focusedPresenter() : nullptr;
  for(auto& iface : ctx.app.interfaces<score::ObjectEditorList>())
    if(iface.paste(QPoint{-100000, -100000}, focused, mime, ctx))
      return true;
  return false;
}
}

TEST_CASE("A process with a time axis shows alone in the main view", "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& base = score::test::base_interval(*doc);
    auto& autom = addProcess(*doc, "Automation (float)");
    spin();
    base.setZoom(20.);
    base.setMidTime(TimeVal::fromMsecs(1234));
    base.duration.setGuiDuration(base.contentDuration() * 3.);
    const auto gui = base.duration.guiDuration();
    REQUIRE(gui != base.contentDuration());

    pres.setDisplayedProcess(&autom);
    spin(200);
    CHECK(pres.displayedProcess() == &autom);
    auto fv = fullView(pres);
    REQUIRE(fv);
    // Only it, as its full view, in the interval it plays in.
    CHECK(fv->solo() == &autom);
    REQUIRE(fv->getSlots().size() == 1);
    REQUIRE(fv->getSlots().front().getLayerSlot());
    CHECK(&fv->getSlots().front().getLayerSlot()->layers.front().model() == &autom);
    CHECK(&pres.displayedInterval() == &base);
    // Root, separator, the process.
    CHECK(barItems(*doc) == 3);
    // Its whole duration.
    CHECK(base.duration.guiDuration() == base.contentDuration());
    // Saved meanwhile, the interval keeps its own.
    {
      JSONReader r;
      r.stream.StartObject();
      r.read(base.duration);
      r.stream.EndObject();
      const auto saved = r.toString();
      INFO(saved.toStdString());
      CHECK(saved.contains(QStringLiteral("\"GuiDuration\":%1").arg(gui.impl)));
    }

    // Up: the interval and all its slots again.
    pres.goUpALevel();
    spin();
    CHECK(pres.displayedProcess() == nullptr);
    REQUIRE(fullView(pres));
    CHECK(fullView(pres)->solo() == nullptr);
    CHECK(fullView(pres)->getSlots().size() == base.fullView().size());
    CHECK(barItems(*doc) == 1);
    // What the interval had saved is back: the solo view kept its own.
    CHECK(base.zoom() == 20.);
    CHECK(base.midTime() == TimeVal::fromMsecs(1234));
    CHECK(base.duration.guiDuration() == gui);

    // A real double-click on the slot's header, through the scene: the header
    // goes away with the view it is in, after its handler.
    {
      QGraphicsItem* header{};
      for(auto item : pres.view().scene().items())
        if(item->type() == Scenario::SlotHeader::Type)
          header = item;
      REQUIRE(header);
      auto& gv = pres.view().view();
      const auto pt
          = gv.mapFromScene(header->sceneBoundingRect().center() + QPointF{40., 0.});
      auto& vp = *gv.viewport();
      using score::test::mouseEvent;
      mouseEvent(vp, QEvent::MouseButtonPress, pt, Qt::LeftButton, Qt::LeftButton, {});
      mouseEvent(vp, QEvent::MouseButtonRelease, pt, Qt::LeftButton, Qt::NoButton, {});
      mouseEvent(vp, QEvent::MouseButtonDblClick, pt, Qt::LeftButton, Qt::LeftButton, {});
      mouseEvent(vp, QEvent::MouseButtonRelease, pt, Qt::LeftButton, Qt::NoButton, {});
      spin(100);
      CHECK(pres.displayedProcess() == &autom);
      pres.goUpALevel();
      spin();
    }

    // A process removed while it is shown: back to its interval.
    pres.setDisplayedProcess(&autom);
    spin();
    REQUIRE(pres.displayedProcess() == &autom);
    doc->commandStack().undo();
    spin();
    CHECK(pres.displayedProcess() == nullptr);
    CHECK(&pres.displayedInterval() == &base);
  });
}

TEST_CASE(
    "A process shown alone stays alone when its interval gains and loses processes",
    "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& base = score::test::base_interval(*doc);
    CommandDispatcher<> disp{doc->context().commandStack};
    const auto only = base.processes.begin()->id();
    auto& autom = addProcess(*doc, "Automation (float)");
    REQUIRE(base.fullView().size() == 2);
    spin();

    pres.setDisplayedProcess(&autom);
    spin(200);
    const auto shown = [&]() -> Process::LayerPresenter* {
      auto fv = fullView(pres);
      if(!fv || fv->solo() != &autom || fv->getSlots().size() != 1)
        return nullptr;
      auto slot = fv->getSlots().front().getLayerSlot();
      if(!slot || slot->layers.size() != 1 || &slot->layers.front().model() != &autom)
        return nullptr;
      return slot->layers.front().mainPresenter();
    };
    const QPointer<Process::LayerPresenter> layer = shown();
    REQUIRE(layer);
    const auto same = [&] { return layer && shown() == layer; };

    // The one before it goes, comes back, goes again
    auto& stack = doc->commandStack();
    disp.submit<Scenario::Command::RemoveProcessFromInterval>(base, only);
    spin();
    CHECK(base.fullView().size() == 1);
    CHECK(same());
    stack.undo();
    spin();
    CHECK(base.fullView().size() == 2);
    CHECK(same());
    stack.redo();
    spin();

    // One is added after it
    addProcess(*doc, "Javascript");
    spin();
    CHECK(base.fullView().size() == 2);
    CHECK(same());
    stack.undo();
    spin();
    CHECK(same());

    pres.goUpALevel();
    spin();
    REQUIRE(fullView(pres));
    CHECK(fullView(pres)->solo() == nullptr);
    CHECK(fullView(pres)->getSlots().size() == base.fullView().size());
  });
}

TEST_CASE(
    "An interval lengthened behind a process shown alone is seen whole after",
    "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& base = score::test::base_interval(*doc);
    auto& autom = addProcess(*doc, "Automation (float)");
    spin();
    const auto gui = base.duration.guiDuration();
    pres.setDisplayedProcess(&autom);
    spin(200);

    const auto saved = [&] {
      JSONReader r;
      r.stream.StartObject();
      r.read(base.duration);
      r.stream.EndObject();
      const auto json = readJson(r.toByteArray());
      return TimeVal{json["GuiDuration"].GetInt64()};
    };
    CHECK(saved() == gui);

    auto& root = safe_cast<Scenario::BaseScenario&>(*base.parent());
    const TimeVal longer = gui * 4.;
    CommandDispatcher<>{doc->context().commandStack}
        .submit<Scenario::Command::MoveBaseEvent<Scenario::BaseScenario>>(
            root, root.endEvent().id(), longer, 0., ExpandMode::GrowShrink,
            LockMode::Free);
    spin();
    REQUIRE(base.duration.defaultDuration() == longer);
    CHECK(saved() >= longer);
    pres.goUpALevel();
    spin();
    CHECK(base.duration.guiDuration() >= longer);
    CHECK(base.duration.guiDuration() == saved());
  });
}

TEST_CASE(
    "A timeline shown alone in an interval in nodal mode is where it is in the others",
    "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& autom = addProcess(*doc, "Automation (float)");
    spin();
    std::vector<QPointF> at;
    for(bool nodal : {false, true})
    {
      pres.setNodalMode(nodal);
      spin(100);
      pres.setDisplayedProcess(&autom);
      spin(200);
      REQUIRE(fullView(pres));
      at.push_back(Scenario::view(fullView(pres))->pos());
      pres.goUpALevel();
      spin();
    }
    CHECK(at[0].y() == Scenario::FullViewTopMargin);
    CHECK(at[1] == at[0]);
  });
}

TEST_CASE("A scenario shown alone is not squeezed", "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& gv = pres.view().view();
    auto& autom = addProcess(*doc, "Automation (float)");
    auto& scenario = addProcess(*doc, "Scenario");
    spin();
    const double window = gv.viewport()->height();
    REQUIRE(window > 100.);

    const auto shown = [&](Process::ProcessModel& proc) {
      pres.setDisplayedProcess(&proc);
      spin(200);
      auto fv = fullView(pres);
      REQUIRE(fv);
      REQUIRE(fv->solo() == &proc);
      const auto slot = fv->getSlots().front().getLayerSlot();
      REQUIRE(slot);
      auto view = slot->layers.front().mainView();
      REQUIRE(view);
      return view->height();
    };

    const double tall = window + 700.;
    scenario.setSlotHeight(tall);
    autom.setSlotHeight(tall);
    CHECK(shown(scenario) == tall);
    // All of it can be reached
    CHECK(gv.sceneRect().height() > tall);
    CHECK(gv.verticalScrollBar()->maximum() > gv.verticalScrollBar()->minimum());

    // A curve is drawn in the room there is
    CHECK(shown(autom) < window);

    // A slot lower than the window: all the window, and nothing to scroll to
    scenario.setSlotHeight(80.);
    const double filled = shown(scenario);
    CHECK(filled > window / 2.);
    CHECK(filled < window);
  });
}

TEST_CASE("A scenario with both exclusive modes on can turn either off", "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    Scenario::ProcessModel* sc{};
    for(auto& p : score::test::base_interval(*doc).processes)
      if(auto s = qobject_cast<Scenario::ProcessModel*>(&p))
        sc = s;
    REQUIRE(sc);
    // As saved by builds that allowed both.
    sc->setExclusive(true);
    sc->setExclusiveGroups(true);

    QWidget w;
    QHBoxLayout layout{&w};
    for(auto& f : ctx.interfaces<Inspector::InspectorWidgetList>())
      if(auto pf = dynamic_cast<const Process::InspectorWidgetDelegateFactory*>(&f);
         pf && pf->matchesProcess(*sc))
        pf->addButtons(*sc, doc->context(), &layout, &w);
    const auto buttons = w.findChildren<QToolButton*>();
    REQUIRE(buttons.size() >= 2);
    for(auto b : buttons)
      if(b->isCheckable() && b->isChecked())
        CHECK(b->isEnabled());

    const auto groups = ossia::find_if(
        buttons, [](const auto* b) { return b->toolTip() == "Exclusive groups"; });
    REQUIRE(groups != buttons.end());
    CHECK((*groups)->statusTip().contains("Each interval then has an Exclusive group"));
  });
}

TEST_CASE("A state process shown alone leaves with its state", "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& base = score::test::base_interval(*doc);
    Scenario::ProcessModel* sc{};
    for(auto& p : base.processes)
      if(auto s = qobject_cast<Scenario::ProcessModel*>(&p))
        sc = s;
    REQUIRE(sc);
    CommandDispatcher<> disp{doc->context().commandStack};
    auto create = new Scenario::Command::CreateTimeSync_Event_State{
        *sc, TimeVal::fromMsecs(1000), 0.5};
    disp.submit(create);
    auto& state = sc->states.at(create->createdState());
    auto add = new Scenario::Command::AddStateProcessToState{
        state, keyNamed(*doc, "Automation (float)")};
    disp.submit(add);
    auto& proc = state.stateProcesses.at(add->processId());
    spin();

    pres.setDisplayedProcess(&proc);
    spin(200);
    REQUIRE(pres.displayedProcess() == &proc);

    // The state goes with its process: the view leaves before either does.
    disp.submit(new Scenario::Command::RemoveSelection{*sc, Selection{&state}});
    spin(200);
    CHECK(pres.displayedProcess() == nullptr);
    CHECK(&pres.displayedInterval() == &base);
  });
}

TEST_CASE(
    "The view selector has the views of an interval, or the type of a process shown alone",
    "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& base = score::test::base_interval(*doc);
    auto& nodal = addProcess(*doc, "Nodal");
    auto& autom = addProcess(*doc, "Automation (float)");
    spin(100);
    auto& views = doc->view()->centralViews();
    REQUIRE(views.mainViewMode() == 0);
    REQUIRE(base.viewMode() == Scenario::IntervalModel::ViewMode::Temporal);
    auto bar = qobject_cast<Scenario::AddressBarWidget*>(
        views.navigationWidget());
    REQUIRE(bar);

    for(auto proc : {&nodal, &autom})
    {
      pres.setDisplayedProcess(proc);
      spin(200);
      REQUIRE(pres.displayedProcess() == proc);
      // The way out is in sight
      CHECK(!bar->isHidden());
      const auto shown = [&] {
        auto tabs = views.findChild<QTabBar*>("CentralViewTabs");
        REQUIRE(tabs);
        QStringList names;
        for(int i = 0; i < tabs->count(); i++)
          names.push_back(tabs->tabText(i));
        return names;
      };
      CHECK(
          shown()
          == QStringList{ctx.interfaces<Process::ProcessFactoryList>()
                             .get(proc->concreteKey())
                             ->prettyName()});
      CHECK(views.mainViewMode() == 0);
      CHECK(base.viewMode() == Scenario::IntervalModel::ViewMode::Temporal);
      CHECK(!pres.isNodal());

      // There is nothing to choose
      views.mainViewModeRequested(0);
      spin(100);
      CHECK(pres.displayedProcess() == proc);

      // Back to the interval, in the mode asked for: the other one, or its own
      pres.setNodalMode(true);
      spin(100);
      CHECK(pres.displayedProcess() == nullptr);
      CHECK(shown() == QStringList{"Timeline", "Nodes"});
      CHECK(views.mainViewMode() == 1);
      CHECK(pres.isNodal());
      CHECK(ossia::get_if<Scenario::CentralNodalDisplay>(&pres.display()));
      pres.setNodalMode(false);
      spin(100);

      pres.setDisplayedProcess(proc);
      spin(100);
      REQUIRE(pres.displayedProcess() == proc);
      pres.setDisplayedInterval(&base);
      spin(100);
      CHECK(pres.displayedProcess() == nullptr);
      CHECK(shown() == QStringList{"Timeline", "Nodes"});
      CHECK(views.mainViewMode() == 0);
      CHECK(ossia::get_if<Scenario::CentralIntervalDisplay>(&pres.display()));
    }

    // A script asks for a mode of the interval: it gets the interval, in it.
    for(auto proc : {&nodal, &autom})
    {
      for(bool mode : {true, true, false, false})
      {
        pres.setDisplayedProcess(proc);
        spin(200);
        REQUIRE(pres.displayedProcess() == proc);
        pres.setNodalMode(mode);
        spin(100);
        CHECK(pres.displayedProcess() == nullptr);
        CHECK(pres.isNodal() == mode);
        CHECK(
            (base.viewMode() == Scenario::IntervalModel::ViewMode::Nodal) == mode);
        CHECK(bool(ossia::get_if<Scenario::CentralNodalDisplay>(&pres.display()))
              == mode);
        CHECK(views.mainViewMode() == (mode ? 1 : 0));
      }
    }

    // The same with the mouse. Alone, its type is no tab; beside another view, it is the
    // way back to it
    auto tabs = views.findChild<QTabBar*>("CentralViewTabs");
    REQUIRE(tabs);
    for(auto proc : {&nodal, &autom})
    {
      CHECK(tabs->isVisibleTo(&views));
      pres.setDisplayedProcess(proc);
      spin(200);
      REQUIRE(pres.displayedProcess() == proc);
      CHECK(!tabs->isVisibleTo(&views));
      auto other = new QWidget;
      views.addView(other, QStringLiteral("Other"));
      spin(100);
      CHECK(tabs->isVisibleTo(&views));
      score::test::mouseClick(*tabs, tabs->tabRect(0).center());
      spin(100);
      CHECK(pres.displayedProcess() == proc);
      views.removeView(other);
      delete other;
      spin(100);
      CHECK(!tabs->isVisibleTo(&views));
      pres.goUpALevel();
      spin(100);
      REQUIRE(pres.displayedProcess() == nullptr);
      for(int tab : {1, 0})
      {
        score::test::mouseClick(*tabs, tabs->tabRect(tab).center());
        spin(100);
        CHECK(pres.isNodal() == (tab == 1));
      }
    }
  });
}

TEST_CASE(
    "A process with a time axis shown alone fits the view, in the minimap too, and "
    "does not snap to what is hidden",
    "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& base = score::test::base_interval(*doc);
    Scenario::ProcessModel* top{};
    for(auto& p : base.processes)
      if(auto s = qobject_cast<Scenario::ProcessModel*>(&p))
        top = s;
    REQUIRE(top);
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      m.createBox(*top, TimeVal::fromMsecs(1234), TimeVal::fromMsecs(3456), 0.2);
      m.commit();
    }
    auto& autom = addProcess(*doc, "Automation (float)");
    pres.view().view().window()->show();
    spin(200);

    auto scenarioInMinimap = [&] {
      for(auto item : pres.view().minimap().scene()->items())
        if(dynamic_cast<Process::MiniLayer*>(item)
           && QString{typeid(*item).name()}.contains("Scenario"))
          return true;
      return false;
    };
    REQUIRE(scenarioInMinimap());
    // Next to the start of the box of the scenario: it snaps there.
    const auto nearby = TimeVal::fromMsecs(1236);
    REQUIRE(fullView(pres));
    REQUIRE(fullView(pres)->magneticPosition(&autom, nearby).time == TimeVal::fromMsecs(1234));

    pres.setDisplayedProcess(&autom);
    spin(300);
    REQUIRE(pres.displayedProcess() == &autom);
    auto fv = fullView(pres);
    REQUIRE(fv);

    // Nothing to scroll to below it.
    auto& gv = pres.view().view();
    CHECK(gv.sceneRect().height() <= gv.viewport()->height());
    CHECK(gv.sceneRect().height() > gv.viewport()->height() - 8);
    CHECK(gv.verticalScrollBar()->maximum() == 0);

    // The minimap is not the hidden scenario's.
    CHECK(!scenarioInMinimap());

    // The scenario is not there to snap to.
    CHECK(fv->magneticPosition(&autom, nearby).time != TimeVal::fromMsecs(1234));

    pres.goUpALevel();
    spin(200);
    CHECK(scenarioInMinimap());
  });
}
