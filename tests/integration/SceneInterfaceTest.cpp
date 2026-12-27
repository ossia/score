// What the interface shows and edits of the scenes: the list in the inspector
// of an interval, the scene that plays in its header, the states that launch
// one, the table of an inlet that follows them.

#include <Scenario/Document/ScenarioEditor.hpp>
#include <score/serialization/MimeVisitor.hpp>
#include <Inspector/InspectorWidgetList.hpp>
#include <Scenario/Inspector/ObjectTree/ObjectItemModel.hpp>
#include <Scenario/Commands/Scene/SceneProcessCommands.hpp>
#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortContextMenu.hpp>
#include <Process/Dataflow/PortListWidget.hpp>
#include <Effect/EffectLayer.hpp>
#include <Process/Preset.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/Scene/SceneFollow.hpp>

#include <State/Widgets/Values/TypeComboBox.hpp>

#include <Dataflow/PortItem.hpp>
#include <Explorer/Commands/Remove.hpp>
#include <Inspector/InspectorLayout.hpp>
#include <Magnetism/MagnetismAdjuster.hpp>
#include <State/MessageListSerialization.hpp>
#include <LocalTree/ScriptableScenarioComponent.hpp>
#include <Automation/AutomationModel.hpp>
#include <Curve/Point/CurvePointView.hpp>
#include <Curve/Point/CurvePointModel.hpp>
#include <Curve/CurveModel.hpp>
#include <Curve/Segment/Power/PowerSegment.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Metadata/ChangeElementLabel.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Commands/State/SnapshotProcess.hpp>
#include <Scenario/Application/Drops/DropAddress.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Document/Interval/FullView/FullViewIntervalPresenter.hpp>
#include <Scenario/Document/Interval/FullView/FullViewIntervalView.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SceneModel.hpp>
#include <Scenario/Document/Interval/SceneButton.hpp>
#include <Scenario/Document/Interval/SceneLaunchBar.hpp>
#include <Scenario/Document/Interval/SceneReadoutBar.hpp>
#include <Scenario/Document/Interval/SceneRow.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/Interval/SlotHeader.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalPresenter.hpp>
#include <Scenario/Document/Interval/Temporal/TemporalIntervalView.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentView.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentViewConstants.hpp>
#include <Scenario/Document/State/StatePresenter.hpp>
#include <Scenario/Document/State/ItemModel/ValueItemDelegate.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/State/StateView.hpp>
#include <Scenario/Inspector/Expression/ExpressionEditorWidget.hpp>
#include <Scenario/Inspector/Expression/TriggerExpressionWidget.hpp>
#include <Scenario/Inspector/MetadataWidget.hpp>
#include <Scenario/Inspector/Scene/SceneFollowDialog.hpp>
#include <Scenario/Inspector/Scene/SceneList.hpp>
#include <Scenario/Inspector/Scene/SceneMessagesModel.hpp>
#include <Scenario/Inspector/Scene/SceneLevelWidget.hpp>
#include <Scenario/Inspector/Scene/ScenesWidget.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/graphics/TextItem.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/QuantificationWidget.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentView.hpp>
#include <core/view/CentralViewStack.hpp>

#include <ossia/detail/algorithms.hpp>

#include <ossia-qt/metatypes.hpp>

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <qpa/qplatformdrag.h>
#include <qpa/qwindowsysteminterface.h>
#include <QContextMenuEvent>
#include <QDoubleSpinBox>
#include <QDropEvent>
#include <QFile>
#include <QGraphicsLineItem>
#include <QGraphicsScene>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QInputDialog>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPaintEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QPainter>
#include <QPlainTextEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QScrollBar>
#include <QSpinBox>
#include <QMainWindow>
#include <QStatusTipEvent>
#include <QStyleOptionGraphicsItem>
#include <QTableView>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <cmath>
#include <cstdlib>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <score_test/App.hpp>
#include <score_test/Box.hpp>
#include <score_test/Document.hpp>
#include <score_test/Explorer.hpp>
#include <score_test/Keyboard.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>
#include <score_test/Scriptable.hpp>

using namespace Scenario::Command;
using score::test::base_interval;
using score::test::process_events;

namespace
{
const QString smooth_uuid = QStringLiteral("bf603921-5a48-4aa5-9bc1-48a762be6467");

QStringList names(const Scenario::IntervalModel& itv)
{
  QStringList res;
  if(auto s = itv.scenes())
    for(const auto& scene : s->scenes)
      res << scene.name;
  return res;
}

void click(QWidget& w, QPoint pos)
{
  for(auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
  {
    QMouseEvent e{
        type,
        pos,
        w.mapToGlobal(pos),
        Qt::LeftButton,
        type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
        Qt::NoModifier};
    QApplication::sendEvent(&w, &e);
  }
}

void wait(int ms)
{
  score::test::wait_until([] { return false; }, ms);
}

State::Expression parsed(const char* text)
{
  return State::parseExpression(QString::fromUtf8(text)).value();
}

void key(QWidget& w, Qt::Key k)
{
  QKeyEvent e{QEvent::KeyPress, k, Qt::NoModifier};
  QApplication::sendEvent(&w, &e);
}
}

TEST_CASE("An interval without scenes any more keeps how they are launched", "[integration][scenes]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    Process::SceneSettings s;
    s.quantization = 4.;
    s.lastId = 7;
    itv.setScenes(s, true);
    REQUIRE(!itv.scenes());
    for(auto other : {score::test::reload_via_json(app, *doc),
                      score::test::reload_via_bytes(app, *doc)})
    {
      REQUIRE(other);
      auto& same = base_interval(*other);
      CHECK(!same.scenes());
      REQUIRE(same.sceneSettings());
      CHECK(*same.sceneSettings() == s);
    }
  });
}

TEST_CASE("the list of scenes in the inspector", "[integration][scenes][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    using Part = Scenario::SceneList::Part;
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    auto& stack = doc->commandStack();
    Scenario::ScenesWidget w{itv, doc->context(), nullptr};
    // The width of the inspector by default
    w.resize(218, 400);
    w.show();
    REQUIRE(w.minimumSizeHint().width() <= 218);
    auto list = static_cast<Scenario::SceneList*>(w.findChild<QListWidget*>("SceneList"));
    auto press = [&](const char* name) {
      auto b = w.findChild<QToolButton*>(QLatin1String(name));
      REQUIRE(b);
      REQUIRE(b->isEnabled());
      b->click();
    };
    auto edited = [&] { return list->findChild<QLineEdit*>(); };
    auto type = [&](const QString& text) {
      auto edit = edited();
      REQUIRE(edit);
      edit->setText(text);
      key(*edit, Qt::Key_Return);
      process_events();
    };
    REQUIRE(list);
    REQUIRE(list->count() == 0);

    // The name of a new one is typed at once, and Enter only ends that
    press("AddScene");
    CHECK(stack.canUndo());
    type("Verse");
    CHECK(stack.currentIndex() == 1);
    // The first one lasts as long as the interval
    REQUIRE(itv.sceneMarkers().size() == 1);
    CHECK(itv.sceneMarkers()[0].date == TimeVal::zero());
    CHECK(itv.sceneMarkers()[0].scene == itv.scenes()->scenes[0].id);
    press("AddScene");
    REQUIRE(edited()->selectedText() == "Scene B");
    type("Scene 2");
    CHECK(stack.currentIndex() == 2);
    CHECK(itv.sceneMarkers().size() == 1);
    stack.undo();
    REQUIRE(names(itv) == QStringList{"Verse"});
    stack.redo();
    list->setCurrentRow(1);
    REQUIRE(names(itv) == QStringList{"Verse", "Scene 2"});
    REQUIRE(list->currentRow() == 1);
    REQUIRE(w.minimumSizeHint().width() <= 218);

    // Nothing plays: there is nothing to launch
    std::vector<Process::SceneRequest> asked;
    QObject::connect(
        &itv, &Scenario::IntervalModel::sceneRequested, &w,
        [&](const Process::SceneRequest& r) { asked.push_back(r); });
    click(*list->viewport(), list->partRect(0, Part::Launch).center());
    REQUIRE(asked.empty());
    const auto told = w.findChild<QLabel*>("SceneStatus");
    CHECK(told->text() == "Not playing");
    CHECK(told->fontMetrics().horizontalAdvance(told->text()) <= told->width());
    CHECK(!QToolTip::isVisible());
    const auto hovered = [&](QPoint at) {
      auto& v = *list->viewport();
      QMouseEvent move{
          QEvent::MouseMove, at, v.mapToGlobal(at), Qt::NoButton, Qt::NoButton, {}};
      QApplication::sendEvent(&v, &move);
      QHelpEvent help{QEvent::ToolTip, at, v.mapToGlobal(at)};
      QApplication::sendEvent(&v, &help);
      CHECK(!QToolTip::isVisible());
    };
    hovered(list->partRect(0, Part::Name).center());
    CHECK(told->text() == "0 - Verse");
    hovered(list->partRect(1, Part::Launch).center());
    CHECK(told->text() == "Not playing");

    Process::SceneStatus status;
    status.running = true;
    itv.setSceneStatus(status);
    hovered(list->partRect(1, Part::Launch).center());
    CHECK(told->text() == "Launch 1 - Scene 2");
    QEvent leave{QEvent::Leave};
    QApplication::sendEvent(list->viewport(), &leave);
    CHECK(!told->text().startsWith("Launch"));
    const int index = stack.currentIndex();
    click(*list->viewport(), list->partRect(0, Part::Launch).center());
    REQUIRE(asked.size() == 1);
    REQUIRE(asked[0].scene == ossia::value{0});
    REQUIRE(asked[0].asker == Process::SceneAsker::Interface);
    REQUIRE(list->currentRow() == 1);
    REQUIRE(stack.currentIndex() == index);
    {
      const auto at = list->partRect(0, Part::Launch).center();
      for(auto type : {QEvent::MouseButtonDblClick, QEvent::MouseButtonRelease})
      {
        QMouseEvent e{
            type, at, list->viewport()->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, {}};
        QApplication::sendEvent(list->viewport(), &e);
      }
      REQUIRE(asked.size() == 1);
    }

    // Return stops the score, here as elsewhere
    for(auto k : {Qt::Key_Return, Qt::Key_Enter})
    {
      QKeyEvent shortcut{QEvent::ShortcutOverride, k, Qt::NoModifier};
      shortcut.ignore();
      QApplication::sendEvent(list, &shortcut);
      REQUIRE(!shortcut.isAccepted());
      key(*list, k);
      REQUIRE(asked.size() == 1);
    }

    // The Enter that ends a name launches nothing
    list->editItem(list->item(1));
    type("Scene 2");
    REQUIRE(asked.size() == 1);

    status.current = itv.scenes()->scenes[0].id;
    status.asker = Process::SceneAsker::Interface;
    status.pending = itv.scenes()->scenes[1].id;
    status.pendingAsker = Process::SceneAsker::State;
    itv.setSceneStatus(status);
    auto shown = w.findChild<QLabel*>("SceneStatus");
    REQUIRE(shown->text() == "0 - Verse > 1 - Scene 2");
    REQUIRE(
        shown->toolTip()
        == "Playing: 0 - Verse, launched by hand\nNext: 1 - Scene 2, launched from a state\n"
           "Next marker: 0 - Verse at 1.1");
    itv.setSceneStatus({});
    REQUIRE(shown->text().isEmpty());

    // The color, from its own square
    click(*list->viewport(), list->partRect(0, Part::Color).center());
    process_events();
    auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    REQUIRE(menu);
    const auto color = itv.scenes()->scenes[0].color;
    menu->actions().back()->trigger();
    menu->close();
    REQUIRE(!(itv.scenes()->scenes[0].color == color));
    REQUIRE(list->currentRow() == 1);
    stack.undo();

    // The menu of a row
    auto choose = [&](int row, const QString& name) {
      const auto pos = list->partRect(row, Part::Name).center();
      QContextMenuEvent e{
          QContextMenuEvent::Mouse, pos, list->viewport()->mapToGlobal(pos)};
      QApplication::sendEvent(list->viewport(), &e);
      auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
      REQUIRE(menu);
      const auto actions = menu->actions();
      const auto it
          = ossia::find_if(actions, [&](QAction* a) { return a->text() == name; });
      REQUIRE(it != actions.end());
      const bool enabled = (*it)->isEnabled();
      if(enabled)
        (*it)->trigger();
      menu->close();
      process_events();
      return enabled;
    };
    REQUIRE(!choose(0, "Launch"));
    REQUIRE(!choose(0, "Move up"));
    REQUIRE(choose(0, "Move down"));
    REQUIRE(names(itv) == QStringList{"Scene 2", "Verse"});
    stack.undo();
    REQUIRE(choose(1, "Duplicate"));
    REQUIRE(names(itv) == QStringList{"Verse", "Scene 2", "Scene 2.1"});
    REQUIRE(list->currentRow() == 2);
    key(*list, Qt::Key_Delete);
    REQUIRE(names(itv) == QStringList{"Verse", "Scene 2"});
    REQUIRE(choose(0, "Rename"));
    type("Couplet");
    REQUIRE(names(itv) == QStringList{"Couplet", "Scene 2"});
    REQUIRE(!choose(0, "Update with the current values"));
  });
}

TEST_CASE("a scene that waits blinks in the list", "[integration][scenes][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    CommandDispatcher<> cmd{doc->context().commandStack};
    for(auto name : {"Verse", "Chorus", "Bridge"})
      cmd.submit(new AddScene{itv, name});
    Scenario::ScenesWidget w{itv, doc->context(), nullptr};
    w.resize(218, 400);
    w.show();
    auto list = static_cast<Scenario::SceneList*>(w.findChild<QListWidget*>("SceneList"));
    REQUIRE(list);
    list->setCurrentRow(2);
    process_events();

    struct Repaints final : QObject
    {
      int count{};
      bool eventFilter(QObject*, QEvent* e) override
      {
        count += e->type() == QEvent::Paint;
        return false;
      }
    } repaints;
    list->viewport()->installEventFilter(&repaints);
    // How the triangle of a scene looks over two periods
    const auto looks = [&](int row) {
      std::vector<QImage> seen;
      for(int i = 0; i < 20; i++)
      {
        const auto img = list->viewport()
                             ->grab(list->partRect(row, Scenario::SceneList::Part::Launch))
                             .toImage();
        if(!ossia::contains(seen, img))
          seen.push_back(img);
        wait(50);
      }
      return seen.size();
    };

    Process::SceneStatus status;
    status.running = true;
    status.current = itv.scenes()->scenes[0].id;
    itv.setSceneStatus(status);
    CHECK(looks(0) == 1);
    CHECK(looks(1) == 1);

    // What plays stands out when it is selected too
    const auto selectedTriangle = [&](int row) {
      list->setCurrentRow(row);
      const auto at = list->partRect(row, Scenario::SceneList::Part::Launch);
      return list->viewport()->grab(at).toImage().pixelColor(at.width() / 2, at.height() / 2);
    };
    CHECK(selectedTriangle(0) != selectedTriangle(2));

    status.pending = itv.scenes()->scenes[1].id;
    itv.setSceneStatus(status);
    CHECK(looks(0) == 1);
    CHECK(looks(1) == 2);
    repaints.count = 0;
    wait(1100);
    CHECK(repaints.count >= 3);

    status.current = std::exchange(status.pending, std::nullopt);
    itv.setSceneStatus(status);
    CHECK(looks(1) == 1);
    repaints.count = 0;
    wait(600);
    CHECK(repaints.count == 0);
  });
}

TEST_CASE("the selected scene stays the same one", "[integration][scenes][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    auto& stack = doc->commandStack();
    CommandDispatcher<> disp{doc->context().commandStack};
    for(auto name : {"A", "B", "C"})
      disp.submit(new AddScene{itv, name});
    Scenario::ScenesWidget w{itv, doc->context(), nullptr};
    auto list = w.findChild<QListWidget*>("SceneList");
    REQUIRE(list);
    const auto selected = [&] {
      const auto& scenes = itv.scenes()->scenes;
      return ossia::valid_index(list->currentRow(), scenes)
                 ? scenes[list->currentRow()].name
                 : QString{};
    };
    const auto id = [&](int row) { return Id<Process::Scene>{itv.scenes()->scenes[row].id}; };

    list->setCurrentRow(1);
    disp.submit(new MoveScene{itv, id(1), 0});
    CHECK(names(itv) == QStringList{"B", "A", "C"});
    CHECK(selected() == "B");
    stack.undo();
    CHECK(selected() == "B");
    stack.redo();
    CHECK(selected() == "B");
    disp.submit(new RemoveScene{itv, id(1)});
    CHECK(selected() == "B");
    stack.undo();
    CHECK(selected() == "B");
    // It is gone: the one in its place
    disp.submit(new RemoveScene{itv, id(0)});
    CHECK(selected() == "A");
  });
}

TEST_CASE("the values of a scene are read again", "[integration][scenes][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new AddScene{itv, "Reveal"});
    score::test::OscExplorer osc{doc->context()};
    Device::AddressSettings xy;
    xy.name = "xy";
    xy.value = ossia::vec2f{0.8f, 0.f};
    xy.ioType = ossia::access_mode::BI;
    osc.devices.explorer().addAddress(const_cast<Device::Node*>(&osc.node({})), xy, 0);
    process_events();
    const auto message = [](const char* a, ossia::value v) {
      const auto addr = State::parseAddressAccessor(QString::fromUtf8(a));
      REQUIRE(addr);
      return State::Message{*addr, std::move(v)};
    };
    disp.submit(new SetSceneMessages{
        itv, itv.scenes()->scenes[0].id,
        State::MessageList{
            message("dev:/xy@[1]", 0.2f), message("dev:/xy@[0]", 0.2f),
            message("dev:/xy@[3]", 0.3f), message("dev:/xy", ossia::vec2f{})}});
    Scenario::ScenesWidget w{itv, doc->context(), nullptr};
    w.findChild<QListWidget*>("SceneList")->setCurrentRow(0);
    w.findChild<QToolButton*>("UpdateSceneMessages")->click();
    const auto& messages = itv.scenes()->scenes[0].messages;
    REQUIRE(messages.size() == 4);
    CHECK(messages[0].value == ossia::value{0.f});
    CHECK(messages[1].value == ossia::value{0.8f});
    CHECK(messages[2].value == ossia::value{0.3f});
    CHECK(messages[3].value == ossia::value{ossia::vec2f{0.8f, 0.f}});
  });
}

TEST_CASE("when the scenes start is set in the inspector", "[integration][scenes][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    auto& stack = doc->commandStack();
    Scenario::ScenesWidget w{itv, doc->context(), nullptr};
    w.resize(218, 400);
    w.show();
    CommandDispatcher<>{doc->context().commandStack}.submit(new AddScene{itv, "Verse"});
    process_events();
    REQUIRE(w.minimumSizeHint().width() <= 218);

    auto late = w.findChild<QSpinBox*>("SceneLateTolerance");
    REQUIRE(late);
    REQUIRE(late->isVisible());
    const auto tolerance = [&] { return itv.scenes()->lateTolerance.count(); };
    const auto before = tolerance();
    const int index = stack.currentIndex();

    // The notches of a wheel are one edit
    late->setFocus();
    process_events();
    for(int i = 0; i < 5; i++)
    {
      const QPointF pos{late->rect().center()};
      QWheelEvent e{pos,           late->mapToGlobal(pos), {},
                    QPoint{0, 120}, Qt::NoButton,          Qt::NoModifier,
                    Qt::NoScrollPhase, false};
      QApplication::sendEvent(late, &e);
    }
    CHECK(late->value() == before + 5);
    REQUIRE(score::test::wait_until([&] { return tolerance() == before + 5; }));
    CHECK(stack.currentIndex() == index + 1);

    // Typed: once it is validated
    late->setValue(120);
    late->editingFinished();
    CHECK(tolerance() == 120);
    CHECK(stack.currentIndex() == index + 2);
    wait(350);
    CHECK(stack.currentIndex() == index + 2);
    stack.undo();
    CHECK(late->value() == before + 5);
    stack.undo();
    CHECK(late->value() == before);
    wait(350);
    CHECK(stack.currentIndex() == index);

    auto start = w.findChild<score::QuantificationWidget*>();
    REQUIRE(start);
    start->setCurrentIndex(5);
    CHECK(itv.scenes()->quantization == 1.);
    CHECK(itv.scenes()->lateTolerance.count() == before);
    CHECK(stack.currentIndex() == index + 1);
    stack.undo();
    CHECK(start->currentIndex() == 0);
    CHECK(start->currentText() == "Parent");

    // Those of the selected scene, under its name, are its own
    CommandDispatcher<>{doc->context().commandStack}.submit(new AddScene{itv, "Black"});
    process_events();
    auto list = w.findChild<QListWidget*>("SceneList");
    REQUIRE(list);
    auto own = w.findChild<QWidget*>("SceneLaunch");
    REQUIRE(own);
    CHECK(own->isVisible());
    CHECK(own->y() > w.findChild<QWidget*>("SceneTitle")->y());
    CHECK(w.findChild<QWidget*>("SceneSettings")->y() < list->y());
    auto ownStart = own->findChild<score::QuantificationWidget*>("SceneStart");
    auto ownLate = own->findChild<QSpinBox*>("SceneLateTolerance");
    REQUIRE(ownStart);
    REQUIRE(ownLate);
    const auto scene = [&](int i) -> auto& { return itv.scenes()->scenes[i]; };
    list->setCurrentRow(1);
    CHECK(ownStart->currentText() == "Parent");
    CHECK(ownLate->text() == "Parent");
    const int own_index = stack.currentIndex();
    ownStart->setCurrentIndex(1);
    CHECK(stack.currentIndex() == own_index + 1);
    CHECK(scene(1).quantization == 0.);
    CHECK(!scene(1).lateTolerance);
    CHECK(!scene(0).quantization);
    CHECK(!itv.scenes()->quantization);
    ownLate->setValue(0);
    ownLate->editingFinished();
    CHECK(scene(1).lateTolerance == std::chrono::milliseconds{0});
    CHECK(scene(1).quantization == 0.);
    CHECK(itv.scenes()->lateTolerance.count() == before);

    // Typed, then another one is selected at once
    ownLate->setValue(70);
    list->setCurrentRow(0);
    CHECK(scene(1).lateTolerance == std::chrono::milliseconds{70});
    CHECK(!scene(0).lateTolerance);
    CHECK(ownStart->currentText() == "Parent");
    CHECK(ownLate->text() == "Parent");
    list->setCurrentRow(1);
    CHECK(ownStart->currentText() == "Free");
    CHECK(ownLate->value() == 70);
    ownStart->setCurrentIndex(0);
    CHECK(!scene(1).quantization);
  });
}

