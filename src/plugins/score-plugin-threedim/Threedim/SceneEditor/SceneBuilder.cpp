#include "SceneBuilder.hpp"

#include <Threedim/SceneEditor/AssetCache.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>

namespace Gfx::SceneEditor
{
namespace
{
struct ShapeWriter
{
  std::vector<float> p, n, t;
  std::vector<uint32_t> idx;

  uint32_t vertex(QVector3D pos, QVector3D nrm, float u, float v)
  {
    p.insert(p.end(), {pos.x(), pos.y(), pos.z()});
    n.insert(n.end(), {nrm.x(), nrm.y(), nrm.z()});
    t.insert(t.end(), {u, v});
    return uint32_t(p.size() / 3 - 1);
  }
  void tri(uint32_t a, uint32_t b, uint32_t c) { idx.insert(idx.end(), {a, b, c}); }
  //! A quad a, b, c, d given counter-clockwise seen from the normal's side.
  void quad(QVector3D a, QVector3D b, QVector3D c, QVector3D d, QVector3D nrm)
  {
    const uint32_t i0 = vertex(a, nrm, 0, 0), i1 = vertex(b, nrm, 1, 0),
                   i2 = vertex(c, nrm, 1, 1), i3 = vertex(d, nrm, 0, 1);
    tri(i0, i1, i2);
    tri(i0, i2, i3);
  }
  //! A grid of (nu + 1) x (nv + 1) vertices given by a function of (u, v) in
  //! [0, 1]^2 returning position and normal. Counter-clockwise when the
  //! normal is d/du x d/dv, which is how every shape below is written.
  template <typename F>
  void grid(int nu, int nv, F&& f)
  {
    const uint32_t base = uint32_t(p.size() / 3);
    for(int j = 0; j <= nv; j++)
      for(int i = 0; i <= nu; i++)
      {
        const float u = float(i) / nu, v = float(j) / nv;
        QVector3D pos, nrm;
        f(u, v, pos, nrm);
        vertex(pos, nrm, u, v);
      }
    for(int j = 0; j < nv; j++)
      for(int i = 0; i < nu; i++)
      {
        const uint32_t a = base + j * (nu + 1) + i, b = a + 1, c = a + (nu + 1), d = c + 1;
        tri(a, b, c);
        tri(b, d, c);
      }
  }
  //! A disc of radius r at height y, facing up (+1) or down (-1).
  void disc(float r, float y, float facing, int segments)
  {
    const QVector3D nrm{0.f, facing, 0.f};
    const uint32_t centre = vertex({0.f, y, 0.f}, nrm, 0.5f, 0.5f);
    const uint32_t first = uint32_t(p.size() / 3);
    for(int i = 0; i <= segments; i++)
    {
      const float a = 2.f * pi * float(i) / segments;
      vertex({r * std::cos(a), y, r * std::sin(a)}, nrm, 0.5f + 0.5f * std::cos(a),
             0.5f + 0.5f * std::sin(a));
    }
    for(int i = 0; i < segments; i++)
    {
      if(facing > 0.f)
        tri(centre, first + i + 1, first + i);
      else
        tri(centre, first + i, first + i + 1);
    }
  }
};
}

SceneBuilder::Shape SceneBuilder::makeShape(NodeKind kind)
{
  ShapeWriter w;
  switch(kind)
  {
    case NodeKind::Cube:
    {
      // Side 1, centred.
      const float h = 0.5f;
      w.quad({-h, -h, h}, {h, -h, h}, {h, h, h}, {-h, h, h}, {0, 0, 1});
      w.quad({h, -h, -h}, {-h, -h, -h}, {-h, h, -h}, {h, h, -h}, {0, 0, -1});
      w.quad({h, -h, h}, {h, -h, -h}, {h, h, -h}, {h, h, h}, {1, 0, 0});
      w.quad({-h, -h, -h}, {-h, -h, h}, {-h, h, h}, {-h, h, -h}, {-1, 0, 0});
      w.quad({-h, h, h}, {h, h, h}, {h, h, -h}, {-h, h, -h}, {0, 1, 0});
      w.quad({-h, -h, -h}, {h, -h, -h}, {h, -h, h}, {-h, -h, h}, {0, -1, 0});
      break;
    }
    case NodeKind::Plane:
    {
      // 1 x 1 on the ground, facing up.
      const float h = 0.5f;
      w.quad({-h, 0, h}, {h, 0, h}, {h, 0, -h}, {-h, 0, -h}, {0, 1, 0});
      break;
    }
    case NodeKind::Sphere:
    {
      // Radius 0.5.
      w.grid(48, 24, [](float u, float v, QVector3D& pos, QVector3D& nrm) {
        const float lon = 2.f * pi * u, lat = pi * (v - 0.5f);
        nrm = {std::cos(lat) * std::cos(lon), std::sin(lat), -std::cos(lat) * std::sin(lon)};
        pos = 0.5f * nrm;
      });
      break;
    }
    case NodeKind::Cylinder:
    {
      // Radius 0.5, height 1.
      w.grid(48, 1, [](float u, float v, QVector3D& pos, QVector3D& nrm) {
        const float a = 2.f * pi * u;
        nrm = {std::cos(a), 0.f, -std::sin(a)};
        pos = {0.5f * nrm.x(), v - 0.5f, 0.5f * nrm.z()};
      });
      w.disc(0.5f, 0.5f, 1.f, 48);
      w.disc(0.5f, -0.5f, -1.f, 48);
      break;
    }
    case NodeKind::Cone:
    {
      // Base radius 0.5 at y = -0.5, apex at y = 0.5.
      w.grid(48, 8, [](float u, float v, QVector3D& pos, QVector3D& nrm) {
        const float a = 2.f * pi * u, r = 0.5f * (1.f - v);
        pos = {r * std::cos(a), v - 0.5f, -r * std::sin(a)};
        // The slope of the side is 0.5 across for 1 up.
        nrm = QVector3D{std::cos(a), 0.5f, -std::sin(a)}.normalized();
      });
      w.disc(0.5f, -0.5f, -1.f, 48);
      break;
    }
    case NodeKind::Torus:
    {
      // Ring radius 0.35, tube radius 0.15: fits the unit box.
      w.grid(64, 24, [](float u, float v, QVector3D& pos, QVector3D& nrm) {
        const float a = 2.f * pi * u, b = 2.f * pi * v;
        const QVector3D ring{std::cos(a), 0.f, -std::sin(a)};
        nrm = ring * std::cos(b) + QVector3D{0.f, std::sin(b), 0.f};
        pos = 0.35f * ring + 0.15f * nrm;
      });
      break;
    }
    default:
      break;
  }
  Shape s;
  s.positions = std::make_shared<std::vector<float>>(std::move(w.p));
  s.normals = std::make_shared<std::vector<float>>(std::move(w.n));
  s.texcoords = std::make_shared<std::vector<float>>(std::move(w.t));
  s.indices = std::make_shared<std::vector<uint32_t>>(std::move(w.idx));
  return s;
}

namespace
{
// The nodes of a file for one Asset node. The render graph counts a light or
// a camera once however many nodes hold it, so each Asset node gets its own:
// what leads to one is copied, everything else (the meshes) stays shared.
ossia::scene_node_ptr ownLightsAndCameras(const ossia::scene_node_ptr& node)
{
  if(!node || !node->children)
    return node;
  std::vector<ossia::scene_payload> children = *node->children;
  bool changed = false;
  for(auto& payload : children)
  {
    if(auto* sub = ossia::get_if<ossia::scene_node_ptr>(&payload))
    {
      auto own = ownLightsAndCameras(*sub);
      changed = changed || own != *sub;
      *sub = std::move(own);
    }
    else if(auto* light = ossia::get_if<ossia::light_component_ptr>(&payload))
    {
      if(!*light)
        continue;
      auto own = std::make_shared<ossia::light_component>(**light);
      own->stable_id = ossia::mint_stable_id();
      *light = std::move(own);
      changed = true;
    }
    else if(auto* camera = ossia::get_if<ossia::camera_component_ptr>(&payload))
    {
      if(!*camera)
        continue;
      auto own = std::make_shared<ossia::camera_component>(**camera);
      own->stable_id = ossia::mint_stable_id();
      *camera = std::move(own);
      changed = true;
    }
  }
  if(!changed)
    return node;
  auto res = std::make_shared<ossia::scene_node>(*node);
  res->children
      = std::make_shared<std::vector<ossia::scene_payload>>(std::move(children));
  return res;
}
}

SceneBuilder::SceneBuilder()
    : m_seed{ossia::mint_stable_id()}
{
}

const SceneBuilder::ShapeBuffers& SceneBuilder::shape(NodeKind kind)
{
  ShapeBuffers& sb = m_shapes[std::size_t(kind)];
  if(sb.positions)
    return sb;

  const Shape s = makeShape(kind);
  auto floats = [](const std::shared_ptr<std::vector<float>>& b) {
    auto r = std::make_shared<ossia::buffer_resource>();
    ossia::buffer_data bd;
    bd.data = std::shared_ptr<const void>(b, b->data());
    bd.byte_size = int64_t(b->size() * sizeof(float));
    bd.usage_hint = ossia::buffer_data::usage::vertex_buffer;
    r->resource = std::move(bd);
    r->dirty_index = 1;
    return r;
  };
  sb.positions = floats(s.positions);
  sb.normals = floats(s.normals);
  sb.texcoords = floats(s.texcoords);
  {
    auto r = std::make_shared<ossia::buffer_resource>();
    ossia::buffer_data bd;
    bd.data = std::shared_ptr<const void>(s.indices, s.indices->data());
    bd.byte_size = int64_t(s.indices->size() * sizeof(uint32_t));
    bd.usage_hint = ossia::buffer_data::usage::index_buffer;
    r->resource = std::move(bd);
    r->dirty_index = 1;
    sb.indices = std::move(r);
  }
  sb.vertexCount = uint32_t(s.positions->size() / 3);
  sb.indexCount = uint32_t(s.indices->size());
  sb.bounds = ossia::compute_aabb_from_positions(s.positions->data(), sb.vertexCount);
  return sb;
}

ossia::scene_node_ptr SceneBuilder::buildNode(
    const SceneData& scene, int32_t at, Collected& collected,
    std::vector<uint32_t>& path)
{
  const SceneNode& node = scene.nodes[at];
  auto& cache = m_nodes[node.id];
  if(cache.transformId == 0)
    cache.transformId = ossia::mint_stable_id();

  auto out = std::make_shared<ossia::scene_node>();
  out->id = ossia::scene_node_id::from_parent(
      ossia::scene_node_id{m_seed}, std::to_string(node.id));
  out->name = node.name.toStdString();
  out->visible = node.visible;
  // A hidden node is skipped with all it holds: its lights and cameras too.
  out->active = node.visible;
  out->dirty_index = m_version;

  auto children = std::make_shared<std::vector<ossia::scene_payload>>();

  ossia::scene_transform xf;
  xf.stable_id = cache.transformId;
  xf.translation[0] = node.position.x();
  xf.translation[1] = node.position.y();
  xf.translation[2] = node.position.z();
  const QQuaternion q = node.orientation();
  xf.rotation[0] = q.x();
  xf.rotation[1] = q.y();
  xf.rotation[2] = q.z();
  xf.rotation[3] = q.scalar();
  xf.scale[0] = node.scale.x();
  xf.scale[1] = node.scale.y();
  xf.scale[2] = node.scale.z();
  children->push_back(xf);

  if(node.isPrimitive())
  {
    const bool sameMaterial
        = cache.material && cache.color == node.color && cache.metallic == node.metallic
          && cache.roughness == node.roughness && cache.emissive == node.emissive
          && cache.emissiveStrength == node.emissiveStrength;
    if(!cache.mesh || cache.kind != node.kind || !sameMaterial)
    {
      if(cache.materialId == 0)
        cache.materialId = ossia::mint_stable_id();
      // The mesh id names the vertex data on the GPU: a node that becomes
      // another shape is another mesh.
      if(cache.meshId == 0 || cache.kind != node.kind)
        cache.meshId = ossia::mint_stable_id();

      auto mat = std::make_shared<ossia::material_component>();
      mat->stable_id = cache.materialId;
      mat->base_color_factor[0] = node.color.x();
      mat->base_color_factor[1] = node.color.y();
      mat->base_color_factor[2] = node.color.z();
      mat->base_color_factor[3] = node.color.w();
      mat->metallic_factor = node.metallic;
      mat->roughness_factor = node.roughness;
      mat->emissive_factor[0] = node.emissive.x();
      mat->emissive_factor[1] = node.emissive.y();
      mat->emissive_factor[2] = node.emissive.z();
      mat->emissive_strength = node.emissiveStrength;
      mat->double_sided = node.kind == NodeKind::Plane;
      mat->dirty_index = m_version;

      const auto& sb = shape(node.kind);
      ossia::mesh_primitive mp;
      mp.stable_id = cache.meshId;
      mp.topology = ossia::primitive_topology::triangles;
      mp.vertex_count = sb.vertexCount;
      mp.index_count = sb.indexCount;
      mp.index_buffer = sb.indices;
      mp.index_type = ossia::index_format::uint32;
      mp.bounds = sb.bounds;
      mp.material = mat;
      uint32_t bi = 0;
      auto attribute = [&](const ossia::buffer_resource_ptr& b, int floats,
                           ossia::attribute_semantic sem, ossia::vertex_format fmt) {
        mp.vertex_buffers.push_back(b);
        ossia::vertex_attribute a;
        a.semantic = sem;
        a.format = fmt;
        a.buffer_index = bi++;
        a.byte_offset = 0;
        a.byte_stride = uint32_t(floats) * sizeof(float);
        a.rate = ossia::vertex_attribute::input_rate::per_vertex;
        mp.attributes.push_back(a);
      };
      attribute(sb.positions, 3, ossia::attribute_semantic::position, ossia::vertex_format::float3);
      attribute(sb.normals, 3, ossia::attribute_semantic::normal, ossia::vertex_format::float3);
      attribute(sb.texcoords, 2, ossia::attribute_semantic::texcoord0, ossia::vertex_format::float2);

      auto mc = std::make_shared<ossia::mesh_component>();
      mc->bounds = sb.bounds;
      mc->primitives.push_back(std::move(mp));
      mc->dirty_index = m_version;

      cache.mesh = std::move(mc);
      cache.material = std::move(mat);
      cache.color = node.color;
      cache.metallic = node.metallic;
      cache.roughness = node.roughness;
      cache.emissive = node.emissive;
      cache.emissiveStrength = node.emissiveStrength;
    }
    children->push_back(ossia::mesh_component_ptr(cache.mesh));
    collected.materials.push_back(cache.material);
  }
  else if(node.kind == NodeKind::Light)
  {
    if(cache.lightId == 0)
      cache.lightId = ossia::mint_stable_id();
    auto lc = std::make_shared<ossia::light_component>();
    lc->stable_id = cache.lightId;
    // As the Light process fills it.
    switch(node.light)
    {
      case LightKind::Directional: lc->type = ossia::light_type::directional; break;
      case LightKind::Point: lc->type = ossia::light_type::point; break;
      case LightKind::Spot: lc->type = ossia::light_type::spot; break;
      case LightKind::Rect: lc->type = ossia::light_type::rect_area; break;
      case LightKind::Disk: lc->type = ossia::light_type::disk_area; break;
      case LightKind::Sphere: lc->type = ossia::light_type::sphere_area; break;
      case LightKind::Dome: lc->type = ossia::light_type::dome; break;
    }
    switch(node.decay)
    {
      case LightDecay::None: lc->decay = ossia::light_decay::none; break;
      case LightDecay::Linear: lc->decay = ossia::light_decay::linear; break;
      case LightDecay::Quadratic: lc->decay = ossia::light_decay::quadratic; break;
      case LightDecay::Cubic: lc->decay = ossia::light_decay::cubic; break;
    }
    lc->width = node.lightWidth;
    lc->height = node.lightHeight;
    lc->radius = node.lightRadius;
    lc->shadow.bias = node.shadowBias;
    lc->shadow.normal_bias = node.shadowNormalBias;
    lc->color[0] = node.lightColor.x();
    lc->color[1] = node.lightColor.y();
    lc->color[2] = node.lightColor.z();
    lc->intensity = node.intensity;
    lc->range = node.range;
    lc->inner_cone_angle = node.innerCone * pi / 180.f;
    lc->outer_cone_angle = node.outerCone * pi / 180.f;
    lc->shadow.enabled = node.castShadow;
    lc->dirty_index = m_version;
    children->push_back(ossia::light_component_ptr(std::move(lc)));
  }
  else if(node.kind == NodeKind::Camera)
  {
    if(cache.cameraId == 0)
      cache.cameraId = ossia::mint_stable_id();
    auto cc = std::make_shared<ossia::camera_component>();
    cc->stable_id = cache.cameraId;
    cc->projection = ossia::camera_projection::perspective;
    cc->yfov = node.fov * pi / 180.f;
    cc->znear = node.nearPlane;
    cc->zfar = node.farPlane;
    cc->dirty_index = m_version;
    children->push_back(ossia::camera_component_ptr(std::move(cc)));
    if(node.activeCamera && node.visible)
      collected.activeCamera = out->id;
  }
  else if(node.kind == NodeKind::Asset)
  {
    // The file's own nodes, as they are, under this node's transform.
    const auto asset
        = AssetCache::instance().get(locate ? locate(node.assetPath) : node.assetPath);
    if(asset && asset->state)
    {
      const auto& st = *asset->state;
      // Made once for a file: the lights keep their identity from one build
      // to the next.
      if(cache.assetState != asset->state)
      {
        cache.assetState = asset->state;
        cache.assetRoots.clear();
        if(st.roots)
          for(const auto& r : *st.roots)
            if(r)
              cache.assetRoots.push_back(ownLightsAndCameras(r));
      }
      for(const auto& r : cache.assetRoots)
        children->push_back(r);
      auto append = [&](auto& to, const auto& from) {
        if(from)
          for(const auto& x : *from)
            if(collected.fromAssets.insert(x.get()).second)
              to.push_back(x);
      };
      append(collected.materials, st.materials);
      append(collected.animations, st.animations);
      append(collected.skeletons, st.skeletons);
    }
  }
  else if(node.kind == NodeKind::Input)
  {
    // Nothing of its own: what its inlet receives is put under it later,
    // where the scenes are (see graft()).
    InputSlot slot{.node = node.id, .path = path, .parts = {}};
    for(int32_t child : m_index.children(at))
    {
      const auto* c = &scene.nodes[child];
      if(c->kind != NodeKind::Part)
        continue;
      auto& partCache = m_nodes[c->id];
      if(partCache.transformId == 0)
        partCache.transformId = ossia::mint_stable_id();
      partCache.kind = NodeKind::Part;
      PartOverride part;
      part.path = c->partPath.toStdString();
      part.visible = c->visible;
      part.node = c->id;
      part.transform.stable_id = partCache.transformId;
      part.transform.translation[0] = c->position.x();
      part.transform.translation[1] = c->position.y();
      part.transform.translation[2] = c->position.z();
      const QQuaternion pq = c->orientation();
      part.transform.rotation[0] = pq.x();
      part.transform.rotation[1] = pq.y();
      part.transform.rotation[2] = pq.z();
      part.transform.rotation[3] = pq.scalar();
      part.transform.scale[0] = c->scale.x();
      part.transform.scale[1] = c->scale.y();
      part.transform.scale[2] = c->scale.z();
      slot.parts.push_back(std::move(part));
    }
    m_inputs.push_back(std::move(slot));
  }
  cache.kind = node.kind;

  for(int32_t child : m_index.children(at))
  {
    // The Part nodes of an input are not nodes of the scene: they say what
    // to do to nodes of what it receives.
    if(node.kind == NodeKind::Input && scene.nodes[child].kind == NodeKind::Part)
      continue;
    path.push_back(uint32_t(children->size()));
    children->push_back(buildNode(scene, child, collected, path));
    path.pop_back();
  }

  out->children = std::move(children);
  return out;
}

std::shared_ptr<const ossia::scene_state> SceneBuilder::build(const SceneData& scene)
{
  ++m_version;
  // Forget the nodes that are gone, so that their ids do not accumulate.
  m_index.build(scene);
  std::erase_if(m_nodes, [&](const auto& kv) { return m_index.find(kv.first) < 0; });
  // All of them have their place before any is used: adding one moves the
  // others, and buildNode() holds on to its own.
  for(const auto& n : scene.nodes)
    m_nodes.try_emplace(n.id);

  auto state = std::make_shared<ossia::scene_state>();
  auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
  Collected collected;
  m_inputs.clear();
  std::vector<uint32_t> path;
  for(int32_t root : m_index.children(-1))
  {
    path.assign(1, uint32_t(roots->size()));
    roots->push_back(buildNode(scene, root, collected, path));
  }
  state->roots = std::move(roots);
  state->materials = std::make_shared<std::vector<ossia::material_component_ptr>>(
      std::move(collected.materials));
  if(!collected.animations.empty())
    state->animations = std::make_shared<std::vector<ossia::animation_component_ptr>>(
        std::move(collected.animations));
  if(!collected.skeletons.empty())
    state->skeletons = std::make_shared<std::vector<ossia::skeleton_component_ptr>>(
        std::move(collected.skeletons));
  state->active_camera_id = collected.activeCamera;
  state->version = m_version;
  state->dirty_index = m_version;
  return state;
}
}
