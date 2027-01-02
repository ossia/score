#include "SceneGroup.hpp"

#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/SceneGPUState.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <algorithm>
#include <array>
#include <cstring>

namespace Threedim
{

void SceneGroup::rebuild()
{
  const ossia::scene_spec* inputs_list[4] = {
      &inputs.scene0.scene, &inputs.scene1.scene,
      &inputs.scene2.scene, &inputs.scene3.scene};

  // Refresh upstream identity cache (used by operator()() to detect
  // changes) and TRS / name caches.
  for(int i = 0; i < 4; ++i)
  {
    const ossia::scene_state* s = inputs_list[i]->state.get();
    int64_t v = s ? s->version : -1;
    m_cached_in[i] = s;
    m_cached_ver[i] = v;
  }
  const std::array<ossia::scene_spec, 4> specs{
      *inputs_list[0], *inputs_list[1], *inputs_list[2], *inputs_list[3]};
  const auto merged = ossia::merge_scenes(specs);

  // Build the wrapping parent node.
  ossia::scene_transform xform;
  xform.translation[0] = inputs.position.value.x;
  xform.translation[1] = inputs.position.value.y;
  xform.translation[2] = inputs.position.value.z;
  auto q = QQuaternion::fromEulerAngles(
      inputs.rotation.value.x, inputs.rotation.value.y,
      inputs.rotation.value.z);
  xform.rotation[0] = q.x();
  xform.rotation[1] = q.y();
  xform.rotation[2] = q.z();
  xform.rotation[3] = q.scalar();
  xform.scale[0] = inputs.scale.value.x;
  xform.scale[1] = inputs.scale.value.y;
  xform.scale[2] = inputs.scale.value.z;
  xform.raw_slot = m_xform_ref;

  auto children
      = std::make_shared<std::vector<ossia::scene_payload>>();
  if(merged.state && merged.state->roots)
  {
    children->reserve(merged.state->roots->size() + 1);
    children->push_back(xform);
    for(const auto& r : *merged.state->roots)
      if(r)
        children->push_back(r);
  }
  else
  {
    children->push_back(xform);
  }

  auto parent = std::make_shared<ossia::scene_node>();
  parent->name
      = inputs.name.value.empty() ? std::string{"Group"}
                                  : inputs.name.value;
  parent->children = std::move(children);

  auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
  roots->push_back(std::move(parent));

  auto state = merged.state ? std::make_shared<ossia::scene_state>(*merged.state)
                            : std::make_shared<ossia::scene_state>();
  state->roots = std::move(roots);
  state->version = ++m_version_counter;
  state->dirty_index = 1;

  m_cached_out = std::move(state);
  m_pending_dirty = 0xFF;
}

void SceneGroup::operator()()
{
  // Detect upstream scene inputs + republish cached. Control changes
  // come through their update() callbacks.
  const ossia::scene_spec* inputs_list[4] = {
      &inputs.scene0.scene, &inputs.scene1.scene,
      &inputs.scene2.scene, &inputs.scene3.scene};
  bool upstream_changed = false;
  for(int i = 0; i < 4; ++i)
  {
    const auto* s = inputs_list[i]->state.get();
    const int64_t v = s ? s->version : -1;
    if(m_cached_in[i] != s || m_cached_ver[i] != v)
      upstream_changed = true;
  }
  if(!m_cached_out || upstream_changed)
    rebuild();
  outputs.scene_out.scene.state = m_cached_out;
  outputs.scene_out.dirty = m_pending_dirty;
  m_pending_dirty = 0;
}

// Order invariant: called by GfxRenderer::initState BEFORE the first
// operator()() and BEFORE processControlIn fires any rebuild() callback.
// m_xform_ref populated here is therefore safe to read in rebuild()
// without a guard. Adding prepare() to this node breaks the invariant —
// see CpuFilterNode.hpp for details.
void SceneGroup::init(score::gfx::RenderList& r, QRhiResourceUpdateBatch& res)
{
  if(!raw_transform_slot.valid())
  {
    raw_transform_slot = r.registry().allocate(
        score::gfx::GpuResourceRegistry::Arena::RawTransform,
        sizeof(score::gfx::RawLocalTransform));
    m_xform_ref = r.registry().toOssiaRef(raw_transform_slot);
  }
  if(raw_transform_slot.valid())
  {
    score::gfx::RawLocalTransform seed{};
    r.registry().updateSlot(res, raw_transform_slot, &seed, sizeof(seed));
  }
}

void SceneGroup::update(
    score::gfx::RenderList& r, QRhiResourceUpdateBatch& res, score::gfx::Edge*)
{
  if(!raw_transform_slot.valid())
    return;

  score::gfx::RawLocalTransform xform{};
  xform.translation[0] = inputs.position.value.x;
  xform.translation[1] = inputs.position.value.y;
  xform.translation[2] = inputs.position.value.z;
  QQuaternion q = QQuaternion::fromEulerAngles(
      inputs.rotation.value.x, inputs.rotation.value.y,
      inputs.rotation.value.z);
  xform.rotation[0] = q.x();
  xform.rotation[1] = q.y();
  xform.rotation[2] = q.z();
  xform.rotation[3] = q.scalar();
  xform.scale[0] = inputs.scale.value.x;
  xform.scale[1] = inputs.scale.value.y;
  xform.scale[2] = inputs.scale.value.z;
  r.registry().updateSlot(res, raw_transform_slot, &xform, sizeof(xform));
}

void SceneGroup::release(score::gfx::RenderList& r)
{
  if(raw_transform_slot.valid())
    r.registry().free(raw_transform_slot);
  m_xform_ref = {};
  m_cached_out.reset();
  for(auto& in : m_cached_in)
    in = nullptr;
}

} // namespace Threedim
