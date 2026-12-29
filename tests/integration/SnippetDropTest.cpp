// A snippet of the library dragged to a scenario, a box or what holds processes: added,
// or with Ctrl what is asked.

#include <Library/LibraryInterface.hpp>
#include <Library/LibrarySettings.hpp>
#include <Library/Panel/LibraryPanelDelegate.hpp>
#include <Library/ProcessTreeView.hpp>
#include <Library/ProcessWidget.hpp>
#include <Library/Snippet.hpp>

#include <Effect/EffectLayer.hpp>
#include <Process/Dataflow/CableItem.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <Scenario/Application/Menus/ScenarioCopy.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateStateMacro.hpp>
#include <Scenario/Document/Interval/FullView/NodeCanvas.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Document/State/StatePresenter.hpp>
#include <Scenario/Library/SlotLibraryHandler.hpp>
#include <Scenario/Library/Snippets.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>
#include <Scenario/Process/ScenarioView.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/tools/FilePath.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QDropEvent>
#include <QFile>
#include <QMimeData>
#include <QMouseEvent>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUrl>

#include <functional>
#include <utility>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Box.hpp>
#include <score_test/Document.hpp>
#include <score_test/DropChooser.hpp>
#include <score_test/Events.hpp>
#include <score_test/Platform.hpp>
#include <score_test/Process.hpp>

namespace
{
using score::test::settle;
const UuidKey<Process::ProcessModel> automation{"d2a67bd8-5d3f-404e-b6e9-e350cf2a833f"};
const UuidKey<Process::ProcessModel> nodal_key{"f5678806-c431-45c5-ae3a-fae5183380fb"};

struct Fixture
{
  score::Document& doc;
  Scenario::ProcessModel& scenario{score::test::base_scenario(doc)};
  Scenario::ScenarioDocumentPresenter& pres{
      *score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(doc)};
  QGraphicsView& gv{pres.view().view()};
  QTemporaryDir dir;
  QMimeData mime;

  explicit Fixture(score::Document& d)
      : doc{d}
  {
    gv.window()->resize(1400, 900);
    settle();
  }

  Scenario::IntervalModel& box(double y, int processes)
  {
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
    auto& from = m.createState(scenario, scenario.startEvent().id(), y);
    auto& itv = m.createIntervalAfter(scenario, from.id(), {TimeVal::fromMsecs(4000), y});
    for(int i = 0; i < processes; i++)
      REQUIRE(m.createProcessInNewSlot(itv, automation, {}));
    m.showRack(itv);
    m.commit();
    settle();
    return itv;
  }

  //! A box with two processes, saved in the library
  void snippet()
  {
    auto& itv = box(0.8, 2);
    itv.selection.set(true);
    JSONReader r;
    Scenario::copySelectedScenarioElements(r, scenario);
    itv.selection.set(false);
    const auto file
        = Scenario::writeSnippet(r.toByteArray(), dir.path(), "Two", nullptr);
    REQUIRE(file);
    doc.commandStack().undo();
    settle();
    mime.setUrls({QUrl::fromLocalFile(*file)});
  }

  const Scenario::ScenarioPresenter& presenter() const
  {
    const Scenario::ScenarioPresenter* sp{};
    for(auto* item : gv.scene()->items())
      if(item->type() == Scenario::ScenarioView::Type)
        if(auto p = static_cast<const Scenario::ScenarioView*>(item)->presenter();
           p && &p->model() == &scenario)
          sp = p;
    REQUIRE(sp);
    return *sp;
  }

  QPointF timelinePoint() const
  {
    const auto& view = presenter().view();
    return view.mapToScene(
        {view.boundingRect().width() * 0.7, view.boundingRect().height() * 0.8});
  }