TEST_CASE("the scenes of an interval in its header", "[integration][scenes][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    CommandDispatcher<> disp{doc->context().commandStack};
    auto pres = score::IDocument::get<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(pres);
    const auto shown = [&] {
      return dynamic_cast<Scenario::FullViewIntervalPresenter&>(
                 *pres->displayedIntervalPresenter())
          .sceneRow();
    };
    const auto text = [&] { return Scenario::sceneStatusText(itv); };
    REQUIRE(!shown());
    disp.submit(new AddScene{itv, QStringLiteral("Verse")});
    REQUIRE(shown());
    REQUIRE(text() == "1 scene");
    disp.submit(new AddScene{itv, QStringLiteral("Chorus")});
    REQUIRE(text() == "2 scenes");
    // They can be launched all the same: it starts with them
    CHECK(Scenario::sceneStatusHelp(itv) == "The interval does not play");

    std::vector<Process::SceneRequest> asked;
    QObject::connect(
        &itv, &Scenario::IntervalModel::sceneRequested, &itv,
        [&](const Process::SceneRequest& r) { asked.push_back(r); });
    {
      QMenu menu;
      Scenario::addScenesToMenu(menu, itv);
      const auto& scenes = itv.scenes()->scenes;
      int found = 0;
      for(auto act : menu.actions())
        for(int i = 0; i < std::ssize(scenes); i++)
          if(act->text() == Process::sceneText(i, scenes[i].name))
          {
            found++;
            CHECK(!act->isEnabled());
            // The colors tell the scenes apart, also when nothing plays
            const auto icon = act->icon().pixmap({12, 12}, 1., QIcon::Disabled).toImage();
            REQUIRE(!icon.isNull());
            CHECK(
                icon.pixelColor(6, 6).rgb()
                == scenes[i].color.getBrush().color().rgb());
          }
      CHECK(found == 2);
    }
    Process::SceneStatus status;
    status.running = true;
    status.current = itv.scenes()->scenes[0].id;
    status.pending = itv.scenes()->scenes[1].id;
    itv.setSceneStatus(status);
    REQUIRE(text() == "0 - Verse > 1 - Chorus");
    QMenu menu;
    Scenario::addScenesToMenu(menu, itv);
    REQUIRE(menu.actions()[0]->text() == "0 - Verse (playing)");
    REQUIRE(menu.actions()[1]->text() == "1 - Chorus (next)");
    menu.actions()[1]->trigger();
    REQUIRE(asked.size() == 1);
    REQUIRE(asked[0].scene == ossia::value{1});
    for(auto act : menu.actions())
      if(act->text() == "Do not launch 1 - Chorus")
        act->trigger();
    REQUIRE(asked.size() == 2);
    REQUIRE(asked[1].kind == Process::SceneRequest::Cancel);

    status = {};
    status.pending = itv.scenes()->scenes[1].id;
    itv.setSceneStatus(status);
    CHECK(text() == "> 1 - Chorus");
    CHECK(Scenario::sceneStatusHelp(itv).contains("1 - Chorus"));
    QMenu waits;
    Scenario::addScenesToMenu(waits, itv);
    int marked = 0;
    for(auto act : waits.actions())
    {
      marked += act->text() == "1 - Chorus (next)";
      if(act->text() == "Do not launch 1 - Chorus")
        act->trigger();
    }
    CHECK(marked == 1);
    REQUIRE(asked.size() == 3);
    CHECK(asked[2].kind == Process::SceneRequest::Cancel);
    itv.setSceneStatus({});
    doc->commandStack().undo();
    doc->commandStack().undo();
    REQUIRE(!shown());
  });
}

namespace
{
//! The interval shown and the row of its markers
struct Markers
{
  score::Document& doc;
  Scenario::IntervalModel& itv;
  Scenario::ScenarioDocumentPresenter& pres;
  QGraphicsScene& scene;
  CommandDispatcher<> disp;
  Id<Process::Scene> verse, chorus;

  explicit Markers(score::Document& d)
      : doc{d}
      , itv{base_interval(d)}
      , pres{*score::IDocument::get<Scenario::ScenarioDocumentPresenter>(d)}
      , scene{pres.view().scene()}
      , disp{d.context().commandStack}
  {
    disp.submit(new AddScene{itv, QStringLiteral("Verse")});
    disp.submit(new AddScene{itv, QStringLiteral("A & B")});
    verse = itv.scenes()->scenes[0].id;
    chorus = itv.scenes()->scenes[1].id;
    process_events();
  }
  Scenario::FullViewIntervalPresenter& shown() const
  {
    return dynamic_cast<Scenario::FullViewIntervalPresenter&>(
        *pres.displayedIntervalPresenter());
  }
  Scenario::SceneRow& row() const
  {
    REQUIRE(shown().sceneRow());
    return *shown().sceneRow();
  }
  QGraphicsItem& ruler() const
  {
    for(auto item : scene.items())
      if(item->type() == 90076)
        return *item;
    FAIL("no ruler");
    std::abort();
  }
  std::vector<TimeVal> dates() const
  {
    std::vector<TimeVal> res;
    for(const auto& m : itv.sceneMarkers())
      res.push_back(m.date);
    return res;
  }
  void mouse(QEvent::Type t, double x, double down)
  {
    auto& on = row();
    QGraphicsSceneMouseEvent ev{t};
    ev.setButton(Qt::LeftButton);
    ev.setButtons(t == QEvent::GraphicsSceneMouseRelease ? Qt::NoButton : Qt::LeftButton);
    ev.setPos({x, 5.});
    ev.setScenePos(on.mapToScene(ev.pos()));
    ev.setButtonDownPos(Qt::LeftButton, {down, 5.});
    ev.setButtonDownScenePos(Qt::LeftButton, on.mapToScene({down, 5.}));
    scene.sendEvent(&on, &ev);
  }
  //! On the name of a flag
  double name(int marker) const
  {
    const auto r = row().launchRect(marker);
    REQUIRE(!r.isEmpty());
    return r.right() + 3.;
  }
  void click(double x)
  {
    mouse(QEvent::GraphicsSceneMousePress, x, x);
    mouse(QEvent::GraphicsSceneMouseRelease, x, x);
    process_events();
  }
  void selectNothing()
  {
    QFocusEvent out{QEvent::FocusOut, Qt::MouseFocusReason};
    scene.sendEvent(&row(), &out);
    process_events();
  }
  //! f(menu) for the one a click opens
  template <typename F>
  void clickMenu(double x, F f)
  {
    click(x);
    auto m = qobject_cast<QMenu*>(QApplication::activePopupWidget());
    REQUIRE(m);
    f(*m);
    m->close();
    process_events();
  }
  void drag(double from, std::initializer_list<double> to)
  {
    mouse(QEvent::GraphicsSceneMousePress, from, from);
    for(double x : to)
      mouse(QEvent::GraphicsSceneMouseMove, x, from);
    mouse(QEvent::GraphicsSceneMouseRelease, *(to.end() - 1), from);
    process_events();
  }
  //! f(menu) once it is open
  template <typename F>
  void menu(QGraphicsItem& on, double x, F f)
  {
    bool opened = false;
    QTimer::singleShot(0, [&] {
      auto m = qobject_cast<QMenu*>(QApplication::activePopupWidget());
      if(!m)
        return;
      opened = true;
      f(*m);
      m->close();
    });
    QGraphicsSceneContextMenuEvent ev{QEvent::GraphicsSceneContextMenu};
    ev.setPos({x, 5.});
    ev.setScenePos(on.mapToScene(ev.pos()));
    ev.setScreenPos({200, 200});
    scene.sendEvent(&on, &ev);
    process_events();
    CHECK(opened);
  }
  static QMenu& sub(QMenu& menu, const QString& name)
  {
    for(auto act : menu.actions())
      if(act->text() == name && act->menu())
        return *act->menu();
    FAIL("no menu " << name.toStdString());
    std::abort();
  }
  static QStringList texts(const QMenu& menu)
  {
    QStringList res;
    for(auto act : menu.actions())
      if(!act->isSeparator())
        res << act->text();
    return res;
  }
  static void trigger(QMenu& menu, const QString& name)
  {
    const auto actions = menu.actions();
    const auto it = ossia::find_if(actions, [&](auto a) { return a->text() == name; });
    REQUIRE(it != actions.end());
    (*it)->trigger();
  }
};

struct Painted final : QObject
{
  QRegion region;
  bool eventFilter(QObject*, QEvent* e) override
  {
    if(e->type() == QEvent::Paint)
      region += static_cast<QPaintEvent*>(e)->region();
    return false;
  }
};

void controlKey(bool held)
{
  QWindowSystemInterface::handleKeyEvent(
      nullptr, held ? QEvent::KeyPress : QEvent::KeyRelease, Qt::Key_Control,
      held ? Qt::ControlModifier : Qt::NoModifier);
  QWindowSystemInterface::flushWindowSystemEvents();
}
}

TEST_CASE("the audio input of an interval is in the header of its nodes, its output in the footer", "[integration][nodal][ports][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& scenar = score::test::base_scenario(*doc);
    Macro m{new AddProcessInNewBoxMacro, doc->context()};
    auto& box = m.createBox(
        scenar, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(9000), 0.1);
    auto effect = m.createProcessInNewSlot(
        box, UuidKey<Process::ProcessModel>::fromString(smooth_uuid), {}, {});
    m.commit();
    REQUIRE(effect);
    process_events();
    auto pres = score::IDocument::get<Scenario::ScenarioDocumentPresenter>(*doc);
    const auto check = [&] {
      std::vector<Dataflow::PortItem*> items;
      for(auto item : pres->view().scene().items())
        if(auto port = dynamic_cast<Dataflow::PortItem*>(item);
           port && port->port().parent() == &box)
          items.push_back(port);
      REQUIRE(items.size() == 2);
      std::ranges::sort(items, {}, [](auto i) { return i->scenePos().y(); });
      CHECK(&items[0]->port() == box.inlet.get());
      CHECK(&items[1]->port() == box.outlet.get());
      for(auto item : items)
      {
        CHECK(item->isVisible());
        const int type = item == items[0] ? int(Scenario::SlotHeader::Type)
                                          : int(Scenario::SlotFooter::Type);
        const QGraphicsItem* in = item->parentItem();
        while(in && in->type() != type)
          in = in->parentItem();
        REQUIRE(in);
        CHECK(in->mapRectToScene(in->boundingRect()).contains(item->sceneCenter()));
      }
    };
    check();
    pres->setDisplayedInterval(&box);
    pres->setNodalMode(false);
    process_events();
    check();
  });
}

TEST_CASE("the markers of the scenes under the ruler", "[integration][scenes][markers][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    auto& stack = doc->commandStack();
    // Only with scenes, between the line of the interval and its first slot
    const auto line = [&] { return m.shown().view()->scenePos().y(); };
    const auto slot = [&] {
      const auto& first = m.shown().getSlots().front();
      const auto layers = first.getLayerSlot();
      return (layers ? layers->header : first.getNodalSlot()->header)->scenePos().y();
    };
    const double at = line(), with = slot(), height = m.shown().view()->height();
    REQUIRE(m.shown().sceneRow());
    stack.undo();
    stack.undo();
    CHECK(!m.shown().sceneRow());
    CHECK(line() == at);
    const double taken = with - slot();
    CHECK(taken >= Scenario::SceneRow::Height);
    CHECK(m.shown().view()->height() == height - taken);
    stack.redo();
    stack.redo();
    REQUIRE(m.shown().sceneRow());
    CHECK(line() == at);
    CHECK(slot() == with);

    // In the menu of the ruler
    double x = 200.;
    const double zoom = m.pres.zoomRatio();
    const int before = stack.currentIndex();
    m.menu(m.ruler(), x, [&](QMenu& menu) {
      CHECK(menu.actions().front()->text() == "Add signature change");
      auto& scenes = m.sub(menu, "Add scene marker");
      CHECK(m.texts(scenes) == QStringList{"0 - Verse", "1 - A && B", "New scene..."});
      m.trigger(scenes, "0 - Verse");
    });
    CHECK(stack.currentIndex() == before + 1);
    REQUIRE(m.itv.sceneMarkers().size() == 1);
    CHECK(m.itv.sceneMarkers()[0].scene == m.verse);
    CHECK(std::abs(m.dates()[0].toPixels(zoom) - x) < 40.);
    {
      const auto row = m.row().sceneBoundingRect();
      CHECK(row.top() > line());
      CHECK(row.bottom() <= slot());
      CHECK(m.ruler().sceneBoundingRect().top() >= -1.);
      CHECK(line() >= m.ruler().scenePos().y() + 20.);
    }

    // With a new scene, in one step
    m.menu(m.row(), 400., [&](QMenu& menu) {
      CHECK(
          m.texts(menu)
          == QStringList{"0 - Verse", "1 - A && B", "New scene...", "Edit the scenes"});
      m.trigger(menu, "New scene...");
    });
    QInputDialog* dialog{};
    for(auto w : QApplication::topLevelWidgets())
      if(auto d = qobject_cast<QInputDialog*>(w); d && d->isVisible())
        dialog = d;
    REQUIRE(dialog);
    CHECK(dialog->textValue() == "Scene C");
    CHECK(m.itv.sceneMarkers().size() == 1);
    dialog->setTextValue("Bridge");
    dialog->accept();
    process_events();
    CHECK(stack.currentIndex() == before + 2);
    CHECK(names(m.itv) == QStringList{"Verse", "A & B", "Bridge"});
    REQUIRE(m.itv.sceneMarkers().size() == 2);
    CHECK(m.itv.sceneMarkers()[1].scene == m.itv.scenes()->scenes[2].id);
    stack.undo();
    CHECK(names(m.itv).size() == 2);
    CHECK(m.itv.sceneMarkers().size() == 1);

    // The marker itself
    x = m.dates()[0].toPixels(zoom);
    m.menu(m.row(), x + 2., [&](QMenu& menu) {
      CHECK(m.texts(menu).filter("scene marker").isEmpty());
      m.trigger(m.sub(menu, "Change scene"), "1 - A && B");
    });
    REQUIRE(m.itv.sceneMarkers().size() == 1);
    CHECK(m.itv.sceneMarkers()[0].scene == m.chorus);
    m.menu(m.row(), x + 2., [&](QMenu& menu) { m.trigger(menu, "Remove marker"); });
    CHECK(m.itv.sceneMarkers().empty());
    CHECK(m.shown().sceneRow());
    CHECK(names(m.itv).size() == 2);
    stack.undo();

    // The scene itself, by its marker or by its square
    const auto both = *m.itv.scenes();
    const int all = stack.currentIndex();
    m.menu(m.row(), x + 2., [&](QMenu& menu) { m.trigger(menu, "Remove the scene"); });
    CHECK(names(m.itv) == QStringList{"Verse"});
    CHECK(m.itv.sceneMarkers().empty());
    CHECK(stack.currentIndex() == all + 1);
    stack.undo();
    CHECK(*m.itv.scenes() == both);
    m.menu(m.row(), m.row().squareRect(0).center().x(), [&](QMenu& menu) {
      m.trigger(menu, "Remove the scene");
    });
    CHECK(names(m.itv) == QStringList{"A & B"});
    CHECK(m.itv.sceneMarkers().size() == 1);
    stack.undo();
    CHECK(*m.itv.scenes() == both);

    // What is drawn follows the scene, which is not selected any more
    {
      const double free = m.row().squareRect(0).center().x();
      m.mouse(QEvent::GraphicsSceneMousePress, free, free);
      m.mouse(QEvent::GraphicsSceneMouseRelease, x + 150., free);
    }
    const auto grab = [&] {
      auto& row = m.row();
      const auto r = row.flagRect(0).adjusted(0., 0., 30., 0.);
      QImage img{r.size().toSize(), QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::transparent);
      QPainter p{&img};
      QStyleOptionGraphicsItem option;
      option.exposedRect = r;
      p.translate(-r.topLeft());
      row.paint(&p, &option, nullptr);
      return img;
    };
    const auto width = m.row().flagRect(0).width();
    CHECK(width > m.row().launchRect(0).width());
    CHECK(m.row().bandRect(0).right() > m.row().flagRect(0).right() + 100.);
    m.disp.submit(new RenameScene{m.itv, m.chorus, QStringLiteral("A much longer name")});
    CHECK(m.row().flagRect(0).width() > width);
    const auto color = score::ColorRef{&score::Skin::Pulse1};
    m.disp.submit(new SetSceneColor{m.itv, m.chorus, color});
    auto img = grab();
    CHECK(img.pixelColor(0, img.height() - 1).rgb() == color.getBrush().color().rgb());
    CHECK(img.pixelColor(0, 5) == Scenario::sceneBackground());
    const auto band = img.pixelColor(img.width() - 1, img.height() - 1);
    // Quiet up to the next one
    CHECK(band == img.pixelColor(img.width() - 1, 5));
    CHECK(band == Scenario::sceneBackground());

    // Another scene plays
    Process::SceneStatus status;
    status.running = true;
    status.current = m.verse;
    status.asker = Process::SceneAsker::Marker;
    m.itv.setSceneStatus(status);
    CHECK(grab() == img);
    CHECK(Scenario::sceneStatusHelp(m.itv).contains("by a marker"));
    m.itv.setSceneStatus({});

    // Less room: only the number, then without what launches it, then neither
    const auto date = m.dates()[0];
    double last = m.row().flagRect(0).width();
    for(double room : {70., 20., 5.})
    {
      m.disp.submit(
          new AddSceneMarker{m.itv, date + TimeVal::fromPixels(room, zoom), m.verse});
      const auto flag = m.row().flagRect(0);
      CHECK(flag.width() < last);
      CHECK(m.row().launchRect(0).isEmpty() == (room < 40.));
      CHECK(flag.right() <= m.row().flagRect(1).left());
      last = flag.width();
    }
    CHECK(last <= 4.);
    CHECK(m.row().hit(m.row().flagRect(1).center()).index == 1);
  });
}

TEST_CASE("a scene is painted and hit the same way anywhere", "[integration][scenes][gui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    using Scenario::SceneFlag;
    using Part = SceneFlag::Part;
    const QRectF place{30., 40., 200., 18.};
    const SceneFlag f{place, 2, "Chorus", Qt::green, Scenario::SceneLook::Playing};
    CHECK(f.launches);
    CHECK(f.label == Process::NumberedLabel{2, "Chorus"});
    CHECK(f.launchRect() == QRectF{30., 40., 19., 18.});
    CHECK(
        f.editRect().left() == f.launchRect().right() + Process::NumberedLabel::nameLeft(2));
    CHECK(f.hit(f.launchRect().center()) == Part::Launch);
    CHECK(f.hit({f.nameRect().right() - 2., 49.}) == Part::Name);
    CHECK(f.hit({225., 49.}) == Part::Band);
    CHECK(f.hit({100., 39.}) == Part::None);
    CHECK(f.hit({29., 49.}) == Part::None);

    const SceneFlag small{{30., 40., 20., 18.}, 2, "Chorus", Qt::green};
    CHECK(!small.launches);
    CHECK(small.label == Process::NumberedLabel{2, {}});
    CHECK(small.hit({40., 49.}) == Part::Name);
    CHECK(SceneFlag{{30., 40., 4., 18.}, 2, "Chorus", Qt::green}.label.number.isEmpty());

    const auto painted = [&](const SceneFlag& flag) {
      QImage img{300, 100, QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::transparent);
      QPainter p{&img};
      flag.paint(p, score::ButtonTile::None);
      p.end();
      return img;
    };
    const auto img = painted(f);
    // One line, under it
    for(int x : {30, 120, 229})
    {
      CHECK(img.pixelColor(x, 57) == QColor{Qt::green});
      CHECK(img.pixelColor(x, 56) == QColor{Qt::green});
      CHECK(img.pixelColor(x, 55) == img.pixelColor(220, 45));
    }
    CHECK(img.pixelColor(30, 45) == img.pixelColor(220, 45));
    for(int y = 0; y < img.height(); y++)
      for(int x = 0; x < img.width(); x++)
        if((img.pixelColor(x, y).alpha() > 0)
           != place.contains(QPointF{x + 0.5, y + 0.5}))
          FAIL("at " << x << ", " << y);
    const auto rest = painted({place, 2, "Chorus", Qt::green});
    CHECK(img != rest);

    const SceneFlag current{place, 2, "Chorus", Qt::green, Scenario::SceneLook::Current};
    const auto still = painted(current);
    const QPoint ground{220, 45};
    CHECK(still.pixelColor(ground) == img.pixelColor(ground));
    CHECK(still.pixelColor(ground) != rest.pixelColor(ground));
    const auto triangle = current.launchRect().center().toPoint() - QPoint{3, 0};
    CHECK(still.pixelColor(triangle) == rest.pixelColor(triangle));
    CHECK(still.pixelColor(triangle) != img.pixelColor(triangle));
  });
}

TEST_CASE("the markers of the scenes are dragged", "[integration][scenes][markers][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    auto& stack = doc->commandStack();
    const double zoom = m.pres.zoomRatio();
    const auto at = [&](double x) { return TimeVal::fromPixels(x, zoom); };
    controlKey(true);
    m.disp.submit(new AddSceneMarker{m.itv, at(200.), m.verse});
    m.disp.submit(new AddSceneMarker{m.itv, at(400.), m.chorus});
    const auto before = m.dates();
    const int steps = stack.currentIndex();

    m.drag(222., {239., 299., 322.});
    CHECK(stack.currentIndex() == steps + 1);
    CHECK(std::abs(m.dates()[0].toPixels(zoom) - 300.) < 1.);
    stack.undo();
    CHECK(m.dates() == before);

    // A click is not one, nor a drag that comes back
    m.drag(222., {222.});
    m.drag(222., {269., 222.});
    CHECK(m.dates() == before);
    CHECK(stack.currentIndex() <= steps + 1);
    while(stack.currentIndex() > steps)
      stack.undo();

    // Never over another one, nor before the start
    m.drag(222., {319., 419., 719.});
    REQUIRE(m.dates().size() == 2);
    CHECK(m.itv.sceneMarkers()[0].scene == m.verse);
    CHECK(m.dates()[0] < m.dates()[1]);
    CHECK(m.dates()[0].toPixels(zoom) > 390.);
    stack.undo();
    m.drag(422., {119.});
    REQUIRE(m.dates().size() == 2);
    CHECK(m.dates()[0] == before[0]);
    CHECK(m.dates()[1] > before[0]);
    CHECK(m.dates()[1].toPixels(zoom) < 210.);
    stack.undo();
    m.drag(222., {-281.});
    CHECK(m.dates()[0] == TimeVal::zero());
    stack.undo();
    controlKey(false);

    // It shows what attracts it, as a state that is moved
    {
      auto& scenar = score::test::base_scenario(*doc);
      Macro macro{new AddProcessInNewBoxMacro, doc->context()};
      macro.createBox(scenar, at(305.3), at(9000.), 0.5);
      macro.commit();
      process_events();
      const auto line = [&]() -> QGraphicsLineItem* {
        for(auto item : m.row().parentItem()->childItems())
          if(auto l = qgraphicsitem_cast<QGraphicsLineItem*>(item); l && l->isVisible())
            return l;
        return nullptr;
      };
      CHECK(!line());
      m.mouse(QEvent::GraphicsSceneMousePress, 222., 222.);
      m.mouse(QEvent::GraphicsSceneMouseMove, 327., 222.);
      CHECK(m.dates()[0] == at(305.3));
      REQUIRE(line());
      CHECK(std::abs(line()->line().x1() - 305.5) <= 1.);
      m.mouse(QEvent::GraphicsSceneMouseRelease, 327., 222.);
      CHECK(!line());
      stack.undo();
      stack.undo();
    }

    // Where the magnetism takes it
    auto& magnetism = const_cast<Process::MagnetismAdjuster&>(
        app.interfaces<Process::MagnetismAdjuster>());
    const auto grid = [&](double x) {
      return magnetism.getPosition(&m.itv, at(x)).time;
    };
    m.drag(222., {329.});
    CHECK(m.dates()[0] == grid(307.));
    stack.undo();
    // Also when it is stopped by the next one
    m.drag(222., {722.});
    CHECK(m.dates()[0] < m.dates()[1]);
    CHECK(m.dates()[0] == magnetism.getPosition(&m.itv, m.dates()[0]).time);
  });
}

