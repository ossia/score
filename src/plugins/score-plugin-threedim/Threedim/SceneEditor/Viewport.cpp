#include "Viewport.hpp"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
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

void ViewportPainter::line(QPainter& p, QVector3D a, QVector3D b, int32_t node, int axis)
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
  if(node >= 0 || axis >= 0)
    m_segments.push_back({l, node, axis});
}

void ViewportPainter::polyline(
    QPainter& p, const std::vector<QVector3D>& pts, bool closed, int32_t node, int axis)
{
  for(std::size_t i = 0; i + 1 < pts.size(); i++)
    line(p, pts[i], pts[i + 1], node, axis);
  if(closed && pts.size() > 2)
    line(p, pts.back(), pts.front(), node, axis);
}

void ViewportPainter::circle(
    QPainter& p, const QMatrix4x4& m, QVector3D centre, QVector3D u, QVector3D v,
    float radius, int32_t node, int segments, int axis)
{
  std::vector<QVector3D> pts;
  pts.reserve(segments);
  for(int i = 0; i < segments; i++)
  {
    const float a = 2.f * pi * float(i) / segments;
    pts.push_back(m.map(centre + radius * (std::cos(a) * u + std::sin(a) * v)));
  }
  polyline(p, pts, true, node, axis);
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

  if(showNames)
  {
    QPointF at;
    if(project(column(world, 3), at))
    {
      p.setPen(isSelected ? selectionColor : QColor(200, 200, 200, visible ? 200 : 90));
      p.drawText(at + QPointF{8, -6}, n.name);
    }
  }
}

void ViewportPainter::drawGizmo(QPainter& p, const SceneData& scene)
{
  const auto* n = scene.find(selected);
  if(!n)
    return;
  const QMatrix4x4 world = scene.worldMatrix(n->id);
  const QMatrix4x4 parent = scene.parentWorldMatrix(n->id);
  gizmoOrigin = column(world, 3);
  // Moving and turning happen in the parent's frame (what Position and
  // Rotation are expressed in); scaling along the node's own axes.
  const QMatrix4x4& frame = mode == GizmoMode::Scale ? world : parent;
  for(int a = 0; a < 3; a++)
  {
    gizmoAxis[a] = column(frame, a).normalized();
    if(gizmoAxis[a].isNull())
      gizmoAxis[a] = QVector3D{float(a == 0), float(a == 1), float(a == 2)};
  }
  gizmoLength = 0.16f * (camera.eye() - gizmoOrigin).length();

  for(int a = 0; a < 3; a++)
  {
    const QColor c = hoverAxis == a ? QColor(255, 235, 90) : axisColors[a];
    p.setPen(QPen{c, hoverAxis == a ? 3.2 : 2.4});
    const QVector3D tip = gizmoOrigin + gizmoLength * gizmoAxis[a];
    if(mode == GizmoMode::Rotate)
    {
      const QVector3D u = gizmoAxis[(a + 1) % 3], v = gizmoAxis[(a + 2) % 3];
      circle(p, {}, gizmoOrigin, u, v, gizmoLength, -1, 48, a);
      continue;
    }
    line(p, gizmoOrigin, tip, -1, a);
    QPointF s0, s1;
    if(!project(tip, s1) || !project(gizmoOrigin, s0))
      continue;
    p.setBrush(c);
    if(mode == GizmoMode::Move)
    {
      // Arrow head, drawn on the screen.
      QPointF d = s1 - s0;
      const double len = std::hypot(d.x(), d.y());
      if(len > 1.)
      {
        d /= len;
        const QPointF nrm{-d.y(), d.x()};
        QPolygonF head;
        head << s1 + 11. * d << s1 + 5. * nrm << s1 - 5. * nrm;
        p.drawPolygon(head);
      }
    }
    else
      p.drawRect(QRectF{s1 - QPointF{4.5, 4.5}, QSizeF{9, 9}});
    p.setBrush(Qt::NoBrush);
  }
  if(mode == GizmoMode::Scale)
  {
    // The box at the centre scales the three axes together.
    QPointF c;
    if(project(gizmoOrigin, c))
    {
      const QColor col = hoverAxis == 3 ? QColor(255, 235, 90) : QColor(230, 230, 230);
      p.setPen(QPen{col, 1.5});
      p.setBrush(col);
      const QRectF r{c - QPointF{5.5, 5.5}, QSizeF{11, 11}};
      p.drawRect(r);
      p.setBrush(Qt::NoBrush);
      m_segments.push_back({QLineF{r.topLeft(), r.bottomRight()}, -1, 3});
      m_segments.push_back({QLineF{r.topRight(), r.bottomLeft()}, -1, 3});
    }
  }
}

