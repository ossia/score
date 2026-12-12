#pragma once
#include <Process/Commands/SetControlValue.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Monitoring/ModeSwitch.hpp>
#include <Process/Monitoring/MonitorLink.hpp>
#include <Process/ProcessFactory.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/OngoingCommandDispatcher.hpp>

#include <ossia/network/value/value_conversion.hpp>

#include <QGraphicsSceneMouseEvent>
#include <QGraphicsSceneWheelEvent>
#include <QPainter>
#include <QPointer>
#include <QVector3D>

#include <algorithm>
#include <cmath>
#include <numbers>

#include <Effect/EffectLayer.hpp>

#include <Gfx/Widgets/OutletPreviewLayer.hpp>

#include <score/application/GUIApplicationContext.hpp>

#include <Threedim/GeometryViewer/Commands.hpp>
#include <Threedim/GeometryViewer/OrbitHandle.hpp>
#include <Threedim/GeometryViewer/Process.hpp>
#include <Threedim/GeometryViewer/SceneMonitor.hpp>

#include <score/model/Skin.hpp>

namespace Gfx::GeometryViewer
{
//! The handle of the viewer's camera: its yaw, pitch and zoom controls, moved
//! through commands, a drag being one of them.
inline OrbitHandle* makeOrbitHandle(
    const Process::ProcessModel& process, const Process::Context& ctx, QGraphicsItem* parent,
    QObject* owner)
{
  struct State
  {
    State(const Process::Context& c, const Model& m)
        : context{c}
        , viewer{m}
        , dispatcher{c.commandStack}
    {
    }
    const Process::Context& context;
    const Model& viewer;
    OngoingCommandDispatcher dispatcher;
    QPointer<Process::ControlInlet> yaw, pitch, zoom;
  };
  auto control = [&](int i) -> Process::ControlInlet* {
    return i < int(process.inlets().size())
               ? qobject_cast<Process::ControlInlet*>(process.inlets()[i])
               : nullptr;
  };
  auto st = std::make_shared<State>(ctx, static_cast<const Model&>(process));
  st->yaw = control(3);
  st->pitch = control(4);
  st->zoom = control(5);
  auto value = [](const Process::ControlInlet* c) {
    return c ? double(ossia::convert<float>(c->value())) : 0.;
  };
  // Into [-180, 180): both angles wrap around, the camera goes over the poles
  auto wrap = [](double degrees) {
    return degrees - 360. * std::floor((degrees + 180.) / 360.);
  };
  OrbitHandle::Hooks hooks;
  hooks.yaw = [st, value] { return value(st->yaw); };
  hooks.pitch = [st, value] { return value(st->pitch); };
  hooks.orbit = [st, wrap](double yaw, double pitch) {
    auto view = SetGeometryViewerOrbit::current(st->viewer);
    view.yaw = float(wrap(yaw));
    view.pitch = float(wrap(pitch));
    // One command for the drag, which only ever holds where it is now
    st->dispatcher.submit<SetGeometryViewerOrbit>(st->viewer, view);
  };
  hooks.orbitDone = [st] { st->dispatcher.commit(); };
  hooks.reset = [st] {
    st->dispatcher.submit<SetGeometryViewerOrbit>(
        st->viewer, SetGeometryViewerOrbit::View{.yaw = 35.f, .pitch = 25.f});
    st->dispatcher.commit();
  };
  hooks.zoom = [st, value](double factor) {
    if(!st->zoom)
      return;
    const double z = std::clamp(value(st->zoom) * factor, 0.01, 100.);
    CommandDispatcher<>{st->context.commandStack}.submit<Process::SetControlValue>(
        *st->zoom, float(z));
  };
  auto* handle = new OrbitHandle{std::move(hooks), parent};
  // Repaints when the camera controls change
  for(Process::ControlInlet* c : {st->yaw.data(), st->pitch.data()})
    if(c)
      QObject::connect(c, &Process::ControlInlet::valueChanged, owner, [handle] {
        handle->update();
      });
  return handle;
}

//! The node shows what the viewer renders, and on hover what its scene holds.
class Layer final : public Gfx::OutletPreviewLayer
{
public:
  Layer(const Process::ProcessModel& process, const Process::Context& doc, QGraphicsItem* parent)
      : Gfx::OutletPreviewLayer{process, doc, parent}
      , m_link{process, *this, [this](Process::Monitor& m) { refresh(m); },
               [this](Process::Monitor*) {
                 m_counts.reset();
                 update();
               }}
  {
    setAcceptedMouseButtons({});
    setAcceptHoverEvents(true);
    placeholder = QStringLiteral("Geometry viewer\nno image");
    // The geometry, then the texture shown on it
    const auto& factories = doc.app.interfaces<Process::PortFactoryList>();
    const double y[2]{20., 5.};
    for(int i = 0; i < 2 && i < int(process.inlets().size()); i++)
    {
      auto* inlet = process.inlets()[i];
      if(auto fact = factories.get(inlet->concreteKey()))
        fact->makePortItem(*inlet, doc, this, this)->setPos(0, y[i]);
    }
    Process::ModeSwitch::make(process, doc, this, this);
    m_orbit = makeOrbitHandle(process, doc, this, this);
    placeOrbit();
  }

protected:
  void heightChanged(qreal) override { placeOrbit(); }
  void hoverEnterEvent(QGraphicsSceneHoverEvent*) override { update(); }
  void hoverLeaveEvent(QGraphicsSceneHoverEvent*) override { update(); }

