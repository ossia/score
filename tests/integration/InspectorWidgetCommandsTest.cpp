// A control's widget in the inspector shows a value set elsewhere (a preset,
// an undo, the execution) without turning it into a command: one user action,
// one undo step. A change made in the widget is one.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Keyboard.hpp>
#include <score_test/Project.hpp>

#include <Process/Dataflow/ControlWidgets.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/ProcessList.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QCheckBox>
#include <QToolButton>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QSpinBox>

#include <score/widgets/ControlWidgets.hpp>
#include <score/widgets/TimeMode.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <ossia/detail/flicks.hpp>

#include <catch2/catch_test_macros.hpp>

#include <Inspector/InspectorWidgetList.hpp>

#include <Automation/AutomationModel.hpp>

namespace
{
//! The first control of type T among the processes this build has, each made
//! in the document until one has it
template <typename T>
T* findControl(score::Document& doc)
{
  auto& ctx = doc.context();
  for(const Process::ProcessModelFactory& f :
      ctx.app.interfaces<Process::ProcessFactoryList>())
  {
    if(f.flags() & Process::ProcessFlags::RequiresCustomData)
      continue;
    auto* proc = score::test::add_process(
        doc, QString::fromLatin1(score::uuids::toByteArray(f.concreteKey().impl())), {});
    if(!proc)
      continue;
    for(auto* in : proc->inlets())
      if(auto c = qobject_cast<T*>(in))
        return c;
  }
  return nullptr;
}
}

TEST_CASE(
    "inspector widgets make no command for a value they are shown",
    "[integration][presets][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto steps = [&] { return doc->commandStack().size(); };
    QWidget parent;
    QObject context;

    SECTION("an integer spin box")
    {
      auto* c = findControl<Process::IntSpinBox>(*doc);
      REQUIRE(c);
      auto* w = WidgetFactory::IntSpinBox::make_widget(*c, dc, &parent, &context);
      const int n = steps();
      c->setValue(c->getMin() == w->value() ? c->getMax() : c->getMin());
      CHECK(steps() == n);
      w->setValue(w->value() == w->minimum() ? w->maximum() : w->minimum());
      CHECK(steps() == n + 1);
    }

    SECTION("a decimal spin box")
    {
      auto* c = findControl<Process::FloatSpinBox>(*doc);
      if(!c)
        SKIP("no process with a decimal spin box");
      auto* w = WidgetFactory::FloatSpinBox::make_widget(*c, dc, &parent, &context);
      const int n = steps();
      c->setValue(float(w->value() == w->minimum() ? w->maximum() : w->minimum()));
      CHECK(steps() == n);
      w->setValue(w->value() == w->minimum() ? w->maximum() : w->minimum());
      CHECK(steps() == n + 1);
    }

    SECTION("a check box")
    {
      auto* c = findControl<Process::Toggle>(*doc);
      REQUIRE(c);
      auto* w = WidgetFactory::Toggle::make_widget(*c, dc, &parent, &context);
      const int n = steps();
      c->setValue(!w->isChecked());
      CHECK(steps() == n);
      w->setChecked(!w->isChecked());
      CHECK(steps() == n + 1);
    }

    SECTION("a toggle with two labels")
    {
      // A control of a process in the document, so that its command finds it
      auto* proc = findControl<Process::IntSpinBox>(*doc)->parent();
      REQUIRE(proc);
      auto* c = new Process::ChooserToggle{
          {"Off", "On"}, false, "Mode", Id<Process::Port>{4242}, proc};
      auto* w = static_cast<score::ToggleButton*>(
          WidgetFactory::ChooserToggle::make_widget(*c, dc, &parent, &context));
      const int n = steps();
      const bool next = !w->isChecked();
      c->setValue(next);
      CHECK(steps() == n);
      CHECK(w->isChecked() == next);
      // Its label follows
      CHECK(w->text() == w->alternatives[next ? 1 : 0]);
      w->toggle();
      CHECK(steps() == n + 1);
      CHECK(w->text() == w->alternatives[next ? 0 : 1]);
    }

    SECTION("a text field")
    {
      auto* c = findControl<Process::LineEdit>(*doc);
      if(!c)
        SKIP("no process with a text field");
      auto* w = WidgetFactory::LineEdit::make_widget(*c, dc, &parent, &context);
      const int n = steps();
      c->setValue(std::string{"from elsewhere"});
      CHECK(steps() == n);
      // Leaving the field unchanged edits nothing
      Q_EMIT w->editingFinished();
      CHECK(steps() == n);
      w->setText("typed");
      Q_EMIT w->editingFinished();
      CHECK(steps() == n + 1);
    }
  });
}

