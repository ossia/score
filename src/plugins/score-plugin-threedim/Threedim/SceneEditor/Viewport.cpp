#include "Viewport.hpp"

#include <Threedim/SceneEditor/AssetCache.hpp>

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QUrl>
#include <QWheelEvent>

#include <cmath>
#include <numbers>

namespace Gfx::SceneEditor
{
namespace
{
constexpr float nearPlane = 0.05f;

const QColor axisColors[3] = {QColor(235, 80, 80), QColor(110, 210, 90), QColor(80, 140, 245)};
const QColor selectionColor{255, 165, 40};

QVector3D column(const QMatrix4x4& m, int c)
{
  return m.column(c).toVector3D();
}

float distanceToSegment(QPointF p, const QLineF& l)
{
  const QPointF d = l.p2() - l.p1();
  const double len2 = d.x() * d.x() + d.y() * d.y();
  double t = len2 > 1e-9 ? ((p.x() - l.x1()) * d.x() + (p.y() - l.y1()) * d.y()) / len2 : 0.;
  t = std::clamp(t, 0., 1.);
  const QPointF c = l.p1() + t * d;
  return float(std::hypot(p.x() - c.x(), p.y() - c.y()));
}
}

QVector3D ViewCamera::eye() const noexcept
{
  const float y = yaw * pi / 180.f, p = pitch * pi / 180.f;
  return target
         + distance * QVector3D{std::cos(p) * std::sin(y), std::sin(p), std::cos(p) * std::cos(y)};
}

QMatrix4x4 ViewCamera::view() const noexcept
{
  QMatrix4x4 m;
  m.lookAt(eye(), target, {0.f, 1.f, 0.f});
  return m;
}

QMatrix4x4 ViewCamera::projection(float aspect) const noexcept
{
  QMatrix4x4 m;
  m.perspective(fov, aspect, nearPlane, 10000.f);
  return m;
}

QVector3D ViewCamera::eulerRotation() const noexcept
{
  // A scene camera looks along its -Z: its +Z points from the target to the eye.
  return QQuaternion::fromDirection(eye() - target, {0.f, 1.f, 0.f}).toEulerAngles();
}

bool ViewportPainter::project(QVector3D world, QPointF& out) const
{
  const QVector4D v = m_view * QVector4D{world, 1.f};
  if(v.z() > -nearPlane)
    return false;
  const QVector4D c = m_proj * v;
  if(std::abs(c.w()) < 1e-9f)
    return false;
  out = {m_rect.x() + (c.x() / c.w() * 0.5 + 0.5) * m_rect.width(),
         m_rect.y() + (0.5 - c.y() / c.w() * 0.5) * m_rect.height()};
  return true;
}

void ViewportPainter::ray(QPointF pos, QVector3D& origin, QVector3D& direction) const
{
  const float x = float((pos.x() - m_rect.x()) / m_rect.width()) * 2.f - 1.f;
  const float y = 1.f - float((pos.y() - m_rect.y()) / m_rect.height()) * 2.f;
  const QMatrix4x4 inv = (m_proj * m_view).inverted();
  const QVector4D a = inv * QVector4D{x, y, -1.f, 1.f}, b = inv * QVector4D{x, y, 1.f, 1.f};
  origin = a.toVector3DAffine();
  direction = (b.toVector3DAffine() - origin).normalized();
}

void ViewportPainter::line(
    QPainter& p, QVector3D a, QVector3D b, int32_t node, int handle, float bonus)
{
  // In view space, clipped at the near plane: a line that goes behind the eye
  // is cut there instead of wrapping across the picture.
  QVector3D va = (m_view * QVector4D{a, 1.f}).toVector3D();
  QVector3D vb = (m_view * QVector4D{b, 1.f}).toVector3D();
  const float lim = -nearPlane;
  if(va.z() > lim && vb.z() > lim)
    return;
  if(va.z() > lim)
    va = vb + (va - vb) * ((lim - vb.z()) / (va.z() - vb.z()));
  else if(vb.z() > lim)
    vb = va + (vb - va) * ((lim - va.z()) / (vb.z() - va.z()));
  auto toScreen = [&](QVector3D v) {
    const QVector4D c = m_proj * QVector4D{v, 1.f};
    return QPointF{m_rect.x() + (c.x() / c.w() * 0.5 + 0.5) * m_rect.width(),
                   m_rect.y() + (0.5 - c.y() / c.w() * 0.5) * m_rect.height()};
  };
  const QLineF l{toScreen(va), toScreen(vb)};
  p.drawLine(l);
  if(node >= 0 || handle >= 0)
    m_segments.push_back({l, node, handle, bonus});
}

void ViewportPainter::polyline(
    QPainter& p, const std::vector<QVector3D>& pts, bool closed, int32_t node)
{
  for(std::size_t i = 0; i + 1 < pts.size(); i++)
    line(p, pts[i], pts[i + 1], node);
  if(closed && pts.size() > 2)
    line(p, pts.back(), pts.front(), node);
}

void ViewportPainter::circle(
    QPainter& p, const QMatrix4x4& m, QVector3D centre, QVector3D u, QVector3D v,
    float radius, int32_t node, int segments)
{
  std::vector<QVector3D> pts;
  pts.reserve(segments);
  for(int i = 0; i < segments; i++)
  {
    const float a = 2.f * pi * float(i) / segments;
    pts.push_back(m.map(centre + radius * (std::cos(a) * u + std::sin(a) * v)));
  }
  polyline(p, pts, true, node);
}

void ViewportPainter::drawNode(QPainter& p, const SceneData& scene, const SceneNode& n)
{
  // Hidden when it or one of its parents is.
  bool visible = true;
  int guard = 0;
  for(auto* a = &n; a && guard < 256; a = scene.find(a->parent), guard++)
    visible = visible && a->visible;

  const QMatrix4x4 world = scene.worldMatrix(n.id);
  const bool isSelected = n.id == selected;

  QColor col;
  if(n.isPrimitive())
    col = QColor::fromRgbF(
        std::clamp(n.color.x() * 0.6f + 0.4f, 0.f, 1.f),
        std::clamp(n.color.y() * 0.6f + 0.4f, 0.f, 1.f),
        std::clamp(n.color.z() * 0.6f + 0.4f, 0.f, 1.f));
  else if(n.kind == NodeKind::Light)
    col = QColor::fromRgbF(
        std::clamp(n.lightColor.x() * 0.5f + 0.5f, 0.f, 1.f),
        std::clamp(n.lightColor.y() * 0.5f + 0.45f, 0.f, 1.f),
        std::clamp(n.lightColor.z() * 0.5f + 0.2f, 0.f, 1.f));
  else if(n.kind == NodeKind::Camera)
    col = n.activeCamera ? QColor(120, 200, 255) : QColor(110, 140, 175);
  else if(n.kind == NodeKind::Asset)
    col = QColor(200, 190, 230);
  else
    col = QColor(170, 170, 170);
  if(isSelected)
    col = selectionColor;

  QPen pen{col, isSelected ? 2.0 : 1.2};
  if(!visible)
  {
    pen.setStyle(Qt::DotLine);
    pen.setColor(QColor(col.red(), col.green(), col.blue(), 110));
  }
  p.setPen(pen);

  const QVector3D X{1, 0, 0}, Y{0, 1, 0}, Z{0, 0, 1};
  switch(n.kind)
  {
    case NodeKind::Empty:
    {
      const float s = 0.25f;
      line(p, world.map(-s * X), world.map(s * X), n.id);
      line(p, world.map(-s * Y), world.map(s * Y), n.id);
      line(p, world.map(-s * Z), world.map(s * Z), n.id);
      break;
    }
    case NodeKind::Cube:
    {
      QVector3D c[8];
      for(int i = 0; i < 8; i++)
        c[i] = world.map(QVector3D{(i & 1) ? 0.5f : -0.5f, (i & 2) ? 0.5f : -0.5f,
                                   (i & 4) ? 0.5f : -0.5f});
      const int e[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
                            {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
      for(auto& k : e)
        line(p, c[k[0]], c[k[1]], n.id);
      break;
    }
    case NodeKind::Plane:
    {
      const float h = 0.5f;
      polyline(
          p,
          {world.map(QVector3D{-h, 0, -h}), world.map(QVector3D{h, 0, -h}),
           world.map(QVector3D{h, 0, h}), world.map(QVector3D{-h, 0, h})},
          true, n.id);
      line(p, world.map(QVector3D{-h, 0, 0}), world.map(QVector3D{h, 0, 0}), n.id);
      line(p, world.map(QVector3D{0, 0, -h}), world.map(QVector3D{0, 0, h}), n.id);
      break;
    }
    case NodeKind::Sphere:
      circle(p, world, {}, X, Y, 0.5f, n.id);
      circle(p, world, {}, X, Z, 0.5f, n.id);
      circle(p, world, {}, Y, Z, 0.5f, n.id);
      break;
    case NodeKind::Cylinder:
      circle(p, world, {0, 0.5f, 0}, X, Z, 0.5f, n.id);
      circle(p, world, {0, -0.5f, 0}, X, Z, 0.5f, n.id);
      for(int i = 0; i < 4; i++)
      {
        const float a = 0.5f * pi * i;
        const QVector3D r{0.5f * std::cos(a), 0, 0.5f * std::sin(a)};
        line(p, world.map(r + QVector3D{0, -0.5f, 0}), world.map(r + QVector3D{0, 0.5f, 0}), n.id);
      }
      break;
    case NodeKind::Cone:
      circle(p, world, {0, -0.5f, 0}, X, Z, 0.5f, n.id);
      for(int i = 0; i < 4; i++)
      {
        const float a = 0.5f * pi * i;
        line(p, world.map(QVector3D{0.5f * std::cos(a), -0.5f, 0.5f * std::sin(a)}),
             world.map(QVector3D{0, 0.5f, 0}), n.id);
      }
      break;
    case NodeKind::Torus:
      circle(p, world, {}, X, Z, 0.5f, n.id);
      circle(p, world, {}, X, Z, 0.2f, n.id);
      for(int i = 0; i < 4; i++)
      {
        const float a = 0.5f * pi * i;
        const QVector3D r{std::cos(a), 0, std::sin(a)};
        circle(p, world, 0.35f * r, r, Y, 0.15f, n.id, 20);
      }
      break;
    case NodeKind::Light:
    {
      // A glyph of fixed size, placed and turned like the node but not scaled.
      QMatrix4x4 m;
      m.translate(column(world, 3));
      QMatrix4x4 rot = world;
      rot.setColumn(3, {0, 0, 0, 1});
      for(int c = 0; c < 3; c++)
        rot.setColumn(c, QVector4D{column(rot, c).normalized(), 0.f});
      m = m * rot;
      if(n.light == LightKind::Point)
      {
        const float r = 0.12f;
        circle(p, m, {}, X, Y, r, n.id, 16);
        circle(p, m, {}, X, Z, r, n.id, 16);
        for(int i = 0; i < 8; i++)
        {
          const float a = 0.25f * pi * i;
          const QVector3D d{std::cos(a), std::sin(a), 0};
          line(p, m.map(1.5f * r * d), m.map(2.8f * r * d), n.id);
        }
      }
      else if(n.light == LightKind::Directional)
      {
        circle(p, m, {}, X, Y, 0.2f, n.id, 20);
        for(int i = 0; i < 5; i++)
        {
          const QVector3D o = i == 0 ? QVector3D{} : 0.2f * QVector3D{std::cos(0.5f * pi * i),
                                                                      std::sin(0.5f * pi * i), 0};
          line(p, m.map(o), m.map(o - 0.9f * Z), n.id);
        }
      }
      else
      {
        const float d = 1.f, r = d * std::tan(std::clamp(n.outerCone, 1.f, 85.f) * pi / 180.f);
        circle(p, m, -d * Z, X, Y, r, n.id, 28);
        for(int i = 0; i < 4; i++)
        {
          const float a = 0.5f * pi * i;
          line(p, m.map(QVector3D{}), m.map(QVector3D{r * std::cos(a), r * std::sin(a), -d}), n.id);
        }
      }
      break;
    }
    case NodeKind::Asset:
      break;
    case NodeKind::Camera:
    {
      QMatrix4x4 m;
      m.translate(column(world, 3));
      QMatrix4x4 rot = world;
      rot.setColumn(3, {0, 0, 0, 1});
      for(int c = 0; c < 3; c++)
        rot.setColumn(c, QVector4D{column(rot, c).normalized(), 0.f});
      m = m * rot;
      const float d = 0.7f, h = d * std::tan(0.5f * std::clamp(n.fov, 1.f, 170.f) * pi / 180.f),
                  w = h * 16.f / 9.f;
      const QVector3D c0 = m.map(QVector3D{-w, -h, -d}), c1 = m.map(QVector3D{w, -h, -d}),
                      c2 = m.map(QVector3D{w, h, -d}), c3 = m.map(QVector3D{-w, h, -d});
      const QVector3D o = m.map(QVector3D{});
      polyline(p, {c0, c1, c2, c3}, true, n.id);
      for(auto& c : {c0, c1, c2, c3})
        line(p, o, c, n.id);
      // Which way is up.
      polyline(
          p,
          {m.map(QVector3D{-0.4f * w, h * 1.08f, -d}), m.map(QVector3D{0, h * 1.5f, -d}),
           m.map(QVector3D{0.4f * w, h * 1.08f, -d})},
          true, n.id);
      break;
    }
  }

  QString suffix;
  if(n.kind == NodeKind::Asset)
  {
    const auto asset = AssetCache::instance().get(n.assetPath);
    if(asset && asset->ok() && asset->hasBounds())
    {
      for(std::size_t i = 0; i + 1 < asset->edges.size(); i += 2)
        line(p, world.map(asset->edges[i]), world.map(asset->edges[i + 1]), n.id);
      // Its box, lighter: what the gizmo and the framing go by.
      QPen box = pen;
      box.setStyle(Qt::DashLine);
      box.setWidthF(1.0);
      p.setPen(box);
      const QVector3D lo = asset->boundsMin, hi = asset->boundsMax;
      QVector3D c[8];
      for(int i = 0; i < 8; i++)
        c[i] = world.map(QVector3D{(i & 1) ? hi.x() : lo.x(), (i & 2) ? hi.y() : lo.y(),
                                   (i & 4) ? hi.z() : lo.z()});
      const int e[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
                            {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
      for(auto& k : e)
        line(p, c[k[0]], c[k[1]], n.id);
    }
    else
    {
      // Nothing to show yet, or ever: a dashed unit box that can be picked.
      QPen box = pen;
      box.setStyle(Qt::DashLine);
      p.setPen(box);
      QVector3D c[8];
      for(int i = 0; i < 8; i++)
        c[i] = world.map(QVector3D{(i & 1) ? 0.5f : -0.5f, (i & 2) ? 0.5f : -0.5f,
                                   (i & 4) ? 0.5f : -0.5f});
      const int e[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
                            {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
      for(auto& k : e)
        line(p, c[k[0]], c[k[1]], n.id);
      suffix = n.assetPath.isEmpty() ? QStringLiteral(" (no file)")
               : !asset              ? QStringLiteral(" (loading)")
                                     : QStringLiteral(" (cannot load)");
    }
  }

  if(showNames)
  {
    QPointF at;
    if(project(column(world, 3), at))
    {
      p.setPen(isSelected ? selectionColor : QColor(200, 200, 200, visible ? 200 : 90));
      p.drawText(at + QPointF{8, -6}, n.name + suffix);
    }
  }
}

// ---------------------------------------------------------------------------
// The gizmo

bool ViewportPainter::hasHandle(int h) const noexcept
{
  using namespace Handle;
  switch(mode)
  {
    case GizmoMode::Move: return h >= MoveX && h <= MoveFree;
    case GizmoMode::Rotate: return h >= RotX && h <= RotScreen;
    case GizmoMode::Scale: return h >= ScaleX && h <= ScaleUniform;
    case GizmoMode::Universal: return h >= MoveX && h <= ScaleZ;
  }
  return false;
}

float ViewportPainter::ringRadius() const noexcept
{
  return gizmoLength * (mode == GizmoMode::Rotate ? 1.f : 0.78f);
}

float ViewportPainter::scaleHandleDistance() const noexcept
{
  return gizmoLength * (mode == GizmoMode::Scale ? 1.f : 0.55f);
}

QVector3D ViewportPainter::rotationAxis(int handle) const
{
  if(handle >= Handle::RotX && handle <= Handle::RotZ)
    return gizmoAxis[handle - Handle::RotX];
  return (camera.eye() - gizmoOrigin).normalized();
}

bool ViewportPainter::updateGizmo(const SceneData& scene)
{
  const auto* n = scene.find(selected);
  if(!n)
    return false;
  const QMatrix4x4 world = scene.worldMatrix(n->id);
  gizmoOrigin = column(world, 3);
  for(int a = 0; a < 3; a++)
  {
    const QVector3D unit{float(a == 0), float(a == 1), float(a == 2)};
    scaleAxis[a] = column(world, a).normalized();
    if(scaleAxis[a].isNull())
      scaleAxis[a] = unit;
    gizmoAxis[a] = localAxes ? scaleAxis[a] : unit;
  }
  // A fixed part of the picture's height, whatever the distance.
  gizmoLength = 0.16f * (camera.eye() - gizmoOrigin).length() * 2.f
                * std::tan(0.5f * camera.fov * pi / 180.f);
  return true;
}

namespace
{
//! Two unit vectors that make a frame with a unit axis.
void ringBasis(QVector3D axis, QVector3D& u, QVector3D& v)
{
  const QVector3D helper = std::abs(axis.y()) < 0.9f ? QVector3D{0, 1, 0} : QVector3D{1, 0, 0};
  u = QVector3D::crossProduct(helper, axis).normalized();
  v = QVector3D::crossProduct(axis, u);
}
}

QVector3D ViewportPainter::nearestRingPoint(int handle, QPointF pos) const
{
  const QVector3D axis = rotationAxis(handle);
  const float r = handle == Handle::RotScreen ? ringRadius() * 1.22f : ringRadius();
  const QVector3D toEye = (camera.eye() - gizmoOrigin).normalized();
  QVector3D u, v;
  ringBasis(axis, u, v);
  QVector3D best = gizmoOrigin + r * u;
  double bestD = 1e18;
  for(int i = 0; i < 180; i++)
  {
    const float a = 2.f * pi * float(i) / 180.f;
    const QVector3D d = std::cos(a) * u + std::sin(a) * v;
    // The half that is drawn.
    if(handle != Handle::RotScreen && QVector3D::dotProduct(d, toEye) < -0.05f)
      continue;
    QPointF s;
    if(!project(gizmoOrigin + r * d, s))
      continue;
    const double dist = std::hypot(s.x() - pos.x(), s.y() - pos.y());
    if(dist < bestD)
    {
      bestD = dist;
      best = gizmoOrigin + r * d;
    }
  }
  return best;
}

QVector3D ViewportPainter::handlePoint(int h) const
{
  using namespace Handle;
  const float L = gizmoLength;
  if(h >= MoveX && h <= MoveZ)
    return gizmoOrigin + 0.9f * L * gizmoAxis[h - MoveX];
  if(h >= PlaneX && h <= PlaneZ)
  {
    const int k = h - PlaneX;
    return gizmoOrigin + 0.33f * L * (gizmoAxis[(k + 1) % 3] + gizmoAxis[(k + 2) % 3]);
  }
  if(h >= RotX && h <= RotScreen)
  {
    QPointF centre;
    project(gizmoOrigin, centre);
    // Off the centre, so that the nearest point is not a matter of rounding.
    return nearestRingPoint(h, centre + QPointF{37., -23.});
  }
  if(h >= ScaleX && h <= ScaleZ)
    return gizmoOrigin + scaleHandleDistance() * scaleAxis[h - ScaleX];
  return gizmoOrigin;
}

QColor ViewportPainter::handleColor(int h) const
{
  using namespace Handle;
  if(h == hover || h == active)
    return QColor(255, 235, 90);
  if(h >= MoveX && h <= MoveZ)
    return axisColors[h - MoveX];
  if(h >= PlaneX && h <= PlaneZ)
    return axisColors[h - PlaneX];
  if(h >= RotX && h <= RotZ)
    return axisColors[h - RotX];
  if(h >= ScaleX && h <= ScaleZ)
    return axisColors[h - ScaleX];
  return QColor(230, 230, 230);
}

void ViewportPainter::ring(QPainter& p, int handle, QVector3D axis, float radius)
{
  const QVector3D toEye = (camera.eye() - gizmoOrigin).normalized();
  QVector3D u, v;
  ringBasis(axis, u, v);
  const int segments = 72;
  QVector3D prev;
  bool prevFront = false;
  for(int i = 0; i <= segments; i++)
  {
    const float a = 2.f * pi * float(i) / segments;
    const QVector3D d = std::cos(a) * u + std::sin(a) * v;
    // Only the half that faces the eye: three whole rings are a tangle.
    const bool front
        = handle == Handle::RotScreen || QVector3D::dotProduct(d, toEye) >= -0.05f;
    const QVector3D pt = gizmoOrigin + radius * d;
    if(i > 0 && front && prevFront)
      line(p, prev, pt, -1, handle);
    prev = pt;
    prevFront = front;
  }
}

void ViewportPainter::drawGizmo(QPainter& p)
{
  using namespace Handle;
  const float L = gizmoLength;
  auto shown = [&](int h) { return hasHandle(h) && (active == None || active == h); };
  auto pen = [&](int h, double w) {
    p.setPen(QPen{handleColor(h), (h == hover || h == active) ? w + 0.9 : w});
  };
  auto addPick = [&](QPointF a, QPointF b, int h, float bonus) {
    m_segments.push_back({QLineF{a, b}, -1, h, bonus});
  };

  // Rotation rings first: the arrows are drawn over them.
  for(int a = 0; a < 3; a++)
    if(shown(RotX + a))
    {
      pen(RotX + a, 2.0);
      ring(p, RotX + a, gizmoAxis[a], ringRadius());
    }
  if(shown(RotScreen))
  {
    pen(RotScreen, 1.4);
    ring(p, RotScreen, rotationAxis(RotScreen), ringRadius() * 1.22f);
  }

  // Planes: a small square between two axes.
  for(int k = 0; k < 3; k++)
    if(shown(PlaneX + k))
    {
      const QVector3D u = gizmoAxis[(k + 1) % 3], v = gizmoAxis[(k + 2) % 3];
      const float lo = 0.22f * L, hi = 0.44f * L;
      const QVector3D c[4] = {gizmoOrigin + lo * u + lo * v, gizmoOrigin + hi * u + lo * v,
                              gizmoOrigin + hi * u + hi * v, gizmoOrigin + lo * u + hi * v};
      QPointF s[4];
      bool ok = true;
      for(int i = 0; i < 4; i++)
        ok = project(c[i], s[i]) && ok;
      if(!ok)
        continue;
      QColor col = handleColor(PlaneX + k);
      p.setPen(QPen{col, 1.2});
      col.setAlpha((hover == PlaneX + k || active == PlaneX + k) ? 150 : 70);
      p.setBrush(col);
      p.drawPolygon(QPolygonF{{s[0], s[1], s[2], s[3]}});
      p.setBrush(Qt::NoBrush);
      addPick(s[0], s[2], PlaneX + k, 4.f);
      addPick(s[1], s[3], PlaneX + k, 4.f);
    }

  // Arrows.
  for(int a = 0; a < 3; a++)
    if(shown(MoveX + a))
    {
      pen(MoveX + a, 2.4);
      const QVector3D from = gizmoOrigin + 0.12f * L * gizmoAxis[a],
                      tip = gizmoOrigin + L * gizmoAxis[a];
      line(p, from, tip, -1, MoveX + a);
      QPointF s0, s1;
      if(project(tip, s1) && project(from, s0))
      {
        QPointF d = s1 - s0;
        const double len = std::hypot(d.x(), d.y());
        if(len > 1.)
        {
          d /= len;
          const QPointF nrm{-d.y(), d.x()};
          p.setBrush(handleColor(MoveX + a));
          p.drawPolygon(QPolygonF{{s1 + 12. * d, s1 + 5. * nrm, s1 - 5. * nrm}});
          p.setBrush(Qt::NoBrush);
          addPick(s1, s1 + 12. * d, MoveX + a, 2.f);
        }
      }
    }

  // Scale boxes, on the node's own axes.
  for(int a = 0; a < 3; a++)
    if(shown(ScaleX + a))
    {
      const QVector3D at = gizmoOrigin + scaleHandleDistance() * scaleAxis[a];
      pen(ScaleX + a, 2.0);
      if(mode == GizmoMode::Scale)
        line(p, gizmoOrigin + 0.12f * L * scaleAxis[a], at, -1, ScaleX + a);
      QPointF s;
      if(project(at, s))
      {
        p.setBrush(handleColor(ScaleX + a));
        const QRectF r{s - QPointF{4.5, 4.5}, QSizeF{9, 9}};
        p.drawRect(r);
        p.setBrush(Qt::NoBrush);
        addPick(r.topLeft(), r.bottomRight(), ScaleX + a, 5.f);
        addPick(r.topRight(), r.bottomLeft(), ScaleX + a, 5.f);
      }
    }

  // The centre: free move, or uniform scale in the scale gizmo.
  const int centre = mode == GizmoMode::Scale ? int(ScaleUniform) : int(MoveFree);
  QPointF c;
  if(shown(centre) && project(gizmoOrigin, c))
  {
    const QColor col = handleColor(centre);
    p.setPen(QPen{col, 1.5});
    if(centre == ScaleUniform)
    {
      p.setBrush(col);
      p.drawRect(QRectF{c - QPointF{5.5, 5.5}, QSizeF{11, 11}});
    }
    else
    {
      p.setBrush(QColor(col.red(), col.green(), col.blue(), 90));
      p.drawEllipse(c, 6.5, 6.5);
    }
    p.setBrush(Qt::NoBrush);
    addPick(c - QPointF{5, 5}, c + QPointF{5, 5}, centre, 5.f);
    addPick(c - QPointF{5, -5}, c + QPointF{5, -5}, centre, 5.f);
  }
}

void ViewportPainter::setViewRect(const QRectF& rect)
{
  m_rect = rect;
  m_view = camera.view();
  m_proj = camera.projection(float(rect.width() / std::max(1., rect.height())));
}

void ViewportPainter::paint(QPainter& p, const QRectF& rect, const SceneData& scene)
{
  setViewRect(rect);
  m_segments.clear();

  p.save();
  p.setClipRect(rect);
  p.setRenderHint(QPainter::Antialiasing, true);
  QLinearGradient bg{rect.topLeft(), rect.bottomLeft()};
  bg.setColorAt(0, QColor(46, 48, 54));
  bg.setColorAt(1, QColor(28, 29, 33));
  p.fillRect(rect, bg);

  if(showGrid)
  {
    // The ground, 1 m squares, a stronger line every 5; centred near the target.
    const int ext = 20;
    const float cx = std::round(camera.target.x()), cz = std::round(camera.target.z());
    for(int i = -ext; i <= ext; i++)
    {
      const bool major = (int(cx) + i) % 5 == 0, majorZ = (int(cz) + i) % 5 == 0;
      p.setPen(QPen{QColor(255, 255, 255, major ? 46 : 20), 1});
      line(p, {cx + i, 0, cz - ext}, {cx + i, 0, cz + ext});
      p.setPen(QPen{QColor(255, 255, 255, majorZ ? 46 : 20), 1});
      line(p, {cx - ext, 0, cz + i}, {cx + ext, 0, cz + i});
    }
    // World axes through the origin.
    p.setPen(QPen{QColor(235, 80, 80, 170), 1.4});
    line(p, {-1000, 0, 0}, {1000, 0, 0});
    p.setPen(QPen{QColor(80, 140, 245, 170), 1.4});
    line(p, {0, 0, -1000}, {0, 0, 1000});
    p.setPen(QPen{QColor(110, 210, 90, 170), 1.4});
    line(p, {0, 0, 0}, {0, 1, 0});
  }

  QFont f = p.font();
  f.setPointSizeF(8.5);
  p.setFont(f);
  for(const auto& n : scene.nodes)
    if(n.id != selected)
      drawNode(p, scene, n);
  // The selection last: on top, and first found when picking a shared edge.
  if(const auto* s = scene.find(selected))
  {
    drawNode(p, scene, *s);
    if(showGizmo && updateGizmo(scene))
      drawGizmo(p);
  }

  if(!readout.isEmpty())
  {
    p.setPen(QColor(255, 235, 90));
    QFont rf = p.font();
    rf.setPointSizeF(10);
    p.setFont(rf);
    p.drawText(rect.adjusted(10, 8, -10, -8), Qt::AlignLeft | Qt::AlignTop, readout);
  }
  p.restore();
}

int32_t ViewportPainter::pickNode(QPointF pos) const
{
  float best = 7.f;
  int32_t res = -1;
  for(const auto& s : m_segments)
  {
    if(s.node < 0)
      continue;
    const float d = distanceToSegment(pos, s.line);
    if(d < best)
    {
      best = d;
      res = s.node;
    }
  }
  return res;
}

int ViewportPainter::pickGizmo(QPointF pos) const
{
  float best = 8.f;
  int res = Handle::None;
  for(const auto& s : m_segments)
  {
    if(s.handle < 0)
      continue;
    const float d = distanceToSegment(pos, s.line);
    if(d > 8.f)
      continue;
    if(d - s.bonus < best)
    {
      best = d - s.bonus;
      res = s.handle;
    }
  }
  return res;
}

void ViewportPainter::frame(const SceneData& scene, int32_t node)
{
  QVector3D lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
  int count = 0;
  for(const auto& n : scene.nodes)
  {
    if(node >= 0 && n.id != node)
      continue;
    const QMatrix4x4 w = scene.worldMatrix(n.id);
    // The unit box of the node, or a small one for what has no extent.
    QVector3D bmin, bmax;
    const float h = n.isPrimitive() ? 0.5f : 0.15f;
    bmin = {-h, -h, -h};
    bmax = {h, h, h};
    if(n.kind == NodeKind::Asset)
      if(auto asset = AssetCache::instance().get(n.assetPath); asset && asset->hasBounds())
      {
        bmin = asset->boundsMin;
        bmax = asset->boundsMax;
      }
    for(int i = 0; i < 8; i++)
    {
      const QVector3D c = w.map(QVector3D{
          (i & 1) ? bmax.x() : bmin.x(), (i & 2) ? bmax.y() : bmin.y(),
          (i & 4) ? bmax.z() : bmin.z()});
      lo = {std::min(lo.x(), c.x()), std::min(lo.y(), c.y()), std::min(lo.z(), c.z())};
      hi = {std::max(hi.x(), c.x()), std::max(hi.y(), c.y()), std::max(hi.z(), c.z())};
    }
    count++;
  }
  if(count == 0)
    return;
  camera.target = 0.5f * (lo + hi);
  const float radius = std::max(0.5f * (hi - lo).length(), 0.5f);
  camera.distance = std::clamp(
      radius / std::tan(0.5f * camera.fov * pi / 180.f) * 1.15f, 1.f, 50000.f);
}

// ---------------------------------------------------------------------------
// The widget

namespace
{
//! Parameter along the line (o, a) of its point nearest to the ray (ro, rd).
float axisParameter(QVector3D ro, QVector3D rd, QVector3D o, QVector3D a)
{
  const QVector3D w = o - ro;
  const float b = QVector3D::dotProduct(a, rd), d = QVector3D::dotProduct(a, w),
              e = QVector3D::dotProduct(rd, w);
  const float denom = 1.f - b * b;
  if(std::abs(denom) < 1e-5f)
    return 0.f;
  return (b * e - d) / denom;
}

bool rayPlane(QVector3D ro, QVector3D rd, QVector3D o, QVector3D n, QVector3D& hit)
{
  const float denom = QVector3D::dotProduct(rd, n);
  if(std::abs(denom) < 1e-4f)
    return false;
  const float t = QVector3D::dotProduct(o - ro, n) / denom;
  if(t < 0.f)
    return false;
  hit = ro + t * rd;
  return true;
}

float snapTo(float v, float step)
{
  return std::round(v / step) * step;
}

bool hasLocalFiles(const QMimeData* mime)
{
  if(!mime || !mime->hasUrls())
    return false;
  for(const auto& u : mime->urls())
    if(u.isLocalFile())
      return true;
  return false;
}
}

Viewport::Viewport(QWidget* parent)
    : QWidget{parent}
{
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
  setMinimumSize(240, 180);
  setAcceptDrops(true);
  // An asset that finishes loading has a shape to draw.
  connect(&AssetCache::instance(), &AssetCache::changed, this, [this] { update(); });
}

void Viewport::setScene(const SceneData& scene)
{
  m_scene = scene;
  if(!m_scene.find(m_painter.selected))
    m_painter.selected = -1;
  update();
}

void Viewport::setSelected(int32_t id)
{
  m_painter.selected = m_scene.find(id) ? id : -1;
  update();
}

void Viewport::setMode(GizmoMode m)
{
  m_painter.mode = m;
  m_painter.hover = Handle::None;
  update();
}

void Viewport::setLocalAxes(bool local)
{
  m_painter.localAxes = local;
  update();
}

void Viewport::setViewFov(float degrees)
{
  // Same framing: what was at the target keeps its size on the screen.
  auto& cam = m_painter.camera;
  const float before = std::tan(0.5f * cam.fov * pi / 180.f);
  cam.fov = std::clamp(degrees, 10.f, 120.f);
  cam.distance *= before / std::tan(0.5f * cam.fov * pi / 180.f);
  update();
}

void Viewport::frame()
{
  m_painter.frame(m_scene, m_painter.selected);
  update();
}

QVector3D Viewport::groundPoint(QPointF pos) const
{
  QVector3D ro, rd, hit;
  m_painter.ray(pos, ro, rd);
  if(rd.y() < -1e-3f && rayPlane(ro, rd, {}, {0, 1, 0}, hit)
     && (hit - ro).length() < 20.f * m_painter.camera.distance)
    return hit;
  return {m_painter.camera.target.x(), 0.f, m_painter.camera.target.z()};
}

void Viewport::paintEvent(QPaintEvent*)
{
  QPainter p{this};
  m_painter.paint(p, rect(), m_scene);
  p.setPen(QColor(255, 255, 255, 90));
  QFont f = p.font();
  f.setPointSizeF(8);
  p.setFont(f);
  const char* modeName = "All (T)";
  switch(m_painter.mode)
  {
    case GizmoMode::Universal: break;
    case GizmoMode::Move: modeName = "Move (W)"; break;
    case GizmoMode::Rotate: modeName = "Rotate (E)"; break;
    case GizmoMode::Scale: modeName = "Scale (R)"; break;
  }
  p.drawText(
      rect().adjusted(8, 6, -8, -6), Qt::AlignLeft | Qt::AlignBottom,
      QStringLiteral("%1, %2 axes (X)   |   F1: keys")
          .arg(QLatin1String(modeName))
          .arg(m_painter.localAxes ? QStringLiteral("own") : QStringLiteral("world")));

  if(m_showHelp)
  {
    const QString help = shortcutHelp();
    QFont hf = p.font();
    hf.setPointSizeF(9);
    p.setFont(hf);
    const QRect box
        = p.boundingRect(rect().adjusted(24, 24, -24, -24), Qt::AlignLeft | Qt::AlignTop, help)
              .adjusted(-12, -10, 12, 10);
    p.fillRect(box, QColor(20, 21, 24, 225));
    p.setPen(QColor(90, 92, 100));
    p.drawRect(box);
    p.setPen(QColor(225, 225, 225));
    p.drawText(box.adjusted(12, 10, -12, -10), Qt::AlignLeft | Qt::AlignTop, help);
  }
}

QString Viewport::shortcutHelp()
{
  return QStringLiteral(
      "Gizmo\n"
      "  T  all handles      W  move      E  rotate      R  scale\n"
      "  X  world / own axes      Ctrl while dragging: steps      Escape: give the drag up\n"
      "Selection\n"
      "  Tab / Shift+Tab  next / previous node      Escape  select nothing\n"
      "  Arrows  move 0.1 on the ground      Page Up / Down  move 0.1 up / down      Shift: 1, Ctrl: 0.01\n"
      "  H  hide / show      Delete  remove      F2  rename\n"
      "  Ctrl+D  duplicate      Ctrl+C / X / V  copy / cut / paste      Ctrl+G  put in a new group\n"
      "  Ctrl+Z / Ctrl+Shift+Z  undo / redo      Shift+A  add a node\n"
      "View\n"
      "  F  frame the selection      A or Home  frame everything\n"
      "  1 / 3 / 7  front / right / top (Ctrl: back / left / bottom)      0  through the active camera\n"
      "  + / -  zoom      G  grid      N  names      F1  this list\n"
      "Mouse\n"
      "  click  select      drag a handle  transform      drag on nothing or middle  orbit\n"
      "  right or Shift+middle  pan      wheel  zoom");
}

void Viewport::viewThrough(int32_t cameraNode)
{
  const auto* n = m_scene.find(cameraNode);
  if(!n)
    return;
  const QMatrix4x4 world = m_scene.worldMatrix(n->id);
  const QVector3D eye = column(world, 3);
  // A scene camera looks along its -Z.
  const QVector3D back = column(world, 2).normalized();
  auto& cam = m_painter.camera;
  cam.fov = std::clamp(n->fov, 10.f, 120.f);
  cam.yaw = std::atan2(back.x(), back.z()) * 180.f / pi;
  cam.pitch = std::clamp(std::asin(std::clamp(back.y(), -1.f, 1.f)) * 180.f / pi, -89.f, 89.f);
  cam.target = eye - cam.distance * back;
  update();
}

template <typename F>
void Viewport::editSelected(F&& f)
{
  auto* node = m_scene.find(m_painter.selected);
  if(!node || m_drag == Drag::Gizmo)
    return;
  f(*node);
  if(onEdited)
    onEdited(m_scene);
  if(onEditFinished)
    onEditFinished();
  update();
}

void Viewport::beginGizmoDrag(int handle, QPointF pos)
{
  using namespace Handle;
  const auto* node = m_scene.find(m_painter.selected);
  if(!node)
    return;
  m_drag = Drag::Gizmo;
  m_handle = handle;
  m_startNode = *node;
  m_edited = false;
  m_origin = m_painter.gizmoOrigin;
  m_length = m_painter.gizmoLength;
  for(int a = 0; a < 3; a++)
    m_frame[a] = m_painter.gizmoAxis[a];

  const QMatrix4x4 parent = m_scene.parentWorldMatrix(node->id);
  m_parentInverse = parent.inverted();
  QMatrix3x3 r;
  for(int c = 0; c < 3; c++)
  {
    const QVector3D col = column(parent, c).normalized();
    r(0, c) = col.x();
    r(1, c) = col.y();
    r(2, c) = col.z();
  }
  m_parentRotation = QQuaternion::fromRotationMatrix(r);

  QVector3D ro, rd;
  m_painter.ray(pos, ro, rd);
  const QVector3D viewDir = (m_painter.camera.eye() - m_origin).normalized();
  m_tangentRotation = false;

  if(handle >= MoveX && handle <= MoveZ)
  {
    m_axis = m_frame[handle - MoveX];
    m_startParam = axisParameter(ro, rd, m_origin, m_axis);
  }
  else if(handle >= PlaneX && handle <= PlaneZ)
  {
    m_planeNormal = m_frame[handle - PlaneX];
    if(!rayPlane(ro, rd, m_origin, m_planeNormal, m_startHit))
      m_startHit = m_origin;
  }
  else if(handle == MoveFree)
  {
    m_planeNormal = viewDir;
    if(!rayPlane(ro, rd, m_origin, m_planeNormal, m_startHit))
      m_startHit = m_origin;
  }
  else if(handle >= RotX && handle <= RotScreen)
  {
    m_axis = m_painter.rotationAxis(handle);
    // Where the ring was grabbed.
    m_startHit = m_painter.nearestRingPoint(handle, pos);
    // A ring seen from its edge has no plane the mouse can point into: there
    // the angle follows the mouse along the ring's tangent on the screen.
    m_tangentRotation = std::abs(QVector3D::dotProduct(m_axis, viewDir)) < 0.35f;
    const QVector3D radial = (m_startHit - m_origin);
    const QVector3D tangent = QVector3D::crossProduct(m_axis, radial.normalized());
    QPointF s0, s1, sc;
    if(m_painter.project(m_startHit, s0)
       && m_painter.project(m_startHit + 0.05f * radial.length() * tangent, s1)
       && m_painter.project(m_origin, sc))
    {
      QPointF d = s1 - s0;
      const double len = std::hypot(d.x(), d.y());
      if(len > 1e-3)
        m_tangent = d / len;
      else
        m_tangentRotation = false;
      // One radian of turn moves the grabbed point by one radius.
      m_pixelsPerRadian = std::max(20.f, float(len) / 0.05f);
    }
    else
      m_tangentRotation = false;
  }
  else if(handle >= ScaleX && handle <= ScaleZ)
  {
    m_axis = m_painter.scaleAxis[handle - ScaleX];
    m_startParam = axisParameter(ro, rd, m_origin, m_axis);
    // Grabbed too near the centre: the ratio would run away.
    if(std::abs(m_startParam) < 0.1f * m_length)
      m_startParam = m_painter.scaleHandleDistance();
  }
  m_painter.active = handle;
  update();
}

void Viewport::dragGizmo(QPointF pos, bool snap)
{
  using namespace Handle;
  auto* node = m_scene.find(m_startNode.id);
  if(!node)
    return;
  *node = m_startNode;
  QVector3D ro, rd;
  m_painter.ray(pos, ro, rd);
  const int h = m_handle;

  auto moveBy = [&](QVector3D worldDelta) {
    if(snap)
    {
      // In steps along the gizmo's axes.
      QVector3D s{};
      for(int a = 0; a < 3; a++)
        s += m_frame[a] * snapTo(QVector3D::dotProduct(worldDelta, m_frame[a]), 0.25f);
      worldDelta = s;
    }
    node->position = m_startNode.position + m_parentInverse.mapVector(worldDelta);
    m_painter.readout = QStringLiteral("move  %1  %2  %3")
                            .arg(worldDelta.x(), 0, 'f', 3)
                            .arg(worldDelta.y(), 0, 'f', 3)
                            .arg(worldDelta.z(), 0, 'f', 3);
  };

  if(h >= MoveX && h <= MoveZ)
  {
    const float t = axisParameter(ro, rd, m_origin, m_axis) - m_startParam;
    moveBy(t * m_axis);
  }
  else if((h >= PlaneX && h <= PlaneZ) || h == MoveFree)
  {
    QVector3D hit;
    if(!rayPlane(ro, rd, m_origin, m_planeNormal, hit))
      return;
    moveBy(hit - m_startHit);
  }
  else if(h >= RotX && h <= RotScreen)
  {
    float angle = 0.f;
    QVector3D hit;
    if(m_tangentRotation)
    {
      const QPointF d = pos - m_pressPos;
      angle = float(d.x() * m_tangent.x() + d.y() * m_tangent.y()) / m_pixelsPerRadian;
    }
    else if(rayPlane(ro, rd, m_origin, m_axis, hit))
    {
      const QVector3D v0 = m_startHit - m_origin, v = hit - m_origin;
      angle = std::atan2(
          QVector3D::dotProduct(QVector3D::crossProduct(v0, v), m_axis),
          QVector3D::dotProduct(v0, v));
    }
    else
      return;
    float degrees = angle * 180.f / pi;
    if(snap)
      degrees = snapTo(degrees, 15.f);
    // About an axis of the world: through the parent's rotation and back.
    const QQuaternion world = QQuaternion::fromAxisAndAngle(m_axis, degrees);
    const QQuaternion q = m_parentRotation.inverted() * world * m_parentRotation
                          * m_startNode.orientation();
    node->rotation = q.normalized().toEulerAngles();
    m_painter.readout = QStringLiteral("rotate  %1°").arg(degrees, 0, 'f', 1);
  }
  else if(h >= ScaleX && h <= ScaleZ)
  {
    const float t = axisParameter(ro, rd, m_origin, m_axis);
    float f = std::clamp(t / m_startParam, 0.01f, 1000.f);
    if(snap)
      f = std::max(0.1f, snapTo(f, 0.1f));
    node->scale[h - ScaleX] = m_startNode.scale[h - ScaleX] * f;
    m_painter.readout = QStringLiteral("scale  x %1").arg(f, 0, 'f', 2);
  }
  else if(h == ScaleUniform)
  {
    float f = std::max(
        0.01f,
        1.f + float((pos.x() - m_pressPos.x()) - (pos.y() - m_pressPos.y())) * 0.008f);
    if(snap)
      f = std::max(0.1f, snapTo(f, 0.1f));
    node->scale = m_startNode.scale * f;
    m_painter.readout = QStringLiteral("scale  x %1").arg(f, 0, 'f', 2);
  }
  m_edited = true;
  if(onEdited)
    onEdited(m_scene);
  update();
}

void Viewport::endGizmoDrag(bool cancel)
{
  if(m_drag != Drag::Gizmo)
    return;
  m_drag = Drag::None;
  m_painter.active = Handle::None;
  m_painter.readout.clear();
  if(cancel)
  {
    if(auto* node = m_scene.find(m_startNode.id))
      *node = m_startNode;
    if(m_edited && onEditCancelled)
      onEditCancelled();
  }
  else if(m_edited && onEditFinished)
    onEditFinished();
  m_edited = false;
  update();
}

void Viewport::mousePressEvent(QMouseEvent* ev)
{
  setFocus();
  m_last = m_pressPos = ev->position();
  const bool alt = ev->modifiers() & Qt::AltModifier, shift = ev->modifiers() & Qt::ShiftModifier;
  if(m_drag == Drag::Gizmo)
    return;
  if(ev->button() == Qt::MiddleButton || (ev->button() == Qt::LeftButton && alt))
  {
    m_drag = shift ? Drag::Pan : Drag::Orbit;
    return;
  }
  if(ev->button() == Qt::RightButton)
  {
    m_drag = Drag::Pan;
    return;
  }
  if(ev->button() != Qt::LeftButton)
    return;

  const int handle = m_painter.pickGizmo(ev->position());
  if(handle != Handle::None && m_scene.find(m_painter.selected))
  {
    beginGizmoDrag(handle, ev->position());
    return;
  }
  m_drag = Drag::Undecided;
}

void Viewport::mouseMoveEvent(QMouseEvent* ev)
{
  const QPointF d = ev->position() - m_last;
  m_last = ev->position();
  auto& cam = m_painter.camera;
  if(m_drag == Drag::Undecided)
  {
    const QPointF total = ev->position() - m_pressPos;
    if(std::hypot(total.x(), total.y()) > 4.)
      m_drag = Drag::Orbit;
  }
  switch(m_drag)
  {
    case Drag::Orbit:
      cam.yaw -= float(d.x()) * 0.4f;
      cam.pitch = std::clamp(cam.pitch + float(d.y()) * 0.4f, -89.f, 89.f);
      update();
      break;
    case Drag::Pan:
    {
      // Along the view's own right and up, at the target's distance.
      const QMatrix4x4 inv = cam.view().inverted();
      const float k = cam.distance * std::tan(0.5f * cam.fov * pi / 180.f) * 2.f
                      / std::max(1, height());
      cam.target += (-float(d.x()) * column(inv, 0) + float(d.y()) * column(inv, 1)) * k;
      update();
      break;
    }
    case Drag::Gizmo:
      dragGizmo(ev->position(), ev->modifiers() & Qt::ControlModifier);
      break;
    case Drag::Undecided:
      break;
    case Drag::None:
    {
      const int handle = m_painter.pickGizmo(ev->position());
      if(handle != m_painter.hover)
      {
        m_painter.hover = handle;
        update();
      }
      break;
    }
  }
}

void Viewport::mouseReleaseEvent(QMouseEvent* ev)
{
  if(m_drag == Drag::Gizmo)
  {
    endGizmoDrag(false);
    return;
  }
  if(m_drag == Drag::Undecided)
  {
    // A click: select what is under it, or nothing.
    const int32_t hit = m_painter.pickNode(ev->position());
    m_painter.selected = hit;
    if(onSelected)
      onSelected(hit);
    update();
  }
  m_drag = Drag::None;
}

void Viewport::wheelEvent(QWheelEvent* ev)
{
  auto& cam = m_painter.camera;
  cam.distance = std::clamp(
      cam.distance * std::pow(0.999f, float(ev->angleDelta().y())), 0.2f, 50000.f);
  update();
  ev->accept();
}

void Viewport::keyPressEvent(QKeyEvent* ev)
{
  if(handleKey(ev))
    ev->accept();
  else
    QWidget::keyPressEvent(ev);
}

bool Viewport::handleKey(QKeyEvent* ev)
{
  auto setM = [&](GizmoMode m) {
    setMode(m);
    if(onModeChanged)
      onModeChanged(m);
  };
  const auto mods = ev->modifiers() & ~Qt::KeypadModifier;
  const bool ctrl = mods & Qt::ControlModifier, shift = mods & Qt::ShiftModifier;
  auto& cam = m_painter.camera;
  // Arrow keys: along the ground, in steps.
  auto nudge = [&](QVector3D d) {
    const float step = shift ? 1.f : ctrl ? 0.01f : 0.1f;
    editSelected([&](SceneNode& n) {
      // A step of the world, whatever the parent's size and turn.
      n.position += m_scene.parentWorldMatrix(n.id).inverted().mapVector(step * d);
    });
  };
  auto lookFrom = [&](float yaw, float pitch) {
    cam.yaw = yaw;
    cam.pitch = pitch;
    update();
  };

  // Keys that need no modifier beyond Shift / Ctrl as a variant.
  switch(ev->key())
  {
    case Qt::Key_Escape:
      if(m_drag == Drag::Gizmo)
        endGizmoDrag(true);
      else if(m_showHelp)
      {
        m_showHelp = false;
        update();
      }
      else if(m_painter.selected >= 0)
      {
        m_painter.selected = -1;
        if(onSelected)
          onSelected(-1);
        update();
      }
      else
        return false;
      return true;
    case Qt::Key_F1:
    case Qt::Key_Question:
      m_showHelp = !m_showHelp;
      update();
      return true;
    case Qt::Key_Left: nudge({-1, 0, 0}); return true;
    case Qt::Key_Right: nudge({1, 0, 0}); return true;
    case Qt::Key_Up: nudge({0, 0, -1}); return true;
    case Qt::Key_Down: nudge({0, 0, 1}); return true;
    case Qt::Key_PageUp: nudge({0, 1, 0}); return true;
    case Qt::Key_PageDown: nudge({0, -1, 0}); return true;
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
    {
      if(m_scene.nodes.empty())
        return true;
      const int count = int(m_scene.nodes.size());
      int at = -1;
      for(int i = 0; i < count; i++)
        if(m_scene.nodes[i].id == m_painter.selected)
          at = i;
      const bool back = ev->key() == Qt::Key_Backtab || shift;
      at = at < 0 ? (back ? count - 1 : 0) : (at + (back ? count - 1 : 1)) % count;
      m_painter.selected = m_scene.nodes[at].id;
      if(onSelected)
        onSelected(m_painter.selected);
      update();
      return true;
    }
    case Qt::Key_1: lookFrom(ctrl ? 180.f : 0.f, 0.f); return true;
    case Qt::Key_3: lookFrom(ctrl ? -90.f : 90.f, 0.f); return true;
    case Qt::Key_7: lookFrom(0.f, ctrl ? -89.f : 89.f); return true;
    case Qt::Key_0:
      for(const auto& n : m_scene.nodes)
        if(n.kind == NodeKind::Camera && n.activeCamera)
          viewThrough(n.id);
      return true;
    case Qt::Key_Plus:
    case Qt::Key_Equal:
      cam.distance = std::max(0.2f, cam.distance * 0.85f);
      update();
      return true;
    case Qt::Key_Minus:
      cam.distance = std::min(50000.f, cam.distance / 0.85f);
      update();
      return true;
    case Qt::Key_Home:
      m_painter.frame(m_scene, -1);
      update();
      return true;
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
      if(onDeleteRequested)
        onDeleteRequested();
      return true;
    default:
      break;
  }

  // Letters: left to the editor's own shortcuts when Ctrl or Alt is held.
  if(mods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
    return false;
  if(shift)
    return false;
  switch(ev->key())
  {
    case Qt::Key_T: setM(GizmoMode::Universal); break;
    case Qt::Key_W: setM(GizmoMode::Move); break;
    case Qt::Key_E: setM(GizmoMode::Rotate); break;
    case Qt::Key_R: setM(GizmoMode::Scale); break;
    case Qt::Key_X:
      setLocalAxes(!m_painter.localAxes);
      if(onLocalAxesChanged)
        onLocalAxesChanged(m_painter.localAxes);
      break;
    case Qt::Key_F: frame(); break;
    case Qt::Key_A:
      m_painter.frame(m_scene, -1);
      update();
      break;
    case Qt::Key_H:
      editSelected([](SceneNode& n) { n.visible = !n.visible; });
      break;
    case Qt::Key_G:
      m_painter.showGrid = !m_painter.showGrid;
      update();
      break;
    case Qt::Key_N:
      m_painter.showNames = !m_painter.showNames;
      update();
      break;
    default:
      return false;
  }
  return true;
}

void Viewport::dragEnterEvent(QDragEnterEvent* ev)
{
  if(hasLocalFiles(ev->mimeData()))
    ev->acceptProposedAction();
}

void Viewport::dragMoveEvent(QDragMoveEvent* ev)
{
  if(hasLocalFiles(ev->mimeData()))
    ev->acceptProposedAction();
}

void Viewport::dropEvent(QDropEvent* ev)
{
  if(!hasLocalFiles(ev->mimeData()))
    return;
  QStringList files;
  for(const auto& u : ev->mimeData()->urls())
    if(u.isLocalFile())
      files.push_back(u.toLocalFile());
  if(onFilesDropped)
    onFilesDropped(files, groundPoint(ev->position()));
  ev->acceptProposedAction();
}
}
