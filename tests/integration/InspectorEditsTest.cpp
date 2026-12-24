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
#include <QLabel>
#include <QLineEdit>
#include <QToolButton>
#include <QVBoxLayout>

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
    Q_EMIT value->editingFinished();
    CHECK(point.pos().y() == Approx(0.25));
    CHECK(f.steps() == n + 1);
    f.undo();
    CHECK(value->value() == Approx(before));
    CHECK(f.steps() == n);

    // Leaving it as it is
    Q_EMIT value->editingFinished();
    CHECK(f.steps() == n);

    // The range of the automation is that of the field
    autom->setMax(10.);
    CHECK(value->maximum() == Approx(10.));
    CHECK(value->value() == Approx(point.pos().y() * 10.));
  });
}

TEST_CASE("Leaving the fields of a process as they are", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    int tested = 0;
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
      tested++;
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
    if(!tested)
      SKIP("no process with such fields is built");
  });
}
