// The fields and buttons of the inspectors show what is in the score after a
// change made elsewhere, act on the object they are shown for, and make no undo
// step for a value left as it was.
#include <Curve/CurveModel.hpp>
#include <Curve/Point/CurvePointModel.hpp>

#include <Device/Address/AddressSettings.hpp>

#include <Process/Dataflow/AddressAccessorEditWidget.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>
#include <Process/TimeValue.hpp>

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/SetMaxDuration.hpp>
#include <Scenario/Commands/Interval/SetMinDuration.hpp>
#include <Scenario/Commands/Interval/SetRigidity.hpp>
#include <Scenario/Commands/Metadata/ChangeElementLabel.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateState.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateTimeSync_Event_State.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateEvent_State.hpp>
#include <Scenario/Commands/Scenario/Merge/MergeEvents.hpp>
#include <Scenario/Commands/Signature/SignatureCommands.hpp>
#include <Scenario/Commands/State/AddMessagesToState.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Mapping/MappingModel.hpp>
#include <State/Expression.hpp>

#include <Automation/AutomationModel.hpp>
#include <Inspector/InspectorWidgetList.hpp>
#include <Inspector/ObjectLink.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/Skin.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/widgets/FormColumns.hpp>
#include <score/widgets/InlineEdit.hpp>
#include <score/widgets/InspectorSection.hpp>
#include <score/widgets/QuantificationWidget.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/network/domain/domain.hpp>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFocusEvent>
#include <QFormLayout>
#include <QHeaderView>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QStyle>
#include <QStyleOptionSpinBox>
#include <QTreeView>
#include <QLabel>
#include <QLineEdit>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTextEdit>
#include <QToolButton>
#include <QVBoxLayout>

#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

using Catch::Approx;

namespace
{
void press(QWidget& w, int key)
{
  QKeyEvent e{QEvent::KeyPress, key, Qt::NoModifier};
  QApplication::sendEvent(&w, &e);
}

//! The focus goes to another field
void leave(QWidget& w)
{
  QFocusEvent e{QEvent::FocusOut, Qt::TabFocusReason};
  QApplication::sendEvent(&w, &e);
}

//! Opens the editor of a time as F2 does
score::InlineEdit* editTime(score::TimeSpinBox& time)
{
  press(time, Qt::Key_F2);
  auto* edit = time.findChild<score::InlineEdit*>();
  REQUIRE(edit);
  return edit;
}

//! Drags a time by its first number; the button is released by what this returns
auto drag(score::TimeSpinBox& field, std::initializer_list<int> moves)
{
  const auto send = [&field, pos = QPointF{10., field.height() / 2.}](
                        QEvent::Type type, double y, Qt::MouseButton b) {
    const QPointF to = pos + QPointF{0., y};
    QMouseEvent e{type, to, field.mapToGlobal(to), b, Qt::LeftButton, Qt::NoModifier};
    QApplication::sendEvent(&field, &e);
  };
  send(QEvent::MouseButtonPress, 0., Qt::LeftButton);
  for(const int y : moves)
    send(QEvent::MouseMove, y, Qt::NoButton);
  return [send, last = *(moves.end() - 1)](int further = 0) {
    send(QEvent::MouseButtonRelease, last + further, Qt::LeftButton);
    score::test::settle(3);
  };
}

//! A box from the start of the score, and its end
struct Fixture
{
  const score::GUIApplicationContext& app;
  score::Document& doc;
  Scenario::ProcessModel& scenario;
  Scenario::IntervalModel* interval{};
  Scenario::StateModel* end{};
  Scenario::EventModel* event{};
  Scenario::TimeSyncModel* sync{};
  QWidget window;

  explicit Fixture(const score::GUIApplicationContext& ctx)
      : app{ctx}
      , doc{*score::test::new_document(ctx)}
      , scenario{score::test::base_scenario(doc)}
  {
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
    auto& from = m.createState(scenario, scenario.startEvent().id(), 0.4);
    interval
        = &m.createIntervalAfter(scenario, from.id(), {TimeVal::fromMsecs(4000), 0.4});
    m.commit();
    end = &scenario.states.at(interval->endState());
    event = &scenario.events.at(end->eventId());
    sync = &scenario.timeSyncs.at(event->timeSync());
    new QVBoxLayout{&window};
    window.resize(360, 700);
  }

  int steps() const { return doc.commandStack().currentIndex(); }
  void undo()
  {
    doc.commandStack().undo();
    score::test::settle(3);
  }

  template <typename... T>
  void inspect(const T&... objects)
  {
    qDeleteAll(window.findChildren<QWidget*>(Qt::FindDirectChildrenOnly));
    const auto widgets
        = app.interfaces<Inspector::InspectorWidgetList>().make(
            doc.context(), {&objects...}, &window);
    REQUIRE(!widgets.empty());
    for(auto* w : widgets)
      window.layout()->addWidget(w);
    window.show();
    score::test::settle(3);
  }

  QToolButton* button(const QString& help) const
  {
    for(auto* b : window.findChildren<QToolButton*>())
      if(b->toolTip().startsWith(help))
        return b;
    FAIL("no button " << help.toStdString());
    return nullptr;
  }

  //! The check box beside the name of a row
  QCheckBox* box(const QString& text) const
  {
    for(auto* label : window.findChildren<Inspector::RowLabel*>())
      if(auto* b = qobject_cast<QCheckBox*>(label->control()); b && label->text() == text)
        return b;
    FAIL("no check box " << text.toStdString());
    return nullptr;
  }

  //! The field beside a label or a check box with that text
  template <typename T>
  T* field(const QString& text) const
  {
    for(auto* form : window.findChildren<QFormLayout*>())
      for(int i = 0; i < form->rowCount(); i++)
      {
        const auto* l = form->itemAt(i, QFormLayout::LabelRole);
        const auto* f = form->itemAt(i, QFormLayout::FieldRole);
        if(!l || !l->widget() || !f || !f->widget())
          continue;
        bool named = false;
        if(auto* label = qobject_cast<QLabel*>(l->widget()))
          named = label->text() == text;
        for(auto* c : l->widget()->findChildren<QCheckBox*>())
          named |= c->text() == text;
        for(auto* c : l->widget()->findChildren<QLabel*>())
          named |= c->text() == text;
        if(!named)
          continue;
        if(auto* w = qobject_cast<T*>(f->widget()))
          return w;
        if(auto* w = f->widget()->findChild<T*>())
          return w;
      }
    FAIL("no field " << text.toStdString());
    return nullptr;
  }
};
}

TEST_CASE(
    "The trigger and condition buttons act on the state shown", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    // Nothing has the focus, as after a click in another panel
    f.doc.focusManager().set(nullptr);
    f.inspect(*f.end);

    auto* condition = f.button("Condition");
    int n = f.steps();
    condition->click();
    CHECK(f.event->active());
    CHECK(f.steps() == n + 1);
    f.undo();
    CHECK(!f.event->active());
    CHECK(!condition->isChecked());

    auto* trigger = f.button("Trigger");
    trigger->click();
    CHECK(f.sync->active());
    CHECK(f.steps() == n + 1);
    // Its expression is the next thing to write
    CHECK(f.doc.context().selectionStack.currentSelection().contains(f.sync));
    CHECK(trigger->isChecked());
    trigger->click();
    CHECK(!f.sync->active());
    CHECK(f.steps() == n + 2);
    f.undo();
    CHECK(f.sync->active());
    CHECK(trigger->isChecked());
  });
}

