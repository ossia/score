#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Process.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/graphics/RightClickWidget.hpp>
#include <score/graphics/widgets/QGraphicsXYSpinbox.hpp>
#include <score/graphics/widgets/QGraphicsXYZSpinbox.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <ossia/network/domain/domain.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QAbstractSpinBox>
#include <QGraphicsProxyWidget>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QSpinBox>

#include <algorithm>
#include <limits>
#include <memory>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Keyboard.hpp>
#include <score_test/Mouse.hpp>

namespace
{
using ControlMaker = Process::ControlInlet* (*)(QObject* parent);

class OneControlProcess final : public Process::ProcessModel
{
public:
  using Process::ProcessModel::m_inlets;

  OneControlProcess(QObject* parent, ControlMaker make)
      : Process::ProcessModel{
            TimeVal::fromMsecs(1000), Id<Process::ProcessModel>{999},
            "OneControlProcess", parent}
  {
    m_inlets.push_back(make(this));
  }

  Process::ControlInlet& control() const noexcept
  {
    return *static_cast<Process::ControlInlet*>(m_inlets[0]);
  }

  static UuidKey<Process::ProcessModel> static_concreteKey() noexcept
  {
    return UuidKey<Process::ProcessModel>{"6f0c7a52-3d1c-4b1b-8a0e-0e4f0d7d1c93"};
  }
  UuidKey<Process::ProcessModel> concreteKey() const noexcept override
  {
    return static_concreteKey();
  }
  void serialize_impl(const VisitorVariant&) const override { }
  QString prettyShortName() const noexcept override { return "Control"; }
  QString category() const noexcept override { return "Test"; }
  QStringList tags() const noexcept override { return {}; }
  Process::ProcessFlags flags() const noexcept override
  {
    return Process::ProcessFlags::SupportsAll;
  }
};

Scenario::IntervalModel& baseInterval(score::Document& doc)
{
  return static_cast<Scenario::ScenarioDocumentModel&>(doc.model().modelDelegate())
      .baseInterval();
}

//! The item the node shows for the control
QGraphicsItem* nodeItem(
    const score::GUIApplicationContext& ctx, score::Document& doc,
    Process::ControlInlet& inlet, QObject& context)
{
  auto* factory = ctx.interfaces<Process::PortFactoryList>().get(inlet.concreteKey());
  REQUIRE(factory);
  auto* item = factory->makeControlItem(inlet, doc.context(), nullptr, &context);
  REQUIRE(item);
  return item;
}

template <typename T>
Process::ControlInlet* spinBoxes(QObject* parent)
{
  return new T{2, 20, ossia::vec2f{5.f, 9.f}, "Control", Id<Process::Port>{0}, parent};
}

// A device can give an integer range to a parameter of floats
template <typename T, typename Vec>
Process::ControlInlet* intRange(QObject* parent)
{
  Vec init;
  init.fill(5.f);
  auto* p = new T{init, "Control", Id<Process::Port>{0}, parent};
  p->setDomain(ossia::make_domain(2, 20));
  return p;
}

const std::vector<std::pair<const char*, ControlMaker>> ranged_controls{
    {"int range spin boxes", spinBoxes<Process::IntRangeSpinBox>},
    {"range spin boxes", spinBoxes<Process::FloatRangeSpinBox>},
    {"xy spin boxes, int range", intRange<Process::XYSpinboxes, ossia::vec2f>},
    {"xyz spin boxes, int range", intRange<Process::XYZSpinboxes, ossia::vec3f>}};

//! A left double-click
void doubleClick(QGraphicsView& view, QPoint pos)
{
  score::test::mouseClick(*view.viewport(), pos);
  score::test::mouseEvent(
      *view.viewport(), QEvent::MouseButtonDblClick, pos, Qt::LeftButton,
      Qt::LeftButton, Qt::NoModifier);
  score::test::mouseEvent(
      *view.viewport(), QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton,
      Qt::NoModifier);
}

//! The box that a right-click opens
QAbstractSpinBox* typeInBox(QGraphicsView& view, QPoint pos)
{
  score::test::mouseClick(*view.viewport(), pos, Qt::RightButton);
  auto* proxy = score::currentRightClickWidget().data();
  if(!proxy || !proxy->widget())
    return nullptr;
  if(auto* box = qobject_cast<QAbstractSpinBox*>(proxy->widget()))
    return box;
  return proxy->widget()->findChild<QAbstractSpinBox*>();
}

void typeIn(QGraphicsView& view, QPoint pos, const QString& text)
{
  auto* box = typeInBox(view, pos);
  REQUIRE(box);
  box->selectAll();
  score::test::keyClicks(*box, text);
  score::test::keyClick(*box, Qt::Key_Return);
  QApplication::processEvents();
  score::closeRightClickWidget();
}

//! The bounds of every component of the item
std::vector<std::pair<double, double>> bounds(QGraphicsItem& item)
{
  std::vector<std::pair<double, double>> res;
  auto read = [&]<typename T>(T* w) {
    if(!w)
      return;
    const auto min = w->getMin();
    const auto max = w->getMax();
    for(std::size_t i = 0; i < min.size(); i++)
      res.emplace_back(min[i], max[i]);
  };
  read(dynamic_cast<score::QGraphicsXYSpinboxChooser*>(&item));
  read(dynamic_cast<score::QGraphicsIntXYSpinboxChooser*>(&item));
  read(dynamic_cast<score::QGraphicsXYZSpinboxChooser*>(&item));
  return res;
}
}