TEST_CASE("markers go as far as the interval can play", "[integration][scenes][markers][flexible][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    auto& stack = doc->commandStack();
    const double zoom = m.pres.zoomRatio();
    const auto at = [&](double x) { return TimeVal::fromPixels(x, zoom); };
    auto& duration = m.itv.duration;
    const auto bounds = [&](double min, double def, std::optional<double> max) {
      duration.setMaxInfinite(true);
      duration.setMinDuration(at(min));
      duration.setDefaultDuration(at(def));
      duration.setMaxDuration(at(max.value_or(def)));
      duration.setMaxInfinite(!max);
      duration.setRigid(false);
      process_events();
    };
    controlKey(true);

    // Without a limit: as far as it is shown
    bounds(100., 300., {});
    REQUIRE(m.pres.zoomRatio() == zoom);
    const double shown = duration.guiDuration().toPixels(zoom);
    REQUIRE(shown > 750.);
    CHECK(m.row().reach() == shown);
    using Part = Scenario::SceneRow::Part;
    CHECK(m.row().hit({400., 5.}).part == Part::Band);
    const auto add = [&](double x, const QString& scene) {
      m.clickMenu(x, [&](QMenu& menu) { m.trigger(menu, scene); });
    };
    add(200., "0 - Verse");
    add(400., "1 - A && B");
    REQUIRE(m.dates().size() == 2);
    CHECK(std::abs(m.dates()[1].toPixels(zoom) - 400.) < 2.);
    CHECK(m.row().bandRect(0).right() == 399.);
    CHECK(m.row().bandRect(1).right() + 4. == m.row().squareRect(0).left());
    CHECK(m.row().hit({m.name(1), 5.}) == Scenario::SceneRow::Hit{Part::Name, 1});
    const int steps = stack.currentIndex();
    // Near the end of the view: no room after it for the squares of the scenes
    m.drag(m.name(1), {m.name(1) + 40., m.name(1) + 115.});
    CHECK(stack.currentIndex() == steps + 1);
    CHECK(std::abs(m.dates()[1].toPixels(zoom) - 515.) < 2.);
    stack.undo();
    CHECK(std::abs(m.dates()[1].toPixels(zoom) - 400.) < 2.);
    stack.redo();

    // One that is far is shown with the rest of the interval
    m.disp.submit(new AddSceneMarker{m.itv, at(5000.), m.verse});
    process_events();
    CHECK(duration.guiDuration() > at(5000.));
    CHECK(m.itv.contentDuration() > at(5000.));
    CHECK(m.row().bandRect(1).right() == 4999.);
    stack.undo();

    // Up to the maximum, which it never plays
    bounds(100., 300., 600.);
    CHECK(m.row().reach() == 600.);
    CHECK(m.row().bandRect(1).right() == 599.);
    CHECK(m.row().hit({620., 5.}).part == Part::None);
    m.drag(m.name(1), {m.name(1) + 40., m.name(1) + 150.});
    CHECK(m.itv.reaches(m.dates()[1]));
    CHECK(std::abs(m.dates()[1].toPixels(zoom) - 599.) <= 1.);
    stack.undo();
    m.menu(m.ruler(), 650., [&](QMenu& menu) {
      for(auto act : menu.actions())
        if(act->text() == "Add scene marker")
          CHECK(!act->isEnabled());
    });
    m.menu(m.ruler(), 550., [&](QMenu& menu) {
      m.trigger(m.sub(menu, "Add scene marker"), "0 - Verse");
    });
    CHECK(m.dates().size() == 3);
    stack.undo();

    // A shorter maximum takes nothing away
    const auto before = m.dates();
    bounds(100., 300., 450.);
    CHECK(m.dates() == before);
    CHECK(!m.itv.reaches(before[1]));
    CHECK(m.row().hit({m.name(1), 5.}) == Scenario::SceneRow::Hit{Part::Name, 1});
    CHECK(m.row().shape().contains(QPointF{m.name(1), 5.}));
    m.menu(m.row(), m.name(1), [&](QMenu& menu) {
      for(auto act : menu.actions())
      {
        if(act->text() == "Play from here")
          CHECK(!act->isEnabled());
        if(act->text() == "Remove marker")
          CHECK(act->isEnabled());
      }
    });
    Process::SceneStatus status;
    status.running = true;
    status.current = m.verse;
    m.itv.setSceneStatus(status);
    duration.setPlayPercentage(250. / 450.);
    CHECK(!Scenario::sceneStatusHelp(m.itv).contains("Next marker"));
    bounds(100., 300., 600.);
    duration.setPlayPercentage(250. / 600.);
    CHECK(Scenario::sceneStatusHelp(m.itv).contains("Next marker: 1"));
    CHECK(m.itv.reaches(before[1]));
    m.itv.setSceneStatus({});
    // It is dragged back
    bounds(100., 300., 450.);
    m.drag(m.name(1), {m.name(1) - 40., m.name(1) - 165.});
    CHECK(std::abs(m.dates()[1].toPixels(zoom) - 350.) < 2.);
    controlKey(false);
  });
}

TEST_CASE("the scenes attract what is dragged, and are attracted", "[integration][scenes][markers][magnetism][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& scenar = score::test::base_scenario(*doc);
    Macro macro{new AddProcessInNewBoxMacro, doc->context()};
    auto& box = macro.createBox(
        scenar, TimeVal::fromMsecs(1130), TimeVal::fromMsecs(29130), 0.1);
    auto inBox = macro.createProcess(
        box, UuidKey<Process::ProcessModel>::fromString(smooth_uuid), {}, {});
    macro.commit();
    REQUIRE(inBox);
    Markers m{*doc};
    auto process = score::test::add_process(*doc, smooth_uuid, {});
    REQUIRE(process);
    process_events();

    const double zoom = m.pres.zoomRatio();
    const auto px = [&](double x) { return TimeVal::fromPixels(x, zoom); };
    auto& magnetism = const_cast<Process::MagnetismAdjuster&>(
        app.interfaces<Process::MagnetismAdjuster>());
    const auto near = [&](const QObject& o, TimeVal t) {
      return magnetism.getPosition(&o, t).time;
    };
    // Away from the lines of the grid
    const auto line = near(m.itv, px(200.));
    const auto next = near(m.itv, line + px(1000.));
    REQUIRE(next > line);
    const auto date = line + px(5.3);
    const Scenario::TimeSyncModel* sync{};
    for(const auto& ts : scenar.timeSyncs)
      if(ts.date() == box.date())
        sync = &ts;
    REQUIRE(sync);

    CHECK(near(*process, date + px(0.5)) != date);
    m.disp.submit(new AddSceneMarker{m.itv, date, m.verse});
    process_events();
    CHECK(near(*process, date + px(0.5)) == date);
    CHECK(near(*process, date - px(0.5)) == date);
    // What the tools of the scenario move, the signatures, and what is in a box
    CHECK(near(*sync, date + px(0.5)) == date);
    CHECK(near(scenar, date + px(0.5)) == date);
    CHECK(near(m.itv, date + px(0.5)) == date);
    CHECK(near(*inBox, date - box.date() + px(0.5)) == date - box.date());
    // Those of the box itself
    m.disp.submit(new AddScene{box, QStringLiteral("In")});
    m.disp.submit(new AddSceneMarker{
        box, date - box.date() + px(30.), box.scenes()->scenes[0].id});
    CHECK(near(*inBox, date - box.date() + px(30.5)) == date - box.date() + px(30.));

    // A marker goes to the boxes, not to itself nor to the others of its row
    const double x = m.name(0);
    const double away = (box.date() - date).toPixels(zoom);
    m.drag(x, {x + away / 2., x + away + 1.});
    REQUIRE(m.dates().size() == 1);
    CHECK(m.dates()[0] == box.date());
    doc->commandStack().undo();
    double by = 40.;
    const auto off = [&] {
      const auto t = date + px(by);
      return std::abs((near(*process, t) - t).toPixels(zoom));
    };
    while(by < 200. && off() < 4.)
      by += 0.7;
    REQUIRE(off() >= 4.);
    const auto magnet = near(*process, date + px(by));
    m.mouse(QEvent::GraphicsSceneMousePress, x, x);
    controlKey(true);
    m.mouse(QEvent::GraphicsSceneMouseMove, x + by - 1.5, x);
    CHECK(m.dates()[0] != magnet);
    controlKey(false);
    m.mouse(QEvent::GraphicsSceneMouseMove, x + by, x);
    m.mouse(QEvent::GraphicsSceneMouseRelease, x + by, x);
    process_events();
    CHECK(m.dates()[0] == magnet);
    doc->commandStack().undo();
    m.disp.submit(new AddSceneMarker{m.itv, date + px(300.4), m.chorus});
    process_events();
    controlKey(true);
    m.drag(x, {x + 50., x + 296.});
    controlKey(false);
    CHECK(m.dates()[0] < m.dates()[1]);
    CHECK((m.dates()[1] - m.dates()[0]).toPixels(zoom) < 10.);
  });
}

TEST_CASE("a drag of a marker without its mouse or its row", "[integration][scenes][markers][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    auto& stack = doc->commandStack();
    m.disp.submit(new AddSceneMarker{
        m.itv, TimeVal::fromPixels(200., m.pres.zoomRatio()), m.verse});
    const auto nodal = score::test::add_process(
        *doc, QStringLiteral("f5678806-c431-45c5-ae3a-fae5183380fb"), {});
    REQUIRE(nodal);
    process_events();
    const auto before = m.dates();
    const int steps = stack.currentIndex();
    const auto press = [&] {
      m.mouse(QEvent::GraphicsSceneMousePress, 222., 222.);
      m.mouse(QEvent::GraphicsSceneMouseMove, 422., 222.);
      REQUIRE(m.dates() != before);
    };
    // It is still the one that Delete is for
    const auto deleted = [&] {
      QKeyEvent ev{QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier};
      m.scene.sendEvent(&m.row(), &ev);
      CHECK(m.dates().empty());
      CHECK(stack.currentIndex() == steps + 1);
      stack.undo();
      CHECK(m.dates() == before);
    };
    SECTION("the mouse is taken")
    {
      press();
      QEvent ungrab{QEvent::UngrabMouse};
      m.scene.sendEvent(&m.row(), &ungrab);
      CHECK(m.dates() == before);
      CHECK(stack.currentIndex() == steps);
      m.mouse(QEvent::GraphicsSceneMouseMove, 522., 222.);
      CHECK(m.dates() == before);
      deleted();
    }
    SECTION("Escape")
    {
      press();
      QKeyEvent ev{QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier};
      QApplication::sendEvent(&m.pres.view().view(), &ev);
      CHECK(m.dates() == before);
      CHECK(stack.currentIndex() == steps);
      m.mouse(QEvent::GraphicsSceneMouseMove, 522., 222.);
      CHECK(m.dates() == before);
      deleted();
    }
    SECTION("the row goes")
    {
      press();
      const auto dragged = m.dates();
      m.row().grabMouse();
      m.pres.setDisplayedProcess(nodal);
      process_events();
      CHECK(m.dates() == dragged);
      CHECK(stack.currentIndex() == steps + 1);
      stack.undo();
      CHECK(m.dates() == before);
    }
  });
}

TEST_CASE("scenes are launched from their row", "[integration][scenes][markers][gui]")
{
  using Scenario::SceneLook;
  using enum Scenario::SceneRow::Part;
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    const double zoom = m.pres.zoomRatio();
    const auto at = [&](double x) { return TimeVal::fromPixels(x, zoom); };
    m.disp.submit(new AddScene{m.itv, QStringLiteral("Outro")});
    m.disp.submit(new AddSceneMarker{m.itv, at(100.), m.verse});
    m.disp.submit(new AddSceneMarker{m.itv, at(250.), m.chorus});
    m.disp.submit(new AddSceneMarker{m.itv, at(400.), m.verse});
    // A new document stops the transport, which resets the positions 50 ms later
    score::test::wait_until([] { return false; }, 100);
    auto& row = m.row();
    auto& stack = doc->commandStack();
    const int steps = stack.currentIndex();
    const auto outro = m.itv.scenes()->scenes[2].id;

    std::vector<Process::SceneRequest> asked;
    QObject::connect(
        &m.itv, &Scenario::IntervalModel::sceneRequested, &row,
        [&](const Process::SceneRequest& r) { asked.push_back(r); });
    const auto scenes = [&] {
      std::vector<ossia::value> res;
      for(const auto& r : std::exchange(asked, {}))
        res.push_back(r.scene);
      return res;
    };

    // A marker is a place in time: the interval plays from it, stopped or not
    auto& exec = app.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>().execution();
    QObject::disconnect(&exec, nullptr, nullptr, nullptr);
    std::vector<TimeVal> from;
    QObject::connect(
        &exec, &Scenario::ScenarioExecution::jumpInInterval, &row,
        [&](Scenario::IntervalModel* itv, const TimeVal& t, double rate, double) {
      CHECK(itv == &m.itv);
      CHECK(rate == Scenario::sceneQuantization(m.itv));
      from.push_back(t);
    });
    QObject::connect(
        &exec, &Scenario::ScenarioExecution::playIntervalAtDate, &row,
        [&](Scenario::IntervalModel* itv, const TimeVal& t) {
      CHECK(itv == &m.itv);
      from.push_back(t);
    });
    const auto played = [&] { return std::exchange(from, {}); };
    const auto twice = [&](double x) {
      m.click(x);
      m.mouse(QEvent::GraphicsSceneMouseDoubleClick, x, x);
      m.mouse(QEvent::GraphicsSceneMouseRelease, x, x);
    };
    m.click(row.launchRect(1).center().x());
    CHECK(played() == std::vector{at(250.)});
    // Without a date, from the start of the interval, once it plays
    twice(row.squareRect(2).center().x());
    CHECK(played() == std::vector{TimeVal::zero()});
    CHECK(asked.empty());
    CHECK(m.itv.sceneStatus().pending == outro);
    CHECK(!m.itv.sceneStatus().running);
    Scenario::cancelScene(m.itv);
    CHECK(!m.itv.sceneStatus().pending);
    asked.clear();

    Process::SceneStatus status;
    status.running = true;
    status.current = m.verse;
    m.itv.setSceneStatus(status);
    m.click(row.launchRect(2).center().x());
    CHECK(played() == std::vector{at(400.)});
    CHECK(asked.empty());
    CHECK(stack.currentIndex() == steps);
    // The name is not a button
    m.click(m.name(1));
    CHECK(played().empty());
    // Once for a double click
    twice(row.launchRect(1).center().x());
    CHECK(played() == std::vector{at(250.)});
    m.itv.setExecuting(true);
    twice(row.squareRect(2).center().x());
    CHECK(scenes() == std::vector<ossia::value>{2});

    // All of them are at the right, with a date or not
    m.selectNothing();
    REQUIRE(!row.squareRect(0).isEmpty());
    CHECK(row.squareRect(0).left() > row.launchRect(2).right());
    CHECK(row.squareRect(1).left() > row.squareRect(0).right());
    CHECK(row.squareRect(2).left() > row.squareRect(1).right());
    twice(row.squareRect(0).center().x());
    CHECK(scenes() == std::vector<ossia::value>{0});
    CHECK(from.empty());
    const auto square = row.squareRect(2);
    REQUIRE(!square.isEmpty());
    CHECK(row.newSceneRect().left() >= square.right());
    CHECK(row.hit(square.center()) == Scenario::SceneRow::Hit{Square, 2});
    twice(square.center().x());
    CHECK(scenes() == std::vector<ossia::value>{2});
    CHECK(from.empty());
    m.itv.setExecuting(false);

    // The flag that is lit is the one that started what plays
    const auto whole = m.itv.duration.isMaxInfinite()
                           ? m.itv.duration.defaultDuration()
                           : m.itv.duration.maxDuration();
    const auto looks = [&] {
      return std::vector{row.look(0), row.look(1), row.look(2)};
    };
    constexpr auto none = SceneLook::None, plays = SceneLook::Playing;
    m.itv.duration.setPlayPercentage(at(450.) / whole);
    CHECK(looks() == std::vector{none, none, none});
    status.asker = Process::SceneAsker::Marker;
    m.itv.setSceneStatus(status);
    m.itv.duration.setPlayPercentage(at(450.) / whole);
    CHECK(looks() == std::vector{none, none, plays});
    m.itv.duration.setPlayPercentage(at(120.) / whole);
    CHECK(looks() == std::vector{plays, none, none});
    m.itv.duration.setPlayPercentage(at(300.) / whole);
    // That of the second was held back
    CHECK(looks() == std::vector{plays, none, none});

    // Only what changes is painted again
    process_events();
    QGraphicsView view{&m.scene};
    view.setViewportUpdateMode(QGraphicsView::MinimalViewportUpdate);
    view.setSceneRect(row.sceneBoundingRect());
    view.setAlignment(Qt::AlignLeft | Qt::AlignTop);
    view.resize(1000, 100);
    auto& viewport = *view.viewport();
    Painted painted;
    viewport.installEventFilter(&painted);
    view.show();
    score::test::wait_until([&] { return !painted.region.isEmpty(); }, 3000);
    status.current = m.chorus;
    status.pending = outro;
    m.itv.setSceneStatus(status);
    CHECK(looks() == std::vector{none, plays, none});
    process_events();
    status.current = outro;
    status.asker = Process::SceneAsker::Interface;
    status.pending = {};
    viewport.repaint();
    process_events();
    painted.region = {};
    m.itv.setSceneStatus(status);
    const auto touched = [&](const QRectF& r) {
      const auto shown = view.mapFromScene(row.mapRectToScene(r));
      return painted.region.intersects(
          shown.boundingRect().adjusted(3, 3, -3, -3));
    };
    score::test::wait_until(
        [&] { return touched(row.bandRect(1)) && touched(row.squareRect(2)); }, 3000);
    viewport.removeEventFilter(&painted);
    CHECK(touched(row.bandRect(1)));
    CHECK(touched(row.squareRect(2)));
    CHECK(!touched(row.bandRect(0)));
    CHECK(!touched(row.bandRect(2).intersected(
        {row.bandRect(2).topLeft(), QSizeF{60., row.Height}})));

    // What waits can be told not to
    status.current = {};
    status.pending = m.chorus;
    status.wait = TimeVal::fromMsecs(500);
    m.itv.setSceneStatus(status);
    // It starts now, not at its flag
    CHECK(looks() == std::vector{none, none, none});
    m.menu(row, m.name(1), [&](QMenu& menu) { m.trigger(menu, "Do not launch"); });
    REQUIRE(asked.size() == 1);
    CHECK(asked[0].kind == Process::SceneRequest::Cancel);
    asked.clear();
    m.itv.setSceneStatus({});
    CHECK(looks() == std::vector{none, none, none});
    m.menu(row, m.name(1), [&](QMenu& menu) {
      CHECK(m.texts(menu).filter("Do not launch").isEmpty());
    });
  });
}

TEST_CASE("the markers are turned off at the end of their row", "[integration][scenes][markers][hold][gui]")
{
  using enum Scenario::SceneRow::Part;
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    const double zoom = m.pres.zoomRatio();
    m.disp.submit(new AddSceneMarker{m.itv, TimeVal::zero(), m.verse});
    m.disp.submit(new AddSceneMarker{m.itv, TimeVal::fromPixels(300., zoom), m.chorus});
    process_events();
    auto& row = m.row();
    const auto& stack = doc->commandStack();
    const int steps = stack.currentIndex();
    const auto power = row.powerRect();
    REQUIRE(!power.isEmpty());
    CHECK(row.hit(power.center()) == Scenario::SceneRow::Hit{Power});
    // After what adds a scene: the start is only for the time
    CHECK(power.left() == row.newSceneRect().right());
    CHECK(row.flagRect(0).left() == 0.);
    CHECK(row.launchRect(0).left() == 0.);
    const auto grab = [&] {
      QImage img{QSize{500, int(row.Height)}, QImage::Format_ARGB32};
      img.fill(Qt::black);
      QPainter p{&img};
      m.scene.render(&p, {}, row.mapRectToScene(QRectF{0., 0., 500., row.Height}));
      return img;
    };
    const auto on = grab();
    m.click(power.center().x());
    CHECK(!m.itv.followsMarkers());
    CHECK(grab() != on);
    CHECK(stack.currentIndex() == steps);
    m.click(power.center().x());
    CHECK(m.itv.followsMarkers());
    CHECK(grab() == on);
  });
}

TEST_CASE("the marker that is selected has its launch and its end beside it", "[integration][scenes][markers][gui]")
{
  using enum Scenario::SceneRow::Part;
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    const double zoom = m.pres.zoomRatio();
    const auto at = [&](double x) { return TimeVal::fromPixels(x, zoom); };
    m.disp.submit(new SetSceneSettings{m.itv, 1., std::chrono::milliseconds{}});
    m.disp.submit(new AddSceneMarker{m.itv, at(100.), m.verse});
    m.disp.submit(new AddSceneMarker{m.itv, at(400.), m.chorus});
    m.disp.submit(new AddSceneMarker{m.itv, at(460.), m.verse});
    process_events();
    auto& row = m.row();
    const auto find = [&](Scenario::SceneRow::Part part) -> std::optional<double> {
      for(double x = 90.; x < 460.; x += 1.)
        if(row.hit({x, 5.}).part == part)
          return x + 3.;
      return {};
    };
    const auto widths = [&] {
      return std::vector{row.flagRect(0).width(), row.flagRect(1).width()};
    };
    const auto rest = widths();
    CHECK(!find(Remove));
    m.click(m.name(0));
    REQUIRE(find(Remove));
    REQUIRE(find(Quantization));
    CHECK(widths()[0] > rest[0]);
    CHECK(widths()[1] == rest[1]);
    const auto dates = m.dates();
    m.clickMenu(*find(Quantization), [&](QMenu& menu) {
      for(auto act : menu.actions())
        if(act->text().trimmed() == "1/4")
          act->trigger();
    });
    CHECK(m.itv.scenes()->scenes[0].quantization == 4.);
    CHECK(m.dates() == dates);

    // No room: it is as the others
    m.click(m.name(1));
    CHECK(row.flagRect(1).width() == rest[1]);
    CHECK(row.hit({row.flagRect(1).right() - 2., 5.}).part == Name);

    m.click(m.name(0));
    m.click(*find(Remove));
    CHECK(m.dates() == std::vector{dates[1], dates[2]});
    doc->commandStack().undo();
    CHECK(m.dates() == dates);
  });
}

TEST_CASE("a marker at the end of its interval is still whole", "[integration][scenes][markers][gui]")
{
  using enum Scenario::SceneRow::Part;
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    const double zoom = m.pres.zoomRatio();
    const auto at = [&](double x) { return TimeVal::fromPixels(x, zoom); };
    m.itv.duration.setMaxDuration(m.itv.duration.defaultDuration());
    m.itv.duration.setMaxInfinite(false);
    m.disp.submit(new AddSceneMarker{m.itv, at(100.), m.verse});
    m.disp.submit(new AddSceneMarker{m.itv, at(200.), m.chorus});
    process_events();
    controlKey(true);
    auto& row = m.row();
    const double end = row.reach();
    m.drag(m.name(1), {m.name(1) + 40., end + 100.});
    CHECK(std::abs(m.dates()[1].toPixels(zoom) - end) <= 2.);
    CHECK(!row.launchRect(1).isEmpty());
    CHECK(row.flagRect(1).right() <= end);
    CHECK(row.bandRect(0).right() < row.flagRect(1).left());
    CHECK(row.hit(row.launchRect(1).center()) == Scenario::SceneRow::Hit{Launch, 1});
    CHECK(row.hit({m.name(1), 5.}) == Scenario::SceneRow::Hit{Name, 1});
    CHECK(row.hit({end - 1., 5.}) == Scenario::SceneRow::Hit{Name, 1});
    // It is dragged from there
    m.drag(m.name(1), {m.name(1) - 40., m.name(1) - 150.});
    CHECK(std::abs(m.dates()[1].toPixels(zoom) - (end - 151.)) <= 2.);
    CHECK(row.flagRect(1).left() == std::round(m.dates()[1].toPixels(zoom)));
    controlKey(false);
  });
}

