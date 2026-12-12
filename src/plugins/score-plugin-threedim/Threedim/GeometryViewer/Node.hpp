#pragma once
#include <Threedim/ModelDisplay/ModelDisplayNode.hpp>

#include <Threedim/GeometryViewer/SceneMonitor.hpp>

#include <memory>
#include <optional>

namespace Gfx::GeometryViewer
{
/**
 * Model Display driven by an orbiting camera and viewing modes. Its ports
 * are those of the Geometry viewer process: texture, geometry, mode, yaw,
 * pitch, zoom, centre, field of view, auto-rotate, auto-fit, background,
 * plane, axes, gizmos.
 *
 * A scene arriving on its geometry inlet is drawn in full, see SceneDrawer.
 */
struct GeometryViewerNode final : score::gfx::ModelDisplayNode
{
  void process(score::gfx::Message&& msg) override;
  void processControl(int32_t port, const ossia::value& v) override;
  void process(int32_t port, const ossia::transform3d& v) override;
  bool fitBounds(const ossia::aabb& box) override;
  std::unique_ptr<score::gfx::ModelSceneDrawer> createSceneDrawer() const override;

  //! Render thread, for the scene drawer
  int sceneMode() const noexcept { return m_mode; }
  bool sceneGizmos() const noexcept { return m_gizmos; }
  //! Side, in pixels, of a point that has no width of its own
  float scenePointSize() const noexcept { return m_pointSize; }

  /**
   * A camera placed by whoever hosts the viewer (the Scene Editor's view)
   * instead of by the orbit controls: once set, yaw, pitch, zoom, centre,
   * field of view, auto-rotate and auto-fit no longer move it.
   */
  struct HostView
  {
    ossia::vec3f eye{0.f, 0.f, 5.f}, target{}, up{0.f, 1.f, 0.f};
    //! Vertical, degrees
    float fov{60.f};
    float near_plane{0.01f}, far_plane{1000.f};
    //! Above 0: no perspective, and this many units from the bottom of the
    //! image to its top
    float ortho_height{};
    //! Side of a cell of the plane, and a point of the plane
    float cell{1.f};
    ossia::vec3f plane_origin{};
    float point_size{2.f};
  };
  void setHostView(const HostView& v);

  //! Shared with the views of the process; null when nothing shows it
  std::shared_ptr<SceneMonitor> monitor;

private:
  //! Frames m_box where the model matrix puts it. Returns whether that moved
  //! the camera.
  bool fit();
  //! Places the camera and picks the shading and guides the controls ask for.
  void updateCamera();

  int m_mode{};
  float m_yaw{35.f}, m_pitch{25.f}, m_zoom{1.f}, m_fov{60.f};
  ossia::vec3f m_center{};
  bool m_spin{};
  float m_spinAngle{};
  bool m_autofit{true};
  int m_background{5};
  bool m_plane{true}, m_axes{true};
  bool m_gizmos{true};
  float m_pointSize{2.f};
  std::optional<HostView> m_host;

  //! The geometry last measured, in its own space, then in world space
  std::optional<ossia::aabb> m_box;
  bool m_fitted{};
  ossia::vec3f m_fitCenter{};
  float m_fitRadius{1.f};
};
}
