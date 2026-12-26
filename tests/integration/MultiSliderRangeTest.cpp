#include <Device/Address/AddressSettings.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Process.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <ControlSurface/Process.hpp>
#include <Inspector/InspectorLayout.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <ossia/network/domain/domain.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <score/graphics/RightClickWidget.hpp>
#include <score/graphics/widgets/Constants.hpp>

#include <QDoubleSpinBox>
#include <QGraphicsProxyWidget>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QPaintDevice>
#include <QPaintEngine>
#include <QPainter>
#include <QStyleOptionGraphicsItem>

#include <vector>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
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

//! Keeps the texts and the bars painted on it
class TextRecorder final : public QPaintDevice
{
  class Engine final : public QPaintEngine
  {
  public:
    Engine(QStringList& t, std::vector<QRectF>& r)
        : QPaintEngine{QPaintEngine::AllFeatures}
        , texts{t}
        , rects{r}
    {
    }
    bool begin(QPaintDevice*) override { return true; }
    bool end() override { return true; }
    void updateState(const QPaintEngineState&) override { }
    void drawPixmap(const QRectF&, const QPixmap&, const QRectF&) override { }
    void drawPath(const QPainterPath&) override { }
    void drawRects(const QRectF* r, int count) override
    {
      rects.insert(rects.end(), r, r + count);
    }
    void drawRects(const QRect* r, int count) override
    {
      rects.insert(rects.end(), r, r + count);
    }
    void drawPolygon(const QPointF*, int, PolygonDrawMode) override { }
    void drawTextItem(const QPointF&, const QTextItem& t) override { texts << t.text(); }
    Type type() const override { return QPaintEngine::User; }

    QStringList& texts;
    std::vector<QRectF>& rects;
  };

public:
  QStringList texts;
  std::vector<QRectF> rects;

  QPaintEngine* paintEngine() const override { return &m_engine; }
  int metric(PaintDeviceMetric m) const override
  {
    switch(m)
    {
      case PdmWidth:
      case PdmHeight:
        return 1000;
      case PdmDevicePixelRatio:
      case PdmNumColors:
        return 1;
      case PdmDepth:
        return 32;
      default:
        return 96;
    }
  }

private:
  mutable Engine m_engine{texts, rects};
};

void paintOn(TextRecorder& device, QGraphicsItem& item, QWidget& widget)
{
  QPainter p{&device};
  QStyleOptionGraphicsItem opt;
  item.paint(&p, &opt, &widget);
}

std::vector<double> shownBy(QGraphicsItem& item, QWidget& widget)
{
  TextRecorder device;
  paintOn(device, item, widget);
  std::vector<double> res;
  for(const auto& t : device.texts)
    res.push_back(t.toDouble());
  return res;
}

//! The width of the bar of each row
std::vector<double> barsOf(QGraphicsItem& item, QWidget& widget)
{
  TextRecorder device;
  paintOn(device, item, widget);
  std::vector<double> res;
  for(const auto& r : device.rects)
    res.push_back(r.width());
  return res;
}

// As ControlSurface::Model::addControl makes it from a parameter of a device
template <typename Vec, int Min, int Max>
Process::ControlInlet* multiSlider(QObject* parent)
{
  Vec v;
  v.fill(Min + (Max - Min) / 4.f);
  Device::FullAddressAccessorSettings s;
  s.value = v;
  s.domain = ossia::make_domain(float(Min), float(Max));
  auto* p = ControlSurface::makeControlFromType(Id<Process::Port>{0}, s, parent);
  p->setValue(s.value);
  p->setDomain(s.domain);
  return p;
}

const std::vector<std::pair<const char*, ControlMaker>> multi_sliders{
    {"vec2, 0 to 1", multiSlider<ossia::vec2f, 0, 1>},
    {"vec4, 0 to 1", multiSlider<ossia::vec4f, 0, 1>},
    {"vec2, 0 to 10", multiSlider<ossia::vec2f, 0, 10>},
    {"vec4, -1 to 1", multiSlider<ossia::vec4f, -1, 1>}};

