#pragma once
#include <Threedim/SceneEditor/SceneData.hpp>

#include <QElapsedTimer>
#include <QImage>
#include <QLineF>
#include <QStringList>
#include <QWidget>

#include <functional>
#include <memory>
#include <vector>

class QPainter;
class QPlainTextEdit;
namespace Gfx::SceneEditor
{
struct LoadedAsset;
//! The camera of the editing view (not a camera of the scene): it orbits a
//! target point.
struct ViewCamera
{
  //! Degrees: yaw about the vertical, pitch above the horizon.
  float yaw{35.f}, pitch{25.f};
  //! Degrees, about the line of sight: that of a camera looked through. The
  //! view is level again once it is turned.
  float roll{0.f};
  float distance{14.f};
  QVector3D target{0.f, 0.5f, 0.f};
  //! Vertical field of view, degrees.
  float fov{60.f};
  //! Without perspective: what is at the target keeps the size it has there.
  bool orthographic{false};

  QVector3D eye() const noexcept;
  QMatrix4x4 view() const noexcept;
  QMatrix4x4 projection(float aspect) const noexcept;
  //! The Euler rotation a scene node needs to look the way this camera does.
  QVector3D eulerRotation() const noexcept;
  //! Height, in world units, of what the view shows at the target.
  float heightAtTarget() const noexcept;
  //! From the scene towards the eye.
  QVector3D back() const noexcept;
  //! What is upwards in the picture.
  QVector3D up() const noexcept;
  //! The planes between which things are drawn, along the line of sight.
  float nearPlane() const noexcept;
  float farPlane() const noexcept;
  //! "Top", "Front"... when the view is along an axis, else nothing.
  QString axisName() const;
  bool operator==(const ViewCamera&) const noexcept = default;
};

//! How the shaded view draws the shapes.
enum class ShadingMode : int
{
  //! The edges of the triangles; points as dots.
  Wireframe,
  //! One grey for everything, lit from the camera: the shapes alone.
  Solid,
  //! Materials: base colours and their textures, lit from the camera.
  Material
};

//! What the view asks of whatever draws the shaded picture.
struct ViewRequest
{
  ViewCamera camera;
  //! Size of the picture, in device pixels.
  QSize pixels;
  ShadingMode mode{ShadingMode::Material};
  bool grid{true};
  //! Side of a square of the ground grid.
  float cell{1.f};
  //! Side, in device pixels, of a point that has no size of its own.
  float pointSize{2.5f};
};

enum class GizmoMode
{
  //! Move, rotate and scale handles together.
  Universal,
  Move,
  Rotate,
  Scale
};

//! The parts of a gizmo that can be grabbed.
namespace Handle
{
enum : int
{
  None = -1,
  //! Along one axis.
  MoveX,
  MoveY,
  MoveZ,
  //! In the plane whose normal is that axis.
  PlaneX,
  PlaneY,
  PlaneZ,
  //! In the plane of the screen.
  MoveFree,
  RotX,
  RotY,
  RotZ,
  //! About the line of sight.
  RotScreen,
  ScaleX,
  ScaleY,
  ScaleZ,
  ScaleUniform
};
}

/**
 * Draws a SceneData as a wireframe with a QPainter: ground grid, world axes,
 * one figure per node (the edges of its shape, a glyph for a light, a frustum
 * for a camera, a thinned wireframe for an asset), the selection, and the
 * gizmo of the selected node. It also answers what is under a point, from
 * what it last painted. No widget in here: the editor's view and the preview
 * in the score both paint through it.
 */
class ViewportPainter
{
public:
  ViewCamera camera;
  GizmoMode mode{GizmoMode::Universal};
  //! Move and rotate along the node's own axes rather than the world's.
  bool localAxes{false};
  int32_t selected{-1};
  //! Handle under the mouse, and handle being dragged (drawn alone).
  int hover{Handle::None};
  int active{Handle::None};
  //! What a drag has done so far, written in a corner of the view.
  QString readout;
  bool showGrid{true};
  bool showNames{false};
  bool showGizmo{true};
  //! The shapes, the grid and the background are drawn by something else
  //! (the GPU view): only what lies over them is painted here: icons of
  //! lights, cameras and groups, the selection's helpers, the gizmo.
  bool overlayOnly{false};
  //! Scale of the icons and handles (the screen's pixel ratio is the
  //! painter's business; this is for a preview smaller than the view).
  float iconScale{1.f};

