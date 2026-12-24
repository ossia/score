// The fields and buttons of the inspectors show what is in the score after a
// change made elsewhere, act on the object they are shown for, and make no undo
// step for a value left as it was.
#include <Curve/CurveModel.hpp>
#include <Curve/Point/CurvePointModel.hpp>

#include <Process/Process.hpp>
#include <Process/TimeValue.hpp>

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/SetRigidity.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateState.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Automation/AutomationModel.hpp>
#include <Inspector/InspectorWidgetList.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QApplication>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QStyle>
#include <QStyleOptionSpinBox>
#include <QLabel>
#include <QLineEdit>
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

  template <typename T>
  void inspect(const T& object)
  {
    qDeleteAll(window.findChildren<QWidget*>(Qt::FindDirectChildrenOnly));
    const auto widgets
        = app.interfaces<Inspector::InspectorWidgetList>().make(doc.context(), {&object}, &window);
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

    // A minimum above the duration is refused: the field goes back
    auto* min = f.field<score::TimeSpinBox>("Min");
    const int m = f.steps();
    const TimeVal oldMin = dur.minDuration();
    min->setTime(TimeVal::fromMsecs(60000));
    Q_EMIT min->editingFinished();
    CHECK(dur.minDuration() == oldMin);
    CHECK(min->time() == oldMin);
    CHECK(f.steps() == m);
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
    const auto boxes = f.window.findChildren<QDoubleSpinBox*>();
    REQUIRE(boxes.size() == 2);
    auto* value = boxes[1];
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

    // Too small a move to be made: the field goes back
    {
      auto* time = boxes[0];
      const double shown = time->value();
      const int m = f.steps();
      time->setValue(shown - 0.00005 * time->maximum());
      press(*time, Qt::Key_Return);
      CHECK(f.steps() == m);
      CHECK(time->value() == shown);
    }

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
    const auto boxes = f.window.findChildren<QDoubleSpinBox*>();
    REQUIRE(boxes.size() == 2);
    auto* value = boxes[1];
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
