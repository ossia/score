// The right-click type-in box on a control of a real process node, end to end:
// the model's XYSlider inlet, the item DefaultEffectItem builds for it, the box
// the right-click raises over it, and the command the typed value leaves on the
// document's undo stack.
//
// GraphicsTypeInTest covers the box itself against a bare scene. This is the
// chain around it: a value typed into the second field has to reach the inlet
// and cost exactly one undo step, which is what a drag costs.

#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Process.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>

#include <Control/DefaultEffectItem.hpp>

#include <score/actions/Action.hpp>
#include <score/actions/ActionManager.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/graphics/RightClickWidget.hpp>
#include <score/graphics/widgets/Constants.hpp>
#include <score/graphics/widgets/QGraphicsMultiSlider.hpp>
#include <score/graphics/widgets/QGraphicsRangeSlider.hpp>
#include <score/graphics/widgets/QGraphicsXYChooser.hpp>
#include <score/graphics/widgets/QGraphicsXYZChooser.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>
#include <core/presenter/CoreActions.hpp>

#include <QAction>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QGraphicsProxyWidget>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsView>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Keyboard.hpp>
#include <score_test/Mouse.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

namespace
{
using ControlMaker = Process::ControlInlet* (*)(QObject*);

Process::ControlInlet* makePad(QObject* parent)
{
  return new Process::XYSlider{
      ossia::vec2f{0., 0.}, ossia::vec2f{1., 1.}, ossia::vec2f{0., 0.}, "Pos",
      Id<Process::Port>{0}, parent};
}

//! A process with a single control, so the node has exactly one to find.
class OneControlProcess final : public Process::ProcessModel
{
public:
  using Process::ProcessModel::m_inlets;

  OneControlProcess(
      const Id<Process::ProcessModel>& id, QObject* parent, ControlMaker make = makePad)
      : Process::ProcessModel{TimeVal::fromMsecs(1000), id, "OneControlProcess", parent}
  {
    m_inlets.push_back(make(this));
  }

  Process::ControlInlet& control() const noexcept
  {
    return *static_cast<Process::ControlInlet*>(m_inlets[0]);
  }

  static UuidKey<Process::ProcessModel> static_concreteKey() noexcept
  {
    return UuidKey<Process::ProcessModel>{"1a4f6d90-2f0a-4d0e-9a2b-6f7c1e5d3b84"};
  }
  UuidKey<Process::ProcessModel> concreteKey() const noexcept override
  {
    return static_concreteKey();
  }
  void serialize_impl(const VisitorVariant&) const override { }
  QString prettyShortName() const noexcept override { return "Pad"; }
  QString category() const noexcept override { return "Test"; }
  QStringList tags() const noexcept override { return {}; }
  Process::ProcessFlags flags() const noexcept override
  {
    return Process::ProcessFlags::SupportsAll;
  }
};

//! DefaultEffectItem rebuilds itself asynchronously: let the loop run.
void spin(int ms)
{
  QElapsedTimer t;
  t.start();
  do
  {
    QApplication::processEvents(QEventLoop::AllEvents, 5);
  } while(t.elapsed() < ms);
}

//! Where the PNGs go, as in DeviceExplorerEditorLookTest.
QString shotDir()
{
  auto d = qEnvironmentVariable("SCORE_TEST_SHOT_DIR");
  if(d.isEmpty())
    d = QDir::currentPath() + "/shots";
  QDir{}.mkpath(d);
  return d;
}

score::QGraphicsXYChooser* padItem(QGraphicsItem& root)
{
  for(auto* child : root.childItems())
  {
    if(auto* pad = dynamic_cast<score::QGraphicsXYChooser*>(child))
      return pad;
    if(auto* pad = padItem(*child))
      return pad;
  }
  return nullptr;
}

std::vector<QDoubleSpinBox*> typeInFields()
{
  std::vector<QDoubleSpinBox*> out;
  auto* proxy = score::currentRightClickWidget().data();
  if(!proxy || !proxy->widget())
    return out;

  for(auto* b : proxy->widget()->findChildren<QDoubleSpinBox*>())
    out.push_back(b);
  std::sort(out.begin(), out.end(), [](QDoubleSpinBox* a, QDoubleSpinBox* b) {
    return a->geometry().x() < b->geometry().x();
  });
  return out;
}
}

