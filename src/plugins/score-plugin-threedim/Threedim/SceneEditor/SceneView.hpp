#pragma once
#include <Threedim/SceneEditor/Viewport.hpp>

#include <Gfx/Graph/RenderState.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <QImage>

#include <memory>

namespace Gfx::SceneEditor
{
/**
 * The shaded picture of the editing view: the scene drawn by the Geometry
 * viewer's renderer (the one of the "Geometry viewer" process: materials and
 * their textures, wireframe, point clouds and splats, the ground plane), in
 * a render graph of its own, off screen, read back into an image.
 *
 * It renders when asked and returns the picture of the camera it was given,
 * so that what is painted over it (gizmo, icons) is never a frame behind.
 * GUI thread only.
 */
class SceneView
{
public:
  explicit SceneView(score::gfx::GraphicsApi api);
  ~SceneView();
  SceneView(const SceneView&) = delete;
  SceneView& operator=(const SceneView&) = delete;

  //! The scene to draw from now on.
  void setScene(std::shared_ptr<const ossia::scene_state> scene);
  //! A null image when there is no GPU to draw with.
  QImage render(const ViewRequest& request);

private:
  struct Impl;
  std::unique_ptr<Impl> m;
};
}
