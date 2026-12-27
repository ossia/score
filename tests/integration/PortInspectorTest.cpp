// The ports in a process inspector and in the audio output panel of the nodal
// view: each port lists its cables, says when those cables keep its address
// from being used, and every edit is one command.

#include <algorithm>
#include <climits>
#include <cmath>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortAddressComboBox.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortListWidget.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/Execution/ProcessComponent.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessContext.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/SetRigidity.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Inspector/InspectorLayout.hpp>
#include <Inspector/InspectorWidgetList.hpp>
#if __has_include(<JS/Commands/EditScript.hpp>)
#include <JS/Commands/EditScript.hpp>
#endif

#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>

#include <Dataflow/AudioOutletItem.hpp>
#include <Dataflow/Commands/EditConnection.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/tools/GainScale.hpp>
#include <score/graphics/widgets/QGraphicsCheckBox.hpp>
#include <score/graphics/widgets/QGraphicsSlider.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/IdentifierGeneration.hpp>
#include <score/widgets/ArrowButton.hpp>
#include <score/widgets/DoubleSlider.hpp>
#include <score/widgets/InlineEdit.hpp>
#include <score/widgets/InspectorSection.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <QApplication>
#include <QCheckBox>
#include <QAbstractItemView>
#include <QComboBox>
#include <QDialog>
#include <QKeyEvent>
#include <QWheelEvent>
#include <QDir>
#include <QFocusEvent>
#include <QFormLayout>
#include <QKeyEvent>
#include <QVBoxLayout>
#include <QDoubleSpinBox>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QLineEdit>
#include <QScrollArea>
#include <QTimer>
#include <QToolButton>

#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/dataflow/port.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <vector>

namespace
{
// Media::Merger: one audio outlet, eight audio inlets
const QString mergerUuid = QStringLiteral("fa02fc21-80ab-41e7-a3c9-5d2fa34ecda7");
// Gfx::Filter::Model, whose default shader has a texture input
const QString midiPortsUuid = QStringLiteral("4df48c1c-f5f2-4ab1-9f37-3b0adba139ae");
const QString isfUuid = QStringLiteral("74ca45ff-92c9-44a0-8f1a-754dea05ee1b");
// Nodes::LFO v3: control inlets, a value outlet
const QString lfoUuid = QStringLiteral("0b1b1816-c33e-4796-a16d-5aab27fe600f");

// JS::ProcessModel
const QString jsUuid = QStringLiteral("846a5de5-47f9-46c5-a898-013cb20951d0");

const State::AddressAccessor someAddress{State::Address{"audio", {"out", "main"}}};

Scenario::ScenarioDocumentModel& docModel(score::Document& doc)
{
  return static_cast<Scenario::ScenarioDocumentModel&>(doc.model().modelDelegate());
}

Process::Cable&
cable(score::Document& doc, const Process::Port& from, const Process::Port& to)
{
  auto& dm = docModel(doc);
  auto id = getStrongId(dm.cables);
  CommandDispatcher<>{doc.context().commandStack}.submit<Dataflow::CreateCable>(
      dm, id, Process::CableType::ImmediateGlutton, from, to);
  return dm.cables.at(id);
}

//! The deferred refreshes of the inspector widgets, and their deferred selections
void settle()
{
  for(int i = 0; i < 3; i++)
    QApplication::processEvents();
}

template <typename T>
std::vector<T*> visible(QWidget& root, const QString& name)
{
  std::vector<T*> res;
  for(auto w : root.findChildren<T*>(name))
    if(w->isVisibleTo(&root))
      res.push_back(w);
  return res;
}

//! Opens the lists of what sets each inlet
void openSources(QWidget& root)
{
  for(auto from : visible<QComboBox>(root, "From"))
    from->showPopup();
}

//! As in the scores saved before an inlet had a choice
void asBefore(Process::Inlet& in)
{
  in.setAddressUse(Process::AddressUse::WhenIdle);
}
}

TEST_CASE("cables keep an address from being used", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto* a = score::test::add_process(*doc, mergerUuid, {});
    auto* b = score::test::add_process(*doc, mergerUuid, {});
    if(!a || !b)
      SKIP("the media plug-in is not built");

    auto& out = *qobject_cast<Process::AudioOutlet*>(a->outlets().front());
    auto& in = *b->inlets().front();
    using S = Process::AddressStatus;

    // Without an address there is nothing to say
    out.setPropagate(false);
    CHECK(S::of(out, dc).kind == S::Used);
    out.setAddress(someAddress);
    in.setAddress(someAddress);
    asBefore(in);
    CHECK(S::of(out, dc).kind == S::Used);
    CHECK(S::of(in, dc).kind == S::Used);

    // A propagated output sends to its parent interval instead
    out.setPropagate(true);
    CHECK(S::of(out, dc).kind == S::Unused);
    CHECK(S::of(out, dc).reason.contains("Propagate"));
    out.setPropagate(false);

    // An immediate glutton cable: the address is used while the other end is idle
    auto& c = cable(*doc, out, in);
    CHECK(S::of(out, dc).kind == S::WhileCablesIdle);
    CHECK(S::of(in, dc).kind == S::WhileCablesIdle);
    CHECK(!S::of(in, dc).reason.isEmpty());
    in.setAddressUse(Process::AddressUse::On);
    CHECK(S::of(in, dc).kind == S::Used);
    in.setAddressUse(Process::AddressUse::Off);
    CHECK(S::of(in, dc).kind == S::Unused);
    asBefore(in);
    c.setEnabled(false);
    CHECK(S::of(out, dc).kind == S::Used);
    CHECK(S::of(in, dc).kind == S::Used);
    c.setEnabled(true);

    // Strict or delayed cables only: never used
    c.setType(Process::CableType::ImmediateStrict);
    CHECK(S::of(out, dc).kind == S::Unused);
    CHECK(S::of(in, dc).kind == S::Unused);
    c.setType(Process::CableType::DelayedGlutton);
    CHECK(S::of(in, dc).kind == S::Unused);

    // Removing the cable gives the address back
    CommandDispatcher<>{dc.commandStack}.submit<Dataflow::RemoveCable>(docModel(*doc), c);
    CHECK(S::of(out, dc).kind == S::Used);
    CHECK(S::of(in, dc).kind == S::Used);
  });
}

TEST_CASE("the inspector lists the cables of each port", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto* a = score::test::add_process(*doc, mergerUuid, {});
    auto* b = score::test::add_process(*doc, mergerUuid, {});
    if(!a || !b)
      SKIP("the media plug-in is not built");
    a->metadata().setName("Source");
    b->metadata().setName("Sink");

    auto& out = *a->outlets().front();
    auto& in = *b->inlets().front();
    in.setAddress(someAddress);
    asBefore(in);

    QWidget window;
    auto list = new Process::PortListWidget{*b, dc, &window};
    window.show();
    settle();

    // Not connected yet: no cable row, no indicator
    CHECK(visible<QLabel>(*list, "PortCable").empty());
    CHECK(visible<QWidget>(*list, "AddressStatus").empty());

    auto& c = cable(*doc, out, in);
    openSources(*list);
    settle();
    {
      auto rows = visible<QLabel>(*list, "PortCable");
      REQUIRE(rows.size() == 1);
      CHECK(rows.front()->text().contains("Source"));
      CHECK(rows.front()->text().contains(out.name()));
      // The inlet now has an address that is only read while the source is idle
      auto ind = visible<QWidget>(*list, "AddressStatus");
      REQUIRE(ind.size() == 1);
      CHECK(ind.front()->property("addressStatus").toInt()
            == Process::AddressStatus::WhileCablesIdle);
      CHECK(!ind.front()->toolTip().isEmpty());
    }

    // The row follows a rename of the other end and a change of cable type
    a->metadata().setName("Renamed");
    c.setType(Process::CableType::DelayedStrict);
    settle();
    {
      auto rows = visible<QLabel>(*list, "PortCable");
      REQUIRE(rows.size() == 1);
      CHECK(rows.front()->text().contains("Renamed"));
      CHECK(rows.front()->text().contains("delayed"));
      auto ind = visible<QWidget>(*list, "AddressStatus");
      REQUIRE(ind.size() == 1);
      CHECK(ind.front()->property("addressStatus").toInt()
            == Process::AddressStatus::Unused);
    }

    // The cable button selects the cable, the link the process at the other end
    {
      auto btn = visible<QToolButton>(*list, "SelectCable");
      REQUIRE(btn.size() == 1);
      CHECK(!btn.front()->icon().isNull());
      CHECK(btn.front()->text().isEmpty());
      CHECK(!visible<QLabel>(*list, "PortCable").front()->text().startsWith("From"));
      btn.front()->click();
      settle();
      CHECK(dc.selectionStack.currentSelection().contains(&c));
    }
    // The selection may have rebuilt nothing here: the list is not in an
    // inspector, so it is still there to click
    {
      auto rows = visible<QLabel>(*list, "PortCable");
      REQUIRE(rows.size() == 1);
      Q_EMIT rows.front()->linkActivated("owner");
      settle();
      CHECK(dc.selectionStack.currentSelection().contains(a));
    }

    // Undoing the cable removes the row and the indicator
    doc->commandStack().undo();
    settle();
    CHECK(visible<QLabel>(*list, "PortCable").empty());
    CHECK(visible<QWidget>(*list, "AddressStatus").empty());
  });
}

