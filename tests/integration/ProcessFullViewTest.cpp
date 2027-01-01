// A process alone in the main view: LayerFactory::makeFullView, shown by
// ScenarioDocumentPresenter::setDisplayedProcess.

#include <Process/Dataflow/UserPorts.hpp>
#include <Process/HeaderDelegate.hpp>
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
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/MoveBaseEvent.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval_State_Event_TimeSync.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateTimeSync_Event_State.hpp>
#include <Scenario/Commands/Scenario/Deletions/RemoveSelection.hpp>
#include <Scenario/Commands/State/AddStateProcess.hpp>
#include <Scenario/Document/BaseScenario/BaseScenario.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/State/StatePresenter.hpp>
#include <Scenario/Document/State/StateView.hpp>
#include <Scenario/Document/Interval/FullView/FullViewIntervalPresenter.hpp>
#include <Scenario/Document/Interval/FullView/NodeCanvas.hpp>
#include <Process/Inspector/ProcessInspectorWidgetDelegateFactory.hpp>
#include <Inspector/InspectorWidgetList.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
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
#include <score/graphics/ZoomItem.hpp>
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
#include <QGraphicsTextItem>
#include <QGraphicsView>
#include <QLineF>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPushButton>
#include <QTabBar>
#include <QTemporaryDir>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QElapsedTimer>

#if defined(SCORE_TEST_HAS_CLIPS)
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#endif

#if defined(SCORE_TEST_HAS_FX)
#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/Model.hpp>
#endif

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/DropChooser.hpp>
#include <score_test/Events.hpp>
#include <score_test/Keyboard.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/PatternTabs.hpp>
#include <score_test/Platform.hpp>
#include <score_test/Process.hpp>
#include <score_test/PlayedBy.hpp>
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

TEST_CASE("The header of a process is as wide as its interval", "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& base = score::test::base_interval(*doc);
    addProcess(*doc, "Automation (float)");
    spin(200);
    auto fv = fullView(presenterOf(*doc));
    REQUIRE(fv);
    REQUIRE(!fv->getSlots().empty());
    const auto slot = fv->getSlots().front().getLayerSlot();
    REQUIRE(slot);
    REQUIRE(slot->headerDelegate);
    const auto widthOf = [](const QGraphicsItem& item) {
      return item.boundingRect().width();
    };
    const auto left = [&] {
      return widthOf(*slot->header) - widthOf(*slot->headerDelegate);
    };
    const double width = widthOf(*slot->header);
    const double before = left();
    base.duration.setGuiDuration(base.duration.guiDuration() * 2.);
    REQUIRE(widthOf(*slot->header) > width * 1.5);
    CHECK(std::abs(left() - before) < 1.);
  });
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
    "Tab adds nothing out of the process shown alone", "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& base = score::test::base_interval(*doc);
    auto& autom = addProcess(*doc, "Automation (float)");
    auto& pattern = addProcess(*doc, "Pattern sequencer");
    spin();
    const auto inBase = base.processes.size();

    const auto tabThenPick = [&] {
      QKeyEvent tab{QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier};
      QApplication::sendEvent(&pres.view().view(), &tab);
      spin(100);
      auto picker = dynamic_cast<Library::ProcessPicker*>(QApplication::activePopupWidget());
      if(!picker)
        return false;
      picker->setSearch("Automation (float)");
      if(!picker->accept())
        picker->close();
      spin(100);
      return true;
    };

    for(auto proc : {&autom, &pattern})
    {
      INFO(proc->prettyShortName().toStdString());
      pres.setDisplayedProcess(proc);
      spin(200);
      REQUIRE(pres.displayedProcess() == proc);
      // It, what is hidden behind it, nothing
      auto& other = proc == &autom ? pattern : autom;
      for(auto sel :
          {Selection{proc}, Selection{&other}, Selection{proc, &other}, Selection{&base},
           Selection{proc->outlets()[0]}, Selection{}})
      {
        doc->context().selectionStack.pushNewSelection(sel);
        spin();
        CHECK(!tabThenPick());
        CHECK(base.processes.size() == inBase);
        CHECK(pres.displayedProcess() == proc);
      }
      pres.goUpALevel();
      spin();
    }

    // In a scenario shown alone, the box selected takes it
    auto& scen = safe_cast<Scenario::ProcessModel&>(addProcess(*doc, "Scenario"));
    Scenario::IntervalModel* box{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      box = &m.createBox(scen, TimeVal::fromMsecs(500), TimeVal::fromMsecs(3000), 0.2);
      m.commit();
    }
    pres.setDisplayedProcess(&scen);
    spin(200);
    REQUIRE(pres.displayedProcess() == &scen);
    const auto withScenario = base.processes.size();
    doc->context().selectionStack.pushNewSelection(Selection{box});
    spin();
    CHECK(tabThenPick());
    CHECK(box->processes.size() == 1);
    CHECK(base.processes.size() == withScenario);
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

TEST_CASE("Only what goes with the time shows alone with a timeline", "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto pres = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
        *doc);
    REQUIRE(pres);
    auto& itv = score::test::base_interval(*doc);
    const auto& all = ctx.interfaces<Process::ProcessFactoryList>();
    const auto& layers = ctx.interfaces<Process::LayerFactoryList>();
    const std::vector<QString> without{
        "Clip launcher", "Spline", "Spline 3D", "Nodal", "Note rack", "Effect sequencer",
        "Pattern", "Javascript"};
    int shown = 0;
    for(const auto& factory : all)
    {
      const auto name = factory.prettyName();
      if(!(factory.flags() & Process::ProcessFlags::SupportsTemporal)
         || (factory.flags() & Process::ProcessFlags::RequiresCustomData))
        continue;
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
      auto* proc = m.createProcess(itv, factory.concreteKey(), {}, {});
      m.commit();
      if(!proc)
        continue;
      const auto layer = layers.findDefaultFactory(*proc);
      if(layer && layer->hasFullView(*proc))
      {
        // Twice: it opens as it did
        for(int i = 0; i < 2; i++)
        {
          pres->setDisplayedProcess(proc);
          score::test::run_events_for(30);
          CAPTURE(name.toStdString(), i);
          REQUIRE(pres->displayedProcess() == proc);
          CHECK(
              bool(ossia::get_if<Scenario::CentralIntervalDisplay>(&pres->display()))
              == layer->fullViewIsTemporal(*proc));
          if(ossia::contains(without, name))
            CHECK(!layer->fullViewIsTemporal(*proc));
          if(proc->flags() & Process::ProcessFlags::TimeIndependent)
            CHECK(!layer->fullViewIsTemporal(*proc));
          pres->setDisplayedInterval(&itv);
          score::test::run_events_for(10);
        }
        if(qEnvironmentVariableIsSet("SCORE_TEST_PICTURES"))
          std::printf(
              "%-28s %s\n", qPrintable(name),
              layer->fullViewIsTemporal(*proc) ? "timeline" : "alone");
        shown++;
      }
      doc->commandStack().undo();
      score::test::run_events_for(10);
    }
    CHECK(shown > 3);
  });
}

TEST_CASE("Hosted processes and their hosts show alone", "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& js = addProcess(*doc, "Javascript");
    CommandDispatcher<> disp{doc->context().commandStack};
    auto add = new Scenario::Command::AddChildProcess{
        js, keyNamed(*doc, "Scenario"), {}, QPointF{}};
    disp.submit(add);
    auto& scen = js.asHost()->childProcesses().at(add->processId());
    spin();

    // A hosted Scenario: its timeline, in the interval its host is in.
    pres.setDisplayedProcess(&scen);
    spin(200);
    CHECK(pres.displayedProcess() == &scen);
    REQUIRE(fullView(pres));
    CHECK(fullView(pres)->solo() == &scen);
    // Root, the host, the hosted process.
    CHECK(barItems(*doc) == 5);

    // Up: the host, as its children's nodes.
    pres.goUpALevel();
    spin();
    CHECK(pres.displayedProcess() == &js);
    auto disp_ = ossia::get_if<Scenario::CentralProcessDisplay>(&pres.display());
    REQUIRE(disp_);
    CHECK(dynamic_cast<Dataflow::HostPresenter*>(disp_->presenter));

    // The full view button of the hosted process's node: its timeline again.
    {
      score::QGraphicsPixmapButton* button{};
      for(auto item : pres.view().scene().items())
        if(auto b = dynamic_cast<score::QGraphicsPixmapButton*>(item);
           b && b->toolTip().startsWith("Full view"))
          button = b;
      REQUIRE(button);
      button->clicked();
      spin();
      CHECK(pres.displayedProcess() == &scen);
      pres.goUpALevel();
      spin();
      REQUIRE(pres.displayedProcess() == &js);
    }

    // Up again: the interval.
    pres.goUpALevel();
    spin();
    CHECK(pres.displayedProcess() == nullptr);

    // The hosted process removed while shown: its host, where it was. Then
    // the host removed: the interval.
    pres.setDisplayedProcess(&scen);
    spin();
    doc->commandStack().undo();
    spin();
    CHECK(js.asHost()->childProcesses().empty());
    REQUIRE(pres.displayedProcess() == &js);
    doc->commandStack().undo();
    spin();
    CHECK(pres.displayedProcess() == nullptr);
    CHECK(&pres.displayedInterval() == &score::test::base_interval(*doc));
  });
}

TEST_CASE("The pattern sequencer's editor is its full view", "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& pattern = addProcess(*doc, "Pattern sequencer");
    spin();

    pres.setDisplayedProcess(&pattern);
    spin(200);
    auto d = ossia::get_if<Scenario::CentralProcessDisplay>(&pres.display());
    REQUIRE(d);
    REQUIRE(d->presenter);
    CHECK(&d->presenter->model() == &pattern);
    // Its tools above, its lane panel beside, in the score's own widget.
    auto widget = pres.view().getWidget();
    auto editor = findEditor(widget);
    REQUIRE(editor);
    REQUIRE(editor->lanePanel());
    CHECK(widget->isAncestorOf(editor->lanePanel()));
    CHECK(pattern.externalUI == nullptr);

    // Escape clears the grid's selection, as in the window.
    Patternist::View* grid{};
    for(auto item : pres.view().scene().items())
      if(auto v = dynamic_cast<Patternist::View*>(item))
        grid = v;
    REQUIRE(grid);
    grid->selectAll();
    REQUIRE(grid->selection().valid());
    QKeyEvent esc{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
    QApplication::sendEvent(&pres.view().view(), &esc);
    CHECK(!grid->selection().valid());

    // Leaving takes them away.
    pres.goUpALevel();
    spin();
    CHECK(findEditor(widget) == nullptr);
  });
}

namespace
{
//! `list`: gives it two patterns; `select`: as a click; `play`: without the engine
template <typename Model>
void keepsThePatternShown(
    score::Document& doc, Model& m, const auto& list, const auto& select,
    const auto& play)
{
  auto& pres = presenterOf(doc);
  auto& stack = doc.commandStack();
  const CommandDispatcher<> disp{doc.context().commandStack};
  disp.submit(list(m));
  m.showPattern(0);
  auto& port = *m.patternSelect;
  port.setValue(1);
  CHECK(m.shownPattern() == 1);
  port.setValue(0);
  CHECK(m.shownPattern() == 0);

  pres.view().view().window()->show();
  pres.setDisplayedProcess(&m);
  spin(100);
  REQUIRE(pres.displayedProcess() == &m);
  port.setValue(1);
  CHECK(m.currentPattern() == 1);
  CHECK(m.shownPattern() == 0);
  play(m, 1);
  CHECK(m.shownPattern() == 0);
  play(m, 0);
  play(m, 1);
  CHECK(m.shownPattern() == 0);

  port.setValue(0);
  const int before = stack.currentIndex();
  disp.submit(select(m, 1));
  CHECK(stack.currentIndex() == before + 1);
  CHECK(m.shownPattern() == 1);
  stack.undo();
  CHECK(m.shownPattern() == 0);

  play(m, 0);
  play(m, 1);
  CHECK(m.shownPattern() == 0);
  pres.goUpALevel();
  spin(100);
  CHECK(pres.displayedProcess() == nullptr);
  CHECK(m.shownPattern() == 1);
  play(m, 0);
  CHECK(m.shownPattern() == 0);
}
}