  void paint(QPainter& p, const QRectF& rect, const SceneData& scene);

  //! The corner compass: the axes as the camera sees them. Clicking an end
  //! looks along that axis.
  bool showCompass{false};
  //! What pickCompass() answers: 0..5 for +X -X +Y -Y +Z -Z, 6 for the
  //! perspective / orthographic label, -1 for nothing.
  int pickCompass(QPointF pos) const;

  //! Node drawn nearest to this point of the last painting, or -1.
  int32_t pickNode(QPointF pos) const;
  //! Node whose shape the ray through this point meets first (triangles,
  //! or the points of a cloud), or -1; `distance` is how far along the ray.
  int32_t castRay(const SceneData& scene, QPointF pos, float* distance = nullptr) const;
  //! World units per pixel at a point of the scene.
  float unitsPerPixel(QVector3D world) const;
  //! Unit vector from a point of the scene towards the viewer.
  QVector3D towardsEye(QVector3D world) const;
  //! Handle of the gizmo at this point of the last painting, or Handle::None.
  int pickGizmo(QPointF pos) const;

  //! Screen position of a world point; false behind the eye.
  bool project(QVector3D world, QPointF& out) const;
  //! The ray of the eye through a point of the view.
  void ray(QPointF pos, QVector3D& origin, QVector3D& direction) const;
  //! Sets the view's matrices for a rectangle without painting.
  void setViewRect(const QRectF& rect);

  // The gizmo: where it is and how big, computed by updateGizmo() (which
  // paint() calls). Moving and turning use gizmoAxis: the world's axes, or
  // the node's with localAxes. Scaling always uses the node's own.
  QVector3D gizmoOrigin;
  QVector3D gizmoAxis[3];
  QVector3D scaleAxis[3];
  //! Length of the arrows, in world units: a fixed part of the view.
  float gizmoLength{1.f};
  bool updateGizmo(const SceneData& scene);

  //! Whether the current mode shows this handle.
  bool hasHandle(int handle) const noexcept;
  //! Radius of the rotation rings, and place of the scale boxes on their axes.
  float ringRadius() const noexcept;
  float scaleHandleDistance() const noexcept;
  //! A world point on a handle, where grabbing it makes sense.
  QVector3D handlePoint(int handle) const;
  //! The point of a rotation ring that is drawn nearest to a screen point.
  QVector3D nearestRingPoint(int handle, QPointF pos) const;
  //! The axis a rotation handle turns about.
  QVector3D rotationAxis(int handle) const;

  //! Places the camera so that the whole scene (or one node) is in view.
  void frame(const SceneData& scene, int32_t node = -1);
  //! What is written next to an asset node that has no shape in the view:
  //! why. Nothing for the others.
  QString assetNote(const SceneNode& node) const;

  //! The file of an Asset node, from the path the node stores: whoever has
  //! the document resolves the paths relative to it. Unset: the path as it is.
  std::function<QString(const QString&)> locate;
  //! What is loaded of the file of an Asset node; null while it loads.
  std::shared_ptr<const LoadedAsset> asset(const SceneNode& node) const;

private:
  void line(
      QPainter& p, QVector3D a, QVector3D b, int32_t node = -1, int handle = -1,
      float bonus = 0.f);
  void polyline(
      QPainter& p, const std::vector<QVector3D>& pts, bool closed, int32_t node = -1);
  void circle(
      QPainter& p, const QMatrix4x4& m, QVector3D centre, QVector3D u, QVector3D v,
      float radius, int32_t node, int segments = 40);
  void ring(QPainter& p, int handle, QVector3D axis, float radius);
  void drawNode(
      QPainter& p, const SceneNode& n, const QMatrix4x4& world, bool visible);
  void drawIcon(QPainter& p, const SceneNode& n, const QMatrix4x4& world, QColor col);
  void box(QPainter& p, const QMatrix4x4& world, QVector3D lo, QVector3D hi, int32_t node);
  void drawGizmo(QPainter& p);
  void drawCompass(QPainter& p);
  QColor handleColor(int handle) const;