namespace
{
//! Where the slider is for a gain
double at(double gain)
{
  return score::GainScale{}.gainToPosition(gain);
}
}

TEST_CASE("the audio output inspector edits through commands", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto* a = score::test::add_process(*doc, mergerUuid, {});
    if(!a)
      SKIP("the media plug-in is not built");
    auto& out = *qobject_cast<Process::AudioOutlet*>(a->outlets().front());

    QWidget window;
    auto list = new Process::PortListWidget{*a, dc, &window};
    window.show();
    settle();

    auto checks = list->findChildren<QCheckBox*>("Propagate");
    REQUIRE(checks.size() == 1);
    auto cb = checks.front();
    const bool before = out.propagate();
    CHECK(cb->isChecked() == before);
    const int n = doc->commandStack().currentIndex();
    cb->click();
    CHECK(out.propagate() == !before);
    CHECK(doc->commandStack().currentIndex() == n + 1);
    doc->commandStack().undo();
    CHECK(out.propagate() == before);
    CHECK(cb->isChecked() == before);

    // The gain is shown next to Propagate
    auto gains = list->findChildren<score::DoubleSlider*>("Gain");
    REQUIRE(gains.size() == 1);
    auto gain = gains.front();
    CHECK(gain->isVisibleTo(list));
    CHECK(gain->value() == at(out.gain()));

    // A change made elsewhere is shown without a command
    const int m = doc->commandStack().currentIndex();
    CommandDispatcher<>{dc.commandStack}.submit<Process::SetGain>(out, 0.5);
    CHECK(doc->commandStack().currentIndex() == m + 1);
    CHECK(gain->value() == at(0.5));

    // Moving the slider is one command, merged until released
    Q_EMIT gain->sliderMoved(0.25);
    Q_EMIT gain->sliderMoved(at(0.3));
    Q_EMIT gain->sliderReleased();
    CHECK(out.gain() == Catch::Approx(0.3));
    CHECK(doc->commandStack().currentIndex() == m + 2);
    doc->commandStack().undo();
    CHECK(out.gain() == 0.5);

    // A value typed in the pop-up is one undo step
    auto open = [&] {
      gain->createPopup(QPoint{0, 0});
      auto edit = gain->findChild<score::InlineEdit*>("GainEdit");
      REQUIRE(edit);
      return edit;
    };
    auto press = [](QWidget& w, int key) {
      QKeyEvent e{QEvent::KeyPress, key, Qt::NoModifier};
      QApplication::sendEvent(&w, &e);
    };
    auto leave = [](QWidget& w) {
      QFocusEvent e{QEvent::FocusOut, Qt::ActiveWindowFocusReason};
      QApplication::sendEvent(&w, &e);
    };
    auto closed = [&] {
      settle();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      return !gain->findChild<score::InlineEdit*>("GainEdit");
    };
    {
      auto edit = open();
      edit->setText("-6 dB");
      press(*edit, Qt::Key_Return);
      CHECK(out.gain() == Catch::Approx(0.501187));
      CHECK(doc->commandStack().currentIndex() == m + 2);
      CHECK(closed());
      doc->commandStack().undo();
      CHECK(out.gain() == 0.5);
    }
    {
      // Escape, then the focus goes: nothing
      auto edit = open();
      edit->setText("-20");
      press(*edit, Qt::Key_Escape);
      leave(*edit);
      CHECK(out.gain() == 0.5);
      CHECK(closed());
    }
    {
      // Left untouched, it closes
      leave(*open());
      CHECK(closed());
    }
    {
      // Not a gain: it stays open, to be corrected
      auto edit = open();
      edit->setText("abc");
      press(*edit, Qt::Key_Return);
      CHECK(!closed());
      press(*edit, Qt::Key_Escape);
      CHECK(closed());
    }
    {
      // Louder than the slider goes, as without its minus sign: to be corrected
      const int before = doc->commandStack().currentIndex();
      auto edit = open();
      edit->setText("6");
      press(*edit, Qt::Key_Return);
      CHECK(!closed());
      CHECK(out.gain() == 0.5);
      CHECK(doc->commandStack().currentIndex() == before);
      press(*edit, Qt::Key_Escape);
      CHECK(closed());
    }
    // The same gain in other words: what was undone can still be redone
    CHECK(doc->commandStack().canRedo());
    CommandDispatcher<>{doc->context().commandStack}.submit<Process::SetGain>(out, 1.);
    CommandDispatcher<>{doc->context().commandStack}.submit<Process::SetGain>(out, 0.2);
    doc->commandStack().undo();
    {
      auto edit = open();
      edit->setText("0");
      press(*edit, Qt::Key_Return);
      CHECK(closed());
      CHECK(doc->commandStack().canRedo());
    }
    doc->commandStack().undo();
    CHECK(gain->value() == at(0.5));
    settle();
  });
}

TEST_CASE(
    "the audio output panel sits above its port in a zoomed out nodal view",
    "[integration][inspector][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* a = score::test::add_process(*doc, mergerUuid, {});
    if(!a)
      SKIP("the media plug-in is not built");
    auto& out = *qobject_cast<Process::AudioOutlet*>(a->outlets().front());

    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{doc->context(), dfm, fd};

    QGraphicsScene scene;
    auto container = new QGraphicsRectItem{};
    scene.addItem(container);
    auto item = new Dataflow::AudioOutletItem{out, pctx, container};
    item->setPos(100, 200);

    // Zoomed as the nodal view does: a transform, which Qt reports to the port
    for(double zoom : {0.5, 0.25, 1., 1.5})
    {
      container->setTransform(QTransform::fromScale(zoom, zoom));
      QGraphicsSceneMouseEvent press{QEvent::GraphicsSceneMousePress};
      press.setButton(Qt::LeftButton);
      press.setButtons(Qt::LeftButton);
      press.setPos({5, 5});
      press.setScenePos(item->mapToScene(5, 5));
      item->mousePressEvent(&press);
      QGraphicsSceneMouseEvent release{QEvent::GraphicsSceneMouseRelease};
      release.setButton(Qt::LeftButton);
      release.setPos({5, 5});
      release.setScenePos(item->mapToScene(5, 5));
      item->mouseReleaseEvent(&release);
      settle();

      INFO("zoom " << zoom);
      REQUIRE(item->m_subView);
      const QRectF p = item->m_subView->sceneBoundingRect();
      const QRectF port = item->sceneBoundingRect();
      CHECK(p.bottom() < port.top());
      CHECK(port.top() - p.bottom() < 10.);
      CHECK(std::abs(p.left() - item->scenePos().x()) < 1e-6);

      // Zooming while it is open keeps it on its port
      const double other = zoom * 0.6;
      container->setTransform(QTransform::fromScale(other, other));
      settle();
      {
        const QRectF p = item->m_subView->sceneBoundingRect();
        const QRectF port = item->sceneBoundingRect();
        CHECK(p.bottom() < port.top());
        CHECK(port.top() - p.bottom() < 10.);
        CHECK(std::abs(p.left() - item->scenePos().x()) < 1e-6);
      }

      // A second click closes it
      item->mousePressEvent(&press);
      item->mouseReleaseEvent(&release);
      settle();
      CHECK(!item->m_subView);
    }

    delete item;
    delete container;
  });
}

