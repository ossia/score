#pragma once

#include <ossia/dataflow/geometry_port.hpp>

#include <QMatrix4x4>
#include <QQuaternion>
#include <QVector3D>

namespace score::gfx
{
/// The directional light that the shadow cascades of a scene belong to.
struct SceneShadowLight
{
  const ossia::light_component* light{};
  /// World direction the light points to, normalized.
  QVector3D direction;
};

namespace detail
{
struct SceneShadowLightSearch
{
  // The node being visited and those above it: the matrices are only composed
  // for a light that is taken.
  struct Path
  {
    const ossia::scene_node& node;
    const Path* parent{};

    QMatrix4x4 world() const
    {
      QMatrix4x4 m = parent ? parent->world() : QMatrix4x4{};
      for(const auto& p : *node.children)
      {
        if(auto* xf = ossia::get_if<ossia::scene_transform>(&p))
        {
          m.translate(xf->translation[0], xf->translation[1], xf->translation[2]);
          m.rotate(QQuaternion(
              xf->rotation[3], xf->rotation[0], xf->rotation[1], xf->rotation[2]));
          m.scale(xf->scale[0], xf->scale[1], xf->scale[2]);
          break;
        }
      }
      return m;
    }
  };

  static constexpr int none = 4;
  int rank{none};
  SceneShadowLight found;

  // True once no better light can follow.
  bool visit(const ossia::scene_node& n, const Path* parent)
  {
    if(!n.children)
      return false;
    const Path path{n, parent};
    for(const auto& p : *n.children)
    {
      if(auto* lc = ossia::get_if<ossia::light_component_ptr>(&p))
      {
        if(!*lc || (*lc)->type != ossia::light_type::directional)
          continue;
        const int r
            = ((*lc)->shadow.enabled ? 0 : 2) + ((*lc)->intensity > 0.f ? 0 : 1);
        if(r >= rank)
          continue;
        // A directional light points along its local -Z.
        const QVector3D dir = path.world().mapVector(QVector3D(0, 0, -1));
        if(!(dir.lengthSquared() > 1e-5f))
          continue;
        rank = r;
        found = {lc->get(), dir.normalized()};
        if(rank == 0)
          return true;
      }
      else if(auto* sub = ossia::get_if<ossia::scene_node_ptr>(&p))
      {
        if(*sub && visit(**sub, &path))
          return true;
      }
    }
    return false;
  }
};
}

/// The first directional light with Cast shadow on, else the first directional
/// light at all: Cast shadow is off by default on the Light node, and scenes
/// that never touched it still get their light. Among either kind, one of
/// intensity 0 comes last: exporters write the lights they could not convert
/// that way, and they would take the shadows of the sun. It still counts when
/// alone, for a light that is faded in.
///
/// Shadow Cascade Setup fits the cascades to this light, and the Scene
/// Preprocessor names it to the shaders when it has no slot of its own.
inline SceneShadowLight sceneShadowLight(const ossia::scene_state& scene)
{
  detail::SceneShadowLightSearch s;
  if(scene.roots)
    for(const auto& r : *scene.roots)
      if(r && s.visit(*r, nullptr))
        break;
  return s.found;
}
}