TEST_CASE(
    "A full view keeps the pattern that is looked at while another one plays",
    "[integration][ui][gui][pattern]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    {
      auto& m = static_cast<Patternist::ProcessModel&>(addProcess(
          *doc, Metadata<PrettyName_k, Patternist::ProcessModel>::get()));
      keepsThePatternShown(
          *doc, m,
          [](const Patternist::ProcessModel& m) {
        auto list = m.patterns();
        list.resize(2, list[0]);
        return new Patternist::ReplacePatterns{m, list, 0};
      },
          [](const auto& m, int n) { return new Patternist::SetCurrentPattern{m, n}; },
          [](Patternist::ProcessModel& m, int n) { m.setExecPattern(n, -1); });
    }
#if defined(SCORE_TEST_HAS_FX)
    {
      auto& m = static_cast<EffectSequencer::Model&>(addProcess(
          *doc, Metadata<PrettyName_k, EffectSequencer::Model>::get()));
      keepsThePatternShown(
          *doc, m,
          [](const EffectSequencer::Model& m) {
        auto list = m.patterns();
        list.resize(2, list[0]);
        return new EffectSequencer::EditPatterns{m, list, 0};
      },
          [](const auto& m, int n) {
        return new EffectSequencer::SetCurrentPattern{m, n};
      },
          [](EffectSequencer::Model& m, int n) { m.setPlaying({.pattern = n}); });
    }
#endif
  });
}

TEST_CASE("The keys of the pattern editor work in its full view", "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& pattern
        = safe_cast<Patternist::ProcessModel&>(addProcess(*doc, "Pattern sequencer"));
    // The focus and the shortcuts are those of a window that is shown
    ctx.mainWindow->show();
    spin();
    pres.setDisplayedProcess(&pattern);
    spin(200);
    auto editor = findEditor(pres.view().getWidget());
    REQUIRE(editor);
    Patternist::View* grid{};
    for(auto item : pres.view().scene().items())
      if(auto v = dynamic_cast<Patternist::View*>(item))
        grid = v;
    REQUIRE(grid);
    const auto notes = [&] {
      std::vector<int> res;
      for(const auto& l : pattern.patterns()[pattern.currentPattern()].lanes)
        res.push_back(l.note);
      return res;
    };
    const auto press = [&](QWidget& w, Qt::Key key, Qt::KeyboardModifiers mods) {
      w.window()->activateWindow();
      w.setFocus();
      REQUIRE(score::test::wait_until(
          [&] { return w.window()->isActiveWindow() && w.hasFocus(); }));
      if(!qt_sendShortcutOverrideEvent(&w, 0, key, mods))
        score::test::keyClick(w, key, mods);
      spin(100);
    };
    const auto button = [&](const char* text) -> QToolButton& {
      for(auto b : editor->findChildren<QToolButton*>())
        if(b->text() == QString::fromUtf8(text))
          return *b;
      FAIL("no button " << text);
      throw;
    };

    // One of those that are shown, to have the focus
    const auto shown = [&]() -> QToolButton& {
      for(auto b : editor->findChildren<QToolButton*>())
        if(b->isVisible() && b->isEnabled() && !b->visibleRegion().isEmpty())
          return *b;
      FAIL("no button is shown");
      throw;
    };

    // The lane added is the one selected: the keys move it
    const auto first = notes();
    REQUIRE(first.size() >= 2);
    grid->setSelectedLane(0);
    button("Add lane").click();
    spin();
    REQUIRE(notes().size() == first.size() + 1);
    CHECK(grid->selectedLane() == 1);
    doc->commandStack().undo();
    spin();
    REQUIRE(notes() == first);

    auto swapped = first;
    std::swap(swapped[0], swapped[1]);
    // In a narrow window the lane panel is asked for
    if(auto b = editor->findChild<QToolButton*>("ShowLanePanel"); b && b->isVisible())
      b->setChecked(true);
    spin(100);
    auto field = editor->lanePanel()->findChild<QPushButton*>();
    REQUIRE(field);
    REQUIRE(field->isVisible());
    for(QWidget* w :
        std::initializer_list<QWidget*>{&pres.view().view(), &shown(), field})
    {
      INFO(w->metaObject()->className());
      grid->setSelectedLane(0);
      press(*w, Qt::Key_Down, Qt::AltModifier);
      CHECK(notes() == swapped);
      CHECK(grid->selectedLane() == 1);
      press(*w, Qt::Key_Up, Qt::AltModifier);
      CHECK(notes() == first);
      CHECK(grid->selectedLane() == 0);
    }

    // Escape from a tool: the selection, then the full view
    grid->selectAll();
    REQUIRE(grid->selection().valid());
    press(shown(), Qt::Key_Escape, Qt::NoModifier);
    CHECK(!grid->selection().valid());
    CHECK(pres.displayedProcess() == &pattern);
    press(shown(), Qt::Key_Escape, Qt::NoModifier);
    CHECK(pres.displayedProcess() == nullptr);

    // Its keys go with it
    REQUIRE(notes() == first);
    press(pres.view().view(), Qt::Key_Down, Qt::AltModifier);
    CHECK(notes() == first);
  });
}

namespace
{
//! What a node or a slot header drags: the process, its path, and for a node
//! where it was held.
std::unique_ptr<QMimeData> dragOf(const Process::ProcessModel& proc, QPointF grab)
{
  JSONReader r;
  r.stream.StartObject();
  Process::copyProcess(r, proc);
  r.obj["Path"] = score::IDocument::path(proc);
  r.obj["Duration"] = 5000.;
  r.obj["View"] = QStringLiteral("Nodal");
  r.obj["GrabX"] = grab.x();
  r.obj["GrabY"] = grab.y();
  r.stream.EndObject();
  auto mime = std::make_unique<QMimeData>();
  mime->setData(score::mime::layerdata(), r.toByteArray());
  return mime;
}
}

TEST_CASE("Drops on a host's nodes", "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& js = addProcess(*doc, "Javascript");
    auto& other = addProcess(*doc, "Javascript");
    CommandDispatcher<> disp{doc->context().commandStack};
    auto add = new Scenario::Command::AddChildProcess{
        js, keyNamed(*doc, "Javascript"), {}, QPointF{10, 10}};
    disp.submit(add);
    auto& child = js.asHost()->childProcesses().at(add->processId());
    spin();

    pres.setDisplayedProcess(&js);
    spin(200);
    auto shown = ossia::get_if<Scenario::CentralProcessDisplay>(&pres.display());
    REQUIRE(shown);
    auto host = dynamic_cast<Dataflow::HostPresenter*>(shown->presenter);
    REQUIRE(host);

    // A node dragged out of its view and back: it moves where it was dropped,
    // held by the same point.
    const auto undos = doc->commandStack().size();
    host->on_drop({200, 150}, *dragOf(child, {20, 5}));
    CHECK(child.position() == QPointF{180, 145});
    CHECK(doc->commandStack().size() == undos + 1);

    // A process of the interval: it moves in once the drop is over, since the
    // move can remove the layer that took the drop.
    auto& itv = score::test::base_interval(*doc);
    const auto otherId = other.id();
    host->on_drop({50, 60}, *dragOf(other, {0, 0}));
    CHECK(itv.processes.find(otherId) != itv.processes.end());
    spin();
    CHECK(itv.processes.find(otherId) == itv.processes.end());
    Process::ProcessModel* moved{};
    for(auto& c : js.asHost()->childProcesses())
      if(&c != &child)
        moved = &c;
    REQUIRE(moved);
    CHECK(moved->position() == QPointF{50, 60});
    doc->commandStack().undo();
    spin();
    CHECK(itv.processes.find(otherId) != itv.processes.end());
  });
}