TEST_CASE("A panel can outlive its object", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    // Made and undone in one pass of the event loop: what the panels do later
    // comes after the objects are gone
    std::vector<QPointer<QWidget>> panels;
    const auto& list = ctx.interfaces<Inspector::InspectorWidgetList>();
    for(const IdentifiedObjectAbstract* object :
        std::initializer_list<const IdentifiedObjectAbstract*>{
            f.interval, f.end, f.event, f.sync})
      for(auto* w : list.make(f.doc.context(), {object}, &f.window))
        panels.push_back(w);
    REQUIRE(panels.size() >= 4);

    const QPointer<Scenario::IntervalModel> interval{f.interval};
    f.doc.commandStack().undo();
    REQUIRE(!interval);
    for(const auto& panel : panels)
      REQUIRE(panel);

    score::test::settle(3);
    Q_EMIT score::Skin::instance().changed();
    for(const auto& panel : panels)
    {
      REQUIRE(panel);
      for(auto* line : panel->findChildren<QLineEdit*>("ObjectName"))
        leave(*line);
    }
    score::test::settle(3);
  });
}

TEST_CASE("Removing a trigger without a focused score", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    f.doc.focusManager().set(nullptr);
    score::SelectionDispatcher{f.doc.context().selectionStack}.select(*f.sync);
    const int n = f.steps();
    auto* action = ctx.actions.action<Actions::RemoveTrigger>().action();
    action->setEnabled(true);
    action->trigger();
    CHECK(f.steps() == n);

    auto* add = ctx.actions.action<Actions::AddTrigger>().action();
    add->setEnabled(true);
    add->trigger();
    REQUIRE(f.sync->active());
    CHECK(!f.interval->duration.isRigid());
    REQUIRE(f.steps() == n + 1);
    action->setEnabled(true);
    action->trigger();
    CHECK(!f.sync->active());
    CHECK(f.interval->duration.isRigid());
    REQUIRE(f.steps() == n + 2);

    f.undo();
    CHECK(f.sync->active());
    CHECK(!f.interval->duration.isRigid());
    f.undo();
    CHECK(!f.sync->active());
    CHECK(f.steps() == n);
    f.doc.commandStack().redo();
    CHECK(f.sync->active());
    f.doc.commandStack().redo();
    CHECK(!f.sync->active());
    CHECK(f.interval->duration.isRigid());
    CHECK(f.steps() == n + 2);
  });
}

TEST_CASE(
    "Split condition is for a state that shares its event", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    f.inspect(*f.end);
    auto* split = f.button("Split");
    CHECK(!split->isEnabled());

    CommandDispatcher<>{f.doc.context().commandStack}.submit(
        new Scenario::Command::CreateState{f.scenario, f.event->id(), 0.8});
    score::test::settle(3);
    CHECK(split->isEnabled());

    split->click();
    score::test::settle(3);
    REQUIRE(f.end->eventId() != f.event->id());
    CHECK(!split->isEnabled());

    // The buttons are now those of its new event
    f.button("Condition")->click();
    CHECK(f.scenario.events.at(f.end->eventId()).active());
    CHECK(!f.event->active());
  });
}

TEST_CASE("The durations shown are those of the interval", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto& dur = f.interval->duration;
    if(dur.isRigid())
      CommandDispatcher<>{f.doc.context().commandStack}.submit(
          new Scenario::Command::SetRigidity{*f.interval, false});
    f.inspect(*f.interval);

    auto* duration = f.field<score::TimeSpinBox>("Duration");
    CHECK(duration->time() == dur.defaultDuration());
    const TimeVal before = dur.defaultDuration();
    const int n = f.steps();
    duration->setTime(TimeVal::fromMsecs(6000));
    Q_EMIT duration->editingFinished();
    CHECK(dur.defaultDuration() == TimeVal::fromMsecs(6000));
    CHECK(f.steps() == n + 1);
    f.undo();
    CHECK(dur.defaultDuration() == before);
    CHECK(duration->time() == before);

    // The field of the minimum is there once it has one
    f.box("Minimum")->click();
    score::test::settle(3);
    REQUIRE(!dur.isMinNull());

    // Typed above the duration, the minimum is the duration
    auto* min = f.field<score::TimeSpinBox>("Minimum");
    const int m = f.steps();
    const TimeVal oldMin = dur.minDuration();
    const auto type = [](score::TimeSpinBox& field, const char* text) {
      auto* edit = editTime(field);
      edit->setText(text);
      press(*edit, Qt::Key_Return);
      score::test::settle(3);
    };
    type(*min, "30 . 0 . 0 . 00");
    CHECK(dur.minDuration() == before);
    CHECK(min->time() == before);
    CHECK(f.steps() == m + 1);
    // which it is already
    type(*min, "40 . 0 . 0 . 00");
    CHECK(f.steps() == m + 1);
    f.undo();
    CHECK(dur.minDuration() == oldMin);
    CHECK(min->time() == oldMin);

    // Dragged, it stops there for as long as the mouse is further
    type(*min, "0 . 1 . 0 . 00");
    const int d = f.steps();
    {
      const auto release = drag(*min, {-20, -60, -120, -200});
      CHECK(min->time() == before);
      CHECK(f.steps() == d);
      release();
      CHECK(dur.minDuration() == before);
      CHECK(f.steps() == d + 1);
      f.undo();
    }
    {
      const auto release = drag(*min, {-200, -300, -6});
      CHECK(min->time() < before);
      release();
      CHECK(dur.minDuration() == min->time());
      CHECK(f.steps() == d + 1);
    }

    // The maximum stops at the duration from above
    f.box("Maximum")->click();
    score::test::settle(3);
    REQUIRE(!dur.isMaxInfinite());
    auto* max = f.field<score::TimeSpinBox>("Maximum");
    type(*max, "10 . 0 . 0 . 00");
    CHECK(dur.maxDuration() > before);
    const int e = f.steps();
    {
      const auto release = drag(*max, {20, 60, 120, 200, 300});
      CHECK(max->time() == before);
      CHECK(f.steps() == e);
      release();
      CHECK(dur.maxDuration() == before);
      CHECK(f.steps() == e + 1);
    }
    f.undo();
    CHECK(dur.maxDuration() > before);
    type(*max, "0 . 0 . 1 . 00");
    CHECK(dur.maxDuration() == before);
    CHECK(f.steps() == e + 1);

    // They follow the duration
    type(*duration, "4 . 0 . 0 . 00");
    CHECK(dur.defaultDuration() == TimeVal::fromMsecs(8000));
    type(*min, "3 . 0 . 0 . 00");
    CHECK(dur.minDuration() == TimeVal::fromMsecs(6000));
  });
}

TEST_CASE("An object keeps its name when the field is emptied", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    f.inspect(*f.interval);
    QLineEdit* name{};
    for(auto* l : f.window.findChildren<QLineEdit*>())
      if(l->text() == f.interval->metadata().getName())
        name = l;
    REQUIRE(name);
    const auto before = f.interval->metadata().getName();
    const int n = f.steps();
    name->clear();
    Q_EMIT name->editingFinished();
    CHECK(f.interval->metadata().getName() == before);
    CHECK(name->text() == before);
    CHECK(f.steps() == n);
  });
}