  //! Top right, on hover: what the scene holds
  void paintOverlay(QPainter* p, const QRectF& image) const override
  {
    if(!isUnderMouse())
      return;
    paintCentre(p, image);
    if(!m_counts)
      return;
    const auto& c = *m_counts;
    auto n = [](uint64_t v, const char* one, const char* many) {
      return QStringLiteral("%1 %2").arg(v).arg(QLatin1String(v == 1 ? one : many));
    };
    QStringList lines{
        n(c.nodes, "node", "nodes") + QStringLiteral(", ")
            + n(c.meshes, "mesh", "meshes") + QStringLiteral(", ")
            + n(c.primitives, "primitive", "primitives"),
        n(c.vertices, "vertex", "vertices") + QStringLiteral(", ")
            + n(c.materials, "material", "materials"),
        n(c.lights, "light", "lights") + QStringLiteral(", ")
            + n(c.cameras, "camera", "cameras")};
    if(c.instances > 0)
      lines.back() += QStringLiteral(", ") + n(c.instances, "instance", "instances");

    static const QFont font = [] {
      QFont f = score::Skin::instance().SansFontSmall;
      f.setPixelSize(9);
      return f;
    }();
    p->setFont(font);
    const QFontMetricsF fm{font};
    double w = 0;
    for(const auto& l : lines)
      w = std::max(w, fm.horizontalAdvance(l));
    const double lh = fm.height();
    const QRectF bounds = boundingRect();
    QRectF box{0., 0., w + 6., lh * lines.size() + 4.};
    box.moveTopRight(QPointF{bounds.right() - 2., std::max(bounds.top() + 2., image.top() + 2.)});
    p->fillRect(box, QColor(0, 0, 0, 150));
    p->setPen(QColor(170, 170, 175));
    for(int i = 0; i < lines.size(); i++)
      p->drawText(QPointF{box.left() + 3., box.top() + 2. + fm.ascent() + i * lh}, lines[i]);
  }

private:
  //! The point the camera orbits around is the middle of the image: a mark
  //! on it, and where it is in the scene
  void paintCentre(QPainter* p, const QRectF& image) const
  {
    if(image.width() < 40. || image.height() < 40.)
      return;
    const QPointF c = image.center();
    p->setRenderHint(QPainter::Antialiasing, true);
    for(const auto& [color, width] :
        {std::pair{QColor(0, 0, 0, 150), 3.}, std::pair{QColor(235, 235, 235, 220), 1.}})
    {
      p->setPen(QPen(color, width));
      p->setBrush(Qt::NoBrush);
      p->drawEllipse(c, 3., 3.);
      for(const QPointF d : {QPointF{1., 0.}, QPointF{0., 1.}})
      {
        p->drawLine(c + d * 5., c + d * 9.);
        p->drawLine(c - d * 5., c - d * 9.);
      }
    }
    if(!m_view)
      return;
    const auto& v = m_view->centre;
    QStringList lines{QStringLiteral("%1, %2, %3")
                          .arg(v[0], 0, 'g', 3)
                          .arg(v[1], 0, 'g', 3)
                          .arg(v[2], 0, 'g', 3)};
    // How large what is shown is: the side of a cell of the plane
    if(m_view->cell > 0.f)
      lines << QStringLiteral("grid cell: %1").arg(m_view->cell, 0, 'g', 3);
    const QFont font = Process::ModeSwitch::font();
    p->setFont(font);
    const QFontMetricsF fm{font};
    double w = 0.;
    for(const auto& l : lines)
      w = std::max(w, fm.horizontalAdvance(l));
    QRectF box{0., 0., w + 6., fm.height() * lines.size() + 2.};
    box.moveCenter(c + QPointF{0., 12. + box.height() / 2.});
    p->fillRect(box, QColor(0, 0, 0, 150));
    p->setPen(QColor(200, 200, 205));
    for(int i = 0; i < lines.size(); i++)
      p->drawText(
          QRectF{box.left(), box.top() + 1. + i * fm.height(), box.width(), fm.height()},
          Qt::AlignCenter, lines[i]);
  }

  void refresh(Process::Monitor& m)
  {
    auto& monitor = static_cast<SceneMonitor&>(m);
    if(SceneMonitor::View view; monitor.view.consume(view))
    {
      m_view = view;
      if(isUnderMouse())
        update();
    }
    const auto& s = monitor.latest();
    if(!s)
      return;
    if(!m_counts || *m_counts != s->counts)
    {
      m_counts = s->counts;
      if(isUnderMouse())
        update();
    }
  }

  //! Bottom left
  void placeOrbit()
  {
    m_orbit->setPos(4., std::max(30., height() - OrbitHandle::size - 4.));
  }

  OrbitHandle* m_orbit{};
  std::optional<SceneCounts> m_counts;
  std::optional<SceneMonitor::View> m_view;
  Process::MonitorLink m_link;
};

class LayerFactory final : public Process::LayerFactory
{
public:
  UuidKey<Process::ProcessModel> concreteKey() const noexcept override
  {
    return Metadata<ConcreteKey_k, Model>::get();
  }
  bool matches(const UuidKey<Process::ProcessModel>& p) const override
  {
    return p == concreteKey();
  }
  Process::LayerView* makeLayerView(
      const Process::ProcessModel& proc, const Process::Context& ctx,
      QGraphicsItem* parent) const override
  {
    return new Layer{proc, ctx, parent};
  }
  Process::LayerPresenter* makeLayerPresenter(
      const Process::ProcessModel& model, Process::LayerView* v,
      const Process::Context& ctx, QObject* parent) const override
  {
    return new Process::EffectLayerPresenter{
        model, static_cast<Process::EffectLayerView*>(v), ctx, parent};
  }
};
}
