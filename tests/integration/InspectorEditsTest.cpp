// The fields and buttons of the inspectors show what is in the score after a
// change made elsewhere, act on the object they are shown for, and make no undo
// step for a value left as it was.
#include <Curve/CurveModel.hpp>
#include <Curve/Point/CurvePointModel.hpp>

#include <Process/Dataflow/AddressAccessorEditWidget.hpp>
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/TimeValue.hpp>

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/SetRigidity.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateInterval.hpp>
#include <Scenario/Commands/Scenario/Creations/CreateState.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Automation/AutomationModel.hpp>
#include <Inspector/InspectorWidgetList.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/widgets/FormColumns.hpp>
#include <score/widgets/QuantificationWidget.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFocusEvent>
#include <QFormLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QStackedWidget>
#include <QTextEdit>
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

  //! What is written under a field that refused a value
  QString reason(const QWidget& field) const
  {
    for(auto* p = field.parentWidget(); p; p = p->parentWidget())
      if(auto* checked = qobject_cast<Inspector::CheckedField*>(p))
        return checked->reason();
    FAIL("not a checked field");
    return {};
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

    // The field of the minimum is there once it has one
    f.box("Minimum")->click();
    score::test::settle(3);
    REQUIRE(!dur.isMinNull());

    // A minimum above the duration is refused: the field goes back
    auto* min = f.field<score::TimeSpinBox>("Minimum");
    const int m = f.steps();
    const TimeVal oldMin = dur.minDuration();
    min->setTime(TimeVal::fromMsecs(60000));
    Q_EMIT min->editingFinished();
    CHECK(dur.minDuration() == oldMin);
    CHECK(min->time() == oldMin);
    CHECK(f.steps() == m);
    CHECK(!f.reason(*min).isEmpty());

    // and the reason goes with the next value
    min->setTime(TimeVal::fromMsecs(1000));
    Q_EMIT min->editingFinished();
    CHECK(dur.minDuration() == TimeVal::fromMsecs(1000));
    CHECK(f.reason(*min).isEmpty());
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

    // The time is that of the score: the last point is at the end
    auto* time = f.field<score::TimeSpinBox>("Time");
    CHECK(time->time() == autom->duration());
    Q_EMIT time->editingFinished();
    CHECK(f.steps() == n);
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
      QKeyEvent enter{QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier};
      QApplication::sendEvent(mixed, &enter);
      auto* edit = duration->findChild<QLineEdit*>();
      REQUIRE(edit);
      return edit;
    };
    {
      // Opened and left: still what each has
      auto* edit = open();
      CHECK(shared->currentIndex() == 1);
      Q_EMIT edit->editingFinished();
      score::test::settle(3);
      CHECK(shared->currentIndex() == 0);
      CHECK(f.steps() == n);
    }
    {
      // Enter on the time of the first one gives it to the other
      auto* edit = open();
      Q_EMIT edit->returnPressed();
      Q_EMIT edit->editingFinished();
      score::test::settle(3);
      CHECK(a.defaultDuration() == da);
      CHECK(b.defaultDuration() == da);
      CHECK(shared->currentIndex() == 1);
      CHECK(f.steps() == n + 1);
      f.undo();
      CHECK(b.defaultDuration() == db);
    }
    duration->setTime(TimeVal::fromMsecs(3000));
    Q_EMIT duration->editingFinished();
    score::test::settle(3);
    CHECK(a.defaultDuration() == TimeVal::fromMsecs(3000));
    CHECK(b.defaultDuration() == TimeVal::fromMsecs(3000));
    CHECK(shared->currentIndex() == 1);
    CHECK(f.steps() == n + 1);
    f.undo();
    CHECK(a.defaultDuration() == da);
    CHECK(b.defaultDuration() == db);
    CHECK(shared->currentIndex() == 0);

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
  });
}

TEST_CASE("The audio bus button follows the score", "[integration][inspector]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    Fixture f{ctx};
    f.inspect(*f.interval);
    auto& doc = f.doc.context().model<Scenario::ScenarioDocumentModel>();
    auto* bus = f.button("Audio bus");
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
    comment->setPlainText("louder here");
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