TEST_CASE("A host's nodes pan when it shows alone, not in a slot", "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& nodal = addProcess(*doc, "Nodal");
    spin(200);
    auto hostViews = [&] {
      std::vector<Dataflow::HostView*> res;
      for(auto item : pres.view().scene().items())
        if(auto v = dynamic_cast<Dataflow::HostView*>(item))
          res.push_back(v);
      return res;
    };
    auto inSlot = hostViews();
    REQUIRE_FALSE(inSlot.empty());
    for(auto v : inSlot)
      CHECK_FALSE(v->pannable());

    pres.setDisplayedProcess(&nodal);
    spin(200);
    auto alone = hostViews();
    REQUIRE(alone.size() == 1);
    CHECK(alone.front()->pannable());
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

TEST_CASE("Pastes in a process shown alone go in it or nowhere", "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& base = score::test::base_interval(*doc);
    auto& autom = addProcess(*doc, "Automation (float)");
    auto& js = addProcess(*doc, "Javascript");
    spin();
    const auto mime = copy(*doc, autom);
    const auto processes = base.processes.size();
    auto& stack = doc->commandStack();

    // Its interval is not drawn: nothing is pasted there.
    pres.setDisplayedProcess(&autom);
    spin(200);
    REQUIRE(pres.displayedProcess() == &autom);
    const auto commands = stack.size();
    CHECK(!paste(*doc, *mime));
    CHECK(base.processes.size() == processes);
    CHECK(stack.size() == commands);

    // A host takes it among its nodes.
    pres.setDisplayedProcess(&js);
    spin(200);
    REQUIRE(pres.displayedProcess() == &js);
    const auto children = js.asHost()->childProcesses().size();
    CHECK(paste(*doc, *mime));
    spin();
    CHECK(base.processes.size() == processes);
    CHECK(js.asHost()->childProcesses().size() == children + 1);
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

namespace
{
Dataflow::HostView* hostViewOf(Scenario::ScenarioDocumentPresenter& pres)
{
  Dataflow::HostView* view{};
  for(auto item : pres.view().scene().items())
    if(auto v = dynamic_cast<Dataflow::HostView*>(item))
      view = v;
  return view;
}
}

TEST_CASE(
    "A preset dropped on the background of a host is loaded by it or adds a node",
    "[integration][ui][gui][preset]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& stack = doc->commandStack();
    for(const char* kind : {"Javascript", "Nodal"})
    {
      INFO(kind);
      const bool isJs = keyNamed(*doc, kind) == keyNamed(*doc, "Javascript");
      auto& host = addProcess(*doc, kind);
      auto& children = host.asHost()->childProcesses();
      const auto addNode = [&](const char* name, QPointF pos) -> Process::ProcessModel& {
        auto add = new Scenario::Command::AddChildProcess{
            host, keyNamed(*doc, name), {}, pos};
        CommandDispatcher<>{doc->context().commandStack}.submit(add);
        return children.at(add->processId());
      };

      // What the host saved with one node; then it has two
      auto& first = addNode("Automation (float)", {10., 10.});
      auto automPreset = first.savePreset();
      automPreset.name = "My curve";
      const auto hostPreset = host.savePreset();
      addNode("Automation (float)", {10., 200.});
      REQUIRE(score::test::added_in(children) == 2);

      pres.setDisplayedProcess(&host);
      spin(200);
      REQUIRE(pres.displayedProcess() == &host);
      auto view = hostViewOf(pres);
      REQUIRE(view);
      auto& scene = pres.view().scene();

      // Away from the nodes, the ports and the buttons
      const QPointF background{
          view->boundingRect().width() * 0.75, view->boundingRect().height() * 0.75};
      for(auto item : scene.items(view->mapToScene(background)))
        REQUIRE(!view->content()->isAncestorOf(item));
      const QPointF expected = view->content()->mapFromParent(background);

      const auto dropAt = [&](QPointF scenePos, const Process::Preset& preset) {
        QMimeData mime;
        mime.setData(score::mime::processpreset(), preset.toJson());
        for(auto type : {QEvent::GraphicsSceneDragEnter, QEvent::GraphicsSceneDragMove,
                         QEvent::GraphicsSceneDrop})
        {
          QGraphicsSceneDragDropEvent ev{type};
          ev.setScenePos(scenePos);
          ev.setMimeData(&mime);
          ev.setPossibleActions(Qt::CopyAction);
          ev.setProposedAction(Qt::CopyAction);
          ev.setDropAction(Qt::CopyAction);
          QApplication::sendEvent(&scene, &ev);
        }
        spin();
      };
      const auto drop = [&](const Process::Preset& preset) {
        dropAt(view->mapToScene(background), preset);
      };

      // Of another process, and of the other kind of host: a node there, named
      // after the preset, in one undo step
      auto otherHost = addProcess(*doc, isJs ? "Nodal" : "Javascript").savePreset();
      otherHost.name = "Other host";
      for(const auto& preset : {automPreset, otherHost})
      {
        const auto undos = stack.undoable().size();
        drop(preset);
        REQUIRE(score::test::added_in(children) == 3);
        CHECK(stack.undoable().size() == undos + 1);
        Process::ProcessModel* added{};
        for(auto& c : children)
          if(c.metadata().getName() == preset.name)
            added = &c;
        REQUIRE(added);
        CHECK(added->concreteKey() == preset.key.key);
        CHECK(QLineF{added->position(), expected}.length() < 1.);
        stack.undo();
        spin();
        CHECK(score::test::added_in(children) == 2);
        stack.redo();
        spin();
        CHECK(score::test::added_in(children) == 3);
        stack.undo();
        spin();
      }

      // Of the host's own kind, on a node: for that node, not the host
      {
        const auto firstId = first.id();
        Process::NodeItem* node{};
        for(auto item : scene.items())
          if(auto n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == &first)
            node = n;
        REQUIRE(node);
        // What it shows inside takes drops of its own: find where the node does
        const auto bounds = node->sceneBoundingRect();
        std::optional<QPointF> onNode, inside;
        for(qreal y = bounds.top() + 1.; y < bounds.bottom(); y += 2.)
        {
          const QPointF at{bounds.center().x(), y};
          for(auto item : scene.items(at))
          {
            if(!item->acceptDrops())
              continue;
            auto& where = item == node ? onNode : inside;
            if((item == node || node->isAncestorOf(item)) && !where)
              where = at;
            break;
          }
        }
        REQUIRE(onNode);
        const auto undos = stack.undoable().size();
        if(inside)
        {
          dropAt(*inside, hostPreset);
          CHECK(stack.undoable().size() == undos);
          CHECK(score::test::added_in(children) == 2);
          CHECK(children.find(firstId) != children.end());
        }
        dropAt(*onNode, hostPreset);
        CHECK(stack.undoable().size() == undos + 1);
        CHECK(score::test::added_in(children) == 2);
        CHECK(children.find(firstId) == children.end());
        int ofHostKind = 0;
        for(const Process::ProcessModel& c : children)
          ofHostKind += c.concreteKey() == host.concreteKey();
        CHECK(ofHostKind == 1);
        stack.undo();
        spin();
        REQUIRE(score::test::added_in(children) == 2);
        CHECK(children.find(firstId) != children.end());
      }

      // Of the host's own kind: one more inside
      const auto undos = stack.undoable().size();
      const auto ofHostKind = [&] {
        int n = 0;
        for(const Process::ProcessModel& c : children)
          n += c.concreteKey() == host.concreteKey();
        return n;
      };
      drop(hostPreset);
      CHECK(stack.undoable().size() == undos + 1);
      CHECK(score::test::added_in(children) == 3);
      CHECK(ofHostKind() == 1);
      stack.undo();
      spin();
      CHECK(score::test::added_in(children) == 2);

      // With Ctrl, a menu asks
      if(!score::test::popups_open_on_synthesized_input())
        continue;
      const auto dropWithCtrl = [&](const QString& entry) {
        const score::test::HeldCtrl ctrl;
        score::test::MenuDriver menu;
        menu.answer = [&](QMenu& m) {
          entry.isEmpty() ? score::test::press_escape(m) : score::test::click(m, entry);
        };
        drop(hostPreset);
        CHECK(menu.shown == 1);
        CHECK(
            menu.items
            == QStringList{"Add it inside", "Replace the content of this one"});
      };
      dropWithCtrl({});
      CHECK(stack.undoable().size() == undos);
      CHECK(score::test::added_in(children) == 2);

      dropWithCtrl("Add it inside");
      CHECK(stack.undoable().size() == undos + 1);
      CHECK(score::test::added_in(children) == 3);
      CHECK(ofHostKind() == 1);
      stack.undo();
      spin();

      dropWithCtrl("Replace the content of this one");
      CHECK(stack.undoable().size() == undos + 1);
      if(!isJs)
        CHECK(score::test::added_in(children) == 1);
      CHECK(ofHostKind() == 0);
      stack.undo();
      spin();
      CHECK(score::test::added_in(children) == 2);
    }
  });
}

TEST_CASE(
    "Double-clicking the background of a host shown alone asks for a process to add there",
    "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    for(const char* kind : {"Javascript", "Nodal"})
    {
      auto& host = addProcess(*doc, kind);
      spin();
      pres.setDisplayedProcess(&host);
      spin(200);
      REQUIRE(pres.displayedProcess() == &host);
      auto view = hostViewOf(pres);
      REQUIRE(view);

      const QPointF at = view->boundingRect().center();
      const QPointF expected = view->content()->mapFromParent(at);
      const auto key = keyNamed(*doc, "Javascript");
      auto& gv = pres.view().view();
      auto vp = gv.viewport();
      const QPointF pt = gv.mapFromScene(view->mapToScene(at));
      const QPointF global = vp->mapToGlobal(pt);
      auto send = [&](QEvent::Type type, Qt::MouseButtons buttons) {
        QMouseEvent ev{type, pt, global, Qt::LeftButton, buttons, Qt::NoModifier};
        QApplication::sendEvent(vp, &ev);
      };
      send(QEvent::MouseButtonPress, Qt::LeftButton);
      send(QEvent::MouseButtonRelease, Qt::NoButton);
      send(QEvent::MouseButtonDblClick, Qt::LeftButton);
      send(QEvent::MouseButtonRelease, Qt::NoButton);
      spin(100);

      // What typing a process's name in the picker and Return do
      auto picker = dynamic_cast<Library::ProcessPicker*>(QApplication::activePopupWidget());
      REQUIRE(picker);
      picker->setSearch(
          ctx.interfaces<Process::ProcessFactoryList>().get(key)->prettyName());
      REQUIRE(picker->accept());
      spin(100);

      auto& children = host.asHost()->childProcesses();
      REQUIRE(score::test::added_in(children) == 1);
      CHECK(QLineF{score::test::first_in(children).position(), expected}.length() < 1.);

      // One undo step
      doc->commandStack().undo();
      CHECK(score::test::added_in(children) == 0);

      pres.goUpALevel();
      spin(200);
    }
  });
}

TEST_CASE(
    "A host shown alone has its own ports on its edges and its buttons",
    "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& js = addProcess(*doc, "Javascript");
    REQUIRE(!js.inlets().empty());
    REQUIRE(!js.outlets().empty());
    CommandDispatcher<> disp{doc->context().commandStack};
    auto add = new Scenario::Command::AddChildProcess{
        js, keyNamed(*doc, "Javascript"), {}, QPointF{200, 120}};
    disp.submit(add);
    auto& child = js.asHost()->childProcesses().at(add->processId());

    // From the child to the script
    auto& dm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    const auto id = getStrongId(dm.cables);
    disp.submit<Dataflow::CreateCable>(
        dm, id, Process::CableType::ImmediateGlutton, *child.outlets()[0],
        *js.inlets()[0]);
    spin();

    pres.setDisplayedProcess(&js);
    spin(300);
    auto view = hostViewOf(pres);
    REQUIRE(view);

    auto itemOf = [&](const Process::Port& port) -> Dataflow::PortItem* {
      Dataflow::PortItem* res{};
      for(auto item : pres.view().scene().items())
        if(auto pi = qgraphicsitem_cast<Dataflow::PortItem*>(item);
           pi && &pi->port() == &port)
        {
          // One item for a port: cables end on it
          CHECK(res == nullptr);
          res = pi;
        }
      return res;
    };
    const QRectF bounds = view->sceneBoundingRect();
    auto in = itemOf(*js.inlets()[0]);
    auto out = itemOf(*js.outlets()[0]);
    REQUIRE(in);
    REQUIRE(out);
    CHECK(in->isVisible());
    CHECK(out->isVisible());
    CHECK(bounds.contains(in->sceneBoundingRect()));
    CHECK(bounds.contains(out->sceneBoundingRect()));
    CHECK(in->sceneBoundingRect().center().x() < bounds.left() + 30.);
    CHECK(out->sceneBoundingRect().center().x() > bounds.right() - 30.);
    // They stay there when the nodes are panned
    CHECK(view->content()->isAncestorOf(in) == false);

    Dataflow::CableItem* cable{};
    for(auto item : pres.view().scene().items())
      if(auto ci = qgraphicsitem_cast<Dataflow::CableItem*>(item);
         ci && ci->model().id() == id)
        cable = ci;
    REQUIRE(cable);
    CHECK(cable->isVisible());
    CHECK(cable->source() != nullptr);
    CHECK(cable->target() == in);

    // The script editor's button, which a slot has in its header
    int buttons = 0;
    for(auto item : view->childItems())
      if(dynamic_cast<score::QGraphicsPixmapToggle*>(item))
        buttons++;
    CHECK(buttons >= 1);

    // In a slot the header shows the ports: the layer does not repeat them
    pres.goUpALevel();
    spin(300);
    itemOf(*js.inlets()[0]);
  });
}

namespace
{
//! What a double-click on a process of the library sends.
void libraryDoubleClick(
    const score::GUIApplicationContext& ctx, score::Document& doc, const QString& name)
{
  auto panel = ctx.findPanel<Library::ProcessPanel>();
  REQUIRE(panel);
  Library::ProcessData dat;
  dat.key = keyNamed(doc, name);
  dat.prettyName = name;
  panel->processWidget().processView().doubleClicked(dat);
}
}

TEST_CASE(
    "A library double-click with nothing selected adds to the interval shown",
    "[integration][ui][gui][library]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& base = score::test::base_interval(*doc);
    REQUIRE(!pres.isNodal());
    doc->context().selectionStack.pushNewSelection(Selection{});
    spin();
    const auto n = base.processes.size();
    libraryDoubleClick(ctx, *doc, "Automation (float)");
    spin();
    CHECK(base.processes.size() == n + 1);
    CHECK(base.fullView().size() == base.processes.size());
    doc->commandStack().undo();
    CHECK(base.processes.size() == n);
  });
}

TEST_CASE(
    "The timeline is where it was left when it comes back",
    "[integration][ui][gui][scroll]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    ctx.mainWindow->resize(1000, 600);
    ctx.mainWindow->show();
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& base = score::test::base_interval(*doc);
    Process::ProcessModel* autom{};
    for(int i = 0; i < 6; i++)
    {
      const auto before = base.processes.size();
      libraryDoubleClick(ctx, *doc, "Automation (float)");
      REQUIRE(base.processes.size() == before + 1);
    }
    for(auto& p : base.processes)
      if(p.metadata().getName().contains("Automation"))
        autom = &p;
    REQUIRE(autom);
    for(int i = 0; i < int(base.fullView().size()); i++)
      base.setSlotHeight({i, Scenario::Slot::FullView}, 300.);
    spin(300);
    auto bar = pres.view().view().verticalScrollBar();
    REQUIRE(bar->maximum() > 400);
    bar->setValue(350);
    spin();
    const auto zoom = base.zoom();
    const auto mid = base.midTime();

    pres.setDisplayedProcess(autom);
    spin(300);
    REQUIRE(pres.displayedProcess() == autom);
    CHECK(bar->value() == 0);
    pres.goUpALevel();
    spin(300);
    CHECK(bar->value() == 350);
    CHECK(base.zoom() == zoom);
    CHECK(base.midTime() == mid);

    pres.setNodalMode(true);
    spin(200);
    pres.setNodalMode(false);
    spin(300);
    CHECK(bar->value() == 350);

    // Another document, and back
    auto other = score::test::new_document(ctx);
    REQUIRE(other);
    spin(200);
    ctx.docManager.setCurrentDocument(ctx, doc);
    spin(300);
    CHECK(bar->value() == 350);
    CHECK(base.zoom() == zoom);
    CHECK(base.midTime() == mid);
  });
}