TEST_CASE("the audio output panel of the nodal view", "[integration][inspector][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* a = score::test::add_process(*doc, mergerUuid, {});
    if(!a)
      SKIP("the media plug-in is not built");
    auto& out = *qobject_cast<Process::AudioOutlet*>(a->outlets().front());

    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{doc->context(), dfm, fd};

    QGraphicsScene scene;
    auto item = new Dataflow::AudioOutletItem{out, pctx, nullptr};
    scene.addItem(item);
    item->setPos(100, 200);

    QGraphicsSceneMouseEvent press{QEvent::GraphicsSceneMousePress};
    press.setButton(Qt::LeftButton);
    press.setButtons(Qt::LeftButton);
    press.setPos({5, 5});
    press.setScenePos(item->mapToScene(5, 5));
    item->mousePressEvent(&press);
    QGraphicsSceneMouseEvent release{QEvent::GraphicsSceneMouseRelease};
    release.setButton(Qt::LeftButton);
    release.setPos({5, 5});
    release.setScenePos(item->mapToScene(5, 5));
    item->mouseReleaseEvent(&release);
    settle();

    REQUIRE(item->m_subView);
    auto panel = item->m_subView.data();
    // Above the port, pointing at it
    CHECK(panel->sceneBoundingRect().bottom() < item->sceneBoundingRect().top());

    score::QGraphicsCheckBox* propagate{};
    score::QGraphicsSlider* gain{};
    for(auto child : panel->childItems())
    {
      if(auto c = qgraphicsitem_cast<score::QGraphicsCheckBox*>(child))
        propagate = c;
      if(auto s = qgraphicsitem_cast<score::QGraphicsSlider*>(child))
        gain = s;
    }
    REQUIRE(propagate);
    REQUIRE(gain);
    // The view closes the panel on a click on an item whose origin is outside it
    for(auto child : panel->childItems())
      CHECK(panel->contains(child->pos()));
    CHECK(gain->value() == out.gain());

    // Propagate: one command, undoable, and the box follows the undo
    const bool before = out.propagate();
    const int n = doc->commandStack().currentIndex();
    Q_EMIT propagate->toggled(!before);
    CHECK(out.propagate() == !before);
    CHECK(doc->commandStack().currentIndex() == n + 1);
    doc->commandStack().undo();
    CHECK(out.propagate() == before);

    // Gain: an ongoing command committed on release, one undo step. Linear here,
    // which shows on another gain than 0 dB.
    out.setGain(0.5);
    const double gainBefore = out.gain();
    gain->setValue(0.3);
    Q_EMIT gain->sliderMoved();
    gain->setValue(0.4);
    Q_EMIT gain->sliderMoved();
    Q_EMIT gain->sliderReleased();
    CHECK(out.gain() == 0.4);
    // The undone propagation is replaced by it
    CHECK(doc->commandStack().currentIndex() == n + 1);
    doc->commandStack().undo();
    CHECK(out.gain() == gainBefore);
    CHECK(gain->value() == gainBefore);
    doc->commandStack().redo();
    CHECK(out.gain() == 0.4);
    CHECK(gain->value() == 0.4);
    CommandDispatcher<>{doc->context().commandStack}.submit<Process::SetGain>(out, 0.7);
    CHECK(gain->value() == 0.7);

    // The panel grows with the cables and keeps pointing at the port
    auto* b = score::test::add_process(*doc, mergerUuid, {});
    REQUIRE(b);
    const double h = panel->boundingRect().height();
    cable(*doc, out, *b->inlets().front());
    settle();
    CHECK(panel->boundingRect().height() > h);
    CHECK(panel->sceneBoundingRect().bottom() < item->sceneBoundingRect().top());

    delete item;
  });
}

TEST_CASE("the interval inspector shows its audio output", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto* merger = score::test::add_process(*doc, mergerUuid, {});
    if(!merger)
      SKIP("the media plug-in is not built");
    merger->metadata().setName("Mixdown");

    Scenario::ProcessModel* scenario{};
    for(auto& p : score::test::base_interval(*doc).processes)
      if((scenario = qobject_cast<Scenario::ProcessModel*>(&p)))
        break;
    REQUIRE(scenario);
    Scenario::IntervalModel* box{};
    {
      Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, dc};
      box = &m.createBox(*scenario, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(3000), 0.2);
      m.commit();
    }
    REQUIRE(box);
    box->metadata().setName("Strings");
    REQUIRE(box->outlet);
    auto& out = *box->outlet;

    QWidget window;
    auto wl = new QVBoxLayout{&window};
    auto widgets = ctx.interfaces<Inspector::InspectorWidgetList>().make(dc, {box}, &window);
    REQUIRE(!widgets.empty());
    for(auto w : widgets)
      wl->addWidget(w);
    window.resize(360, 640);
    window.show();
    settle();

    for(auto area : window.findChildren<QScrollArea*>())
      if(area->widget())
        CHECK(area->widget()->minimumSizeHint().width() <= 260);

    // The same rows as the output of a process: address, cables, Propagate, Gain
    auto combos = visible<Process::PortAddressComboBox>(window, {});
    REQUIRE(combos.size() == 1);
    auto checks = visible<QCheckBox>(window, "Propagate");
    REQUIRE(checks.size() == 1);
    auto gains = visible<score::DoubleSlider>(window, "Gain");
    REQUIRE(gains.size() == 1);
    CHECK(visible<QWidget>(window, "PortCables").empty());

    // Propagate: one command, undoable, shown after the undo
    auto cb = checks.front();
    const bool before = out.propagate();
    CHECK(cb->isChecked() == before);
    const int n = doc->commandStack().currentIndex();
    cb->click();
    CHECK(out.propagate() == !before);
    CHECK(doc->commandStack().currentIndex() == n + 1);
    doc->commandStack().undo();
    CHECK(out.propagate() == before);
    CHECK(cb->isChecked() == before);

    // Gain: an ongoing command committed on release, one undo step
    auto gain = gains.front();
    CHECK(gain->value() == at(out.gain()));
    const double gainBefore = out.gain();
    Q_EMIT gain->sliderMoved(0.25);
    Q_EMIT gain->sliderMoved(at(0.4));
    Q_EMIT gain->sliderReleased();
    CHECK(out.gain() == Catch::Approx(0.4));
    CHECK(doc->commandStack().currentIndex() == n + 1);
    doc->commandStack().undo();
    CHECK(out.gain() == gainBefore);
    CHECK(gain->value() == at(gainBefore));

    // A click sends its value, a double-click the default: at the right end
    // these are the same, which is one step
    out.setGain(0.25);
    const auto y = gain->height() / 2;
    score::test::mouseClick(*gain, {gain->width() / 2, y});
    const double middle = score::GainScale{}.positionToGain(0.5);
    CHECK(out.gain() == Catch::Approx(middle).epsilon(0.1));
    CHECK(at(out.gain()) == Catch::Approx(gain->value()));
    CHECK(doc->commandStack().currentIndex() == n + 1);
    doc->commandStack().undo();
    CHECK(out.gain() == 0.25);

    score::test::mouseDoubleClick(*gain, {gain->width() - 1, y});
    CHECK(gain->value() == 1.);
    CHECK(out.gain() == 1.);
    CHECK(doc->commandStack().currentIndex() == n + 1);
    doc->commandStack().undo();
    CHECK(out.gain() == 0.25);
    CHECK(gain->value() == at(0.25));

    score::test::mouseDoubleClick(*gain, {gain->width() / 2, y});
    CHECK(out.gain() == 1.);
    CHECK(doc->commandStack().currentIndex() == n + 2);
    doc->commandStack().undo();
    CHECK(out.gain() == Catch::Approx(middle).epsilon(0.1));
    doc->commandStack().undo();
    CHECK(out.gain() == 0.25);
    out.setGain(gainBefore);

    // Speed and duration come first; no group in a scenario that plays all
    const auto top = [&](const QString& text) {
      for(auto l : window.findChildren<QLabel*>())
        if(l->text() == text && l->isVisibleTo(&window))
          return l->mapTo(&window, QPoint{}).y();
      return -1;
    };
    CHECK(top("Speed") > 0);
    CHECK(top("Duration") > top("Speed"));
    const auto scenes = window.findChild<QWidget*>("ScenesSection");
    REQUIRE(scenes);
    CHECK(scenes->isVisibleTo(&window));
    CHECK(scenes->mapTo(&window, QPoint{}).y() > top("Duration"));
    CHECK(top("Exclusive group") == -1);

    // The address: one command, undoable
    Q_EMIT combos.front()->addressChanged(someAddress);
    CHECK(out.address() == someAddress);
    CHECK(doc->commandStack().currentIndex() == n + 1);
    doc->commandStack().undo();
    CHECK(!out.address().isSet());
    CHECK(combos.front()->address() == out.address());

    // Its cables are listed, with the process at the other end
    cable(*doc, out, *merger->inlets().front());
    settle();
    auto rows = visible<QLabel>(window, "PortCable");
    REQUIRE(rows.size() == 1);
    CHECK(rows.front()->text().contains("Mixdown"));

    if(const auto dir = qEnvironmentVariable("SCORE_TEST_SHOT_DIR"); !dir.isEmpty())
    {
      out.setAddress(someAddress);
      settle();
      QDir{}.mkpath(dir);
      window.grab().save(dir + "/interval-inspector-output.png");
    }
  });
}

