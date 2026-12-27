// The lanes of a Messages process through the scene, as the mouse and drags go:
// each gesture is one undo step.
#include "../unit/FakeDeviceProtocol.hpp"

#include <State/Message.hpp>
#include <State/MessageListSerialization.hpp>

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>

#include <Process/ApplicationPlugin.hpp>
#include <Process/Dataflow/AddressAccessorEditWidget.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/LayerView.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/DeviceExplorerView.hpp>
#include <Explorer/Explorer/ValueEditors.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/Interval/IntervalPresenter.hpp>
#include <Scenario/Document/Interval/IntervalView.hpp>
#include <Scenario/Document/Interval/SlotPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>

#include <LocalTree/ScriptableScenarioComponent.hpp>
#include <Scenario/Inspector/Scene/SceneList.hpp>
#include <Inspector/InspectorWidgetList.hpp>
#include <Magnetism/MagnetismAdjuster.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QPushButton>
#include <score_test/Keyboard.hpp>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QGraphicsScene>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsSceneWheelEvent>
#include <QGraphicsView>
#include <QImage>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPointer>
#include <QStatusTipEvent>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <QScreen>
#include <QWindow>

#include <qpa/qwindowsysteminterface.h>

#include <Messages/MessagesCommands.hpp>
#include <Messages/MessagesPresenter.hpp>
#include <Messages/MessagesView.hpp>
#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Explorer.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/Process.hpp>

#include <array>

namespace
{
using namespace Messages;

State::AddressAccessor address(const QString& s)
{
  auto a = State::parseAddressAccessor(s);
  REQUIRE(a);
  return *a;
}

struct Rig
{
  score::Document* doc{};
  QGraphicsScene* scene{};
  ProcessModel* proc{};
  QPointer<View> view;
  Presenter* presenter{};

  explicit Rig(const score::GUIApplicationContext& ctx)
  {
    doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* pres
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(pres);
    scene = &pres->view().scene();
    addProcess();
  }

  //! In the same document as another one
  explicit Rig(const Rig& other)
      : doc{other.doc}
      , scene{other.scene}
  {
    addProcess();
  }

  void addProcess()
  {
    score::test::settle();
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      auto& root = score::test::base_interval(*doc);
      proc = safe_cast<ProcessModel*>(m.createProcess(
          root, Metadata<ConcreteKey_k, ProcessModel>::get(), QString{}, QPointF{}));
      m.addLayerInNewSlot(root, *proc);
      m.commit();
    }
    score::test::settle();
    auto& root = score::test::base_interval(*doc);
    for(auto* item : scene->items())
      if(auto* v = dynamic_cast<Scenario::IntervalView*>(item);
         v && &v->presenter().model() == &root)
        for(auto& slot : v->presenter().getSlots())
          if(auto* layers = ossia::get_if<Scenario::LayerSlotPresenter>(&slot))
            for(auto& l : layers->layers)
              if(&l.model() == proc)
              {
                view = dynamic_cast<View*>(l.layers().front().view);
                presenter = dynamic_cast<Presenter*>(l.mainPresenter());
              }
    REQUIRE(view);
    REQUIRE(view->width() > 100.);
    REQUIRE(presenter);
    // No snapping: positions are those of the mouse
    view->snap = {};
  }

  int steps() const { return doc->commandStack().currentIndex(); }

  //! Two lanes, a held one and an event one, each with three messages
  void fill()
  {
    const auto t = [&](double x) { return view->dateAt(x); };
    proc->apply(addMessages(
        *proc, {{t(20), {address("dev:/a"), 1.f}, {}},
                {t(20), {address("dev:/bang"), ossia::impulse{}}, {}},
                {t(50), {address("dev:/a"), 2.f}, {}},
                {t(50), {address("dev:/bang"), ossia::impulse{}}, {}},
                {t(80), {address("dev:/a"), 3.f}, {}},
                {t(80), {address("dev:/bang"), ossia::impulse{}}, {}}}));
    REQUIRE(view->laneHeight() > 4.);
  }

  double laneY(int lane) const
  {
    return View::headerHeight + (lane + 0.5) * view->laneHeight();
  }

  void mouse(
      QEvent::Type type, QPointF pos, QPointF press, Qt::MouseButton button,
      Qt::KeyboardModifiers mods = {})
  {
    QGraphicsSceneMouseEvent e{type};
    e.setPos(pos);
    e.setScenePos(view->mapToScene(pos));
    e.setScreenPos(view->mapToScene(pos).toPoint());
    e.setButtonDownPos(button, press);
    e.setButtonDownScreenPos(button, view->mapToScene(press).toPoint());
    e.setButton(button);
    e.setButtons(type == QEvent::GraphicsSceneMouseRelease ? Qt::NoButton : button);
    e.setModifiers(mods);
    scene->sendEvent(view, &e);
  }

  void click(QPointF p, Qt::KeyboardModifiers mods = {})
  {
    mouse(QEvent::GraphicsSceneMousePress, p, p, Qt::LeftButton, mods);
    mouse(QEvent::GraphicsSceneMouseRelease, p, p, Qt::LeftButton, mods);
  }

  void drag(QPointF from, QPointF to, Qt::KeyboardModifiers mods = {})
  {
    mouse(QEvent::GraphicsSceneMousePress, from, from, Qt::LeftButton, mods);
    for(int i = 1; i <= 5; i++)
      mouse(
          QEvent::GraphicsSceneMouseMove, from + (to - from) * i / 5., from,
          Qt::LeftButton, mods);
    mouse(QEvent::GraphicsSceneMouseRelease, to, from, Qt::LeftButton, mods);
  }

  void drop(QMimeData& mime, QPointF pos)
  {
    for(auto type :
        {QEvent::GraphicsSceneDragEnter, QEvent::GraphicsSceneDragMove,
         QEvent::GraphicsSceneDrop})
    {
      QGraphicsSceneDragDropEvent e{type};
      e.setPos(pos);
      e.setScenePos(view->mapToScene(pos));
      e.setMimeData(&mime);
      e.setPossibleActions(Qt::CopyAction);
      e.setProposedAction(Qt::CopyAction);
      e.setDropAction(Qt::CopyAction);
      scene->sendEvent(view, &e);
      if(type == QEvent::GraphicsSceneDragEnter)
        CHECK(e.isAccepted());
    }
    score::test::settle();
  }

  QImage render()
  {
    QImage img{int(view->width()), int(view->height()), QImage::Format_ARGB32};
    img.fill(Qt::black);
    QPainter p{&img};
    view->paint(&p, nullptr, nullptr);
    return img;
  }
};
}