  void drop(QPointF scenePos)
  {
    const auto at = gv.mapFromScene(scenePos);
    QDragEnterEvent enter{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(gv.viewport(), &enter);
    QDragMoveEvent move{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(gv.viewport(), &move);
    QDropEvent ev{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
    QApplication::sendEvent(gv.viewport(), &ev);
    score::test::run_events_for(100);
  }

  //! Without Ctrl nothing is asked; with it, each entry, and none of them
  template <typename Count>
  void check(QPointF at, const QStringList& entries, int before, int added, Count count)
  {
    REQUIRE(count() == before);
    auto& stack = doc.commandStack();
    const auto undone = [&](int steps) {
      CHECK(stack.currentIndex() == steps + 1);
      stack.undo();
      settle();
      CHECK(count() == before);
    };
    const int steps = stack.currentIndex();
    {
      score::test::MenuDriver menu;
      menu.answer = [](QMenu& m) { score::test::press_escape(m); };
      drop(at);
      CHECK(menu.shown == 0);
    }
    CHECK(count() == before + added);
    undone(steps);

    if(!score::test::popups_open_on_synthesized_input())
      return;
    const auto withCtrl = [&](const QString& entry) {
      const score::test::HeldCtrl ctrl;
      score::test::MenuDriver menu;
      menu.answer = [&](QMenu& m) {
        entry.isEmpty() ? score::test::press_escape(m) : score::test::click(m, entry);
      };
      drop(at);
      CHECK(menu.shown == 1);
      CHECK(menu.items == entries);
    };
    withCtrl({});
    CHECK(count() == before);
    CHECK(stack.currentIndex() == steps);
    withCtrl(entries[0]);
    CHECK(count() == before + added);
    undone(steps);
    withCtrl(entries[1]);
    CHECK(count() == added);
    undone(steps);
    stack.redo();
    settle();
    CHECK(count() == added);
    stack.undo();
    settle();
    CHECK(count() == before);
  }
};

//! An audio cable between two nodes of a box. Keep only IDs across undo and reload.
struct CableTarget
{
  Id<Process::ProcessModel> from, to;
  Id<Process::Cable> original;
  static constexpr auto type = Process::CableType::ImmediateGlutton;

  Dataflow::CableItem* prepare(Fixture& f, const UuidKey<Process::ProcessModel>& key)
  {
    auto& box = f.box(0.3, 0);
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(f.doc);
    Scenario::Command::Macro m{
        new Scenario::Command::DropProcessInIntervalMacro, f.doc.context()};
    const auto* a = m.createProcess(box, key, {}, {50., 50.});
    const auto* b = m.createProcess(box, key, {}, {650., 50.});
    REQUIRE(a);
    REQUIRE(b);
    from = a->id();
    to = b->id();
    const auto* out = Scenario::firstOutletOfType(*a, Process::PortType::Audio);
    const auto* in = Scenario::firstInletOfType(*b, Process::PortType::Audio);
    REQUIRE(out);
    REQUIRE(in);
    const auto& cable = m.createCable(sm, *out, *in, type);
    original = cable.id();
    m.commit();
    f.pres.setDisplayedInterval(&box);
    f.pres.setNodalMode(true);
    settle();
    auto* canvas = f.pres.nodeCanvas();
    REQUIRE(canvas);
    canvas->recenter();
    settle();
    for(auto* item : f.gv.scene()->items())
      if(auto* c = qgraphicsitem_cast<Dataflow::CableItem*>(item);
         c && &c->model() == &cable)
        return c;
    return nullptr;
  }

  Process::ProcessModel* check(score::Document& doc, bool inserted) const
  {
    auto& scenario = score::test::base_scenario(doc);
    REQUIRE(scenario.intervals.size() == 1);
    auto& nodes = scenario.intervals.begin()->processes;
    REQUIRE(nodes.size() == (inserted ? 3 : 2));
    const auto a = nodes.find(from);
    const auto b = nodes.find(to);
    REQUIRE(a != nodes.end());
    REQUIRE(b != nodes.end());
    const auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(doc);
    REQUIRE(sm.cables.size() == (inserted ? 2 : 1));
    const auto link = [&](const auto& src, const auto& dst) {
      const auto* out = Scenario::firstOutletOfType(src, Process::PortType::Audio);
      const auto* in = Scenario::firstInletOfType(dst, Process::PortType::Audio);
      REQUIRE(out);
      REQUIRE(in);
      REQUIRE(out->cables().size() == 1);
      REQUIRE(in->cables().size() == 1);
      const auto* cable = out->cables().front().try_find(doc.context());
      REQUIRE(cable);
      CHECK(in->cables().front().try_find(doc.context()) == cable);
      CHECK(cable->source().try_find(doc.context()) == out);
      CHECK(cable->sink().try_find(doc.context()) == in);
      CHECK(cable->enabled());
      CHECK(cable->type() == type);
      return cable->id();
    };
    if(!inserted)
    {
      const auto id = link(*a, *b);
      CHECK(id == original);
      return nullptr;
    }
    for(auto& node : nodes)
      if(node.id() != from && node.id() != to)
      {
        link(*a, node);
        link(node, *b);
        return &node;
      }
    return nullptr;
  }
};
}

TEST_CASE("A snippet dropped in a scenario", "[integration][snippets][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Fixture f{*doc};
    f.snippet();
    f.box(0.1, 1);

    f.check(
        f.timelinePoint(), {"Add its content to this one", "Replace the content of this one"},
        1, 1,
        [&] { return int(f.scenario.intervals.size()); });
  });
}

TEST_CASE(
    "A copied snippet or layer finds its sound after moving the kit",
    "[integration][snippets][files][drop][gui]")
{
  const bool layer = GENERATE(false, true);
  const bool onItem = GENERATE(false, true);
  CAPTURE(layer, onItem);
  score::test::run_in_gui_app([=](const score::GUIApplicationContext& ctx) {
    const UuidKey<Process::ProcessModel> looper{"a0ad4227-ac3d-448b-a19b-19581ed4e2c6"};
    if(!ctx.interfaces<Process::ProcessFactoryList>().get(looper))
      SKIP("Fx not built");
    auto& settings = ctx.settings<Library::Settings::Model>();
    const auto previous = settings.getPresetFiles();
    const auto restore = qScopeGuard([&] { settings.setPresetFiles(previous); });
    settings.setPresetFiles("Copy");

    QTemporaryDir tmp;
    REQUIRE(tmp.isValid());
    const QString root = score::test::canonical(tmp.path());
    const QString kick = root + "/source/kick.wav";
    score::test::write_wav(kick, 0.05, 0x11);
    score::test::write_wav(root + "/target/kick.wav", 0.05, 0x22);
    QFile original{kick};
    REQUIRE(original.open(QIODevice::ReadOnly));
    const auto sound = original.readAll();
    original.close();

    auto* source = score::test::project_document(ctx, root + "/source");
    auto& box = score::test::box_with_process(*source, looper, {});
    REQUIRE(box.processes.size() == 1);
    auto& process = *box.processes.begin();
    auto* file = score::test::file_control(process);
    REQUIRE(file);
    file->setValue(score::relativizeFilePath(kick, source->context()).toStdString());
    REQUIRE(score::test::control_string(*file) == "<PROJECT>:kick.wav");

    const QDir kit{root + "/kit"};
    REQUIRE(QDir{}.mkpath(kit.path()));
    const auto& handlers = ctx.interfaces<Library::LibraryInterfaceList>();
    if(!layer)
    {
      auto* handler = handlers.get(Scenario::ScenarioLibraryHandler::static_concreteKey());
      REQUIRE(handler);
      JSONReader r;
      box.selection.set(true);
      Scenario::copySelectedScenarioElements(r, score::test::base_scenario(*source));
      box.selection.set(false);
      QMimeData mime;
      mime.setData(score::mime::scenariodata(), r.toByteArray());
      REQUIRE(handler->onDrop(mime, -1, -1, kit));
    }
    else
    {
      auto* handler = handlers.get(Scenario::SlotLibraryHandler::static_concreteKey());
      REQUIRE(handler);
      const auto mime = score::test::process_drag(process, true);
      REQUIRE(handler->onDrop(*mime, -1, -1, kit));
    }
    settle();
    const auto files = kit.entryList(QDir::Files);
    REQUIRE(files.size() == 1);
    const QString moved = root + "/moved";
    REQUIRE(QDir{}.rename(kit.path(), moved));
    REQUIRE(QFile::remove(kick));
    const QFileInfo content{moved + "/" + files.front()};
    REQUIRE(content.suffix() == (layer ? "layer" : "scenario"));
    const QString expected = moved + "/" + content.completeBaseName() + "/kick.wav";

    // The target has its own, different kick.wav. Opening a file is not enough.
    QFile decoy{root + "/target/kick.wav"};
    REQUIRE(decoy.open(QIODevice::ReadOnly));
    const auto other = decoy.readAll();
    REQUIRE(other.size() == sound.size());
    REQUIRE(other != sound);
    decoy.close();
    const bool onCable = onItem && !layer;
    CableTarget cable;
    OptionalId<Scenario::StateModel> state;
    OptionalId<Process::ProcessModel> pasted;
    const auto checkSound = [&](Process::ProcessModel& p, score::Document& doc) {
      REQUIRE(p.concreteKey() == looper);
      if(!pasted)
        pasted = p.id();
      CHECK(p.id() == *pasted);
      const auto* in = score::test::file_control(p);
      REQUIRE(in);
      const QString path
          = score::locateFilePath(score::test::control_string(*in), doc.context());
      CAPTURE(path.toStdString(), expected.toStdString());
      CHECK(path == expected);
      QFile loaded{path};
      REQUIRE(loaded.open(QIODevice::ReadOnly));
      CHECK(loaded.readAll() == sound);
    };
    const auto check = [&](score::Document& doc) {
      if(onCable)
      {
        auto* p = cable.check(doc, true);
        REQUIRE(p);
        checkSound(*p, doc);
        return;
      }
      auto& scenario = score::test::base_scenario(doc);
      REQUIRE(scenario.intervals.size() == 1);
      auto& itv = *scenario.intervals.begin();
      if(state)
      {
        REQUIRE(itv.startState() == *state);
        const auto* start = scenario.findState(*state);
        const auto* end = scenario.findState(itv.endState());
        REQUIRE(start);
        REQUIRE(end);
        CHECK(start->nextInterval() == itv.id());
        CHECK(end->previousInterval() == itv.id());
      }
      REQUIRE(itv.processes.size() == 1);
      checkSound(*itv.processes.begin(), doc);
    };
    auto* target = score::test::project_document(ctx, root + "/target");
    {
      Fixture f{*target};
      REQUIRE(f.scenario.intervals.empty());
      if(onItem)
      {
        f.gv.window()->show();
        settle();
        REQUIRE(f.gv.viewport()->isVisible());
      }
      // Hit the item itself, not the timeline or the node canvas behind it.
      int received{};
      QObject witness;
      const auto watch = [&](auto* item, auto signal) {
        REQUIRE(item);
        QObject::connect(item, signal, &witness, [&] { ++received; });
        const auto at = item->sceneBoundingRect().center();
        if(!onCable)
        {
          f.gv.centerOn(at);
          settle();
        }
        const auto pos = f.gv.mapFromScene(at);
        REQUIRE(f.gv.viewport()->rect().contains(pos));
        REQUIRE(f.gv.items(pos).contains(item));
        return at;
      };
      QPointF at;
      if(onCable)
      {
        at = watch(cable.prepare(f, looper), &Dataflow::CableItem::dropReceived);
        cable.check(*target, false);
      }
      else if(onItem)
      {
        Scenario::Command::Macro m{
            new Scenario::Command::CreateStateMacro, target->context()};
        const auto& [t, e, s] = m.createDot(f.scenario, {TimeVal::fromMsecs(2000), 0.3});
        state = s.id();
        m.commit();
        settle();
        REQUIRE(!s.nextInterval());
        at = watch(f.presenter().state(*state).view(), &Scenario::StateView::dropReceived);
      }
      else
        at = f.timelinePoint();
      const auto states = f.scenario.states.size();
      auto& stack = target->commandStack();
      const auto before = stack.currentIndex();
      f.mime.setUrls({QUrl::fromLocalFile(content.filePath())});
      f.drop(at);
      if(onItem)
        REQUIRE(received == 1);
      REQUIRE(stack.currentIndex() == before + 1);
      check(*target);
      stack.undo();
      settle();
      REQUIRE(stack.currentIndex() == before);
      REQUIRE(f.scenario.states.size() == states);
      if(onCable)
        cable.check(*target, false);
      else
        REQUIRE(f.scenario.intervals.empty());
      if(state)
      {
        const auto* start = f.scenario.findState(*state);
        REQUIRE(start);
        CHECK(!start->nextInterval());
      }
      stack.redo();
      settle();
      REQUIRE(stack.currentIndex() == before + 1);
      check(*target);
    }
    REQUIRE(ctx.docManager.saveDocument(*target));
    REQUIRE(ctx.docManager.closeDocument(ctx, *target));
    auto* reopened = ctx.docManager.loadFile(ctx, root + "/target/project.score");
    REQUIRE(reopened);
    check(*reopened);
  });
}

TEST_CASE("A snippet dropped in the nodes of an interval", "[integration][snippets][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Fixture f{*doc};
    f.snippet();
    auto& itv = f.box(0.1, 1);
    f.pres.setDisplayedInterval(&itv);
    f.pres.setNodalMode(true);
    score::test::run_events_for(300);
    const QPointF at = f.gv.mapToScene(QPoint{60, f.gv.viewport()->height() - 60});
    f.check(
        at, {"Add it inside", "Replace the content of this one"}, 1, 2,
        [&] { return int(itv.processes.size()); });
  });
}