namespace
{
//! Pixels between the bottom of the row of `above` and the top of the row of `below`
int gapBetweenRows(QFormLayout& form, QWidget* above, QWidget* below)
{
  int ra{-1}, rb{-1};
  QFormLayout::ItemRole role{};
  form.getWidgetPosition(above, &ra, &role);
  form.getWidgetPosition(below, &rb, &role);
  REQUIRE(ra >= 0);
  REQUIRE(rb > ra);
  int bottom = 0;
  for(auto r : {QFormLayout::LabelRole, QFormLayout::FieldRole, QFormLayout::SpanningRole})
    if(auto it = form.itemAt(ra, r))
      bottom = std::max(bottom, it->geometry().bottom() + 1);
  int top = INT_MAX;
  for(auto r : {QFormLayout::LabelRole, QFormLayout::FieldRole, QFormLayout::SpanningRole})
    if(auto it = form.itemAt(rb, r))
      top = std::min(top, it->geometry().top());
  return top - bottom;
}

QLabel* labelWithText(QWidget& root, const QString& text)
{
  for(auto l : root.findChildren<QLabel*>())
    if(l->text() == text && l->isVisibleTo(&root))
      return l;
  return nullptr;
}

void shot(QWidget& w, const QString& name)
{
  if(const auto dir = qEnvironmentVariable("SCORE_TEST_SHOT_DIR"); !dir.isEmpty())
  {
    QDir{}.mkpath(dir);
    w.grab().save(dir + "/" + name + ".png");
  }
}
}

TEST_CASE(
    "the interval inspector has no gap in the place of the limits of a rigid interval",
    "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();

    Scenario::ProcessModel* scenario{};
    for(auto& p : score::test::base_interval(*doc).processes)
      if((scenario = qobject_cast<Scenario::ProcessModel*>(&p)))
        break;
    REQUIRE(scenario);
    Scenario::IntervalModel* box{};
    {
      Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, dc};
      box = &m.createBox(*scenario, TimeVal::fromMsecs(1000), TimeVal::fromMsecs(3000), 0.2);
      m.commit();
    }
    REQUIRE(box);

    auto inspect = [&](QWidget& window) {
      auto wl = new QVBoxLayout{&window};
      auto widgets
          = ctx.interfaces<Inspector::InspectorWidgetList>().make(dc, {box}, &window);
      REQUIRE(!widgets.empty());
      for(auto w : widgets)
        wl->addWidget(w);
      window.resize(360, 640);
      window.show();
      settle();
    };

    // A rigid interval has no Minimum nor Maximum, and no room left for them
    if(!box->duration.isRigid())
      CommandDispatcher<>{dc.commandStack}.submit<Scenario::Command::SetRigidity>(
          *box, true);
    REQUIRE(box->duration.isRigid());
    QWidget window;
    inspect(window);
    auto dur = labelWithText(window, "Duration");
    auto after = labelWithText(window, "Quantization");
    REQUIRE(dur);
    REQUIRE(after);
    REQUIRE(dur->parentWidget() == after->parentWidget());
    auto form = qobject_cast<QFormLayout*>(dur->parentWidget()->layout());
    REQUIRE(form);
    shot(window, "interval-inspector-rigid");
    CHECK(gapBetweenRows(*form, dur, after) <= form->verticalSpacing() + 3);
    CHECK(!labelWithText(window, "Minimum"));

    // They come between when it stops being rigid, and go away again on undo
    CommandDispatcher<>{dc.commandStack}.submit<Scenario::Command::SetRigidity>(
        *box, false);
    settle();
    shot(window, "interval-inspector-flexible");
    auto max = labelWithText(window, "Maximum");
    REQUIRE(labelWithText(window, "Minimum"));
    REQUIRE(max);
    CHECK(gapBetweenRows(*form, max, after) <= form->verticalSpacing() + 3);
    CHECK(gapBetweenRows(*form, dur, after) > max->height());
    doc->commandStack().undo();
    settle();
    CHECK(gapBetweenRows(*form, dur, after) <= form->verticalSpacing() + 3);

    // A process inspector, for comparison
    if(auto* merger = score::test::add_process(*doc, mergerUuid, {}))
    {
      QWidget window;
      auto wl = new QVBoxLayout{&window};
      for(auto w : ctx.interfaces<Inspector::InspectorWidgetList>().make(dc, {merger}, &window))
        wl->addWidget(w);
      window.resize(360, 640);
      window.show();
      settle();
      shot(window, "process-inspector-merger");
    }
  });
}

TEST_CASE("texture input settings are in a drawer", "[integration][inspector][gfx]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* p = score::test::add_process(*doc, isfUuid, {});
    if(!p)
      SKIP("the gfx plug-in is not built");
    REQUIRE(!p->inlets().empty());
    REQUIRE(p->inlets().front()->type() == Process::PortType::Texture);

    QWidget window;
    auto list = new Process::PortListWidget{*p, doc->context(), &window};
    window.show();
    settle();

    auto drawers = list->findChildren<QWidget*>("PortDrawer");
    QWidget* drawer{};
    for(auto d : drawers)
      if(d->findChild<QComboBox*>() && d->findChildren<QComboBox*>().size() >= 4)
        drawer = d;
    REQUIRE(drawer);

    // Everything is left to the shader: the drawer starts closed
    CHECK(!drawer->isVisibleTo(list));

    // The arrow in the row of the port opens it
    score::ArrowButton* button{};
    for(auto b : list->findChildren<score::ArrowButton*>("PortDrawerButton"))
      if(b->isVisibleTo(list) && !button)
        button = b;
    REQUIRE(button);
    button->click();
    CHECK(drawer->isVisibleTo(list));
    button->click();
    CHECK(!drawer->isVisibleTo(list));
  });
}

