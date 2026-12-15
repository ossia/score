#pragma once
#include <ossia/dataflow/geometry_port.hpp>
#include <ossia/detail/ptr_set.hpp>

#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

/**
 * What the Input nodes of a Scene Editor receive, put in the scene.
 *
 * The scene of the document is built once per edit, on the GUI thread; what
 * comes in on the inlets changes on the render thread, possibly every frame.
 * So the built scene says where each Input node is (InputSlot), and graft()
 * hangs what an inlet received under that node: the nodes between a root and
 * the Input node are copied, everything else is shared.
 *
 * No GPU type in here: it runs wherever the scenes are.
 */
namespace Gfx::SceneEditor
{
//! Where an Input node is in a built scene.
struct InputSlot
{
  //! The id of the node in the document: the key of its inlet.
  int32_t node{};
  //! The index of a root, then of a child at each level, down to the node.
  std::vector<uint32_t> path;
};

//! A scene as SceneBuilder made it, with the places its inputs go.
struct BuiltScene
{
  std::shared_ptr<const ossia::scene_state> state;
  std::vector<InputSlot> inputs;
};

//! What the inlet of an Input node holds: one scene per cable.
struct InputContent
{
  int32_t node{};
  std::vector<ossia::scene_state_ptr> scenes;
};

namespace detail
{
inline ossia::scene_node_ptr graftAt(
    const ossia::scene_node_ptr& n, std::span<const uint32_t> path,
    const std::vector<ossia::scene_node_ptr>& add, int64_t version)
{
  if(!n)
    return n;
  auto children = std::make_shared<std::vector<ossia::scene_payload>>();
  if(n->children)
    *children = *n->children;
  if(path.empty())
  {
    children->reserve(children->size() + add.size());
    for(const auto& r : add)
      children->push_back(r);
  }
  else
  {
    // A path that leads nowhere: a scene and slots that do not go together.
    if(path[0] >= children->size())
      return n;
    auto* sub = ossia::get_if<ossia::scene_node_ptr>(&(*children)[path[0]]);
    if(!sub)
      return n;
    *sub = graftAt(*sub, path.subspan(1), add, version);
  }
  auto copy = std::make_shared<ossia::scene_node>(*n);
  copy->children = std::move(children);
  copy->dirty_index = version;
  return copy;
}

//! Never the version of a scene made before: a consumer that compares the
//! address of a scene and its version must not take a new one for an old one
//! allocated at the same place.
inline int64_t nextGraftVersion() noexcept
{
  static std::atomic<int64_t> v{int64_t(1) << 40};
  return ++v;
}
}

/**
 * The built scene with the roots of each input under its Input node. What an
 * input brings besides nodes (materials, cameras, skeletons, an environment)
 * joins the scene as it does when scenes are merged on a port: the editor's
 * own first, so that its active camera is the one that counts.
 *
 * With nothing to graft, the built scene itself is returned.
 */
inline ossia::scene_state_ptr
graft(const BuiltScene& built, std::span<const InputContent> contents)
{
  if(!built.state)
    return {};

  const int64_t version = detail::nextGraftVersion();
  std::shared_ptr<std::vector<ossia::scene_node_ptr>> roots;
  std::vector<ossia::scene_spec> merge;
  merge.emplace_back();

  for(const auto& content : contents)
  {
    const InputSlot* slot{};
    for(const auto& s : built.inputs)
      if(s.node == content.node)
        slot = &s;
    if(!slot || slot->path.empty())
      continue;

    // The roots of every cable of the inlet, each once.
    std::vector<ossia::scene_node_ptr> add;
    ossia::ptr_set<const ossia::scene_node*> seen;
    for(const auto& s : content.scenes)
    {
      if(!s)
        continue;
      if(s->roots)
        for(const auto& r : *s->roots)
          if(r && seen.insert(r.get()).second)
            add.push_back(r);
      // The rest of the scene, without its roots: they are under the node.
      auto rest = std::make_shared<ossia::scene_state>(*s);
      rest->roots.reset();
      merge.push_back(ossia::scene_spec{.state = std::move(rest), .delta = {}});
    }
    if(add.empty())
      continue;

    if(!roots)
    {
      roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
      if(built.state->roots)
        *roots = *built.state->roots;
    }
    const uint32_t root = slot->path[0];
    if(root < roots->size())
      (*roots)[root] = detail::graftAt(
          (*roots)[root], std::span<const uint32_t>{slot->path}.subspan(1), add, version);
  }

  if(merge.size() == 1)
    return built.state;

  auto own = std::make_shared<ossia::scene_state>(*built.state);
  if(roots)
    own->roots = std::move(roots);
  merge[0].state = std::move(own);

  const auto merged = ossia::merge_scenes(merge);
  if(!merged.state)
    return built.state;
  auto out = std::make_shared<ossia::scene_state>(*merged.state);
  out->version = version;
  out->dirty_index = version;
  return out;
}
}
