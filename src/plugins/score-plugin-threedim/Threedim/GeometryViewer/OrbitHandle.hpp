#pragma once
#include <Process/Monitoring/ModeSwitch.hpp>

#include <score/model/Skin.hpp>

#include <QGraphicsItem>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsSceneWheelEvent>
#include <QPainter>
#include <QVector3D>

#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>

namespace Gfx::GeometryViewer
{
/**
 * The world axes as a camera sees them, X red, Y green, Z blue, and the
 * handle of that camera: dragging it orbits, the wheel zooms, a double click
 * goes back to the default view. What the camera is and how it is moved is
 * the business of whoever makes the handle: the Geometry viewer moves its
 * controls with it, the Scene Editor the view of its preview.
 */
class OrbitHandle final : public QGraphicsItem
{
public:
  static constexpr double size = 46.;

  struct Hooks
  {
    //! Degrees: where the camera is now
    std::function<double()> yaw, pitch;
    //! During a drag: the angles the camera should have, half a degree per
    //! pixel from where the drag started
    std::function<void(double yaw, double pitch)> orbit;
    //! The drag is over
    std::function<void()> orbitDone;
    //! Double click
    std::function<void()> reset;
    //! The wheel: 1.1 per notch towards, its inverse away
    std::function<void(double factor)> zoom;
  };

  OrbitHandle(Hooks hooks, QGraphicsItem* parent)
      : QGraphicsItem{parent}
      , m_hooks{std::move(hooks)}
  {
    setAcceptedMouseButtons(Qt::LeftButton);
    setCursor(score::Skin::instance().cursor(Qt::OpenHandCursor));
    setZValue(50.);
    setToolTip(QObject::tr("Drag to orbit, wheel to zoom, double click to reset"));
  }

  QRectF boundingRect() const override { return {0., 0., size, size}; }

  void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override
  {
    p->setRenderHint(QPainter::Antialiasing, true);
    const QRectF r = boundingRect();
    p->setPen(QPen(QColor(255, 255, 255, 40), 1));
    p->setBrush(QColor(0, 0, 0, 120));
    p->drawEllipse(r.adjusted(1, 1, -1, -1));

    // The camera looks at the centre from yaw and pitch
    constexpr double deg = std::numbers::pi / 180.;
    const double yaw = m_hooks.yaw() * deg, pitch = m_hooks.pitch() * deg;
    const QVector3D eye(std::cos(pitch) * std::sin(yaw), std::sin(pitch), std::cos(pitch) * std::cos(yaw));
    const QVector3D fwd = -eye;
    // As the viewer: up turns over with the camera past the poles
    const QVector3D up(
        -std::sin(pitch) * std::sin(yaw), std::cos(pitch), -std::sin(pitch) * std::cos(yaw));
    const QVector3D right = QVector3D::crossProduct(fwd, up).normalized();

    struct Axis
    {
      QVector3D dir;
      QColor color;
      const char* name;
    };
    Axis axes[]{
        {{1, 0, 0}, QColor(235, 70, 60), "X"},
        {{0, 1, 0}, QColor(90, 200, 90), "Y"},
        {{0, 0, 1}, QColor(80, 140, 240), "Z"}};
    // The farthest first, so that the nearest stays on top
    std::sort(std::begin(axes), std::end(axes), [&](const Axis& a, const Axis& b) {
      return QVector3D::dotProduct(a.dir, fwd) > QVector3D::dotProduct(b.dir, fwd);
    });
    const QPointF c = r.center();
    const double len = size * 0.34;
    QFont f = Process::ModeSwitch::font();
    f.setBold(true);
    p->setFont(f);
    for(const auto& a : axes)
    {
      const QPointF tip = c + QPointF{QVector3D::dotProduct(a.dir, right) * len, -QVector3D::dotProduct(a.dir, up) * len};
      // Darker the further it points away, so that it fades as it turns
      const double away = std::clamp(QVector3D::dotProduct(a.dir, fwd), 0.f, 1.f);
      p->setPen(QPen(mix(a.color, a.color.darker(200), away), 1.5));
      p->drawLine(c, tip);
      p->drawText(QRectF(tip.x() - 6, tip.y() - 6, 12, 12), Qt::AlignCenter, a.name);
    }
  }

protected:
  void mousePressEvent(QGraphicsSceneMouseEvent* ev) override
  {
    ev->accept();
    startDrag();
  }

  void mouseMoveEvent(QGraphicsSceneMouseEvent* ev) override
  {
    ev->accept();
    const QPointF d = ev->scenePos() - ev->buttonDownScenePos(Qt::LeftButton);
    // Half a degree per pixel
    if(m_hooks.orbit)
      m_hooks.orbit(m_startYaw - d.x() * 0.5, m_startPitch + d.y() * 0.5);
  }

  void mouseReleaseEvent(QGraphicsSceneMouseEvent* ev) override
  {
    ev->accept();
    if(m_hooks.orbitDone)
      m_hooks.orbitDone();
    setCursor(score::Skin::instance().cursor(Qt::OpenHandCursor));
  }

  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* ev) override
  {
    ev->accept();
    if(m_hooks.reset)
      m_hooks.reset();
    // The second press drags from the view it resets to
    m_startYaw = m_hooks.yaw();
    m_startPitch = m_hooks.pitch();
  }

  void wheelEvent(QGraphicsSceneWheelEvent* ev) override
  {
    ev->accept();
    // Ten percent per notch
    if(m_hooks.zoom)
      m_hooks.zoom(std::pow(1.1, ev->delta() / 120.));
  }

private:
  void startDrag()
  {
    m_startYaw = m_hooks.yaw();
    m_startPitch = m_hooks.pitch();
    setCursor(score::Skin::instance().cursor(Qt::ClosedHandCursor));
  }

  static QColor mix(const QColor& a, const QColor& b, double t)
  {
    return QColor::fromRgbF(
        float(a.redF() + (b.redF() - a.redF()) * t),
        float(a.greenF() + (b.greenF() - a.greenF()) * t),
        float(a.blueF() + (b.blueF() - a.blueF()) * t));
  }

  Hooks m_hooks;
  double m_startYaw{}, m_startPitch{};
};
}