TEST_CASE("The curve point fields follow the point", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto* autom = qobject_cast<Automation::ProcessModel*>(score::test::add_process(
        f.doc,
        QString::fromLatin1(score::uuids::toByteArray(
            Metadata<ConcreteKey_k, Automation::ProcessModel>::get().impl())),
        {}));
    REQUIRE(autom);
    REQUIRE(!autom->curve().points().empty());
    auto& point = *autom->curve().points().back();
    f.inspect(point);
    auto* value = f.field<QDoubleSpinBox>("Value");
    const double before = value->value();

    const int n = f.steps();
    value->setValue(0.25);
    press(*value, Qt::Key_Return);
    CHECK(point.pos().y() == Approx(0.25));
    CHECK(f.steps() == n + 1);
    f.undo();
    CHECK(value->value() == Approx(before));
    CHECK(f.steps() == n);

    // Leaving it as it is
    press(*value, Qt::Key_Return);
    CHECK(f.steps() == n);

    // The range of the automation is that of the field
    autom->setMax(10.);
    CHECK(value->maximum() == Approx(10.));
    CHECK(value->value() == Approx(point.pos().y() * 10.));

    // The time is that of the score: the last point is at the end
    auto* time = f.field<score::TimeSpinBox>("Time");
    CHECK(time->time() == autom->duration());
    Q_EMIT time->editingFinished();
    CHECK(f.steps() == n);

    // The text rounds a time that is between two cents: Return does not move it
    autom->setDuration(TimeVal::fromMsecs(4001));
    score::test::settle(3);
    const auto x = point.pos().x();
    press(*editTime(*time), Qt::Key_Return);
    CHECK(point.pos().x() == x);
    CHECK(f.steps() == n);

    // Too small for the point to move: the field shows where it is
    time->setTime(TimeVal{autom->duration().impl - 1000});
    Q_EMIT time->editingFinished();
    CHECK(point.pos().x() == x);
    CHECK(time->time() == autom->duration());
    CHECK(f.steps() == n);

    // Not past the point before it, nor on it
    score::test::settle(3);
    auto* edit = editTime(*time);
    edit->setText("0 . 0 . 0 . 00");
    press(*edit, Qt::Key_Return);
    const auto first = autom->curve().points().front()->pos().x();
    CHECK(point.pos().x() > first);
    CHECK(point.pos().x() < first + 0.001);
    REQUIRE(f.steps() == n + 1);
    score::test::settle(3);
    press(*editTime(*time), Qt::Key_Return);
    CHECK(f.steps() == n + 1);
    f.undo();
    CHECK(point.pos().x() == x);
    CHECK(time->time() == autom->duration());

    // No range: no value to give to the point
    const auto pos = point.pos();
    autom->setMin(10.);
    const int m = f.steps();
    CHECK(!value->isEnabled());
    press(*value, Qt::Key_Return);
    Q_EMIT value->valueChanged(value->value());
    CHECK(point.pos().y() == pos.y());
    CHECK(f.steps() == m);
  });
}

TEST_CASE("An arrow of the value of a curve point can be held", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto* autom = qobject_cast<Automation::ProcessModel*>(score::test::add_process(
        f.doc,
        QString::fromLatin1(score::uuids::toByteArray(
            Metadata<ConcreteKey_k, Automation::ProcessModel>::get().impl())),
        {}));
    REQUIRE(autom);
    // Not a round number in the field
    autom->setMax(0.1f);
    f.inspect(*autom->curve().points().back());
    auto* value = f.field<QDoubleSpinBox>("Value");
    value->setValue(0.05);

    QStyleOptionSpinBox opt;
    opt.initFrom(value);
    opt.subControls = QStyle::SC_All;
    const QPointF at = value->style()
                           ->subControlRect(
                               QStyle::CC_SpinBox, &opt, QStyle::SC_SpinBoxDown, value)
                           .center();
    const auto mouse = [&](QEvent::Type type, Qt::MouseButtons held) {
      QMouseEvent e{type,         at,  value->mapToGlobal(at), Qt::LeftButton, held,
                    Qt::NoModifier};
      QApplication::sendEvent(value, &e);
    };
    mouse(QEvent::MouseButtonPress, Qt::LeftButton);
    QElapsedTimer t;
    t.start();
    while(value->value() > 0.05 - 3.5 * value->singleStep() && t.elapsed() < 5000)
      QApplication::processEvents(QEventLoop::AllEvents, 10);
    mouse(QEvent::MouseButtonRelease, Qt::NoButton);
    CHECK(value->value() <= 0.05 - 3.5 * value->singleStep());
  });
}

TEST_CASE("Undoing the creation of the state shown", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    const int start = f.steps();
    auto* create = new Scenario::Command::CreateState{f.scenario, f.event->id(), 0.8};
    const auto id = create->createdState();
    CommandDispatcher<>{f.doc.context().commandStack}.submit(create);
    auto& state = f.scenario.states.at(id);
    score::SelectionDispatcher{f.doc.context().selectionStack}.select(state);
    f.inspect(state);
    f.button("Split")->click();
    score::test::settle(3);
    REQUIRE(f.steps() == start + 2);

    // In one go, as from the undo panel: the state is gone before the panel is
    // told of its other event
    f.doc.commandStack().setIndex(start);
    score::test::settle(5);
    CHECK(f.steps() == start);
    CHECK(f.scenario.states.find(id) == f.scenario.states.end());
  });
}

TEST_CASE("The bounds of a step sequencer are kept as they are", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    Process::ProcessModel* proc{};
    for(const Process::ProcessModelFactory& factory :
        ctx.interfaces<Process::ProcessFactoryList>())
      if(factory.prettyName() == "Step sequencer" || factory.prettyName() == "Step")
        proc = score::test::add_process(
            f.doc,
            QString::fromLatin1(
                score::uuids::toByteArray(factory.concreteKey().impl())),
            {});
    if(!proc)
      SKIP("the step sequencer is not built");
    // Shown as 0.13, a little more than half a unit away
    REQUIRE(proc->setProperty("min", 0.125));
    f.inspect(*proc);
    const int n = f.steps();
    for(auto* b : f.window.findChildren<QDoubleSpinBox*>())
      press(*b, Qt::Key_Return);
    CHECK(f.steps() == n);
    CHECK(proc->property("min").toDouble() == 0.125);
  });
}

TEST_CASE("Dragging a time of a process makes one step", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto* proc = score::test::add_process(
        f.doc,
        QString::fromLatin1(score::uuids::toByteArray(
            Metadata<ConcreteKey_k, Automation::ProcessModel>::get().impl())),
        {});
    REQUIRE(proc);
    f.inspect(*proc);

    const auto check = [&](const QString& row, const auto& value) {
      INFO(row.toStdString());
      auto* field = f.field<score::TimeSpinBox>(row);
      const TimeVal before = value();
      const int n = f.steps();

      // The process follows during the drag, up to where the button is released
      auto release = drag(*field, {-6, -12, -30});
      CHECK(value() > before);
      CHECK(value() == field->time());
      CHECK(f.steps() == n);
      const TimeVal during = value();
      release(-12);
      CHECK(value() > during);
      CHECK(value() == field->time());
      CHECK(f.steps() == n + 1);
      const TimeVal after = value();
      f.undo();
      CHECK(value() == before);
      CHECK(field->time() == before);
      CHECK(f.steps() == n);

      // Brought back where it was, there is nothing to undo
      drag(*field, {-6, -30, 0})();
      CHECK(value() == before);
      CHECK(f.steps() == n);
      REQUIRE(f.doc.commandStack().canRedo());
      f.doc.commandStack().redo();
      score::test::settle(3);
      CHECK(value() == after);
      f.undo();

      auto* edit = editTime(*field);
      edit->setText("3 . 0 . 0 . 00");
      press(*edit, Qt::Key_Return);
      score::test::settle(3);
      CHECK(value() == field->time());
      CHECK(value() != before);
      CHECK(f.steps() == n + 1);
      f.undo();
      CHECK(value() == before);
    };
    check("Start offset", [&] { return proc->startOffset(); });
    check("Loop length", [&] { return proc->loopDuration(); });
  });
}

TEST_CASE("Leaving the fields of a process as they are", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    std::vector<std::string> tested;
    for(const Process::ProcessModelFactory& factory :
        ctx.interfaces<Process::ProcessFactoryList>())
    {
      const QString name = factory.prettyName();
      if(name != "Step sequencer" && name != "Step" && name != "Audio Merger"
         && name != "Merger" && name != "PureData" && name != "Pd")
        continue;
      auto* proc = score::test::add_process(
          f.doc,
          QString::fromLatin1(score::uuids::toByteArray(factory.concreteKey().impl())),
          {});
      if(!proc)
        continue;
      tested.push_back(name.toStdString());
      INFO(name.toStdString());
      f.inspect(*proc);
      const int n = f.steps();
      for(auto* b : f.window.findChildren<QAbstractSpinBox*>())
        Q_EMIT b->editingFinished();
      for(auto* l : f.window.findChildren<QLineEdit*>())
        if(!l->objectName().startsWith("qt_"))
          Q_EMIT l->editingFinished();
      score::test::settle(2);
      CHECK(f.steps() == n);
    }
    // In other plug-ins, which may not be built
    if(tested.size() < 3)
      WARN("only " << tested.size() << " of the 3 processes with such fields are built");
    if(tested.empty())
      SKIP("no process with such fields is built");
  });
}