TEST_CASE("the From line of a control lists what sets it", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* a = score::test::add_process(*doc, lfoUuid, {});
    auto* b = score::test::add_process(*doc, lfoUuid, {});
    if(!a || !b)
      SKIP("the fx plug-in is not built");
    a->metadata().setName("Source");

    Process::Port* out{};
    for(auto o : a->outlets())
      if(o->type() == Process::PortType::Message && !out)
        out = o;
    Process::ControlInlet* in{};
    for(auto i : b->inlets())
      if(auto c = qobject_cast<Process::ControlInlet*>(i); c && !in)
        in = c;
    REQUIRE(out);
    REQUIRE(in);

    QWidget window;
    auto lay = new Inspector::Layout{&window};
    Process::PortWidgetSetup::setupInInspector(*in, doc->context(), *lay, &window);
    window.resize(700, 400);
    window.show();
    settle();

    auto from = window.findChild<QComboBox*>("From");
    REQUIRE(from);
    CHECK(!from->isVisibleTo(&window));
    from->showPopup();
    CHECK(visible<QWidget>(window, "PortCables").empty());

    auto& c = cable(*doc, *out, *in);
    settle();
    CHECK(from->isVisibleTo(&window));
    CHECK(from->currentText() == "Source: " + out->visualName());
    CHECK(visible<QLabel>(window, "PortCable").empty());
    from->showPopup();
    CHECK(visible<QWidget>(window, "PortCables").size() == 1);
    CHECK(visible<QLabel>(window, "PortCable").size() == 1);

    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Process::ChangePortAddress{*in, someAddress});
    settle();
    CHECK(from->currentText() == "Source: " + out->visualName() + ", address");

    const auto boxes = [&] { return visible<QCheckBox>(window, "SourceEnabled"); };
    REQUIRE(boxes().size() == 2);
    CHECK(boxes()[0]->isChecked());
    CHECK(boxes()[1]->isChecked());

    const int before = doc->commandStack().currentIndex();
    boxes()[0]->click();
    settle();
    CHECK(!c.enabled());
    CHECK(doc->commandStack().currentIndex() == before + 1);
    CHECK(from->currentText() == someAddress.toString());
    boxes()[1]->click();
    settle();
    CHECK(in->addressUse() == Process::AddressUse::Off);
    CHECK(in->address().isSet());
    CHECK(doc->commandStack().currentIndex() == before + 2);
    CHECK(from->currentText() == "Set by hand");
    // Still listed, to be turned on again
    REQUIRE(boxes().size() == 2);
    CHECK(!boxes()[0]->isChecked());
    CHECK(!boxes()[1]->isChecked());

    doc->commandStack().undo();
    doc->commandStack().undo();
    settle();
    CHECK(boxes()[0]->isChecked());
    CHECK(boxes()[1]->isChecked());
    CHECK(from->currentText() == "Source: " + out->visualName() + ", address");
    from->showPopup();
    CHECK(visible<QWidget>(window, "PortCables").empty());
  });
}

TEST_CASE("a check box publishes a control under its script name", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* p = score::test::add_process(*doc, lfoUuid, {});
    if(!p)
      SKIP("the fx plug-in is not built");
    Process::ControlInlet* in{};
    for(auto i : p->inlets())
      if(auto c = qobject_cast<Process::ControlInlet*>(i); c && !in)
        in = c;
    REQUIRE(in);
    const auto old = in->exposed();

    QWidget window;
    auto lay = new Inspector::Layout{&window};
    Process::PortWidgetSetup::setupInInspector(*in, doc->context(), *lay, &window);
    window.show();
    settle();
    auto name = window.findChild<QLineEdit*>("ScriptName");
    REQUIRE(name);
    auto box = name->parentWidget()->findChild<QCheckBox*>();
    REQUIRE(box);
    CHECK(box->toolTip().contains("Publish"));
    CHECK_FALSE(box->isChecked());
    CHECK(name->text() == old);

    const int before = doc->commandStack().currentIndex();
    box->click();
    CHECK(in->scriptable());
    CHECK(in->exposed() == old);
    CHECK(doc->commandStack().currentIndex() == before + 1);
    name->setText("speed");
    Q_EMIT name->editingFinished();
    settle();
    CHECK(in->scriptable());
    CHECK(in->exposed() == "speed");
    CHECK(doc->commandStack().currentIndex() == before + 2);

    doc->commandStack().undo();
    CHECK(name->text() == old);
    CHECK(box->isChecked());
    doc->commandStack().undo();
    CHECK_FALSE(in->scriptable());
    CHECK_FALSE(box->isChecked());
    CHECK(doc->commandStack().currentIndex() == before);

    // With its process, whatever the box says
    CommandDispatcher<>{doc->context().commandStack}
        .submit<Process::SetProcessScriptable>(*p, true);
    CHECK(box->isChecked());
    CHECK_FALSE(box->isEnabled());
  });
}

TEST_CASE("a texture input lists its cables once", "[integration][inspector][gfx]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* a = score::test::add_process(*doc, isfUuid, {});
    auto* b = score::test::add_process(*doc, isfUuid, {});
    if(!a || !b)
      SKIP("the gfx plug-in is not built");
    a->metadata().setName("Source");

    Process::Port* out{};
    for(auto o : a->outlets())
      if(o->type() == Process::PortType::Texture && !out)
        out = o;
    auto* in = b->inlets().front();
    REQUIRE(out);
    REQUIRE(in->type() == Process::PortType::Texture);
    cable(*doc, *out, *in);

    QWidget window;
    auto list = new Process::PortListWidget{*b, doc->context(), &window};
    window.show();
    settle();
    CHECK(visible<QLabel>(*list, "PortCable").empty());
    openSources(*list);
    settle();
    auto rows = visible<QLabel>(*list, "PortCable");
    REQUIRE(rows.size() == 1);
    CHECK(rows.front()->text().contains("Source"));
  });
}

// Some older documents saved texture and geometry ports with no name at all:
// the inspector names them as their node does.
#if __has_include(<JS/Commands/EditScript.hpp>)
TEST_CASE("a script edit can remove every port of the process shown", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* js = qobject_cast<JS::ProcessModel*>(
        score::test::add_process(*doc, jsUuid, {}));
    if(!js)
      SKIP("the JS plug-in is not built");
    CommandDispatcher<> disp{doc->context().commandStack};
    auto edit = [&](const char* ports) {
      disp.submit(new JS::EditScript{
          *js,
          JS::QmlSource{
              QStringLiteral("import QtQuick\nimport Score 1.0\nScript { %1 }")
                  .arg(QString::fromLatin1(ports)),
              {}},
          doc->context()});
      settle();
    };
    edit("ValueInlet { objectName: \"a\" } ValueOutlet { objectName: \"b\" }");
    REQUIRE(js->inlets().size() == 1);
    REQUIRE(js->outlets().size() == 1);

    QWidget window;
    Process::PortListWidget list{*js, doc->context(), &window};
    window.show();
    settle();
    auto sections = [&] {
      return list.findChildren<Inspector::Section*>(QString{}, Qt::FindDirectChildrenOnly)
          .size();
    };
    CHECK(sections() == 2);

    edit("");
    REQUIRE(js->inlets().empty());
    REQUIRE(js->outlets().empty());
    CHECK(sections() == 0);

    edit("ValueInlet { objectName: \"a\" }");
    CHECK(sections() == 1);
    doc->commandStack().undo();
    doc->commandStack().undo();
    CHECK(sections() == 2);
  });
}
#endif