TEST_CASE(
    "a pad on a node commits one command per field typed into",
    "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);

    auto& itv
        = static_cast<Scenario::ScenarioDocumentModel&>(doc->model().modelDelegate())
              .baseInterval();
    auto presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter != nullptr);

    OneControlProcess proc{Id<Process::ProcessModel>{999}, &itv};

    QGraphicsScene scene;
    scene.setSceneRect(0, 0, 500, 400);
    auto* root = new QGraphicsRectItem;
    scene.addItem(root);

    QGraphicsView view{&scene};
    view.resize(520, 420);

    auto* node = new Process::DefaultEffectItem{false, proc, presenter->context(), root};
    spin(80);

    auto* pad = padItem(*node);
    REQUIRE(pad != nullptr);

    // Qt sends no focus event outside an active window, and the type-in box
    // lives or dies by the focus.
    if(!score::test::showAndActivate(view))
      SKIP("this platform never activates the window");
    spin(20);

    auto inView
        = [&](QPointF padPos) { return view.mapFromScene(pad->mapToScene(padPos)); };
    auto value = [&] { return ossia::convert<ossia::vec2f>(proc.control().value()); };

    const auto commandsBefore = doc->commandStack().size();

    score::test::mouseClick(*view.viewport(), inView({50, 50}), Qt::RightButton);
    spin(20);

    auto boxes = typeInFields();
    REQUIRE(boxes.size() == 2);

    // Both fields over the pad, for the eye as well as the assertions.
    view.grab().save(shotDir() + "/xy-pad-type-in.png");

    // The right-click itself is not an edit of the value.
    CHECK(doc->commandStack().size() == commandsBefore);

    auto typeInto = [&](QDoubleSpinBox& b, const QString& text) {
      score::test::keyClick(b, Qt::Key_A, Qt::ControlModifier);
      score::test::keyClicks(b, text);
      spin(20);
    };

    typeInto(*boxes[0], "0.25");

    // The y field is reachable: this used to take the whole box down.
    const QPointF yCentre = score::currentRightClickWidget()->mapToScene(
        QPointF{boxes[1]->geometry().center()});
    score::test::mouseClick(*view.viewport(), view.mapFromScene(yCentre));
    spin(20);
    REQUIRE(score::currentRightClickWidget() != nullptr);

    typeInto(*boxes[1], "0.75");
    score::test::keyClick(*boxes[1], Qt::Key_Return);
    spin(40);

    CHECK(score::currentRightClickWidget() == nullptr);
    CHECK(value()[0] == Catch::Approx(0.25f));
    CHECK(value()[1] == Catch::Approx(0.75f));

    // One command per field, not one per keystroke: the x edit and the y edit.
    CHECK(doc->commandStack().size() == commandsBefore + 2);

    // ... and each undoes on its own.
    auto* undo = ctx.actions.action<Actions::Undo>().action();
    REQUIRE(undo->isEnabled());
    undo->trigger();
    spin(20);
    CHECK(value()[1] == Catch::Approx(0.f));
    CHECK(value()[0] == Catch::Approx(0.25f));

    score::closeRightClickWidget();
  });
}