  struct CompassSpot
  {
    QPointF centre;
    double radius;
    int what;
  };
  std::vector<CompassSpot> m_compass;

  struct PickSegment
  {
    QLineF line;
    int32_t node;
    int handle;
    //! Subtracted from the distance: small handles win over long lines.
    float bonus;
  };
  std::vector<PickSegment> m_segments;
  //! Of the scene being painted.
  SceneIndex m_index;
  QMatrix4x4 m_view, m_proj;
  QRectF m_rect;
  //! View-space depth past which a line is cut (behind the eye); none in an
  //! orthographic view.
  float m_clip{-0.05f};
};

/**
 * The editing view of the Scene Editor: the wireframe, with the mouse.
 *  - click: select; drag a handle of the gizmo: move, rotate or scale
 *    (Ctrl: in steps; Escape: give up);
 *  - left drag on nothing, middle button, or Alt + left: orbit; right
 *    button, or Shift + middle: pan; wheel: zoom;
 *  - keys: see shortcutHelp() (F1 shows it in the view);
 *  - files dropped on it become asset nodes.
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
  void setLocalAxes(bool local);
  bool localAxes() const noexcept { return m_painter.localAxes; }
  void setViewFov(float degrees);
  void setShading(ShadingMode m);
  ShadingMode shading() const noexcept { return m_shading; }
  void setOrthographic(bool ortho);
  //! Frames the selection, or everything when nothing is selected.
  void frame();
  void frameAll();
  //! Moves the view there over a fifth of a second (at once with no time).
  void animateTo(const ViewCamera& to);
  //! Looks along an axis: 0..5 for +X -X +Y -Y +Z -Z (from that side).
  void lookAlong(int axis);
  const ViewCamera& camera() const noexcept { return m_painter.camera; }
  ViewportPainter& painter() noexcept { return m_painter; }
  //! The key handling of the view, for a neighbour (the node list) that wants
  //! the same keys; false when the key is not one of the view's.
  bool handleKey(QKeyEvent* ev);
  //! Places the editing view where a camera node is, looking its way.
  void viewThrough(int32_t cameraNode);
  //! The line at the bottom: what the mouse does here, and the tool.
  struct BottomLine
  {
    QString hint, tool;
    QRectF hintRect, toolRect;
  };
  BottomLine bottomLine(const QFont& font) const;
  //! The keys, as shown by F1.
  static QString shortcutHelp();
  //! Where the ray through a point of the view meets the ground (y = 0), or
  //! the point the view orbits when it does not.
  QVector3D groundPoint(QPointF pos) const;
  //! Where something dropped at a point of the view lands: on the shape
  //! under it, else on the ground.
  QVector3D placementPoint(QPointF pos) const;
  //! What a click at this point selects, or -1.
  int32_t nodeAt(QPointF pos) const;

  //! Draws the shaded picture of a view; without it, or when it returns
  //! nothing, the view draws lines itself.
  std::function<QImage(const ViewRequest&)> onRender;
  //! Right click (not a right drag): where, on the screen.
  std::function<void(QPoint)> onContextMenu;
  std::function<void(ShadingMode)> onShadingChanged;

  std::function<void(int32_t)> onSelected;
  //! During a drag: the scene as it would be. Followed by onEditFinished,
  //! or by onEditCancelled when the drag is given up.
  std::function<void(const SceneData&)> onEdited;
  std::function<void()> onEditFinished;
  std::function<void()> onEditCancelled;
  std::function<void()> onDeleteRequested;
  std::function<void()> onDuplicateRequested;
  std::function<void(GizmoMode)> onModeChanged;
  std::function<void(bool)> onLocalAxesChanged;
  //! Files dropped on the view, and where on the ground.
  std::function<void(const QStringList&, QVector3D)> onFilesDropped;

  QSize sizeHint() const override { return {720, 520}; }

protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void mouseReleaseEvent(QMouseEvent*) override;
  void mouseDoubleClickEvent(QMouseEvent*) override;
  void wheelEvent(QWheelEvent*) override;
  void keyPressEvent(QKeyEvent*) override;
  void keyReleaseEvent(QKeyEvent*) override;
  void timerEvent(QTimerEvent*) override;
  void focusOutEvent(QFocusEvent*) override;
  void resizeEvent(QResizeEvent*) override;
  bool event(QEvent*) override;
  //! Tab goes through the nodes here, not to the next widget.
  bool focusNextPrevChild(bool) override { return false; }
  void dragEnterEvent(QDragEnterEvent*) override;
  void dragMoveEvent(QDragMoveEvent*) override;
  void dropEvent(QDropEvent*) override;

private:
  enum class Drag
  {
    None,
    //! Left button down on something that is not a handle: a click selects,
    //! a drag orbits.
    Undecided,
    Orbit,
    Pan,
    //! Towards and away from what is looked at.
    Dolly,
    //! Right button down: a click opens the menu, a drag looks around.
    RightUndecided,
    //! Looking around from where the eye is; W A S D Q E move it.
    Fly,
    Gizmo
  };
  void zoomAbout(QPointF pos, float factor);
  void stopFly();
  void showHelp(bool show);
  void placeHelp();
  QString statusText() const;
  QString infoText() const;
  //! An edit made in one go (a key): one undo step.
  template <typename F>
  void editSelected(F&& f);
  void beginGizmoDrag(int handle, QPointF pos);
  void dragGizmo(QPointF pos, bool snap, bool fine = false);
  void endGizmoDrag(bool cancel);

  SceneData m_scene;
  ViewportPainter m_painter;
  ShadingMode m_shading{ShadingMode::Material};
  ShadingMode m_previousShading{ShadingMode::Wireframe};
  Drag m_drag{Drag::None};
  QPointF m_last, m_pressPos;
  //! Where the mouse is for the gizmo: behind the real one while Shift
  //! slows the drag down.
  QPointF m_dragPos;
  //! The view went orthographic by looking along an axis: orbiting brings
  //! the perspective back.
  bool m_autoOrtho{false};

  // A move of the view over time.
  ViewCamera m_animFrom, m_animTo;
  QElapsedTimer m_animClock;
  int m_animTimer{0};

  // Flying.
  int m_flyTimer{0};
  QElapsedTimer m_flyClock;
  //! Units per second; 0 until the first flight sets it from the view.
  float m_flySpeed{0.f};
  //! W S A D Q E held.
  bool m_flyKeys[6]{};

  // A gizmo drag. Everything it measures against is taken once, when the
  // button goes down: the gizmo follows the node, and measuring the mouse
  // against a gizmo that moves under it makes the node jump.
  SceneNode m_startNode;
  int m_handle{Handle::None};
  QVector3D m_origin, m_axis, m_planeNormal, m_startHit;
  QVector3D m_frame[3];
  QMatrix4x4 m_parentInverse;
  QQuaternion m_parentRotation;
  float m_startParam{};
  float m_length{1.f};
  //! Rotation by the mouse's travel along the ring's tangent, for a ring
  //! seen from its edge: direction on the screen, and pixels per radian.
  bool m_tangentRotation{false};
  QPointF m_tangent;
  float m_pixelsPerRadian{100.f};
  bool m_edited{false};
  //! The list of the keys, over the view, once it was asked for.
  QPlainTextEdit* m_help{};
};
}