TEST_CASE("dragging messages moves them in one undo step", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.fill();
    const auto before = r.proc->messages();
    const int steps = r.steps();

    SECTION("one message")
    {
      r.drag({50, r.laneY(0)}, {65, r.laneY(0)});
      CHECK(r.steps() == steps + 1);
      CHECK(r.proc->messages().size() == 6);
      CHECK(r.proc->stateAt(before[2].date).size() == 1);
      const auto moved = r.proc->messages()[r.view->selection().at(0)];
      CHECK(moved.value == ossia::value{2.f});
      CHECK(std::abs(r.view->x(moved.date) - 65.) < 1.);
    }
    SECTION("one message, by its value")
    {
      const auto text = r.view->valueText(0, 1);
      REQUIRE(text.width() > 6.);
      const QPointF on{text.right() - 1., text.center().y()};
      CHECK(!r.view->messageAt(on + QPointF{3., 0.}));
      r.drag(on, on + QPointF{10., 0.});
      CHECK(r.steps() == steps + 1);
      REQUIRE(r.view->selection().size() == 1);
      const auto moved = r.proc->messages()[r.view->selection()[0]];
      CHECK(moved.value == ossia::value{2.f});
      CHECK(std::abs(r.view->x(moved.date) - 60.) < 1.);
    }
    SECTION("a whole state, by its mark")
    {
      r.drag({50, 3}, {65, 3});
      CHECK(r.steps() == steps + 1);
      CHECK(r.proc->stateAt(before[2].date).empty());
      CHECK(r.proc->stateAt(r.proc->messages()[2].date).size() == 2);
      CHECK(r.view->selection() == std::vector<int64_t>{2, 3});
    }
    SECTION("a copy")
    {
      r.drag({50, 3}, {65, 3}, Qt::AltModifier);
      CHECK(r.steps() == steps + 1);
      CHECK(r.proc->messages().size() == 8);
    }
    SECTION("not before the start")
    {
      r.drag({20, 3}, {-60, 3});
      CHECK(r.proc->messages().front().date == TimeVal::zero());
    }
    SECTION("several, from a rectangle")
    {
      r.drag({40, 1 + View::headerHeight}, {90, r.view->height() - 1});
      CHECK(r.steps() == steps);
      CHECK(r.view->selection() == std::vector<int64_t>{2, 3, 4, 5});
      r.drag({80, r.laneY(1)}, {90, r.laneY(1)});
      CHECK(r.steps() == steps + 1);
      CHECK(r.proc->stateAt(before[2].date).empty());
      CHECK(r.proc->stateAt(before[4].date).empty());
    }
    if(r.steps() > steps)
      r.doc->commandStack().undo();
    CHECK(r.proc->messages() == before);
  });
}

TEST_CASE("a double click edits a value or adds one", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.fill();
    int asked = 0;
    MessageForm was;
    std::optional<TimeVal> date;
    r.presenter->ask = [&](const MessageForm& before, QPoint) {
      asked++;
      was = before;
      auto after = before;
      if(!after.address.isSet())
        after.address = address("dev:/new");
      after.value = 7.f;
      if(date)
        after.date = *date;
      return std::optional{after};
    };
    const auto twice = [&](QPointF p) {
      r.mouse(QEvent::GraphicsSceneMouseDoubleClick, p, p, Qt::LeftButton);
      score::test::settle();
    };
    const auto before = r.proc->messages();

    twice({50, r.laneY(0)});
    CHECK(asked == 1);
    CHECK(was.value == ossia::value{2.f});
    CHECK(r.proc->messages()[2].value == ossia::value{7.f});
    r.doc->commandStack().undo();
    CHECK(r.proc->messages() == before);

    // Between two: from the value held there
    twice({65, r.laneY(0)});
    CHECK(asked == 2);
    CHECK(was.value == ossia::value{2.f});
    CHECK(r.proc->messages().size() == 7);
    r.doc->commandStack().undo();
    CHECK(r.proc->messages() == before);

    // An impulse has no value to ask for
    twice({65, r.laneY(1)});
    CHECK(asked == 2);
    CHECK(r.proc->messages().size() == 7);
    r.doc->commandStack().undo();
    CHECK(r.proc->messages() == before);

    // Elsewhere: asked for an address
    twice({65, r.view->height() - 2});
    CHECK(asked == 3);
    CHECK(!was.address.isSet());
    CHECK(r.proc->lanes().size() == 3);
    CHECK(r.proc->lanes().back().address == address("dev:/new"));
    r.doc->commandStack().undo();
    CHECK(r.proc->messages() == before);

    // Its date with its value, in one step
    date = r.view->dateAt(70);
    const int all = r.steps();
    twice({50, r.laneY(0)});
    CHECK(r.steps() == all + 1);
    REQUIRE(r.view->selection().size() == 1);
    CHECK(
        r.proc->messages()[r.view->selection()[0]]
        == TimedMessage{*date, 7.f, r.proc->lanes()[0].id});
    r.doc->commandStack().undo();
    CHECK(r.proc->messages() == before);

    // Given up
    r.presenter->ask = [](auto&&...) { return std::optional<MessageForm>{}; };
    const int steps = r.steps();
    twice({65, r.laneY(0)});
    CHECK(r.steps() == steps);
  });
}

TEST_CASE("the lanes change while a message is asked for", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.fill();
    std::function<void()> meanwhile;
    std::optional<TimeVal> date;
    r.presenter->ask = [&](const MessageForm& before, QPoint) {
      meanwhile();
      auto after = before;
      after.value = 7.f;
      if(date)
        after.date = *date;
      return std::optional{after};
    };
    const auto twice = [&](QPointF p) {
      r.mouse(QEvent::GraphicsSceneMouseDoubleClick, p, p, Qt::LeftButton);
      score::test::settle();
    };
    const auto asked = r.proc->messages()[2];
    REQUIRE(asked.value == ossia::value{2.f});
    if(GENERATE(false, true))
      date = r.view->dateAt(70);
    const TimedMessage edited{date.value_or(asked.date), 7.f, asked.lane};
    const auto position = QPointF{50, r.laneY(0)};

    SECTION("others before it")
    {
      meanwhile = [&] {
        r.proc->apply(addMessages(
            *r.proc, {{r.view->dateAt(30), {address("dev:/a"), 5.f}, {}}}));
      };
      twice(position);
      const auto& now = r.proc->messages();
      CHECK(now.size() == 7);
      CHECK(!ossia::contains(now, asked));
      CHECK(ossia::contains(now, edited));
    }
    SECTION("itself")
    {
      const auto which = GENERATE(0, 1, 2);
      meanwhile = [&] {
        if(which == 0)
          r.proc->apply(setValue(*r.proc, std::array<int64_t, 1>{2}, 9.f));
        else if(which == 1)
          r.proc->apply(removeMessages(*r.proc, std::array<int64_t, 1>{2}));
        else
          r.proc->apply(removeMessages(*r.proc, std::array<int64_t, 5>{1, 2, 3, 4, 5}));
      };
      const int steps = r.steps();
      twice(position);
      CHECK(r.steps() == steps);
      CHECK(!ossia::contains(r.proc->messages(), edited));
    }
    SECTION("the process is removed")
    {
      const auto at = GENERATE(50., 65.);
      const QPointer presenter{r.presenter};
      meanwhile = [&] {
        r.doc->commandStack().undo();
        score::test::settle();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        CHECK(!presenter);
      };
      twice({at, r.laneY(0)});
      CHECK(r.steps() == 0);
    }
  });
}

TEST_CASE("the selected messages are played from the menu", "[messages][menu][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    score::test::OscExplorer osc{r.doc->context()};
    const auto t = [&](double x) { return r.view->dateAt(x); };
    r.proc->apply(addMessages(
        *r.proc, {{t(20), {address("dev:/pad"), 1.f}, {}},
                  {t(50), {address("dev:/pad"), 2.f}, {}},
                  {t(50), {address("dev:/count"), 7}, {}}}));
    const auto play = [&](QPointF pos) {
      r.mouse(QEvent::GraphicsSceneMousePress, pos, pos, Qt::RightButton);
      r.mouse(QEvent::GraphicsSceneMouseRelease, pos, pos, Qt::RightButton);
      QMenu menu;
      r.presenter->fillContextMenu(
          menu, {}, r.view->mapToScene(pos),
          ctx.applicationPlugin<Process::ApplicationPlugin>()
              .layerContextMenuRegistrar());
      for(auto* a : menu.actions())
        if(a->text() == "Play (Messages)")
        {
          a->trigger();
          score::test::settle();
          return true;
        }
      return false;
    };
    const int steps = r.steps();
    CHECK_FALSE(play({65, r.laneY(0)}));
    // A message
    CHECK(play({20, r.laneY(0)}));
    CHECK(osc.parameter("/pad").value() == ossia::value{1.f});
    CHECK(osc.parameter("/count").value() == ossia::value{0});
    // A date
    CHECK(play({50, 5}));
    CHECK(osc.parameter("/pad").value() == ossia::value{2.f});
    CHECK(osc.parameter("/count").value() == ossia::value{7});
    CHECK(r.steps() == steps);
    CHECK(r.proc->messages().size() == 3);
  });
}