TEST_CASE("A snippet dropped in a Nodal, and on its node", "[integration][snippets][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    if(!ctx.interfaces<Process::ProcessFactoryList>().get(nodal_key))
      SKIP("Nodal not built");
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Fixture f{*doc};
    f.snippet();
    Process::ProcessModel* nodal{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::DropProcessInIntervalMacro, doc->context()};
      nodal = m.createProcessInNewSlot(score::test::base_interval(*doc), nodal_key, {});
      REQUIRE(nodal);
      REQUIRE(m.createChildProcess(*nodal, automation, {}, {}));
      m.commit();
    }
    const auto count = [&] {
      int n = 0;
      for(const auto& p : std::as_const(*nodal->asHost()).childProcesses())
        n += !Process::ownedByHost(p);
      return n;
    };
    const QStringList entries{"Add it inside", "Replace the content of this one"};

    SECTION("In what it shows")
    {
      f.pres.setDisplayedProcess(nodal);
      score::test::run_events_for(300);
      const QPointF at = f.gv.mapToScene(QPoint{80, f.gv.viewport()->height() - 80});
      f.check(at, entries, 1, 2, count);
    }
    SECTION("On the title of its node")
    {
      f.pres.setNodalMode(true);
      score::test::run_events_for(300);
      const Process::NodeItem* node{};
      for(auto* item : f.gv.scene()->items())
        if(auto n = dynamic_cast<Process::NodeItem*>(item); n && &n->model() == nodal)
          node = n;
      REQUIRE(node);
      f.check(node->mapToScene(node->nameRect().center()), entries, 1, 2, count);
    }
  });
}