#if defined(SCORE_TEST_HAS_CLIPS)
TEST_CASE(
    "The path of an opened clip goes through what holds it",
    "[integration][ui][gui][clips]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& launcher
        = static_cast<Clips::Launcher::Model&>(addProcess(*doc, "Clip launcher"));
    Clips::EditBuilder edit{doc->context()};
    const Id<Clips::Lane> lane{1};
    edit.setLanes(launcher, {Clips::Lane{.id = lane, .name = "A"}});
    const auto id = edit.create(launcher, lane, Id<Process::Scene>{1}, TimeVal::fromMsecs(1000));
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Clips::Command::AddClips{edit.finish()});
    spin();
    auto& content = launcher.clips.at(id).content();
    pres.setDisplayedInterval(&content);
    spin(200);
    REQUIRE(&pres.displayedInterval() == &content);
    // The root, the launcher, the clip
    CHECK(barItems(*doc) == 5);

    auto bar = doc->view()->centralViews().navigationWidget();
    QWidget* step{};
    for(auto w : bar->findChildren<QWidget*>())
      if(w->toolTip() == launcher.metadata().getName())
        step = w;
    REQUIRE(step);
    score::test::mouseClick(*step, step->rect().center());
    spin(200);
    CHECK(pres.displayedProcess() == &launcher);
  });
}
#endif

TEST_CASE(
    "A library double-click adds to what is selected in a process shown alone",
    "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& base = score::test::base_interval(*doc);
    auto& js = addProcess(*doc, "Javascript");
    CommandDispatcher<> disp{doc->context().commandStack};
    auto add = new Scenario::Command::AddChildProcess{
        js, keyNamed(*doc, "Scenario"), {}, QPointF{}};
    disp.submit(add);
    auto& scen = safe_cast<Scenario::ProcessModel&>(
        js.asHost()->childProcesses().at(add->processId()));
    Scenario::IntervalModel* box{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      box = &m.createBox(scen, TimeVal::fromMsecs(500), TimeVal::fromMsecs(3000), 0.2);
      m.commit();
    }
    spin();
    const auto inBase = base.processes.size();

    // A scenario hosted by a script: shown alone is the only way to edit it.
    pres.setDisplayedProcess(&scen);
    spin(200);
    REQUIRE(pres.displayedProcess() == &scen);

    // Nothing of it selected: nothing is added out of sight.
    libraryDoubleClick(ctx, *doc, "Automation (float)");
    spin();
    CHECK(base.processes.size() == inBase);
    CHECK(box->processes.size() == 0);

    // One of its boxes selected: the process goes in it.
    doc->context().selectionStack.pushNewSelection(Selection{box});
    spin();
    libraryDoubleClick(ctx, *doc, "Automation (float)");
    spin();
    CHECK(box->processes.size() == 1);
    CHECK(base.processes.size() == inBase);
    REQUIRE(pres.displayedProcess() == &scen);
    pres.goUpALevel();
    spin();

    // A host shown alone: after the selected child, cabled to it.
    auto addChild = new Scenario::Command::AddChildProcess{
        js, keyNamed(*doc, "Javascript"), {}, QPointF{300, 200}};
    disp.submit(addChild);
    auto& child = js.asHost()->childProcesses().at(addChild->processId());
    pres.setDisplayedProcess(&js);
    spin(200);
    REQUIRE(pres.displayedProcess() == &js);
    auto& children = js.asHost()->childProcesses();
    const auto before = children.size();
    REQUIRE(!child.outlets().empty());
    doc->context().selectionStack.pushNewSelection(Selection{&child});
    spin();
    libraryDoubleClick(ctx, *doc, "Javascript");
    spin();
    REQUIRE(children.size() == before + 1);
    CHECK(base.processes.size() == inBase);
    Process::ProcessModel* added{};
    for(auto& c : children)
      if(&c != &child && &c != &scen)
        added = &c;
    REQUIRE(added);
    CHECK(added->position().y() == child.position().y());
    CHECK(added->position().x() > child.position().x());
    CHECK(child.outlets()[0]->cables().size() == 1);

    // The host itself selected, as when it has just been shown: appended.
    doc->context().selectionStack.pushNewSelection(Selection{&js});
    spin();
    libraryDoubleClick(ctx, *doc, "Javascript");
    spin();
    CHECK(children.size() == before + 2);
    CHECK(base.processes.size() == inBase);
  });
}

TEST_CASE(
    "A snippet double-clicked in the library goes in the process shown alone",
    "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& base = score::test::base_interval(*doc);
    const auto kind = keyNamed(*doc, "Javascript");
    CommandDispatcher<> disp{doc->context().commandStack};
    auto& js = addProcess(*doc, "Javascript");
    std::vector<const Process::ProcessModel*> made;
    for(double x : {0., 400.})
    {
      auto add = new Scenario::Command::AddChildProcess{js, kind, {}, QPointF{x, 0.}};
      disp.submit(add);
      made.push_back(&js.asHost()->childProcesses().at(add->processId()));
    }

    JSONReader r;
    r.stream.StartObject();
    Process::copyProcesses(r, made, doc->context());
    r.stream.EndObject();
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto file = Scenario::writeSnippet(r.toByteArray(), dir.path(), "Two", nullptr);
    REQUIRE(file);
    const auto doubleClick = [&] {
      auto panel = ctx.findPanel<Library::ProcessPanel>();
      REQUIRE(panel);
      Library::ProcessData dat;
      dat.key = Library::snippetKey();
      dat.customData = *file;
      panel->processWidget().processView().doubleClicked(dat);
      spin(100);
    };
    auto& stack = doc->commandStack();

    for(const char* name : {"Javascript", "Nodal"})
    {
      INFO(name);
      auto& host = name == QLatin1String{"Nodal"} ? addProcess(*doc, name) : js;
      auto& children = host.asHost()->childProcesses();
      const auto inBase = base.processes.size();
      const auto inHost = children.size();
      const auto undos = stack.undoable().size();
      pres.setDisplayedProcess(&host);
      spin(200);
      REQUIRE(pres.displayedProcess() == &host);
      doubleClick();
      CHECK(children.size() == inHost + 2);
      CHECK(base.processes.size() == inBase);
      CHECK(stack.undoable().size() == undos + 1);
      stack.undo();
      spin();
      CHECK(children.size() == inHost);
      pres.goUpALevel();
      spin();
    }

    // In a scenario: in the box selected, and not in the hidden interval
    auto& scen = safe_cast<Scenario::ProcessModel&>(addProcess(*doc, "Scenario"));
    Scenario::IntervalModel* box{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      box = &m.createBox(scen, TimeVal::fromMsecs(500), TimeVal::fromMsecs(3000), 0.2);
      m.commit();
    }
    const auto inBase = base.processes.size();
    pres.setDisplayedProcess(&scen);
    spin(200);
    REQUIRE(pres.displayedProcess() == &scen);
    doc->context().selectionStack.pushNewSelection(Selection{box});
    spin();
    doubleClick();
    CHECK(box->processes.size() == 2);
    doc->context().selectionStack.pushNewSelection(Selection{&base});
    spin();
    doubleClick();
    CHECK(base.processes.size() == inBase);
    pres.goUpALevel();
    spin();

    // Nowhere to put it
    auto& autom = addProcess(*doc, "Automation (float)");
    pres.setDisplayedProcess(&autom);
    spin(200);
    const auto undos = stack.undoable().size();
    doubleClick();
    CHECK(stack.undoable().size() == undos);
  });
}

TEST_CASE(
    "Delete removes the selected object, not the steps of a layer that kept the focus",
    "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& base = score::test::base_interval(*doc);
    auto& pattern = addProcess(*doc, "Pattern sequencer");
    auto& js = addProcess(*doc, "Javascript");
    spin(200);

    // The actions only answer to the score's view.
    auto& gv = pres.view().view();
    if(!score::test::showAndActivate(*gv.window()))
      SKIP("the window cannot be activated here");
    gv.setFocus();
    REQUIRE(QApplication::focusWidget() == &gv);

    // Its editor has the focus, and steps selected.
    pres.setDisplayedProcess(&pattern);
    spin(200);
    auto layer = pres.focusManager().focusedPresenter();
    REQUIRE(layer);
    REQUIRE(&layer->model() == &pattern);
    Patternist::View* grid{};
    for(auto item : pres.view().scene().items())
      if(auto v = dynamic_cast<Patternist::View*>(item))
        grid = v;
    REQUIRE(grid);
    grid->selectAll();
    REQUIRE(grid->selection().valid());

    // Then another process is selected, in the objects panel.
    const auto jsId = js.id();
    doc->context().selectionStack.pushNewSelection(Selection{&js});
    spin();
    REQUIRE(pres.focusManager().focusedPresenter() == layer);
    gv.setFocus();

    ctx.actions.action<Actions::RemoveElements>().action()->trigger();
    spin();
    CHECK(base.processes.find(jsId) == base.processes.end());
    CHECK(grid->selection().valid());

    // With its own process selected, or nothing, the layer answers.
    doc->context().selectionStack.pushNewSelection(Selection{&pattern});
    spin();
    gv.setFocus();
    const auto patternId = pattern.id();
    ctx.actions.action<Actions::RemoveElements>().action()->trigger();
    spin();
    CHECK(base.processes.find(patternId) != base.processes.end());
    CHECK(pres.displayedProcess() == &pattern);
  });
}

TEST_CASE(
    "A click in a step grid takes the edit actions from what was selected elsewhere",
    "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& pattern = addProcess(*doc, "Pattern sequencer");
    auto& js = addProcess(*doc, "Javascript");
    spin(200);
    pres.setDisplayedProcess(&pattern);
    spin(200);
    Patternist::View* grid{};
    for(auto item : pres.view().scene().items())
      if(auto v = dynamic_cast<Patternist::View*>(item))
        grid = v;
    REQUIRE(grid);
    auto& stack = doc->context().selectionStack;
    stack.pushNewSelection(Selection{&js});
    REQUIRE(!stack.currentSelection().empty());
    for(auto type : {QEvent::GraphicsSceneMousePress, QEvent::GraphicsSceneMouseRelease})
    {
      QGraphicsSceneMouseEvent ev{type};
      ev.setPos({200., 30.});
      ev.setScenePos(grid->mapToScene(ev.pos()));
      ev.setButton(Qt::LeftButton);
      ev.setButtons(Qt::LeftButton);
      grid->scene()->sendEvent(grid, &ev);
    }
    spin();
    CHECK(stack.currentSelection() == Selection{&pattern});
  });
}

TEST_CASE(
    "Another edit ends a drag of velocities in a step grid, and is kept",
    "[integration][ui][gui][gesture]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& pattern = safe_cast<Patternist::ProcessModel&>(
        addProcess(*doc, "Pattern sequencer"));
    auto& stack = doc->commandStack();
    const auto submit = [&](Patternist::Pattern p) {
      CommandDispatcher<>{doc->context().commandStack}.submit(
          new Patternist::UpdatePattern{pattern, 0, std::move(p)});
    };
    auto notes = pattern.patterns()[0];
    for(auto& l : notes.lanes)
      std::ranges::fill(l.pattern, Patternist::Note::Note);
    submit(notes);
    pres.setDisplayedProcess(&pattern);
    spin(200);
    Patternist::View* grid{};
    for(auto item : pres.view().scene().items())
      if(auto v = dynamic_cast<Patternist::View*>(item))
        grid = v;
    REQUIRE(grid);
    const auto send = [&](QEvent::Type type, QPointF pos) {
      QGraphicsSceneMouseEvent ev{type};
      ev.setPos(pos);
      ev.setScenePos(grid->mapToScene(pos));
      ev.setButton(Qt::LeftButton);
      ev.setButtons(Qt::LeftButton);
      grid->scene()->sendEvent(grid, &ev);
    };
    const auto before = pattern.patterns();
    const int index = stack.currentIndex();
    const QPointF from{grid->width() * 0.5, 30.};
    send(QEvent::GraphicsSceneMousePress, from);
    send(QEvent::GraphicsSceneMouseMove, from + QPointF{0., 8.});
    REQUIRE(!(pattern.patterns() == before));
    auto p = pattern.patterns()[0];
    p.lanes[0].params[0].velocity = 0.125f;
    submit(p);
    const auto after = pattern.patterns();
    CHECK(stack.currentIndex() == index + 2);
    send(QEvent::GraphicsSceneMouseMove, from + QPointF{0., 16.});
    send(QEvent::GraphicsSceneMouseRelease, from + QPointF{0., 16.});
    CHECK(pattern.patterns() == after);
    CHECK(stack.currentIndex() == index + 2);
    stack.undo();
    stack.undo();
    CHECK(pattern.patterns() == before);
  });
}