TEST_CASE("the process is removed while a file is chosen", "[messages][menu][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.fill();
    QTemporaryDir dir;
    const auto name = dir.filePath("take.values");
    const bool import = GENERATE(true, false);
    if(import)
    {
      QFile f{name};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write(toValueTake(*r.proc, r.proc->lanes()[0].id, r.proc->duration()));
    }
    const QPointer presenter{r.presenter};
    bool chosen = false;
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &timer, [&] {
      auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
      if(!dialog)
        return;
      if(chosen)
      {
        // Closed while it was being shown
        static_cast<QDialog*>(dialog)->done(QDialog::Accepted);
        return;
      }
      chosen = true;
      r.doc->commandStack().undo();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      CHECK(!presenter);
      auto* line = dialog->findChild<QLineEdit*>("fileNameEdit");
      REQUIRE(line);
      line->setText(name);
      CHECK(dialog->selectedFiles() == QStringList{name});
      static_cast<QDialog*>(dialog)->done(QDialog::Accepted);
    });
    QMenu menu;
    r.presenter->fillContextMenu(
        menu, {}, r.view->mapToScene(QPointF{65, r.laneY(0)}),
        ctx.applicationPlugin<Process::ApplicationPlugin>().layerContextMenuRegistrar());
    QPointer<QAction> action;
    for(auto* a : menu.findChildren<QAction*>())
      if(a->text() == (import ? "Import values..." : "Export values..."))
        action = a;
    REQUIRE(action);
    timer.start(20);
    action->trigger();
    CHECK(chosen);
    CHECK(QFile::exists(name) == import);
    CHECK(r.steps() == 0);
  });
}

TEST_CASE("addresses and value files are dropped on the lanes", "[messages][drop][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    QMimeData mime;
    Mime<State::MessageList>::Serializer{mime}.serialize(
        State::MessageList{{address("dev:/a"), 1.f}, {address("dev:/s"), std::string{"x"}}});
    const int steps = r.steps();
    r.drop(mime, {40, 5});
    CHECK(r.steps() == steps + 1);
    REQUIRE(r.proc->messages().size() == 2);
    // Snapped, as what is dragged there
    auto& magnetism = const_cast<Process::MagnetismAdjuster&>(
        ctx.interfaces<Process::MagnetismAdjuster>());
    CHECK(
        r.proc->messages()[0].date
        == magnetism.getPosition(r.proc, r.view->dateAt(40.)).time);
    CHECK(r.proc->stateAt(r.proc->messages()[0].date).size() == 2);

    QTemporaryDir dir;
    const auto file = dir.filePath("take.values");
    {
      QFile f{file};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write(toValueTake(*r.proc, r.proc->lanes()[1].id, r.proc->duration()));
    }
    QMimeData take;
    take.setUrls({QUrl::fromLocalFile(file)});
    r.drop(take, {60, r.laneY(1)});
    CHECK(r.steps() == steps + 2);
    REQUIRE(r.proc->messages().size() == 3);
    CHECK(r.proc->messages()[2].value == ossia::value{std::string{"x"}});
    CHECK(r.proc->messages()[2].lane == r.proc->lanes()[1].id);
    r.doc->commandStack().undo();
    r.doc->commandStack().undo();
    CHECK(r.proc->messages().empty());
    CHECK(r.proc->lanes().empty());
  });
}

TEST_CASE("copy, cut, paste and delete act on the selected messages", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.fill();
    const auto before = r.proc->messages();
    CHECK(!r.presenter->copy());
    r.click({20, 3});
    REQUIRE(r.view->selection().size() == 2);
    CHECK(r.presenter->copy());
    r.click({65, 5});
    const int steps = r.steps();
    CHECK(r.presenter->paste());
    CHECK(r.steps() == steps + 1);
    CHECK(r.proc->messages().size() == 8);
    CHECK(r.view->selection().size() == 2);
    CHECK(r.presenter->remove());
    CHECK(r.proc->messages() == before);
    CHECK(r.presenter->selectAll());
    CHECK(r.presenter->cut());
    CHECK(r.proc->messages().empty());
    r.doc->commandStack().undo();
    CHECK(r.proc->messages() == before);
    CHECK(!r.presenter->remove());

    // As copied from the device explorer
    auto* mime = new QMimeData;
    Mime<State::MessageList>::Serializer{*mime}.serialize(
        {{address("dev:/copied"), 1.f}});
    QApplication::clipboard()->setMimeData(mime);
    CHECK(r.presenter->paste());
    CHECK(r.proc->messages().size() == before.size() + 1);
    CHECK(r.proc->lane(address("dev:/copied")));
  });
}

TEST_CASE("in a node the edit actions are for its messages", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.fill();
    auto* pres
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *r.doc);
    REQUIRE(pres);
    if(!score::test::showAndActivate(*pres->view().view().window()))
      SKIP("the window cannot be activated here");

    auto* root = new QGraphicsRectItem{QRectF{0., 0., 1000., 1000.}};
    r.scene->addItem(root);
    auto* node = new Process::NodeItem{
        *r.proc, pres->context(), TimeVal::fromMsecs(1000.), root};
    score::test::settle();
    View* view{};
    for(auto* item : node->childItems())
      if(auto* v = dynamic_cast<View*>(item))
        view = v;
    REQUIRE(view);
    REQUIRE(view != r.view);
    r.view = view;
    r.click({view->x(r.proc->messages().front().date), View::headerHeight / 2.});
    REQUIRE(view->selection().size() == 2);
    const auto processes = score::test::base_interval(*r.doc).processes.size();

    auto* edited = pres->editedLayer();
    REQUIRE(edited);
    CHECK(edited == view->editor());
    CHECK(edited != r.presenter);
    CHECK(edited->remove());
    CHECK(r.proc->messages().size() == 4);
    // Nothing selected: not the process either
    CHECK(edited->remove());
    CHECK(score::test::base_interval(*r.doc).processes.size() == processes);
    delete root;
  });
}

TEST_CASE("only what is pasted is selected, in another process too", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.fill();
    Rig other{r};
    REQUIRE(other.proc != r.proc);

    r.click({20, 3});
    REQUIRE(r.view->selection().size() == 2);
    // Its settings are those of the selection
    r.click({20, 3});
    CHECK(r.view->selection().size() == 2);
    CHECK(r.presenter->copy());
    other.click({65, 5});
    CHECK(other.presenter->paste());
    score::test::settle();
    CHECK(other.view->selection().size() == 2);
    CHECK(r.view->selection().empty());
  });
}

TEST_CASE("held values are bars, events are marks, muted lanes are greyed", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.fill();
    const auto img = r.render();
    // Close to the bottom of the lane: over the bar, where the events have none
    const int held = int(View::headerHeight + r.view->laneHeight() - 3);
    const int event = int(View::headerHeight + 1.5 * r.view->laneHeight());
    const int empty = int(View::headerHeight + 2 * r.view->laneHeight() - 2);
    CHECK(img.pixel(10, held) == qRgb(0, 0, 0));
    CHECK(img.pixel(35, held) != qRgb(0, 0, 0));
    CHECK(img.pixel(95, held) != qRgb(0, 0, 0));
    CHECK(img.pixel(50, event) != img.pixel(50 + 12, empty));
    CHECK(img.pixel(62, empty) == img.pixel(72, empty));

    r.proc->apply(setMuted(*r.proc, std::vector<int32_t>{r.proc->lanes()[0].id}, true));
    CHECK(r.render().pixel(35, held) != img.pixel(35, held));

    if(qEnvironmentVariableIsSet("SCORE_MESSAGES_GRAB"))
      img.save(qEnvironmentVariable("SCORE_MESSAGES_GRAB"));
  });
}

