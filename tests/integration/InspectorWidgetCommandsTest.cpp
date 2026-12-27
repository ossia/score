// A control's widget in the inspector shows a value set elsewhere (a preset,
// an undo, the execution) without turning it into a command: one user action,
// one undo step. A change made in the widget is one.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Keyboard.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <Process/Dataflow/ControlWidgets.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Document/BaseScenario/BaseScenario.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/document/DocumentInterface.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTextCursor>
#include <QTextDocument>
#include <QToolButton>

#include <score/widgets/ControlWidgets.hpp>
#include <score/widgets/TimeMode.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <ossia/detail/flicks.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

#include <Inspector/InspectorWidgetList.hpp>

#include <Curve/CurveModel.hpp>
#include <Curve/Point/CurvePointModel.hpp>

#include <Automation/AutomationModel.hpp>
#include <Mapping/MappingModel.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Scenario/Document/Tempo/TempoProcess.hpp>

#include <memory>
#include <vector>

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

template <typename T>
T* addProcess(score::Document& doc)
{
  return static_cast<T*>(score::test::add_process(
      doc,
      QString::fromLatin1(
          score::uuids::toByteArray(Metadata<ConcreteKey_k, T>::get().impl())),
      {}));
}

QWidget* inspect(
    const IdentifiedObjectAbstract& obj, const score::DocumentContext& ctx,
    QWidget& parent)
{
  const Inspector::InspectorWidgetFactory::InspectedObjects objs{&obj};
  for(auto& f : ctx.app.interfaces<Inspector::InspectorWidgetList>())
    if(f.matches(objs))
      if(auto* w = f.make(objs, ctx, &parent))
        return w;
  return nullptr;
}

//! Enters and leaves every decimal field, by the focus and by Return
int leaveDecimalFields(QWidget& inspector)
{
  const auto boxes = inspector.findChildren<QDoubleSpinBox*>();
  for(auto* box : boxes)
  {
    QFocusEvent in{QEvent::FocusIn, Qt::MouseFocusReason};
    QApplication::sendEvent(box, &in);
    QFocusEvent out{QEvent::FocusOut, Qt::MouseFocusReason};
    QApplication::sendEvent(box, &out);
    score::test::keyClick(*box, Qt::Key_Return);
  }
  return boxes.size();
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

    SECTION("a decimal spin box left as it is")
    {
      // In the document, so that its command would find it
      auto* proc = findControl<Process::IntSpinBox>(*doc)->parent();
      REQUIRE(proc);
      auto* c = new Process::FloatSpinBox{
          0.f, 1.f, 0.f, "Decimals", Id<Process::Port>{4243}, proc};
      c->setValue(0.12345f);
      auto* w = WidgetFactory::FloatSpinBox::make_widget(*c, dc, &parent, &context);
      const int n = steps();
      score::test::keyClick(*w, Qt::Key_Return);
      CHECK(c->value() == ossia::value{0.12345f});
      CHECK(steps() == n);
      w->setValue(0.5);
      CHECK(c->value() == ossia::value{0.5f});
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

TEST_CASE(
    "A text that a field shows otherwise is saved as it is", "[integration][inspector][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto steps = [&] { return doc->commandStack().size(); };
    auto* c = findControl<Process::LineEdit>(*doc);
    REQUIRE(c);
    QWidget parent;
    QObject context;

    // Non-breaking spaces, and line ends, which a text document changes
    const ossia::value saved{std::string{"100\u00a0Hz\r\nloud"}};
    const ossia::value played{std::string{"200\u00a0Hz"}};
    const ossia::value plain{std::string{"plain"}};

    SECTION("in the node")
    {
      for(const bool at_the_end : {false, true})
      {
        CAPTURE(at_the_end);
        c->noValueChangeOnMove = at_the_end;
        c->setValue(saved);
        const std::unique_ptr<score::QGraphicsLineEdit> item{
            WidgetFactory::LineEdit::make_item(*c, *c, dc, nullptr, &context)};
        const auto shown = item->toPlainText();
        const auto n = steps();
        const auto nothing_edited = [&] {
          item->editingFinished();
          CHECK(steps() == n);
          CHECK(c->value() == saved);
        };
        nothing_edited();

        for(const auto& v : {played, plain, played, saved})
        {
          c->setExecutionValue(v);
          nothing_edited();
        }
        c->setExecutionValue(played);
        CHECK(item->toPlainText() == "200 Hz");
        score::test::base_interval(*doc).reset();
        nothing_edited();
        CHECK(item->toPlainText() == shown);

        // An edit is one step; undoing it is none
        item->setPlainText("typed");
        item->editingFinished();
        CHECK(steps() == n + 1);
        CHECK(c->value() == ossia::value{std::string{"typed"}});
        doc->commandStack().undo();
        CHECK(doc->commandStack().canRedo());
        CHECK(c->value() == saved);
        CHECK(item->toPlainText() == shown);

        // The saved text typed over the one that plays, then that one again
        c->setValue(plain);
        c->setExecutionValue(played);
        item->setPlainText("plain");
        item->editingFinished();
        CHECK(c->value() == plain);
        item->setPlainText("200 Hz");
        item->editingFinished();
        CHECK(c->value() == ossia::value{std::string{"200 Hz"}});
      }
    }

    SECTION("an edit in the node keeps every character")
    {
      c->noValueChangeOnMove = false;
      c->setValue(saved);
      const std::unique_ptr<score::QGraphicsLineEdit> item{
          WidgetFactory::LineEdit::make_item(*c, *c, dc, nullptr, &context)};
      QTextCursor cursor{item->document()};
      cursor.movePosition(QTextCursor::End);
      cursor.insertText(QString::fromUtf8(" \u202f\u00e9\u200b\U0001F3B9"));
      CHECK(
          c->value()
          == ossia::value{std::string{"100\u00a0Hz\nloud \u202f\u00e9\u200b\U0001F3B9"}});
      // A non-breaking space is not a space: one typed over the other is an edit
      c->setValue(played);
      item->setPlainText("200 Hz");
      CHECK(c->value() == ossia::value{std::string{"200 Hz"}});
      item->setPlainText(QString::fromUtf8("200\u00a0Hz"));
      CHECK(c->value() == played);
    }

    SECTION("in the inspector")
    {
      auto* w = WidgetFactory::LineEdit::make_widget(*c, dc, &parent, &context);
      const auto n = steps();
      const std::vector<ossia::value> values{
          saved, ossia::value{std::string{"not utf8 \xff"}},
          ossia::value{std::string(40000, 'a')}, ossia::value{3}};
      for(const auto& v : values)
      {
        c->setValue(v);
        Q_EMIT w->editingFinished();
        CHECK(steps() == n);
        CHECK(c->value() == v);
      }
    }
  });
}