TEST_CASE(
    "Another index of its address keeps the range of a mapping",
    "[integration][inspector]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = static_cast<Mapping::ProcessModel*>(score::test::add_process(
        *doc,
        QString::fromLatin1(score::uuids::toByteArray(
            Metadata<ConcreteKey_k, Mapping::ProcessModel>::get().impl())),
        {}));
    if(!proc)
      SKIP("the mapping plug-in is not built");
    proc->setSourceMin(-20.);
    proc->setSourceMax(40.);
    proc->setTargetMin(-3.);
    proc->setTargetMax(5.);

    // As the selector of the address field: no domain comes with it
    Device::FullAddressAccessorSettings indexed;
    indexed.address = *State::parseAddressAccessor(QStringLiteral("dev:/position@[1]"));
    CommandDispatcher<> disp{doc->context().commandStack};
    disp.submit(proc->changePortAddress(*proc->inlets().front(), indexed));
    disp.submit(proc->changePortAddress(*proc->outlets().front(), indexed));
    CHECK(proc->sourceAddress() == indexed.address);
    CHECK(proc->targetAddress() == indexed.address);
    CHECK(proc->sourceMin() == -20.);
    CHECK(proc->sourceMax() == 40.);
    CHECK(proc->targetMin() == -3.);
    CHECK(proc->targetMax() == 5.);

    // One that has a domain gives it
    indexed.domain.get() = ossia::make_domain(2., 7.);
    disp.submit(proc->changePortAddress(*proc->inlets().front(), indexed));
    CHECK(proc->sourceMin() == 2.);
    CHECK(proc->sourceMax() == 7.);
    doc->commandStack().undo();
    CHECK(proc->sourceMin() == -20.);
    CHECK(proc->sourceMax() == 40.);
  });
}

TEST_CASE("Every inspector fits in the width of its panel", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    f.window.layout()->setContentsMargins(0, 0, 0, 0);
    const auto check = [&f](const QString& name, const auto&... objects) {
      f.inspect(objects...);
      if(const auto* line = f.window.findChild<QLineEdit*>("ProcessName"))
        CHECK(line->cursorPosition() == 0);
      // The least width of the panel, and a usual one
      for(const int width : {200, 260})
      {
        f.window.resize(width, 700);
        score::test::settle(2);
        CHECK(f.window.width() == width);
        for(const auto* area : f.window.findChildren<QScrollArea*>())
        {
          if(!area->isVisible() || !area->widget())
            continue;
          const int room = area->viewport()->width();
          QString cut;
          for(const auto* form : area->widget()->findChildren<QFormLayout*>())
            for(int i = 0; i < form->rowCount(); i++)
              if(const auto* field = form->itemAt(i, QFormLayout::FieldRole);
                 field && field->minimumSize().width() > room - 110)
                cut += QStringLiteral(" %1 %2")
                           .arg(
                               field->widget() ? field->widget()->metaObject()->className()
                                               : "layout")
                           .arg(field->minimumSize().width());
          INFO(name.toStdString() << " in " << width << ":" << cut.toStdString());
          CHECK(area->widget()->width() <= room);
        }
      }
    };
    check("interval", *f.interval);
    check("state", *f.end);
    check("event", *f.event);
    check("sync", *f.sync);
    check("selection", *f.interval, *f.end);

    // Two conditions: the button that removes one is at the end of its row
    State::Expression two;
    {
      auto& both = two.emplace_back(State::BinaryOperator::AND, nullptr);
      for(const char* term : {"%score:/first/address% > 1", "%score:/second/address% < 2"})
      {
        auto relation = State::parseExpression(QString::fromLatin1(term));
        REQUIRE(relation);
        both.emplace_back(*std::move(relation), &both);
      }
    }
    f.event->setCondition(two);
    f.sync->setActive(true);
    f.sync->setExpression(two);
    check("event with two conditions", *f.event);
    CHECK(f.window.findChildren<QToolButton*>("RemoveTerm").size() == 2);
    check("sync with two conditions", *f.sync);
    CHECK(f.window.findChildren<QToolButton*>("RemoveTerm").size() == 2);

    for(auto& p : score::test::base_interval(f.doc).processes)
      if(const auto in = ossia::find_if(
             p.inlets(),
             [](const auto* i) { return i->type() == Process::PortType::Audio; });
         in != p.inlets().end())
      {
        Scenario::Command::Macro m{
            new Scenario::Command::AddProcessInNewBoxMacro, f.doc.context()};
        auto& cable = m.createCable(
            f.doc.context().model<Scenario::ScenarioDocumentModel>(),
            *f.interval->outlet, **in, Process::CableType::ImmediateGlutton);
        m.commit();
        check("cable", cable);
        break;
      }

    std::vector<QString> processes;
    for(const Process::ProcessModelFactory& factory :
        ctx.interfaces<Process::ProcessFactoryList>())
    {
      if(factory.flags() & Process::ProcessFlags::RequiresCustomData)
        continue;
      auto* proc = score::test::add_process(
          f.doc,
          QString::fromLatin1(score::uuids::toByteArray(factory.concreteKey().impl())),
          {});
      if(proc)
      {
        check(factory.prettyName(), *proc);
        processes.push_back(factory.prettyName());
      }
    }
#if defined(SCORE_TEST_HAS_GFX)
    CHECK(ossia::contains(processes, QStringLiteral("Images")));
#endif
  });
}

