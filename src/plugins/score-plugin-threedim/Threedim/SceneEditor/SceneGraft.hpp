#pragma once
#include <ossia/dataflow/geometry_port.hpp>
#include <Threedim/SceneGlob.hpp>

#include <ossia/detail/ptr_set.hpp>
#include <ossia/detail/small_vector.hpp>

#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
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
//! A Part node: what is done to the nodes of an input its path names.
struct PartOverride
{
  //! See SceneNode::partPath.
  std::string path;
  //! Applied on top of the transform the node comes with, in the space of
  //! its parent: for a root of what comes in, the space of the Input node.
  ossia::scene_transform transform;
  bool visible{true};
  //! The id of the Part node in the document.
  int32_t node{};
};

//! Where an Input node is in a built scene.
struct InputSlot
{
  //! The id of the node in the document: the key of its inlet.
  int32_t node{};
  //! The index of a root, then of a child at each level, down to the node.
  std::vector<uint32_t> path;
  //! Its Part nodes, in the order of the document.
  std::vector<PartOverride> parts;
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

//! An id for the copy of a light or a camera under another input: always the
//! same for the same original and the same input, so that the GPU side keeps
//! what it has for it from one frame to the next.
inline uint64_t saltedId(uint64_t id, uint64_t salt) noexcept
{
  uint64_t x = id ^ (salt + 0x9e3779b97f4a7c15ULL + (id << 6) + (id >> 2));
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x ? x : 1;
}

/**
 * The nodes of a scene for one more Input node that shows it. The render
 * graph counts a light or a camera once however many nodes hold it, so the
 * second input that receives a scene gets lights and cameras of its own: what
 * leads to one is copied, everything else (the meshes) stays shared.
 *
 * The arena slots stay with the first input: a slot holds one world matrix.
 */
inline ossia::scene_node_ptr ownLightsAndCameras(const ossia::scene_node_ptr& node, uint64_t salt)
{
  if(!node || !node->children)
    return node;
  std::vector<ossia::scene_payload> children = *node->children;
  bool changed = false;
  for(auto& payload : children)
  {
    if(auto* sub = ossia::get_if<ossia::scene_node_ptr>(&payload))
    {
      auto own = ownLightsAndCameras(*sub, salt);
      changed = changed || own != *sub;
      *sub = std::move(own);
    }
    else if(auto* light = ossia::get_if<ossia::light_component_ptr>(&payload))
    {
      if(!*light)
        continue;
      auto own = std::make_shared<ossia::light_component>(**light);
      own->stable_id = saltedId(
          (*light)->stable_id ? (*light)->stable_id : uint64_t(uintptr_t(light->get())), salt);
      own->raw_slot = {};
      *light = std::move(own);
      changed = true;
    }
    else if(auto* camera = ossia::get_if<ossia::camera_component_ptr>(&payload))
    {
      if(!*camera)
        continue;
      auto own = std::make_shared<ossia::camera_component>(**camera);
      own->stable_id = saltedId(
          (*camera)->stable_id ? (*camera)->stable_id : uint64_t(uintptr_t(camera->get())),
          salt);
      own->raw_slot = {};
      *camera = std::move(own);
      changed = true;
    }
    else if(auto* xform = ossia::get_if<ossia::scene_transform>(&payload))
    {
      if(xform->raw_slot.size == 0)
        continue;
      xform->stable_id = saltedId(xform->stable_id, salt);
      xform->raw_slot = {};
      changed = true;
    }
  }
  if(!changed)
    return node;
  auto res = std::make_shared<ossia::scene_node>(*node);
  res->children = std::make_shared<std::vector<ossia::scene_payload>>(std::move(children));
  return res;
}

//! A set of Part nodes, by their place in the list.
struct PartSet
{
  ossia::small_vector<uint64_t, 4> bits;

  explicit PartSet(std::size_t parts) { bits.resize((parts + 63) / 64); }
  bool has(std::size_t i) const noexcept { return (bits[i / 64] >> (i % 64)) & 1; }
  void add(std::size_t i) noexcept { bits[i / 64] |= uint64_t(1) << (i % 64); }
};

/**
 * A node of what an input receives, with the Part nodes applied: a node a
 * Part names goes under a new node that holds the Part's transform and
 * visibility, and what is under it is left as it is for that Part (a path
 * that matches at every level moves the top one only). The other nodes are
 * looked into, and copied only when something under them changed.
 *
 * path: the names from the roots down to the parent, each followed by '/'.
 */
inline ossia::scene_node_ptr applyParts(
    const ossia::scene_node_ptr& node, std::span<const PartOverride> parts,
    std::string& path, const PartSet& done)
{
  if(!node)
    return node;
  const std::size_t base = path.size();
  path += node->name;

  // The Part nodes that name this node, outermost first; `done`: those that
  // took a node above it.
  ossia::scene_node_ptr res = node;
  PartSet mine = done;
  for(std::size_t i = 0; i < parts.size(); i++)
  {
    if(done.has(i))
      continue;
    if(parts[i].path.empty() || !Threedim::scene_glob_match(parts[i].path, path))
      continue;
    mine.add(i);
  }

  // What is under it first, with the Part nodes that did not take this one.
  if(node->children)
  {
    path += '/';
    std::shared_ptr<std::vector<ossia::scene_payload>> children;
    for(std::size_t k = 0; k < node->children->size(); k++)
    {
      auto* sub = ossia::get_if<ossia::scene_node_ptr>(&(*node->children)[k]);
      if(!sub)
        continue;
      auto next = applyParts(*sub, parts, path, mine);
      if(next == *sub)
        continue;
      if(!children)
        children = std::make_shared<std::vector<ossia::scene_payload>>(*node->children);
      (*children)[k] = std::move(next);
    }
    if(children)
    {
      auto copy = std::make_shared<ossia::scene_node>(*node);
      copy->children = std::move(children);
      res = std::move(copy);
    }
  }
  path.resize(base);

  for(std::size_t i = parts.size(); i-- > 0;)
  {
    if(!mine.has(i) || done.has(i))
      continue;
    const PartOverride& part = parts[i];
    auto wrapper = std::make_shared<ossia::scene_node>();
    const std::string tag = "part:" + std::to_string(part.node);
    wrapper->id = ossia::scene_node_id::from_parent(node->id, tag);
    wrapper->name = node->name;
    wrapper->visible = part.visible;
    wrapper->active = part.visible;
    wrapper->dirty_index = node->dirty_index;
    ossia::scene_transform xf = part.transform;
    // One transform per node moved: a path can name several.
    xf.stable_id = saltedId(part.transform.stable_id, node->id.value);
    wrapper->children = std::make_shared<std::vector<ossia::scene_payload>>(
        std::vector<ossia::scene_payload>{xf, res});
    res = std::move(wrapper);
  }
  return res;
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
  // The roots an input already shows: the next input that receives one of
  // them shows it with lights and cameras of its own.
  ossia::ptr_set<const ossia::scene_node*> shown;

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
          {
            auto root = shown.insert(r.get()).second
                            ? r
                            : detail::ownLightsAndCameras(r, uint64_t(content.node));
            if(!slot->parts.empty())
            {
              std::string path;
              root = detail::applyParts(root, slot->parts, path, detail::PartSet{slot->parts.size()});
            }
            add.push_back(std::move(root));
          }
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