TEST_CASE(
    "A file field left unchanged keeps the path as it was saved",
    "[integration][inspector][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto folder = score::test::canonical(dir.path());
    auto* doc = score::test::project_document(ctx, folder);
    auto& dc = doc->context();
    auto* proc = findControl<Process::IntSpinBox>(*doc)->parent();
    QWidget parent;
    QObject context;

    // Saved before the document was in this folder: an absolute path
    const ossia::value path{QString{folder + "/kick.wav"}.toStdString()};
    const auto check = [&](auto& c, QLineEdit* w) {
      const auto n = doc->commandStack().size();
      Q_EMIT w->editingFinished();
      CHECK(doc->commandStack().size() == n);
      CHECK(c.value() == path);
      w->setText(folder + "/snare.wav");
      Q_EMIT w->editingFinished();
      CHECK(doc->commandStack().size() == n + 1);
      CHECK(c.value() == ossia::value{std::string{"<PROJECT>:snare.wav"}});
    };
    auto* file = new Process::FileChooser{"", "", "File", Id<Process::Port>{4243}, proc};
    file->setValue(path);
    check(*file, WidgetFactory::FileChooser::make_widget(*file, dc, &parent, &context));
    auto* dirs = new Process::FolderChooser{"", "Folder", Id<Process::Port>{4244}, proc};
    dirs->setValue(path);
    check(*dirs, WidgetFactory::FolderChooser::make_widget(*dirs, dc, &parent, &context));
  });
}