TEST_CASE("a marker that is played from says so while it waits", "[integration][scenes][markers][gui]")
{
  const double rate = GENERATE(0., 1.);
  using Scenario::SceneLook;
  score::test::run_in_gui_app([=](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    const auto date = TimeVal::fromPixels(300., m.pres.zoomRatio());
    m.disp.submit(new AddSceneMarker{m.itv, date, m.chorus});
    process_events();
    auto& exec = app.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>().execution();
    QObject::disconnect(&exec, nullptr, nullptr, nullptr);
    std::vector<Process::SceneRequest> asked;
    QObject::connect(
        &m.itv, &Scenario::IntervalModel::sceneRequested, &m.itv,
        [&](const Process::SceneRequest& r) { asked.push_back(r); });
    m.disp.submit(new SetSceneSettings{m.itv, rate, std::chrono::milliseconds{}});
    m.itv.setExecuting(true);
    m.click(m.row().launchRect(0).center().x());
    REQUIRE(asked.size() == 1);
    CHECK(asked[0].kind == Process::SceneRequest::Move);
    CHECK(asked[0].scene == ossia::value{1});
    CHECK(asked[0].quantization == rate);
    CHECK(m.itv.waitingMarker().has_value() == (rate > 0.));
    CHECK(m.row().look(0) == (rate > 0. ? SceneLook::Waiting : SceneLook::None));
    m.itv.setWaitingMarker({});
    CHECK(m.row().look(0) == SceneLook::None);
    m.itv.setExecuting(false);
  });
}

TEST_CASE("a scene without a date opens as a marker does", "[integration][scenes][markers][gui]")
{
  using enum Scenario::SceneRow::Part;
  using Tag = Scenario::SceneTag::Part;
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    m.disp.submit(new AddScene{m.itv, QStringLiteral("Outro")});
    process_events();
    auto& row = m.row();
    auto& stack = doc->commandStack();
    const int steps = stack.currentIndex();
    auto& exec = app.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>().execution();
    QObject::disconnect(&exec, nullptr, nullptr, nullptr);
    int played = 0;
    QObject::connect(
        &exec, &Scenario::ScenarioExecution::jumpInInterval, &row, [&] { played++; });
    const auto at = [&](int scene, Tag part) {
      const auto r = row.squareRect(scene);
      for(double x = r.left() + 0.5; x < r.right(); x++)
        if(row.hit({x, 7.}) == Scenario::SceneRow::Hit{Square, scene, part})
          return x + 2.;
      FAIL("no part " << int(part));
      return 0.;
    };

    const auto closed = row.squareRect(1);
    const auto beside = row.squareRect(2);
    REQUIRE(!closed.isEmpty());
    m.click(closed.center().x());
    CHECK(played == 0);
    const auto open = row.squareRect(1);
    CHECK(open.width() > closed.width() + 40.);
    CHECK(open.right() == closed.right());
    CHECK(row.squareRect(2) == beside);
    CHECK(row.squareRect(0).right() <= open.left());

    // Again at the same place, whatever is there now
    m.click(closed.center().x());
    CHECK(stack.currentIndex() == steps);
    CHECK(!QApplication::activePopupWidget());

    m.click(at(1, Tag::Launch));
    CHECK(played == 1);
    CHECK(m.itv.sceneStatus().pending == m.chorus);
    m.itv.setSceneStatus({});
    m.clickMenu(at(1, Tag::Quantization), [&](QMenu& menu) {
      CHECK(menu.objectName() == "SceneQuantizationMenu");
    });
    m.click(at(1, Tag::Remove));
    CHECK(names(m.itv) == QStringList{"Verse", "Outro"});
    stack.undo();
    CHECK(names(m.itv).size() == 3);

    // Another one: only one is open
    m.click(row.squareRect(2).center().x());
    CHECK(row.squareRect(1).width() == closed.width());
    CHECK(row.squareRect(2).width() > closed.width());
    const auto press = [&](Qt::Key k, Qt::KeyboardModifiers mods) {
      QKeyEvent e{QEvent::KeyPress, k, mods};
      m.scene.sendEvent(&row, &e);
      process_events();
    };
    press(Qt::Key_C, Qt::ControlModifier);
    CHECK(QApplication::clipboard()->mimeData()->hasFormat("application/x-score-scene"));
    press(Qt::Key_Delete, {});
    CHECK(names(m.itv) == QStringList{"Verse", "A & B"});
    stack.undo();

    // Elsewhere closes it; a double click launches
    m.click(row.squareRect(1).center().x());
    m.selectNothing();
    CHECK(row.squareRect(1) == closed);
    played = 0;
    const double x = closed.center().x();
    m.click(x);
    m.mouse(QEvent::GraphicsSceneMouseDoubleClick, x, x);
    m.mouse(QEvent::GraphicsSceneMouseRelease, x, x);
    CHECK(played == 1);
    CHECK(stack.currentIndex() == steps);
    // Wherever it is on the square, the triangle included
    for(double to = closed.left() + 1.; to < closed.right() - 1.; to += 2.)
    {
      m.selectNothing();
      played = 0;
      m.click(to);
      m.mouse(QEvent::GraphicsSceneMouseDoubleClick, to, to);
      m.mouse(QEvent::GraphicsSceneMouseRelease, to, to);
      CAPTURE(to);
      CHECK(played == 1);
    }
    CHECK(names(m.itv).size() == 3);

    // With little room it is still there
    for(double room = 500.; room > 60.; room -= 7.)
    {
      row.setWidth(room, room);
      CAPTURE(room);
      const auto one = row.squareRect(1);
      if(one.isEmpty())
        continue;
      CHECK(one.right() <= room);
      for(int k : {0, 2})
        CHECK(!row.squareRect(k).intersects(one));
    }
  });
}

TEST_CASE("a scene is launched and moves the interval to its markers", "[integration][scenes][markers][launch][gui]")
{
  using enum Scenario::SceneMove;
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    const auto ms = [](double v) { return TimeVal::fromMsecs(v); };
    m.itv.duration.setDefaultDuration(ms(20000));
    m.itv.duration.setMaxInfinite(true);
    m.disp.submit(new AddSceneMarker{m.itv, ms(2000), m.chorus});
    m.disp.submit(new AddSceneMarker{m.itv, ms(4000), m.verse});
    m.disp.submit(new AddSceneMarker{m.itv, ms(8000), m.chorus});
    m.disp.submit(new AddSceneMarker{m.itv, ms(16000), m.chorus});
    process_events();
    const auto to = [&](Scenario::SceneMove move) {
      const auto r = Scenario::markerOf(m.itv, m.chorus, move);
      return r ? r->date.msec() : -1.;
    };
    CHECK(to(First) == 2000.);
    CHECK(to(Previous) == -1.);
    CHECK(to(Next) == 2000.);
    CHECK(to(Nearest) == 2000.);
    m.itv.duration.setPlayPercentage(9000. / 20000.);
    CHECK(to(First) == 2000.);
    CHECK(to(Previous) == 8000.);
    CHECK(to(Next) == 16000.);
    CHECK(to(Nearest) == 8000.);
    m.itv.duration.setPlayPercentage(13000. / 20000.);
    CHECK(to(Nearest) == 16000.);
    m.itv.duration.setPlayPercentage(17000. / 20000.);
    CHECK(to(Next) == -1.);
    CHECK(to(Nearest) == 16000.);

    auto& exec = app.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>().execution();
    QObject::disconnect(&exec, nullptr, nullptr, nullptr);
    std::vector<double> from;
    QObject::connect(
        &exec, &Scenario::ScenarioExecution::jumpInInterval, &m.itv,
        [&](Scenario::IntervalModel*, const TimeVal& t, double rate, double) {
      CHECK(rate == Scenario::sceneQuantization(m.itv));
      from.push_back(t.msec());
    });
    const auto choose = [&](QMenu& menu) {
      auto sub = menu.findChild<QMenu*>("LaunchAndMove");
      REQUIRE(sub);
      const auto actions = sub->actions();
      REQUIRE(actions.size() == 4);
      CHECK(!actions[2]->isEnabled());
      actions[1]->trigger();
    };
    m.menu(m.row(), m.name(0), choose);
    CHECK(from == std::vector{16000.});
    // Not for a scene without a marker
    m.disp.submit(new AddScene{m.itv, QStringLiteral("Outro")});
    process_events();
    m.menu(m.row(), m.row().squareRect(2).center().x(), [&](QMenu& menu) {
      CHECK(!menu.findChild<QMenu*>("LaunchAndMove"));
    });
  });
}

TEST_CASE("the signs of the row of scenes stay in their place", "[integration][scenes][markers][paint][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    const double zoom = m.pres.zoomRatio();
    const auto at = [&](double x) { return TimeVal::fromPixels(x, zoom); };
    m.disp.submit(new AddSceneMarker{m.itv, at(200.), m.verse});
    process_events();
    auto& row = m.row();
    // In the middle of the row, to the pixel
    for(const int scale : {1, 2})
    {
      QImage img{QSize{int(row.reach()) * scale, int(row.Height) * scale}, QImage::Format_RGB32};
      img.setDevicePixelRatio(scale);
      img.fill(Qt::black);
      QPainter p{&img};
      m.scene.render(
          &p, QRectF{0., 0., row.reach(), row.Height},
          row.mapRectToScene(QRectF{0., 0., row.reach(), row.Height}));
      p.end();
      const auto middle = [&](const QRectF& r) {
        const auto back = img.pixelColor(int(r.left() + 0.5) * scale, scale);
        int first = -1, last = -1;
        for(int y = 0; y < img.height(); y++)
          for(int x = int(r.left() + 1.) * scale; x < int(r.right() - 1.) * scale; x++)
            if(score::contrast(img.pixelColor(x, y), back) > 1.6)
            {
              first = first < 0 ? y : first;
              last = y;
            }
        return first + last + 1;
      };
      CAPTURE(scale);
      CHECK(middle(row.newSceneRect()) == img.height());
      CHECK(std::abs(middle(row.powerRect()) - img.height()) <= 1);
    }

    // What starts before the view is still told at its left, whatever is scrolled
    m.disp.submit(new MoveSceneMarker{m.itv, at(200.), TimeVal::zero()});
    m.pres.setZoomRatio(zoom / 6.);
    process_events();
    auto& bar = *m.pres.view().view().horizontalScrollBar();
    REQUIRE(bar.maximum() > 300);
    double last_x = -1.;
    for(int v = 0; v <= 300; v += 3)
    {
      bar.setValue(v);
      const auto launch = m.row().launchRect(0);
      REQUIRE(!launch.isEmpty());
      const double x = m.row().mapToScene(launch.topLeft()).x()
                       - m.pres.view().view().mapToScene(0, 0).x();
      CAPTURE(v, x);
      if(v > 60)
        CHECK(std::abs(x - last_x) <= 1.);
      last_x = x;
    }
  });
}

TEST_CASE("no marker is before the start of its interval", "[integration][scenes][markers][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    const double zoom = m.pres.zoomRatio();
    const auto at = [&](double x) { return TimeVal::fromPixels(x, zoom); };
    m.disp.submit(new AddSceneMarker{m.itv, at(200.), m.verse});
    m.disp.submit(new AddSceneMarker{m.itv, at(400.), m.chorus});
    process_events();
    m.drag(m.name(0), {150., 40., 5., -10., -80., -400.});
    CHECK(m.dates() == std::vector{TimeVal::zero(), at(400.)});
    // Never over the one before
    m.drag(m.name(1), {100., 10., -50., -400.});
    REQUIRE(m.dates().size() == 2);
    CHECK(m.dates()[0] == TimeVal::zero());
    CHECK(m.dates()[1] > TimeVal::zero());
    CHECK(m.itv.sceneMarkers()[1].scene == m.chorus);
    doc->commandStack().undo();
    CHECK(m.dates() == std::vector{TimeVal::zero(), at(400.)});

    // From a file
    auto saved = *m.itv.scenes();
    saved.markers[0].date = TimeVal::fromMsecs(-3000);
    const auto json = readJson(toJson(saved));
    Process::SceneSettings loaded;
    JSONWriter{json}.write(loaded);
    REQUIRE(loaded.markers.size() == 2);
    CHECK(loaded.markers[0].date == TimeVal::zero());
    CHECK(loaded.markers[0].scene == m.verse);
    CHECK(loaded.markers[1].date == at(400.));
  });
}

TEST_CASE("markers are copied, cut and pasted", "[integration][scenes][markers][clipboard][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    const double zoom = m.pres.zoomRatio();
    const auto at = [&](double x) { return TimeVal::fromPixels(x, zoom); };
    controlKey(true);
    m.disp.submit(new AddSceneMarker{m.itv, at(100.), m.verse});
    m.disp.submit(new AddSceneMarker{m.itv, at(400.), m.chorus});
    process_events();
    auto& stack = doc->commandStack();
    auto& row = m.row();
    const auto press = [&](Qt::Key k) {
      for(auto type : {QEvent::ShortcutOverride, QEvent::KeyPress})
      {
        QKeyEvent e{type, k, Qt::ControlModifier};
        e.ignore();
        m.scene.sendEvent(&row, &e);
        CHECK(e.isAccepted());
      }
      process_events();
    };
    const auto point = [&](double x) {
      QGraphicsSceneHoverEvent e{QEvent::GraphicsSceneHoverMove};
      e.setPos({x, 5.});
      m.scene.sendEvent(&row, &e);
    };
    const auto before = *m.itv.scenes();
    const int steps = stack.currentIndex();

    m.click(m.name(0));
    press(Qt::Key_C);
    CHECK(stack.currentIndex() == steps);
    // At the mouse: the same scene again
    point(250.);
    press(Qt::Key_V);
    CHECK(stack.currentIndex() == steps + 1);
    REQUIRE(m.itv.sceneMarkers().size() == 3);
    CHECK(m.itv.sceneMarkers()[1].scene == m.verse);
    CHECK(std::abs(m.itv.sceneMarkers()[1].date.toPixels(zoom) - 250.) <= 1.);
    CHECK(m.itv.scenes()->scenes == before.scenes);
    // The sign of a new marker is not left under it
    const auto shot = [&] {
      QImage img{QSize{600, int(row.Height)}, QImage::Format_ARGB32};
      img.fill(Qt::black);
      QPainter p{&img};
      m.scene.render(&p, {}, row.mapRectToScene(QRectF{0., 0., 600., row.Height}));
      return img;
    };
    const auto pasted = shot();
    {
      QGraphicsSceneHoverEvent e{QEvent::GraphicsSceneHoverLeave};
      m.scene.sendEvent(&row, &e);
    }
    CHECK(shot() == pasted);
    stack.undo();
    CHECK(*m.itv.scenes() == before);

    m.click(m.name(1));
    press(Qt::Key_X);
    CHECK(m.dates().size() == 1);
    CHECK(names(m.itv).size() == 2);
    point(600.);
    press(Qt::Key_V);
    REQUIRE(m.dates().size() == 2);
    CHECK(m.itv.sceneMarkers()[1].scene == m.chorus);
    stack.undo();
    stack.undo();

    // In an interval that has no such scene, it is a new one
    auto other = score::test::new_document(app);
    Markers o{*other};
    o.disp.submit(new RemoveScene{o.itv, o.chorus});
    process_events();
    QGraphicsSceneHoverEvent e{QEvent::GraphicsSceneHoverMove};
    e.setPos({200., 5.});
    o.scene.sendEvent(&o.row(), &e);
    QKeyEvent paste{QEvent::KeyPress, Qt::Key_V, Qt::ControlModifier};
    o.scene.sendEvent(&o.row(), &paste);
    process_events();
    CHECK(names(o.itv) == QStringList{"Verse", "A & B"});
    REQUIRE(o.itv.sceneMarkers().size() == 1);
    CHECK(o.itv.sceneMarkers()[0].scene == o.itv.scenes()->scenes[1].id);
    other->commandStack().undo();
    CHECK(names(o.itv) == QStringList{"Verse"});
    controlKey(false);
  });
}

TEST_CASE("the scenes are launched over the nodes of their interval", "[integration][scenes][nodal][gui]")
{
  using Scenario::SceneLook;
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    auto& bar = m.pres.view().sceneBar();
    CHECK(bar.isHidden());
    m.pres.setNodalMode(true);
    process_events();
    CHECK(!bar.isHidden());
    CHECK(bar.height() == Scenario::SceneLaunchBar::Height);
    // Its window may not be shown
    const auto resize = [&](int w) {
      const auto before = bar.size();
      bar.resize(w, bar.height());
      QResizeEvent e{bar.size(), before};
      QApplication::sendEvent(&bar, &e);
    };
    resize(900);
    REQUIRE(bar.tags().size() == 2);
    CHECK(!bar.tags()[0].launchRect.isEmpty());
    CHECK(bar.tags()[1].label == Process::NumberedLabel{1, "A & B"});

    Process::SceneStatus status;
    status.running = true;
    status.current = m.verse;
    m.itv.setSceneStatus(status);
    m.itv.setExecuting(true);
    CHECK(bar.tags()[0].look == SceneLook::Playing);
    std::vector<ossia::value> asked;
    QObject::connect(
        &m.itv, &Scenario::IntervalModel::sceneRequested, &bar,
        [&](const Process::SceneRequest& r) {
      CHECK(!r.quantization);
      asked.push_back(r.scene);
    });
    click(bar, bar.tags()[1].rect.center().toPoint());
    CHECK(asked == std::vector<ossia::value>{1});
    status.pending = m.chorus;
    m.itv.setSceneStatus(status);
    CHECK(bar.tags()[1].look == SceneLook::Waiting);
    m.itv.setSceneStatus({});

    // With less room the triangles go, then the names, then the last ones
    for(int i = 0; i < 18; i++)
      m.disp.submit(new AddScene{m.itv, QStringLiteral("Another")});
    double last = 1e9;
    int names = 2500;
    do
      resize(names -= 10);
    while(!bar.tags().front().launchRect.isEmpty());
    for(int w : {2500, names, 500, 120})
    {
      resize(w);
      CAPTURE(w);
      REQUIRE(!bar.tags().empty());
      const auto& t = bar.tags().front();
      CHECK(t.launchRect.isEmpty() == (w < 2500));
      CHECK(t.label == Process::NumberedLabel{0, w > 1000 ? "Verse" : ""});
      CHECK(bar.more().isEmpty() == (w > 200));
      for(const auto& tag : bar.tags())
        CHECK(tag.rect.right() <= w);
      CHECK(t.rect.width() <= last);
      last = t.rect.width();
    }

    // Nothing without scenes, nor for the timeline
    m.pres.setNodalMode(false);
    CHECK(bar.isHidden());
    m.pres.setNodalMode(true);
    CHECK(!bar.isHidden());
    // Nor for a process that is opened from its node
    auto& drums = *score::test::add_process(
        *doc, QStringLiteral("49047204-5c1e-4b54-9f43-2b583f664b2e"), {});
    m.pres.setDisplayedProcess(&drums);
    REQUIRE(m.pres.displayedProcess() == &drums);
    CHECK(bar.isHidden());
    m.pres.goUpALevel();
    REQUIRE(m.pres.displayedProcess() == nullptr);
    CHECK(m.pres.isNodal());
    CHECK(!bar.isHidden());
    while(m.itv.scenes())
      m.disp.submit(new RemoveScene{m.itv, m.itv.scenes()->scenes.front().id});
    CHECK(bar.isHidden());
  });
}

TEST_CASE("a crowded marker is selected and moved, not played from", "[integration][scenes][markers][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    const double zoom = m.pres.zoomRatio();
    const auto at = [&](double x) { return TimeVal::fromPixels(x, zoom); };
    m.disp.submit(new AddSceneMarker{m.itv, at(200.), m.verse});
    m.disp.submit(new AddSceneMarker{m.itv, at(220.), m.chorus});
    process_events();
    auto& exec = app.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>().execution();
    QObject::disconnect(&exec, nullptr, nullptr, nullptr);
    std::vector<TimeVal> from;
    QObject::connect(
        &exec, &Scenario::ScenarioExecution::jumpInInterval, &m.itv,
        [&](Scenario::IntervalModel*, const TimeVal& t, double, double) { from.push_back(t); });
    int asked = 0;
    QObject::connect(
        &m.itv, &Scenario::IntervalModel::sceneRequested, &m.itv, [&] { asked++; });
    Process::SceneStatus status;
    status.running = true;
    m.itv.setSceneStatus(status);

    auto& row = m.row();
    REQUIRE(row.launchRect(0).isEmpty());
    REQUIRE(row.flagRect(0).width() > 6.);
    for(double x : {201., row.flagRect(0).center().x()})
    {
      doc->context().selectionStack.deselect();
      m.click(x);
      CHECK(from.empty());
      CHECK(asked == 0);
      CHECK(doc->context().selectionStack.currentSelection().contains(
          m.itv.sceneModel(m.verse)));
    }
    m.menu(row, 204., [&](QMenu& menu) { m.trigger(menu, "Play from here"); });
    CHECK(from == std::vector{at(200.)});
    from.clear();
    m.menu(row, m.name(1), [&](QMenu& menu) { m.trigger(menu, "Play from here"); });
    CHECK(from == std::vector{at(220.)});
  });
}