TEST_CASE("a control of several numbers has the range of its port", "[integration][gui]")
{
  const auto& [name, make]
      = ranged_controls[GENERATE(range(std::size_t{0}, ranged_controls.size()))];
  CAPTURE(name);
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    OneControlProcess proc{&baseInterval(*doc), make};
    QObject context;
    const std::unique_ptr<QGraphicsItem> item{
        nodeItem(ctx, *doc, proc.control(), context)};

    const auto same = [](std::pair<double, double> want) {
      return [want](const auto& b) { return b == want; };
    };
    CHECK(bounds(*item).size() >= 2);
    CHECK(std::ranges::all_of(bounds(*item), same({2., 20.})));

    proc.control().setDomain(ossia::make_domain(3, 30));
    CHECK(std::ranges::all_of(bounds(*item), same({3., 30.})));
  });
}

TEST_CASE("range spin boxes take a typed value and go to their default", "[integration][gui]")
{
  const auto& [name, make] = ranged_controls[GENERATE(0, 1)];
  CAPTURE(name);
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    OneControlProcess proc{&baseInterval(*doc), make};
    auto& inlet = proc.control();
    const auto value = [&] { return ossia::convert<ossia::vec2f>(inlet.value()); };
    const auto& stack = doc->commandStack();
    const auto steps = stack.size();

    QObject context;
    QGraphicsScene scene;
    scene.setSceneRect(0, 0, 300, 200);
    const std::unique_ptr<QGraphicsItem> item{nodeItem(ctx, *doc, inlet, context)};
    scene.addItem(item.get());
    QGraphicsView view{&scene};
    view.resize(320, 220);
    if(!score::test::showAndActivate(view))
      SKIP("this platform never activates the window");
    const QPoint first = view.mapFromScene(item->mapToScene(QPointF{8., 12.}));

    typeIn(view, first, "7");
    CHECK(value()[0] == Catch::Approx(7.f));
    CHECK(value()[1] == Catch::Approx(9.f));
    CHECK(stack.size() == steps + 1);

    doubleClick(view, first);
    CHECK(value()[0] == Catch::Approx(5.f));
    CHECK(value()[1] == Catch::Approx(9.f));
    CHECK(stack.size() == steps + 2);

    auto& commands = doc->commandStack();
    commands.undo();
    CHECK(value()[0] == Catch::Approx(7.f));
    commands.undo();
    CHECK(value()[0] == Catch::Approx(5.f));
    CHECK(value()[1] == Catch::Approx(9.f));
    commands.redo();
    CHECK(value()[0] == Catch::Approx(7.f));
    CHECK(value()[1] == Catch::Approx(9.f));

    // Another range moves neither number: editing one sends the same other one
    inlet.setDomain(ossia::make_domain(3, 30));
    typeIn(view, first, "6");
    CHECK(value()[0] == Catch::Approx(6.f));
    CHECK(value()[1] == Catch::Approx(9.f));

    // The default (5, 9) is out of this range
    inlet.setValue(ossia::vec2f{8.f, 9.f});
    inlet.setDomain(ossia::make_domain(6, 30));
    doubleClick(view, first);
    CHECK(value()[0] == Catch::Approx(6.f));
    CHECK(value()[1] == Catch::Approx(9.f));

    scene.removeItem(item.get());
  });
}