void ViewportPainter::paint(QPainter& p, const QRectF& rect, const SceneData& scene)
{
  m_rect = rect;
  m_segments.clear();
  m_view = camera.view();
  m_proj = camera.projection(float(rect.width() / std::max(1., rect.height())));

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
    if(showGizmo)
      drawGizmo(p, scene);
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
  int res = -1;
  for(const auto& s : m_segments)
  {
    if(s.axis < 0)
      continue;
    // The centre box wins over the lines that start in it.
    const float d = distanceToSegment(pos, s.line) - (s.axis == 3 ? 3.f : 0.f);
    if(d < best)
    {
      best = d;
      res = s.axis;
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
    const float h = n.isPrimitive() ? 0.5f : 0.15f;
    for(int i = 0; i < 8; i++)
    {
      const QVector3D c
          = w.map(QVector3D{(i & 1) ? h : -h, (i & 2) ? h : -h, (i & 4) ? h : -h});
      lo = {std::min(lo.x(), c.x()), std::min(lo.y(), c.y()), std::min(lo.z(), c.z())};
      hi = {std::max(hi.x(), c.x()), std::max(hi.y(), c.y()), std::max(hi.z(), c.z())};
    }
    count++;
  }
  if(count == 0)
    return;
  camera.target = 0.5f * (lo + hi);
  const float radius = std::max(0.5f * (hi - lo).length(), 0.5f);
  camera.distance = std::clamp(radius / std::tan(0.5f * camera.fov * pi / 180.f) * 1.15f, 1.f, 5000.f);
}

// ---------------------------------------------------------------------------

Viewport::Viewport(QWidget* parent)
    : QWidget{parent}
{
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
  setMinimumSize(240, 180);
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
  update();
}

void Viewport::frame()
{
  m_painter.frame(m_scene, m_painter.selected);
  update();
}

void Viewport::paintEvent(QPaintEvent*)
{
  QPainter p{this};
  m_painter.paint(p, rect(), m_scene);
  p.setPen(QColor(255, 255, 255, 90));
  QFont f = p.font();
  f.setPointSizeF(8);
  p.setFont(f);
  const char* modeName = m_painter.mode == GizmoMode::Move
                             ? "Move (W)"
                             : m_painter.mode == GizmoMode::Rotate ? "Rotate (E)" : "Scale (R)";
  p.drawText(
      rect().adjusted(8, 6, -8, -6), Qt::AlignLeft | Qt::AlignBottom,
      QStringLiteral("%1   |   middle drag: orbit   right drag: pan   wheel: zoom   F: frame")
          .arg(QLatin1String(modeName)));
}

float Viewport::axisParameter(QPointF pos, int axis) const
{
  // Parameter along the axis line of the point nearest to the mouse ray.
  QVector3D ro, rd;
  m_painter.ray(pos, ro, rd);
  const QVector3D a = m_dragAxisDir, w = m_painter.gizmoOrigin - ro;
  const float b = QVector3D::dotProduct(a, rd), d = QVector3D::dotProduct(a, w),
              e = QVector3D::dotProduct(rd, w);
  const float denom = 1.f - b * b;
  if(std::abs(denom) < 1e-5f)
    return 0.f;
  return (b * e - d) / denom;
}

void Viewport::mousePressEvent(QMouseEvent* ev)
{
  setFocus();
  m_last = m_pressPos = ev->position();
  const bool alt = ev->modifiers() & Qt::AltModifier, shift = ev->modifiers() & Qt::ShiftModifier;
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

  const int axis = m_painter.pickGizmo(ev->position());
  const auto* node = m_scene.find(m_painter.selected);
  if(axis >= 0 && node)
  {
    m_drag = Drag::Gizmo;
    m_dragAxis = axis;
    m_startNode = *node;
    m_edited = false;
    m_dragLength = m_painter.gizmoLength;
    m_dragAxisDir = axis < 3 ? m_painter.gizmoAxis[axis] : QVector3D{};
    QPointF c;
    m_painter.project(m_painter.gizmoOrigin, c);
    m_startAngle = float(std::atan2(ev->position().y() - c.y(), ev->position().x() - c.x()));
    m_startParam = axis < 3 ? axisParameter(ev->position(), axis) : 0.f;
    return;
  }

  const int32_t hit = m_painter.pickNode(ev->position());
  m_painter.selected = hit;
  if(onSelected)
    onSelected(hit);
  update();
}

void Viewport::dragGizmo(QPointF pos)
{
  auto* node = m_scene.find(m_startNode.id);
  if(!node)
    return;
  *node = m_startNode;
  const int a = m_dragAxis;
  switch(m_painter.mode)
  {
    case GizmoMode::Move:
    {
      const float t = axisParameter(pos, a) - m_startParam;
      // The axis is one of the parent's: as a vector of the parent's frame it
      // is the unit axis, scaled by how long the parent draws one unit.
      const QMatrix4x4 parent = m_scene.parentWorldMatrix(node->id);
      const float unit = std::max(column(parent, a).length(), 1e-6f);
      QVector3D d{};
      d[a] = t / unit;
      node->position = m_startNode.position + d;
      break;
    }
    case GizmoMode::Rotate:
    {
      QPointF c;
      if(!m_painter.project(m_painter.gizmoOrigin, c))
        return;
      float delta = float(std::atan2(pos.y() - c.y(), pos.x() - c.x())) - m_startAngle;
      // Seen from the side the axis points to, a positive turn is
      // anticlockwise; the screen's y goes down, so the angle is reversed there.
      const bool facing
          = QVector3D::dotProduct(m_dragAxisDir, m_painter.camera.eye() - m_painter.gizmoOrigin) > 0.f;
      if(facing)
        delta = -delta;
      QVector3D axis{};
      axis[a] = 1.f;
      const QQuaternion q
          = QQuaternion::fromAxisAndAngle(axis, delta * 180.f / pi) * m_startNode.orientation();
      node->rotation = q.toEulerAngles();
      break;
    }
    case GizmoMode::Scale:
    {
      if(a == 3)
      {
        const float f = std::max(0.01f, 1.f + float((pos.x() - m_pressPos.x()) - (pos.y() - m_pressPos.y())) * 0.008f);
        node->scale = m_startNode.scale * f;
      }
      else
      {
        const float t = axisParameter(pos, a) - m_startParam;
        const float f = std::max(0.01f, 1.f + t / std::max(m_dragLength, 1e-6f));
        node->scale[a] = m_startNode.scale[a] * f;
      }
      break;
    }
  }
  m_edited = true;
  if(onEdited)
    onEdited(m_scene);
  update();
}

void Viewport::mouseMoveEvent(QMouseEvent* ev)
{
  const QPointF d = ev->position() - m_last;
  m_last = ev->position();
  auto& cam = m_painter.camera;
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
      const float k = cam.distance * std::tan(0.5f * cam.fov * pi / 180.f) * 2.f / std::max(1, height());
      cam.target += (-float(d.x()) * column(inv, 0) + float(d.y()) * column(inv, 1)) * k;
      update();
      break;
    }
    case Drag::Gizmo:
      dragGizmo(ev->position());
      break;
    case Drag::None:
    {
      const int axis = m_painter.pickGizmo(ev->position());
      if(axis != m_painter.hoverAxis)
      {
        m_painter.hoverAxis = axis;
        update();
      }
      break;
    }
  }
}