TEST_CASE("A snippet can be dragged with Ctrl held", "[integration][snippets][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto panel = ctx.findPanel<Library::ProcessPanel>();
    REQUIRE(panel);
    auto& widget = panel->processWidget();
    auto& model = widget.processModel();
    if(auto e = Scenario::snippetEntry("/somewhere/packages/user/snippets/Kick.scenario"))
      model.publish(std::move(*e));
    settle();
    auto& view = widget.processView();
    view.expandAll();
    QModelIndex found;
    const std::function<void(const QModelIndex&)> find = [&](const QModelIndex& parent) {
      for(int i = 0; i < view.model()->rowCount(parent) && !found.isValid(); i++)
      {
        const auto idx = view.model()->index(i, 0, parent);
        if(idx.data().toString() == "Kick")
          found = idx;
        find(idx);
      }
    };
    find({});
    REQUIRE(found.isValid());
    view.setCurrentIndex(found);
    view.scrollTo(found);
    settle();
    REQUIRE(view.selectionModel()->isSelected(found));
    const QPointF at = view.visualRect(found).center();
    for(auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
    {
      QMouseEvent ev{type, at, view.viewport()->mapToGlobal(at), Qt::LeftButton,
                     type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
                     Qt::ControlModifier};
      QApplication::sendEvent(view.viewport(), &ev);
      CHECK(view.selectionModel()->isSelected(found));
    }
  });
}