TEST_CASE("Several intervals are edited in one step", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    Scenario::IntervalModel* second{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, f.doc.context()};
      second = &m.createIntervalAfter(
          f.scenario, f.end->id(), {TimeVal::fromMsecs(9000), 0.4});
      m.commit();
    }
    auto& a = f.interval->duration;
    auto& b = second->duration;
    for(auto* itv : {f.interval, second})
      if(itv->duration.isRigid())
        CommandDispatcher<>{f.doc.context().commandStack}.submit(
            new Scenario::Command::SetRigidity{*itv, false});
    f.inspect(*f.interval, *second);

    // One quantization for both
    auto* quantization = f.field<score::QuantificationWidget>("Quantization");
    const double before = second->quantizationRate();
    int n = f.steps();
    quantization->quantificationChanged(2.);
    score::test::settle(3);
    CHECK(f.interval->quantizationRate() == 2.);
    CHECK(second->quantizationRate() == 2.);
    CHECK(f.steps() == n + 1);
    f.undo();
    CHECK(second->quantizationRate() == before);
    CHECK(f.steps() == n);

    // They do not last as long: nothing is changed by going through the field
    auto* shared = f.window.findChild<QStackedWidget*>("SharedDuration");
    REQUIRE(shared);
    CHECK(shared->currentIndex() == 0);
    auto* duration = shared->findChild<score::TimeSpinBox*>();
    REQUIRE(duration);
    Q_EMIT duration->editingFinished();
    CHECK(f.steps() == n);

    // One duration for both, undone together
    const auto da = a.defaultDuration(), db = b.defaultDuration();
    auto* mixed = shared->currentWidget();
    auto open = [&] {
      // Return is Stop as long as nothing is being typed
      press(*mixed, Qt::Key_Return);
      CHECK(shared->currentWidget() == mixed);
      press(*mixed, Qt::Key_F2);
      auto* edit = duration->findChild<score::InlineEdit*>();
      REQUIRE(edit);
      CHECK(shared->currentIndex() == 1);
      return edit;
    };
    auto unchanged = [&] {
      score::test::settle(3);
      CHECK(shared->currentIndex() == 0);
      CHECK(f.steps() == n);
      CHECK(!duration->findChild<score::InlineEdit*>());
    };
    // Left, typed or not, or cancelled: still what each has
    leave(*open());
    unchanged();
    {
      auto* edit = open();
      edit->setText("7 . 0 . 0 . 00");
      leave(*edit);
      unchanged();
    }
    {
      auto* edit = open();
      edit->setText("7 . 0 . 0 . 00");
      press(*edit, Qt::Key_Escape);
      unchanged();
    }
    {
      // Not a time: nobody gets anything
      auto* edit = open();
      edit->setText("abc");
      press(*edit, Qt::Key_Return);
      unchanged();
    }
    {
      // Return on the time of the first one gives it to the other
      press(*open(), Qt::Key_Return);
      score::test::settle(3);
      CHECK(a.defaultDuration() == da);
      CHECK(b.defaultDuration() == da);
      CHECK(shared->currentIndex() == 1);
      CHECK(f.steps() == n + 1);
      f.undo();
      CHECK(b.defaultDuration() == db);
    }
    {
      auto* edit = open();
      edit->setText("1 . 2 . 0 . 00");
      press(*edit, Qt::Key_Return);
      score::test::settle(3);
      CHECK(a.defaultDuration() == TimeVal::fromMsecs(3000));
      CHECK(b.defaultDuration() == TimeVal::fromMsecs(3000));
      CHECK(shared->currentIndex() == 1);
      CHECK(f.steps() == n + 1);
      f.undo();
      CHECK(a.defaultDuration() == da);
      CHECK(b.defaultDuration() == db);
      CHECK(shared->currentIndex() == 0);
    }

    // A maximum that only the second one has: its time is the one proposed
    CommandDispatcher<> disp{f.doc.context().commandStack};
    disp.submit(new Scenario::Command::SetMaxDuration{
        *f.interval, a.defaultDuration(), true});
    disp.submit(new Scenario::Command::SetMaxDuration{*second, db * 1.5, false});
    score::test::settle(3);
    auto* maximum = f.window.findChild<QStackedWidget*>("SharedMaximum");
    REQUIRE(maximum);
    CHECK(maximum->currentIndex() == 0);
    CHECK(maximum->findChild<score::TimeSpinBox*>()->time() == b.maxDuration());

    // A minimum that only one of them can take: the other has its duration
    disp.submit(
        new Scenario::Command::SetMinDuration{*f.interval, TimeVal::fromMsecs(500), false});
    disp.submit(
        new Scenario::Command::SetMinDuration{*second, TimeVal::fromMsecs(500), false});
    score::test::settle(3);
    auto* minimum = f.window.findChild<QStackedWidget*>("SharedMinimum")
                        ->findChild<score::TimeSpinBox*>();
    REQUIRE(minimum);
    REQUIRE(da != db);
    const TimeVal between{(da.impl + db.impl) / 2};
    minimum->setTime(between);
    Q_EMIT minimum->editingFinished();
    CHECK(std::max(a.minDuration(), b.minDuration()) == between);
    CHECK(std::min(a.minDuration(), b.minDuration()) == std::min(da, db));

    // Longer than all of them, twice: the second time makes no step, and what was
    // undone can still be redone
    minimum->setTime(da + db);
    Q_EMIT minimum->editingFinished();
    CHECK(a.minDuration() == da);
    CHECK(b.minDuration() == db);
    score::test::settle(3);
    disp.submit(new Scenario::Command::SetMinDuration{*second, b.minDuration(), true});
    f.undo();
    REQUIRE(f.doc.commandStack().canRedo());
    const int kept = f.steps();
    minimum->setTime(da + db);
    Q_EMIT minimum->editingFinished();
    CHECK(f.steps() == kept);
    CHECK(f.doc.commandStack().canRedo());

    // The list follows the processes
    auto listed = [&](const QString& name) {
      return ossia::any_of(f.window.findChildren<QLabel*>(), [&](const QLabel* l) {
        return l->isVisibleTo(&f.window) && l->text().contains(name);
      });
    };
    auto* process = new Scenario::Command::AddOnlyProcessToInterval{
        *second, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {}, {}};
    const auto processId = process->processId();
    disp.submit(process);
    score::test::settle(3);
    const auto processName = second->processes.at(processId).prettyName();
    CHECK(listed(processName));
    f.undo();
    score::test::settle(3);
    CHECK(!listed(processName));

    // Folded, a section stays so when the selection changes
    auto* summary = f.window.layout()->itemAt(0)->widget();
    auto last = [&] {
      auto s = summary->findChildren<Inspector::Section*>();
      REQUIRE(!s.empty());
      return s.back();
    };
    last()->setExpanded(false);
    const Inspector::InspectorWidgetFactory::InspectedObjects more{f.interval, second, f.event};
    CHECK(ossia::any_of(
        ctx.interfaces<Inspector::InspectorWidgetList>(),
        [&](auto& fac) { return fac.matches(more) && fac.update(summary, more); }));
    score::test::settle(3);
    int folded = 0;
    for(auto* s : summary->findChildren<Inspector::Section*>())
      folded += !s->isExpanded();
    CHECK(folded == 1);
  });
}

TEST_CASE(
    "An automation takes the range of the address given to its output",
    "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto* autom = qobject_cast<Automation::ProcessModel*>(score::test::add_process(
        f.doc,
        QString::fromLatin1(score::uuids::toByteArray(
            Metadata<ConcreteKey_k, Automation::ProcessModel>::get().impl())),
        {}));
    REQUIRE(autom);
    f.inspect(*autom);
    auto* address = f.field<Process::AddressAccessorEditWidget>(
        Process::displayName(*autom->outlet));

    Device::FullAddressAccessorSettings settings;
    settings.address = State::AddressAccessor{State::Address{"dev", {"level"}}};
    settings.domain = ossia::make_domain(-20.f, 40.f);
    settings.value = 0.f;
    const int n = f.steps();
    address->addressChanged(settings);
    score::test::settle(3);
    CHECK(autom->outlet->address() == settings.address);
    CHECK(autom->min() == Approx(-20.));
    CHECK(autom->max() == Approx(40.));
    CHECK(f.steps() == n + 1);
    f.undo();
    CHECK(!autom->outlet->address().isSet());
    CHECK(autom->max() == Approx(1.));

    // Not an address: the one it had stays
    f.doc.commandStack().redo();
    score::test::settle(3);
    auto* line = address->findChild<QLineEdit*>();
    REQUIRE(line);
    const auto text = line->text();
    line->setText(text + "#");
    Q_EMIT line->editingFinished();
    CHECK(autom->outlet->address() == settings.address);
    CHECK(line->text() == text);
    CHECK(f.steps() == n + 1);
  });
}

TEST_CASE("The audio bus button follows the score", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    f.inspect(*f.interval);
    auto& doc = f.doc.context().model<Scenario::ScenarioDocumentModel>();
    auto* bus = f.button("Audio group");
    CHECK(!bus->isChecked());
    bus->click();
    CHECK(ossia::contains(doc.busIntervals, f.interval));
    f.undo();
    CHECK(!ossia::contains(doc.busIntervals, f.interval));
    CHECK(!bus->isChecked());
    f.doc.commandStack().redo();
    CHECK(bus->isChecked());
  });
}