TEST_CASE("the header tells what plays, what waits and the next marker", "[integration][scenes][markers][hold][gui]")
{
  using Part = Scenario::SceneReadout::Part;
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    m.pres.view().view().window()->resize(1600, 900);
    m.disp.submit(new AddSceneMarker{m.itv, TimeVal::zero(), m.verse});
    m.disp.submit(new AddSceneMarker{m.itv, TimeVal::fromMsecs(8500), m.chorus});
    process_events();
    const auto bar = doc->view()->centralViews().findChild<QWidget*>("SceneReadout");
    REQUIRE(bar);
    auto& shown = static_cast<Scenario::SceneReadoutBar&>(*bar);
    REQUIRE(shown.readout());
    const auto& readout = *shown.readout();
    CHECK(bar->isHidden());
    // The window is not shown: nothing lays out this row
    auto* row = bar->parentWidget()->parentWidget();
    REQUIRE(row);
    row->resize(1500, row->height());
    process_events();

    std::vector<Process::SceneRequest> asked;
    QObject::connect(
        &m.itv, &Scenario::IntervalModel::sceneRequested, &m.itv,
        [&](const Process::SceneRequest& r) { asked.push_back(r); });
    const auto kinds = [&] {
      std::vector<int> res;
      for(const auto& r : std::exchange(asked, {}))
        res.push_back(r.kind);
      return res;
    };
    using kinds_t = std::vector<int>;
    const auto press = [&](Part part) {
      const auto at = readout.rect(part).center();
      QMouseEvent ev{
          QEvent::MouseButtonRelease, at, bar->mapToGlobal(at), Qt::LeftButton,
          Qt::NoButton, Qt::NoModifier};
      QApplication::sendEvent(bar, &ev);
    };

    Process::SceneStatus status;
    status.running = true;
    status.current = m.verse;
    status.asker = Process::SceneAsker::Marker;
    m.itv.setSceneStatus(status);
    process_events();
    CHECK(!bar->isHidden());
    CHECK(bar->sizeHint().width() >= readout.width());
    // With all the room there can be
    Scenario::SceneReadout wide{m.itv};
    const auto text = [&] {
      wide.refresh(600.);
      return wide.text();
    };
    CHECK(text() == "0 - Verse | 1 \u00b7 5.2");
    CHECK(!readout.displaced());
    press(Part::Timeline);
    CHECK(asked.empty());

    // By hand, then something waits
    status.current = m.chorus;
    status.asker = Process::SceneAsker::Interface;
    m.itv.setSceneStatus(status);
    CHECK(readout.displaced());
    text();
    const double playing = wide.rect(Part::Playing).width();
    status.asker = Process::SceneAsker::Marker;
    m.itv.setSceneStatus(status);
    text();
    CHECK(wide.rect(Part::Playing).width() == playing);
    status.asker = Process::SceneAsker::Remote;
    status.pending = m.verse;
    status.wait = TimeVal::fromMsecs(1000);
    m.itv.setSceneStatus(status);
    CHECK(text() == "1 - A & B | > 0 - Verse 2.0 | 1 \u00b7 5.2");
    status.wait = TimeVal::fromMsecs(500);
    m.itv.setSceneStatus(status);
    CHECK(text().contains("Verse 1.0"));
    press(Part::Timeline);
    CHECK(kinds() == kinds_t{Process::SceneRequest::Back});

    // Held
    status.pending = {};
    status.wait = {};
    m.itv.setSceneStatus(status);
    m.itv.setFollowsMarkers(false);
    CHECK(text() == "1 - A & B");
    CHECK(readout.displaced());

    // In the menu of the scenes
    const auto menu = [&](const QString& name, bool checked) {
      press(Part::Playing);
      auto opened = qobject_cast<QMenu*>(QApplication::activePopupWidget());
      REQUIRE(opened);
      const auto actions = opened->actions();
      const auto it
          = ossia::find_if(actions, [&](auto a) { return a->text() == name; });
      REQUIRE(it != actions.end());
      CHECK((*it)->isChecked() == checked);
      (*it)->trigger();
      opened->close();
      process_events();
    };
    menu("Follow the markers", false);
    CHECK(m.itv.followsMarkers());
    menu("Follow the markers", true);
    CHECK(!m.itv.followsMarkers());
    CHECK(kinds().empty());
    menu("Back to timeline", false);
    CHECK(m.itv.followsMarkers());
    CHECK(kinds() == kinds_t{Process::SceneRequest::Back});

    // Past the last marker
    const auto whole = m.itv.duration.isMaxInfinite()
                           ? m.itv.duration.defaultDuration()
                           : m.itv.duration.maxDuration();
    m.itv.duration.setPlayPercentage(TimeVal::fromMsecs(9000) / whole);
    CHECK(text() == "1 - A & B");

    // The nodes have the same, with another interval it goes
    m.pres.setNodalMode(true);
    process_events();
    CHECK(!bar->isHidden());
    CHECK(shown.readout()->text() == "1 - A & B");
    m.pres.setNodalMode(false);

    // Less room: the names go first
    Scenario::SceneReadout narrow{m.itv};
    status.pending = m.verse;
    m.itv.setSceneStatus(status);
    m.itv.duration.setPlayPercentage(0.);
    for(double room = 400.; room >= 0.; room -= 1.)
    {
      narrow.refresh(room);
      CAPTURE(room, narrow.text());
      CHECK(narrow.width() <= room);
    }
    narrow.refresh(110.);
    CHECK(narrow.playing() == 1);
    CHECK(narrow.waiting() == 0);
    m.itv.setSceneStatus({});
    CHECK(bar->isHidden());
  });
}

TEST_CASE("the marker that was clicked is removed with Delete", "[integration][scenes][markers][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    const double zoom = m.pres.zoomRatio();
    const auto at = [&](double x) { return TimeVal::fromPixels(x, zoom); };
    m.disp.submit(new AddSceneMarker{m.itv, at(200.), m.verse});
    m.disp.submit(new AddSceneMarker{m.itv, at(400.), m.chorus});
    process_events();
    if(!score::test::showAndActivate(*m.pres.view().view().window()))
      SKIP("the window cannot be activated here");
    auto& stack = doc->commandStack();
    const auto before = *m.itv.scenes();
    const int steps = stack.currentIndex();
    // As the scene gets it: whether it is left to the shortcuts
    const auto press = [&](int k) {
      auto on = m.scene.focusItem();
      if(!on)
        return false;
      QKeyEvent ask{QEvent::ShortcutOverride, k, Qt::NoModifier};
      ask.ignore();
      m.scene.sendEvent(on, &ask);
      if(!ask.isAccepted())
        return false;
      QKeyEvent ev{QEvent::KeyPress, k, Qt::NoModifier};
      m.scene.sendEvent(on, &ev);
      process_events();
      return ev.isAccepted();
    };
    const auto shot = [&] {
      process_events();
      QImage img{QSize{600, int(m.row().Height)}, QImage::Format_ARGB32};
      img.fill(Qt::black);
      QPainter p{&img};
      m.scene.render(&p, {}, m.row().mapRectToScene(QRectF{0., 0., 600., m.row().Height}));
      return img;
    };

    CHECK_FALSE(press(Qt::Key_Delete));
    m.click(m.name(1));
    CHECK_FALSE(press(Qt::Key_M));
    CHECK(press(Qt::Key_Delete));
    CHECK(stack.currentIndex() == steps + 1);
    REQUIRE(m.itv.sceneMarkers().size() == 1);
    CHECK(m.itv.sceneMarkers()[0].scene == m.verse);
    CHECK(m.itv.scenes()->scenes.size() == 2);
    // A key held down does not remove them all, nor what holds them
    CHECK(press(Qt::Key_Delete));
    CHECK(stack.currentIndex() == steps + 1);
    stack.undo();
    CHECK(*m.itv.scenes() == before);

    // Where it was dragged
    const double x = m.name(0);
    m.drag(x, {x + 20., x + 60.});
    REQUIRE(stack.currentIndex() == steps + 1);
    CHECK(press(Qt::Key_Backspace));
    REQUIRE(m.itv.sceneMarkers().size() == 1);
    CHECK(m.itv.sceneMarkers()[0].scene == m.chorus);
    stack.undo();
    stack.undo();
    CHECK(*m.itv.scenes() == before);

    // Something else has the keyboard
    m.click(m.name(0));
    const auto selected = shot();
    m.scene.setFocusItem(nullptr);
    CHECK(shot() != selected);
    CHECK_FALSE(press(Qt::Key_Delete));
    CHECK(*m.itv.scenes() == before);

    m.menu(m.row(), m.name(0), [&](QMenu& menu) {
      const auto actions = menu.actions();
      const auto it = ossia::find_if(
          actions, [](auto a) { return a->text() == "Remove marker"; });
      REQUIRE(it != actions.end());
      CHECK((*it)->shortcut() == QKeySequence{QKeySequence::Delete});
    });
  });
}

TEST_CASE("the squares of the scenes leave the markers usable", "[integration][scenes][markers][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    using enum Scenario::SceneRow::Part;
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    for(int i = 0; i < 12; i++)
      m.disp.submit(new AddScene{m.itv, QString{}});
    const auto end = m.itv.duration.defaultDuration();
    m.itv.duration.setMaxDuration(end);
    m.itv.duration.setMaxInfinite(false);
    for(double part : {0.1, 0.55, 0.8, 0.9, 0.97, 0.995})
      m.disp.submit(new AddSceneMarker{m.itv, end * part, m.verse});
    process_events();
    auto& row = m.row();
    const double viewed = m.pres.view().view().viewport()->width();
    REQUIRE(viewed > 100.);
    int shown = 0, triangles = 0;
    for(double width = 30.; width < 6000.; width *= 1.07)
      for(double room : {width, width + 9., width + 400.})
      {
        const double ratio = double(end.impl) / width;
        row.setZoomRatio(ratio);
        row.setWidth(width, room);
        const auto add = row.newSceneRect();
        shown += !add.isEmpty();
        for(int i = 0; i < 6; i++)
        {
          const double x = std::round(m.dates()[i].toPixels(ratio));
          CAPTURE(width, room, i, x, add.x());
          CHECK(row.bandRect(i).right() <= width + 3.);
          for(double by : {-4., 0., 4.})
          {
            const auto part = row.hit({x + by, 9.}).part;
            CHECK(
                (part == Name || part == Launch
                 || (part == Power && row.powerRect().contains(QPointF{x + by, 9.}))));
          }
          if(const auto r = row.launchRect(i); !r.isEmpty())
          {
            triangles++;
            for(double p : {r.left() + 1., r.center().x(), r.right() - 1.})
              CHECK(row.hit({p, 9.}) == Scenario::SceneRow::Hit{Launch, i});
          }
        }
        if(room > width + 100. && room < viewed)
        {
          // After the end, away from the time
          CHECK(!add.isEmpty());
          CHECK(add.left() > width);
          CHECK(!row.contains({width + 40., 9.}));
        }
      }
    CHECK(shown > 100);
    CHECK(triangles > 100);
  });
}

TEST_CASE("scenes are edited in their row", "[integration][scenes][markers][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    const double zoom = m.pres.zoomRatio();
    const auto at = [&](double x) { return TimeVal::fromPixels(x, zoom); };
    auto& row = m.row();
    auto& stack = doc->commandStack();
    const auto dialog = [] {
      for(auto w : QApplication::topLevelWidgets())
        if(auto d = qobject_cast<QInputDialog*>(w); d && d->isVisible())
          return d;
      FAIL("no dialog");
      std::abort();
    };

    // A click where there is nothing opens the list
    m.clickMenu(150., [&](QMenu& menu) { m.trigger(menu, "1 - A && B"); });
    REQUIRE(m.itv.sceneMarkers().size() == 1);
    CHECK(m.itv.sceneMarkers()[0].scene == m.chorus);
    CHECK(!row.squareRect(1).isEmpty());
    CHECK(!row.squareRect(0).isEmpty());

    // Its name
    int steps = stack.currentIndex();
    QGraphicsSceneMouseEvent ev{QEvent::GraphicsSceneMouseDoubleClick};
    ev.setButton(Qt::LeftButton);
    ev.setPos({m.name(0), 5.});
    m.scene.sendEvent(&row, &ev);
    const auto editor = [&] {
      Process::TextEditor* res{};
      for(auto child : row.childItems())
        if(auto e = dynamic_cast<Process::TextEditor*>(child); e && e->isVisible())
          res = e;
      return res;
    };
    const auto look = [&] {
      QImage img{QSize{1200, 30}, QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::black);
      QPainter p{&img};
      m.scene.render(&p, img.rect(), row.mapRectToScene(QRectF{0., 0., 600., 15.}));
      return img;
    };
    REQUIRE(editor());
    CHECK(editor()->line().text() == "A & B");
    // The tag draws it, at the place of the name
    const auto selected = look();
    editor()->line().deselect();
    editor()->line().setReadOnly(true);
    const auto plain = look();
    CHECK(plain != selected);
    editor()->finish(false);
    process_events();

    // From the keyboard, with or without a date
    const auto f2 = [&] {
      for(auto type : {QEvent::ShortcutOverride, QEvent::KeyPress})
      {
        QKeyEvent e{type, Qt::Key_F2, Qt::NoModifier};
        e.ignore();
        m.scene.sendEvent(&row, &e);
        CHECK(e.isAccepted());
      }
      process_events();
    };
    for(const double x : {m.name(0), row.squareRect(0).center().x()})
    {
      m.selectNothing();
      m.click(x);
      CHECK(!editor());
      f2();
      REQUIRE(editor());
      CHECK(editor()->line().text() == (x == m.name(0) ? "A & B" : "Verse"));
      editor()->finish(false);
      process_events();
    }
    CHECK(stack.currentIndex() == steps);
    m.selectNothing();
    doc->context().selectionStack.deselect();
    CHECK(stack.currentIndex() == steps);
    CHECK(names(m.itv)[1] == "A & B");
    {
      const auto after = look();
      // Of the first letters: other signs come after the name
      const int left = int(2. * m.name(0)) - 6;
      const int right = left + 6 + int(2. * Scenario::SceneTag::textWidth("A &"));
      int different = 0;
      for(int y = 2; y < 24; y++)
        for(int x = left; x < right; x++)
          different += plain.pixel(x, y) != after.pixel(x, y);
      CHECK(different == 0);
    }
    m.scene.sendEvent(&row, &ev);
    REQUIRE(editor());
    editor()->line().setText("Bridge");
    editor()->finish(true);
    process_events();
    CHECK(names(m.itv) == QStringList{"Verse", "Bridge"});
    CHECK(stack.currentIndex() == steps + 1);
    CHECK(!doc->context().selectionStack.currentSelection().contains(&m.itv));
    m.click(m.name(0));
    CHECK(doc->context().selectionStack.currentSelection().contains(
        m.itv.sceneModel(m.itv.sceneMarkers()[0].scene)));

    // One more, without a date
    steps = stack.currentIndex();
    m.click(row.newSceneRect().center().x());
    dialog()->setTextValue("Black");
    dialog()->accept();
    process_events();
    CHECK(names(m.itv) == QStringList{"Verse", "Bridge", "Black"});
    CHECK(m.itv.sceneMarkers().size() == 1);
    CHECK(stack.currentIndex() == steps + 1);
    CHECK(!row.squareRect(2).isEmpty());

    // Those for which there is no room are in a list
    for(int i = 0; i < 80; i++)
      m.disp.submit(new AddScene{m.itv, QString{}});
    process_events();
    CHECK(row.squareRect(82).isEmpty());
    CHECK(!row.squareRect(0).isEmpty());
    const auto more = row.newSceneRect().center() - QPointF{17., 0.};
    CHECK(row.hit(more).part == Scenario::SceneRow::Part::More);
    m.clickMenu(more.x(), [&](QMenu& menu) {
      CHECK(m.texts(menu).size() > 82);
    });
    while(stack.currentIndex() > steps)
      stack.undo();

    // What a drag causes is a part of it
    m.disp.submit(new AddSceneMarker{m.itv, at(500.), m.verse});
    const auto before = *m.itv.scenes();
    steps = stack.currentIndex();
    bool reacting{};
    const auto follow = QObject::connect(
        &m.itv, &Scenario::IntervalModel::scenesChanged, &row, [&] {
      if(std::exchange(reacting, true))
        return;
      const auto name = QString::number(m.itv.sceneMarkers()[0].date.impl);
      m.disp.submit(new RenameScene{m.itv, m.verse, name});
      reacting = false;
    });
    const double x = m.name(0);
    m.drag(x, {x + 20., x + 60., x + 90.});
    QObject::disconnect(follow);
    const auto after = *m.itv.scenes();
    CHECK(after.markers[0].date > before.markers[0].date);
    CHECK(after.scenes[0].name == QString::number(after.markers[0].date.impl));
    CHECK(stack.currentIndex() == steps + 1);
    stack.undo();
    CHECK(*m.itv.scenes() == before);
    stack.redo();
    CHECK(*m.itv.scenes() == after);
  });
}

TEST_CASE("the scenes of a box under its header", "[integration][scenes][markers][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& scenar = score::test::base_scenario(*doc);
    Macro m{new AddProcessInNewBoxMacro, doc->context()};
    auto& box = m.createBox(
        scenar, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(9000), 0.1);
    m.createProcessInNewSlot(
        box, UuidKey<Process::ProcessModel>::fromString(smooth_uuid), {}, {});
    m.commit();
    process_events();

    auto pres = score::IDocument::get<Scenario::ScenarioDocumentPresenter>(*doc);
    const auto shown = [&]() -> Scenario::TemporalIntervalPresenter& {
      for(auto item : pres->view().scene().items())
        if(auto v = dynamic_cast<Scenario::TemporalIntervalView*>(item);
           v && &v->presenter().model() == &box)
          return const_cast<Scenario::TemporalIntervalPresenter&>(v->presenter());
      FAIL("no box");
      std::abort();
    };
    const auto header
        = [&] {
      const auto& slot = shown().getSlots().front();
      if(auto layers = slot.getLayerSlot())
        return layers->header->y();
      return slot.getNodalSlot()->header->y();
    };
    CHECK(!shown().sceneRow());
    const double slot = header();
    const double height = shown().view()->height();
    const double model_height = box.getHeight();

    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new AddScene{box, QStringLiteral("Verse")});
    process_events();
    REQUIRE(shown().sceneRow());
    auto& row = *shown().sceneRow();
    const double taken = shown().slotsTop();
    CHECK(taken >= Scenario::SceneRow::Height);
    CHECK(header() == slot + taken);
    CHECK(row.y() >= 0.);
    CHECK(row.y() + Scenario::SceneRow::Height <= header());
    CHECK(shown().view()->height() == height + taken);
    CHECK(box.getHeight() > model_height);

    // The dates are those of the box, and the row ends with it
    const auto verse = box.scenes()->scenes[0].id;
    disp.submit(new AddSceneMarker{box, TimeVal::fromMsecs(4000), verse});
    const auto x = row.mapToParent(row.flagRect(0).topLeft()).x();
    CHECK(std::abs(x - TimeVal::fromMsecs(4000).toPixels(pres->zoomRatio())) <= 1.);
    CHECK(row.boundingRect().right() <= shown().view()->defaultWidth() + 10.);

    doc->commandStack().undo();
    doc->commandStack().undo();
    process_events();
    CHECK(!shown().sceneRow());
    CHECK(header() == slot);
    CHECK(shown().view()->height() == height);
    doc->commandStack().redo();
    doc->commandStack().redo();
    process_events();

    // What plays is in the header, folded or not
    const auto button = [&]() -> Scenario::SceneButton* {
      for(auto item : pres->view().scene().items())
        if(auto b = qgraphicsitem_cast<Scenario::SceneButton*>(item); b && b->isVisible())
          return b;
      return nullptr;
    };
    Process::SceneStatus status;
    status.running = true;
    status.current = verse;
    CHECK(!button());
    box.setSceneStatus(status);
    REQUIRE(button());
    const double unfolded = box.getHeight();
    box.setSmallViewVisible(false);
    process_events();
    // Folded, its scenes are still there
    REQUIRE(shown().sceneRow());
    CHECK(shown().sceneRow()->y() + Scenario::SceneRow::Height <= header());
    CHECK(header() == slot + taken);
    CHECK(box.getHeight() < unfolded);
    REQUIRE(button());
    CHECK(button()->readout().playing() == 0);
    CHECK(button()->readout().waiting() == -1);
    box.setSceneStatus({});
    CHECK(!button());
    box.setSmallViewVisible(true);
    process_events();
    REQUIRE(shown().sceneRow());
    CHECK(header() == slot + taken);
  });
}

TEST_CASE("a marker of a box can be after its default duration", "[integration][scenes][markers][gui]")
{
  const bool infinite = GENERATE(false, true);
  score::test::run_in_gui_app([=](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& scenar = score::test::base_scenario(*doc);
    Macro macro{new AddProcessInNewBoxMacro, doc->context()};
    auto& box = macro.createBox(
        scenar, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(9000), 0.1);
    macro.createProcessInNewSlot(
        box, UuidKey<Process::ProcessModel>::fromString(smooth_uuid), {}, {});
    macro.commit();
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new AddScene{box, QStringLiteral("Verse")});
    const auto verse = box.scenes()->scenes[0].id;
    disp.submit(new AddSceneMarker{box, TimeVal::fromMsecs(4000), verse});
    box.duration.setMaxDuration(TimeVal::fromMsecs(20000));
    box.duration.setMaxInfinite(infinite);
    process_events();

    auto pres = score::IDocument::get<Scenario::ScenarioDocumentPresenter>(*doc);
    auto& scene = pres->view().scene();
    const auto row = [&]() -> Scenario::SceneRow& {
      for(auto item : scene.items())
        if(auto r = dynamic_cast<Scenario::SceneRow*>(item);
           r && dynamic_cast<Scenario::TemporalIntervalView*>(r->parentItem()))
          return *r;
      FAIL("no row");
      std::abort();
    };
    const double zoom = pres->zoomRatio();
    const auto px = [&](double ms) { return TimeVal::fromMsecs(ms).toPixels(zoom); };
    REQUIRE(!row().squareRect(0).isEmpty());

    controlKey(true);
    const double from = row().flagRect(0).center().x();
    const double by = from - px(4000);
    const auto mouse = [&](QEvent::Type t, double x) {
      auto& on = row();
      QGraphicsSceneMouseEvent ev{t};
      ev.setButton(Qt::LeftButton);
      ev.setButtons(
          t == QEvent::GraphicsSceneMouseRelease ? Qt::NoButton : Qt::LeftButton);
      ev.setPos({x, 5.});
      ev.setScenePos(on.mapToScene(ev.pos()));
      ev.setScreenPos(QPoint(int(x), 5));
      ev.setButtonDownPos(Qt::LeftButton, {from, 5.});
      ev.setButtonDownScreenPos(Qt::LeftButton, QPoint(int(from), 5));
      scene.sendEvent(&on, &ev);
    };
    mouse(QEvent::GraphicsSceneMousePress, from);
    mouse(QEvent::GraphicsSceneMouseMove, from + 50.);
    mouse(QEvent::GraphicsSceneMouseMove, px(12000) + by);
    mouse(QEvent::GraphicsSceneMouseRelease, px(12000) + by);
    controlKey(false);
    process_events();
    const auto date = box.sceneMarkers()[0].date;
    CHECK(std::abs(date.toPixels(zoom) - px(12000)) <= 2.);

    // It is not on the row, the square of its scene is
    const auto square = row().squareRect(0);
    CHECK(!square.isEmpty());
    CHECK(row().hit(square.center()).part == Scenario::SceneRow::Part::Square);

    if(!infinite)
    {
      // Right before the end, at any zoom
      const auto last = box.duration.defaultDuration() - TimeVal::fromMsecs(0.1);
      disp.submit(new MoveSceneMarker{box, date, last});
      process_events();
      for(double z : {0.7, 1., 1.3, 2.1})
      {
        pres->setZoomRatio(zoom * z);
        CHECK(row().bandRect(0).width() > 6.);
      }
    }
  });
}

namespace
{
//! Two boxes, the second one with scenes, and what the mouse does in the scene
struct Magnets
{
  static TimeVal ms(double v) { return TimeVal::fromMsecs(v); }

  score::Document& doc;
  Scenario::ProcessModel& scenar{score::test::base_scenario(doc)};
  Scenario::ScenarioDocumentPresenter& pres{
      *score::IDocument::get<Scenario::ScenarioDocumentPresenter>(doc)};
  QGraphicsScene& scene{pres.view().scene()};
  CommandDispatcher<> disp{doc.context().commandStack};
  Scenario::IntervalModel* box{};
  Scenario::IntervalModel* scenes{};
  Scenario::IntervalModel* after{};

  explicit Magnets(score::Document& d)
      : doc{d}
  {
    Macro macro{new AddProcessInNewBoxMacro, doc.context()};
    box = &macro.createBox(scenar, ms(1000), ms(3000), 0.1);
    scenes = &macro.createBox(scenar, ms(2000), ms(9000), 0.5);
    after = &macro.createIntervalAfter(scenar, scenes->endState(), {ms(10000), 0.5});
    macro.commit();
    for(auto itv : {scenes, after})
      disp.submit(new AddScene{*itv, QStringLiteral("Verse")});
    for(double at : {0., 2013., 5017.})
      disp.submit(new AddSceneMarker{*scenes, ms(at), scenes->scenes()->scenes[0].id});
    disp.submit(new AddSceneMarker{*after, ms(500), after->scenes()->scenes[0].id});
    pres.setZoomRatio(ms(10).impl);
    process_events();
  }

  double pixels(double at) const { return ms(at).toPixels(pres.zoomRatio()); }

  template <typename T>
  T* item(auto&& is) const
  {
    for(auto i : scene.items())
      if(auto v = dynamic_cast<T*>(i); v && is(*v))
        return v;
    return nullptr;
  }
  QPointF state(const Id<Scenario::StateModel>& id) const
  {
    const auto v = item<Scenario::StateView>(
        [&](auto& v) { return v.presenter().model().id() == id
                              && v.presenter().model().parent() == &scenar; });
    REQUIRE(v);
    return v->scenePos();
  }