TEST_CASE("a port saved without a name is labelled as its node shows it", "[integration][inspector][gfx]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* p = score::test::add_process(*doc, isfUuid, {});
    if(!p)
      SKIP("the gfx plug-in is not built");
    auto& tex = *p->inlets().front();
    REQUIRE(tex.type() == Process::PortType::Texture);
    const auto procId = p->id();

    // The same document, with the name of that port taken out of the file
    QByteArray json = score::test::save_as_json(*doc);
    for(const QString& key : {QStringLiteral("Custom"), QStringLiteral("Exposed")})
    {
      const QString value = key == QStringLiteral("Custom") ? tex.name() : tex.exposed();
      const QByteArray field
          = QStringLiteral("\"%1\":\"%2\",").arg(key, value).toUtf8();
      REQUIRE(json.contains(field));
      json.replace(field, QByteArray{});
    }
    auto& delegates = ctx.interfaces<score::DocumentDelegateList>();
    auto* reloaded = ctx.docManager.loadDocument(
        ctx, QStringLiteral("unnamed"), json, JSONObject::type(), *delegates.begin());
    REQUIRE(reloaded);
    settle();

    Process::ProcessModel* proc{};
    for(auto* candidate : reloaded->findChildren<Process::ProcessModel*>())
      if(candidate->id() == procId && candidate->concreteKey() == p->concreteKey())
        proc = candidate;
    REQUIRE(proc);
    REQUIRE(proc->inlets().front()->visualName().isEmpty());
    CHECK(Process::displayName(*proc->inlets().front()) == QStringLiteral("Texture In"));

    QWidget window;
    auto list = new Process::PortListWidget{*proc, reloaded->context(), &window};
    window.show();
    settle();

    bool labelled = false;
    for(auto* l : list->findChildren<QLabel*>())
      labelled |= l->text() == QStringLiteral("Texture In") && l->isVisibleTo(list);
    CHECK(labelled);
  });
}

namespace
{
//! Fills every channel of an audio outlet with ones, as a node would before
//! the graph post-processes the outlet.
void fillOnes(ossia::audio_outlet& port)
{
  auto& data = port.data;
  data.set_channels(2);
  for(std::size_t c = 0; c < data.channels(); c++)
    data.channel(c).assign(16, 1.);
}

bool allEqual(const ossia::audio_outlet& port, double v)
{
  for(std::size_t c = 0; c < port.data.channels(); c++)
    for(double s : port.data.channel(c))
      if(s != v)
        return false;
  return port.data.channels() > 0;
}

//! Plays one buffer in which the gain must go in a straight line from `from` to
//! `to`, reached on the last frame.
void checkRampBuffer(ossia::audio_outlet& port, double from, double to)
{
  fillOnes(port);
  port.post_process();
  REQUIRE(port.data.channels() == 2);
  for(std::size_t c = 0; c < port.data.channels(); c++)
  {
    const auto& chan = port.data.channel(c);
    REQUIRE(chan.size() == 16);
    for(std::size_t i = 0; i < chan.size(); i++)
      CHECK(chan[i] == from + (to - from) * double(i + 1) / 16.);
  }
}

//! Runs the pending execution commands and says how many there were
int drain(Execution::DocumentPlugin& plug)
{
  int n = 0;
  ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
  Execution::ExecutionCommand cmd;
  while(plug.context().executionQueue.try_dequeue(cmd))
  {
    cmd();
    n++;
  }
  ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  return n;
}
}

TEST_CASE("the gain of a process output is applied by the engine", "[integration][exec]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* a = score::test::add_process(*doc, mergerUuid, {});
    if(!a)
      SKIP("the media plug-in is not built");
    auto& out = *qobject_cast<Process::AudioOutlet*>(a->outlets().front());
    CommandDispatcher<>{doc->context().commandStack}.submit<Process::SetGain>(out, 0.25);

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, score::test::base_interval(*doc));
    score::test::run_exec(plug);
    REQUIRE(plug.baseScenario());
    auto& procs = plug.baseScenario()->baseInterval().processes();
    auto it = procs.find(a->id());
    REQUIRE(it != procs.end());
    REQUIRE(it->second->node);
    auto root = it->second->node->root_outputs().front();
    REQUIRE(root->which() == ossia::audio_port::which);
    auto& exec = *static_cast<ossia::audio_outlet*>(root);
    CHECK(exec.gain == 0.25);

    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    fillOnes(exec);
    exec.post_process();
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    CHECK(allEqual(exec, 0.25));

    // Follows the model while playing, undo included
    CommandDispatcher<>{doc->context().commandStack}.submit<Process::SetGain>(out, 0.5);
    score::test::run_exec(plug);
    CHECK(exec.gain == 0.5);
    checkRampBuffer(exec, 0.25, 0.5);
    fillOnes(exec);
    exec.post_process();
    CHECK(allEqual(exec, 0.5));
    doc->commandStack().undo();
    score::test::run_exec(plug);
    CHECK(exec.gain == 0.25);
    checkRampBuffer(exec, 0.5, 0.25);

    // A value reaching the Gain port, from a cable or an automation, sets the
    // gain while it plays without editing the model
    auto& setup = plug.context().setup;
    auto gainIn = setup.inlets.find(out.gainInlet.get());
    REQUIRE(gainIn != setup.inlets.end());
    CHECK(gainIn->second.second == &exec.gain_inlet);
    exec.gain_inlet.data.write_value(0.125f, 0);
    checkRampBuffer(exec, 0.25, 0.125);
    // Held once the message is gone
    exec.gain_inlet.data.clear();
    fillOnes(exec);
    exec.post_process();
    CHECK(allEqual(exec, 0.125));
    CHECK(out.gain() == 0.25);

    // The next edit of the trim takes over again
    CommandDispatcher<>{doc->context().commandStack}.submit<Process::SetGain>(out, 1.);
    score::test::run_exec(plug);
    checkRampBuffer(exec, 0.125, 1.);
    fillOnes(exec);
    exec.post_process();
    CHECK(allEqual(exec, 1.));
  });
}

TEST_CASE("the upmix of a process output is applied by the engine", "[integration][exec]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* a = score::test::add_process(*doc, mergerUuid, {});
    if(!a)
      SKIP("the media plug-in is not built");
    auto& out = *qobject_cast<Process::AudioOutlet*>(a->outlets().front());
    out.setUpmix(1, 2);

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, score::test::base_interval(*doc));
    score::test::run_exec(plug);
    REQUIRE(plug.baseScenario());
    auto& procs = plug.baseScenario()->baseInterval().processes();
    auto it = procs.find(a->id());
    REQUIRE(it != procs.end());
    REQUIRE(it->second->node);
    auto root = it->second->node->root_outputs().front();
    REQUIRE(root->which() == ossia::audio_port::which);
    auto& exec = *static_cast<ossia::audio_outlet*>(root);

    const std::vector<double> mono{0.5, -0.25, 1., 0.125};
    const std::vector<double> silence(mono.size(), 0.);
    const auto play = [&] {
      exec.data.set_channels(1);
      exec.data.channel(0).assign(mono.begin(), mono.end());
      exec.post_process();
    };
    const auto carries = [&](std::size_t c, const std::vector<double>& samples) {
      return std::ranges::equal(exec.data.channel(c), samples);
    };

    play();
    REQUIRE(exec.data.channels() == 2);
    CHECK(carries(0, mono));
    CHECK(carries(1, mono));

    // Both values reach the engine in one command
    drain(plug);
    CommandDispatcher<>{doc->context().commandStack}.submit<Process::SetUpmix>(out, 2, 4);
    CHECK(drain(plug) == 1);
    play();
    REQUIRE(exec.data.channels() == 4);
    CHECK(carries(0, mono));
    for(std::size_t c = 1; c < 4; c++)
      CHECK(carries(c, silence));

    doc->commandStack().undo();
    CHECK(drain(plug) == 1);
    play();
    REQUIRE(exec.data.channels() == 2);
    CHECK(carries(1, mono));
  });
}

