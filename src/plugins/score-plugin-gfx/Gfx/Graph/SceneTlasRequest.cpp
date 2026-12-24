#include <Gfx/Graph/SceneTlasRequest.hpp>

#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/SceneGPUState.hpp>

#include <ossia/dataflow/geometry_port.hpp>
#include <ossia/detail/hash.hpp>
#include <ossia/math/safe_math.hpp>
#include <ossia/network/value/value.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <optional>

namespace score::gfx
{
namespace
{
std::atomic<int> g_requesters{0};
std::atomic<uint64_t> g_requestGeneration{0};

// An integer held by a property, whatever numeric type it was written as.
std::optional<int64_t> propertyInteger(const ossia::value& v) noexcept
{
  if(auto* i = v.target<int>())
    return *i;
  if(auto* f = v.target<float>())
  {
    // Converting a float that no int64_t holds is undefined.
    if(!ossia::safe_isfinite(*f) || std::abs(*f) >= 9.0e18f)
      return std::nullopt;
    return int64_t(*f);
  }
  if(auto* b = v.target<bool>())
    return *b ? 1 : 0;
  return std::nullopt;
}

// Whether the material emits light: its emissive factor and strength, which
// an emissive texture only modulates. The one test the feature bit, the
// instance mask and the emitted luminance go by.
bool materialEmits(const ossia::material_component& mc) noexcept
{
  return mc.emissive_strength > 0.f
         && (mc.emissive_factor[0] > 0.f || mc.emissive_factor[1] > 0.f
             || mc.emissive_factor[2] > 0.f);
}

int groupNamed(std::span<const std::string> groups, std::string_view name) noexcept
{
  if(name.empty())
    return -1;
  for(std::size_t i = 0; i < groups.size(); i++)
    if(groups[i] == name)
      return int(i);
  return -1;
}
}

uint64_t sceneTlasProfile(const SceneTlasRequest& request) noexcept
{
  if(request.hit_group_names.size() <= 1)
    return 0;
  uint64_t h = 0x5ce7e71a5ull;
  ossia::hash_combine(h, uint64_t(std::max(1, request.ray_type_count)));
  ossia::hash_combine(h, uint64_t(request.hit_group_names.size()));
  for(const auto& name : request.hit_group_names)
    ossia::hash_combine(h, uint64_t(ossia::hash_string(name)));
  // Two shaders with the same group names and other rules do not put the
  // same offsets in the instances.
  for(const auto& rule : request.hit_group_rules)
  {
    if(!rule.present)
    {
      ossia::hash_combine(h, uint64_t(0x9e1));
      continue;
    }
    ossia::hash_combine(h, rule.with);
    ossia::hash_combine(h, rule.without);
    ossia::hash_combine(h, uint64_t(rule.known ? 0x51 : 0x52));
  }
  return h != 0 ? h : 1;
}

int sceneTlasRequesterCount() noexcept
{
  return g_requesters.load(std::memory_order_relaxed);
}

uint64_t sceneTlasRequestGeneration() noexcept
{
  return g_requestGeneration.load(std::memory_order_relaxed);
}

void sceneTlasRequesterCountChanged(int delta) noexcept
{
  g_requesters.fetch_add(delta, std::memory_order_relaxed);
  g_requestGeneration.fetch_add(1, std::memory_order_relaxed);
}

namespace
{
// Written by the settings, read by the render threads in every frame. The
// fields are limits that do not depend on each other: a reader may see the
// new value of one and the old value of another.
struct AtomicSceneBudget
{
  std::atomic<uint64_t> memoryBytes{RtSceneBudget{}.memoryBytes};
  std::atomic<uint64_t> buildTrianglesPerFrame{RtSceneBudget{}.buildTrianglesPerFrame};
  std::atomic<uint64_t> compactionMinBytes{RtSceneBudget{}.compactionMinBytes};
  std::atomic<uint32_t> compactionBatch{RtSceneBudget{}.compactionBatch};
};
AtomicSceneBudget g_budget;
}

RtSceneBudget rtSceneBudget() noexcept
{
  constexpr auto relaxed = std::memory_order_relaxed;
  return RtSceneBudget{
      .memoryBytes = g_budget.memoryBytes.load(relaxed),
      .buildTrianglesPerFrame = g_budget.buildTrianglesPerFrame.load(relaxed),
      .compactionMinBytes = g_budget.compactionMinBytes.load(relaxed),
      .compactionBatch = g_budget.compactionBatch.load(relaxed)};
}

void setRtSceneBudget(const RtSceneBudget& budget) noexcept
{
  constexpr auto relaxed = std::memory_order_relaxed;
  g_budget.memoryBytes.store(budget.memoryBytes, relaxed);
  g_budget.buildTrianglesPerFrame.store(budget.buildTrianglesPerFrame, relaxed);
  g_budget.compactionMinBytes.store(budget.compactionMinBytes, relaxed);
  g_budget.compactionBatch.store(budget.compactionBatch, relaxed);
}

uint64_t rtSceneMemoryLimit(uint64_t deviceLocalHeap, bool sharedMemory) noexcept
{
  const uint64_t most = sharedMemory ? kRtSceneMemoryMaxShared : ~uint64_t(0);
  return std::clamp(deviceLocalHeap / 4, kRtSceneMemoryMin, most);
}

uint64_t rtSceneMemoryRoom(uint64_t limit, uint64_t used, const RtHeapUse& heap) noexcept
{
  const auto left = [](uint64_t all, uint64_t taken) {
    return all > taken ? all - taken : uint64_t(0);
  };
  const uint64_t room = left(limit, used);
  if(heap.budget == 0)
    return room;
  return std::min(
      room, std::max(
                left(kRtSceneMemoryMin, used),
                left(heap.budget - heap.budget / 10, heap.usage)));
}

namespace
{
std::atomic<uint64_t> g_sceneMemory{0};
// How many times a share gave bytes back.
std::atomic<uint64_t> g_sceneMemoryReturns{0};
}

RtSceneMemoryShare::~RtSceneMemoryShare()
{
  remove(m_bytes);
}

void RtSceneMemoryShare::add(uint64_t bytes) noexcept
{
  m_bytes += bytes;
  g_sceneMemory.fetch_add(bytes);
}

void RtSceneMemoryShare::remove(uint64_t bytes) noexcept
{
  bytes = std::min(bytes, m_bytes);
  if(bytes == 0)
    return;
  m_bytes -= bytes;
  g_sceneMemory.fetch_sub(bytes);
  // Its own returns are not news to it, those of the others still are.
  if(g_sceneMemoryReturns.fetch_add(1) == m_seen)
    m_seen++;
}

uint64_t RtSceneMemoryShare::total() noexcept
{
  return g_sceneMemory.load();
}

bool RtSceneMemoryShare::othersMadeRoom() const noexcept
{
  return g_sceneMemoryReturns.load() != m_seen;
}

void RtSceneMemoryShare::seen() noexcept
{
  m_seen = g_sceneMemoryReturns.load();
}

SceneTlasDemand collectSceneTlasRequests(const Node& producer)
{
  SceneTlasDemand demand;
  // The nodes whose geometry outputs remain to be followed. The producer is
  // not a consumer of itself, and a cycle is walked once.
  std::vector<const Node*> seen{&producer};
  std::vector<const Node*> todo{&producer};
  while(!todo.empty())
  {
    const Node* node = todo.back();
    todo.pop_back();
    for(const Port* out : node->output)
    {
      if(!out || out->type != Types::Geometry)
        continue;
      for(const Edge* edge : out->edges)
      {
        if(!edge || !edge->sink || edge->sink->type != Types::Geometry)
          continue;
        const Node* next = edge->sink->node;
        if(!next || std::find(seen.begin(), seen.end(), next) != seen.end())
          continue;
        seen.push_back(next);
        todo.push_back(next);

        if(!next->sceneTlasRequest())
          continue;
        const SceneTlasRequest& request = *next->sceneTlasRequest();
        demand.requesters++;
        demand.emitters = demand.emitters || request.emitters;
        if(!request.acceleration_structure)
          continue;
        demand.reader_stages |= request.reader_stages;
        const uint64_t profile = sceneTlasProfile(request);
        if(std::find(demand.profiles.begin(), demand.profiles.end(), profile)
           == demand.profiles.end())
        {
          demand.profiles.push_back(profile);
          demand.requests.push_back(request);
        }
      }
    }
  }

  if(demand.requesters > 0)
  {
    demand.hash = 0x7a5d;
    for(std::size_t i = 0; i < demand.profiles.size(); i++)
    {
      ossia::hash_combine(demand.hash, demand.profiles[i]);
      // A profile-0 request's own shape still sizes its structure.
      ossia::hash_combine(
          demand.hash, uint64_t(std::max(1, demand.requests[i].ray_type_count)));
    }
    ossia::hash_combine(demand.hash, uint64_t(demand.reader_stages));
    if(demand.emitters)
      ossia::hash_combine(demand.hash, uint64_t(0xE317));
    if(demand.hash == 0)
      demand.hash = 1;
  }
  return demand;
}

uint64_t sceneMaterialFeatures(const ossia::material_component& mc) noexcept
{
  uint64_t f = packMaterial(mc).feature_mask;
  if(auto it = mc.properties.find("thin_walled"); it != mc.properties.end())
  {
    // The property's value; one that is not a number or a boolean counts as
    // set by being there.
    const auto on = propertyInteger(it->second);
    if(!on || *on != 0)
      f |= material_feature::thin_walled;
  }
  if(mc.metallic_factor > 0.f || mc.metallic_roughness_texture.valid())
    f |= scene_material_feature::metallic;
  if(materialEmits(mc))
    f |= scene_material_feature::emissive;
  return f;
}

uint64_t sceneMaterialFeatureBit(std::string_view name) noexcept
{
  using namespace material_feature;
  static constexpr std::pair<std::string_view, uint64_t> table[] = {
      {"has_base_color_texture", has_base_color_texture},
      {"has_metal_rough_texture", has_metal_rough_texture},
      {"has_normal_texture", has_normal_texture},
      {"has_emissive_texture", has_emissive_texture},
      {"unlit", unlit},
      {"alpha_non_opaque", alpha_non_opaque},
      {"has_clearcoat", has_clearcoat},
      {"has_sheen", has_sheen},
      {"has_transmission", has_transmission},
      {"has_volume", has_volume},
      {"has_specular", has_specular},
      {"has_iridescence", has_iridescence},
      {"has_anisotropy", has_anisotropy},
      {"has_diffuse_transmission", has_diffuse_transmission},
      {"has_subsurface", has_subsurface},
      {"thin_walled", thin_walled},
      {"alpha_mask", alpha_mask},
      {"alpha_blend", alpha_blend},
      {"double_sided", double_sided},
      {"has_separate_occlusion", has_separate_occlusion},
      {"shadow_caster_disabled", shadow_caster_disabled},
      {"reflection_caster_disabled", reflection_caster_disabled},
      {"metallic", scene_material_feature::metallic},
      {"emissive", scene_material_feature::emissive},
  };
  for(const auto& [n, bit] : table)
    if(n == name)
      return bit;
  return 0;
}

SceneHitGroupRule sceneHitGroupRule(
    std::span<const std::string> with, std::span<const std::string> without) noexcept
{
  SceneHitGroupRule rule;
  rule.present = true;
  const auto add = [&](std::span<const std::string> names, uint64_t& bits) {
    for(const auto& name : names)
    {
      const uint64_t bit = sceneMaterialFeatureBit(name);
      if(bit == 0)
        rule.known = false;
      bits |= bit;
    }
  };
  add(with, rule.with);
  add(without, rule.without);
  return rule;
}

int resolveSceneHitGroup(
    const ossia::material_component* material, std::span<const std::string> groups,
    std::span<const SceneHitGroupRule> rules) noexcept
{
  if(!material || groups.empty())
    return 0;
  const int count = int(groups.size());

  if(auto it = material->properties.find("hit_group_id");
     it != material->properties.end())
    if(const auto id = propertyInteger(it->second); id && *id >= 0 && *id < count)
      return int(*id);

  if(auto it = material->properties.find("hit_group"); it != material->properties.end())
    if(auto* name = it->second.target<std::string>())
      if(const int g = groupNamed(groups, *name); g >= 0)
        return g;

  if(const int g = groupNamed(groups, material->tag); g >= 0)
    return g;

  if(!rules.empty())
  {
    const uint64_t features = sceneMaterialFeatures(*material);
    for(std::size_t i = 0; i < rules.size() && i < groups.size(); i++)
    {
      const auto& rule = rules[i];
      if(rule.present && rule.known && (features & rule.with) == rule.with
         && (features & rule.without) == 0)
        return int(i);
    }
  }

  if(material->alpha == ossia::alpha_mode::mask)
  {
    if(const int g = groupNamed(groups, "alpha_mask"); g >= 0)
      return g;
  }
  else if(material->alpha == ossia::alpha_mode::blend)
  {
    if(const int g = groupNamed(groups, "alpha_blend"); g >= 0)
      return g;
  }
  return 0;
}

uint8_t sceneInstanceMask(
    const ossia::material_component* material, bool deforming) noexcept
{
  uint8_t mask = SceneRtMask::Visible;
  if(deforming)
    mask |= SceneRtMask::Deforming;
  if(!material)
    return mask | SceneRtMask::ShadowCaster | SceneRtMask::ReflectionCaster;

  if(material->shadow_caster)
    mask |= SceneRtMask::ShadowCaster;
  if(material->reflection_caster)
    mask |= SceneRtMask::ReflectionCaster;
  if(material->alpha == ossia::alpha_mode::blend)
    mask |= SceneRtMask::AlphaBlend;
  if(materialEmits(*material))
    mask |= SceneRtMask::Emissive;
  if(auto it = material->properties.find("rt_mask"); it != material->properties.end())
    if(const auto bits = propertyInteger(it->second))
      mask |= uint8_t(*bits) & (SceneRtMask::User0 | SceneRtMask::User1);
  return mask;
}

uint32_t sceneInstanceFlags(const ossia::material_component* material) noexcept
{
  // No facing flag: a triangle whose vertices turn counter-clockwise seen
  // from the ray's origin, in the right-handed space the scene is in, is
  // front facing as it is. (TRIANGLE_FRONT_COUNTERCLOCKWISE, which is
  // TRIANGLE_FLIP_FACING, is named after the left-handed convention it comes
  // from and would make those triangles back facing.)
  uint32_t flags = 0;
  if(!material)
    return flags;
  if(material->double_sided)
    flags |= SceneRtInstanceFlag::FacingCullDisable;
  if(material->alpha != ossia::alpha_mode::opaque_)
    flags |= SceneRtInstanceFlag::ForceNoOpaque;
  return flags;
}

float sceneEmittedLuminance(const ossia::material_component* material) noexcept
{
  if(!material || !(material->emissive_strength > 0.f))
    return 0.f;
  const float l = 0.2126f * std::max(0.f, material->emissive_factor[0])
                  + 0.7152f * std::max(0.f, material->emissive_factor[1])
                  + 0.0722f * std::max(0.f, material->emissive_factor[2]);
  return l > 0.f ? l * material->emissive_strength : 0.f;
}

uint32_t sceneRtDrawMaterialFlags(const ossia::material_component* material) noexcept
{
  if(!material)
    return 0;
  uint32_t flags = 0;
  if(material->double_sided)
    flags |= SceneRtDrawFlag::DoubleSided;
  if(material->alpha == ossia::alpha_mode::mask)
    flags |= SceneRtDrawFlag::AlphaMask;
  else if(material->alpha == ossia::alpha_mode::blend)
    flags |= SceneRtDrawFlag::AlphaBlend;
  return flags;
}
}