TEST_CASE("what is after the end is drawn as not played", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.fill();
    const int held = int(View::headerHeight + r.view->laneHeight() - 3);
    const auto before = r.render();
    auto& proc = const_cast<ProcessModel&>(r.presenter->model());

    // The end is where the second message is, then before it
    proc.setLoops(true);
    proc.setLoopDuration(TimeVal{r.view->dateAt(50).impl + 1});
    CHECK(proc.isPlayed(proc.messages()[2].date));
    CHECK(!proc.isPlayed(proc.messages()[4].date));
    const auto after = r.render();
    CHECK(after.pixel(35, held) == before.pixel(35, held));
    CHECK(after.pixel(65, held) != before.pixel(65, held));
    CHECK(after.pixel(95, held) != before.pixel(95, held));

    // A loop goes back at its end, an interval stops there
    proc.setLoopDuration(proc.messages()[2].date);
    CHECK(!proc.isPlayed(proc.messages()[2].date));
    proc.setLoops(false);
    CHECK(proc.isPlayed(proc.duration()));
    // The first interval of a document goes on until something ends it
    const TimeVal later{proc.duration().impl + 1};
    auto& duration = score::test::base_interval(*r.doc).duration;
    REQUIRE(duration.isMaxInfinite());
    CHECK(proc.isPlayed(later));
    const int end = int(r.view->x(proc.duration()));
    REQUIRE(end + 5 < int(r.view->width()));
    REQUIRE(!r.scene->views().empty());
    r.scene->views().first()->centerOn(r.view->mapToScene(QPointF{double(end), 0.}));
    const auto goesOn = r.render();
    REQUIRE(goesOn.pixel(end - 4, held) != qRgb(0, 0, 0));
    CHECK(goesOn.pixel(end + 4, held) == goesOn.pixel(end - 4, held));
    duration.setMaxDuration(proc.duration());
    duration.setMaxInfinite(false);
    CHECK(!proc.isPlayed(later));
    const auto stops = r.render();
    CHECK(stops.pixel(end + 4, held) != stops.pixel(end - 4, held));
  });
}

TEST_CASE("the grid does not take a message past the end", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    // An end that is just before a line of the grid
    const auto bar = TimeVal::fromMsecs(2000);
    const TimeVal end{bar.impl - r.view->dateAt(2).impl};
    r.proc->setLoops(true);
    r.proc->setLoopDuration(end);
    r.presenter->ask = [&](const MessageForm& before, QPoint) {
      auto after = before;
      after.address = address("dev:/new");
      after.value = 7.f;
      return std::optional{after};
    };
    for(double x : {-1., 0., 1.})
    {
      const QPointF p{r.view->x(end) + x, r.view->height() - 2};
      r.presenter->activate(p, {});
      REQUIRE(!r.proc->messages().empty());
      CHECK(r.proc->messages().back().date <= end);
      r.doc->commandStack().undo();
    }
  });
}

TEST_CASE("an address, a device or a scene that is not there is marked", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    score::test::fake::registerFakeProtocol(ctx);
    auto& itv = score::test::base_interval(*r.doc);
    CommandDispatcher<> disp{r.doc->context().commandStack};
    disp.submit(new Scenario::Command::AddScene{itv, QStringLiteral("Verse")});
    score::test::settle();
    const auto launch
        = address(LocalTree::scriptableAddress(itv).toString() + "/scene/launch");
    r.proc->apply(addMessages(
        *r.proc, {{r.view->dateAt(20), {address("rec:/x"), 1.f}, {}},
                  {r.view->dateAt(20), {launch, std::string{"Verse"}}, {}},
                  {r.view->dateAt(60), {launch, std::string{"Chorus"}}, {}}}));

    auto widgets = ctx.interfaces<Inspector::InspectorWidgetList>().make(
        r.doc->context(), {r.proc}, nullptr);
    QTreeWidget* tree{};
    for(auto* w : widgets)
      if(auto* list = w->findChild<QWidget*>("MessagesInspectorWidget"))
        tree = list->findChild<QTreeWidget*>();
    REQUIRE(tree);
    REQUIRE(tree->topLevelItemCount() == 2);

    const auto warning = score::Skin::instance().Warn2.color().rgb();
    const auto marked = [&](int lane, int from, int to) {
      const auto img = r.render();
      int n = 0;
      for(int y = int(r.view->laneTop(lane)); y < r.view->laneTop(lane + 1); y++)
        for(int x = from; x < to; x++)
          n += img.pixel(x, y) == warning;
      return n > 0;
    };
    const auto listed = [&](int lane) {
      return tree->topLevelItem(lane)->foreground(0).color().rgb() == warning;
    };
    const auto help = [&](double x, int lane) {
      QGraphicsSceneHoverEvent e{QEvent::GraphicsSceneHoverMove};
      e.setPos(QPointF{x, r.laneY(lane)});
      r.scene->sendEvent(r.view, &e);
      return r.view->toolTip();
    };

    score::test::settle();
    CHECK(marked(0, 15, 60));
    CHECK(listed(0));
    CHECK(help(20, 0).contains("No device"));
    CHECK(tree->topLevelItem(0)->toolTip(0).contains("No device"));

    // It follows the explorer
    auto& devices = r.doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    disp.submit(new Explorer::Command::LoadDevice{
        devices, Device::Node{score::test::fake::fakeSettings("rec", {}), nullptr}});
    score::test::settle();
    CHECK(listed(0));
    CHECK(score::test::wait_until(
        [&] { return help(20, 0).contains("no such address"); }, 5000));
    Device::Node* dev{};
    for(auto& n : devices.rootNode())
      if(n.get<Device::DeviceSettings>().name == "rec")
        dev = &n;
    REQUIRE(dev);
    Device::AddressSettings as;
    as.name = "x";
    as.value = 0.f;
    as.ioType = ossia::access_mode::BI;
    devices.updateProxy.addAddress(Device::NodePath{*dev}, as, 0);
    CHECK(score::test::wait_until([&] { return !listed(0); }, 5000));
    CHECK(!marked(0, 15, 60));
    CHECK(help(20, 0) == "rec:/x\n1");

    // One scene is there, the other comes
    CHECK(!listed(1));
    CHECK(!marked(1, 15, 55));
    CHECK(marked(1, 58, 90));
    CHECK(help(60, 1).contains("no such scene"));
    disp.submit(new Scenario::Command::AddScene{itv, QStringLiteral("Chorus")});
    CHECK(score::test::wait_until([&] { return !marked(1, 58, 90); }, 5000));
    CHECK(!help(60, 1).contains("no such scene"));

    for(auto* w : widgets)
      delete w;
  });
}