namespace
{
template <typename T, auto... Args>
Process::ControlInlet* scalar(QObject* parent)
{
  return new T{Args..., "Control", Id<Process::Port>{0}, parent};
}

template <typename T>
Process::ControlInlet* onRelease(QObject* parent)
{
  auto* p = new T{0, 10, 2, "Control", Id<Process::Port>{0}, parent};
  p->noValueChangeOnMove = true;
  return p;
}

template <typename T>
Process::ControlInlet* span(QObject* parent)
{
  auto* p = new T{0, 10, ossia::vec2f{2., 8.}, "Control", Id<Process::Port>{0}, parent};
  p->setDomain(ossia::make_domain(0.f, 10.f));
  return p;
}

const std::vector<std::pair<const char*, ControlMaker>> type_in_controls{
    {"slider", scalar<Process::FloatSlider, 0, 10, 2>},
    {"log slider", scalar<Process::LogFloatSlider, 1, 10, 2>},
    {"int slider", scalar<Process::IntSlider, 0, 10, 2>},
    {"knob", scalar<Process::FloatKnob, 0, 10, 2>},
    {"spin box", scalar<Process::FloatSpinBox, 0, 10, 2>},
    {"int spin box", scalar<Process::IntSpinBox, 0, 10, 2>},
    {"spin box, on release", onRelease<Process::FloatSpinBox>},
    {"int spin box, on release", onRelease<Process::IntSpinBox>},
    {"time", scalar<Process::TimeChooser, 0, 10, 2>},
    {"grid",
     [](QObject* parent) -> Process::ControlInlet* {
  return new Process::GridChooser{
      ossia::vec2f{2.f, 0.f}, 0xF, 16, 10., "Period", "Control", Id<Process::Port>{0},
      parent};
}},
    {"range slider", span<Process::FloatRangeSlider>},
    {"int range slider", span<Process::IntRangeSlider>},
    {"range spin boxes", span<Process::FloatRangeSpinBox>},
    {"int range spin boxes", span<Process::IntRangeSpinBox>},
    {"xy",
     [](QObject* parent) -> Process::ControlInlet* {
  return new Process::XYSlider{
      ossia::vec2f{0.f, 0.f}, ossia::vec2f{10.f, 10.f}, ossia::vec2f{2.f, 2.f},
      "Control", Id<Process::Port>{0}, parent};
}},
    {"xyz",
     [](QObject* parent) -> Process::ControlInlet* {
  return new Process::XYZSlider{
      ossia::vec3f{0.f, 0.f, 0.f}, ossia::vec3f{10.f, 10.f, 10.f},
      ossia::vec3f{2.f, 2.f, 2.f}, "Control", Id<Process::Port>{0}, parent};
}},
    {"xy spin boxes",
     [](QObject* parent) -> Process::ControlInlet* {
  return new Process::XYSpinboxes{
      ossia::vec2f{0.f, 0.f}, ossia::vec2f{10.f, 10.f}, ossia::vec2f{2.f, 2.f}, false,
      "Control", Id<Process::Port>{0}, parent};
}},
    {"xyz spin boxes",
     [](QObject* parent) -> Process::ControlInlet* {
  return new Process::XYZSpinboxes{
      ossia::vec3f{0.f, 0.f, 0.f}, ossia::vec3f{10.f, 10.f, 10.f},
      ossia::vec3f{2.f, 2.f, 2.f}, false, "Control", Id<Process::Port>{0}, parent};
}},
    {"multi slider", [](QObject* parent) -> Process::ControlInlet* {
  auto* p = new Process::MultiSlider{
      ossia::vec3f{0.2f, 0.2f, 0.2f}, "Control", Id<Process::Port>{0}, parent};
  p->setDomain(ossia::make_domain(0.f, 10.f));
  return p;
}}};

//! As a keyboard does: Qt first asks whether the key is a shortcut
void pressEnter(QWidget& w)
{
  const QPointer guard{&w};
  score::test::keyEvent(w, QEvent::ShortcutOverride, Qt::Key_Return, Qt::NoModifier, "\r");
  if(guard)
    score::test::keyClick(w, Qt::Key_Return, Qt::NoModifier, "\r");
}

QAbstractSpinBox* typeInField()
{
  auto* proxy = score::currentRightClickWidget().data();
  if(!proxy || !proxy->widget())
    return nullptr;
  if(auto* box = qobject_cast<QAbstractSpinBox*>(proxy->widget()))
    return box;
  return proxy->widget()->findChild<QAbstractSpinBox*>();
}
}