//! What the control shows has to be the value of the port, before and after a
//! click at 70 % of the first slider
void checkShownIsSent(const char* name, ControlMaker make, bool inspector)
{
  CAPTURE(name, inspector);
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    OneControlProcess proc{&baseInterval(*doc), make};
    auto& inlet = proc.control();
    REQUIRE(dynamic_cast<Process::MultiSlider*>(&inlet));

    QWidget window;
    window.resize(400, 400);
    QGraphicsView* view{};
    if(inspector)
    {
      auto* factory
          = ctx.interfaces<Process::PortFactoryList>().get(inlet.concreteKey());
      REQUIRE(factory);
      auto* lay = new Inspector::Layout{&window};
      factory->setupInletInspector(inlet, doc->context(), &window, *lay, &window);
      view = window.findChild<QGraphicsView*>();
    }
    else
    {
      auto* scene = new QGraphicsScene{&window};
      scene->addItem(nodeItem(ctx, *doc, inlet, window));
      view = new QGraphicsView{scene, &window};
      view->resize(300, 200);
    }
    REQUIRE(view);
    window.show();
    QApplication::processEvents();
    REQUIRE(view->scene()->items().size() == 1);
    auto& item = *view->scene()->items().front();

    const auto compare = [&](const char* when) {
      const auto shown = shownBy(item, *view->viewport());
      const auto sent = ossia::convert<std::vector<ossia::value>>(inlet.value());
      std::vector<double> numbers;
      for(const auto& v : sent)
        numbers.push_back(ossia::convert<float>(v));
      INFO(
          when << ": shown " << Catch::Detail::stringify(shown) << ", sent "
               << Catch::Detail::stringify(numbers));
      REQUIRE(shown.size() == numbers.size());
      for(std::size_t i = 0; i < shown.size(); i++)
        CHECK(shown[i] == Catch::Approx(numbers[i]).margin(0.01));
    };
    compare("at first");
    score::test::mouseClick(
        *view->viewport(), view->mapFromScene(item.mapToScene(QPointF{42., 4.})));
    compare("after a click at 70 %");

    // It goes there in the range of the port
    const auto& domain = inlet.domain().get();
    const float min = domain.convert_min<float>();
    const float max = domain.convert_max<float>();
    const auto sent = ossia::convert<std::vector<ossia::value>>(inlet.value());
    CHECK(
        ossia::convert<float>(sent[0])
        == Catch::Approx(min + 0.7 * (max - min)).margin(0.02 * (max - min)));

    // The same click again edits nothing
    const auto steps = doc->commandStack().size();
    CHECK(steps == 1);
    score::test::mouseClick(
        *view->viewport(), view->mapFromScene(item.mapToScene(QPointF{42., 4.})));
    CHECK(doc->commandStack().size() == steps);
  });
}
}

TEST_CASE("a multi slider shows and sends the value of its port", "[integration][gui]")
{
  const auto& [name, make]
      = multi_sliders[GENERATE(range(std::size_t{0}, multi_sliders.size()))];
  checkShownIsSent(name, make, GENERATE(false, true));
}

namespace
{
//! A slider of two values in a view, and where a position in a row is
struct Shown
{
  score::Document& doc;
  OneControlProcess proc;
  Process::ControlInlet& inlet{proc.control()};
  QObject context;
  QGraphicsScene scene;
  QGraphicsView view{&scene};
  QGraphicsItem* item{};

  Shown(
      const score::GUIApplicationContext& ctx, score::Document& d,
      const State::Domain& domain)
      : doc{d}
      , proc{&baseInterval(d), [](QObject* parent) -> Process::ControlInlet* {
    return new Process::MultiSlider{
        ossia::vec2f{0.5f, 0.5f}, "Control", Id<Process::Port>{0}, parent};
  }}
  {
    inlet.setDomain(domain);
    item = nodeItem(ctx, d, inlet, context);
    scene.addItem(item);
    scene.setSceneRect(0, 0, 200, 100);
    view.resize(300, 200);
    view.show();
    QApplication::processEvents();
  }

  ossia::vec2f value() const { return ossia::convert<ossia::vec2f>(inlet.value()); }

  QPoint at(double position, int row) const
  {
    const auto size = score::defaultSliderSize;
    return view.mapFromScene(item->mapToScene(
        QPointF{position * size.width(), row * (size.height() + 4.) + 4.}));
  }

  void mouse(QEvent::Type type, QPoint pos)
  {
    const auto button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
    const auto held
        = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
    score::test::mouseEvent(
        *view.viewport(), type, pos, button, held, Qt::NoModifier);
    QApplication::processEvents();
  }
};

template <typename F>
void withSlider(const State::Domain& domain, F&& f)
{
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    Shown s{ctx, *doc, domain};
    f(s);
  });
}
}