TEST_CASE(
    "A range that leaves the value out does not edit it", "[integration][inspector][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto* proc = findControl<Process::IntSpinBox>(*doc)->parent();
    QWidget parent;
    QObject context;

    const auto check = [&](auto& c, auto* w, auto narrow, auto wide, ossia::value value) {
      const auto n = doc->commandStack().size();
      c.setDomain(narrow);
      CHECK(w->value() == 10);
      CHECK(c.value() == value);
      c.setDomain(wide);
      CHECK(w->value() == 50);
      CHECK(doc->commandStack().size() == n);
    };
    auto* i = new Process::IntSpinBox{0, 100, 50, "Int", Id<Process::Port>{4245}, proc};
    check(
        *i, WidgetFactory::IntSpinBox::make_widget(*i, dc, &parent, &context),
        State::Domain{ossia::make_domain(0, 10)}, State::Domain{ossia::make_domain(0, 100)},
        50);
    auto* f = new Process::FloatSpinBox{0.f, 100.f, 50.f, "Float", Id<Process::Port>{4246}, proc};
    check(
        *f, WidgetFactory::FloatSpinBox::make_widget(*f, dc, &parent, &context),
        State::Domain{ossia::make_domain(0.f, 10.f)},
        State::Domain{ossia::make_domain(0.f, 100.f)}, 50.f);
  });
}

TEST_CASE("A process is bypassed and muted from its inspector, one undo step each", "[integration][inspector][mute]")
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
    auto* button = w->findChild<QToolButton*>(QStringLiteral("ProcessState"));
    REQUIRE(button);
    CHECK(button->toolButtonStyle() == Qt::ToolButtonIconOnly);
    CHECK(button->text().isEmpty());
    const QString running = button->accessibleName();

    const auto click = [&](Qt::KeyboardModifiers mods) {
      const QPointF at = button->rect().center();
      for(auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
      {
        QMouseEvent ev{
            type,
            at,
            button->mapToGlobal(at),
            Qt::LeftButton,
            type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
            mods};
        QCoreApplication::sendEvent(button, &ev);
      }
    };
    const auto steps = doc->commandStack().size();
    click(Qt::NoModifier);
    CHECK(proc->bypassed());
    CHECK(doc->commandStack().size() == steps + 1);
    CHECK(button->accessibleName() != running);
    // An automation has nothing to pass
    CHECK(button->toolTip().contains("silent"));

    click(Qt::ShiftModifier);
    CHECK(proc->muted());
    CHECK_FALSE(proc->bypassed());
    CHECK(doc->commandStack().size() == steps + 2);

    // Undone elsewhere: the button says so
    doc->commandStack().undo();
    CHECK(proc->bypassed());
    doc->commandStack().undo();
    CHECK(proc->nodeState() == Process::NodeState::On);
    CHECK(button->accessibleName() == running);
  });
}

TEST_CASE("An interval is made scriptable by a button", "[integration][inspector][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = score::IDocument::modelDelegate<Scenario::ScenarioDocumentModel>(*doc)
                    .baseInterval();
    QWidget parent;
    const auto widgets
        = ctx.interfaces<Inspector::InspectorWidgetList>().make(doc->context(), {&itv}, &parent);
    REQUIRE(!widgets.empty());
    auto* button = widgets.front()->findChild<QToolButton*>(QStringLiteral("IntervalScriptable"));
    REQUIRE(button);
    CHECK(button->toolTip().startsWith("Scriptable"));
    const auto steps = doc->commandStack().size();
    const bool before = itv.scriptable();
    button->click();
    CHECK(itv.scriptable() == !before);
    CHECK(doc->commandStack().size() == steps + 1);
    doc->commandStack().undo();
    CHECK(itv.scriptable() == before);
    CHECK(button->isChecked() == before);
  });
}

TEST_CASE("The inspector of a process follows its name and its address", "[integration][inspector]")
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
    // The title says what it is, the fields under it how it is called and where
    // it goes
    const auto* name = w->findChild<QLineEdit*>(QStringLiteral("ProcessName"));
    REQUIRE(name);
    CHECK(name->text() == proc->metadata().getName());
    proc->metadata().setName("Fader");
    CHECK(name->text() == "Fader");

    const auto shown = [&](const QString& address) {
      for(const auto* field : w->findChildren<QLineEdit*>())
        if(field->text() == address)
          return true;
      return false;
    };
    CHECK(shown("Window:/title"));
    port.setAddress(
        State::AddressAccessor{State::Address{"Window", {"position"}}, {0}});
    CHECK(shown("Window:/position@[0]"));
    CHECK(!shown("Window:/title"));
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

