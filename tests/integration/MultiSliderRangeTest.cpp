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

//! Keeps the texts painted on it
class TextRecorder final : public QPaintDevice
{
  class Engine final : public QPaintEngine
  {
  public:
    explicit Engine(QStringList& t)
        : QPaintEngine{QPaintEngine::AllFeatures}
        , texts{t}
    {
    }
    bool begin(QPaintDevice*) override { return true; }
    bool end() override { return true; }
    void updateState(const QPaintEngineState&) override { }
    void drawPixmap(const QRectF&, const QPixmap&, const QRectF&) override { }
    void drawPath(const QPainterPath&) override { }
    void drawPolygon(const QPointF*, int, PolygonDrawMode) override { }
    void drawTextItem(const QPointF&, const QTextItem& t) override { texts << t.text(); }
    Type type() const override { return QPaintEngine::User; }

    QStringList& texts;
  };

public:
  QStringList texts;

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
  mutable Engine m_engine{texts};
};

std::vector<double> shownBy(QGraphicsItem& item, QWidget& widget)
{
  TextRecorder device;
  {
    QPainter p{&device};
    QStyleOptionGraphicsItem opt;
    item.paint(&p, &opt, &widget);
  }
  std::vector<double> res;
  for(const auto& t : device.texts)
    res.push_back(t.toDouble());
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
