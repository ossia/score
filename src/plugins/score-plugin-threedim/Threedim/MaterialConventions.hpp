#pragma once
#include "MaterialTree.hpp"

#include <Gfx/Graph/TextureDecodeQueue.hpp>

#include <algorithm>

namespace Threedim
{
//! What the images in the specular slot of the materials are. Formats that have
//! no slot for a roughness or a metalness, as FBX and OBJ, often have them there.
enum class SpecularTexture
{
  Color,
  //! Green: roughness. Blue: metalness. Red is not used.
  RoughnessMetalness,
  //! The same, with the ambient occlusion in red.
  OcclusionRoughnessMetalness
};

//! Which way the green of the normal maps goes.
enum class NormalMapConvention
{
  OpenGL,
  DirectX
};

//! The scene, with its materials changed for what the user says of its images.
//! No file format tells either of them. Returns `state` itself when they are the
//! ones that the materials have already.
inline std::shared_ptr<const ossia::scene_state> applyMaterialConventions(
    const std::shared_ptr<const ossia::scene_state>& state, SpecularTexture specular,
    NormalMapConvention normals)
{
  const bool packed = specular != SpecularTexture::Color;
  const bool directx = normals == NormalMapConvention::DirectX;
  if(!state || !state->materials || (!packed && !directx))
    return state;

  // Still one source for each image.
  ossia::hash_map<
      const ossia::texture_source*, std::shared_ptr<const ossia::texture_source>>
      inverted;
  const auto invert = [&](ossia::texture_ref& texture) {
    if(!texture.source)
      return;
    auto& source = inverted[texture.source.get()];
    if(!source)
      source = score::gfx::invertGreen(*texture.source);
    texture.source = source;
  };

  MaterialTreeRewriter::material_map changed;
  auto materials
      = std::make_shared<std::vector<ossia::material_component_ptr>>(*state->materials);
  for(auto& material : *materials)
  {
    if(!material)
      continue;
    auto& slot = material->specular;
    const auto& image = slot.color_texture.valid() ? slot.color_texture : slot.texture;
    const bool unpack = packed && image.valid();
    const bool turn = directx
                      && (material->normal_texture.source
                          || material->clearcoat.normal_texture.source);
    if(!unpack && !turn)
      continue;

    auto copy = std::make_shared<ossia::material_component>(*material);
    // The renderer uploads the images of a material again when its id changes.
    copy->stable_id = ossia::mint_stable_id();
    if(unpack)
    {
      // What the file says of the specular reflection is about the image that
      // was taken for its colour.
      copy->metallic_roughness_texture = image;
      copy->roughness_factor = 1.f;
      copy->metallic_factor = 1.f;
      if(specular == SpecularTexture::OcclusionRoughnessMetalness)
      {
        copy->occlusion_texture = image;
        copy->occlusion_strength = 1.f;
      }
      copy->specular = {};
    }
    if(turn)
    {
      invert(copy->normal_texture);
      invert(copy->clearcoat.normal_texture);
    }
    changed[material.get()] = copy;
    material = std::move(copy);
  }
  if(changed.empty())
    return state;

  auto out = std::make_shared<ossia::scene_state>(*state);
  out->materials = std::move(materials);
  MaterialTreeRewriter::mesh_cache meshes;
  ossia::hash_set<const ossia::mesh_component*> seen;
  out->roots = MaterialTreeRewriter{changed, meshes, seen}.roots(state->roots);
  out->version = state->version + 1;
  out->dirty_index = state->dirty_index + 1;
  return out;
}
}