TEST_CASE(
    "Leaving a decimal field of an inspector does not round its value",
    "[integration][inspector][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    const auto steps = [&] { return doc->commandStack().size(); };
    QWidget parent;
    const double third = 1. / 3.;

    SECTION("an automation")
    {
      auto* proc = addProcess<Automation::ProcessModel>(*doc);
      REQUIRE(proc);
      proc->setMin(-float(third));
      proc->setMax(float(third));
      auto* w = inspect(*proc, dc, parent);
      REQUIRE(w);
      const auto n = steps();
      REQUIRE(leaveDecimalFields(*w) == 2);
      CHECK(steps() == n);
      CHECK(proc->min() == -float(third));
      CHECK(proc->max() == float(third));

      auto* min = w->findChildren<QDoubleSpinBox*>()[0];
      min->selectAll();
      score::test::keyClicks(*min, "-2");
      score::test::keyClick(*min, Qt::Key_Return);
      CHECK(steps() == n + 1);
      CHECK(proc->min() == -2.);
    }

    SECTION("a mapping")
    {
      auto* proc = addProcess<Mapping::ProcessModel>(*doc);
      REQUIRE(proc);
      proc->setSourceMin(-third);
      proc->setSourceMax(third);
      proc->setTargetMin(-2. * third);
      proc->setTargetMax(2. * third);
      auto* w = inspect(*proc, dc, parent);
      REQUIRE(w);
      const auto n = steps();
      REQUIRE(leaveDecimalFields(*w) == 4);
      CHECK(steps() == n);
      CHECK(proc->sourceMin() == -third);
      CHECK(proc->sourceMax() == third);
      CHECK(proc->targetMin() == -2. * third);
      CHECK(proc->targetMax() == 2. * third);
    }

    SECTION("a sound")
    {
      auto* proc = addProcess<Media::Sound::ProcessModel>(*doc);
      REQUIRE(proc);
      proc->setNativeTempo(100. + third);
      auto* w = inspect(*proc, dc, parent);
      REQUIRE(w);
      const auto n = steps();
      REQUIRE(leaveDecimalFields(*w) >= 1);
      CHECK(steps() == n);
      CHECK(proc->nativeTempo() == 100. + third);
    }

    SECTION("a point of an automation")
    {
      auto* proc = addProcess<Automation::ProcessModel>(*doc);
      REQUIRE(proc);
      proc->setParentDuration(ExpandMode::ForceGrow, TimeVal::fromMsecs(1000));
      auto* point = proc->curve().points().back();
      const Curve::Point pos{0.50049, third};
      point->setPos(pos);
      auto* w = inspect(*point, dc, parent);
      REQUIRE(w);
      const auto n = steps();
      CHECK(w->findChild<QDoubleSpinBox*>()->value() == 0.3333);
      REQUIRE(leaveDecimalFields(*w) == 1);
      CHECK(steps() == n);
      CHECK(proc->curve().points().back()->pos() == pos);
    }

    SECTION("a point of a tempo curve")
    {
      auto* proc = addProcess<Scenario::TempoProcess>(*doc);
      REQUIRE(proc);
      proc->setParentDuration(ExpandMode::ForceGrow, TimeVal::fromMsecs(1000));
      auto* point = proc->curve().points().back();
      const Curve::Point pos{0.50049, 0.3456789};
      point->setPos(pos);
      auto* w = inspect(*point, dc, parent);
      REQUIRE(w);
      const auto n = steps();
      CHECK(w->findChild<QDoubleSpinBox*>()->value() == 185.9259);
      REQUIRE(leaveDecimalFields(*w) == 1);
      CHECK(steps() == n);
      CHECK(proc->curve().points().back()->pos() == pos);

      // Its value typed, its time stays
      w->findChild<QDoubleSpinBox*>()->setValue(120.);
      CHECK(steps() == n + 1);
      CHECK(proc->curve().points().back()->pos().x() == pos.x());
    }
  });
}

#include <Scenario/Document/BaseScenario/BaseScenario.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>

#include <score/document/DocumentInterface.hpp>

TEST_CASE("The help of a sync's latch starts with its name", "[integration][inspector]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& root = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    auto& sync = root.baseScenario().endTimeSync();

    QWidget parent;
    const Inspector::InspectorWidgetFactory::InspectedObjects objs{&sync};
    QWidget* w{};
    for(auto& f : ctx.interfaces<Inspector::InspectorWidgetList>())
      if(f.matches(objs))
        if((w = f.make(objs, dc, &parent)))
          break;
    REQUIRE(w);

    // The help panel shows the first line as a title
    int latches = 0;
    for(auto btn : w->findChildren<QToolButton*>())
      if(btn->toolTip() == "Latch trigger")
      {
        latches++;
        CHECK(btn->statusTip().section('\n', 0, 0).toStdString() == "Latch trigger");
        CHECK(btn->statusTip().count('\n') == 1);
        CHECK(!btn->statusTip().contains("timesync"));
      }
    CHECK(latches == 1);
  });
}

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/widgets/QuantificationWidget.hpp>