TEST_CASE("The type of a cable follows the score", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    Process::Port* in{};
    for(auto& p : score::test::base_interval(f.doc).processes)
      for(auto* i : p.inlets())
        if(i->type() == Process::PortType::Audio)
          in = i;
    REQUIRE(in);
    auto& model = f.doc.context().model<Scenario::ScenarioDocumentModel>();
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, f.doc.context()};
    auto& cable = m.createCable(
        model, *f.interval->outlet, *in, Process::CableType::ImmediateGlutton);
    m.commit();
    f.inspect(cable);

    auto* type = f.field<QComboBox>("Type");
    // All the types are explained in its help, not in the panel
    for(int i = 0; i < type->count(); i++)
    {
      const QString name = QStringLiteral("<b>%1</b>").arg(type->itemText(i));
      CHECK(type->statusTip().contains(name));
      CHECK(type->toolTip().contains(name));
    }
    for(const auto* label : f.window.findChildren<QLabel*>())
    {
      CHECK(!label->text().contains("same tick"));
      if(label->text() == "Type")
        CHECK(label->statusTip() == type->statusTip());
    }
    CHECK(type->currentIndex() == int(Process::CableType::ImmediateGlutton));
    const int n = f.steps();
    type->setCurrentIndex(int(Process::CableType::DelayedStrict));
    CHECK(cable.type() == Process::CableType::DelayedStrict);
    CHECK(f.steps() == n + 1);
    f.undo();
    CHECK(cable.type() == Process::CableType::ImmediateGlutton);
    CHECK(type->currentIndex() == int(Process::CableType::ImmediateGlutton));
    CHECK(f.steps() == n);
  });
}

TEST_CASE("A comment being typed stays when the label changes", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    f.inspect(*f.interval);
    auto* comment = f.window.findChild<QTextEdit*>("ObjectComment");
    auto* label = f.window.findChild<QLineEdit*>("ObjectLabel");
    REQUIRE(comment);
    REQUIRE(label);
    comment->textCursor().insertText("louder here");
    label->setText("Intro");
    Q_EMIT label->editingFinished();
    CHECK(f.interval->metadata().getLabel() == "Intro");
    CHECK(comment->toPlainText() == "louder here");

    // Leaving it writes it, once
    const int n = f.steps();
    QFocusEvent out{QEvent::FocusOut};
    QApplication::sendEvent(comment, &out);
    CHECK(f.interval->metadata().getComment() == "louder here");
    QApplication::sendEvent(comment, &out);
    CHECK(f.steps() == n + 1);
  });
}

TEST_CASE("Undoing a quantization makes no other step", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto check = [&](auto& object) {
      f.inspect(object);
      auto* quantization = f.field<score::QuantificationWidget>("Quantization");
      const int n = f.steps();
      quantization->setCurrentIndex(quantization->currentIndex() == 3 ? 4 : 3);
      score::test::settle(3);
      CHECK(f.steps() == n + 1);
      f.undo();
      CHECK(f.steps() == n);
      CHECK(f.doc.commandStack().canRedo());
    };
    check(*f.interval);
    check(*f.sync);
  });
}

TEST_CASE("A transition has no part in what intervals share", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    Scenario::IntervalModel* other{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, f.doc.context()};
      other = &m.createIntervalAfter(
          f.scenario, f.end->id(), {TimeVal::fromMsecs(9000), 0.4});
      m.commit();
    }
    // A state has one interval before it and one after: the transition has its own
    CommandDispatcher<> disp{f.doc.context().commandStack};
    auto addState = [&](const Id<Scenario::EventModel>& event) {
      auto* command = new Scenario::Command::CreateState{f.scenario, event, 0.8};
      const auto id = command->createdState();
      disp.submit(command);
      return id;
    };
    const auto from = addState(
        f.scenario.states.at(f.interval->startState()).eventId());
    const auto to = addState(f.scenario.states.at(other->endState()).eventId());
    auto* command = new Scenario::Command::CreateInterval{f.scenario, from, to, true};
    const auto id = command->createdInterval();
    disp.submit(command);
    auto& transition = f.scenario.intervals.at(id);
    REQUIRE(transition.graphal());
    f.inspect(*f.interval, transition);

    // One interval with a duration: nothing is mixed
    auto* shared = f.window.findChild<QStackedWidget*>("SharedDuration");
    REQUIRE(shared);
    CHECK(shared->currentIndex() == 1);
    auto& event = f.scenario.events.at(f.scenario.states.at(to).eventId());
    const auto between = event.date() - f.event->date();
    auto* duration = shared->findChild<score::TimeSpinBox*>();
    duration->setTime(TimeVal::fromMsecs(5000));
    Q_EMIT duration->editingFinished();
    score::test::settle(3);
    CHECK(f.interval->duration.defaultDuration() == TimeVal::fromMsecs(5000));
    // The end of the transition only follows what is before it
    CHECK(event.date() - f.event->date() == between);
  });
}

TEST_CASE("An event deleted while its panel waits to refresh", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    // An event and its state, on a sync of their own
    auto* create = new Scenario::Command::CreateTimeSync_Event_State{
        f.scenario, f.event->date(), 0.8};
    const auto eventId = create->createdEvent();
    const auto stateId = create->createdState();
    CommandDispatcher<> disp{f.doc.context().commandStack};
    disp.submit(create);
    disp.submit(new Scenario::Command::MergeEvents{f.scenario, f.event->id(), eventId});
    REQUIRE(f.scenario.findEvent(eventId) == nullptr);

    for(const bool state : {false, true})
    {
      f.undo();
      auto& event = f.scenario.events.at(eventId);
      if(state)
        f.inspect(f.scenario.states.at(stateId));
      else
        f.inspect(event);
      // The panel is still there when its refresh comes
      f.doc.commandStack().redo();
      CHECK(f.scenario.findEvent(eventId) == nullptr);
      if(state)
      {
        f.doc.commandStack().undo();
        f.doc.commandStack().undo();
        CHECK(f.scenario.findState(stateId) == nullptr);
      }
      score::test::settle(3);
    }
  });
}

TEST_CASE("Two events of one sync are merged by the command", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    CommandDispatcher<> disp{f.doc.context().commandStack};
    auto* create
        = new Scenario::Command::CreateEvent_State{f.scenario, f.sync->id(), 0.8};
    const auto eventId = create->createdEvent();
    const auto stateId = create->createdState();
    disp.submit(create);
    const auto events = f.sync->events();
    REQUIRE(events.size() == 2);

    // As when an interval is dropped on a state beside its own
    CHECK_NOTHROW(disp.submit(
        new Scenario::Command::MergeEvents{f.scenario, f.event->id(), eventId}));
    CHECK(f.sync->events().size() == 1);
    CHECK(f.scenario.findEvent(eventId) == nullptr);
    CHECK(f.scenario.states.at(stateId).eventId() == f.event->id());
    f.undo();
    CHECK(f.sync->events() == events);
    CHECK(f.scenario.states.at(stateId).eventId() == eventId);
  });
}

TEST_CASE("A duration that nobody can take makes no step", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    // Another interval that ends with the first one, and starts later
    const auto whole = f.interval->duration.defaultDuration();
    CommandDispatcher<> disp{f.doc.context().commandStack};
    auto* start = new Scenario::Command::CreateTimeSync_Event_State{
        f.scenario, f.interval->date() + whole * 0.8, 0.8};
    const auto from = start->createdState();
    disp.submit(start);
    auto* end = new Scenario::Command::CreateState{
        f.scenario, f.scenario.states.at(f.interval->endState()).eventId(), 0.8};
    const auto to = end->createdState();
    disp.submit(end);
    auto* create = new Scenario::Command::CreateInterval{f.scenario, from, to};
    const auto id = create->createdInterval();
    disp.submit(create);
    auto& other = f.scenario.intervals.at(id);
    const auto part = other.duration.defaultDuration();
    REQUIRE(part < whole);
    f.inspect(*f.interval, other);

    disp.submit(new Scenario::Command::SetIntervalQuantizationRate{other, 2.});
    f.undo();
    REQUIRE(f.doc.commandStack().canRedo());
    const int n = f.steps();
    auto* duration = f.window.findChild<QStackedWidget*>("SharedDuration")
                         ->findChild<score::TimeSpinBox*>();
    duration->setTime(part);
    Q_EMIT duration->editingFinished();
    score::test::settle(3);
    CHECK(f.interval->duration.defaultDuration() == whole);
    CHECK(f.steps() == n);
    CHECK(f.doc.commandStack().canRedo());
  });
}

