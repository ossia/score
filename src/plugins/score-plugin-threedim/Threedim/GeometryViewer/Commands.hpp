#pragma once
#include <score/command/Command.hpp>
#include <score/model/path/Path.hpp>

#include <ossia/network/value/value.hpp>

#include <Gfx/CommandFactory.hpp>

#include <Threedim/GeometryViewer/Process.hpp>

#include <array>

namespace Gfx
{
/**
 * Where the camera of a Geometry viewer is: its yaw, pitch, zoom and centre,
 * set together. A drag of the orbit handle is one of these, updated as the
 * mouse moves: the viewer only ever receives the view the drag is at.
 */
class SetGeometryViewerOrbit final : public score::Command
{
  SCORE_COMMAND_DECL(
      CommandFactoryName(), SetGeometryViewerOrbit, "Orbit a geometry viewer")

public:
  struct View
  {
    float yaw{}, pitch{}, zoom{1.f};
    ossia::vec3f centre{};
  };

  //! The view the camera controls of the viewer hold
  static View current(const GeometryViewer::Model& viewer);

  SetGeometryViewerOrbit(const GeometryViewer::Model& viewer, View view);
  ~SetGeometryViewerOrbit() override;

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;
  void update(const GeometryViewer::Model& viewer, View view);

private:
  void serializeImpl(DataStreamInput& stream) const override;
  void deserializeImpl(DataStreamOutput& stream) override;

  //! Yaw, pitch, zoom, centre
  using Values = std::array<ossia::value, 4>;
  void apply(const score::DocumentContext& ctx, const Values& values) const;

  Path<GeometryViewer::Model> m_path;
  Values m_old, m_new;
};
}