TEST_CASE("integer range spin boxes go to the largest integers", "[integration][gui]")
{
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    OneControlProcess proc{&baseInterval(*doc), spinBoxes<Process::IntRangeSpinBox>};
    auto& inlet = proc.control();
    constexpr int largest = std::numeric_limits<int>::max();

    QObject context;
    QGraphicsScene scene;
    scene.setSceneRect(0, 0, 300, 200);
    const std::unique_ptr<QGraphicsItem> item{nodeItem(ctx, *doc, inlet, context)};
    scene.addItem(item.get());
    QGraphicsView view{&scene};
    view.resize(320, 220);
    if(!score::test::showAndActivate(view))
      SKIP("this platform never activates the window");

    for(const auto& [min, max] :
        {std::pair{0, largest}, std::pair{largest - 1, largest},
         std::pair{std::numeric_limits<int>::min(), largest}})
    {
      CAPTURE(min, max);
      inlet.setDomain(ossia::make_domain(min, max));
      for(const auto& bound : bounds(*item))
        CHECK(bound == std::pair{double(min), double(max)});

      auto* box = qobject_cast<QSpinBox*>(
          typeInBox(view, view.mapFromScene(item->mapToScene(QPointF{8., 12.}))));
      REQUIRE(box);
      CHECK(box->minimum() == min);
      CHECK(box->maximum() == max);
      score::closeRightClickWidget();
      QApplication::processEvents();
    }

    // As a float, the largest integer is one more
    inlet.setValue(ossia::vec2f{0.f, float(largest)});
    auto* spin = dynamic_cast<score::QGraphicsIntXYSpinboxChooser*>(item.get());
    REQUIRE(spin);
    CHECK(spin->value()[1] == double(largest));

    scene.removeItem(item.get());
  });
}

TEST_CASE("a pad with an integer range sends values in it", "[integration][gui]")
{
  const auto make = GENERATE(
      ControlMaker{intRange<Process::XYSlider, ossia::vec2f>},
      ControlMaker{intRange<Process::XYZSlider, ossia::vec3f>});
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    OneControlProcess proc{&baseInterval(*doc), make};
    auto& inlet = proc.control();

    QObject context;
    QGraphicsScene scene;
    scene.setSceneRect(0, 0, 300, 200);
    const std::unique_ptr<QGraphicsItem> item{nodeItem(ctx, *doc, inlet, context)};
    scene.addItem(item.get());
    QGraphicsView view{&scene};
    view.resize(320, 220);
    view.show();
    QApplication::processEvents();

    score::test::mouseClick(
        *view.viewport(), view.mapFromScene(item->mapToScene(QPointF{75., 50.})));
    // x at three quarters of [2, 20], y in the middle
    const auto& v = inlet.value();
    if(v.get_type() == ossia::val_type::VEC3F)
      CHECK(ossia::convert<ossia::vec3f>(v) == ossia::vec3f{15.5f, 11.f, 5.f});
    else
      CHECK(ossia::convert<ossia::vec2f>(v) == ossia::vec2f{15.5f, 11.f});

    scene.removeItem(item.get());
  });
}