TEST_CASE(
    "a right-click on a control of a node is not an undo step",
    "[integration][nodal][gui]")
{
  const auto& [name, make]
      = type_in_controls[GENERATE(range(std::size_t{0}, type_in_controls.size()))];
  CAPTURE(name);
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& stack = doc->commandStack();

    auto& interval
        = static_cast<Scenario::ScenarioDocumentModel&>(doc->model().modelDelegate())
              .baseInterval();
    OneControlProcess proc{Id<Process::ProcessModel>{999}, &interval, make};
    auto* inlet = &proc.control();
    auto* factory = ctx.interfaces<Process::PortFactoryList>().get(inlet->concreteKey());
    REQUIRE(factory);

    QObject holder;
    QGraphicsScene scene;
    scene.setSceneRect(0, 0, 500, 400);
    std::unique_ptr<QGraphicsItem> item{
        factory->makeControlItem(*inlet, doc->context(), nullptr, &holder)};
    REQUIRE(item);
    scene.addItem(item.get());

    QGraphicsView view{&scene};
    view.resize(520, 420);
    view.show();
    spin(20);

    const QPoint centre = view.mapFromScene(item->sceneBoundingRect().center());
    const auto initial = inlet->value();
    const int steps = stack.size();
    auto rightClick = [&] {
      score::test::mouseClick(*view.viewport(), centre, Qt::RightButton);
      spin(20);
    };

    rightClick();
    CHECK(stack.size() == steps);
    REQUIRE(typeInField());

    score::test::keyClick(*typeInField(), Qt::Key_Escape);
    spin(40);
    CHECK(score::currentRightClickWidget() == nullptr);
    CHECK(stack.size() == steps);
    CHECK(inlet->value() == initial);

    // Enter without typing
    auto* undo = ctx.actions.action<Actions::Undo>().action();
    REQUIRE(undo->isEnabled() == stack.canUndo());
    rightClick();
    REQUIRE(typeInField());
    pressEnter(*typeInField());
    spin(40);
    CHECK(score::currentRightClickWidget() == nullptr);
    CHECK(stack.size() == steps);
    CHECK(inlet->value() == initial);
    CHECK(undo->isEnabled() == stack.canUndo());

    rightClick();
    REQUIRE(typeInField());
    score::test::keyClick(*typeInField(), Qt::Key_A, Qt::ControlModifier);
    score::test::keyClicks(*typeInField(), "7");
    spin(20);
    pressEnter(*typeInField());
    spin(40);
    CHECK(score::currentRightClickWidget() == nullptr);
    CHECK(inlet->value() != initial);
    CHECK(stack.size() == steps + 1);

    REQUIRE(undo->isEnabled());
    undo->trigger();
    CHECK(inlet->value() == initial);

    // Pressing and releasing the left button records a step only if it edits
    const int before = stack.currentIndex();
    score::test::mouseClick(*view.viewport(), centre);
    spin(20);
    CHECK((stack.currentIndex() == before + 1) == (inlet->value() != initial));

    // Between two integers, then there again
    const QPoint beside = centre + QPoint{4, 0};
    score::test::mouseClick(*view.viewport(), beside);
    spin(20);
    const auto there = inlet->value();
    const int index = stack.currentIndex();
    score::test::mouseClick(*view.viewport(), beside);
    spin(20);
    CHECK(inlet->value() == there);
    CHECK(stack.currentIndex() == index);

    // So does a double-click, which goes to the default: with the click before
    // it, as many steps as there are changes
    inlet->setValue(initial);
    std::vector<ossia::value> values{inlet->value()};
    QObject::connect(
        inlet, &Process::ControlInlet::valueChanged, &holder,
        [&](const ossia::value& v) { values.push_back(v); });
    const int clicked = stack.currentIndex();
    score::test::mouseDoubleClick(*view.viewport(), centre);
    spin(20);
    CHECK(stack.currentIndex() - clicked == std::ssize(values) - 1);

    score::closeRightClickWidget();
    scene.removeItem(item.get());
  });
}

namespace
{
template <typename... Items>
QGraphicsItem* findControl(QGraphicsItem& root)
{
  for(auto* child : root.childItems())
  {
    if((dynamic_cast<Items*>(child) || ...))
      return child;
    if(auto* found = findControl<Items...>(*child))
      return found;
  }
  return nullptr;
}

//! With what deleteLater() leaves for the loop of the application
void settle()
{
  spin(40);
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}
}