  //! The dashed lines of the magnetism
  int lines() const
  {
    int res = 0;
    for(auto i : scene.items())
      if(auto l = dynamic_cast<QGraphicsLineItem*>(i))
        res += l->isVisible() && l->pen().style() == Qt::DashLine;
    return res;
  }

  void mouse(QEvent::Type type, QPointF pos, QPointF down)
  {
    QGraphicsSceneMouseEvent ev{type};
    ev.setScenePos(pos);
    ev.setLastScenePos(pos);
    ev.setButtonDownScenePos(Qt::LeftButton, down);
    ev.setScreenPos(pos.toPoint());
    ev.setButtonDownScreenPos(Qt::LeftButton, down.toPoint());
    ev.setButton(type == QEvent::GraphicsSceneMouseMove ? Qt::NoButton : Qt::LeftButton);
    ev.setButtons(type == QEvent::GraphicsSceneMouseRelease ? Qt::NoButton : Qt::LeftButton);
    QCoreApplication::sendEvent(&scene, &ev);
    process_events();
  }
  //! `held`: run with the button down
  void drag(QPointF from, double by, auto&& held)
  {
    const QPointF to = from + QPointF{by, 0.};
    mouse(QEvent::GraphicsSceneMousePress, from, from);
    // Far enough to be a drag, whatever it comes back to
    mouse(QEvent::GraphicsSceneMouseMove, from + QPointF{by + 40., 0.}, from);
    mouse(QEvent::GraphicsSceneMouseMove, to, from);
    held();
    mouse(QEvent::GraphicsSceneMouseRelease, to, from);
  }
  void drag(QPointF from, double by)
  {
    drag(from, by, [] {});
  }
};
}

TEST_CASE("the scenes of a box attract the states around it", "[integration][scenes][markers][magnetism][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto& settings = app.settings<Scenario::Settings::Model>();
    const bool grid = settings.getMagneticMeasures();
    settings.setMagneticMeasures(false);
    auto doc = score::test::new_document(app);
    Magnets m{*doc};
    auto& stack = doc->commandStack();
    const auto ms = Magnets::ms;
    const auto end
        = [&] { return Scenario::endEvent(*m.box, m.scenar).date(); };
    const auto start
        = [&] { return Scenario::startEvent(*m.scenes, m.scenar).date(); };

    // The end of a box, from both sides of a marker
    for(double beside : {-7., 6.})
    {
      CAPTURE(beside);
      const auto from = m.state(m.box->endState());
      m.drag(from, m.pixels(4013 - 3000) + beside);
      CHECK(end() == ms(4013));
      stack.undo();
      REQUIRE(end() == ms(3000));
    }
    // Too far for it
    m.drag(m.state(m.box->endState()), m.pixels(4013 - 3000) + 14.);
    CHECK(end() != ms(4013));
    stack.undo();

    // Without the magnetism
    auto& magnetism = const_cast<Process::MagnetismAdjuster&>(
        app.interfaces<Process::MagnetismAdjuster>());
    magnetism.setEnabled(false);
    m.drag(m.state(m.box->endState()), m.pixels(4013 - 3000) + 6.);
    CHECK(end() != ms(4013));
    magnetism.setEnabled(true);
    stack.undo();

    // The start of the box that has them, and what follows it: they go along
    const auto from = m.state(m.scenes->startState());
    for(double by : {4., 9., 30.})
    {
      CAPTURE(by);
      m.drag(from, by);
      CHECK(std::abs(start().toPixels(m.pres.zoomRatio()) - m.pixels(2000) - by) < 1.);
      stack.undo();
      REQUIRE(start() == ms(2000));
    }
    m.drag(m.state(m.scenes->endState()), m.pixels(500) + 5.);
    CHECK(std::abs(Scenario::endEvent(*m.scenes, m.scenar).date().toPixels(m.pres.zoomRatio())
                   - m.pixels(9500) - 5.) < 1.);
    stack.undo();
    settings.setMagneticMeasures(grid);
  });
}

TEST_CASE("a line says that a scene holds a point", "[integration][scenes][markers][magnetism][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto& settings = app.settings<Scenario::Settings::Model>();
    const bool grid = settings.getMagneticMeasures();
    settings.setMagneticMeasures(false);
    auto doc = score::test::new_document(app);
    Magnets m{*doc};
    const auto ms = Magnets::ms;
    Macro macro{new AddProcessInNewBoxMacro, doc->context()};
    auto curve = dynamic_cast<Automation::ProcessModel*>(macro.createProcessInNewSlot(
        *m.scenes, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {}));
    REQUIRE(curve);
    macro.commit();
    std::vector<Curve::SegmentData> segments(2);
    for(int i = 0; i < 2; i++)
    {
      segments[i].id = Id<Curve::SegmentModel>{i};
      segments[i].start = {i * 0.25, i * 0.5};
      segments[i].end = {i ? 1. : 0.25, i ? 1. : 0.5};
      segments[i].type = Metadata<ConcreteKey_k, Curve::PowerSegment>::get();
      segments[i].specificSegmentData = QVariant::fromValue(Curve::PowerSegmentData{1.});
    }
    segments[0].following = segments[1].id;
    segments[1].previous = segments[0].id;
    curve->curve().fromCurveData(segments);
    process_events();

    const auto middle = [&] {
      double res = -1.;
      for(auto pt : curve->curve().points())
        if(pt->pos().x() > 0.01 && pt->pos().x() < 0.99)
          res = pt->pos().x() * 7000.;
      return res;
    };
    REQUIRE(middle() == Catch::Approx(1750.));
    // In its box, then in the full view of it
    for(const bool full : {false, true})
    {
      CAPTURE(full);
      if(full)
      {
        m.pres.setDisplayedInterval(m.scenes);
        process_events();
        m.pres.setZoomRatio(ms(10).impl);
        process_events();
      }
      const auto point = m.item<Curve::PointView>([&](auto& v) {
        return v.model().parent() == &curve->curve() && v.model().pos().x() > 0.01
               && v.model().pos().x() < 0.99;
      });
      REQUIRE(point);
      CHECK(m.lines() == 0);
      m.drag(point->scenePos(), m.pixels(2013 - 1750) + 5., [&] {
        CHECK(m.lines() == 1);
      });
      CHECK(middle() == Catch::Approx(2013.).margin(0.5));
      CHECK(m.lines() == 0);
      doc->commandStack().undo();
      // Away from them all
      const auto again = m.item<Curve::PointView>([&](auto& v) {
        return v.model().parent() == &curve->curve() && v.model().pos().x() > 0.01
               && v.model().pos().x() < 0.99;
      });
      REQUIRE(again);
      m.drag(again->scenePos(), m.pixels(100), [&] { CHECK(m.lines() == 0); });
      doc->commandStack().undo();
    }

    // A bar just before it, closer to the mouse: they look the same, and the scene is
    // the one that is taken
    const bool bars = settings.getMeasureBars();
    settings.setMagneticMeasures(true);
    settings.setMeasureBars(true);
    process_events();
    const auto beside = m.item<Curve::PointView>([&](auto& v) {
      return v.model().parent() == &curve->curve() && v.model().pos().x() > 0.01
             && v.model().pos().x() < 0.99;
    });
    REQUIRE(beside);
    m.drag(beside->scenePos(), m.pixels(2013 - 1750) - 4., [&] { CHECK(m.lines() == 1); });
    CHECK(middle() == Catch::Approx(2013.).margin(0.5));
    doc->commandStack().undo();
    // From further than a scene attracts, but not the grid
    for(double by : {-13., -11., 11., 13.})
    {
      CAPTURE(by);
      const auto point = m.item<Curve::PointView>([&](auto& v) {
        return v.model().parent() == &curve->curve() && v.model().pos().x() > 0.01
               && v.model().pos().x() < 0.99;
      });
      REQUIRE(point);
      int lines = -1;
      m.drag(point->scenePos(), m.pixels(2013 - 1750) + by, [&] { lines = m.lines(); });
      const bool onScene = std::abs(middle() - 2013.) < 0.5;
      // The last one is nearer to the next line of the grid
      CHECK(onScene == (by < 13.));
      CHECK(lines == (onScene ? 1 : 0));
      doc->commandStack().undo();
    }
    settings.setMeasureBars(bars);
    settings.setMagneticMeasures(grid);
  });
}

TEST_CASE("the markers of a box go to what is around it", "[integration][scenes][markers][magnetism][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& scenar = score::test::base_scenario(*doc);
    Macro macro{new AddProcessInNewBoxMacro, doc->context()};
    const auto ms = [](double v) { return TimeVal::fromMsecs(v); };
    auto& box = macro.createBox(scenar, ms(1013), ms(9000), 0.1);
    auto& first = macro.createBox(scenar, ms(2000), ms(3017), 0.4);
    auto& second = macro.createIntervalAfter(scenar, first.endState(), {ms(8000), 0.4});
    auto automation = dynamic_cast<Automation::ProcessModel*>(macro.createProcessInNewSlot(
        second, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {}));
    REQUIRE(automation);
    macro.commit();
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new AddScene{box, QStringLiteral("Verse")});
    disp.submit(new AddSceneMarker{box, ms(4500), box.scenes()->scenes[0].id});
    disp.submit(new AddScene{second, QStringLiteral("In")});
    disp.submit(new AddSceneMarker{second, ms(3111), second.scenes()->scenes[0].id});
    {
      std::vector<Curve::SegmentData> segments(2);
      for(int i = 0; i < 2; i++)
      {
        segments[i].id = Id<Curve::SegmentModel>{i};
        segments[i].start = {i * 0.25, i * 0.5};
        segments[i].end = {i ? 1. : 0.25, i ? 1. : 0.5};
        segments[i].type = Metadata<ConcreteKey_k, Curve::PowerSegment>::get();
        segments[i].specificSegmentData = QVariant::fromValue(Curve::PowerSegmentData{1.});
      }
      segments[0].following = segments[1].id;
      segments[1].previous = segments[0].id;
      automation->curve().fromCurveData(segments);
    }
    auto pres = score::IDocument::get<Scenario::ScenarioDocumentPresenter>(*doc);
    auto& settings = app.settings<Scenario::Settings::Model>();
    const bool grid = settings.getMagneticMeasures();
    settings.setMagneticMeasures(false);
    pres->setZoomRatio(ms(20).impl);
    process_events();

    const auto row = [&]() -> Scenario::SceneRow& {
      for(auto item : pres->view().scene().items())
        if(auto v = dynamic_cast<Scenario::TemporalIntervalView*>(item);
           v && &v->presenter().model() == &box && v->presenter().sceneRow())
          return *v->presenter().sceneRow();
      FAIL("no row");
      std::abort();
    };
    const auto pixels = [&](const TimeVal& t) { return t.toPixels(pres->zoomRatio()); };
    //! Where the marker goes when it is dragged there, in the scenario
    const auto place = [&](double at) {
      const double from = pixels(box.sceneMarkers()[0].date) + 14.;
      const double to = pixels(ms(at) - box.date()) + 14.;
      const auto mouse = [&](QEvent::Type t, double x) {
        auto& on = row();
        QGraphicsSceneMouseEvent ev{t};
        ev.setButton(Qt::LeftButton);
        ev.setButtons(
            t == QEvent::GraphicsSceneMouseRelease ? Qt::NoButton : Qt::LeftButton);
        ev.setPos({x, 5.});
        ev.setScenePos(on.mapToScene(ev.pos()));
        ev.setButtonDownPos(Qt::LeftButton, {from, 5.});
        ev.setButtonDownScenePos(Qt::LeftButton, on.mapToScene({from, 5.}));
        on.scene()->sendEvent(&on, &ev);
      };
      mouse(QEvent::GraphicsSceneMousePress, from);
      mouse(QEvent::GraphicsSceneMouseMove, from + (to > from ? 20. : -20.));
      mouse(QEvent::GraphicsSceneMouseMove, to);
      mouse(QEvent::GraphicsSceneMouseRelease, to);
      process_events();
      return box.sceneMarkers()[0].date + box.date();
    };
    // The states
    CHECK(place(2060) == ms(2000));
    CHECK(place(2960) == ms(3017));
    CHECK(place(8040) == ms(8000));
    // The scenes of another box
    CHECK(place(3017 + 3111 + 60) == ms(3017) + ms(3111));
    // A point of its automation
    const auto point = ms(3017) + TimeVal(int64_t(automation->duration().impl * 0.25));
    CHECK(std::abs((place(point.msec() - 60) - point).msec()) < 0.01);
    // Far from all
    CHECK(std::abs(pixels(place(5000) - ms(5000))) <= 1.);
    settings.setMagneticMeasures(grid);
  });
}

TEST_CASE("the marker of a box is removed with Delete, not the box", "[integration][scenes][markers][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& scenar = score::test::base_scenario(*doc);
    Macro macro{new AddProcessInNewBoxMacro, doc->context()};
    auto& box = macro.createBox(
        scenar, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(9000), 0.1);
    macro.createProcessInNewSlot(
        box, UuidKey<Process::ProcessModel>::fromString(smooth_uuid), {}, {});
    macro.commit();
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new AddScene{box, QStringLiteral("Verse")});
    disp.submit(new AddSceneMarker{
        box, TimeVal::fromMsecs(4000), box.scenes()->scenes[0].id});
    process_events();

    auto pres = score::IDocument::get<Scenario::ScenarioDocumentPresenter>(*doc);
    auto& scene = pres->view().scene();
    auto& window = *pres->view().view().window();
    window.resize(1280, 800);
    if(!score::test::showAndActivate(window))
      SKIP("the window cannot be activated here");
    ZoomRatio ratio{};
    const auto row = [&]() -> Scenario::SceneRow& {
      for(auto item : scene.items())
        if(auto v = dynamic_cast<Scenario::TemporalIntervalView*>(item);
           v && &v->presenter().model() == &box && v->presenter().sceneRow())
        {
          ratio = v->presenter().zoomRatio();
          return *v->presenter().sceneRow();
        }
      FAIL("no row");
      std::abort();
    };
    const auto mouse = [&](QEvent::Type t, double x, double down) {
      auto& on = row();
      QGraphicsSceneMouseEvent ev{t};
      ev.setButton(Qt::LeftButton);
      ev.setButtons(
          t == QEvent::GraphicsSceneMouseRelease ? Qt::NoButton : Qt::LeftButton);
      ev.setPos({x, 5.});
      ev.setScenePos(on.mapToScene(ev.pos()));
      ev.setButtonDownPos(Qt::LeftButton, {down, 5.});
      ev.setButtonDownScenePos(Qt::LeftButton, on.mapToScene({down, 5.}));
      scene.sendEvent(&on, &ev);
    };
    const auto name = [&] { return row().launchRect(0).right() + 3.; };
    const auto click = [&] {
      mouse(QEvent::GraphicsSceneMousePress, name(), name());
      mouse(QEvent::GraphicsSceneMouseRelease, name(), name());
      process_events();
    };
    // From the window system: the shortcuts of the application have their turn
    const auto del = [&] {
      QWindowSystemInterface::handleKeyEvent(
          window.windowHandle(), QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
      QWindowSystemInterface::handleKeyEvent(
          window.windowHandle(), QEvent::KeyRelease, Qt::Key_Delete, Qt::NoModifier);
      QWindowSystemInterface::flushWindowSystemEvents();
      process_events();
    };
    auto& stack = doc->commandStack();
    const int steps = stack.currentIndex();
    const auto before = *box.scenes();
    const auto id = box.id();
    pres->view().view().setFocus();

    click();
    CHECK(doc->context().selectionStack.currentSelection().contains(
        box.sceneModel(before.markers[0].scene)));
    del();
    REQUIRE(scenar.intervals.find(id) != scenar.intervals.end());
    CHECK(box.sceneMarkers().empty());
    CHECK(box.scenes()->scenes.size() == 1);
    CHECK(stack.currentIndex() == steps + 1);
    stack.undo();
    process_events();
    CHECK(*box.scenes() == before);

    // As far as it was dragged
    mouse(QEvent::GraphicsSceneMousePress, name(), name());
    const double from = name();
    const double to = from + TimeVal::fromMsecs(2000).toPixels(ratio);
    mouse(QEvent::GraphicsSceneMouseMove, to, from);
    mouse(QEvent::GraphicsSceneMouseRelease, to, from);
    process_events();
    REQUIRE(stack.currentIndex() == steps + 1);
    CHECK(box.sceneMarkers()[0].date > before.markers[0].date);
    del();
    REQUIRE(scenar.intervals.find(id) != scenar.intervals.end());
    CHECK(box.sceneMarkers().empty());
    stack.undo();
    stack.undo();
    CHECK(*box.scenes() == before);
  });
}

TEST_CASE("the first scene of an interval fills it", "[integration][scenes][markers][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    auto& stack = doc->commandStack();
    const int steps = stack.currentIndex();
    const auto add = [&](const QString& name) {
      Scenario::askNewScene(itv, {});
      for(auto w : QApplication::topLevelWidgets())
        if(auto d = qobject_cast<QInputDialog*>(w); d && d->isVisible())
        {
          d->setTextValue(name);
          d->accept();
        }
      process_events();
    };
    add("Verse");
    REQUIRE(itv.sceneMarkers().size() == 1);
    CHECK(itv.sceneMarkers()[0].date == TimeVal::zero());
    CHECK(stack.currentIndex() == steps + 1);
    auto& row = *dynamic_cast<Scenario::FullViewIntervalPresenter&>(
                     *score::IDocument::get<Scenario::ScenarioDocumentPresenter>(*doc)
                          ->displayedIntervalPresenter())
                     .sceneRow();
    CHECK(row.bandRect(0).left() == 0.);
    const double end = itv.duration.defaultDuration().toPixels(
        score::IDocument::get<Scenario::ScenarioDocumentPresenter>(*doc)->zoomRatio());
    CHECK(row.bandRect(0).right() <= end);
    CHECK(
        row.bandRect(0).right() + 4. >= std::min(end, row.squareRect(0).left()));
    add("Chorus");
    CHECK(itv.sceneMarkers().size() == 1);
    CHECK(names(itv).size() == 2);
    stack.undo();
    stack.undo();
    CHECK(!itv.scenes());
    stack.redo();
    CHECK(itv.sceneMarkers().size() == 1);
  });
}

TEST_CASE("a scene dropped on the ruler is a marker", "[integration][scenes][markers][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    const auto drop = [&](QGraphicsItem& on, double x, const State::MessageList& what) {
      QMimeData mime;
      Mime<State::MessageList>::Serializer{mime}.serialize(what);
      m.pres.on_dropInEmptyFullView(
          m.pres.view().view().mapFromScene(on.mapToScene({x, 10.})), &mime);
      process_events();
    };
    drop(m.ruler(), 200., Scenario::launchMessages(m.itv, m.chorus));
    REQUIRE(m.itv.sceneMarkers().size() == 1);
    CHECK(m.itv.sceneMarkers()[0].scene == m.chorus);
    drop(m.row(), 400., Scenario::launchMessages(m.itv, m.verse));
    REQUIRE(m.itv.sceneMarkers().size() == 2);
    CHECK(m.itv.sceneMarkers()[1].scene == m.verse);
    // Not a scene of this interval
    drop(m.row(), 600., {{State::parseAddressAccessor("dev:/pad").value(), 1.f}});
    CHECK(m.itv.sceneMarkers().size() == 2);
  });
}

TEST_CASE("the next marker in the help of the header", "[integration][scenes][markers][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    Markers m{*doc};
    CHECK(!Scenario::sceneStatusHelp(m.itv).contains("marker"));
    const auto whole = m.itv.duration.isMaxInfinite()
                           ? m.itv.duration.defaultDuration()
                           : m.itv.duration.maxDuration();
    Process::SceneStatus status;
    status.running = true;
    m.itv.setSceneStatus(status);
    // 120 bpm, 4/4: two seconds a bar
    m.disp.submit(new AddSceneMarker{m.itv, TimeVal::fromMsecs(2000), m.verse});
    m.disp.submit(new AddSceneMarker{m.itv, TimeVal::fromMsecs(8500), m.chorus});
    CHECK(Scenario::sceneStatusHelp(m.itv).contains("Next marker: 0 - Verse at 2.1"));
    m.itv.duration.setPlayPercentage(TimeVal::fromMsecs(3000) / whole);
    CHECK(Scenario::sceneStatusHelp(m.itv).contains("Next marker: 1 - A & B at 5.2"));
    m.itv.duration.setPlayPercentage(TimeVal::fromMsecs(9000) / whole);
    CHECK(!Scenario::sceneStatusHelp(m.itv).contains("Next marker"));
  });
}

TEST_CASE("a scene and its values are duplicated", "[integration][scenes][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    CommandDispatcher<> disp{doc->context().commandStack};
    auto proc = score::test::add_process(*doc, smooth_uuid, {});
    REQUIRE(proc);
    auto& inlet = score::test::control_named(*proc, "Amount");
    disp.submit(new AddScene{itv, QStringLiteral("Verse")});
    disp.submit(new AddScene{itv, QStringLiteral("Chorus")});
    const auto verse = itv.scenes()->scenes[0].id;
    disp.submit(new SetSceneMessages{
        itv, verse,
        State::MessageList{{*State::parseAddressAccessor(QStringLiteral("a:/b")), 1.f}}});
    auto follow = Process::makeFollow(
        inlet, score::IDocument::unsafe_path(itv), *itv.scenes());
    follow.values.insert_or_assign(verse, ossia::value{0.25f});
    disp.submit(new Process::SetSceneFollow{inlet, follow});

    disp.submit(new SetSceneTrigger{
        itv, verse, *State::parseExpression(QStringLiteral("{ %a:/c% > 0.5 }"))});
    disp.submit(new SetSceneColor{itv, verse, score::ColorRef{&score::Skin::Pulse1}});

    disp.submit(new DuplicateScene{itv, verse});
    REQUIRE(names(itv) == QStringList{"Verse", "Verse.1", "Chorus"});
    const auto& copy = itv.scenes()->scenes[1];
    REQUIRE(State::identical(copy.trigger, itv.scenes()->scenes[0].trigger));
    REQUIRE(copy.trigger.hasChildren());
    REQUIRE(copy.color == score::ColorRef{&score::Skin::Pulse1});
    REQUIRE(copy.messages == itv.scenes()->scenes[0].messages);
    REQUIRE(inlet.sceneFollow()->values.at(copy.id) == ossia::value{0.25f});
    doc->commandStack().undo();
    REQUIRE(names(itv) == QStringList{"Verse", "Chorus"});
    REQUIRE(*inlet.sceneFollow() == follow);
  });
}

