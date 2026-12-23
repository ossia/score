#pragma once
#include <ossia/dataflow/geometry_port.hpp>
#include <ossia/detail/hash_map.hpp>

#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace Threedim
{
// Rewrites the scene tree so that every primitive (and standalone
// material payload) referencing a targeted material points at its clone.
// Subtrees without such a reference are returned as-is, by identity.
struct MaterialTreeRewriter
{
  using material_map = ossia::hash_map<
      const ossia::material_component*, ossia::material_component_ptr>;
  // Keyed by source mesh; the value keeps the source alive (no address reuse)
  // next to its copy.
  using mesh_cache = ossia::hash_map<
      const ossia::mesh_component*,
      std::pair<ossia::mesh_component_ptr, ossia::mesh_component_ptr>>;

  const material_map& clones;
  mesh_cache& meshes;
  ossia::hash_set<const ossia::mesh_component*>& seen_meshes;
  ossia::hash_map<const ossia::scene_node*, ossia::scene_node_ptr> nodes{};

  ossia::material_component_ptr
  material(const ossia::material_component_ptr& m) const noexcept
  {
    if(!m)
      return m;
    auto it = clones.find(m.get());
    return it != clones.end() ? it->second : m;
  }

  // True when `dst` holds the clones of `src`'s materials, slot for slot.
  bool swapped(const ossia::mesh_component& src, const ossia::mesh_component& dst)
      const noexcept
  {
    if(src.primitives.size() != dst.primitives.size())
      return false;
    for(std::size_t i = 0; i < src.primitives.size(); ++i)
    {
      const auto& sp = src.primitives[i];
      const auto& dp = dst.primitives[i];
      if(material(sp.material) != dp.material
         || sp.material_variants.size() != dp.material_variants.size())
        return false;
      for(std::size_t v = 0; v < sp.material_variants.size(); ++v)
        if(material(sp.material_variants[v]) != dp.material_variants[v])
          return false;
    }
    return true;
  }

  ossia::mesh_component_ptr mesh(const ossia::mesh_component_ptr& src)
  {
    if(!src || swapped(*src, *src))
      return src;
    seen_meshes.insert(src.get());
    if(auto it = meshes.find(src.get()); it != meshes.end())
      if(swapped(*src, *it->second.second))
        return it->second.second;

    auto copy = std::make_shared<ossia::mesh_component>(*src);
    for(auto& prim : copy->primitives)
    {
      prim.material = material(prim.material);
      for(auto& v : prim.material_variants)
        v = material(v);
    }
    meshes[src.get()] = {src, copy};
    return copy;
  }

  ossia::scene_node_ptr node(const ossia::scene_node_ptr& src)
  {
    if(!src || !src->children)
      return src;
    if(auto it = nodes.find(src.get()); it != nodes.end())
      return it->second;

    std::shared_ptr<std::vector<ossia::scene_payload>> kids;
    const auto& children = *src->children;
    for(std::size_t i = 0; i < children.size(); ++i)
    {
      const auto& p = children[i];
      std::optional<ossia::scene_payload> replaced;
      if(auto* n = ossia::get_if<ossia::scene_node_ptr>(&p))
      {
        if(auto r = node(*n); r != *n)
          replaced = std::move(r);
      }
      else if(auto* m = ossia::get_if<ossia::mesh_component_ptr>(&p))
      {
        if(auto r = mesh(*m); r != *m)
          replaced = std::move(r);
      }
      else if(auto* ic = ossia::get_if<ossia::instance_component_ptr>(&p))
      {
        if(*ic)
        {
          if(auto r = mesh((*ic)->prototype); r != (*ic)->prototype)
          {
            auto inst = std::make_shared<ossia::instance_component>(**ic);
            inst->prototype = std::move(r);
            replaced = ossia::instance_component_ptr(std::move(inst));
          }
        }
      }
      else if(auto* mat = ossia::get_if<ossia::material_component_ptr>(&p))
      {
        if(auto r = material(*mat); r != *mat)
          replaced = std::move(r);
      }

      if(replaced)
      {
        if(!kids)
          kids = std::make_shared<std::vector<ossia::scene_payload>>(children);
        (*kids)[i] = std::move(*replaced);
      }
    }

    ossia::scene_node_ptr res = src;
    if(kids)
    {
      auto copy = std::make_shared<ossia::scene_node>(*src);
      copy->children = std::move(kids);
      res = std::move(copy);
    }
    nodes[src.get()] = res;
    return res;
  }

  using root_list = std::shared_ptr<const std::vector<ossia::scene_node_ptr>>;
  root_list roots(const root_list& src)
  {
    if(!src)
      return src;
    std::shared_ptr<std::vector<ossia::scene_node_ptr>> copy;
    for(std::size_t i = 0; i < src->size(); ++i)
    {
      auto r = node((*src)[i]);
      if(r == (*src)[i])
        continue;
      if(!copy)
        copy = std::make_shared<std::vector<ossia::scene_node_ptr>>(*src);
      (*copy)[i] = std::move(r);
    }
    return copy ? root_list{std::move(copy)} : src;
  }
};
}