TEST_CASE(
    "the type-in box of a control goes away with it", "[integration][nodal][gui]")
{
  const std::string name
      = GENERATE("range slider", "int range slider", "xy", "xyz", "multi slider");
  enum Gone
  {
    Rebuilt,
    Deleted,
    //! As the value that is typed changes the ports of the process
    WhileTyping
  };
  const auto gone = GENERATE(Rebuilt, Deleted, WhileTyping);
  CAPTURE(name, int(gone));
  const auto make
      = std::ranges::find(type_in_controls, name, [](auto& c) -> std::string {
          return c.first;
        })->second;

  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& stack = doc->commandStack();
    auto& interval
        = static_cast<Scenario::ScenarioDocumentModel&>(doc->model().modelDelegate())
              .baseInterval();
    auto* presenter
        = score::IDocument::try_presenterDelegate<Scenario::ScenarioDocumentPresenter>(
            *doc);
    REQUIRE(presenter);
    OneControlProcess proc{Id<Process::ProcessModel>{999}, &interval, make};
    auto& inlet = proc.control();

    QGraphicsScene scene;
    scene.setSceneRect(0, 0, 500, 400);
    auto* root = new QGraphicsRectItem;
    scene.addItem(root);
    QGraphicsView view{&scene};
    view.resize(520, 420);
    auto* node = new Process::DefaultEffectItem{false, proc, presenter->context(), root};
    spin(80);
    view.show();
    spin(20);

    auto* control = findControl<
        score::QGraphicsRangeSlider, score::QGraphicsXYChooser,
        score::QGraphicsXYZChooser, score::QGraphicsMultiSlider>(*node);
    REQUIRE(control);
    const auto initial = inlet.value();
    const int steps = stack.size();
    score::test::mouseClick(
        *view.viewport(), view.mapFromScene(control->sceneBoundingRect().center()),
        Qt::RightButton);
    spin(20);
    QPointer box = typeInField();
    REQUIRE(box);

    if(gone == WhileTyping)
      QObject::connect(
          &inlet, &Process::ControlInlet::valueChanged, node,
          [&] { proc.inletsChanged(); });
    score::test::keyClick(*box, Qt::Key_A, Qt::ControlModifier);
    score::test::keyClicks(*box, "7");
    if(gone == Rebuilt)
      proc.inletsChanged();
    else if(gone == Deleted)
      delete std::exchange(node, nullptr);
    settle();

    const auto typed = inlet.value();
    CHECK(typed != initial);
    CHECK(score::currentRightClickWidget() == nullptr);
    CHECK(stack.size() == steps + 1);

    // As the keyboard does, whatever is still there
    score::test::keyClicks(*view.viewport(), "3");
    score::test::keyClick(*view.viewport(), Qt::Key_Return);
    if(box)
    {
      score::test::keyClicks(*box, "3");
      score::test::keyClick(*box, Qt::Key_Return);
    }
    settle();
    CHECK(box == nullptr);
    CHECK(inlet.value() == typed);
    CHECK(stack.size() == steps + 1);

    stack.undo();
    CHECK(inlet.value() == initial);
    score::closeRightClickWidget();
    delete node;
  });
}

TEST_CASE(
    "a multi slider sends the same for a typed value and a drag to it",
    "[integration][nodal][gui]")
{
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& interval
        = static_cast<Scenario::ScenarioDocumentModel&>(doc->model().modelDelegate())
              .baseInterval();
    // Commands find the control by its process
    OneControlProcess proc{
        Id<Process::ProcessModel>{999}, &interval, [](QObject* parent) -> Process::ControlInlet* {
      return new Process::MultiSlider{
          ossia::vec3f{0.2f, 0.2f, 0.2f}, "Control", Id<Process::Port>{0}, parent};
    }};
    auto& inlet = static_cast<Process::MultiSlider&>(proc.control());
    inlet.setDomain(ossia::make_domain(0.f, 10.f));

    auto* factory = ctx.interfaces<Process::PortFactoryList>().get(inlet.concreteKey());
    REQUIRE(factory);
    QObject holder;
    QGraphicsScene scene;
    scene.setSceneRect(0, 0, 500, 400);
    std::unique_ptr<QGraphicsItem> item{
        factory->makeControlItem(inlet, doc->context(), nullptr, &holder)};
    REQUIRE(item);
    scene.addItem(item.get());
    QGraphicsView view{&scene};
    view.resize(520, 420);
    view.show();
    spin(20);

    const auto sent = [&] { return ossia::convert<ossia::vec3f>(inlet.value())[0]; };
    const auto at = [&](double position) {
      return view.mapFromScene(
          item->mapToScene(QPointF{position * score::defaultSliderSize.width(), 4.}));
    };

    score::test::mouseClick(*view.viewport(), at(0.7));
    spin(20);
    const float dragged = sent();
    REQUIRE(dragged == Catch::Approx(7.f));

    score::test::mouseClick(*view.viewport(), at(0.3));
    spin(20);
    REQUIRE(sent() != dragged);

    score::test::mouseClick(*view.viewport(), at(0.5), Qt::RightButton);
    spin(20);
    REQUIRE(typeInField());
    score::test::keyClick(*typeInField(), Qt::Key_A, Qt::ControlModifier);
    score::test::keyClicks(*typeInField(), "7");
    score::test::keyClick(*typeInField(), Qt::Key_Return);
    spin(40);
    CHECK(sent() == Catch::Approx(dragged));

    scene.removeItem(item.get());
  });
}