TEST_CASE("a comment is kept with the mouse elsewhere", "[integration][scenes][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    auto& stack = doc->commandStack();
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new AddScene{itv, QStringLiteral("Verse")});
    const auto verse = [&]() -> auto& { return itv.scenes()->scenes[0]; };

    auto window = std::make_unique<QWidget>();
    auto lay = new QVBoxLayout{window.get()};
    auto panel = new QWidget{window.get()};
    auto inside = new QVBoxLayout{panel};
    auto scenes = new Scenario::ScenesWidget{itv, doc->context(), panel};
    auto metadata = new Scenario::MetadataWidget{
        itv.metadata(), doc->context().commandStack, &itv, panel};
    metadata->setupConnections(itv);
    auto other = new QLineEdit{window.get()};
    inside->addWidget(scenes);
    inside->addWidget(metadata);
    lay->addWidget(panel);
    lay->addWidget(other);
    if(!score::test::showAndActivate(*window))
      SKIP("the window cannot be activated here");

    const auto ofScene = scenes->findChild<QTextEdit*>("SceneComment");
    REQUIRE(ofScene);
    const auto ofInterval = metadata->findChild<QTextEdit*>("ObjectComment");
    REQUIRE(ofInterval);
    const std::pair<QTextEdit*, std::function<QString()>> boxes[]{
        {ofScene, [&] { return verse().comment; }},
        {ofInterval, [&] { return itv.metadata().getComment(); }}};

    const auto index = stack.currentIndex();
    for(const auto& [box, comment] : boxes)
    {
      box->setFocus();
      REQUIRE(box->hasFocus());
      score::test::keyClicks(*box, "slow");
      CHECK(comment().isEmpty());

      // Something else changes meanwhile
      disp.submit(new SetSceneColor{
          itv, verse().id, score::ColorRef{&score::Skin::Pulse1}});
      disp.submit(new Scenario::Command::ChangeElementLabel<Scenario::IntervalModel>{
          itv, QStringLiteral("l")});
      CHECK(box->toPlainText() == "slow");
      CHECK(box->textCursor().position() == 4);

      other->setFocus();
      CHECK(comment() == "slow");
      CHECK(stack.currentIndex() == index + 3);
      while(stack.currentIndex() > index)
        stack.undo();
      CHECK(box->toPlainText().isEmpty());

      // As when another object is selected
      box->setFocus();
      score::test::keyClicks(*box, "fast");
      panel->hide();
      CHECK(comment() == "fast");
      CHECK(stack.currentIndex() == index + 1);
      stack.undo();
      panel->show();
    }
  });
}

TEST_CASE("a scene has a comment, and its trigger is turned off in its menu", "[integration][scenes][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    auto& stack = doc->commandStack();
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new AddScene{itv, QStringLiteral("Verse")});
    disp.submit(new AddScene{itv, QStringLiteral("Chorus")});
    Scenario::ScenesWidget w{itv, doc->context(), nullptr};
    w.resize(218, 500);
    w.show();
    CHECK(w.minimumSizeHint().width() <= 218);
    const auto scene = [&](int i) -> auto& { return itv.scenes()->scenes[i]; };
    auto list = static_cast<Scenario::SceneList*>(w.findChild<QListWidget*>("SceneList"));
    auto comment = w.findChild<QTextEdit*>("SceneComment");
    REQUIRE(comment);
    CHECK(comment->placeholderText() == "Comments");
    const auto leave = [&] {
      QEvent e{QEvent::Leave};
      QApplication::sendEvent(comment, &e);
      process_events();
    };

    list->setCurrentRow(0);
    const int index = stack.currentIndex();
    comment->setPlainText("slowly");
    leave();
    CHECK(scene(0).comment == "slowly");
    CHECK(stack.currentIndex() == index + 1);
    leave();
    CHECK(stack.currentIndex() == index + 1);
    stack.undo();
    CHECK(comment->toPlainText().isEmpty());
    stack.redo();
    CHECK(comment->toPlainText() == "slowly");

    // It is of the scene that was selected
    comment->setPlainText("slower");
    list->setCurrentRow(1);
    CHECK(scene(0).comment == "slower");
    CHECK(scene(1).comment.isEmpty());
    CHECK(comment->toPlainText().isEmpty());

    const auto entry = [&](const QString& name) {
      const auto pos
          = list->partRect(0, Scenario::SceneList::Part::Name).center();
      QContextMenuEvent e{
          QContextMenuEvent::Mouse, pos, list->viewport()->mapToGlobal(pos)};
      QApplication::sendEvent(list->viewport(), &e);
      auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
      REQUIRE(menu);
      bool found = false;
      for(auto act : menu->actions())
        if(act->text() == name)
        {
          found = true;
          act->trigger();
          break;
        }
      menu->close();
      process_events();
      return found;
    };
    CHECK_FALSE(entry("Disable trigger"));
    CHECK_FALSE(entry("Enable trigger"));
    disp.submit(new SetSceneTrigger{
        itv, scene(0).id, *State::parseExpression(QStringLiteral("{ %a:/c% > 0.5 }"))});
    CHECK(entry("Disable trigger"));
    CHECK_FALSE(scene(0).triggerActive);
    CHECK(scene(0).trigger.hasChildren());
    CHECK(entry("Enable trigger"));
    CHECK(scene(0).triggerActive);

    // What it sends is sent as a state is, with nothing to undo
    score::test::OscExplorer osc{doc->context()};
    disp.submit(new SetSceneMessages{
        itv, scene(0).id, {{State::parseAddressAccessor("dev:/count").value(), 4}}});
    const int sent = stack.currentIndex();
    CHECK(entry("Play (Messages)"));
    CHECK(osc.parameter("/count").value() == ossia::value{4});
    CHECK(stack.currentIndex() == sent);
    CHECK_FALSE(itv.sceneStatus().running);
  });
}

TEST_CASE("the state of a scene is edited as a table", "[integration][scenes][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new AddScene{itv, QStringLiteral("Verse")});
    process_events();
    const auto id = itv.scenes()->scenes[0].id;
    const auto launch = State::parseAddressAccessor(
        LocalTree::scriptableAddress(itv).toString() + "/scene/launch");
    const auto foo = State::parseAddressAccessor(QStringLiteral("dev:/foo"));
    REQUIRE(launch);
    REQUIRE(foo);
    disp.submit(new SetSceneMessages{
        itv, id, State::MessageList{{*foo, 1.f}, {*launch, std::string{"Verse"}}}});

    Scenario::SceneMessagesModel m{itv, doc->context(), nullptr};
    m.setScene(id);
    REQUIRE(m.rowCount() == 2);
    REQUIRE(m.setData(m.index(0, 1), QVariant::fromValue(ossia::value{2.f}), Qt::EditRole));
    REQUIRE(itv.scenes()->scenes[0].messages[0].value == ossia::value{2.f});
    // It is refused by the execution, and marked here
    REQUIRE(m.data(m.index(0, 0), Qt::ToolTipRole).toString().startsWith("dev:/foo\n"));
    REQUIRE(m.data(m.index(1, 0), Qt::ToolTipRole).toString().startsWith("Not sent"));
    m.refresh();
    m.remove({1});
    REQUIRE(itv.scenes()->scenes[0].messages.size() == 1);

    // A process: all its controls, published in the same undo step
    auto proc = score::test::add_process(*doc, smooth_uuid, {});
    const int before = doc->commandStack().currentIndex();
    snapshotProcessesInScene(itv, id, {proc}, doc->context());
    REQUIRE(doc->commandStack().currentIndex() == before + 1);
    REQUIRE(proc->scriptable());
    REQUIRE(itv.scenes()->scenes[0].messages.size() > 3);
    doc->commandStack().undo();
    REQUIRE(!proc->scriptable());
    REQUIRE(itv.scenes()->scenes[0].messages.size() == 1);
  });
}

TEST_CASE(
    "all that the table of a scene speaks of can be dropped there",
    "[integration][scenes][gui][drop]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    auto& stack = doc->commandStack();
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new AddScene{itv, QStringLiteral("Verse")});
    const auto id = itv.scenes()->scenes[0].id;
    auto proc = score::test::add_process(*doc, smooth_uuid, {});
    REQUIRE(proc);
    QTemporaryDir dir;
    Scenario::SceneMessagesModel m{itv, doc->context(), nullptr};
    m.setScene(id);

    const auto sent = [&] { return itv.scenes()->scenes[0].messages.size(); };
    const auto drop = [&](const QMimeData& mime) {
      REQUIRE(sent() == 0);
      const auto processes = itv.processes.size();
      const int before = stack.currentIndex();
      REQUIRE(ossia::any_of(
          m.mimeTypes(), [&](const QString& type) { return mime.hasFormat(type); }));
      REQUIRE(m.canDropMimeData(&mime, Qt::CopyAction, -1, -1, {}));
      REQUIRE(m.dropMimeData(&mime, Qt::CopyAction, -1, -1, {}));
      process_events();
      CHECK(stack.currentIndex() == before + 1);
      const auto res = std::pair{int(sent()), int(itv.processes.size() - processes)};
      stack.undo();
      process_events();
      CHECK(sent() == 0);
      CHECK(itv.processes.size() == processes);
      return res;
    };

    // Of the score
    const auto [controls, none] = drop(*score::test::process_drag(*proc));
    CHECK(controls > 2);
    CHECK(none == 0);
    CHECK(drop(*score::test::process_drag(*proc, true)) == std::pair{controls, 0});

    // Of the library
    {
      QMimeData mime;
      Mime<Process::ProcessData>::Serializer{mime}.serialize(
          {UuidKey<Process::ProcessModel>::fromString(smooth_uuid), "Smooth", {}});
      CHECK(drop(mime) == std::pair{controls, 1});
    }
    const auto preset = proc->savePreset().toMimeData();
    {
      QMimeData mime;
      mime.setData(score::mime::processpreset(), preset);
      CHECK(drop(mime) == std::pair{controls, 1});
    }
    const auto file = [&](const char* name, const QByteArray& data) {
      const auto path = dir.filePath(name);
      QFile f{path};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write(data);
      auto mime = std::make_unique<QMimeData>();
      mime->setUrls({QUrl::fromLocalFile(path)});
      return mime;
    };
    CHECK(drop(*file("Smooth.scp", preset)) == std::pair{controls, 1});
    CHECK(
        drop(*file(
            "Smooth.layer",
            [&] {
      auto other = score::test::new_document(app);
      auto copied = score::test::add_process(*other, smooth_uuid, {});
      return score::test::process_drag(*copied)->data(score::mime::layerdata());
    }()))
        == std::pair{controls, 1});
    {
      QMimeData state;
      Mime<State::MessageList>::Serializer{state}.serialize(
          {{State::parseAddressAccessor("dev:/pad").value(), 1.f},
           {State::parseAddressAccessor("dev:/foo").value(), 2.f}});
      CHECK(drop(state) == std::pair{2, 0});
      CHECK(
          drop(*file("State.cues", state.data(score::mime::messagelist())))
          == std::pair{2, 0});
    }

    // Nothing that a scene could send
    const int before = stack.currentIndex();
    const auto text = file("Notes.nothing", "hello");
    CHECK_FALSE(m.canDropMimeData(text.get(), Qt::CopyAction, -1, -1, {}));
    CHECK_FALSE(m.dropMimeData(text.get(), Qt::CopyAction, -1, -1, {}));
    CHECK(stack.currentIndex() == before);
  });
}

TEST_CASE("the menu of an inlet and its table of scenes", "[integration][scenes][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    CommandDispatcher<> disp{doc->context().commandStack};
    auto proc = score::test::add_process(*doc, smooth_uuid, {});
    REQUIRE(proc);
    auto& inlet = score::test::control_named(*proc, "Amount");

    auto pres = score::IDocument::get<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(pres);
    auto actions = [&] {
      QMenu menu;
      Scenario::SceneFollowMenu{}.setupMenu(menu, inlet, pres->context());
      return menu.actions().size();
    };
    REQUIRE(actions() == 0);
    disp.submit(new AddScene{itv, QStringLiteral("Verse")});
    disp.submit(new AddScene{itv, QStringLiteral("Chorus")});
    REQUIRE(actions() == 1);

    auto dialog
        = new Scenario::SceneFollowDialog{inlet, itv, doc->context(), nullptr};
    auto model = dialog->findChild<QTableView*>("SceneFollow")->model();
    REQUIRE(model->rowCount() == 3);
    REQUIRE(model->data(model->index(1, 0)).toString() == "1 - Chorus");
    REQUIRE(model->setData(
        model->index(1, 1), QVariant::fromValue(ossia::value{0.75f}), Qt::EditRole));
    REQUIRE(!model->setData(
        model->index(0, 0), QVariant::fromValue(ossia::value{0.75f}), Qt::EditRole));
    const int before = doc->commandStack().currentIndex();
    dialog->accept();
    REQUIRE(doc->commandStack().currentIndex() == before + 1);
    REQUIRE(inlet.sceneFollow());
    REQUIRE(
        inlet.sceneFollow()->values.at(itv.scenes()->scenes[1].id)
        == ossia::value{0.75f});
    REQUIRE(actions() == 2);
    process_events();

    // The inspector says it, as long as it is so
    QWidget w;
    auto lay = new Inspector::Layout{&w};
    Process::PortWidgetSetup::setupInInspector(inlet, doc->context(), *lay, &w);
    auto from = w.findChild<QComboBox*>("From");
    REQUIRE(from);
    REQUIRE(from->currentText() == "Scenes");
    REQUIRE(w.findChild<QLabel*>("SourceScenes")->text().contains("2 values"));
    disp.submit(new Process::SetSceneFollow{inlet, std::nullopt});
    process_events();
    REQUIRE(from->currentText() == "Set by hand");
    REQUIRE(!w.findChild<QLabel*>("SourceScenes"));
    doc->commandStack().undo();
    process_events();
    REQUIRE(from->currentText() == "Scenes");
  });
}

TEST_CASE("text and lists in the table of scenes", "[integration][scenes][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    CommandDispatcher<> disp{doc->context().commandStack};
    auto proc = score::test::add_process(*doc, QStringLiteral("25c64b87-a44a-4fed-9f60-0a48906fd3ec"), {});
    REQUIRE(proc);
    disp.submit(new AddScene{itv, QStringLiteral("Verse")});
    disp.submit(new AddScene{itv, QStringLiteral("Chorus")});
    const auto verse = itv.scenes()->scenes[0].id;
    const auto edit = [&](const Process::Inlet& inlet, auto&& f) {
      auto dialog = new Scenario::SceneFollowDialog{inlet, itv, doc->context(), nullptr};
      auto table = dialog->findChild<QTableView*>("SceneFollow");
      REQUIRE(table);
      dialog->show();
      f(*dialog, *table);
      dialog->accept();
      process_events();
      REQUIRE(inlet.sceneFollow());
      return inlet.sceneFollow()->values.at(verse);
    };
    // What the user does: opens the cell, types, validates
    const auto type = [](QTableView& table, const char* text) {
      const auto cell = table.model()->index(0, 1);
      table.setCurrentIndex(cell);
      table.edit(cell);
      process_events();
      auto editor = table.indexWidget(cell);
      REQUIRE(editor);
      if(auto line = qobject_cast<QLineEdit*>(editor) ? qobject_cast<QLineEdit*>(editor)
                                                      : editor->findChild<QLineEdit*>())
      {
        line->setText(QString::fromUtf8(text));
        line->textEdited(line->text());
        line->editingFinished();
      }
      else
      {
        auto area = editor->findChild<QPlainTextEdit*>();
        REQUIRE(area);
        area->setPlainText(QString::fromUtf8(text));
      }
      auto delegate = table.itemDelegateForIndex(cell);
      delegate->setModelData(editor, table.model(), cell);
      table.closePersistentEditor(cell);
    };

    auto& text = score::test::control_named(*proc, "Expression");
    CHECK(
        edit(text, [&](auto& dialog, auto& table) {
      CHECK(!dialog.template findChild<State::TypeComboBox*>("SceneFollowType"));
      type(table, "x * 2");
    }) == ossia::value{std::string{"x * 2"}});

    // This one does not say what it takes
    auto& any = *proc->inlets().front();
    using vals = std::vector<ossia::value>;
    CHECK(
        edit(any, [&](auto& dialog, auto& table) {
      auto types = dialog.template findChild<State::TypeComboBox*>("SceneFollowType");
      REQUIRE(types);
      types->set(ossia::val_type::STRING);
      type(table, "hello");
    }) == ossia::value{std::string{"hello"}});
    CHECK(
        edit(any, [&](auto& dialog, auto& table) {
      auto types = dialog.template findChild<State::TypeComboBox*>("SceneFollowType");
      REQUIRE(types->get() == ossia::val_type::STRING);
      types->set(ossia::val_type::LIST);
      type(table, "[1, \"two\", [3.5]]");
    }) == ossia::value{vals{1, std::string{"two"}, vals{3.5f}}});
  });
}

TEST_CASE("a state that launches a scene shows it", "[integration][scenes][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new AddScene{itv, QStringLiteral("Verse")});
    process_events();
    const auto launch = State::parseAddressAccessor(
        LocalTree::scriptableAddress(itv).toString() + "/scene/launch");
    REQUIRE(launch);
    auto& state = score::test::some_state(*doc);
    disp.submit(new AddMessagesToState{
        state, State::MessageList{{*launch, std::string{"Verse"}}}});
    process_events();

    auto pres = score::IDocument::get<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(pres);
    auto shown = [&] {
      QStringList res;
      for(auto item : pres->view().scene().items())
        if(auto v = qgraphicsitem_cast<Scenario::StateView*>(item))
          for(auto c : v->childItems())
            if(auto t = dynamic_cast<score::SimpleTextItem*>(c))
              res << t->text();
      return res;
    };
    REQUIRE(shown() == QStringList{"0 - Verse"});
    disp.submit(new RenameScene{
        itv, itv.scenes()->scenes[0].id, QStringLiteral("Couplet")});
    process_events();
    REQUIRE(shown() == QStringList{"0 - Couplet"});
    disp.submit(new RemoveScene{itv, itv.scenes()->scenes[0].id});
    process_events();
    REQUIRE(shown().isEmpty());
  });
}

TEST_CASE("what an address triggers when it is dropped", "[integration][scenes][trigger]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    score::test::OscExplorer osc{doc->context()};
    const auto text = [&](std::initializer_list<QStringList> paths) {
      const auto e = Scenario::draggedTrigger(*osc.drag(paths));
      return e ? *e : State::Expression{};
    };
    CHECK(text({{"pad"}}) == parsed("{ %dev:/pad% > 5 }"));
    CHECK(text({{"on"}}) == parsed("{ %dev:/on% == true }"));
    CHECK(text({{"count"}}) == parsed("{ %dev:/count% > 0 }"));
    CHECK(text({{"hit"}}) == parsed("{ %dev:/hit% impulse }"));
    CHECK(text({{"title"}}) == parsed("{ %dev:/title% impulse }"));
    CHECK(text({{"1", "on", "36"}}) == parsed("{ %dev:/1/on/36% impulse }"));
    CHECK(text({{"pad"}, {"on"}}) == parsed("{ %dev:/pad% > 5 }"));
    // A folder, a device
    CHECK_FALSE(text({{"1"}}).hasChildren());
    CHECK_FALSE(text({{}}).hasChildren());

    // The same message out of a state is not an address of the explorer
    QMimeData message;
    Mime<State::MessageList>::Serializer{message}.serialize(
        {{State::parseAddressAccessor("dev:/pad").value(), 1.f}});
    CHECK_FALSE(Scenario::draggedTrigger(message));
    CHECK(Scenario::canDropInSceneState(message));
  });
}