void Viewport::mouseReleaseEvent(QMouseEvent*)
{
  if(m_drag == Drag::Gizmo && m_edited && onEditFinished)
    onEditFinished();
  m_drag = Drag::None;
  m_edited = false;
}

void Viewport::wheelEvent(QWheelEvent* ev)
{
  auto& cam = m_painter.camera;
  cam.distance = std::clamp(cam.distance * std::pow(0.999f, float(ev->angleDelta().y())), 0.2f, 5000.f);
  update();
  ev->accept();
}

void Viewport::keyPressEvent(QKeyEvent* ev)
{
  auto setM = [&](GizmoMode m) {
    setMode(m);
    if(onModeChanged)
      onModeChanged(m);
  };
  switch(ev->key())
  {
    case Qt::Key_W: setM(GizmoMode::Move); break;
    case Qt::Key_E: setM(GizmoMode::Rotate); break;
    case Qt::Key_R: setM(GizmoMode::Scale); break;
    case Qt::Key_F: frame(); break;
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
      if(onDeleteRequested)
        onDeleteRequested();
      break;
    case Qt::Key_D:
      if((ev->modifiers() & Qt::ControlModifier) && onDuplicateRequested)
        onDuplicateRequested();
      break;
    default:
      QWidget::keyPressEvent(ev);
      return;
  }
  ev->accept();
}
}