TEST_CASE(
    "The inspector of an interval makes no command for a group or a rate it is shown",
    "[integration][inspector][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    Scenario::Command::Macro m{new Scenario::Command::AddProcessInNewBoxMacro, dc};
    auto& itv = m.createBox(
        score::test::base_scenario(*doc), TimeVal::fromMsecs(1000),
        TimeVal::fromMsecs(2000), 0.2);
    m.commit();

    QWidget parent;
    const Inspector::InspectorWidgetFactory::InspectedObjects objs{&itv};
    QWidget* w{};
    for(auto& f : ctx.interfaces<Inspector::InspectorWidgetList>())
      if(f.matches(objs))
        if((w = f.make(objs, dc, &parent)))
          break;
    REQUIRE(w);
    QSpinBox* group{};
    for(auto box : w->findChildren<QSpinBox*>())
      if(box->minimum() == -1 && box->maximum() == Scenario::IntervalModel::maxExclusiveGroup)
        group = box;
    REQUIRE(group);
    auto rate = w->findChild<score::QuantificationWidget*>();
    REQUIRE(rate);

    const int steps = doc->commandStack().size();
    itv.setExclusiveGroup(5);
    CHECK(group->value() == 5);
    itv.setExclusiveGroup(5000);
    CHECK(itv.exclusiveGroup() == Scenario::IntervalModel::maxExclusiveGroup);
    CHECK(group->value() == itv.exclusiveGroup());
    CHECK(doc->commandStack().size() == steps);

    // A file holding a group past the limit, as a script could make one
    itv.setExclusiveGroup(5);
    auto file = score::test::save_as_json(*doc);
    REQUIRE(file.count("\"ExclusiveGroup\":5") == 1);
    file.replace("\"ExclusiveGroup\":5", "\"ExclusiveGroup\":5000");
    auto loaded = ctx.docManager.loadDocument(
        ctx, "group", file, JSONObject::type(),
        *ctx.interfaces<score::DocumentDelegateList>().begin());
    REQUIRE(loaded);
    CHECK(
        score::test::base_scenario(*loaded).intervals.at(itv.id()).exclusiveGroup()
        == Scenario::IntervalModel::maxExclusiveGroup);

    // A rate the menu does not have, as a script gives with "3/4"
    itv.setQuantizationRate(4.);
    CHECK(rate->quantification() == 4.);
    itv.setQuantizationRate(4. / 3.);
    CHECK(itv.quantizationRate() == 4. / 3.);
    CHECK(doc->commandStack().size() == steps);

    // What the user does is an edit
    group->setValue(3);
    Q_EMIT group->editingFinished();
    CHECK(itv.exclusiveGroup() == 3);
    CHECK(doc->commandStack().size() == steps + 1);
  });
}

TEST_CASE("Each choice of a quantization has its sign", "[inspector][quantization]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const auto drawn = [](const QIcon& icon) {
      return icon.pixmap(QSize{16, 16}, 1.).toImage();
    };
    // What leaves it to something else has none
    CHECK(score::quantizationIcon(-1.).isNull());
    const auto none = drawn(score::quantizationIcon(0.)),
               bars = drawn(score::quantizationIcon(0.5)),
               bar = drawn(score::quantizationIcon(1.)),
               beat = drawn(score::quantizationIcon(4.));
    const auto ink = [](const QImage& img) {
      int n = 0;
      for(int y = 0; y < img.height(); y++)
        for(int x = 0; x < img.width(); x++)
          n += qAlpha(img.pixel(x, y)) > 40;
      return n;
    };
    CHECK(ink(none) > 0);
    CHECK(ink(none) < ink(beat));
    CHECK(ink(beat) < ink(bar));
    CHECK(bar == bars);

    const score::QuantificationWidget list;
    const auto choices = score::QuantificationWidget::choices();
    REQUIRE(list.count() == int(choices.size()));
    for(int i = 0; i < list.count(); i++)
      CHECK(list.itemIcon(i).isNull() == (choices[i].second < 0.));
  });
}