TEST_CASE("a message that launches a scene is chosen among them", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    auto& itv = score::test::base_interval(*r.doc);
    CommandDispatcher<> disp{r.doc->context().commandStack};
    for(const char* name : {"Verse", "Chorus"})
      disp.submit(new Scenario::Command::AddScene{itv, name});
    score::test::settle();
    const auto launch
        = address(LocalTree::scriptableAddress(itv).toString() + "/scene/launch");
    const auto last = [&] { return r.proc->messages().back().value; };

    // From the list of the inspector to a date
    Scenario::SceneList list{itv, nullptr};
    list.refresh();
    const std::unique_ptr<QMimeData> mime{
        list.model()->mimeData({list.model()->index(1, 0)})};
    REQUIRE(mime);
    r.drop(*mime, {40, r.view->height() / 2.});
    REQUIRE(r.proc->lanes().size() == 1);
    CHECK(r.proc->lanes()[0].address == launch);
    REQUIRE(r.proc->messages().size() == 1);
    CHECK(last() == ossia::value{std::string{"Chorus"}});
    CHECK(std::abs(r.view->x(r.proc->messages()[0].date) - 40.) < 10.);

    // It has the color of the scene
    const auto color = itv.scenes()->scenes[1].color.getBrush().color().rgb();
    const auto img = r.render();
    int colored = 0;
    for(int x = 200; x < 220; x++)
      for(int y = View::headerHeight; y < View::headerHeight + r.view->laneHeight(); y++)
        colored += img.pixel(x, y) == color;
    CHECK(colored >= 20);

    // What the dialog and the inspector show
    CHECK(
        newValue(r.doc->context(), launch, 0.f) == ossia::value{std::string{"Verse"}});
    const std::unique_ptr<Explorer::AddressValueWidget> editor{
        makeValueEditor(r.doc->context(), launch, last(), nullptr)};
    REQUIRE(editor);
    auto* box = editor->findChild<QComboBox*>();
    REQUIRE(box);
    REQUIRE(box->count() == 2);
    CHECK(box->currentText() == "1 - Chorus");
    box->setCurrentIndex(0);
    box->activated(0);
    CHECK(editor->get() == ossia::value{std::string{"Verse"}});

    // One that is not there is still shown, and kept until another is chosen
    editor->set(std::string{"Bridge"});
    CHECK(box->currentText().contains("Bridge"));
    CHECK(editor->get() == ossia::value{std::string{"Bridge"}});
    box->setCurrentIndex(1);
    box->activated(1);
    CHECK(box->count() == 2);
    CHECK(editor->get() == ossia::value{std::string{"Chorus"}});
    // By its place, as an old document can have
    editor->set(1);
    CHECK(box->currentText() == "1 - Chorus");
    CHECK(editor->get() == ossia::value{1});
  });
}

TEST_CASE("a layer goes up to the end with a start offset", "[messages][clips][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    const auto [name, uuid] = GENERATE(
        std::pair{"Messages", "6c1f2a0e-93f4-4d0b-8a57-51f0c7de8e2b"},
        std::pair{"Track", "2c0f8d7e-6d0b-4a3c-9a49-1b5c3e6f70d2"},
        std::pair{"Scenario", "de035912-5b03-49a8-bc4d-b2cba68e21d9"},
        std::pair{"Piano roll", "c189e507-3afa-4a53-9369-e38860e6bb2d"});
    INFO(name);
    auto* doc = score::test::new_document(ctx);
    auto* pres
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(pres);
    score::test::settle();
    auto& root = score::test::base_interval(*doc);
    Process::ProcessModel* proc{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
      proc = m.createProcessInNewSlot(
          root, UuidKey<Process::ProcessModel>::fromString(QString::fromUtf8(uuid)), {});
      m.commit();
    }
    REQUIRE(proc);
    score::test::settle();
    const auto layers = [&]() -> std::vector<Scenario::LayerData::Layer> {
      for(auto* item : pres->view().scene().items())
        if(auto* v = dynamic_cast<Scenario::IntervalView*>(item);
           v && &v->presenter().model() == &root)
          for(auto& slot : v->presenter().getSlots())
            if(auto* l = ossia::get_if<Scenario::LayerSlotPresenter>(&slot);
               l && &l->layers.front().model() == proc)
              return l->layers.front().layers();
      return {};
    };
    const auto widthOf = [](const Scenario::LayerData::Layer& l) {
      return static_cast<const QGraphicsItem*>(l.container)->boundingRect().width();
    };
    const auto covered = [&] {
      const auto all = layers();
      REQUIRE(!all.empty());
      for(const auto& l : all)
      {
        const double shown = widthOf(l);
        CAPTURE(l.view->x(), l.view->width(), shown);
        CHECK(l.view->x() + l.view->width() >= shown - 1.);
      }
      return all.front().view->width();
    };
    const auto offset = root.duration.defaultDuration() * 0.4;
    const double before = covered();
    proc->setStartOffset(offset);
    CHECK(layers().front().view->x() < -0.35 * before);
    CHECK(covered() > 1.35 * before);

    proc->setLoopDuration(root.duration.defaultDuration() * 0.5);
    proc->setLoops(true);
    CHECK(layers().size() >= 2);
    covered();
    proc->setLoops(false);
    covered();

    pres->setZoomRatio(pres->zoomRatio() / 1.5);
    score::test::settle();
    covered();
    proc->setStartOffset(offset * -1.);
    CHECK(std::abs(covered() - widthOf(layers().front())) < 1.);
    proc->setStartOffset(TimeVal::zero());
    CHECK(std::abs(covered() - widthOf(layers().front())) < 1.);
  });
}

TEST_CASE("the address stays in the slot with a start offset", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.fill();
    const auto address = [&] {
      score::test::settle();
      const auto* slot = r.view->parentItem();
      REQUIRE(slot);
      const QSize size{100, 9};
      QImage img{size, QImage::Format_ARGB32};
      img.fill(Qt::black);
      QPainter p{&img};
      const QPointF at{0., View::headerHeight + r.view->laneHeight()};
      r.scene->render(&p, img.rect(), QRectF{slot->mapToScene(at), size});
      int n = 0;
      for(int y = 0; y < size.height(); y++)
        for(int x = 1; x < size.width(); x++)
          n += qGray(img.pixel(x, y)) > 80;
      return n;
    };
    const int whole = address();
    REQUIRE(whole > 10);
    r.proc->setStartOffset(r.view->dateAt(60.));
    REQUIRE(r.view->pos().x() < -50.);
    CHECK(address() == whole);
  });
}

TEST_CASE("what a drag replaces is shown", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.fill();
    struct Tips : QObject
    {
      QString last;
      bool eventFilter(QObject*, QEvent* e) override
      {
        if(e->type() == QEvent::StatusTip)
          last = static_cast<QStatusTipEvent*>(e)->tip();
        return false;
      }
    } tips;
    REQUIRE(ctx.mainWindow);
    ctx.mainWindow->installEventFilter(&tips);
    const auto before = r.proc->messages();
    const auto marks = [&](int x) {
      return r.render().pixel(x - 3, int(r.laneY(0)))
             == score::Skin::instance().Warn2.color().rgb();
    };
    // To the date of the next one, exactly
    r.view->snap = [&](TimeVal t) {
      return r.view->x(t) > 75. ? before[4].date : t;
    };
    const QPointF from{50, r.laneY(0)}, on{80, r.laneY(0)};
    const auto move = [&](QEvent::Type type, QPointF p) {
      r.mouse(type, p, from, Qt::LeftButton);
    };
    move(QEvent::GraphicsSceneMousePress, from);
    move(QEvent::GraphicsSceneMouseMove, {65, on.y()});
    CHECK(r.view->replaced().empty());
    CHECK(!marks(80));
    move(QEvent::GraphicsSceneMouseMove, on);
    CHECK(r.view->replaced() == std::vector<int64_t>{4});
    CHECK(marks(80));
    move(QEvent::GraphicsSceneMouseRelease, on);
    CHECK(r.proc->messages().size() == 5);
    CHECK(r.view->replaced().empty());
    CHECK(score::test::wait_until([&] { return tips.last.contains("1"); }, 3000));
    CHECK(tips.last.contains("replaced"));
    r.doc->commandStack().undo();
    CHECK(r.proc->messages() == before);

    // Those that are dropped too
    QMimeData mime;
    Mime<State::MessageList>::Serializer{mime}.serialize({{address("dev:/a"), 8.f}});
    for(auto type : {QEvent::GraphicsSceneDragEnter, QEvent::GraphicsSceneDragMove})
    {
      QGraphicsSceneDragDropEvent e{type};
      e.setPos(on);
      e.setScenePos(r.view->mapToScene(on));
      e.setMimeData(&mime);
      e.setPossibleActions(Qt::CopyAction);
      e.setProposedAction(Qt::CopyAction);
      r.scene->sendEvent(r.view, &e);
    }
    CHECK(r.view->replaced() == std::vector<int64_t>{4});
    CHECK(marks(80));
    ctx.mainWindow->removeEventFilter(&tips);
  });
}