TEST_CASE(
    "Going up from a box of a hosted scenario shows the scenario, then its host",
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
    auto& js = addProcess(*doc, "Javascript");
    CommandDispatcher<> disp{doc->context().commandStack};
    auto add = new Scenario::Command::AddChildProcess{
        js, keyNamed(*doc, "Scenario"), {}, QPointF{}};
    disp.submit(add);
    auto& scen = safe_cast<Scenario::ProcessModel&>(
        js.asHost()->childProcesses().at(add->processId()));
    Scenario::IntervalModel* hosted{};
    Scenario::IntervalModel* plain{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      hosted = &m.createBox(scen, TimeVal::fromMsecs(500), TimeVal::fromMsecs(3000), 0.2);
      plain = &m.createBox(*top, TimeVal::fromMsecs(500), TimeVal::fromMsecs(3000), 0.2);
      m.commit();
    }
    spin();

    // A box of the root scenario: the scenario is not a step, as it shows in
    // its interval.
    pres.setDisplayedInterval(plain);
    spin(100);
    REQUIRE(&pres.displayedInterval() == plain);
    CHECK(barItems(*doc) == 3);
    pres.goUpALevel();
    spin(100);
    CHECK(pres.displayedProcess() == nullptr);
    CHECK(&pres.displayedInterval() == &base);

    // A box of the hosted scenario: root, host, scenario, box.
    pres.setDisplayedInterval(hosted);
    spin(100);
    REQUIRE(&pres.displayedInterval() == hosted);
    CHECK(barItems(*doc) == 7);

    pres.goUpALevel();
    spin(100);
    CHECK(pres.displayedProcess() == &scen);
    CHECK(barItems(*doc) == 5);
    pres.goUpALevel();
    spin(100);
    CHECK(pres.displayedProcess() == &js);
    pres.goUpALevel();
    spin(100);
    CHECK(pres.displayedProcess() == nullptr);
    CHECK(&pres.displayedInterval() == &base);

    // The scenario's step in the bar shows it alone.
    pres.setDisplayedInterval(hosted);
    spin(100);
    auto bar = qobject_cast<Scenario::AddressBarWidget*>(
        doc->view()->centralViews().navigationWidget());
    REQUIRE(bar);
    bar->processSelected(&scen);
    spin(100);
    CHECK(pres.displayedProcess() == &scen);

    // One goes up step by step, the other to an interval.
    const auto text = [&]<typename T>(T*) {
      return ctx.actions.action<T>().action()->text().remove('&');
    };
    CHECK(text((Actions::GoToParent*)nullptr) == "Up one level");
    CHECK(text((Actions::LevelUp*)nullptr) == "Up to the interval");
    pres.setDisplayedInterval(hosted);
    spin(100);
    ctx.actions.action<Actions::LevelUp>().action()->trigger();
    spin(100);
    CHECK(pres.displayedProcess() == nullptr);
    CHECK(&pres.displayedInterval() == &base);
    pres.setDisplayedProcess(&scen);
    spin(100);
    ctx.actions.action<Actions::LevelUp>().action()->trigger();
    spin(100);
    CHECK(pres.displayedProcess() == nullptr);
    CHECK(&pres.displayedInterval() == &base);

    pres.setDisplayedInterval(hosted);
    spin(100);
    auto& gv = pres.view().view();
    if(score::test::showAndActivate(*gv.window()))
    {
      gv.setFocus();
      REQUIRE(QApplication::focusWidget() == &gv);
      ctx.actions.action<Actions::GoToParent>().action()->trigger();
      spin(100);
      CHECK(pres.displayedProcess() == &scen);
    }

    // The scenario removed while shown, and something else shown before the
    // view settles: that stays.
    pres.setDisplayedProcess(&scen);
    spin(100);
    REQUIRE(pres.displayedProcess() == &scen);
    disp.submit(new Scenario::Command::RemoveChildProcess{js, scen});
    pres.setDisplayedInterval(plain);
    spin(200);
    CHECK(pres.displayedProcess() == nullptr);
    CHECK(&pres.displayedInterval() == plain);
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

namespace
{
QString saved(const Scenario::IntervalModel& itv)
{
  JSONReader r;
  r.readFrom(itv);
  return r.toString();
}
}

TEST_CASE(
    "Zooming, scrolling, resizing and dropping in a process shown alone leave its "
    "interval as it was",
    "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& base = score::test::base_interval(*doc);
    auto& autom = addProcess(*doc, "Automation (float)");
    auto& pattern = addProcess(*doc, "Pattern sequencer");
    auto& nodal = addProcess(*doc, "Nodal");
    spin(200);
    base.setZoom(20.);
    base.setMidTime(TimeVal::fromMsecs(1234));
    base.duration.setGuiDuration(base.contentDuration() * 3.);
    REQUIRE(base.fullView().size() > 0);
    const auto before = saved(base);
    const auto commands = doc->commandStack().size();

    auto& gv = pres.view().view();
    auto window = gv.window();
    const auto size = window->size();
    QMimeData mime;
    Mime<Process::ProcessData>::Serializer{mime}.serialize(Process::ProcessData{
        keyNamed(*doc, "Javascript"), QStringLiteral("Javascript"), {}});

    for(Process::ProcessModel* proc : {&autom, &pattern, &nodal})
    {
      INFO(proc->metadata().getName().toStdString());
      pres.setDisplayedProcess(proc);
      spin(200);
      REQUIRE(pres.displayedProcess() == proc);
      // Saved now, the document has the interval's own view.
      CHECK(saved(base) == before);

      const QPointF at = gv.mapToScene(gv.viewport()->rect().center());
      // Shift+wheel, Ctrl+wheel
      gv.verticalZoom(QPointF{0., 15.}, at);
      gv.verticalZoom(QPointF{0., -30.}, at);
      gv.horizontalZoom(QPointF{0., 15.}, at);
      gv.horizontalZoom(QPointF{0., -60.}, at);
      spin(50);
      // The minimap's handles
      pres.view().minimap().modifyHandles(10., 120.);
      spin(50);
      // The scroll bars
      auto hsb = gv.horizontalScrollBar();
      hsb->setValue(hsb->maximum());
      gv.scrolled(-40);
      gv.scrolled(40);
      hsb->setValue(hsb->minimum());
      spin(50);
      // The window
      window->resize(size.width() + 300, size.height() + 60);
      spin(100);
      window->resize(size);
      spin(100);
      // A drop on what is empty, at the bottom of the view
      gv.dropRequested(QPoint{gv.viewport()->width() / 2, gv.viewport()->height() - 2}, &mime);
      spin(100);
      pres.setLargeView();
      spin(50);

      CHECK(pres.displayedProcess() == proc);
      CHECK(doc->commandStack().size() == commands);
      CHECK(saved(base) == before);

      pres.goUpALevel();
      spin(200);
      REQUIRE(pres.displayedProcess() == nullptr);
      CHECK(saved(base) == before);
    }
  });
}

TEST_CASE(
    "A pattern with more lanes than the view is tall scrolls when shown alone",
    "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& pattern
        = safe_cast<Patternist::ProcessModel&>(addProcess(*doc, "Pattern sequencer"));
    pres.view().view().window()->show();
    spin(100);
    pres.setDisplayedProcess(&pattern);
    spin(200);
    REQUIRE(pres.displayedProcess() == &pattern);
    Patternist::View* grid{};
    for(auto item : pres.view().scene().items())
      if(auto v = dynamic_cast<Patternist::View*>(item))
        grid = v;
    REQUIRE(grid);
    auto& gv = pres.view().view();
    auto vsb = gv.verticalScrollBar();

    // A few lanes: the grid fills the view, nothing scrolls.
    const double shown = gv.visibleRect().height();
    REQUIRE(grid->minimumHeight() < shown);
    CHECK(std::abs(grid->height() - shown) <= 2.);
    CHECK(vsb->maximum() == 0);

    // Many: each keeps a height that can be read and clicked.
    auto p = pattern.patterns()[pattern.currentPattern()];
    REQUIRE(!p.lanes.empty());
    while(p.lanes.size() < 100)
    {
      auto lane = p.lanes.front();
      lane.note = 20 + p.lanes.size();
      p.lanes.push_back(lane);
    }
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit<Patternist::UpdatePattern>(pattern, pattern.currentPattern(), p);
    spin(200);
    REQUIRE(grid->minimumHeight() > gv.viewport()->height());
    CHECK(grid->height() >= grid->minimumHeight());
    CHECK(gv.sceneRect().height() >= grid->minimumHeight());
    CHECK(vsb->maximum() > 0);
    CHECK(vsb->isVisible());

    // Shown again, with its lanes already there.
    pres.goUpALevel();
    spin(100);
    pres.setDisplayedProcess(&pattern);
    spin(200);
    grid = nullptr;
    for(auto item : pres.view().scene().items())
      if(auto v = dynamic_cast<Patternist::View*>(item); v && v->isVisible())
        grid = v;
    REQUIRE(grid);
    CHECK(grid->height() >= grid->minimumHeight());
    CHECK(vsb->maximum() > 0);

    // Back to a few: the view no longer scrolls.
    doc->commandStack().undo();
    spin(200);
    CHECK(vsb->maximum() == 0);
    CHECK(std::abs(grid->height() - gv.visibleRect().height()) <= 2.);
  });
}

TEST_CASE(
    "The pattern of the scene that waits for Play is marked",
    "[integration][scenes][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& pattern
        = safe_cast<Patternist::ProcessModel&>(addProcess(*doc, "Pattern sequencer"));
    const CommandDispatcher<> disp{doc->context().commandStack};
    auto patterns = pattern.patterns();
    patterns.resize(2, patterns[0]);
    disp.submit<Patternist::UpdatePatterns>(pattern, patterns);
    auto& itv = score::test::base_interval(*doc);
    for(auto name : {"Verse", "Chorus"})
      disp.submit(new Scenario::Command::AddScene{itv, QString{name}});
    Scenario::toggleFollowsScenes(*pattern.patternSelect, doc->context());
    pres.view().view().window()->resize(1400, 800);
    pres.view().view().window()->show();
    pres.setDisplayedProcess(&pattern);
    spin(200);

    Patternist::View* grid{};
    for(auto item : pres.view().scene().items())
      if(auto v = dynamic_cast<Patternist::View*>(item))
        grid = v;
    REQUIRE(grid);
    const QPointer<Patternist::Editor> editor = findEditor(pres.view().getWidget());
    REQUIRE(editor);
    const auto shot = [&] {
      spin();
      REQUIRE(editor);
      QImage img{
          grid->boundingRect().size().toSize(), QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::black);
      QPainter p{&img};
      grid->paint(&p, nullptr, nullptr);
      p.end();
      return std::pair{img, editor->grab().toImage()};
    };
    const auto before = shot();
    REQUIRE(shot() == before);
    itv.setSceneStatus({.pending = itv.scenes()->scenes[1].id});
    const auto waiting = shot();
    CHECK(waiting.first != before.first);
    CHECK(waiting.second != before.second);
    itv.setSceneStatus({});
    CHECK(shot() == before);
    CHECK(grid->patternRect(0).isEmpty());
    score::test::check_pattern_bank(*editor, pattern, itv, doc->commandStack());
  });
}