TEST_CASE("the gain of an interval output is applied by the engine", "[integration][exec]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = score::test::base_interval(*doc);
    REQUIRE(itv.outlet);
    auto& out = *itv.outlet;
    CommandDispatcher<>{doc->context().commandStack}.submit<Process::SetGain>(out, 0.25);

    auto& plug = doc->context().plugin<Execution::DocumentPlugin>();
    plug.reload(true, itv);
    score::test::run_exec(plug);
    REQUIRE(plug.baseScenario());
    auto& ossia_itv = plug.baseScenario()->baseInterval().OSSIAInterval();
    REQUIRE(ossia_itv);
    auto& exec = static_cast<ossia::nodes::interval*>(ossia_itv->node.get())->audio_out;
    CHECK(exec.gain == 0.25);

    // One registration follows the model: a single command per change
    drain(plug);
    CommandDispatcher<>{doc->context().commandStack}.submit<Process::SetGain>(out, 0.5);
    CHECK(drain(plug) == 1);
    CHECK(exec.gain == 0.5);
    doc->commandStack().undo();
    score::test::run_exec(plug);
    CHECK(exec.gain == 0.25);
  });
}

TEST_CASE(
    "the inspector shows and writes a control in its own scale", "[integration][inspector]")
{
  struct Case
  {
    const char* process;
    QString control;
    double typed;
  };
  const auto c = GENERATE(
      // Scaled by its process
      Case{"8e768065-4c9b-4cb2-aee3-e48a605b05de", "Cutoff", 1200.},
      // Logarithmic
      Case{"bf603921-5a48-4aa5-9bc1-48a762be6467", "Freq (1e/LP)", 30.},
      // Linear
      Case{"bf603921-5a48-4aa5-9bc1-48a762be6467", "Amount", 0.25});
  CAPTURE(c.control.toStdString());
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* process = score::test::add_process(*doc, QString::fromLatin1(c.process), {});
    if(!process)
      SKIP("not in this build");
    auto& port = score::test::control_named(*process, c.control);

    auto factory = ctx.interfaces<Process::PortFactoryList>().get(port.concreteKey());
    REQUIRE(factory);
    QWidget window;
    Inspector::Layout lay{&window};
    factory->setupInletInspector(port, doc->context(), &window, lay, &window);
    auto sliders = window.findChildren<score::DoubleSlider*>();
    REQUIRE(sliders.size() == 1);
    auto& slider = *sliders.front();

    const auto value = [&] { return ossia::convert<double>(port.value()); };
    const auto approxValue = [](double v) { return Catch::Approx(v).epsilon(1e-3); };
    const double initial = value();
    CHECK(slider.map(slider.value()) == approxValue(initial));

    // Typed
    slider.createPopup(QPoint{0, 0});
    QDoubleSpinBox* spin{};
    for(auto w : QApplication::topLevelWidgets())
      if(auto sb = qobject_cast<QDoubleSpinBox*>(w); sb && sb->isVisible())
        spin = sb;
    REQUIRE(spin);
    CHECK(spin->value() == approxValue(initial));
    spin->setValue(c.typed);
    Q_EMIT spin->editingFinished();
    CHECK(value() == approxValue(c.typed));
    CHECK(slider.map(slider.value()) == approxValue(c.typed));

    // Back to its default
    QMouseEvent dbl{
        QEvent::MouseButtonDblClick, QPointF{2., 2.}, QPointF{2., 2.}, Qt::LeftButton,
        Qt::LeftButton, Qt::NoModifier};
    QApplication::sendEvent(&slider, &dbl);
    CHECK(value() == approxValue(ossia::convert<double>(port.init())));
    settle();
  });
}

TEST_CASE(
    "the details of an audio output are open while it is propagated",
    "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* a = score::test::add_process(*doc, mergerUuid, {});
    if(!a)
      SKIP("the media plug-in is not built");
    auto& out = *qobject_cast<Process::AudioOutlet*>(a->outlets().front());

    auto isOpen = [&] {
      QWidget window;
      auto list = new Process::PortListWidget{*a, doc->context(), &window};
      window.show();
      settle();
      auto checks = list->findChildren<QCheckBox*>("Propagate");
      REQUIRE(checks.size() == 1);
      // The gain is there in either case
      REQUIRE(visible<score::DoubleSlider>(*list, "Gain").size() == 1);
      return checks.front()->isVisibleTo(list);
    };
    out.setPropagate(true);
    CHECK(isOpen());
    out.setPropagate(false);
    CHECK(!isOpen());
    // What is used is not hidden
    out.setAddress(someAddress);
    CHECK(isOpen());
  });
}

namespace
{
//! In the row, whose text can be longer than the popup is wide
QPoint placeOf(const QAbstractItemView& view, int row)
{
  const auto r = view.visualRect(view.model()->index(row, 0));
  return {r.left() + 8, r.center().y()};
}

void clickItem(QComboBox& combo, int row)
{
  combo.showPopup();
  settle();
  auto& view = *combo.view();
  const auto at = placeOf(view, row);
  score::test::mouseEvent(
      *view.viewport(), QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton, {});
  score::test::mouseClick(*view.viewport(), at);
  settle();
}

//! The action is the last item: neither the wheel, the keyboard nor hovering get to it.
template <typename F>
void onlyAClickRunsTheAction(QComboBox& combo, F untouched)
{
  const int last = combo.count() - 1;
  const QPointF at = combo.rect().center();
  for(int i = 0; i < 6; i++)
  {
    QWheelEvent wheel{at, combo.mapToGlobal(at), {}, {0, -120}, Qt::NoButton, {},
                      Qt::NoScrollPhase, false};
    QApplication::sendEvent(&combo, &wheel);
    CHECK(combo.currentIndex() != last);
    CHECK(untouched());
  }
  const auto press = [](QWidget& w, int key) {
    for(auto type : {QEvent::KeyPress, QEvent::KeyRelease})
    {
      QKeyEvent ev{type, key, Qt::NoModifier};
      QApplication::sendEvent(&w, &ev);
    }
    settle();
  };
  for(int key : {Qt::Key_Down, Qt::Key_Down, Qt::Key_PageDown, Qt::Key_Down})
  {
    press(combo, key);
    CHECK(combo.currentIndex() != last);
    CHECK(untouched());
  }

  combo.showPopup();
  settle();
  auto& view = *combo.view();
  score::test::mouseEvent(
      *view.viewport(), QEvent::MouseMove,
      placeOf(view, last), Qt::NoButton, Qt::NoButton, {});
  settle();
  CHECK(untouched());
  view.setCurrentIndex(view.model()->index(last, 0));
  press(view, Qt::Key_Return);
  CHECK_FALSE(view.isVisible());
  CHECK(untouched());

  Q_EMIT combo.activated(last);
  settle();
  CHECK(untouched());
}
}

TEST_CASE("a MIDI port gets a device from its list of addresses", "[integration][inspector][midi]")
{
  const bool input = GENERATE(true, false);
  CAPTURE(input);
  score::test::run_in_gui_app([=](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* p = score::test::add_process(*doc, midiPortsUuid, {});
    REQUIRE(p);
    const auto isMidi = [](auto* port) { return port->type() == Process::PortType::Midi; };
    Process::Port* port{};
    if(input)
    {
      if(const auto it = ossia::find_if(p->inlets(), isMidi); it != p->inlets().end())
        port = *it;
    }
    else if(const auto it = ossia::find_if(p->outlets(), isMidi); it != p->outlets().end())
      port = *it;
    REQUIRE(port);

    QWidget window;
    auto lay = new Inspector::Layout{&window};
    Process::PortWidgetSetup::setupInInspector(*port, doc->context(), *lay, &window);
    window.show();
    settle();
    auto combo = window.findChild<Process::PortAddressComboBox*>();
    REQUIRE(combo);
    const int last = combo->count() - 1;
    REQUIRE(combo->itemText(last).contains("MIDI"));

    const int index = doc->commandStack().currentIndex();
    const auto dialog = [&] {
      return window.findChild<QDialog*>(QStringLiteral("DeviceEditDialog"));
    };
    onlyAClickRunsTheAction(*combo, [&] {
      return !dialog() && doc->commandStack().currentIndex() == index;
    });
    clickItem(*combo, last);
    REQUIRE(dialog());
    CHECK(doc->commandStack().currentIndex() == index);
    dialog()->reject();
    settle();
    CHECK(!dialog());
    CHECK(doc->commandStack().currentIndex() == index);

    clickItem(*combo, last);
    REQUIRE(dialog());
    dialog()->accept();
    settle();
    CHECK(doc->commandStack().currentIndex() == index + 1);
    CHECK(port->address().isSet());
    CHECK(combo->address() == port->address());
    doc->commandStack().undo();
    settle();
    CHECK(!port->address().isSet());
    CHECK(combo->count() == last + 1);
  });
}