TEST_CASE("the last message sent is lit", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.fill();
    const auto before = r.render();
    const int y = int(View::headerHeight + r.view->laneHeight() - 1);
    const auto lit = [&](int x) { return r.render().pixel(x, y) != before.pixel(x, y); };
    const auto& all = r.proc->messages();
    r.proc->setLastSent({{r.proc->lanes()[0].id, all[2].date}});
    CHECK(!lit(35));
    CHECK(lit(65));
    CHECK(!lit(95));
    r.proc->setLastSent({{r.proc->lanes()[0].id, all[4].date}});
    CHECK(!lit(65));
    CHECK(lit(95));
    r.proc->setLastSent({});
    CHECK(!lit(95));
  });
}

TEST_CASE("dense messages are drawn once a column of pixels", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    const int64_t dur = r.proc->duration().impl;
    constexpr int count = 400000;
    DatedMessages many;
    many.reserve(count);
    for(int i = 0; i < count; i++)
      many.push_back(
          {TimeVal{dur * (i / 4) / (count / 4)},
           {address(QStringLiteral("dev:/%1").arg(i % 4)), float(i % 100)},
           i % 4 == 0 ? std::optional{Kind::Event} : std::nullopt});
    r.proc->apply(addMessages(*r.proc, many));
    REQUIRE(r.proc->messages().size() == count);

    r.render();
    CHECK(r.view->marksDrawn() > 4 * 50);
    CHECK(r.view->marksDrawn() <= 4 * int64_t(r.view->width() + 2));
  });
}

TEST_CASE("the menu of a lane changes what it does", "[messages][menu][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.fill();
    const auto trigger = [&](const QString& text) {
      QMenu menu;
      r.presenter->fillContextMenu(
          menu, {}, r.view->mapToScene(QPointF{65, r.laneY(0)}),
          ctx.applicationPlugin<Process::ApplicationPlugin>().layerContextMenuRegistrar());
      for(auto* a : menu.findChildren<QAction*>())
        if(a->text() == text)
        {
          a->trigger();
          return true;
        }
      return false;
    };
    const auto lanes = r.proc->lanes();
    CHECK(trigger("Mute"));
    CHECK(r.proc->lanes()[0].muted);
    r.doc->commandStack().undo();
    CHECK(trigger("Holds its value"));
    CHECK(r.proc->lanes()[0].kind == Kind::Event);
    r.doc->commandStack().undo();
    CHECK(trigger("Remove address"));
    CHECK(r.proc->lanes().size() == 1);
    r.doc->commandStack().undo();
    CHECK(r.proc->lanes() == lanes);
  });
}

TEST_CASE("the inspector lists the addresses and edits them", "[messages][inspector][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.fill();
    auto widgets = ctx.interfaces<Inspector::InspectorWidgetList>().make(
        r.doc->context(), {r.proc}, nullptr);
    REQUIRE(!widgets.empty());
    QTreeWidget* tree{};
    for(auto* w : widgets)
      if(auto* list = w->findChild<QWidget*>("MessagesInspectorWidget"))
        tree = list->findChild<QTreeWidget*>();
    REQUIRE(tree);
    REQUIRE(tree->topLevelItemCount() == 2);
    CHECK(tree->topLevelItem(0)->text(0) == "dev:/a");
    CHECK(tree->topLevelItem(0)->checkState(1) == Qt::Checked);
    CHECK(tree->topLevelItem(1)->checkState(1) == Qt::Unchecked);

    const auto lanes = r.proc->lanes();
    const int steps = r.steps();
    tree->topLevelItem(0)->setCheckState(2, Qt::Checked);
    score::test::settle();
    CHECK(r.steps() == steps + 1);
    CHECK(r.proc->lanes()[0].muted);
    CHECK(tree->topLevelItem(0)->checkState(2) == Qt::Checked);

    tree->topLevelItem(0)->setText(0, "dev:/renamed");
    score::test::settle();
    CHECK(r.proc->lanes()[0].address == address("dev:/renamed"));
    // Another lane's address: refused, and shown as it was
    tree->topLevelItem(0)->setText(0, "dev:/bang");
    score::test::settle();
    CHECK(r.steps() == steps + 2);
    CHECK(tree->topLevelItem(0)->text(0) == "dev:/renamed");

    r.doc->commandStack().undo();
    r.doc->commandStack().undo();
    score::test::settle();
    CHECK(r.proc->lanes() == lanes);
    CHECK(tree->topLevelItem(0)->text(0) == "dev:/a");

    // The field is empty again after an address is added
    auto* add = tree->parentWidget()->findChild<Process::AddressAccessorEditWidget*>();
    REQUIRE(add);
    auto* line = add->findChild<QLineEdit*>();
    REQUIRE(line);
    CHECK(line->text().isEmpty());
    line->setText("dev:/added");
    line->editingFinished();
    score::test::settle();
    REQUIRE(r.proc->lanes().size() == 3);
    CHECK(r.proc->lanes()[2].address == address("dev:/added"));
    CHECK(line->text().isEmpty());
    for(auto* w : widgets)
      delete w;
  });
}

TEST_CASE("an address removed in the inspector is not drawn any more", "[messages][inspector][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.fill();
    auto widgets = ctx.interfaces<Inspector::InspectorWidgetList>().make(
        r.doc->context(), {r.proc}, nullptr);
    REQUIRE(widgets.size() == 1);
    const std::unique_ptr<QWidget> panel{widgets[0]};
    auto* list = panel->findChild<QWidget*>("MessagesInspectorWidget");
    REQUIRE(list);
    auto* tree = list->findChild<QTreeWidget*>();
    REQUIRE(tree);
    panel->resize(400, 800);
    panel->show();
    REQUIRE(score::test::wait_until([&] { return panel->windowHandle()->isExposed(); }));
    score::test::settle();
    REQUIRE(tree->topLevelItemCount() == 2);

    const auto click = [&](QWidget& w, QPoint at) {
      const QPointF in = w.mapTo(panel.get(), at);
      const QPointF global = panel->mapToGlobal(in);
      auto window = panel->windowHandle();
      for(auto [type, buttons] :
          {std::pair{QEvent::MouseMove, Qt::NoButton},
           std::pair{QEvent::MouseButtonPress, Qt::LeftButton},
           std::pair{QEvent::MouseButtonRelease, Qt::NoButton}})
      {
        QWindowSystemInterface::handleMouseEvent(
            window, in, global, buttons,
            type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, type);
        QWindowSystemInterface::flushWindowSystemEvents();
      }
      score::test::settle();
    };

    // What is on the screen: painting the list again would hide what stays
    const auto drawn = [&](const QRect& place) {
      const QRect at{tree->viewport()->mapTo(panel.get(), place.topLeft()), place.size()};
      const auto img = panel->screen()
                           ->grabWindow(
                               panel->winId(), at.x(), at.y(), at.width(), at.height())
                           .toImage();
      REQUIRE(!img.isNull());
      const auto back = img.pixel(img.width() - 1, img.height() - 1);
      for(int y = 0; y < img.height(); y++)
        for(int x = 0; x < img.width(); x++)
          if(img.pixel(x, y) != back)
            return true;
      return false;
    };
    const auto rect = [&](int row) {
      return tree->visualItemRect(tree->topLevelItem(row)).adjusted(2, 2, -2, -2);
    };
    const QRect first = rect(0), second = rect(1);
    REQUIRE(drawn(first));
    REQUIRE(drawn(second));

    click(*tree->viewport(), {20, first.center().y()});
    REQUIRE(tree->selectedItems().size() == 1);
    QPushButton* remove{};
    for(auto* b : list->findChildren<QPushButton*>())
      if(b->text() == "Remove")
        remove = b;
    REQUIRE(remove);
    click(*remove, remove->rect().center());
    score::test::run_events_for(300);
    REQUIRE(tree->topLevelItemCount() == 1);
    CHECK(drawn(first));
    CHECK_FALSE(drawn(second));
  });
}