TEST_CASE("the trigger of a scene in the inspector", "[integration][scenes][gui][trigger]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    using Part = Scenario::SceneList::Part;
    using enum Scenario::TriggerLook;
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    auto& stack = doc->commandStack();
    score::test::OscExplorer osc{doc->context()};
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new AddScene{itv, QStringLiteral("Verse")});
    disp.submit(new AddScene{itv, QStringLiteral("Chorus")});
    const auto trigger
        = [&](int i) { return itv.scenes()->scenes.at(i).trigger; };

    Scenario::ScenesWidget w{itv, doc->context(), nullptr};
    w.resize(218, 500);
    w.show();
    CHECK(w.minimumSizeHint().width() <= 218);
    auto list = static_cast<Scenario::SceneList*>(w.findChild<QListWidget*>("SceneList"));
    auto editor = w.findChild<Scenario::TriggerExpressionWidget*>("SceneTrigger");
    auto edited = editor->findChild<Scenario::ExpressionEditorWidget*>();
    REQUIRE(list);
    REQUIRE(editor);
    REQUIRE(edited);
    CHECK(list->trigger(0) == None);

    const auto enter = [](QWidget& on, const QMimeData& mime, QPoint at) {
      QDragEnterEvent e{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
      QApplication::sendEvent(&on, &e);
      QDragMoveEvent m{at, Qt::CopyAction, &mime, Qt::LeftButton, {}};
      // As Qt does
      if(e.isAccepted())
        m.accept();
      QApplication::sendEvent(&on, &m);
      return m.isAccepted();
    };
    const auto drop = [&](QWidget& on, const QMimeData& mime, QPoint at) {
      CHECK(enter(on, mime, at));
      QDropEvent e{QPointF{at}, Qt::CopyAction, &mime, Qt::LeftButton, {}};
      QApplication::sendEvent(&on, &e);
      process_events();
    };
    const auto row = [&](int i) { return list->partRect(i, Part::Name).center(); };

    // As the platform brings it: the widgets under the mouse get it by themselves
    {
      const auto mime = osc.drag({{"pad"}});
      auto& win = *w.windowHandle();
      const auto over = [&](QWidget& on, QPoint pos) {
        const auto at = on.mapTo(&w, pos);
        bool res{};
        for(int i = 0; i < 2; i++)
          res = QWindowSystemInterface::handleDrag(
                    &win, mime.get(), at, Qt::CopyAction, Qt::LeftButton, {})
                    .isAccepted();
        return res;
      };
      const int index = stack.currentIndex();
      CHECK(over(*list->viewport(), row(1)));
      CHECK(list->dropRow() == 1);
      CHECK(over(*editor, {5, 5}));
      CHECK(list->dropRow() == -1);
      CHECK(over(*list->viewport(), row(1)));
      QWindowSystemInterface::handleDrop(
          &win, mime.get(), list->viewport()->mapTo(&w, row(1)), Qt::CopyAction, {}, {});
      process_events();
      CHECK(stack.currentIndex() == index + 1);
      CHECK(trigger(1) == parsed("{ %dev:/pad% > 5 }"));
      CHECK(list->dropRow() == -1);
      stack.undo();
    }

    // On a row, whichever is selected
    list->setCurrentRow(0);
    const int before = stack.currentIndex();
    const auto pad = osc.drag({{"pad"}});
    CHECK(enter(*list->viewport(), *pad, row(1)));
    CHECK(list->dropRow() == 1);
    QDragLeaveEvent leave;
    QApplication::sendEvent(list->viewport(), &leave);
    CHECK(list->dropRow() == -1);
    drop(*list->viewport(), *pad, row(1));
    CHECK(stack.currentIndex() == before + 1);
    CHECK(trigger(1) == parsed("{ %dev:/pad% > 5 }"));
    CHECK_FALSE(trigger(0).hasChildren());
    CHECK(itv.scenes()->scenes[1].messages.empty());
    CHECK(list->dropRow() == -1);
    CHECK(list->currentRow() == 1);
    CHECK(list->trigger(1) == Set);
    CHECK(list->trigger(0) == None);
    CHECK(edited->expression() == itv.scenes()->scenes[1].trigger);

    // Another one replaces it, and the status bar says so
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
    REQUIRE(app.mainWindow);
    app.mainWindow->installEventFilter(&tips);
    drop(*list->viewport(), *osc.drag({{"1", "on", "36"}}), row(1));
    score::test::wait_until([&] { return tips.last.contains("on/36"); }, 3000);
    CHECK(tips.last.startsWith("1 - Chorus is now launched by"));
    CHECK(tips.last.contains("on/36"));
    CHECK(tips.last.contains("It was by { "));
    CHECK(tips.last.contains("&gt; 5"));
    // One that was just enabled has no address
    Scenario::showTriggerSet(
        "Chorus", {}, State::defaultFalseExpression(), doc->context());
    score::test::wait_until([&] { return tips.last.contains("yet"); }, 3000);
    CHECK(tips.last == "Chorus is launched by nothing yet: choose an address");
    Scenario::showTriggerSet(
        "Chorus", State::defaultFalseExpression(), parsed("{ %dev:/pad% > 5 }"),
        doc->context());
    score::test::wait_until([&] { return tips.last.contains("now"); }, 3000);
    CHECK(!tips.last.contains("It was"));
    app.mainWindow->removeEventFilter(&tips);
    CHECK(trigger(1) == parsed("{ %dev:/1/on/36% impulse }"));
    stack.undo();
    CHECK(trigger(1) == parsed("{ %dev:/pad% > 5 }"));
    stack.undo();
    CHECK_FALSE(trigger(1).hasChildren());
    CHECK(list->trigger(1) == None);
    stack.redo();

    // A message is for what the scene sends, and so is an address in its table
    QMimeData message;
    Mime<State::MessageList>::Serializer{message}.serialize(
        {{State::parseAddressAccessor("dev:/count").value(), 4}});
    drop(*list->viewport(), message, row(1));
    CHECK(itv.scenes()->scenes[1].messages.size() == 1);
    CHECK(trigger(1) == parsed("{ %dev:/pad% > 5 }"));
    auto table = w.findChild<QAbstractItemView*>("SceneMessages");
    drop(*table->viewport(), *osc.drag({{"on"}}), {10, 10});
    CHECK(itv.scenes()->scenes[1].messages.size() == 2);
    CHECK(trigger(1) == parsed("{ %dev:/pad% > 5 }"));
    stack.undo();
    stack.undo();

    // The editor is that of the selected scene
    list->setCurrentRow(0);
    CHECK_FALSE(edited->isVisible());
    const int index = stack.currentIndex();
    drop(*editor, *osc.drag({{"on"}}), {5, 5});
    CHECK(trigger(0) == parsed("{ %dev:/on% == true }"));
    CHECK(trigger(1) == parsed("{ %dev:/pad% > 5 }"));
    CHECK(stack.currentIndex() == index + 1);

    // Turned off and on by the editor, as that of a sync: it stays meanwhile
    {
      const int at = stack.currentIndex();
      editor->disabled();
      process_events();
      CHECK(stack.currentIndex() == at + 1);
      CHECK_FALSE(itv.scenes()->scenes[0].triggerActive);
      CHECK(trigger(0) == parsed("{ %dev:/on% == true }"));
      CHECK(list->trigger(0) == None);
      CHECK_FALSE(edited->isVisible());
      editor->enabled();
      process_events();
      CHECK(itv.scenes()->scenes[0].triggerActive);
      CHECK(trigger(0) == parsed("{ %dev:/on% == true }"));
      CHECK(list->trigger(0) == Set);
      CHECK(edited->isVisible());
      editor->disabled();
      process_events();
      // One that is dropped is on
      drop(*list->viewport(), *osc.drag({{"on"}}), row(0));
      CHECK(itv.scenes()->scenes[0].triggerActive);
      CHECK(list->trigger(0) == Set);
    }

    // Those of the row too
    auto pres = score::IDocument::get<Scenario::ScenarioDocumentPresenter>(*doc);
    REQUIRE(pres);
    const auto row_ = dynamic_cast<Scenario::FullViewIntervalPresenter&>(
                          *pres->displayedIntervalPresenter())
                          .sceneRow();
    REQUIRE(row_);
    CHECK(row_->trigger(0) == Set);

    // As it plays
    const auto states = [&](Process::TriggerState a, Process::TriggerState b) {
      itv.setTriggerStates(
          {{itv.scenes()->scenes[0].id.val(), a}, {itv.scenes()->scenes[1].id.val(), b}});
    };
    using State_ = Process::TriggerState;
    states(State_::Armed, State_::Armed);
    CHECK(list->trigger(0) == Armed);
    CHECK(row_->trigger(0) == Armed);
    states(State_::Fired, State_::Armed);
    CHECK(list->trigger(0) == Fired);
    CHECK(list->trigger(1) == Armed);
    CHECK(row_->trigger(0) == Fired);
    states(State_::Armed, State_::Broken);
    CHECK(list->trigger(1) == Broken);
    CHECK(row_->trigger(1) == Broken);
    itv.setTriggerStates({});
    CHECK(list->trigger(1) == Set);

    // Its device goes and comes back
    disp.submit(new Explorer::Command::Remove{osc.devices, osc.node({})});
    score::test::wait_until([&] { return row_->trigger(1) == Broken; }, 3000);
    CHECK(list->trigger(1) == Broken);
    CHECK(row_->trigger(1) == Broken);
    CHECK(Scenario::triggerHelp(
              itv.scenes()->scenes[1].trigger, Broken, doc->context())
              .contains("dev:/pad"));
    stack.undo();
    score::test::wait_until([&] { return row_->trigger(1) == Set; }, 3000);
    CHECK(list->trigger(1) == Set);
    CHECK(row_->trigger(1) == Set);

    // The menu of the editor
    const auto actions = editor->findChildren<QAction*>();
    auto it = ossia::find_if(actions, [](QAction* a) { return a->text().contains("isable"); });
    REQUIRE(it != actions.end());
    (*it)->trigger();
    process_events();
    CHECK(trigger(0).hasChildren());
    CHECK_FALSE(itv.scenes()->scenes[0].triggerActive);
    CHECK(itv.scenes()->scenes[1].triggerActive);
    CHECK(trigger(1) == parsed("{ %dev:/pad% > 5 }"));
  });
}

TEST_CASE("the messages of a scene are edited as those of a state", "[integration][scenes][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    score::test::OscExplorer osc{doc->context()};
    auto& itv = base_interval(*doc);
    auto& stack = doc->commandStack();
    CommandDispatcher<> disp{doc->context().commandStack};
    auto* add = new AddScene{itv, QStringLiteral("Verse")};
    const Id<Process::Scene> id{add->scene()};
    disp.submit(add);
    const auto message = [](const char* address, ossia::value v) {
      return State::Message{State::parseAddressAccessor(QString{address}).value(), v};
    };
    disp.submit(new Scenario::Command::SetSceneMessages{
        itv, id,
        {message("dev:/pad", 0.f), message("dev:/gone", 1.f), message("dev:/on", true)}});

    score::ApplicationStyle style;
    Scenario::ScenesWidget w{itv, doc->context(), nullptr};
    w.resize(300, 700);
    w.show();
    w.findChild<QListWidget*>()->setCurrentRow(0);
    process_events();
    auto* view = w.findChild<QAbstractItemView*>("SceneMessages");
    REQUIRE(view);
    auto& model = *view->model();
    REQUIRE(model.rowCount() == 3);

    view->setStyle(&style);
    for(const auto* path : {":/skin/SolarizedLightSkin.json", ":/skin/DefaultSkin.json"})
    {
      CAPTURE(path);
      QFile file{QString::fromUtf8(path)};
      REQUIRE(file.open(QIODevice::ReadOnly));
      auto& skin = score::Skin::instance();
      skin.load(QJsonDocument::fromJson(file.readAll()).object(), score::Skin::Colours);
      auto palette = skin.WidgetPalette;
      const auto base = score::surfaces(palette).panel;
      palette.setColor(QPalette::Base, base);
      palette.setColor(QPalette::AlternateBase, base.lighter(108));
      view->setPalette(palette);
      view->clearSelection();
      view->clearFocus();
      process_events();
      REQUIRE_FALSE(view->hasFocus());
      REQUIRE_FALSE(view->selectionModel()->hasSelection());
      const auto ground = [&](const QImage& image, int row) {
        const auto rect = view->visualRect(model.index(row, 1));
        REQUIRE(view->viewport()->rect().contains(rect.center()));
        const auto y = rect.center().y() * image.devicePixelRatio();
        return image.pixelColor(image.width() - 3, int(y));
      };
      const auto image = view->viewport()->grab().toImage();
      CHECK(ground(image, 0) == base);
      CHECK(ground(image, 2) == base);
      const double contrast = score::contrast(base, ground(image, 1));
      CHECK(contrast >= 1.03);
      CHECK(contrast < 1.25);
      view->setCurrentIndex(model.index(1, 0));
      const auto selected = view->viewport()->grab().toImage();
      CHECK(ground(selected, 1).rgb() == score::selection(palette, base).fill.rgb());
    }

    // Written as there, with those that are not found in another color
    CHECK(model.index(0, 1).data().toString() == "0");
    CHECK_FALSE(model.index(0, 0).data(Qt::ForegroundRole).isValid());
    CHECK(model.index(1, 0).data(Qt::ForegroundRole).isValid());
    CHECK(model.index(1, 0).data(Qt::ToolTipRole).toString().startsWith("dev:/gone\n"));

    // A value: the row stays selected
    view->setCurrentIndex(model.index(1, 0));
    const int steps = stack.currentIndex();
    REQUIRE(model.setData(
        model.index(1, 1), QVariant::fromValue(ossia::value{2.f}), Qt::EditRole));
    CHECK(stack.currentIndex() == steps + 1);
    CHECK(model.index(1, 1).data().toString() == "2");
    CHECK(view->selectionModel()->isRowSelected(1, {}));

    // Another scene with the same addresses has nothing selected
    auto* other = new AddScene{itv, QStringLiteral("Chorus")};
    const Id<Process::Scene> chorus{other->scene()};
    disp.submit(other);
    disp.submit(new Scenario::Command::SetSceneMessages{
        itv, chorus,
        {message("dev:/pad", 3.f), message("dev:/gone", 4.f), message("dev:/on", true)}});
    process_events();
    auto* scenes = w.findChild<QListWidget*>();
    scenes->setCurrentRow(1);
    process_events();
    CHECK(model.index(0, 1).data().toString() == "3");
    CHECK_FALSE(view->selectionModel()->hasSelection());
    stack.undo();
    stack.undo();
    process_events();
    scenes->setCurrentRow(0);
    process_events();
    REQUIRE(stack.currentIndex() == steps + 1);
    REQUIRE(model.rowCount() == 3);
    view->setCurrentIndex(model.index(1, 0));

    // Del
    view->window()->activateWindow();
    view->setFocus();
    REQUIRE(score::test::wait_until([&] { return view->hasFocus(); }));
    score::test::keyClick(*view, Qt::Key_Delete);
    process_events();
    CHECK(stack.currentIndex() == steps + 2);
    CHECK(model.rowCount() == 2);
    stack.undo();
    process_events();
    CHECK(model.rowCount() == 3);
  });
}

TEST_CASE("a colour in each scene is edited as a colour", "[integration][scenes][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new AddScene{itv, QStringLiteral("Verse")});

    Process::HSVSlider color{
        ossia::vec4f{1.f, 0.f, 0.f, 1.f}, QStringLiteral("Color"), Id<Process::Port>{0},
        &itv};

    auto dialog = new Scenario::SceneFollowDialog{color, itv, doc->context(), nullptr};
    auto table = dialog->findChild<QTableView*>("SceneFollow");
    REQUIRE(table);
    dialog->show();
    auto& model = *table->model();
    const auto cell = model.index(0, 1);
    model.setData(
        cell, QVariant::fromValue(ossia::value{ossia::vec4f{0.f, 0.f, 1.f, 1.f}}),
        Qt::EditRole);
    CHECK(cell.data(Qt::DisplayRole).toString() == "#ff0000ff");
    CHECK(cell.data(Qt::DecorationRole).value<QColor>() == QColor(0, 0, 255));

    table->setCurrentIndex(cell);
    table->edit(cell);
    process_events();
    auto editor = table->indexWidget(cell);
    REQUIRE(editor);
    CHECK(editor->findChildren<QDoubleSpinBox*>().empty());
    auto text = editor->findChild<QLineEdit*>();
    REQUIRE(text);
    CHECK(text->text().contains("0000ff", Qt::CaseInsensitive));
    text->setText("#ff00ff00");
    text->textEdited(text->text());
    text->editingFinished();
    table->itemDelegateForIndex(cell)->setModelData(editor, &model, cell);
    CHECK(cell.data(Qt::DisplayRole).toString() == "#ff00ff00");
    dialog->reject();
  });
}

TEST_CASE("the link to the scenes of an inlet opens their values", "[integration][scenes][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    CommandDispatcher<> disp{doc->context().commandStack};
    auto proc = score::test::add_process(*doc, smooth_uuid, {});
    REQUIRE(proc);
    auto& inlet = score::test::control_named(*proc, "Amount");
    disp.submit(new AddScene{itv, QStringLiteral("Verse")});
    Process::SceneFollow follow;
    follow.values[itv.scenes()->scenes[0].id] = 0.5f;
    disp.submit(new Process::SetSceneFollow{inlet, follow});

    QWidget w;
    auto lay = new Inspector::Layout{&w};
    Process::PortWidgetSetup::setupInInspector(inlet, doc->context(), *lay, &w);
    auto link = w.findChild<QLabel*>("SourceScenes");
    REQUIRE(link);
    link->linkActivated(QStringLiteral("scenes"));
    process_events();
    Scenario::SceneFollowDialog* dialog{};
    for(auto top : QApplication::topLevelWidgets())
      if(auto d = dynamic_cast<Scenario::SceneFollowDialog*>(top); d && d->isVisible())
        dialog = d;
    REQUIRE(dialog);
    CHECK(!QApplication::activePopupWidget());
    dialog->reject();
    process_events();
  });
}

static Scenario::IntervalModel&
boxAt(score::Document& doc, double from, double to)
{
  Macro m{new AddProcessInNewBoxMacro, doc.context()};
  auto& box = m.createBox(
      score::test::base_scenario(doc), TimeVal::fromMsecs(from), TimeVal::fromMsecs(to),
      0.3);
  m.commit();
  process_events();
  return box;
}

TEST_CASE("an interval says which scenes it plays in its inspector", "[integration][scenes][level][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    using enum Scenario::SceneLevel;
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    auto& stack = doc->commandStack();
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new AddScene{itv, QStringLiteral("Verse")});
    auto& box = boxAt(*doc, 1000., 5000.);

    // Nothing around it
    {
      Scenario::SceneLevelWidget w{itv, doc->context(), nullptr};
      CHECK(!w.findChild<QComboBox*>("SceneLevel"));
    }

    Scenario::SceneLevelWidget w{box, doc->context(), nullptr};
    w.resize(218, 400);
    w.show();
    CHECK(w.minimumSizeHint().width() <= 218);
    auto level = w.findChild<QComboBox*>("SceneLevel");
    REQUIRE(level);
    REQUIRE(level->count() == 3);
    CHECK(level->currentIndex() == 0);
    CHECK(level->itemText(0).contains(itv.metadata().getName()));
    const auto child = [&]<typename T>(const char* name, T*) -> T* {
      process_events();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      return w.findChild<T*>(QLatin1String(name));
    };
    const auto list
        = [&] { return child("SceneList", static_cast<QListWidget*>(nullptr)); };
    const auto button
        = [&] { return child("AddScene", static_cast<QToolButton*>(nullptr)); };
    const auto choose = [&](int i) {
      level->setCurrentIndex(i);
      level->activated(i);
    };
    REQUIRE(list());
    CHECK(!list()->isEnabled());
    CHECK(list()->count() == 1);
    // It is added where they are
    button()->click();
    CHECK(names(itv).size() == 2);
    CHECK(!box.scenes());
    CHECK(list()->count() == 2);
    stack.undo();

    const int steps = stack.currentIndex();
    choose(1);
    CHECK(stack.currentIndex() == steps + 1);
    CHECK(box.sceneLevel() == Own);
    REQUIRE(list());
    CHECK(list()->isEnabled());
    CHECK(names(box) == names(itv));
    choose(2);
    CHECK(box.sceneLevel() == None);
    CHECK(level->currentIndex() == 2);
    CHECK(button()->isVisible());
    stack.undo();
    CHECK(level->currentIndex() == 1);
    stack.undo();
    CHECK(level->currentIndex() == 0);
    CHECK(!list()->isEnabled());

    // Several at once: one step
    auto& other = boxAt(*doc, 6000., 9000.);
    const int before = stack.currentIndex();
    Scenario::setSceneLevel({&box, &other, &itv}, Own, doc->context());
    CHECK(stack.currentIndex() == before + 1);
    CHECK(box.sceneLevel() == Own);
    CHECK(other.sceneLevel() == Own);
    Scenario::setSceneLevel({&box, &other}, Own, doc->context());
    CHECK(stack.currentIndex() == before + 1);
  });
}

TEST_CASE("the scenes over the nodes of a box are those it plays", "[integration][scenes][level][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(new AddScene{itv, QStringLiteral("Verse")});
    auto& box = boxAt(*doc, 1000., 5000.);
    Scenario::SceneLaunchBar bar{nullptr};
    bar.resize(600, bar.height());
    bar.setInterval(&box);
    CHECK(!bar.isHidden());
    REQUIRE(bar.tags().size() == 1);

    itv.setSceneStatus({.running = true});
    int root{}, own{};
    QObject::connect(
        &itv, &Scenario::IntervalModel::sceneRequested, &bar, [&] { root++; });
    QObject::connect(
        &box, &Scenario::IntervalModel::sceneRequested, &bar, [&] { own++; });
    click(bar, bar.tags()[0].rect.center().toPoint());
    CHECK(root == 1);
    itv.setSceneStatus({.pending = itv.scenes()->scenes[0].id, .running = true});
    CHECK(bar.tags()[0].look == Scenario::SceneLook::Waiting);

    disp.submit(new SetSceneLevel{box, Scenario::SceneLevel::None});
    CHECK(bar.isHidden());
    disp.submit(new SetSceneLevel{box, Scenario::SceneLevel::Own});
    CHECK(!bar.isHidden());
    REQUIRE(bar.tags().size() == 1);
    CHECK(bar.tags()[0].look == Scenario::SceneLook::None);
    box.setSceneStatus({.running = true});
    click(bar, bar.tags()[0].rect.center().toPoint());
    CHECK(root == 1);
    CHECK(own == 1);
    box.setSceneStatus({});
    itv.setSceneStatus({});
    bar.setInterval(nullptr);
    CHECK(bar.isHidden());
  });
}

TEST_CASE("an inlet comes from the scenes only where there are some", "[integration][scenes][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    CommandDispatcher<> disp{doc->context().commandStack};
    auto proc = score::test::add_process(*doc, smooth_uuid, {});
    REQUIRE(proc);
    auto& inlet = score::test::control_named(*proc, "Amount");
    disp.submit(new Process::SetSceneFollow{inlet, Process::automaticFollow()});

    QWidget w;
    auto lay = new Inspector::Layout{&w};
    Process::PortWidgetSetup::setupInInspector(inlet, doc->context(), *lay, &w);
    process_events();
    auto from = w.findChild<QComboBox*>("From");
    REQUIRE(from);
    CHECK(from->isHidden());
    CHECK(from->currentText() == "Set by hand");
    CHECK(!w.findChild<QLabel*>("SourceScenes"));

    disp.submit(new AddScene{itv, QStringLiteral("Verse")});
    process_events();
    CHECK(!from->isHidden());
    CHECK(from->currentText() == "Scenes");
    CHECK(w.findChild<QLabel*>("SourceScenes"));

    // What was set for each scene is kept, and told, without them
    Process::SceneFollow follow;
    follow.values[itv.scenes()->scenes[0].id] = 0.5f;
    doc->commandStack().undo();
    process_events();
    CHECK(from->isHidden());
    CHECK(from->currentText() == "Set by hand");
    disp.submit(new Process::SetSceneFollow{inlet, follow});
    process_events();
    CHECK(!from->isHidden());
    CHECK(from->currentText() == "Set by hand");
    CHECK(w.findChild<QLabel*>("SourceScenes"));
  });
}

TEST_CASE("a process dropped on a scene is in it, with its inspector", "[integration][scenes][processes][gui][undo]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    auto& itv = base_interval(*doc);
    auto& ctx = doc->context();
    auto& stack = doc->commandStack();
    CommandDispatcher<> disp{ctx.commandStack};
    disp.submit(new AddScene{itv, QStringLiteral("Verse")});
    const auto verse = itv.scenes()->scenes[0].id;

    const auto& factories = app.interfaces<Process::ProcessFactoryList>();
    const auto runs = ossia::find_if(factories, [](const Process::ProcessModelFactory& f) {
      return (f.flags() & Process::ProcessFlags::SupportsState)
             && !(f.flags() & Process::ProcessFlags::ScriptEditingSupported);
    });
    REQUIRE(runs != factories.end());
    QMimeData mime;
    Mime<Process::ProcessData>::Serializer{mime}.serialize(
        Process::ProcessData{runs->concreteKey(), runs->prettyName(), {}});

    const auto before = score::test::save_as_json(*doc);
    const auto count = itv.processes.size();
    REQUIRE(Scenario::dropInScene(itv, verse, mime, ctx));
    process_events();
    CHECK(itv.processes.size() == count);
    auto& scene = *itv.sceneModel(verse);
    REQUIRE(scene.processes.size() == 1);
    const auto& process = *scene.processes.begin();

    // Its inspector, the list of the scene, and the tree of objects
    const auto& inspectors = app.interfaces<Inspector::InspectorWidgetList>();
    {
      QWidget parent;
      const auto made = inspectors.make(ctx, {&process}, &parent);
      REQUIRE(made.size() == 1);
      CHECK(made[0]->objectName() == "Process::InspectorWidget");
    }
    {
      QWidget parent;
      const auto made = inspectors.make(ctx, {&scene}, &parent);
      REQUIRE(made.size() == 1);
      CHECK(made[0]->objectName() == "SceneInspector");
      const auto list = made[0]->findChild<QListWidget*>("SceneProcesses");
      REQUIRE(list);
      REQUIRE(list->count() == 1);
      list->itemClicked(list->item(0));
      process_events();
      CHECK(ctx.selectionStack.currentSelection().contains(&process));
    }
    for(const IdentifiedObjectAbstract* selected :
        {static_cast<const IdentifiedObjectAbstract*>(&itv),
         static_cast<const IdentifiedObjectAbstract*>(&scene),
         static_cast<const IdentifiedObjectAbstract*>(&process)})
    {
      Scenario::ObjectItemModel tree{ctx, nullptr};
      tree.setSelected({selected});
      const auto found = tree.match(
          tree.index(0, 0, {}), Qt::DisplayRole, Process::nameInHost(process), -1,
          Qt::MatchExactly | Qt::MatchRecursive);
      CHECK(found.size() == 1);
    }

    const auto after = score::test::save_as_json(*doc);
    CHECK(after.contains("SceneProcesses"));
    CHECK_FALSE(before.contains("SceneProcesses"));
    for(auto other : {score::test::reload_via_json(app, *doc),
                      score::test::reload_via_bytes(app, *doc)})
    {
      REQUIRE(other);
      CHECK(score::test::save_as_json(*other) == after);
    }

    // With the scene: copied, removed, and back
    {
      Macro m{new DuplicateSceneMacro, ctx};
      const auto copy = duplicateScene(m, itv, verse);
      m.commit();
      REQUIRE(copy);
      CHECK(itv.sceneModel(*copy)->processes.size() == 1);
      stack.undo();
      CHECK(score::test::save_as_json(*doc) == after);
    }
    disp.submit(new RemoveScene{itv, verse});
    CHECK(!itv.sceneModel(verse));
    stack.undo();
    CHECK(score::test::save_as_json(*doc) == after);
    stack.redo();
    stack.undo();
    REQUIRE(itv.sceneModel(verse)->processes.size() == 1);
    disp.submit(new RemoveSceneProcess{*itv.sceneModel(verse)->processes.begin()});
    CHECK(itv.sceneModel(verse)->processes.empty());
    stack.undo();
    CHECK(score::test::save_as_json(*doc) == after);
    stack.undo();
    CHECK(score::test::save_as_json(*doc) == before);
  });
}