TEST_CASE("a texture output gets a window from its list of addresses", "[integration][inspector][gfx]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* p = score::test::add_process(*doc, isfUuid, {});
    if(!p)
      SKIP("the gfx plug-in is not built");
    REQUIRE(!p->outlets().empty());
    auto& out = *p->outlets().front();
    REQUIRE(out.type() == Process::PortType::Texture);

    QWidget window;
    auto lay = new Inspector::Layout{&window};
    Process::PortWidgetSetup::setupInInspector(out, doc->context(), *lay, &window);
    window.show();
    settle();
    auto combo = window.findChild<Process::PortAddressComboBox*>();
    REQUIRE(combo);
    REQUIRE(combo->count() == 3);
    CHECK(combo->itemText(0) == "None");
    CHECK(combo->itemText(1) == "Add a window");
    CHECK(combo->itemText(2) == "Add the background window");
    CHECK(combo->currentText().isEmpty());

    const auto choose = [&](int i) {
      combo->setCurrentIndex(i);
      Q_EMIT combo->activated(i);
      settle();
    };
    const int index = doc->commandStack().currentIndex();
    onlyAClickRunsTheAction(*combo, [&] {
      return doc->commandStack().currentIndex() == index && !out.address().isSet();
    });
    clickItem(*combo, 1);
    CHECK(doc->commandStack().currentIndex() == index + 1);
    CHECK(out.address().toString() == "Window:/");
    CHECK(combo->address() == out.address());
    REQUIRE(combo->count() == 4);
    CHECK(combo->itemText(1) == "Window:/");

    choose(0);
    CHECK(!out.address().isSet());
    CHECK(combo->currentText().isEmpty());
    doc->commandStack().undo();
    CHECK(out.address().toString() == "Window:/");
    doc->commandStack().undo();
    settle();
    CHECK(!out.address().isSet());
    CHECK(combo->count() == 3);

    // The background window, once
    clickItem(*combo, 2);
    CHECK(doc->commandStack().currentIndex() == index + 1);
    CHECK(out.address().toString() == "Background:/");
    REQUIRE(combo->count() == 3);
    CHECK(combo->itemText(1) == "Background:/");
    CHECK(combo->itemText(2) == "Add a window");
    onlyAClickRunsTheAction(
        *combo, [&] { return doc->commandStack().currentIndex() == index + 1; });
    doc->commandStack().undo();
    settle();
    CHECK(combo->count() == 3);
    CHECK(combo->itemText(2) == "Add the background window");
  });
}

TEST_CASE("the From line fits, and says what checking does", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* a = score::test::add_process(*doc, lfoUuid, {});
    auto* b = score::test::add_process(*doc, lfoUuid, {});
    auto* mix = score::test::add_process(*doc, mergerUuid, {});
    if(!a || !b || !mix)
      SKIP("the plug-ins are not built");
    a->metadata().setName("A source with quite a long name");

    const auto out = *ossia::find_if(
        a->outlets(), [](auto o) { return o->type() == Process::PortType::Message; });
    Process::ControlInlet* control{};
    for(auto i : b->inlets())
      if(auto c = qobject_cast<Process::ControlInlet*>(i); c && !control)
        control = c;
    REQUIRE(control);
    cable(*doc, *out, *control);
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Process::ChangePortAddress{*control, someAddress});

    const auto from = [&](const Process::Inlet& in, QWidget& window) {
      auto lay = new Inspector::Layout{&window};
      Process::PortWidgetSetup::setupInInspector(in, doc->context(), *lay, &window);
      window.show();
      settle();
      auto res = window.findChild<QComboBox*>("From");
      REQUIRE(res);
      return res;
    };
    {
      QWidget window;
      const auto line = from(*control, window);
      window.resize(700, 300);
      settle();
      CHECK(line->currentText().startsWith("A source with quite a long name: "));
      CHECK(line->currentText().endsWith(", address"));
      CHECK(line->toolTip().contains("most recent value wins"));
      CHECK(line->toolTip().contains("by hand"));

      // The name is cut, not the number of sources.
      window.resize(260, 300);
      settle();
      INFO(line->currentText().toStdString() << " in " << line->width());
      CHECK((line->currentText().endsWith(", address") || line->currentText() == "2 sources"));
      CHECK(line->toolTip().startsWith("A source with quite a long name: "));
    }

    const auto audio = ossia::find_if(
        mix->inlets(), [](auto i) { return i->type() == Process::PortType::Audio; });
    REQUIRE(audio != mix->inlets().end());
    {
      QWidget window;
      const auto line = from(**audio, window);
      CHECK(line->toolTip().contains("mixed"));
      CHECK_FALSE(line->toolTip().contains("by hand"));
      CHECK_FALSE(line->toolTip().contains("wins"));
    }
    Process::MidiInlet midi{"In", Id<Process::Port>{1000}, b};
    {
      QWidget window;
      const auto line = from(midi, window);
      CHECK(line->toolTip().contains("notes"));
      CHECK_FALSE(line->toolTip().contains("by hand"));
      CHECK_FALSE(line->toolTip().contains("wins"));
    }
  });
}

TEST_CASE("long names fit in a narrow panel", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto* from = score::test::add_process(*doc, mergerUuid, {});
    auto* to = score::test::add_process(*doc, mergerUuid, {});
    if(!from || !to)
      SKIP("the media plug-in is not built");
    const auto name = GENERATE(
        QStringLiteral("Effect sequencer of the second part with quite a long name"),
        QStringLiteral("effect_sequencer_of_the_second_part_with_quite_a_long_name"));
    cable(*doc, *from->outlets().front(), *to->inlets().front());

    const bool titled = GENERATE(false, true);
    for(auto [process, other] : {std::pair{from, to}, std::pair{to, from}})
    {
      process->metadata().setName(titled ? name : QStringLiteral("Short"));
      other->metadata().setName(name);
      QWidget window;
      auto wl = new QVBoxLayout{&window};
      const auto widgets
          = ctx.interfaces<Inspector::InspectorWidgetList>().make(dc, {process}, &window);
      REQUIRE(!widgets.empty());
      for(auto w : widgets)
        wl->addWidget(w);
      window.resize(260, 640);
      window.show();
      openSources(window);
      settle();
      CHECK(window.width() == 260);

      const auto rows = visible<QLabel>(window, "PortCable");
      REQUIRE(rows.size() == 1);
      const auto row = rows.front();
      CHECK(row->text().contains("<a href=\"owner\">"));
      CHECK(row->toolTip().startsWith(other->metadata().getName() + ": "));
      CHECK(row->height() >= row->heightForWidth(row->width()));
      if(name.contains(' '))
        CHECK(row->height() >= 2 * row->fontMetrics().height());

      for(auto w : visible<QWidget>(window, {}))
      {
        INFO(w->metaObject()->className() << " " << w->objectName().toStdString());
        CHECK(w->mapTo(&window, QPoint{w->width(), 0}).x() <= window.width());
      }
    }
  });
}