TEST_CASE("a snapshot adds the values of the selected addresses", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    score::test::fake::registerFakeProtocol(ctx);
    auto& devices = r.doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    CommandDispatcher<>{r.doc->context().commandStack}.submit(
        new Explorer::Command::LoadDevice{
            devices, Device::Node{score::test::fake::fakeSettings("rec", {}), nullptr}});
    Device::Node* dev{};
    for(auto& n : devices.rootNode())
      if(n.get<Device::DeviceSettings>().name == "rec")
        dev = &n;
    REQUIRE(dev);
    for(auto [name, value] : {std::pair{"x", 0.25f}, {"y", 0.75f}})
    {
      Device::AddressSettings as;
      as.name = name;
      as.value = value;
      as.ioType = ossia::access_mode::BI;
      devices.updateProxy.addAddress(Device::NodePath{*dev}, as, dev->childCount());
    }

    auto& explorer = Explorer::deviceExplorerFromContext(r.doc->context());
    Explorer::DeviceExplorerView view;
    view.setModel(&explorer);
    explorer.setView(&view);
    for(auto& child : *dev)
      view.selectionModel()->select(
          explorer.modelIndexFromNode(child, 0),
          QItemSelectionModel::Select | QItemSelectionModel::Rows);

    const int steps = r.steps();
    r.presenter->snapshot(r.view->dateAt(50));
    CHECK(r.steps() == steps + 1);
    const auto state = r.proc->stateAt(r.view->dateAt(50));
    REQUIRE(state.size() == 2);
    CHECK(state[0].address == address("rec:/x"));
    CHECK(state[0].value == ossia::value{0.25f});
    CHECK(state[1].value == ossia::value{0.75f});
    explorer.setView(nullptr);
  });
}

namespace
{
QLineEdit* addressLine(const QDialog& dialog)
{
  const auto address = dialog.findChild<Process::AddressAccessorEditWidget*>();
  return address ? address->findChild<QLineEdit*>() : nullptr;
}
}

TEST_CASE("an empty process asks for an address", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    // The dialog itself, as typed: an address, Enter, a value, Enter
    int step = 0;
    QTimer typing;
    QObject::connect(&typing, &QTimer::timeout, &typing, [&] {
      auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
      if(!dialog)
        return;
      const auto enter = [](QWidget* w) {
        for(auto type : {QEvent::KeyPress, QEvent::KeyRelease})
        {
          QKeyEvent e{type, Qt::Key_Return, Qt::NoModifier, "\r"};
          QApplication::sendEvent(w, &e);
        }
      };
      if(step == 0)
      {
        auto* line = addressLine(*dialog);
        REQUIRE(line);
        line->setText("dev:/typed");
        step = 1;
        enter(line);
      }
      else if(step == 1)
      {
        auto* value = dialog->findChild<QDoubleSpinBox*>();
        REQUIRE(value);
        value->setValue(0.25);
        step = 2;
        enter(value);
      }
    });
    typing.start(50);
    const int steps = r.steps();
    const QPointF p{50, r.view->height() / 2.};
    r.mouse(QEvent::GraphicsSceneMouseDoubleClick, p, p, Qt::LeftButton);
    score::test::settle();
    CHECK(step == 2);
    CHECK(r.steps() == steps + 1);
    REQUIRE(r.proc->messages().size() == 1);
    CHECK(r.proc->lanes()[0].address == address("dev:/typed"));
    CHECK(r.proc->messages()[0].value == ossia::value{0.25f});
  });
}

TEST_CASE("OK takes an address which was just typed", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    int step = 0;
    QTimer typing;
    QObject::connect(&typing, &QTimer::timeout, &typing, [&] {
      auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
      if(!dialog || step++ > 0)
        return;
      auto* line = addressLine(*dialog);
      auto* ok = dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
      CHECK_FALSE(ok->isEnabled());
      score::test::keyClicks(*line, "dev:/typed");
      CHECK(ok->isEnabled());
      const auto at = ok->mapTo(dialog, QPoint{});
      const auto send = [&](QEvent::Type t) {
        const QPointF p = ok->rect().center();
        QMouseEvent ev{
            t, p, ok->mapToGlobal(p), Qt::LeftButton,
            t == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, {}};
        QApplication::sendEvent(ok, &ev);
      };
      // What a click does to the focus
      line->clearFocus();
      ok->setFocus(Qt::MouseFocusReason);
      send(QEvent::MouseButtonPress);
      QApplication::processEvents();
      const auto now = ok->mapTo(dialog, QPoint{});
      INFO(at.x() << " " << at.y() << ", " << now.x() << " " << now.y());
      CHECK(now == at);
      send(QEvent::MouseButtonRelease);
      if(dialog->isVisible())
        QTimer::singleShot(200, dialog, &QDialog::reject);
    });
    typing.start(50);
    const QPointF p{50, r.view->height() / 2.};
    r.mouse(QEvent::GraphicsSceneMouseDoubleClick, p, p, Qt::LeftButton);
    score::test::settle();
    CHECK(step > 0);
    REQUIRE(r.proc->messages().size() == 1);
    CHECK(r.proc->lanes()[0].address == address("dev:/typed"));
  });
}

TEST_CASE("the address that is seen is the one that is added", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    const auto confirm = GENERATE(Qt::Key_Return, Qt::Key_Enter, Qt::Key_unknown);
    CAPTURE(int(confirm));
    int step = 0;
    QTimer typing;
    QObject::connect(&typing, &QTimer::timeout, &typing, [&] {
      auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
      if(!dialog)
        return;
      const auto enter = [](QWidget* w, Qt::Key k) {
        for(auto type : {QEvent::KeyPress, QEvent::KeyRelease})
        {
          QKeyEvent e{type, k, Qt::NoModifier, "\r"};
          QApplication::sendEvent(w, &e);
        }
      };
      auto* line = addressLine(*dialog);
      switch(step++)
      {
        case 0:
          score::test::keyClicks(*line, "dev:/one");
          enter(line, Qt::Key_Return);
          break;
        case 1: {
          auto* value = dialog->findChild<QDoubleSpinBox*>();
          REQUIRE(value);
          value->setValue(0.75);
          line->setFocus();
          line->selectAll();
          score::test::keyClicks(*line, "dev:/two");
          if(confirm != Qt::Key_unknown)
            enter(line, confirm);
          else
            dialog->findChild<QDialogButtonBox*>()
                ->button(QDialogButtonBox::Ok)
                ->click();
          break;
        }
        case 2: {
          auto* value = dialog->findChild<QDoubleSpinBox*>();
          REQUIRE(value);
          CHECK(std::abs(value->value() - 0.75) < 1e-5);
          enter(value, Qt::Key_Return);
          break;
        }
        default:
          dialog->reject();
      }
    });
    typing.start(50);
    const QPointF p{50, r.view->height() / 2.};
    r.mouse(QEvent::GraphicsSceneMouseDoubleClick, p, p, Qt::LeftButton);
    score::test::settle();
    REQUIRE(r.proc->messages().size() == 1);
    CHECK(r.proc->lanes()[0].address == address("dev:/two"));
    CHECK(r.proc->messages()[0].value == ossia::value{0.75f});
  });
}