TEST_CASE(
    "The play line of an interval that can last longer is where it plays",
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
    Scenario::IntervalModel* box{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      box = &m.createBox(*top, TimeVal::fromMsecs(500), TimeVal::fromMsecs(4500), 0.2);
      m.commit();
    }
    auto& dur = box->duration;
    dur.setRigid(false);
    dur.setMinDuration(dur.defaultDuration() * 0.5);
    dur.setMaxDuration(dur.defaultDuration() * 2.);
    dur.setMaxInfinite(false);
    auto& js = [&]() -> Process::ProcessModel& {
      CommandDispatcher<> disp{doc->context().commandStack};
      const auto key = keyNamed(*doc, "Javascript");
      disp.submit<Scenario::Command::AddOnlyProcessToInterval>(*box, key, QString{}, QPointF{});
      return *box->processes.begin();
    }();
    CommandDispatcher<> disp{doc->context().commandStack};
    auto add = new Scenario::Command::AddChildProcess{
        js, keyNamed(*doc, "Scenario"), {}, QPointF{}};
    disp.submit(add);
    auto& scen = js.asHost()->childProcesses().at(add->processId());
    spin(100);

    auto& gv = pres.view().view();
    auto lineAtNominalEnd = [&] {
      REQUIRE(gv.currentView);
      const auto line = gv.timebarX();
      REQUIRE(line);
      const double end
          = gv.currentView->mapToScene(gv.currentView->defaultWidth(), 0.).x();
      CHECK(std::abs(*line - end) < 1.);
    };

    // The interval, as far in as its nominal duration: half of what it can last.
    pres.setDisplayedInterval(box);
    // A box of nodes opens as nodes
    pres.setNodalMode(false);
    spin(200);
    pres.startTimeBar();
    dur.setPlayPercentage(0.5);
    lineAtNominalEnd();

    // A process it hosts, shown alone, as far in its own time.
    dur.setPlayPercentage(0.1);
    pres.setDisplayedProcess(&scen);
    spin(300);
    REQUIRE(pres.displayedProcess() == &scen);
    pres.startTimeBar();
    js.asHost()->setChildDate(scen, dur.defaultDuration());
    lineAtNominalEnd();
    js.asHost()->setChildDate(scen, std::nullopt);
    pres.stopTimeBar();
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

TEST_CASE(
    "A node let go past the edge of its view does not start a drag",
    "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& js = addProcess(*doc, "Javascript");
    CommandDispatcher<> disp{doc->context().commandStack};
    auto add = new Scenario::Command::AddChildProcess{
        js, keyNamed(*doc, "Javascript"), {}, QPointF{200, 120}};
    disp.submit(add);
    auto& child = js.asHost()->childProcesses().at(add->processId());
    auto& gv = pres.view().view();
    gv.window()->resize(1400, 900);
    gv.window()->show();
    spin(100);
    pres.setDisplayedProcess(&js);
    spin(300);

    Process::NodeItem* node{};
    for(auto item : pres.view().scene().items())
      if(auto n = qgraphicsitem_cast<Process::NodeItem*>(item); n && &n->model() == &child)
        node = n;
    REQUIRE(node);

    auto& vp = *gv.viewport();
    const QRectF box = node->sceneBoundingRect();
    // By its title, right of the buttons
    QPoint grab = gv.mapFromScene(QPointF{box.center().x(), box.top() + 6.});
    while(gv.itemAt(grab) != node && grab.x() < gv.mapFromScene(box.topRight()).x())
      grab.rx()++;
    REQUIRE(gv.itemAt(grab) == node);
    REQUIRE(vp.rect().contains(grab));

    // What a drag that started would leave waiting for its drop
    bool dragged = false;
    QTimer watch;
    QObject::connect(&watch, &QTimer::timeout, [&] {
      if(!vp.findChildren<QDrag*>().empty())
      {
        dragged = true;
        QDrag::cancel();
      }
    });
    watch.start(20);

    using score::test::mouseEvent;
    const QPointF before = child.position();
    mouseEvent(vp, QEvent::MouseButtonPress, grab, Qt::LeftButton, Qt::LeftButton, {});
    const QPoint inside = grab + QPoint{30, 20};
    mouseEvent(vp, QEvent::MouseMove, inside, Qt::NoButton, Qt::LeftButton, {});
    // No move seen on the way out: the button comes up beyond the view.
    const QPoint outside{-40, grab.y()};
    mouseEvent(vp, QEvent::MouseButtonRelease, outside, Qt::LeftButton, Qt::NoButton, {});
    spin(200);
    watch.stop();

    CHECK(!dragged);
    // It goes on with the mouse, over the panels too
    CHECK(child.position() == before + QPointF(outside - grab));
    CHECK(js.asHost()->childProcesses().size() == 1);
  });
}

TEST_CASE(
    "Only processes with something more to show alone offer a full view",
    "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& base = score::test::base_interval(*doc);
    // An effect of controls, as most are
    auto lfo = score::test::add_process(
        *doc, QStringLiteral("0b1b1816-c33e-4796-a16d-5aab27fe600f"), {});
    if(!lfo)
      SKIP("the LFO is not built");
    auto& js = addProcess(*doc, "Javascript");
    auto& nodal = addProcess(*doc, "Nodal");
    auto& pattern = addProcess(*doc, "Pattern sequencer");
    auto& autom = addProcess(*doc, "Automation (float)");
    pres.view().view().window()->show();
    spin(300);

    auto& layers = ctx.interfaces<Process::LayerFactoryList>();
    auto offers = [&](const Process::ProcessModel& proc) {
      auto factory = layers.findDefaultFactory(proc);
      REQUIRE(factory);
      return factory->hasFullView(proc);
    };
    CHECK(!offers(*lfo));
    // Hosts, editors, and what has a time axis
    CHECK(offers(js));
    CHECK(offers(nodal));
    CHECK(offers(pattern));
    CHECK(offers(autom));
    for(auto& p : base.processes)
      if(qobject_cast<Scenario::ProcessModel*>(&p))
        CHECK(offers(p));

    // Beside the title of their nodes, while it is pointed at
    auto fullViewButtons = [&](const Process::ProcessModel& proc) {
      int n = 0;
      for(auto item : pres.view().scene().items())
        if(auto node = qgraphicsitem_cast<Process::NodeItem*>(item);
           node && &node->model() == &proc)
          for(auto child : node->childItems())
            if(dynamic_cast<Process::TitleZone*>(child))
              for(auto icon : child->childItems())
                if(auto b = dynamic_cast<score::QGraphicsPixmapButton*>(icon);
                   b && b->toolTip().startsWith("Full view"))
                  n++;
      return n;
    };
    CHECK(fullViewButtons(*lfo) == 0);
    CHECK(fullViewButtons(js) == 1);
    CHECK(fullViewButtons(pattern) == 1);

    // Asked for anyway, by a script: the view stays as it is.
    pres.setDisplayedProcess(lfo);
    spin(200);
    CHECK(pres.displayedProcess() == nullptr);
    CHECK(fullView(pres));
  });
}

namespace
{
//! Drawn in the view, and there to be used. In a slot which shows nodes, the
//! ports can be scrolled out of it.
bool showsPort(Scenario::ScenarioDocumentPresenter& pres, const Process::Port& port)
{
  const auto& ports = pres.context().dataflow.ports();
  const auto it = ports.find(&port);
  if(it == ports.end() || !it->second)
    return false;
  const auto& item = *it->second;
  if(!item.isVisible() || !item.isEnabled() || item.scene() != &pres.view().scene())
    return false;
  if(qobject_cast<const Process::ProcessModel*>(port.parent())->flags()
     & Process::ProcessFlags::TimeIndependent)
    return true;
  const auto center = item.mapToScene(item.shape().boundingRect().center());
  return pres.view().scene().items(center).contains(const_cast<Dataflow::PortItem*>(&item));
}
}

TEST_CASE(
    "The outlets of a process are there when it is alone, and back in its slot",
    "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    std::vector<const char*> names{
        "Pattern sequencer", "Sound file", "Automation (float)", "Step sequencer"};
#if defined(SCORE_TEST_HAS_FX)
    names.push_back("Effect sequencer");
#endif
#if defined(SCORE_TEST_HAS_CLIPS)
    names.push_back("Track");
    names.push_back("Clip launcher");
#endif
    for(const char* name : names)
    {
      INFO(name);
      auto doc = score::test::new_document(ctx);
      auto& pres = presenterOf(*doc);
      auto& base = score::test::base_interval(*doc);
      auto& scenario = static_cast<Scenario::ProcessModel&>(addProcess(*doc, "Scenario"));
      CommandDispatcher<> disp{doc->context().commandStack};
      auto create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
          scenario, scenario.startEvent().states().front(), TimeVal::fromMsecs(4000), 0.2,
          false};
      disp.submit(create);
      auto& box = scenario.intervals.at(create->createdInterval());
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto proc = m.createProcessInNewSlot(box, keyNamed(*doc, name), {});
      auto after = m.createProcessInNewSlot(
          box, keyNamed(*doc, "Nodal"), {});
      m.commit();
      REQUIRE(proc);
      REQUIRE(after);
#if defined(SCORE_TEST_HAS_FX)
      // It gets its ports with its lanes: an audio filter
      if(auto sequencer = qobject_cast<EffectSequencer::Model*>(proc))
        REQUIRE(EffectSequencer::addLane(
            *sequencer, -1,
            UuidKey<Process::ProcessModel>::fromString(
                QStringLiteral("13e1f4b0-1c2c-40e6-93ad-dfc91aac5335")),
            {}, doc->context()));
#endif
      // The view of the scenario cuts what is taller
      box.setSlotHeight({0, Scenario::Slot::SmallView}, 60.);
#if defined(SCORE_TEST_HAS_CLIPS)
      if(auto launcher = qobject_cast<Clips::Launcher::Model*>(proc))
      {
        Clips::EditBuilder edit{doc->context()};
        const Id<Clips::Lane> lane{1};
        edit.setLanes(*launcher, {Clips::Lane{.id = lane, .name = "A"}});
        edit.addOutlet(*launcher, lane, Process::PortType::Audio);
        disp.submit(new Clips::Command::EditLanes{edit.finish()});
      }
#endif
      // That of a track comes with its clips.
      if(proc->outlets().empty() && proc->userPorts())
        disp.submit(proc->userPorts()->makeAdd(false, Process::PortType::Audio, {}));
      REQUIRE(!proc->outlets().empty());
      auto& outlet = *proc->outlets().front();
      auto& dm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
      const bool wired = outlet.type() == Process::PortType::Audio;
      if(wired)
        disp.submit<Dataflow::CreateCable>(
            dm, getStrongId(dm.cables), Process::CableType::ImmediateGlutton,
            outlet, *after->inlets().front());
      spin(200);

      const auto factory
          = ctx.interfaces<Process::LayerFactoryList>().findDefaultFactory(*proc);
      const auto inSlot = [&](const char* where) {
        spin(100);
        INFO(where);
        CHECK(showsPort(pres, outlet));
        if(!wired)
          return;
        // A lane has cables as well
        REQUIRE(outlet.cables().size() == 1);
        const auto& cables = pres.context().dataflow.cables();
        const auto it = cables.find(&outlet.cables()[0].find(doc->context()));
        REQUIRE(it != cables.end());
        const auto cable = it->second;
        REQUIRE(cable);
        CHECK(cable->isVisible());
        CHECK(cable->source() == pres.context().dataflow.ports().at(&outlet));
        CHECK(cable->target());
      };
      const auto alone = [&](const char* where) {
        spin(100);
        INFO(where);
        REQUIRE(pres.displayedProcess() == proc);
        // An editor has no slot
        if(factory->fullViewIsTemporal(*proc))
          CHECK(showsPort(pres, outlet));
      };
      inSlot("in its box");
      pres.setDisplayedProcess(proc);
      alone("alone");
      pres.goUpALevel();
      inSlot("in the full view of its box");
      pres.setDisplayedProcess(proc);
      alone("alone again");
      pres.setDisplayedInterval(&base);
      inSlot("back in its box");
      pres.setDisplayedInterval(&box);
      pres.setNodalMode(true);
      inSlot("as a node");
      pres.setDisplayedProcess(proc);
      alone("alone from its node");
      pres.goUpALevel();
      inSlot("back as a node");
      pres.setNodalMode(false);
      inSlot("back in its slot");
    }
  });
}

namespace
{
struct PaintedRegion : QObject
{
  QRegion region;
  int count{};
  bool eventFilter(QObject*, QEvent* e) override
  {
    if(e->type() == QEvent::Paint)
    {
      region |= static_cast<QPaintEvent*>(e)->region();
      count++;
    }
    return false;
  }
};
}