TEST_CASE("A process is muted from its inspector, one undo step", "[integration][inspector][mute]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto* proc = score::test::add_process(
        *doc,
        QString::fromLatin1(score::uuids::toByteArray(
            Metadata<ConcreteKey_k, Automation::ProcessModel>::get().impl())),
        {});
    REQUIRE(proc);
    QWidget parent;
    QWidget* w{};
    const Inspector::InspectorWidgetFactory::InspectedObjects objs{proc};
    for(auto& f : ctx.interfaces<Inspector::InspectorWidgetList>())
      if(f.matches(objs))
        if((w = f.make(objs, dc, &parent)))
          break;
    REQUIRE(w);
    auto* mute = w->findChild<QToolButton*>(QStringLiteral("ProcessMuted"));
    REQUIRE(mute);
    CHECK(!mute->isChecked());

    const auto steps = doc->commandStack().size();
    mute->setChecked(true);
    CHECK(proc->muted());
    CHECK(doc->commandStack().size() == steps + 1);
    // Undone elsewhere: the box says so
    doc->commandStack().undo();
    CHECK(!proc->muted());
    CHECK(!mute->isChecked());
  });
}

TEST_CASE("The title of a process follows its address", "[integration][inspector]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = score::test::add_process(
        *doc,
        QString::fromLatin1(score::uuids::toByteArray(
            Metadata<ConcreteKey_k, Automation::ProcessModel>::get().impl())),
        {});
    REQUIRE(proc);
    auto& port = *proc->outlets()[0];
    port.setAddress(State::AddressAccessor{State::Address{"Window", {"title"}}});

    QWidget parent;
    const Inspector::InspectorWidgetFactory::InspectedObjects objs{proc};
    QWidget* w{};
    for(auto& f : ctx.interfaces<Inspector::InspectorWidgetList>())
      if(f.matches(objs))
        if((w = f.make(objs, doc->context(), &parent)))
          break;
    REQUIRE(w);
    const auto* title = w->findChild<QLabel*>(QStringLiteral("ProcessTitle"));
    REQUIRE(title);
    const QString own = proc->metadata().getName();
    CHECK(title->text() == "Process (" + own + " -> Window:/title)");

    port.setAddress(
        State::AddressAccessor{State::Address{"Window", {"position"}}, {0}});
    CHECK(title->text() == "Process (" + own + " -> Window:/position@[0])");

    proc->metadata().setName("Fader");
    CHECK(title->text() == "Process (Automation (float): Fader -> Window:/position@[0])");
  });
}

TEST_CASE(
    "A start offset of months is typed in seconds in the inspector, one undo step",
    "[integration][inspector][time]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto* proc = score::test::add_process(
        *doc,
        QString::fromLatin1(score::uuids::toByteArray(
            Metadata<ConcreteKey_k, Automation::ProcessModel>::get().impl())),
        {});
    REQUIRE(proc);
    score::setGlobalTimeMode(score::TimeMode::Seconds);
    struct Bars
    {
      ~Bars() { score::setGlobalTimeMode(score::TimeMode::Bars); }
    } bars;

    QWidget parent;
    QWidget* w{};
    const Inspector::InspectorWidgetFactory::InspectedObjects objs{proc};
    for(auto& f : ctx.interfaces<Inspector::InspectorWidgetList>())
      if(f.matches(objs))
        if((w = f.make(objs, dc, &parent)))
          break;
    REQUIRE(w);
    parent.resize(400, 600);
    parent.show();

    score::TimeSpinBox* offset{};
    for(auto* box : w->findChildren<score::TimeSpinBox*>())
      if(auto* form = qobject_cast<QFormLayout*>(box->parentWidget()->layout()))
        if(auto* label = qobject_cast<QLabel*>(form->labelForField(box)))
          if(label->text() == QObject::tr("Start offset"))
            offset = box;
    REQUIRE(offset);

    // Double-click, type over the selection, Return
    auto edit = [&](const QString& text) {
      const QPointF at{10., 10.};
      QMouseEvent dbl{
          QEvent::MouseButtonDblClick,
          at,
          offset->mapToGlobal(at),
          Qt::LeftButton,
          Qt::LeftButton,
          Qt::NoModifier};
      QApplication::sendEvent(offset, &dbl);
      auto* le = offset->findChild<QLineEdit*>();
      REQUIRE(le);
      const QString shown = le->text();
      score::test::keyClicks(*le, text);
      score::test::keyClick(*le, Qt::Key_Return);
      delete le;
      return shown.toStdString();
    };

    // 208 days 12:13:20
    const int64_t months = 18'015'200 * ossia::flicks_per_second<int64_t>;
    const auto steps = doc->commandStack().size();
    CHECK(edit("5004:13:20.000") == "00:00:00.000");
    CHECK(proc->startOffset().impl == months);
    CHECK(doc->commandStack().size() == steps + 1);
    CHECK(edit("5004:13:20.000") == "5004:13:20.000");
    CHECK(doc->commandStack().size() == steps + 1);

    // Undone, redone: the field follows
    doc->commandStack().undo();
    CHECK(proc->startOffset().impl == 0);
    CHECK(offset->time().impl == 0);
    doc->commandStack().redo();
    CHECK(offset->time().impl == months);
  });
}