TEST_CASE("each row of a multi slider has its own range", "[integration][gui]")
{
  // The cursor of the window device
  const State::Domain cursor{
      ossia::make_domain(ossia::vec2f{0.f, 0.f}, ossia::vec2f{1280.f, 270.f})};
  withSlider(cursor, [](Shown& s) {
    s.inlet.setValue(ossia::vec2f{640.f, 27.f});
    const auto bars = barsOf(*s.item, *s.view.viewport());
    REQUIRE(bars.size() == 2);
    CHECK(bars[0] == Catch::Approx(30.));
    CHECK(bars[1] == Catch::Approx(6.));

    const auto steps = s.doc.commandStack().size();
    const auto y = [](double v) { return Catch::Approx(v).margin(270. / 60.); };
    s.mouse(QEvent::MouseButtonPress, s.at(0.2, 1));
    CHECK(s.value()[1] == y(54.));
    s.mouse(QEvent::MouseMove, s.at(0.8, 1));
    CHECK(s.value()[1] == y(216.));
    s.mouse(QEvent::MouseMove, s.at(0.5, 1));
    s.mouse(QEvent::MouseButtonRelease, s.at(0.5, 1));
    CHECK(s.value()[0] == 640.f);
    CHECK(s.value()[1] == y(135.));

    CHECK(s.doc.commandStack().size() == steps + 1);
    s.doc.commandStack().undo();
    CHECK(s.value() == ossia::vec2f{640.f, 27.f});
  });
}

TEST_CASE("a multi slider follows the range of its port", "[integration][gui]")
{
  withSlider(State::Domain{}, [](Shown& s) {
    const auto click = [&] {
      s.mouse(QEvent::MouseButtonPress, s.at(0.7, 0));
      s.mouse(QEvent::MouseButtonRelease, s.at(0.7, 0));
      return s.value()[0];
    };
    s.inlet.setDomain(ossia::make_domain(0.f, 10.f));
    CHECK(click() == Catch::Approx(7.).margin(0.2));

    // The value is now out of the range: it stays, its bar does not go out
    s.inlet.setDomain(ossia::make_domain(0.f, 1.f));
    CHECK(shownBy(*s.item, *s.view.viewport())[0] == Catch::Approx(7.).margin(0.2));
    CHECK(barsOf(*s.item, *s.view.viewport())[0] == Catch::Approx(60.));
    CHECK(click() == Catch::Approx(0.7).margin(0.02));

    // A single value
    s.inlet.setDomain(ossia::make_domain(5.f, 5.f));
    CHECK(click() == 5.f);

    // One bound: never past it
    ossia::domain_base<float> bound;
    bound.min = 10.f;
    s.inlet.setDomain(ossia::domain{bound});
    CHECK(click() >= 10.f);
    bound.min.reset();
    bound.max = -10.f;
    s.inlet.setDomain(ossia::domain{bound});
    CHECK(click() <= -10.f);

    // No range
    s.inlet.setDomain(State::Domain{});
    CHECK(click() == Catch::Approx(0.7).margin(0.02));
  });
}

TEST_CASE("a value typed in a multi slider is in the range of its row", "[integration][gui]")
{
  const State::Domain cursor{
      ossia::make_domain(ossia::vec2f{0.f, 0.f}, ossia::vec2f{1280.f, 270.f})};
  withSlider(cursor, [](Shown& s) {
    s.inlet.setValue(ossia::vec2f{640.f, 27.f});
    score::test::mouseClick(*s.view.viewport(), s.at(0.5, 0), Qt::RightButton);
    auto* proxy = score::currentRightClickWidget().data();
    REQUIRE(proxy);
    REQUIRE(proxy->widget());
    const auto boxes = proxy->widget()->findChildren<QDoubleSpinBox*>();
    REQUIRE(boxes.size() == 2);

    boxes[1]->setValue(200.);
    CHECK(s.value() == ossia::vec2f{640.f, 200.f});

    // The range changes while the box is open
    s.inlet.setDomain(
        ossia::make_domain(ossia::vec2f{0.f, 0.f}, ossia::vec2f{100.f, 1.f / 6.f}));
    boxes[1]->setValue(150.);
    CHECK(s.value() == ossia::vec2f{640.f, 1.f / 6.f});
    score::closeRightClickWidget();
    QApplication::processEvents();
  });
}