TEST_CASE("Intervals that end together get one duration", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    // Another interval that ends with the first one, and starts halfway
    const auto whole = f.interval->duration.defaultDuration();
    CommandDispatcher<> disp{f.doc.context().commandStack};
    auto* start = new Scenario::Command::CreateTimeSync_Event_State{
        f.scenario, f.interval->date() + whole * 0.5, 0.8};
    const auto from = start->createdState();
    disp.submit(start);
    auto* end = new Scenario::Command::CreateState{
        f.scenario, f.scenario.states.at(f.interval->endState()).eventId(), 0.8};
    const auto to = end->createdState();
    disp.submit(end);
    auto* create = new Scenario::Command::CreateInterval{f.scenario, from, to};
    const auto id = create->createdInterval();
    disp.submit(create);
    auto& other = f.scenario.intervals.at(id);
    const auto half = other.duration.defaultDuration();
    f.inspect(*f.interval, other);

    const int n = f.steps();
    auto* duration = f.window.findChild<QStackedWidget*>("SharedDuration")
                         ->findChild<score::TimeSpinBox*>();
    const TimeVal asked = whole * 1.5;
    duration->setTime(asked);
    Q_EMIT duration->editingFinished();
    score::test::settle(3);
    // The first one has it, and the end is not moved again for the other
    CHECK(f.interval->duration.defaultDuration() == asked);
    CHECK(other.duration.defaultDuration() == half + (asked - whole));
    CHECK(f.steps() == n + 1);
    f.undo();
    CHECK(f.interval->duration.defaultDuration() == whole);
    CHECK(other.duration.defaultDuration() == half);
  });
}

TEST_CASE("The panel waits for a selection being drawn", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    std::vector<Scenario::IntervalModel*> itvs{f.interval};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, f.doc.context()};
      for(int i = 1; i <= 3; i++)
        itvs.push_back(&m.createIntervalAfter(
            f.scenario, itvs.back()->endState(),
            {TimeVal::fromMsecs(4000. + 2000. * i), 0.4}));
      m.commit();
    }
    f.inspect(*itvs[0], *itvs[1]);
    const auto& list = ctx.interfaces<Inspector::InspectorWidgetList>();
    auto* panel = f.window.findChild<QWidget*>("SummaryInspectorWidget");
    REQUIRE(panel);
    const auto links = [&] { return panel->findChildren<Inspector::ObjectLink*>(); };
    REQUIRE(links().size() == 2);

    // Two changes in a row: the rows are made once, for the last one
    const QPointer<QWidget> before = links().front();
    REQUIRE(list.update(panel, {itvs[0], itvs[1], itvs[2]}));
    CHECK(!before.isNull());
    REQUIRE(list.update(panel, {itvs[0], itvs[1], itvs[2], itvs[3]}));
    CHECK(!before.isNull());
    CHECK(score::test::wait_until([&] { return links().size() == 4; }));

    // An object deleted before the panel shows it
    REQUIRE(list.update(panel, {itvs[1], itvs[2], itvs[3]}));
    f.doc.commandStack().undo();
    REQUIRE(f.scenario.intervals.size() == 1);
    score::test::settle(12);
    list.update(panel, {f.interval, f.end});
    CHECK(score::test::wait_until([&] { return links().size() == 3; }));
  });
}

TEST_CASE("The rows stay at the top after an empty panel", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    f.inspect(*f.interval, *f.end);
    const auto& list = ctx.interfaces<Inspector::InspectorWidgetList>();
    auto* panel = f.window.findChild<QWidget*>("SummaryInspectorWidget");
    REQUIRE(panel);
    const auto color = [&] { return panel->findChild<QWidget*>("ObjectColor"); };
    REQUIRE(color());
    const int top = color()->mapTo(panel, QPoint{}).y();

    // Nothing of it is listed
    REQUIRE(list.update(panel, {&f.scenario, &f.scenario}));
    REQUIRE(score::test::wait_until([&] { return !color(); }));

    REQUIRE(list.update(panel, {f.interval, f.end}));
    REQUIRE(score::test::wait_until([&] { return color() != nullptr; }));
    score::test::settle(3);
    CHECK(color()->mapTo(panel, QPoint{}).y() == top);
  });
}

namespace
{
State::MessageList messages(const char* device, int count)
{
  State::MessageList res;
  for(int i = 0; i < count; i++)
    res.push_back(
        {State::AddressAccessor{State::Address{
             QString::fromLatin1(device), {QStringLiteral("a_parameter_%1").arg(i)}}},
         ossia::value{float(i)}});
  return res;
}

//! Drags the border at the right of a section
void dragBorder(QHeaderView& header, int section, int by)
{
  auto& w = *header.viewport();
  const QPoint from{
      header.sectionViewportPosition(section) + header.sectionSize(section) - 1,
      w.height() / 2};
  const QPoint to = from + QPoint{by, 0};
  const auto send = [&](QEvent::Type type, QPoint at, Qt::MouseButtons buttons) {
    QMouseEvent e{
        type,
        QPointF{at},
        QPointF{w.mapToGlobal(at)},
        type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
        buttons,
        Qt::NoModifier};
    QApplication::sendEvent(&w, &e);
  };
  send(QEvent::MouseMove, from, Qt::NoButton);
  send(QEvent::MouseButtonPress, from, Qt::LeftButton);
  send(QEvent::MouseMove, to, Qt::LeftButton);
  send(QEvent::MouseButtonRelease, to, Qt::NoButton);
}
}

TEST_CASE("The list of messages follows the state", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    f.inspect(*f.end);
    f.window.findChild<QAbstractButton*>("MessageList")->click();
    auto* list = f.window.findChild<QTreeView*>("MessageListView");
    REQUIRE(list);
    REQUIRE(list->isVisible());
    const auto rows = [&] {
      score::test::settle(3);
      // What the view has, as it draws and measures it
      list->grab();
      return list->model()->rowCount();
    };
    // There is room to drop something on it
    CHECK(list->viewport()->height() > 100);
    const auto text = [&](int row) {
      return list->model()->index(row, 0).data().toString();
    };
    CHECK(rows() == 0);

    auto& stack = f.doc.commandStack();
    const auto add = [&](State::MessageList m) {
      CommandDispatcher<>{f.doc.context().commandStack}.submit(
          new Scenario::Command::AddMessagesToState{*f.end, std::move(m)});
    };
    add(messages("first", 3));
    CHECK(rows() == 3);
    list->selectAll();
    list->setCurrentIndex(list->model()->index(2, 1));
    add(messages("second", 4));
    CHECK(rows() == 7);
    CHECK(text(0) == "first:/a_parameter_0");

    // An edited value
    auto changed = messages("first", 1);
    changed[0].value = 12.f;
    add(changed);
    CHECK(rows() == 7);
    CHECK(list->model()->index(0, 1).data().toString().startsWith("12"));

    list->setCurrentIndex(list->model()->index(6, 1));
    stack.undo();
    stack.undo();
    CHECK(rows() == 3);
    stack.undo();
    CHECK(rows() == 0);
    stack.redo();
    CHECK(rows() == 3);
  });
}