TEST_CASE("the play line only has its own place painted", "[integration][fullview][paint]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    // With OpenGL everything is painted at each frame
    const_cast<score::ApplicationSettings&>(ctx.applicationSettings).opengl = false;
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& gv = pres.view().view();
    auto& dur = pres.displayedInterval().duration;
    gv.window()->show();
    pres.startTimeBar();
    dur.setPlayPercentage(0.0001);
    spin(300);
    REQUIRE(gv.timebarX());

    PaintedRegion painted;
    gv.viewport()->installEventFilter(&painted);
    spin(200);
    CHECK(painted.count == 0);

    const auto column = [&] { return gv.mapFromScene(QPointF{*gv.timebarX(), 0.}).x(); };
    const int before = column();
    dur.setPlayPercentage(0.02);
    const int after = column();
    REQUIRE(gv.viewport()->rect().contains(before, 10));
    REQUIRE(gv.viewport()->rect().contains(after, 10));
    REQUIRE(after - before > 10);
    spin(200);
    const int bottom = gv.viewport()->height() - 5;
    CHECK(painted.region.contains(QPoint{before, bottom}));
    CHECK(painted.region.contains(QPoint{after, bottom}));
    CHECK_FALSE(painted.region.contains(QPoint{(before + after) / 2, bottom}));

    // Without a line
    pres.setNodalMode(true);
    spin(300);
    painted.region = {};
    painted.count = 0;
    dur.setPlayPercentage(0.03);
    spin(200);
    CHECK_FALSE(painted.region.contains(QPoint{gv.viewport()->width() / 2, bottom}));
    pres.stopTimeBar();
    gv.viewport()->removeEventFilter(&painted);
  });
}

namespace
{
//! What right-clicking the view at `scenePos` offers
QStringList menuAt(Scenario::ScenarioDocumentPresenter& pres, QPointF scenePos)
{
  QStringList res;
  auto& gv = pres.view().view();
  const QPoint pt = gv.mapFromScene(scenePos);
  QTimer::singleShot(50, [&] {
    if(auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget()))
    {
      for(auto act : menu->actions())
        if(!act->isSeparator())
          res.push_back(act->text());
      menu->close();
    }
  });
  QContextMenuEvent ev{
      QContextMenuEvent::Mouse, pt, gv.viewport()->mapToGlobal(pt)};
  QApplication::sendEvent(gv.viewport(), &ev);
  spin(150);
  return res;
}

void escape(Scenario::ScenarioDocumentPresenter& pres)
{
  QKeyEvent press{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
  QApplication::sendEvent(&pres.view().view(), &press);
  QKeyEvent release{QEvent::KeyRelease, Qt::Key_Escape, Qt::NoModifier};
  QApplication::sendEvent(&pres.view().view(), &release);
  spin(100);
}
}

TEST_CASE(
    "A host shown alone has the tools and the menu of the nodes of an interval",
    "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    if(!score::test::popups_open_on_synthesized_input())
      SKIP("Wayland maps a popup only for a client the compositor sent input to");
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    for(const char* kind : {"Javascript", "Nodal"})
    {
      INFO(kind);
      auto& host = addProcess(*doc, kind);
      CommandDispatcher<> disp{doc->context().commandStack};
      // Far from the origin, and further apart than the view is wide
      for(const QPointF pos : {QPointF{2000., 1500.}, QPointF{6000., 3000.}})
        disp.submit(new Scenario::Command::AddChildProcess{
            host, keyNamed(*doc, "Javascript"), {}, pos});
      pres.setDisplayedProcess(&host);
      spin(300);
      auto view = hostViewOf(pres);
      REQUIRE(view);
      auto canvas = pres.nodeCanvas();
      REQUIRE(canvas);
      CHECK(&canvas->nodeContainer() == view->content());

      // Opens with all of its nodes in sight
      const QRectF room = view->mapRectToScene(view->contentRect());
      REQUIRE(canvas->nodeItems().size() == 2);
      for(auto node : canvas->nodeItems())
        CHECK(room.contains(node->sceneBoundingRect().center()));

      // The buttons
      const auto undos = doc->commandStack().undoable().size();
      auto& zoomTools = pres.view().zoomTools();
      CHECK(!zoomTools.isHidden());
      // In the document's tools only
      CHECK(ossia::none_of(pres.view().scene().items(), [](QGraphicsItem* item) {
        return dynamic_cast<score::ZoomItem*>(item) && item->isVisible();
      }));
      int shown = 0;
      for(auto act : zoomTools.actions())
        shown += act->isVisible() && !act->isSeparator();
      const double fitted = canvas->zoom();
      const QRectF before = view->contentRect(), nodesBefore = canvas->enclosingRect();
      pres.view().keyboardZoom(1);
      CHECK(canvas->zoom() > fitted);
      pres.recenter();
      INFO(before.width() << "x" << before.height() << " then "
                          << view->contentRect().width() << "x"
                          << view->contentRect().height() << "; nodes "
                          << nodesBefore.width() << "x" << nodesBefore.height() << " then "
                          << canvas->enclosingRect().width() << "x"
                          << canvas->enclosingRect().height() << "; zoom " << fitted
                          << " then " << canvas->zoom());
      CHECK(std::abs(canvas->zoom() - fitted) < 0.01);
      CHECK(doc->commandStack().undoable().size() == undos);
      CHECK(ossia::any_of(pres.view().view().findChildren<QWidget*>(), [](QWidget* w) {
        return dynamic_cast<Scenario::NodalOverview*>(w);
      }));

      // The menu, on the background
      const auto background
          = view->mapToScene(view->contentRect().bottomLeft() + QPointF{20., -20.});
      doc->context().selectionStack.deselect();
      auto ofHost = menuAt(pres, background);
      CHECK(!ofHost.empty());

      pres.goUpALevel();
      spin(100);
      pres.setNodalMode(true);
      spin(200);
      int ofInterval = 0;
      for(auto act : zoomTools.actions())
        ofInterval += act->isVisible() && !act->isSeparator();
      CHECK(shown == ofInterval);
      auto nodal = pres.nodeCanvas();
      REQUIRE(nodal);
      auto& gv = pres.view().view();
      doc->context().selectionStack.deselect();
      auto expected
          = menuAt(pres, gv.mapToScene(QPoint{20, gv.viewport()->height() - 40}));
      INFO(ofHost.join(", ").toStdString());
      INFO(expected.join(", ").toStdString());
      // Recording makes an interval's processes
      expected.removeIf([](const QString& t) { return t.contains("Record"); });
      CHECK(ofHost == expected);
      pres.setNodalMode(false);
      spin(100);
    }
  });
}

TEST_CASE("A snippet goes in the host shown alone", "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& js = addProcess(*doc, "Javascript");
    const auto kind = keyNamed(*doc, "Javascript");
    CommandDispatcher<> disp{doc->context().commandStack};
    std::vector<Process::ProcessModel*> made;
    for(double x : {0., 400.})
    {
      auto add = new Scenario::Command::AddChildProcess{js, kind, {}, QPointF{x, 0.}};
      disp.submit(add);
      made.push_back(&js.asHost()->childProcesses().at(add->processId()));
    }
    auto& dm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    disp.submit<Dataflow::CreateCable>(
        dm, getStrongId(dm.cables), Process::CableType::ImmediateGlutton,
        *made[0]->outlets()[0], *made[1]->inlets()[0]);

    JSONReader r;
    r.stream.StartObject();
    Process::copyProcesses(
        r, std::vector<const Process::ProcessModel*>{made[0], made[1]}, doc->context());
    r.stream.EndObject();
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto file = Scenario::writeSnippet(r.toByteArray(), dir.path(), "Two", nullptr);
    REQUIRE(file);

    auto& stack = doc->commandStack();
    const auto undos = stack.undoable().size();
    REQUIRE(Scenario::insertSnippetInHost(
        doc->context(), js, QPointF{1000., 1000.}, *file));
    CHECK(stack.undoable().size() == undos + 1);
    auto& children = js.asHost()->childProcesses();
    CHECK(children.size() == 4);
    REQUIRE(dm.cables.size() == 2);
    // The copies are wired to each other, not to what was copied
    int between = 0;
    for(const Process::Cable& cable : dm.cables)
    {
      auto src = Process::parentProcess(&cable.source().find(doc->context()));
      auto snk = Process::parentProcess(&cable.sink().find(doc->context()));
      between += !ossia::contains(made, src) && !ossia::contains(made, snk) && src != snk;
    }
    CHECK(between == 1);
    stack.undo();
    CHECK(children.size() == 2);
    CHECK(dm.cables.size() == 1);
    stack.redo();
    CHECK(children.size() == 4);
    CHECK(dm.cables.size() == 2);
  });
}

TEST_CASE(
    "The names of the ports of a host shown alone are beside them, away from the nodes",
    "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& js = addProcess(*doc, "Javascript");
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Scenario::Command::AddChildProcess{
            js, keyNamed(*doc, "Javascript"), {}, QPointF{}});
    pres.setDisplayedProcess(&js);
    spin(300);
    auto view = hostViewOf(pres);
    REQUIRE(view);

    std::vector<Dataflow::PortItem*> ports;
    std::vector<QRectF> names;
    for(auto item : view->childItems())
    {
      if(auto port = qgraphicsitem_cast<Dataflow::PortItem*>(item))
        ports.push_back(port);
      else if(auto text = dynamic_cast<score::SimpleTextItem*>(item))
        names.push_back(text->mapRectToParent(text->boundingRect()));
    }
    REQUIRE(names.size() >= 2);
    REQUIRE(ports.size() == names.size());
    const QRectF nodes = view->contentRect();
    CHECK(nodes.width() > view->width() / 2.);
    for(const auto& name : names)
    {
      CHECK(!name.intersects(nodes));
      CHECK(ossia::any_of(ports, [&](Dataflow::PortItem* port) {
        const auto circle = port->mapRectToParent(port->drawnRect());
        return std::abs(circle.center().y() - name.center().y()) <= 1.
               && !circle.intersects(name);
      }));
    }

    // Panned under them, a node is not drawn there, nor clicked
    auto canvas = pres.nodeCanvas();
    REQUIRE(canvas);
    REQUIRE(canvas->nodeItems().size() == 1);
    auto node = canvas->nodeItems().front();
    const QPointF name = view->mapToScene(names.front().center());
    canvas->panBy(name - node->sceneBoundingRect().center());
    CHECK(node->sceneBoundingRect().contains(name));
    for(auto item : pres.view().scene().items(name))
      CHECK(!node->isAncestorOf(item));
  });
}

