#include "Viewport.hpp"

#include <Threedim/SceneEditor/AssetCache.hpp>
#include <Threedim/SceneEditor/ViewGeometry.hpp>

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#if QT_CONFIG(gestures)
#include <QNativeGestureEvent>
#endif
#include <QFontMetricsF>
#include <QPainter>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QPainterPath>
#include <QTimerEvent>
#include <QUrl>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <numbers>

namespace Gfx::SceneEditor
{
namespace
{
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

QVector3D ViewCamera::back() const noexcept
{
  const float y = yaw * pi / 180.f, p = pitch * pi / 180.f;
  return QVector3D{std::cos(p) * std::sin(y), std::sin(p), std::cos(p) * std::cos(y)};
}

QVector3D ViewCamera::up() const noexcept
{
  const float y = yaw * pi / 180.f, r = roll * pi / 180.f;
  const QVector3D right{std::cos(y), 0.f, -std::sin(y)};
  return std::cos(r) * QVector3D::crossProduct(back(), right) - std::sin(r) * right;
}

QVector3D ViewCamera::eye() const noexcept
{
  return target + distance * back();
}

float ViewCamera::heightAtTarget() const noexcept
{
  return 2.f * distance * std::tan(0.5f * fov * pi / 180.f);
}

float ViewCamera::farPlane() const noexcept
{
  return orthographic ? std::max(1000.f, distance * 100.f) : std::max(10000.f, distance * 1000.f);
}

float ViewCamera::nearPlane() const noexcept
{
  // An orthographic view has no eye to be behind: it shows what is on both
  // sides of where it stands.
  return orthographic ? -farPlane() : std::clamp(distance * 0.002f, 0.0005f, 1.f);
}

QString ViewCamera::axisName() const
{
  if(pitch >= 88.5f)
    return QStringLiteral("Top");
  if(pitch <= -88.5f)
    return QStringLiteral("Bottom");
  if(std::abs(pitch) > 0.01f)
    return {};
  float y = std::fmod(yaw, 360.f);
  if(y < 0.f)
    y += 360.f;
  const char* names[4] = {"Front", "Right", "Back", "Left"};
  for(int k = 0; k < 4; k++)
    if(std::abs(y - 90.f * k) < 0.01f || (k == 0 && std::abs(y - 360.f) < 0.01f))
      return QString::fromLatin1(names[k]);
  return {};
}

QMatrix4x4 ViewCamera::view() const noexcept
{
  QMatrix4x4 m;
  m.lookAt(eye(), target, up());
  return m;
}

QMatrix4x4 ViewCamera::projection(float aspect) const noexcept
{
  QMatrix4x4 m;
  if(orthographic)
  {
    const float h = 0.5f * heightAtTarget(), w = h * aspect;
    m.ortho(-w, w, -h, h, nearPlane(), farPlane());
  }
  else
    m.perspective(fov, aspect, nearPlane(), farPlane());
  return m;
}

QVector3D ViewCamera::eulerRotation() const noexcept
{
  // A scene camera looks along its -Z: its +Z points from the target to the eye.
  return QQuaternion::fromDirection(back(), up()).toEulerAngles();
}

bool ViewportPainter::project(QVector3D world, QPointF& out) const
{
  const QVector4D v = m_view * QVector4D{world, 1.f};
  if(v.z() > m_clip)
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
  const float lim = m_clip;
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

void ViewportPainter::drawNode(
    QPainter& p, const SceneNode& n, const QMatrix4x4& world, bool visible)
{
  const bool isSelected = n.id == selected;
  // Over the shaded picture: it does not show what is hidden, and neither do
  // we, unless it is what is being edited.
  if(overlayOnly && !visible && !isSelected)
    return;
  // The shapes themselves are in the picture: here only what marks them.
  const bool shapes = !overlayOnly;
  // The full figure of a light or a camera (cone, frustum): always in the
  // line view, for the selection only over the picture, which has icons.
  const bool figure = !overlayOnly || isSelected;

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
  else if(n.kind == NodeKind::Input)
    col = QColor(140, 215, 160);
  else if(n.kind == NodeKind::Part)
    col = QColor(120, 185, 140);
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
      if(overlayOnly)
        break;
      const float s = 0.25f;
      line(p, world.map(-s * X), world.map(s * X), n.id);
      line(p, world.map(-s * Y), world.map(s * Y), n.id);
      line(p, world.map(-s * Z), world.map(s * Z), n.id);
      break;
    }
    case NodeKind::Cube:
    {
      if(!shapes)
        break;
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
      if(!shapes)
        break;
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
      if(!shapes)
        break;
      circle(p, world, {}, X, Y, 0.5f, n.id);
      circle(p, world, {}, X, Z, 0.5f, n.id);
      circle(p, world, {}, Y, Z, 0.5f, n.id);
      break;
    case NodeKind::Cylinder:
      if(!shapes)
        break;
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
      if(!shapes)
        break;
      circle(p, world, {0, -0.5f, 0}, X, Z, 0.5f, n.id);
      for(int i = 0; i < 4; i++)
      {
        const float a = 0.5f * pi * i;
        line(p, world.map(QVector3D{0.5f * std::cos(a), -0.5f, 0.5f * std::sin(a)}),
             world.map(QVector3D{0, 0.5f, 0}), n.id);
      }
      break;
    case NodeKind::Torus:
      if(!shapes)
        break;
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
      if(!figure)
        break;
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
      else if(n.light == LightKind::Rect)
      {
        // The lit rectangle, and the way it shines.
        const float w = 0.5f * n.lightWidth, h = 0.5f * n.lightHeight;
        polyline(
            p,
            {m.map(QVector3D{-w, -h, 0}), m.map(QVector3D{w, -h, 0}), m.map(QVector3D{w, h, 0}),
             m.map(QVector3D{-w, h, 0})},
            true, n.id);
        line(p, m.map(QVector3D{}), m.map(-0.6f * Z), n.id);
      }
      else if(n.light == LightKind::Disk)
      {
        circle(p, m, {}, X, Y, n.lightRadius, n.id, 32);
        line(p, m.map(QVector3D{}), m.map(-0.6f * Z), n.id);
      }
      else if(n.light == LightKind::Sphere)
      {
        circle(p, m, {}, X, Y, n.lightRadius, n.id, 32);
        circle(p, m, {}, X, Z, n.lightRadius, n.id, 32);
        circle(p, m, {}, Y, Z, n.lightRadius, n.id, 32);
      }
      else if(n.light == LightKind::Dome)
      {
        // Light from all around: a half circle over the node.
        std::vector<QVector3D> arc;
        for(int i = 0; i <= 16; i++)
        {
          const float a = pi * float(i) / 16.f;
          arc.push_back(m.map(0.5f * QVector3D{std::cos(a), std::sin(a), 0}));
        }
        polyline(p, arc, false, n.id);
        line(p, m.map(QVector3D{-0.5f, 0, 0}), m.map(QVector3D{0.5f, 0, 0}), n.id);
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
    // What an input holds is not known here: its place only, as an icon.
    case NodeKind::Input:
    // A part of what comes in: where its transform puts the origin of the
    // input, as an icon.
    case NodeKind::Part:
      break;
    case NodeKind::Camera:
    {
      if(!figure)
        break;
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

  if(overlayOnly)
  {
    // Lights, cameras and groups have no shape in the picture: an icon, of
    // the same size wherever it is, that can be clicked.
    if(n.kind == NodeKind::Light || n.kind == NodeKind::Camera || n.kind == NodeKind::Empty
       || n.kind == NodeKind::Input || n.kind == NodeKind::Part)
      drawIcon(p, n, world, col);
    // The selection: the corners of its box.
    if(isSelected && n.isPrimitive())
    {
      p.setPen(QPen{selectionColor, 1.6});
      const float t = n.kind == NodeKind::Plane ? 0.f : 0.5f;
      box(p, world, {-0.5f, -t, -0.5f}, {0.5f, t, 0.5f}, -1);
    }
  }

  QString suffix;
  if(n.kind == NodeKind::Asset)
  {
    const auto asset = this->asset(n);
    if(asset && asset->ok() && asset->hasBounds())
    {
      if(shapes)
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
      else if(isSelected)
      {
        p.setPen(QPen{selectionColor, 1.6});
        box(p, world, asset->boundsMin, asset->boundsMax, -1);
      }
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
      suffix = assetNote(n);
    }
  }

  if(showNames || !suffix.isEmpty())
  {
    QPointF at;
    if(project(column(world, 3), at))
    {
      p.setPen(isSelected ? selectionColor : QColor(200, 200, 200, visible ? 200 : 90));
      p.drawText(at + QPointF{8, -6}, n.name + suffix);
    }
  }
}

std::shared_ptr<const LoadedAsset> ViewportPainter::asset(const SceneNode& n) const
{
  return AssetCache::instance().get(locate ? locate(n.assetPath) : n.assetPath);
}

QString ViewportPainter::assetNote(const SceneNode& n) const
{
  if(n.kind != NodeKind::Asset)
    return {};
  if(n.assetPath.isEmpty())
    return QStringLiteral(" (no file)");
  const auto asset = this->asset(n);
  if(!asset)
    return QStringLiteral(" (loading)");
  if(!asset->ok())
    return QStringLiteral(" (cannot load)");
  // Loaded, and part of the scene: a volume, for one, which only the
  // renderers of the score draw.
  if(!asset->hasBounds())
    return QStringLiteral(" (not drawn in this view)");
  return {};
}

void ViewportPainter::box(
    QPainter& p, const QMatrix4x4& world, QVector3D lo, QVector3D hi, int32_t node)
{
  // The eight corners, each with a quarter of the three edges that meet there.
  for(int i = 0; i < 8; i++)
  {
    const QVector3D c{(i & 1) ? hi.x() : lo.x(), (i & 2) ? hi.y() : lo.y(),
                      (i & 4) ? hi.z() : lo.z()};
    for(int a = 0; a < 3; a++)
    {
      QVector3D d = c;
      d[a] = c[a] + 0.25f * (((i >> a) & 1) ? lo[a] - hi[a] : hi[a] - lo[a]);
      if(d != c)
        line(p, world.map(c), world.map(d), node);
    }
  }
}

float ViewportPainter::unitsPerPixel(QVector3D world) const
{
  const float h = float(std::max(1., m_rect.height()));
  if(camera.orthographic)
    return camera.heightAtTarget() / h;
  const float depth
      = std::max(1e-4f, QVector3D::dotProduct(camera.eye() - world, camera.back()));
  return 2.f * depth * std::tan(0.5f * camera.fov * pi / 180.f) / h;
}

QVector3D ViewportPainter::towardsEye(QVector3D world) const
{
  return camera.orthographic ? camera.back() : (camera.eye() - world).normalized();
}

void ViewportPainter::drawIcon(
    QPainter& p, const SceneNode& n, const QMatrix4x4& world, QColor col)
{
  const QVector3D origin = column(world, 3);
  QPointF c;
  if(!project(origin, c))
    return;
  const double s = iconScale;
  const bool isSelected = n.id == selected;
  const QColor dark{20, 21, 24, 200};
  auto pick = [&](double r) {
    m_segments.push_back({QLineF{c - QPointF{r, 0}, c + QPointF{r, 0}}, n.id, -1, 6.f});
    m_segments.push_back({QLineF{c - QPointF{0, r}, c + QPointF{0, r}}, n.id, -1, 6.f});
  };
  // Which way it points: a short line of fixed length on the screen.
  auto direction = [&](double pixels) {
    const QVector3D dir = -column(world, 2).normalized();
    QPointF tip;
    if(project(origin + dir * (float(pixels) * unitsPerPixel(origin)), tip))
    {
      p.setPen(QPen{dark, 3.4});
      p.drawLine(c, tip);
      p.setPen(QPen{col, 1.6});
      p.drawLine(c, tip);
    }
  };

  if(n.kind == NodeKind::Light)
  {
    if(n.light != LightKind::Point && n.light != LightKind::Sphere
       && n.light != LightKind::Dome && !isSelected)
      direction(30. * s);
    p.setPen(QPen{dark, 1.2});
    p.setBrush(col);
    p.drawEllipse(c, 5.5 * s, 5.5 * s);
    p.setBrush(Qt::NoBrush);
    for(int i = 0; i < 8; i++)
    {
      const double a = 0.25 * pi * i;
      const QPointF d{std::cos(a), std::sin(a)};
      p.setPen(QPen{dark, 3.0});
      p.drawLine(c + 8. * s * d, c + 11.5 * s * d);
      p.setPen(QPen{col, 1.4});
      p.drawLine(c + 8. * s * d, c + 11.5 * s * d);
    }
    pick(9. * s);
  }
  else if(n.kind == NodeKind::Camera)
  {
    if(!isSelected)
      direction(26. * s);
    // A body and a lens, as cameras are drawn everywhere.
    p.setPen(QPen{dark, 1.2});
    p.setBrush(col);
    const QRectF body{c.x() - 8. * s, c.y() - 5. * s, 11. * s, 10. * s};
    p.drawRoundedRect(body, 1.5, 1.5);
    p.drawPolygon(QPolygonF{{QPointF{body.right(), c.y()},
                             QPointF{body.right() + 6. * s, c.y() - 5. * s},
                             QPointF{body.right() + 6. * s, c.y() + 5. * s}}});
    p.setBrush(Qt::NoBrush);
    if(n.activeCamera)
    {
      // The one the scene is seen through.
      p.setBrush(QColor(255, 255, 255));
      p.setPen(Qt::NoPen);
      p.drawEllipse(body.center(), 2. * s, 2. * s);
      p.setBrush(Qt::NoBrush);
    }
    pick(9. * s);
  }
  else if(n.kind == NodeKind::Input)
  {
    // A socket: a ring, and an arrow coming into it.
    p.setPen(QPen{dark, 3.4});
    p.drawEllipse(c, 6.5 * s, 6.5 * s);
    p.setPen(QPen{col, 1.8});
    p.drawEllipse(c, 6.5 * s, 6.5 * s);
    const QPointF tail = c - QPointF{15. * s, 0.}, tip = c - QPointF{2. * s, 0.};
    for(const auto& pen : {QPen{dark, 3.4}, QPen{col, 1.8}})
    {
      p.setPen(pen);
      p.drawLine(tail, tip);
      p.drawLine(tip, tip + QPointF{-4. * s, -3.5 * s});
      p.drawLine(tip, tip + QPointF{-4. * s, 3.5 * s});
    }
    pick(9. * s);
  }
  else if(n.kind == NodeKind::Part)
  {
    // A piece taken out of a whole: a small square in the corner of a larger one.
    for(const auto& pen : {QPen{dark, 3.4}, QPen{col, 1.6}})
    {
      p.setPen(pen);
      p.drawRect(QRectF{c.x() - 7. * s, c.y() - 7. * s, 14. * s, 14. * s});
      p.drawRect(QRectF{c.x() - 1. * s, c.y() - 1. * s, 8. * s, 8. * s});
    }
    pick(8. * s);
  }
  else
  {
    // A group: its three axes, short.
    const float len = float(10. * s) * unitsPerPixel(origin);
    for(int a = 0; a < 3; a++)
    {
      const QVector3D axis = column(world, a).normalized() * len;
      QPointF a0, a1;
      if(project(origin - axis, a0) && project(origin + axis, a1))
      {
        p.setPen(QPen{dark, 3.0});
        p.drawLine(a0, a1);
        p.setPen(QPen{col, 1.3});
        p.drawLine(a0, a1);
      }
    }
    pick(8. * s);
  }
  if(isSelected)
  {
    p.setPen(QPen{selectionColor, 1.6});
    p.drawEllipse(c, 15. * s, 15. * s);
  }
}

namespace
{
//! Whether a ray (any length of direction) meets a box.
bool hitsBox(QVector3D o, QVector3D d, QVector3D lo, QVector3D hi)
{
  float t0 = 0.f, t1 = 1e30f;
  for(int a = 0; a < 3; a++)
  {
    if(std::abs(d[a]) < 1e-12f)
    {
      if(o[a] < lo[a] || o[a] > hi[a])
        return false;
      continue;
    }
    float ta = (lo[a] - o[a]) / d[a], tb = (hi[a] - o[a]) / d[a];
    if(ta > tb)
      std::swap(ta, tb);
    t0 = std::max(t0, ta);
    t1 = std::min(t1, tb);
    if(t0 > t1)
      return false;
  }
  return true;
}
}

int32_t ViewportPainter::castRay(const SceneData& scene, QPointF pos, float* distance) const
{
  QVector3D ro, rd;
  ray(pos, ro, rd);
  // A point of a cloud is hit when the click is within five pixels of it.
  const float h = float(std::max(1., m_rect.height()));
  const float tangent
      = camera.orthographic ? 0.f : 5.f * 2.f * std::tan(0.5f * camera.fov * pi / 180.f) / h;
  const float slack = camera.orthographic ? 5.f * camera.heightAtTarget() / h : 0.f;

  float best = 1e30f;
  int32_t res = -1;
  SceneIndex index{scene};
  index.place(scene);
  for(int32_t i = 0; i < int32_t(scene.nodes.size()); i++)
  {
    const auto& n = scene.nodes[i];
    if(!index.visible(i))
      continue;
    std::shared_ptr<const ViewGeometry> g;
    if(n.isPrimitive())
      g = shapeViewGeometry(n.kind);
    else if(n.kind == NodeKind::Asset)
    {
      if(const auto asset = this->asset(n))
        g = asset->view;
    }
    if(!g || g->empty())
      continue;
    bool invertible = false;
    const QMatrix4x4 inv = index.world(i).inverted(&invertible);
    if(!invertible)
      continue;
    // In the node's own space the direction is not of unit length, and a
    // parameter along it is a distance in the world.
    const QVector3D o = inv.map(ro), d = inv.mapVector(rd);
    const float len = d.length();
    if(len < 1e-12f)
      continue;
    float t = -1.f;
    if(!g->indices.empty())
    {
      const QVector3D margin = 0.01f * (g->boundsMax - g->boundsMin) + QVector3D{1e-4f, 1e-4f, 1e-4f};
      if(!g->points.empty() || hitsBox(o, d, g->boundsMin - margin, g->boundsMax + margin))
        t = g->intersect(o, d);
    }
    if(!g->points.empty())
    {
      float along = 0.f;
      if(g->nearestPoint(o, d / len, tangent, slack * len, along) >= 0.f)
      {
        const float tw = along / len;
        if(t < 0.f || tw < t)
          t = tw;
      }
    }
    if(t > 0.f && t < best)
    {
      best = t;
      res = n.id;
    }
  }
  if(distance)
    *distance = res >= 0 ? best : -1.f;
  return res;
}

void ViewportPainter::drawCompass(QPainter& p)
{
  m_compass.clear();
  const double s = iconScale;
  const QPointF c{m_rect.right() - 46. * s, m_rect.top() + 46. * s};
  const double len = 28. * s;
  // The world's axes as the camera sees them.
  const QVector3D right{m_view(0, 0), m_view(0, 1), m_view(0, 2)};
  const QVector3D up{m_view(1, 0), m_view(1, 1), m_view(1, 2)};
  const QVector3D back{m_view(2, 0), m_view(2, 1), m_view(2, 2)};
  struct End
  {
    int what;
    QVector3D dir;
    float depth;
  };
  End ends[6];
  for(int a = 0; a < 3; a++)
    for(int neg = 0; neg < 2; neg++)
    {
      QVector3D d{float(a == 0), float(a == 1), float(a == 2)};
      if(neg)
        d = -d;
      ends[2 * a + neg] = {2 * a + neg, d, QVector3D::dotProduct(d, back)};
    }
  // The farthest first: the nearest stays on top.
  std::sort(std::begin(ends), std::end(ends), [](const End& a, const End& b) {
    return a.depth < b.depth;
  });
  p.setPen(Qt::NoPen);
  p.setBrush(QColor(0, 0, 0, 70));
  p.drawEllipse(c, 40. * s, 40. * s);
  QFont f = p.font();
  f.setPointSizeF(7.5);
  f.setBold(true);
  p.setFont(f);
  const char* names[3] = {"X", "Y", "Z"};
  for(const End& e : ends)
  {
    const int axis = e.what / 2;
    const bool negative = e.what & 1;
    const QPointF tip
        = c + QPointF{QVector3D::dotProduct(e.dir, right) * len, -QVector3D::dotProduct(e.dir, up) * len};
    QColor col = axisColors[axis];
    // Dimmer when it points away.
    if(e.depth < 0.f)
      col = col.darker(100 + int(-e.depth * 70.f));
    if(!negative)
    {
      p.setPen(QPen{col, 2.0});
      p.drawLine(c, tip);
      p.setPen(Qt::NoPen);
      p.setBrush(col);
      p.drawEllipse(tip, 8. * s, 8. * s);
      p.setPen(QColor(15, 15, 18));
      p.drawText(QRectF{tip.x() - 8. * s, tip.y() - 8. * s, 16. * s, 16. * s}, Qt::AlignCenter,
                 QLatin1String(names[axis]));
      m_compass.push_back({tip, 9. * s, e.what});
    }
    else
    {
      p.setPen(QPen{col, 1.4});
      p.setBrush(QColor(col.red(), col.green(), col.blue(), 70));
      p.drawEllipse(tip, 5.5 * s, 5.5 * s);
      m_compass.push_back({tip, 7. * s, e.what});
    }
  }
  p.setBrush(Qt::NoBrush);
  // Under it: which projection, and a click changes it.
  f.setBold(false);
  f.setPointSizeF(8);
  p.setFont(f);
  const QRectF label{c.x() - 44. * s, c.y() + 42. * s, 88. * s, 16. * s};
  p.setPen(QColor(255, 255, 255, 150));
  p.drawText(label, Qt::AlignCenter,
             camera.orthographic ? QStringLiteral("Orthographic") : QStringLiteral("Perspective"));
  m_compass.push_back({label.center(), 0., 6});
}

int ViewportPainter::pickCompass(QPointF pos) const
{
  // The nearest end wins: they overlap when an axis points at the viewer.
  int res = -1;
  double best = 1e9;
  for(auto it = m_compass.rbegin(); it != m_compass.rend(); ++it)
  {
    if(it->what == 6)
    {
      const QRectF label{it->centre.x() - 44. * iconScale, it->centre.y() - 8. * iconScale,
                         88. * iconScale, 16. * iconScale};
      if(label.contains(pos))
        return 6;
      continue;
    }
    const double d = std::hypot(pos.x() - it->centre.x(), pos.y() - it->centre.y());
    if(d <= it->radius && d < best)
    {
      best = d;
      res = it->what;
      // Drawn last, on top: no need to look further.
      break;
    }
  }
  return res;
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
  return towardsEye(gizmoOrigin);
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
  gizmoLength = camera.orthographic
                    ? 0.16f * camera.heightAtTarget()
                    : 0.16f * (camera.eye() - gizmoOrigin).length() * 2.f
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
  const QVector3D toEye = towardsEye(gizmoOrigin);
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
  const QVector3D toEye = towardsEye(gizmoOrigin);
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
  m_clip = camera.orthographic ? 1e30f : -camera.nearPlane();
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
  if(!overlayOnly)
  {
    QLinearGradient bg{rect.topLeft(), rect.bottomLeft()};
    bg.setColorAt(0, QColor(46, 48, 54));
    bg.setColorAt(1, QColor(28, 29, 33));
    p.fillRect(rect, bg);
  }

  if(showGrid && !overlayOnly)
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
  m_index.build(scene);
  m_index.place(scene);
  auto draw = [&](int32_t i) {
    drawNode(p, scene.nodes[i], m_index.world(i), m_index.visible(i));
  };
  const int32_t sel = m_index.find(selected);
  for(int32_t i = 0; i < int32_t(scene.nodes.size()); i++)
    if(i != sel)
      draw(i);
  // The selection last: on top, and first found when picking a shared edge.
  if(sel >= 0)
  {
    draw(sel);
    if(showGizmo && updateGizmo(scene))
      drawGizmo(p);
  }

  if(showCompass)
    drawCompass(p);
  else
    m_compass.clear();

  if(!readout.isEmpty() && !showCompass)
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
  // Everything: the shapes, when there are any. The lights and cameras
  // around them are placed to light and see them, and framing those too
  // makes what matters small.
  // The same goes for what is under a node, and for a group, which is what is
  // in it.
  const auto isShape
      = [](const SceneNode& n) { return n.isPrimitive() || n.kind == NodeKind::Asset; };
  SceneIndex index{scene};
  index.place(scene);
  std::vector<int32_t> framed;
  if(node >= 0)
  {
    if(const int32_t at = index.find(node); at >= 0)
      framed = index.subtree(at);
  }
  else
  {
    framed.resize(scene.nodes.size());
    std::iota(framed.begin(), framed.end(), 0);
  }
  const bool anyShape = std::any_of(framed.begin(), framed.end(), [&](int32_t k) {
    return isShape(scene.nodes[k]);
  });
  for(const int32_t k : framed)
  {
    const auto& n = scene.nodes[k];
    if(anyShape && !isShape(n) && (n.id != node || n.kind == NodeKind::Empty))
      continue;
    const QMatrix4x4& w = index.world(k);
    // The unit box of the node, or a small one for what has no extent.
    QVector3D bmin, bmax;
    const float h = n.isPrimitive() ? 0.5f : 0.15f;
    bmin = {-h, -h, -h};
    bmax = {h, h, h};
    if(n.kind == NodeKind::Asset)
      if(auto asset = this->asset(n); asset && asset->hasBounds())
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
  // With room around it: what is framed is not what fills the view.
  const float radius = std::max(0.5f * (hi - lo).length(), 0.05f);
  camera.distance = std::clamp(
      radius / std::tan(0.5f * camera.fov * pi / 180.f) * 1.5f, 0.05f, 50000.f);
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
  setAttribute(Qt::WA_OpaquePaintEvent, true);
  m_painter.showCompass = true;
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

void Viewport::setShading(ShadingMode m)
{
  if(m == m_shading)
    return;
  m_previousShading = m_shading;
  m_shading = m;
  update();
}

void Viewport::setOrthographic(bool ortho)
{
  m_painter.camera.orthographic = ortho;
  m_autoOrtho = false;
  update();
}

void Viewport::animateTo(const ViewCamera& to)
{
  auto& cam = m_painter.camera;
  if(m_animTimer)
  {
    killTimer(m_animTimer);
    m_animTimer = 0;
  }
  // Nothing to see it move: there at once.
  if(!isVisible() || to == cam)
  {
    cam = to;
    update();
    return;
  }
  // The projection changes at once; the rest glides.
  cam.orthographic = to.orthographic;
  m_animFrom = cam;
  m_animTo = to;
  // The short way round.
  float turn = std::fmod(to.yaw - cam.yaw, 360.f);
  if(turn > 180.f)
    turn -= 360.f;
  if(turn < -180.f)
    turn += 360.f;
  m_animTo.yaw = cam.yaw + turn;
  m_animClock.start();
  m_animTimer = startTimer(15);
}

void Viewport::frame()
{
  const ViewCamera keep = m_painter.camera;
  m_painter.frame(m_scene, m_painter.selected);
  const ViewCamera to = m_painter.camera;
  m_painter.camera = keep;
  animateTo(to);
}

void Viewport::frameAll()
{
  const ViewCamera keep = m_painter.camera;
  m_painter.frame(m_scene, -1);
  const ViewCamera to = m_painter.camera;
  m_painter.camera = keep;
  animateTo(to);
}

void Viewport::lookAlong(int axis)
{
  ViewCamera to = m_painter.camera;
  to.roll = 0.f;
  switch(axis)
  {
    case 0: to.yaw = 90.f; to.pitch = 0.f; break;
    case 1: to.yaw = -90.f; to.pitch = 0.f; break;
    case 2: to.yaw = 0.f; to.pitch = 89.f; break;
    case 3: to.yaw = 0.f; to.pitch = -89.f; break;
    case 4: to.yaw = 0.f; to.pitch = 0.f; break;
    case 5: to.yaw = 180.f; to.pitch = 0.f; break;
    default: return;
  }
  // Along an axis, perspective only hides what lines up: flat until the view
  // is turned again.
  if(!to.orthographic)
  {
    to.orthographic = true;
    m_autoOrtho = true;
  }
  animateTo(to);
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

QVector3D Viewport::placementPoint(QPointF pos) const
{
  float t = -1.f;
  if(m_painter.castRay(m_scene, pos, &t) >= 0 && t > 0.f)
  {
    QVector3D ro, rd;
    m_painter.ray(pos, ro, rd);
    return ro + t * rd;
  }
  return groundPoint(pos);
}

int32_t Viewport::nodeAt(QPointF pos) const
{
  // What is drawn in lines over the picture (icons, the selection's figure)
  // first, then the shapes of the picture themselves.
  const int32_t marked = m_painter.pickNode(pos);
  if(marked >= 0 || !m_painter.overlayOnly)
    return marked;
  return m_painter.castRay(m_scene, pos);
}

namespace
{
//! Text that reads on any picture: on a dark plate of its own size.
void drawLabel(QPainter& p, const QRectF& r, int flags, const QString& text, QColor col)
{
  if(text.isEmpty())
    return;
  const QRectF plate = p.boundingRect(r, flags, text).adjusted(-5, -2, 5, 2);
  p.setPen(Qt::NoPen);
  p.setBrush(QColor(12, 13, 16, 150));
  p.drawRoundedRect(plate, 3, 3);
  p.setBrush(Qt::NoBrush);
  p.setPen(col);
  p.drawText(r, flags, text);
}

QString countText(uint64_t n, const QString& one, const QString& many)
{
  QString number;
  if(n >= 10'000'000)
    number = QStringLiteral("%1 M").arg(double(n) / 1e6, 0, 'f', 1);
  else if(n >= 1'000'000)
    number = QStringLiteral("%1 M").arg(double(n) / 1e6, 0, 'f', 2);
  else if(n >= 10'000)
    number = QStringLiteral("%1 k").arg(double(n) / 1e3, 0, 'f', 1);
  else
    number = QString::number(n);
  return number + QLatin1Char(' ') + (n == 1 ? one : many);
}
}

QString Viewport::infoText() const
{
  QString text = m_painter.camera.axisName();
  const auto* n = m_scene.find(m_painter.selected);
  if(!n)
    return text;
  if(!text.isEmpty())
    text += QLatin1Char('\n');
  text += n->name;
  if(n->kind == NodeKind::Asset)
  {
    const auto asset = m_painter.asset(*n);
    if(n->assetPath.isEmpty())
      text += tr(": no file");
    else if(!asset)
      text += tr(": loading...");
    else if(!asset->ok())
      text += tr(": cannot load the file");
    else if(asset->view)
    {
      QStringList parts;
      if(asset->view->triangles() > 0)
        parts << countText(asset->view->triangles(), tr("triangle"), tr("triangles"));
      if(asset->view->sourcePoints > 0)
        parts << (asset->view->splats ? countText(asset->view->sourcePoints, tr("splat"), tr("splats"))
                                      : countText(asset->view->sourcePoints, tr("point"), tr("points")));
      if(asset->hasBounds())
      {
        const QVector3D size = (asset->boundsMax - asset->boundsMin) * n->scale;
        parts << QStringLiteral("%1 x %2 x %3")
                     .arg(size.x(), 0, 'g', 3)
                     .arg(size.y(), 0, 'g', 3)
                     .arg(size.z(), 0, 'g', 3);
      }
      if(!parts.isEmpty())
        text += QStringLiteral(": ") + parts.join(QStringLiteral(", "));
    }
  }
  return text;
}

QString Viewport::statusText() const
{
  using namespace Handle;
  switch(m_drag)
  {
    case Drag::Gizmo:
      return tr("Ctrl: in steps (with Shift: small steps)    Shift: slow    Esc or right click: cancel");
    case Drag::Fly:
      return tr("W A S D (Z Q S D on AZERTY): move    Q E (A E): down, up    Shift: faster    wheel: speed (%1 per second)")
          .arg(m_flySpeed, 0, 'g', 3);
    case Drag::Orbit:
    case Drag::Pan:
    case Drag::Dolly:
      return {};
    default:
      break;
  }
  const int h = m_painter.hover;
  const char* axis[3] = {"X", "Y", "Z"};
  if(h >= MoveX && h <= MoveZ)
    return tr("Drag: move along %1").arg(QLatin1String(axis[h - MoveX]));
  if(h >= PlaneX && h <= PlaneZ)
    return tr("Drag: move in the plane across %1").arg(QLatin1String(axis[h - PlaneX]));
  if(h == MoveFree)
    return tr("Drag: move in the plane of the screen");
  if(h >= RotX && h <= RotZ)
    return tr("Drag: turn about %1").arg(QLatin1String(axis[h - RotX]));
  if(h == RotScreen)
    return tr("Drag: turn about the line of sight");
  if(h >= ScaleX && h <= ScaleZ)
    return tr("Drag: scale along %1").arg(QLatin1String(axis[h - ScaleX]));
  if(h == ScaleUniform)
    return tr("Drag: scale");
  if(m_painter.selected < 0)
    return tr(
        "Click: select    Drag: orbit    Shift+drag: pan    Wheel: zoom    Right drag: look around    "
        "W A S D / Z Q S D: move the view    F1: keys");
  return tr(
      "Click: select    Drag: orbit    Shift+drag: pan    Wheel: zoom    Right drag: look around    "
      "Right click: menu    F1: keys");
}

void Viewport::paintEvent(QPaintEvent*)
{
  QPainter p{this};
  QImage picture;
  if(onRender)
  {
    const qreal dpr = devicePixelRatioF();
    ViewRequest r;
    r.camera = m_painter.camera;
    r.pixels = QSize{std::max(1, int(width() * dpr)), std::max(1, int(height() * dpr))};
    r.mode = m_shading;
    r.grid = m_painter.showGrid;
    // Squares of 1, 10, 100...: about ten of them across the view.
    r.cell = std::pow(
        10.f, std::floor(std::log10(std::max(1e-6f, m_painter.camera.heightAtTarget() / 6.f))));
    r.pointSize = float(2.5 * dpr);
    picture = onRender(r);
  }
  m_painter.overlayOnly = !picture.isNull();
  if(!picture.isNull())
    p.drawImage(QRectF{rect()}, picture);
  m_painter.paint(p, rect(), m_scene);

  QFont f = p.font();
  f.setPointSizeF(8.5);
  p.setFont(f);
  const QRectF inner = QRectF{rect()}.adjusted(10, 8, -10, -8);
  drawLabel(p, inner, Qt::AlignLeft | Qt::AlignTop, infoText(), QColor(235, 235, 235, 220));
  if(!m_painter.readout.isEmpty())
  {
    QFont rf = f;
    rf.setPointSizeF(10);
    p.setFont(rf);
    // Under the two lines of the corner.
    drawLabel(
        p, inner.adjusted(0, 34, 0, 0), Qt::AlignLeft | Qt::AlignTop, m_painter.readout,
        QColor(255, 235, 90));
    p.setFont(f);
  }
  f.setPointSizeF(8);
  p.setFont(f);
  const BottomLine line = bottomLine(f);
  drawLabel(
      p, line.hintRect, Qt::AlignLeft | Qt::AlignBottom, line.hint, QColor(255, 255, 255, 170));
  drawLabel(
      p, line.toolRect, Qt::AlignRight | Qt::AlignBottom, line.tool, QColor(255, 255, 255, 130));
}

Viewport::BottomLine Viewport::bottomLine(const QFont& font) const
{
  BottomLine res;
  switch(m_painter.mode)
  {
    case GizmoMode::Universal: res.tool = tr("All"); break;
    case GizmoMode::Move: res.tool = tr("Move"); break;
    case GizmoMode::Rotate: res.tool = tr("Rotate"); break;
    case GizmoMode::Scale: res.tool = tr("Scale"); break;
  }
  res.tool = (m_painter.localAxes ? tr("%1, own axes") : tr("%1, world axes")).arg(res.tool);

  // The tool in full, the hint in what is left of it.
  const QFontMetricsF fm{font};
  const QRectF inner = QRectF{rect()}.adjusted(10, 8, -10, -8);
  res.toolRect = inner;
  res.toolRect.setLeft(inner.right() - std::ceil(fm.horizontalAdvance(res.tool)) - 1.);
  res.hintRect = inner;
  // The plates of the two labels, and some room between them.
  res.hintRect.setRight(std::max(inner.left(), res.toolRect.left() - 20.));
  res.hint = fm.elidedText(statusText(), Qt::ElideRight, res.hintRect.width());
  return res;
}

void Viewport::showHelp(bool show)
{
  if(show && !m_help)
  {
    m_help = new QPlainTextEdit{shortcutHelp(), this};
    m_help->setReadOnly(true);
    // The keys stay the view's.
    m_help->setFocusPolicy(Qt::NoFocus);
    m_help->setTextInteractionFlags(Qt::NoTextInteraction);
    m_help->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_help->viewport()->setCursor(Qt::ArrowCursor);
  }
  if(m_help)
  {
    placeHelp();
    m_help->setVisible(show);
  }
}

void Viewport::placeHelp()
{
  // As large as its text where there is room; else the lines are wrapped,
  // and it scrolls.
  const QRect room = rect().adjusted(16, 16, -16, -16);
  const int around = 2 * (m_help->frameWidth() + int(std::ceil(m_help->document()->documentMargin())));
  const QSize text = m_help->fontMetrics().size(0, shortcutHelp());
  QSize size = text + QSize{around + 4, around + 4};
  if(size.width() > room.width())
    size.setHeight(room.height());
  else if(size.height() > room.height())
    size.rwidth() += m_help->verticalScrollBar()->sizeHint().width();
  m_help->setGeometry(QRect{room.topLeft(), size.boundedTo(room.size())});
}

void Viewport::resizeEvent(QResizeEvent* ev)
{
  QWidget::resizeEvent(ev);
  if(m_help)
    placeHelp();
}

QString Viewport::shortcutHelp()
{
  return tr(
      "View\n"
      "  drag on nothing, middle button, or Alt + drag   orbit\n"
      "  Shift + drag, Shift + middle, or Alt + middle   pan\n"
      "  wheel   zoom towards the mouse      Ctrl + middle or Alt + right drag   zoom\n"
      "  right drag   look around\n"
      "  W A S D   move the view forward, left, back, right; Q E down, up: while looking around,\n"
      "      and at any time when nothing is selected (Shift: faster; wheel while looking: speed).\n"
      "      The keys are taken by their place: Z Q S D and A E on an AZERTY keyboard.\n"
      "  double click   centre the view on that point\n"
      "  F or .  frame the selection      Home  frame everything (also A, with a selection)\n"
      "  1 / 3 / 7  front / right / top (Ctrl: back / left / bottom)      5  perspective / orthographic\n"
      "  0  through the active camera      Z  next shading (Shift+Z: wireframe on / off)      G  grid      N  names\n"
      "Selection\n"
      "  click  select      Escape  select nothing      Tab / Shift+Tab  next / previous node\n"
      "  right click  menu      H  hide / show      Delete  remove      F2  rename\n"
      "  Ctrl+D  duplicate      Ctrl+C / X / V  copy / cut / paste      Ctrl+G  put in a new group\n"
      "  Ctrl+Z / Ctrl+Shift+Z  undo / redo      Shift+A  add a node\n"
      "Transform\n"
      "  T  all handles      W  move      E  rotate      R  scale      X  world / own axes\n"
      "  while dragging:  Ctrl  steps (0.25, 15 degrees, 0.1; with Shift 0.05, 5 degrees, 0.01)\n"
      "      Shift  slow      Escape or right click  cancel\n"
      "  Arrows  move 0.1 on the ground      Page Up / Down  move 0.1 up / down      Shift: 1, Ctrl: 0.01\n"
      "F1  this list");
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
  ViewCamera to = m_painter.camera;
  to.orthographic = false;
  to.fov = std::clamp(n->fov, 1.f, 170.f);
  to.yaw = std::atan2(back.x(), back.z()) * 180.f / pi;
  to.pitch = std::atan2(back.y(), std::hypot(back.x(), back.z())) * 180.f / pi;
  to.roll = 0.f;
  const QVector3D level = to.up(), up = column(world, 1);
  to.roll = std::atan2(
                QVector3D::dotProduct(up, QVector3D::crossProduct(back, level)),
                QVector3D::dotProduct(up, level))
            * 180.f / pi;
  to.target = eye - to.distance * back;
  m_autoOrtho = false;
  animateTo(to);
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
  const QVector3D viewDir = m_painter.towardsEye(m_origin);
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

void Viewport::dragGizmo(QPointF pos, bool snap, bool fine)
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
        s += m_frame[a] * snapTo(QVector3D::dotProduct(worldDelta, m_frame[a]), fine ? 0.05f : 0.25f);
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
      degrees = snapTo(degrees, fine ? 5.f : 15.f);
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
      f = fine ? std::max(0.01f, snapTo(f, 0.01f)) : std::max(0.1f, snapTo(f, 0.1f));
    node->scale[h - ScaleX] = m_startNode.scale[h - ScaleX] * f;
    m_painter.readout = QStringLiteral("scale  x %1").arg(f, 0, 'f', 2);
  }
  else if(h == ScaleUniform)
  {
    float f = std::max(
        0.01f,
        1.f + float((pos.x() - m_pressPos.x()) - (pos.y() - m_pressPos.y())) * 0.008f);
    if(snap)
      f = fine ? std::max(0.01f, snapTo(f, 0.01f)) : std::max(0.1f, snapTo(f, 0.1f));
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

namespace
{
/**
 * Which of the six keys that move the view a key event is: 0 forward,
 * 1 back, 2 left, 3 right, 4 down, 5 up; -1 for another key.
 *
 * By the place of the key, not its letter: the hand rests on the same six
 * keys on every layout (W A S D Q E on QWERTY are Z Q S D A E on AZERTY).
 * Events that carry no place (made by a program) go by the QWERTY letters.
 */
int flyKey(const QKeyEvent* ev)
{
#if defined(Q_OS_MACOS)
  // Virtual key codes are positions on macOS. The code of the A position is
  // 0, which is also what an event without a code has.
  switch(ev->nativeVirtualKey())
  {
    case 13: return 0;
    case 1: return 1;
    case 2: return 3;
    case 12: return 4;
    case 14: return 5;
    case 0:
      if(!ev->text().isEmpty() && (ev->key() == Qt::Key_A || ev->key() == Qt::Key_Q))
        return 2;
      break;
    default: return -1;
  }
#elif defined(Q_OS_WIN)
  switch(ev->nativeScanCode())
  {
    case 0x11: return 0;
    case 0x1f: return 1;
    case 0x1e: return 2;
    case 0x20: return 3;
    case 0x10: return 4;
    case 0x12: return 5;
    case 0: break;
    default: return -1;
  }
#else
  // X11 and Wayland: the kernel's key code plus 8.
  switch(ev->nativeScanCode())
  {
    case 25: return 0;
    case 39: return 1;
    case 38: return 2;
    case 40: return 3;
    case 24: return 4;
    case 26: return 5;
    case 0: break;
    default: return -1;
  }
#endif
  switch(ev->key())
  {
    case Qt::Key_W: return 0;
    case Qt::Key_S: return 1;
    case Qt::Key_A: return 2;
    case Qt::Key_D: return 3;
    case Qt::Key_Q: return 4;
    case Qt::Key_E: return 5;
    default: return -1;
  }
}
}

namespace
{
/**
 * The key, with the digits by their place: on AZERTY the row of digits gives
 * them with Shift only.
 */
int keyOrDigit(const QKeyEvent* ev)
{
  if(ev->modifiers() & (Qt::ShiftModifier | Qt::KeypadModifier))
    return ev->key();
#if defined(Q_OS_MACOS)
  switch(ev->nativeVirtualKey())
  {
    case 18: return Qt::Key_1;
    case 20: return Qt::Key_3;
    case 23: return Qt::Key_5;
    case 26: return Qt::Key_7;
    case 29: return Qt::Key_0;
    default: return ev->key();
  }
#else
#if defined(Q_OS_WIN)
  constexpr quint32 first = 0x02;
#else
  // X11 and Wayland: the kernel's key code plus 8.
  constexpr quint32 first = 10;
#endif
  const quint32 place = ev->nativeScanCode() - first;
  return place < 9 ? int(Qt::Key_1 + place) : place == 9 ? int(Qt::Key_0) : ev->key();
#endif
}
}

void Viewport::stopFly()
{
  if(m_flyTimer)
  {
    killTimer(m_flyTimer);
    m_flyTimer = 0;
  }
  for(bool& k : m_flyKeys)
    k = false;
}

void Viewport::zoomAbout(QPointF pos, float factor)
{
  auto& cam = m_painter.camera;
  m_painter.setViewRect(rect());
  // What is under the mouse, in the plane that faces the viewer through the
  // point the view orbits, stays under the mouse.
  QVector3D ro, rd, about = cam.target;
  m_painter.ray(pos, ro, rd);
  QVector3D hit;
  if(rayPlane(ro, rd, cam.target, cam.back(), hit) || rayPlane(ro, rd, cam.target, -cam.back(), hit))
    about = hit;
  constexpr float nearest = 0.02f;
  if(cam.distance * factor < nearest && factor < 1.f)
  {
    // Nothing left to zoom into: the view goes forward instead of stalling.
    cam.target -= cam.back() * (cam.distance * (1.f - factor));
  }
  else
  {
    const float d = std::clamp(cam.distance * factor, nearest, 50000.f);
    const float f = d / cam.distance;
    cam.target = about + (cam.target - about) * f;
    cam.distance = d;
  }
  update();
}

void Viewport::mousePressEvent(QMouseEvent* ev)
{
  setFocus();
  const auto mods = ev->modifiers();
  const bool alt = mods & Qt::AltModifier, shift = mods & Qt::ShiftModifier,
             ctrl = mods & Qt::ControlModifier;
  if(m_drag == Drag::Gizmo)
  {
    // The other button gives the drag up, as Escape does.
    if(ev->button() == Qt::RightButton)
      endGizmoDrag(true);
    return;
  }
  // Another button during a drag: the drag keeps where it started.
  if(m_drag != Drag::None)
    return;
  m_last = m_pressPos = m_dragPos = ev->position();
  // The hand takes over from a move in progress.
  if(m_animTimer)
  {
    killTimer(m_animTimer);
    m_animTimer = 0;
  }
  if(ev->button() == Qt::MiddleButton)
  {
    m_drag = (shift || alt) ? Drag::Pan : ctrl ? Drag::Dolly : Drag::Orbit;
    return;
  }
  if(ev->button() == Qt::RightButton)
  {
    m_drag = alt ? Drag::Dolly : Drag::RightUndecided;
    return;
  }
  if(ev->button() != Qt::LeftButton)
    return;
  if(alt)
  {
    m_drag = Drag::Orbit;
    return;
  }

  // The compass: an end looks along that axis, the label changes projection.
  if(const int spot = m_painter.pickCompass(ev->position()); spot == 6)
  {
    setOrthographic(!m_painter.camera.orthographic);
    return;
  }
  else if(spot >= 0)
  {
    lookAlong(spot);
    return;
  }

  const int handle = m_painter.pickGizmo(ev->position());
  if(handle != Handle::None && m_scene.find(m_painter.selected))
  {
    beginGizmoDrag(handle, ev->position());
    return;
  }
  m_drag = shift ? Drag::Pan : Drag::Undecided;
}

void Viewport::mouseMoveEvent(QMouseEvent* ev)
{
  const QPointF d = ev->position() - m_last;
  m_last = ev->position();
  auto& cam = m_painter.camera;
  const QPointF total = ev->position() - m_pressPos;
  const bool moved = std::hypot(total.x(), total.y()) > 4.;
  if(m_drag == Drag::Undecided && moved)
    m_drag = Drag::Orbit;
  if(m_drag == Drag::RightUndecided && moved)
  {
    // Looking around is from an eye: there is none without perspective.
    cam.orthographic = false;
    m_autoOrtho = false;
    if(m_flySpeed <= 0.f)
      m_flySpeed = std::max(cam.distance, 0.5f) * 0.4f;
    m_drag = Drag::Fly;
    m_flyClock.start();
    m_flyTimer = startTimer(16);
  }
  switch(m_drag)
  {
    case Drag::Orbit:
      // Turning a view that went flat to look along an axis brings the
      // perspective back.
      if(m_autoOrtho)
      {
        cam.orthographic = false;
        m_autoOrtho = false;
      }
      cam.yaw -= float(d.x()) * 0.4f;
      cam.pitch = std::clamp(cam.pitch + float(d.y()) * 0.4f, -89.f, 89.f);
      cam.roll = 0.f;
      update();
      break;
    case Drag::Pan:
    {
      // Along the view's own right and up: what is at the target follows the
      // mouse.
      const QMatrix4x4 inv = cam.view().inverted();
      const float k = cam.heightAtTarget() / std::max(1, height());
      cam.target += (-float(d.x()) * column(inv, 0) + float(d.y()) * column(inv, 1)) * k;
      update();
      break;
    }
    case Drag::Dolly:
      zoomAbout(QPointF{width() * 0.5, height() * 0.5}, std::pow(1.006f, float(d.y() - d.x())));
      break;
    case Drag::Fly:
    {
      // The eye stays where it is; what it looks at turns around it.
      const QVector3D eye = cam.eye();
      cam.yaw -= float(d.x()) * 0.25f;
      cam.pitch = std::clamp(cam.pitch + float(d.y()) * 0.25f, -89.f, 89.f);
      cam.roll = 0.f;
      cam.target = eye - cam.distance * cam.back();
      update();
      break;
    }
    case Drag::Gizmo:
    {
      const bool ctrl = ev->modifiers() & Qt::ControlModifier,
                 shift = ev->modifiers() & Qt::ShiftModifier;
      // Shift alone: the node moves a tenth of what the mouse does.
      m_dragPos += d * ((shift && !ctrl) ? 0.1 : 1.0);
      // A click with a hand that is not still moves nothing.
      if(!m_edited && std::hypot(total.x(), total.y()) <= 2.)
        break;
      dragGizmo(m_dragPos, ctrl, ctrl && shift);
      break;
    }
    case Drag::Undecided:
    case Drag::RightUndecided:
      break;
    case Drag::None:
    {
      const int handle = m_painter.pickGizmo(ev->position());
      if(handle != m_painter.hover)
      {
        m_painter.hover = handle;
        setCursor(handle != Handle::None ? Qt::PointingHandCursor : Qt::ArrowCursor);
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
    if(ev->button() == Qt::LeftButton)
      endGizmoDrag(false);
    return;
  }
  if(m_drag == Drag::Undecided)
  {
    // A click: select what is under it, or nothing.
    const int32_t hit = nodeAt(ev->position());
    m_painter.selected = hit;
    if(onSelected)
      onSelected(hit);
  }
  else if(m_drag == Drag::RightUndecided)
  {
    // A right click: the menu, for what is under it.
    m_drag = Drag::None;
    const int32_t hit = nodeAt(ev->position());
    // On nothing: the menu is not for a node selected before.
    if(hit != m_painter.selected)
    {
      m_painter.selected = hit;
      if(onSelected)
        onSelected(hit);
    }
    update();
    if(onContextMenu)
      onContextMenu(ev->globalPosition().toPoint());
    return;
  }
  else if(m_drag == Drag::Fly)
    stopFly();
  m_drag = Drag::None;
  update();
}

void Viewport::mouseDoubleClickEvent(QMouseEvent* ev)
{
  if(ev->button() != Qt::LeftButton || m_drag != Drag::None)
    return;
  if(m_painter.pickGizmo(ev->position()) != Handle::None
     || m_painter.pickCompass(ev->position()) >= 0)
    return;
  // The point under the mouse becomes what the view turns around.
  float t = -1.f;
  m_painter.setViewRect(rect());
  if(m_painter.castRay(m_scene, ev->position(), &t) < 0 || t <= 0.f)
    return;
  QVector3D ro, rd;
  m_painter.ray(ev->position(), ro, rd);
  ViewCamera to = m_painter.camera;
  to.target = ro + t * rd;
  to.distance = std::clamp(
      QVector3D::dotProduct(m_painter.camera.eye() - to.target, to.back()), 0.05f, 50000.f);
  animateTo(to);
}

void Viewport::wheelEvent(QWheelEvent* ev)
{
  auto& cam = m_painter.camera;
  ev->accept();
  if(m_drag == Drag::Fly)
  {
    m_flySpeed = std::clamp(
        m_flySpeed * std::pow(1.15f, float(ev->angleDelta().y()) / 120.f), 1e-3f, 1e5f);
    update();
    return;
  }
  // Two fingers on a pad scroll in both directions, in phases: they turn the
  // view (Shift: pan, Ctrl: zoom). A wheel zooms.
  if(ev->phase() != Qt::NoScrollPhase)
  {
    const QPointF d = !ev->pixelDelta().isNull() ? QPointF{ev->pixelDelta()}
                                                 : QPointF{ev->angleDelta()} / 4.;
    if(ev->modifiers() & Qt::ControlModifier)
      zoomAbout(ev->position(), std::pow(0.995f, float(d.y())));
    else if(ev->modifiers() & Qt::ShiftModifier)
    {
      const QMatrix4x4 inv = cam.view().inverted();
      const float k = cam.heightAtTarget() / std::max(1, height());
      cam.target += (-float(d.x()) * column(inv, 0) + float(d.y()) * column(inv, 1)) * k;
    }
    else
    {
      if(m_autoOrtho)
      {
        cam.orthographic = false;
        m_autoOrtho = false;
      }
      cam.yaw -= float(d.x()) * 0.3f;
      cam.pitch = std::clamp(cam.pitch + float(d.y()) * 0.3f, -89.f, 89.f);
      cam.roll = 0.f;
    }
    update();
    return;
  }
  zoomAbout(ev->position(), std::pow(0.999f, float(ev->angleDelta().y())));
}

bool Viewport::event(QEvent* ev)
{
#if QT_CONFIG(gestures)
  // Two fingers pinching on a pad.
  if(ev->type() == QEvent::NativeGesture)
  {
    auto* g = static_cast<QNativeGestureEvent*>(ev);
    if(g->gestureType() == Qt::ZoomNativeGesture)
    {
      zoomAbout(g->position(), 1.f / std::max(0.2f, 1.f + float(g->value())));
      return true;
    }
  }
#endif
  return QWidget::event(ev);
}

void Viewport::timerEvent(QTimerEvent* ev)
{
  auto& cam = m_painter.camera;
  if(ev->timerId() == m_animTimer && m_animTimer)
  {
    const float t = std::clamp(float(m_animClock.elapsed()) / 200.f, 0.f, 1.f);
    // Quick to leave, slow to arrive.
    const float e = 1.f - (1.f - t) * (1.f - t) * (1.f - t);
    auto mix = [e](float a, float b) { return a + (b - a) * e; };
    cam.yaw = mix(m_animFrom.yaw, m_animTo.yaw);
    cam.pitch = mix(m_animFrom.pitch, m_animTo.pitch);
    cam.roll = mix(m_animFrom.roll, m_animTo.roll);
    cam.distance = mix(m_animFrom.distance, m_animTo.distance);
    cam.fov = mix(m_animFrom.fov, m_animTo.fov);
    cam.target = m_animFrom.target + (m_animTo.target - m_animFrom.target) * e;
    if(t >= 1.f)
    {
      killTimer(m_animTimer);
      m_animTimer = 0;
    }
    update();
    return;
  }
  if(ev->timerId() == m_flyTimer && m_flyTimer)
  {
    const float dt = std::min(0.1f, float(m_flyClock.restart()) / 1000.f);
    const QMatrix4x4 inv = cam.view().inverted();
    const QVector3D forward = -cam.back(), right = column(inv, 0);
    // Without perspective going forward shows nothing: it zooms instead.
    if(cam.orthographic && (m_flyKeys[0] != m_flyKeys[1]))
      cam.distance = std::clamp(
          cam.distance * std::pow(m_flyKeys[0] ? 0.3f : 1.f / 0.3f, dt), 0.02f, 50000.f);
    QVector3D move = float(m_flyKeys[0] - m_flyKeys[1]) * forward
                     + float(m_flyKeys[3] - m_flyKeys[2]) * right
                     + float(m_flyKeys[5] - m_flyKeys[4]) * QVector3D{0.f, 1.f, 0.f};
    if(!move.isNull())
    {
      const bool fast = QGuiApplication::keyboardModifiers() & Qt::ShiftModifier;
      cam.target += move.normalized() * (m_flySpeed * (fast ? 3.f : 1.f) * dt);
      update();
    }
    else if(m_drag != Drag::Fly)
    {
      // The keys alone were moving the view, and the last one is up.
      stopFly();
      update();
    }
    return;
  }
  QWidget::timerEvent(ev);
}

void Viewport::focusOutEvent(QFocusEvent* ev)
{
  // A key released elsewhere would never be seen coming up.
  stopFly();
  if(m_drag == Drag::Fly)
    m_drag = Drag::None;
  QWidget::focusOutEvent(ev);
}

void Viewport::keyReleaseEvent(QKeyEvent* ev)
{
  if(!ev->isAutoRepeat())
    if(const int k = flyKey(ev); k >= 0)
      m_flyKeys[k] = false;
  QWidget::keyReleaseEvent(ev);
}

void Viewport::keyPressEvent(QKeyEvent* ev)
{
  // The six keys under the left hand move the view: while the right button
  // looks around, and whenever nothing is selected (with a selection they
  // are the tools: move, rotate, scale).
  const auto mods = ev->modifiers() & ~(Qt::KeypadModifier | Qt::ShiftModifier);
  const bool flying = m_drag == Drag::Fly;
  if(flying || (m_drag == Drag::None && m_painter.selected < 0 && mods == Qt::NoModifier))
    if(const int k = flyKey(ev); k >= 0)
    {
      m_flyKeys[k] = true;
      if(!m_flyTimer)
      {
        if(m_flySpeed <= 0.f)
          m_flySpeed = std::max(m_painter.camera.distance, 0.5f) * 0.4f;
        if(m_animTimer)
        {
          killTimer(m_animTimer);
          m_animTimer = 0;
        }
        m_flyClock.start();
        m_flyTimer = startTimer(16);
      }
      ev->accept();
      return;
    }
  if(flying)
  {
    ev->accept();
    return;
  }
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
  auto shade = [&](ShadingMode m) {
    setShading(m);
    if(onShadingChanged)
      onShadingChanged(m_shading);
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

  // Keys that need no modifier beyond Shift / Ctrl as a variant.
  switch(keyOrDigit(ev))
  {
    case Qt::Key_Escape:
      if(m_drag == Drag::Gizmo)
        endGizmoDrag(true);
      else if(m_help && !m_help->isHidden())
        m_help->hide();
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
      showHelp(!m_help || m_help->isHidden());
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
    case Qt::Key_1: lookAlong(ctrl ? 5 : 4); return true;
    case Qt::Key_3: lookAlong(ctrl ? 1 : 0); return true;
    case Qt::Key_7: lookAlong(ctrl ? 3 : 2); return true;
    case Qt::Key_5:
      setOrthographic(!cam.orthographic);
      return true;
    case Qt::Key_0:
      for(const auto& n : m_scene.nodes)
        if(n.kind == NodeKind::Camera && n.activeCamera)
          viewThrough(n.id);
      return true;
    case Qt::Key_Plus:
    case Qt::Key_Equal:
      zoomAbout(QPointF{width() * 0.5, height() * 0.5}, 0.85f);
      return true;
    case Qt::Key_Minus:
      zoomAbout(QPointF{width() * 0.5, height() * 0.5}, 1.f / 0.85f);
      return true;
    case Qt::Key_Home:
      frameAll();
      return true;
    case Qt::Key_Period:
      frame();
      return true;
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
      if(onDeleteRequested)
        onDeleteRequested();
      return true;
    case Qt::Key_Z:
      if(mods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return false;
      if(shift)
        // Wireframe, and back to what it was.
        shade(m_shading == ShadingMode::Wireframe ? m_previousShading : ShadingMode::Wireframe);
      else
        shade(m_shading == ShadingMode::Material ? ShadingMode::Solid
              : m_shading == ShadingMode::Solid  ? ShadingMode::Wireframe
                                                 : ShadingMode::Material);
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
    case Qt::Key_A: frameAll(); break;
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
    onFilesDropped(files, placementPoint(ev->position()));
  ev->acceptProposedAction();
}
}