TEST_CASE("The columns of the messages can be resized", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    for(const char* name : {"MessageTree", "MessageList"})
    {
      INFO(name);
      Fixture f{ctx};
      const auto add = [&](const char* device, int count) {
        CommandDispatcher<>{f.doc.context().commandStack}.submit(
            new Scenario::Command::AddMessagesToState{
                *f.end, messages(device, count)});
        score::test::settle(3);
      };
      add("a", 3);
      f.inspect(*f.end);
      f.window.findChild<QAbstractButton*>(name)->click();
      score::test::settle(3);

      auto* tree = f.window.findChild<QTreeView*>(QLatin1String{name} + "View");
      REQUIRE(tree);
      auto* header = tree->header();
      const QAbstractItemView* view = tree;
      REQUIRE(header->isVisible());
      CHECK(header->defaultAlignment() == (Qt::AlignLeft | Qt::AlignVCenter));

      // As wide as the addresses, and all of it is used
      const int first = header->sectionSize(0);
      CHECK(first >= view->sizeHintForColumn(0));
      CHECK(header->length() == header->width());

      // Too long for the panel: the value stays in sight
      add("a_device_with_a_name_that_is_much_longer_than_what_the_panel_can_show", 3);
      CHECK(header->sectionSize(0) < header->width());
      CHECK(header->length() == header->width());

      const int before = header->sectionSize(0);
      dragBorder(*header, 0, -60);
      const int chosen = header->sectionSize(0);
      CHECK(chosen == before - 60);
      CHECK(header->length() == header->width());

      f.window.resize(f.window.width() + 80, f.window.height());
      score::test::settle(3);
      CHECK(header->sectionSize(0) == chosen);
      CHECK(header->length() == header->width());
      add("b", 2);
      CHECK(header->sectionSize(0) == chosen);
      f.undo();
      CHECK(header->sectionSize(0) == chosen);
    }
  });
}

TEST_CASE("The panel of a state shows its event and its sync", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    const int start = f.steps();
    auto* create = new Scenario::Command::CreateState{f.scenario, f.event->id(), 0.8};
    const auto id = create->createdState();
    CommandDispatcher<> disp{f.doc.context().commandStack};
    disp.submit(create);
    auto& state = f.scenario.states.at(id);
    f.inspect(state);

    auto& selection = f.doc.context().selectionStack;
    const auto check = [&] {
      score::test::settle(3);
      const auto& event = f.scenario.events.at(state.eventId());
      const auto& sync = f.scenario.timeSyncs.at(event.timeSync());
      const auto follow = [&](const char* name, const auto& object) {
        INFO(name);
        const auto links = f.window.findChildren<Inspector::ObjectLink*>(name);
        REQUIRE(links.size() == 1);
        CHECK(links[0]->text().contains(object.metadata().getName()));
        Q_EMIT links[0]->linkActivated({});
        score::test::settle(3);
        CHECK(selection.currentSelection().contains(
            const_cast<IdentifiedObjectAbstract*>(
                static_cast<const IdentifiedObjectAbstract*>(&object))));
      };
      follow("ParentEvent", event);
      follow("ParentSync", sync);
    };
    check();

    // On an event of its own, then on a sync of its own, and back
    f.button("Split")->click();
    REQUIRE(state.eventId() != f.event->id());
    check();
    f.button("Desynchronize")->click();
    REQUIRE(&Scenario::parentTimeSync(state, f.scenario) != f.sync);
    check();
    f.undo();
    REQUIRE(&Scenario::parentTimeSync(state, f.scenario) == f.sync);
    check();
    f.undo();
    REQUIRE(state.eventId() == f.event->id());
    check();
    f.doc.commandStack().redo();
    check();
    f.doc.commandStack().redo();
    REQUIRE(&Scenario::parentTimeSync(state, f.scenario) != f.sync);
    check();
    disp.submit(
        new Scenario::Command::MergeEvents{f.scenario, f.event->id(), state.eventId()});
    check();

    // Before the state is there, in one go
    f.doc.commandStack().setIndex(start);
    score::test::settle(5);
    CHECK(f.scenario.states.find(id) == f.scenario.states.end());
  });
}

TEST_CASE("Several intervals are given one label", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    Scenario::IntervalModel *second{}, *third{};
    {
      Scenario::Command::Macro m{
          new Scenario::Command::AddProcessInNewBoxMacro, f.doc.context()};
      second = &m.createIntervalAfter(
          f.scenario, f.end->id(), {TimeVal::fromMsecs(9000), 0.4});
      third = &m.createIntervalAfter(
          f.scenario, second->endState(), {TimeVal::fromMsecs(12000), 0.4});
      m.commit();
    }
    CommandDispatcher<> disp{f.doc.context().commandStack};
    disp.submit(new Scenario::Command::ChangeElementLabel<Scenario::IntervalModel>{
        *second, "second"});
    f.inspect(*f.interval, *second);
    const auto labels = [&] {
      score::test::settle(3);
      return std::pair{
          f.interval->metadata().getLabel(), second->metadata().getLabel()};
    };
    const auto both = [](const char* a, const char* b) {
      return std::pair{QString::fromLatin1(a), QString::fromLatin1(b)};
    };
    auto* label = f.window.findChild<QLineEdit*>("SharedLabel");
    REQUIRE(label);
    CHECK(label->text().isEmpty());
    CHECK(label->placeholderText() == "Mixed");

    const auto type = [&](const char* text) {
      label->clear();
      for(const char* c = text; *c; c++)
      {
        QKeyEvent e{QEvent::KeyPress, 0, Qt::NoModifier, QString{QChar{*c}}};
        QApplication::sendEvent(label, &e);
      }
    };

    // Gone through, nothing is changed
    int n = f.steps();
    leave(*label);
    CHECK(labels() == both("", "second"));
    CHECK(f.steps() == n);

    // Left with a text
    type("one");
    leave(*label);
    CHECK(labels() == both("one", "one"));
    CHECK(label->text() == "one");
    CHECK(label->placeholderText().isEmpty());
    CHECK(f.steps() == n + 1);
    press(*label, Qt::Key_Return);
    CHECK(f.steps() == n + 1);
    f.undo();
    CHECK(labels() == both("", "second"));
    CHECK(label->text().isEmpty());
    CHECK(label->placeholderText() == "Mixed");

    // Return without a text clears them
    press(*label, Qt::Key_Return);
    CHECK(labels() == both("", ""));
    CHECK(f.steps() == n + 1);
    f.undo();
    CHECK(labels() == both("", "second"));

    // Changed elsewhere, with nothing being typed
    disp.submit(new Scenario::Command::ChangeElementLabel<Scenario::IntervalModel>{
        *f.interval, "second"});
    CHECK(labels() == both("second", "second"));
    CHECK(label->text() == "second");

    // What was being typed is not for another selection
    n = f.steps();
    type("typed");
    const QPointer<QLineEdit> before{label};
    auto* summary = f.window.layout()->itemAt(0)->widget();
    const Inspector::InspectorWidgetFactory::InspectedObjects others{second, third};
    CHECK(ossia::any_of(
        ctx.interfaces<Inspector::InspectorWidgetList>(),
        [&](auto& fac) { return fac.matches(others) && fac.update(summary, others); }));
    QElapsedTimer timer;
    timer.start();
    while(before && timer.elapsed() < 5000)
      score::test::settle(3);
    REQUIRE(!before);
    CHECK(third->metadata().getLabel().isEmpty());
    CHECK(second->metadata().getLabel() == "second");
    CHECK(f.steps() == n);
    CHECK(f.window.findChild<QLineEdit*>("SharedLabel")->placeholderText() == "Mixed");
  });
}

TEST_CASE("Undoing the first name typed gives back that none was", "[integration][inspector][undo]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    auto* proc = score::test::add_process(
        f.doc, QStringLiteral("d2a67bd8-5d3f-404e-b6e9-e350cf2a833f"), {});
    REQUIRE(proc);
    auto& metadata = proc->metadata();
    const auto name = metadata.getName();
    REQUIRE(!metadata.touchedName());
    const auto rename = [&](const QString& to) {
      CommandDispatcher<>{f.doc.context().commandStack}.submit(
          new Scenario::Command::ChangeElementName<Process::ProcessModel>{*proc, to});
    };
    rename("Verse");
    CHECK(metadata.touchedName());
    rename("Chorus");
    f.undo();
    CHECK(metadata.getName() == "Verse");
    CHECK(metadata.touchedName());
    f.undo();
    CHECK(metadata.getName() == name);
    CHECK_FALSE(metadata.touchedName());
    f.doc.commandStack().redo();
    CHECK(metadata.touchedName());
  });
}