TEST_CASE("A full view shows the way back, and Escape takes it", "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& base = score::test::base_interval(*doc);
    // Wide enough for the address
    doc->view()->widget()->window()->resize(1600, 900);
    auto back = qobject_cast<QToolButton*>(doc->view()->centralViews().backWidget());
    REQUIRE(back);
    // Nothing holds the root
    CHECK(back->isHidden());

    std::vector<Process::ProcessModel*> procs;
    for(const char* kind :
        {"Nodal", "Javascript", "Automation (float)", "Pattern sequencer"})
      procs.push_back(&addProcess(*doc, kind));
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Scenario::Command::AddChildProcess{
            *procs[0], keyNamed(*doc, "Javascript"), {}, QPointF{}});
    spin(100);
    auto& child = *procs[0]->asHost()->childProcesses().begin();

    for(auto proc : procs)
    {
      INFO(proc->prettyShortName().toStdString());
      pres.setDisplayedProcess(proc);
      spin(200);
      REQUIRE(pres.displayedProcess() == proc);
      CHECK(!back->isHidden());
      CHECK(!back->icon().isNull());
      if(proc == procs.front())
      {
        // As high as the capital that starts the address beside it
        auto nav = doc->view()->centralViews().navigationWidget();
        auto bar = back->parentWidget();
        REQUIRE(nav);
        const QImage img = bar->grab().toImage();
        const auto centre = [&](QRect in) {
          const double s = img.devicePixelRatio();
          int first = -1, last = -1;
          for(int y = in.top() * s; y < (in.bottom() + 1) * s; y++)
            for(int x = in.left() * s; x < (in.right() + 1) * s; x++)
              if(std::abs(qGray(img.pixel(x, y)) - qGray(img.pixel(in.left() * s, y))) > 80)
              {
                first = first < 0 ? y : first;
                last = y;
              }
          REQUIRE(first >= 0);
          return (first + last) / 2. / s;
        };
        const QRect arrow = back->geometry();
        const QRect letter{nav->x(), arrow.y(), 14, arrow.height()};
        CHECK(std::abs(centre(arrow) - centre(letter)) <= 1.);
      }
      CHECK(back->statusTip().startsWith("Back\n"));
      back->click();
      spin(100);
      CHECK(pres.displayedProcess() == nullptr);
      CHECK(&pres.displayedInterval() == &base);
      CHECK(back->isHidden());

      pres.setDisplayedProcess(proc);
      spin(200);
      REQUIRE(pres.displayedProcess() == proc);
      escape(pres);
      CHECK(pres.displayedProcess() == nullptr);
    }

    // What is selected goes first
    pres.setDisplayedProcess(procs[0]);
    spin(200);
    doc->context().selectionStack.pushNewSelection({&child});
    spin();
    escape(pres);
    CHECK(pres.displayedProcess() == procs[0]);
    CHECK(!child.selection.get());
    escape(pres);
    CHECK(pres.displayedProcess() == nullptr);

    // So does a drag
    pres.setDisplayedProcess(procs[0]);
    spin(200);
    {
      auto view = hostViewOf(pres);
      REQUIRE(view);
      auto& gv = pres.view().view();
      const QPoint at = gv.mapFromScene(
          view->mapToScene(view->contentRect().bottomLeft() + QPointF{30., -30.}));
      using score::test::mouseEvent;
      mouseEvent(
          *gv.viewport(), QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton,
          {});
      escape(pres);
      CHECK(pres.displayedProcess() == procs[0]);
      mouseEvent(
          *gv.viewport(), QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton,
          {});
      spin();
      escape(pres);
      CHECK(pres.displayedProcess() == nullptr);
    }

    // The steps selected in a pattern
    pres.setDisplayedProcess(procs[3]);
    spin(200);
    pres.selectAll();
    escape(pres);
    CHECK(pres.displayedProcess() == procs[3]);
    escape(pres);
    CHECK(pres.displayedProcess() == nullptr);

    // In a slot's header, the button of the full view is the way back
    const auto headerTips = [&] {
      QStringList tips;
      for(auto item : pres.view().scene().items())
        if(auto btn = dynamic_cast<score::QGraphicsPixmapButton*>(item))
          tips.push_back(btn->toolTip().section('\n', 0, 0));
      return tips;
    };
    CHECK(headerTips().contains("Full view"));
    CHECK(!headerTips().contains("Back"));
    pres.setDisplayedProcess(procs[2]);
    spin(200);
    CHECK(!headerTips().contains("Full view"));
    CHECK(headerTips().contains("Back"));
  });
}

TEST_CASE("Escape leaves a sub-interval when there is nothing to cancel", "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& base = score::test::base_interval(*doc);
    auto& stack = doc->context().selectionStack;
    auto& tools
        = ctx.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>().editionSettings();

    auto& scenario = static_cast<Scenario::ProcessModel&>(addProcess(*doc, "Scenario"));
    CommandDispatcher<> disp{doc->context().commandStack};
    auto create = new Scenario::Command::CreateInterval_State_Event_TimeSync{
        scenario, scenario.startEvent().states().front(), TimeVal::fromMsecs(4000), 0.2,
        false};
    disp.submit(create);
    auto& box = scenario.intervals.at(create->createdInterval());
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto inner = m.createProcessInNewSlot(box, keyNamed(*doc, "Scenario"), {});
    m.commit();
    REQUIRE(inner);
    spin(100);

    // At the root, whatever is selected
    for(int i = 0; i < 3; i++)
      escape(pres);
    CHECK(&pres.displayedInterval() == &base);

    const auto enter = [&] {
      pres.setDisplayedInterval(&box);
      spin(200);
      REQUIRE(&pres.displayedInterval() == &box);
      stack.pushNewSelection({});
      spin();
    };
    const auto stays = [&] {
      escape(pres);
      return &pres.displayedInterval() == &box;
    };
    const auto leaves = [&] {
      escape(pres);
      return &pres.displayedInterval() == &base && !pres.displayedProcess();
    };

    enter();
    CHECK(leaves());

    enter();
    stack.pushNewSelection({&box});
    spin();
    CHECK(leaves());

    enter();
    stack.pushNewSelection({inner});
    spin();
    CHECK(stays());
    CHECK(!inner->selection.get());
    CHECK(leaves());

    enter();
    tools.setTool(Scenario::Tool::Create);
    CHECK(stays());
    CHECK(tools.tool() == Scenario::Tool::Select);
    CHECK(leaves());

    // A drag
    enter();
    {
      auto& gv = pres.view().view();
      Process::LayerView* layer{};
      for(auto item : pres.view().scene().items())
        if(auto v = dynamic_cast<Process::LayerView*>(item); v && v->isVisible())
          layer = v;
      REQUIRE(layer);
      const QPoint at = gv.mapFromScene(layer->mapToScene(QPointF{120., 40.}));
      using score::test::mouseEvent;
      mouseEvent(
          *gv.viewport(), QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton,
          {});
      CHECK(stays());
      mouseEvent(
          *gv.viewport(), QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton,
          {});
      spin();
      stack.pushNewSelection({});
      spin();
      CHECK(leaves());
    }

    // A text
    enter();
    {
      auto text = new QGraphicsTextItem{"name"};
      text->setTextInteractionFlags(Qt::TextEditorInteraction);
      pres.view().scene().addItem(text);
      text->setFocus();
      REQUIRE(pres.view().scene().focusItem() == text);
      CHECK(stays());
      delete text;
      CHECK(leaves());
    }
  });
}

TEST_CASE("What is dropped on a host shown alone is where it was dropped", "[integration][ui][gui][drop]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& js = addProcess(*doc, "Javascript");
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Scenario::Command::AddChildProcess{
            js, keyNamed(*doc, "Javascript"), {}, QPointF{}});
    auto& children = js.asHost()->childProcesses();
    const auto own = js.savePreset().toJson();
    auto preset = addProcess(*doc, "Nodal").savePreset();
    preset.name = "Mine";

    pres.setDisplayedProcess(&js);
    spin(300);
    auto view = hostViewOf(pres);
    REQUIRE(view);
    auto canvas = pres.nodeCanvas();
    REQUIRE(canvas);

    QMimeData process, saved;
    {
      Mime<Process::ProcessData>::Serializer s{process};
      s.serialize({keyNamed(*doc, "Javascript"), "Javascript", {}});
      saved.setData(score::mime::processpreset(), preset.toJson());
    }
    int named = 0;
    const auto drop = [&](const QMimeData* mime, QPointF pos) {
      QGraphicsSceneDragDropEvent ev{QEvent::GraphicsSceneDrop};
      ev.setPos(pos);
      ev.setScenePos(view->mapToScene(pos));
      ev.setMimeData(mime);
      ev.setPossibleActions(Qt::CopyAction);
      ev.setProposedAction(Qt::CopyAction);
      ev.setDropAction(Qt::CopyAction);
      view->scene()->sendEvent(view, &ev);
      spin(200);
    };
    for(const auto* mime : {&process, &saved})
    {
      const auto n = children.size();
      const QPointF pos
          = view->contentRect().bottomRight() - QPointF{60. + 200. * named, 60.};
      const QPointF scenePos = view->mapToScene(pos);
      const QPointF nodePos = view->content()->mapFromScene(scenePos);
      drop(mime, pos);

      REQUIRE(children.size() == n + 1);
      const auto sel = doc->context().selectionStack.currentSelection();
      REQUIRE(sel.size() == 1);
      auto added = qobject_cast<Process::ProcessModel*>(sel.at(0).data());
      REQUIRE(added);
      CHECK(added->parent() == &js);
      CHECK(QLineF{added->position(), nodePos}.length() < 0.01);
      // The view does not go elsewhere under it
      CHECK(QLineF{view->content()->mapToScene(added->position()), scenePos}.length() < 1.);
      if(mime == &saved)
        CHECK(added->metadata().getName() == "Mine");
      named++;
    }

    // One of its own kind goes there too
    QMimeData mine;
    mine.setData(score::mime::processpreset(), own);
    auto& stack = doc->commandStack();
    const auto before = stack.currentIndex();
    REQUIRE(children.size() == 3);
    drop(&mine, view->contentRect().bottomRight() - QPointF{60., 60.});
    CHECK(stack.currentIndex() == before + 1);
    CHECK(pres.displayedProcess() == &js);
    CHECK(children.size() == 4);
    stack.undo();
    spin(100);
    CHECK(children.size() == 3);
  });
}

TEST_CASE("The lane panel of the pattern sequencer leaves room for the steps", "[integration][ui][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& pres = presenterOf(*doc);
    auto& pattern = addProcess(*doc, "Pattern sequencer");
    spin();
    pres.setDisplayedProcess(&pattern);
    spin(200);
    auto widget = pres.view().getWidget();
    auto editor = findEditor(widget);
    REQUIRE(editor);
    auto panel = editor->lanePanel();
    REQUIRE(panel);
    widget->window()->show();
    spin(100);
    const auto show = [&](int width) {
      editor->setFixedWidth(width);
      spin(100);
      REQUIRE(editor->width() == width);
    };
    const auto button = [&] {
      auto b = editor->findChild<QToolButton*>("ShowLanePanel");
      REQUIRE(b);
      return b;
    };

    show(1000);
    CHECK(panel->isVisible());
    CHECK(panel->width() == 190);
    CHECK(button()->isHidden());

    show(480);
    CHECK(panel->isHidden());
    REQUIRE(button()->isVisible());
    CHECK(widget->rect().contains(QRect{button()->mapTo(widget, QPoint{}), button()->size()}));
    button()->click();
    spin(50);
    CHECK(panel->isVisible());
    button()->click();
    spin(50);
    CHECK(panel->isHidden());

    show(1000);
    CHECK(panel->isVisible());
    CHECK(button()->isHidden());

    // In a window that is too small for both
    show(340);
    REQUIRE(button()->isVisible());
    const auto least = [&] { return editor->minimumSizeHint().width(); };
    const int before = least();
    button()->click();
    CHECK(panel->isVisible());
    CHECK(least() - panel->width() >= 200);
    button()->click();
    CHECK(least() == before);
  });
}

TEST_CASE("A state that is selected already is shown so when its box is opened", "[integration][ui][gui][select]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto& scenar = score::test::base_scenario(*doc);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto [t, e, st] = m.createDot(scenar, {TimeVal::fromMsecs(1000), 0.2});
    auto& box = m.createIntervalAfter(scenar, st.id(), {TimeVal::fromMsecs(5000), 0.2});
    m.commit();
    auto& pres = presenterOf(*doc);
    auto& around = pres.displayedInterval();
    auto& selection = doc->context().selectionStack;
    const auto dot = [&](const Scenario::StateModel& state) {
      for(auto item : pres.view().scene().items())
        if(auto v = dynamic_cast<Scenario::StateView*>(item);
           v && &v->presenter().model() == &state)
          return v->boundingRect().width();
      FAIL("no state");
      return 0.;
    };
    for(auto* state : {&scenar.states.at(box.startState()), &scenar.states.at(box.endState())})
    {
      selection.pushNewSelection({&around});
      pres.setDisplayedInterval(&box);
      spin(100);
      const auto rest = dot(*state);
      selection.pushNewSelection(Selection{state});
      spin(20);
      const auto selected = dot(*state);
      REQUIRE(selected > rest);

      pres.setDisplayedInterval(&around);
      spin(100);
      selection.pushNewSelection(Selection{state});
      pres.setDisplayedInterval(&box);
      selection.pushNewSelection(Selection{state});
      spin(100);
      REQUIRE(state->selection.get());
      CHECK(dot(*state) == selected);
      pres.setDisplayedInterval(&around);
      spin(100);
    }
  });
}