TEST_CASE("the arrows go from message to message", "[messages][keyboard][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.fill();
    const auto key = [&](Qt::Key k, Qt::KeyboardModifiers m = {}) {
      QKeyEvent e{QEvent::KeyPress, k, m};
      r.scene->sendEvent(r.view, &e);
    };
    using sel = std::vector<int64_t>;
    key(Qt::Key_Right);
    CHECK(r.view->selection() == sel{0});
    key(Qt::Key_Right);
    CHECK(r.view->selection() == sel{2});
    key(Qt::Key_Down);
    CHECK(r.view->selection() == sel{3});
    key(Qt::Key_Down);
    CHECK(r.view->selection() == sel{3});
    key(Qt::Key_Left);
    CHECK(r.view->selection() == sel{1});
    key(Qt::Key_Up);
    CHECK(r.view->selection() == sel{0});

    const auto before = r.proc->messages();
    const int steps = r.steps();
    key(Qt::Key_Right, Qt::AltModifier);
    CHECK(r.steps() == steps + 1);
    REQUIRE(r.view->selection().size() == 1);
    const auto moved = r.proc->messages()[r.view->selection()[0]];
    CHECK(moved.value == before[0].value);
    CHECK(std::abs(r.view->x(moved.date) - 21.) < 0.1);
    r.doc->commandStack().undo();
    CHECK(r.proc->messages() == before);
  });
}

TEST_CASE("the inspector edits the selected messages", "[messages][inspector][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.fill();
    // Clicking in the lanes shows the process
    r.click({50, r.laneY(0)});
    score::test::settle();
    const auto shown = r.doc->context().selectionStack.currentSelection();
    REQUIRE(shown.size() == 1);
    CHECK(shown.at(0).data() == r.proc);

    auto widgets = ctx.interfaces<Inspector::InspectorWidgetList>().make(
        r.doc->context(), {r.proc}, nullptr);
    QWidget* list{};
    for(auto* w : widgets)
      if(auto* l = w->findChild<QWidget*>("MessagesInspectorWidget"))
        list = l;
    REQUIRE(list);
    score::TimeSpinBox* date{};
    for(auto* w : list->findChildren<score::TimeSpinBox*>())
      date = w;
    REQUIRE(date);
    auto* value = list->findChild<Explorer::AddressValueWidget*>();
    REQUIRE(value);
    CHECK(value->get() == ossia::value{2.f});
    CHECK(date->time() == r.proc->messages()[2].date);

    // Typed: one step
    const auto before = r.proc->messages();
    const int steps = r.steps();
    auto* spin = value->findChild<QDoubleSpinBox*>();
    REQUIRE(spin);
    for(double x : {3., 3.5, 4.})
      spin->setValue(x);
    score::test::run_events_for(1000);
    CHECK(r.steps() == steps + 1);
    CHECK(r.proc->messages()[2].value == ossia::value{4.f});
    CHECK(r.view->selection() == std::vector<int64_t>{2});
    CHECK(list->findChild<Explorer::AddressValueWidget*>() == value);

    // Another one is selected before the value is taken: it is for the first one
    spin->setValue(4.5);
    r.proc->selectMessages({0});
    score::test::run_events_for(100);
    CHECK(r.steps() == steps + 2);
    CHECK(r.proc->messages()[2].value == ossia::value{4.5f});
    CHECK(r.proc->messages()[0].value == before[0].value);
    CHECK(r.view->selection() == std::vector<int64_t>{0});
    r.doc->commandStack().undo();
    r.proc->selectMessages({2});
    score::test::settle();

    date->setTime(r.view->dateAt(60));
    date->editingFinished();
    CHECK(r.steps() == steps + 2);
    CHECK(r.proc->messages()[r.view->selection().at(0)].date == r.view->dateAt(60));
    r.doc->commandStack().undo();
    r.doc->commandStack().undo();
    CHECK(r.proc->messages() == before);

    // Delete from the lanes with nothing selected leaves the process
    CHECK(r.view->selection().empty());
    r.view->setFocus();
    if(r.view->hasFocus())
      CHECK(r.presenter->remove());
    for(auto* w : widgets)
      delete w;
  });
}

TEST_CASE("the inspector outlives the process it shows", "[messages][inspector][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.fill();
    auto widgets = ctx.interfaces<Inspector::InspectorWidgetList>().make(
        r.doc->context(), {r.proc}, nullptr);
    score::test::settle();
    // Selected, then removed before the inspector gets to show it
    r.proc->selectMessages({2});
    r.doc->commandStack().undo();
    REQUIRE_FALSE(r.view);
    score::test::run_events_for(600);
    for(auto* w : widgets)
      delete w;
  });
}

TEST_CASE("lanes that do not fit are scrolled to", "[messages][scroll][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    DatedMessages many;
    for(int i = 0; i < 120; i++)
      many.push_back(
          {r.view->dateAt(30), {address(QString{"dev:/lane/%1"}.arg(i)), float(i)}, {}});
    r.proc->apply(addMessages(*r.proc, many));
    REQUIRE(r.proc->lanes().size() == 120);

    auto& view = *r.view;
    CHECK(view.laneHeight() == View::minLaneHeight);
    REQUIRE(view.maxScroll() > 0.);
    CHECK(view.scroll() == 0.);

    const auto wheel = [&](int delta) {
      QGraphicsSceneWheelEvent e{QEvent::GraphicsSceneWheel};
      e.setPos({50, 50});
      e.setScenePos(view.mapToScene(QPointF{50, 50}));
      e.setDelta(delta);
      e.setOrientation(Qt::Vertical);
      e.setAccepted(false);
      r.scene->sendEvent(&view, &e);
      return e.isAccepted();
    };
    // At the top, the wheel up is for what is around
    CHECK_FALSE(wheel(120));
    CHECK(wheel(-120));
    CHECK(view.scroll() == 2. * View::minLaneHeight);
    // A click is on the lane that is seen there
    r.click({30, View::headerHeight + 0.5 * View::minLaneHeight});
    REQUIRE(view.selection().size() == 1);
    CHECK(r.proc->laneIndex(r.proc->messages()[view.selection()[0]].lane) == 2);

    for(int i = 0; i < 200 && wheel(-120); i++)
      ;
    CHECK(view.scroll() == view.maxScroll());
    CHECK(view.laneTop(119) + view.laneHeight() == Catch::Approx(view.height()));

    // What is pasted or selected out of sight is scrolled to
    r.proc->selectMessages({0});
    CHECK(view.scroll() == 0.);

    // No more room to scroll: back in range
    view.setScroll(100.);
    view.setHeight(View::headerHeight + 120 * View::minLaneHeight);
    CHECK(view.maxScroll() == 0.);
    CHECK(view.scroll() == 0.);
  });
}

TEST_CASE("values are written as they are read", "[messages]")
{
  using V = ossia::value;
  CHECK(shortText(V{true}) == "true");
  CHECK(shortText(V{0.25f}) == "0.25");
  CHECK(shortText(V{ossia::make_vec(1.f, 2.5f, 3.f)}) == "[1, 2.5, 3]");
  CHECK(
      shortText(V{std::vector<V>{1, std::string{"a"}, std::vector<V>{2, 3}}})
      == "[1, \"a\", [2, 3]]");
  CHECK(shortText(V{std::vector<V>{}}) == "[]");
  CHECK(shortText(V{std::string{}}) == "\"\"");
  CHECK(shortText(V{std::string(5000, 'x')}, 20).size() == 21);
  CHECK(shortText(V{std::vector<V>(5000, V{1})}, 20).size() < 40);
}

TEST_CASE("the hint of an empty messages process fits in a small node", "[messages][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Rig r{ctx};
    r.view->setHeight(100.);
    for(double width : {400., 200., 120.})
    {
      CAPTURE(width);
      r.view->setWidth(width);
      const auto img = r.render();
      const auto ink = [&](int from, int to) {
        int n = 0;
        for(int y = 0; y < img.height(); y++)
          for(int x = from; x < to; x++)
            n += img.pixel(x, y) != qRgb(0, 0, 0);
        return n;
      };
      CHECK(ink(0, img.width()) > 100);
      CHECK(ink(0, 3) == 0);
      CHECK(ink(img.width() - 3, img.width()) == 0);
    }
  });
}
