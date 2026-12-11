#pragma once
#include <Threedim/SceneEditor/SceneData.hpp>

#include <QLineF>
#include <QWidget>

#include <functional>
#include <vector>

class QPainter;
namespace Gfx::SceneEditor
{
//! The camera of the editing view (not a camera of the scene): it orbits a
//! target point.
struct ViewCamera
{
  //! Degrees: yaw about the vertical, pitch above the horizon.
  float yaw{35.f}, pitch{25.f};
  float distance{14.f};
  QVector3D target{0.f, 0.5f, 0.f};
  //! Vertical field of view, degrees.
  float fov{45.f};

  QVector3D eye() const noexcept;
  QMatrix4x4 view() const noexcept;
  QMatrix4x4 projection(float aspect) const noexcept;
  //! The Euler rotation a scene node needs to look the way this camera does.
  QVector3D eulerRotation() const noexcept;
};

enum class GizmoMode
{
  Move,
  Rotate,
  Scale
};

/**
 * Draws a SceneData as a wireframe with a QPainter: ground grid, world axes,
 * one figure per node (the edges of its shape, a glyph for a light, a frustum
 * for a camera), the selection, and the gizmo of the selected node. It also
 * answers what is under a point, from what it last painted. No widget in
 * here: the editor's view and the preview in the score both paint through it.
 */
class ViewportPainter
{
public:
  ViewCamera camera;
  GizmoMode mode{GizmoMode::Move};
  int32_t selected{-1};
  //! Axis of the gizmo under the mouse (0, 1, 2; 3: the uniform scale box), or -1.
  int hoverAxis{-1};
  bool showGrid{true};
  bool showNames{true};
  bool showGizmo{true};

  void paint(QPainter& p, const QRectF& rect, const SceneData& scene);

  //! Node drawn nearest to this point of the last painting, or -1.
  int32_t pickNode(QPointF pos) const;
  //! Gizmo axis at this point of the last painting, or -1.
  int pickGizmo(QPointF pos) const;

  //! Screen position of a world point; false behind the eye.
  bool project(QVector3D world, QPointF& out) const;
  //! The ray of the eye through a point of the view.
  void ray(QPointF pos, QVector3D& origin, QVector3D& direction) const;

  // The gizmo as last painted, for the drags.
  QVector3D gizmoOrigin;
  QVector3D gizmoAxis[3];
  float gizmoLength{1.f};

  //! Places the camera so that the whole scene (or one node) is in view.
  void frame(const SceneData& scene, int32_t node = -1);

private:
  void line(QPainter& p, QVector3D a, QVector3D b, int32_t node = -1, int axis = -1);
  void polyline(
      QPainter& p, const std::vector<QVector3D>& pts, bool closed, int32_t node = -1,
      int axis = -1);
  void circle(
      QPainter& p, const QMatrix4x4& m, QVector3D centre, QVector3D u, QVector3D v,
      float radius, int32_t node, int segments = 40, int axis = -1);
  void drawNode(QPainter& p, const SceneData& scene, const SceneNode& n);
  void drawGizmo(QPainter& p, const SceneData& scene);

  struct PickSegment
  {
    QLineF line;
    int32_t node;
    int axis;
  };
  std::vector<PickSegment> m_segments;
  QMatrix4x4 m_view, m_proj;
  QRectF m_rect;
};

/**
 * The editing view of the Scene Editor: the wireframe, with the mouse.
 *  - click: select; drag a handle of the gizmo: move, rotate or scale;
 *  - middle button, or Alt + left: orbit; right button, or Shift + middle:
 *    pan; wheel: zoom;
 *  - W, E, R: move, rotate, scale; F: frame; Delete; Ctrl+D: duplicate.
 * It owns a copy of the scene and reports what the user did through the
 * callbacks; whoever owns it applies the edits (as undoable commands) and
 * gives the scene back with setScene().
 */
class Viewport final : public QWidget
{
public:
  explicit Viewport(QWidget* parent = nullptr);

  void setScene(const SceneData& scene);
  const SceneData& scene() const noexcept { return m_scene; }
  void setSelected(int32_t id);
  int32_t selected() const noexcept { return m_painter.selected; }
  void setMode(GizmoMode m);
  GizmoMode mode() const noexcept { return m_painter.mode; }
  void frame();
  const ViewCamera& camera() const noexcept { return m_painter.camera; }

  std::function<void(int32_t)> onSelected;
  //! During a drag: the scene as it would be. Followed by onEditFinished.
  std::function<void(const SceneData&)> onEdited;
  std::function<void()> onEditFinished;
  std::function<void()> onDeleteRequested;
  std::function<void()> onDuplicateRequested;
  std::function<void(GizmoMode)> onModeChanged;

  QSize sizeHint() const override { return {720, 520}; }

protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void mouseReleaseEvent(QMouseEvent*) override;
  void wheelEvent(QWheelEvent*) override;
  void keyPressEvent(QKeyEvent*) override;

private:
  enum class Drag
  {
    None,
    Orbit,
    Pan,
    Gizmo
  };
  float axisParameter(QPointF pos, int axis) const;
  void dragGizmo(QPointF pos);

  SceneData m_scene;
  ViewportPainter m_painter;
  Drag m_drag{Drag::None};
  QPointF m_last, m_pressPos;
  // A gizmo drag: the node as it was, and where the drag started.
  SceneNode m_startNode;
  int m_dragAxis{-1};
  float m_startParam{};
  float m_startAngle{};
  QVector3D m_dragAxisDir;
  float m_dragLength{1.f};
  bool m_edited{false};
};
}
