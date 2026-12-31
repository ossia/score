#pragma once

// Render a library rasterizer against a lit quad, optionally wiring extra inputs.
#include "GfxSceneSource.hpp"
#include "GfxUserLibrary.hpp"
#include "IsfTestCommon.hpp"

#include <Gfx/Graph/GpuResourceRegistry.hpp>
#include <Gfx/Graph/SceneGPUState.hpp>
#include <Gfx/Graph/ScenePreprocessorNode.hpp>

#include <QDir>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <cmath>

#include <algorithm>
#include <array>
#include <cstdint>
#include <numbers>
#include <optional>

using namespace score::test::gfx;

namespace
{
constexpr int kSize = 64;

using scene::cpu_buffer;
using scene::rgba_string;
using score::test::gfx::isf::corpus;

const QString kRasterizers = QStringLiteral("presets/rasterizers/");

QString preset(const char* name)
{
  return library::find(kRasterizers + QLatin1String(name));
}

std::shared_ptr<ossia::texture_source> solidPng(QColor c)
{
  QImage img(16, 16, QImage::Format_RGBA8888);
  img.fill(c);
  return scene::png_source(img);
}

struct SceneOpts
{
  std::array<float, 4> base{0.5f, 0.5f, 0.5f, 1.f};
  bool redTexture = false;
  bool light = false;
  float intensity = 1.f;
  bool castShadow = false;
  // A normal map tilting the normal 53 degrees off the face, with this scale.
  std::optional<float> normalScale;
  // A clear coat whose normal map tilts the same way, with this scale.
  std::optional<float> coatNormalScale;
  // Drawn in the Points Mode, with this point_size.
  std::optional<float> pointSize;
};

ossia::material_component_ptr makeMaterial(const SceneOpts& o)
{
  auto m = std::make_shared<ossia::material_component>();
  m->stable_id = 0x0F1A0001u;
  std::copy(o.base.begin(), o.base.end(), m->base_color_factor);
  m->metallic_factor = 0.f;
  m->roughness_factor = 1.f;
  if(o.redTexture)
    m->base_color_texture.source = solidPng(QColor(255, 0, 0, 255));
  // Tangent-space (0.8, 0, 0.6).
  const QColor tilted(230, 128, 204, 255);
  if(o.normalScale)
  {
    m->normal_texture.source = solidPng(tilted);
    m->normal_scale = *o.normalScale;
  }
  if(o.coatNormalScale)
  {
    m->clearcoat.factor = 1.f;
    m->clearcoat.roughness_factor = 0.5f;
    m->clearcoat.normal_texture.source = solidPng(tilted);
    m->clearcoat.normal_scale = *o.coatNormalScale;
  }
  return m;
}

std::shared_ptr<ossia::scene_state>
makeState(const SceneOpts& o, ossia::gpu_slot_ref lightRef, ossia::gpu_slot_ref xformRef)
{
  constexpr float e = 0.8f;
  auto pos = cpu_buffer(
      {-e, -e, 0, e, -e, 0, e, e, 0, -e, -e, 0, e, e, 0, -e, e, 0},
      ossia::buffer_data::usage::vertex_buffer);
  auto nrm = cpu_buffer(
      {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1},
      ossia::buffer_data::usage::vertex_buffer);
  auto uv = cpu_buffer(
      {0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1}, ossia::buffer_data::usage::vertex_buffer);

  auto mat = makeMaterial(o);

  ossia::mesh_primitive prim;
  prim.vertex_buffers = {pos, nrm, uv};
  auto attr
      = [&](ossia::attribute_semantic s, ossia::vertex_format f, int buf, int stride) {
    ossia::vertex_attribute a;
    a.semantic = s;
    a.format = f;
    a.buffer_index = buf;
    a.byte_stride = stride;
    prim.attributes.push_back(a);
  };
  attr(ossia::attribute_semantic::position, ossia::vertex_format::float3, 0, 12);
  attr(ossia::attribute_semantic::normal, ossia::vertex_format::float3, 1, 12);
  attr(ossia::attribute_semantic::texcoord0, ossia::vertex_format::float2, 2, 8);
  prim.topology = ossia::primitive_topology::triangles;
  prim.vertex_count = 6;
  prim.stable_id = 0x0F1A0002u;
  prim.bounds = {{-e, -e, 0.f}, {e, e, 0.f}};
  prim.material = mat;

  auto mesh = std::make_shared<ossia::mesh_component>();
  mesh->primitives.push_back(std::move(prim));
  mesh->bounds = mesh->primitives[0].bounds;
  mesh->dirty_index = 1;
  auto children = std::make_shared<std::vector<ossia::scene_payload>>();
  children->push_back(ossia::mesh_component_ptr(std::move(mesh)));

  if(o.light && lightRef.size != 0)
  {
    auto lc = std::make_shared<ossia::light_component>();
    lc->type = ossia::light_type::directional;
    lc->intensity = o.intensity;
    lc->shadow.enabled = o.castShadow;
    lc->raw_slot = lightRef;
    lc->stable_id = 0x0F1A0003u;
    lc->dirty_index = 1;

    ossia::scene_transform xf;
    xf.raw_slot = xformRef;
    xf.stable_id = 0x0F1A0004u;

    auto lchildren = std::make_shared<std::vector<ossia::scene_payload>>();
    lchildren->push_back(xf);
    lchildren->push_back(ossia::light_component_ptr(std::move(lc)));
    auto lnode = std::make_shared<ossia::scene_node>();
    lnode->children = std::move(lchildren);
    children->push_back(ossia::scene_node_ptr(std::move(lnode)));
  }

  auto root = std::make_shared<ossia::scene_node>();
  root->children = std::move(children);
  auto roots = std::make_shared<std::vector<ossia::scene_node_ptr>>();
  roots->push_back(std::move(root));

  auto st = std::make_shared<ossia::scene_state>();
  st->roots = std::move(roots);
  st->materials = std::make_shared<std::vector<ossia::material_component_ptr>>(
      std::vector<ossia::material_component_ptr>{mat});
  st->version = 1;
  st->dirty_index = 1;
  return st;
}

struct SceneNode final : score::gfx::ProcessNode
{
  SceneOpts opts;
  SceneNode()
  {
    output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Scene, {}});
  }
  score::gfx::NodeRenderer*
  createRenderer(score::gfx::RenderList&) const noexcept override;
};

// Plays the part of the Light process: owns a RawLight and a RawTransform
// arena slot, uploads a directional light pointing down local -Z (towards the
// quad, which faces +Z), and stamps both refs on the scene it emits.
struct SceneRenderer final : scene::SourceRenderer
{
  const SceneNode& self;
  score::gfx::GpuResourceRegistry::Slot m_light, m_xform;

  explicit SceneRenderer(const SceneNode& n)
      : SourceRenderer{n}
      , self{n}
  {
  }
  void init(score::gfx::RenderList& r, QRhiResourceUpdateBatch& res) override
  {
    ossia::gpu_slot_ref lref, xref;
    if(self.opts.light)
    {
      auto& reg = r.registry();
      m_light = reg.allocate(
          score::gfx::GpuResourceRegistry::Arena::RawLight,
          sizeof(score::gfx::RawLightData));
      m_xform = reg.allocate(
          score::gfx::GpuResourceRegistry::Arena::RawTransform,
          sizeof(score::gfx::RawLocalTransform));
      lref = reg.toOssiaRef(m_light);
      xref = reg.toOssiaRef(m_xform);
      upload(r, res);
    }
    m_scene.state = makeState(self.opts, lref, xref);
    m_initialized = true;
  }
  void upload(score::gfx::RenderList& r, QRhiResourceUpdateBatch& res)
  {
    if(!m_light.valid() || !m_xform.valid())
      return;
    score::gfx::RawLightData raw{};
    raw.color[3] = self.opts.intensity;
    raw.local_direction[3] = 0.f;
    raw.shadow_enabled = self.opts.castShadow ? 1u : 0u;
    raw.transform_slot = m_xform.slot_index;
    r.registry().updateSlot(res, m_light, &raw, sizeof(raw));
    score::gfx::RawLocalTransform xf{};
    r.registry().updateSlot(res, m_xform, &xf, sizeof(xf));
  }
  void update(score::gfx::RenderList& r, QRhiResourceUpdateBatch& res, score::gfx::Edge*)
      override
  {
    upload(r, res);
  }
  void release(score::gfx::RenderList& r) override
  {
    if(m_light.valid())
      r.registry().free(m_light);
    if(m_xform.valid())
      r.registry().free(m_xform);
    SourceRenderer::release(r);
  }
};

score::gfx::NodeRenderer*
SceneNode::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new SceneRenderer{*this};
}

// A node's image inlet for a named INPUT: image-like inputs (and a CSF's
// read-only images) create the node's Image ports in declaration order.
score::gfx::Port* imageInputByName(score::gfx::ISFNode& n, std::string_view name)
{
  std::vector<score::gfx::Port*> images;
  for(auto* p : n.input)
    if(p->type == score::gfx::Types::Image)
      images.push_back(p);
  std::size_t k = 0;
  for(const auto& in : n.descriptor().inputs)
  {
    const auto* csf = ossia::get_if<::isf::csf_image_input>(&in.data);
    const bool image = ossia::get_if<::isf::image_input>(&in.data)
                       || ossia::get_if<::isf::cubemap_input>(&in.data)
                       || ossia::get_if<::isf::texture_input>(&in.data)
                       || (csf && csf->access == "read_only");
    if(!image)
      continue;
    if(in.name == name)
      return k < images.size() ? images[k] : nullptr;
    ++k;
  }
  return nullptr;
}

// A float control by name: float INPUTs create the node's Float ports in
// declaration order.
void setFloat(score::gfx::ISFNode& n, std::string_view name, float v)
{
  std::vector<int> floatPorts;
  for(int i = 0; i < int(n.input.size()); ++i)
    if(n.input[i]->type == score::gfx::Types::Float)
      floatPorts.push_back(i);
  std::size_t k = 0;
  for(const auto& in : n.descriptor().inputs)
  {
    if(!ossia::get_if<::isf::float_input>(&in.data))
      continue;
    if(in.name == name && k < floatPorts.size())
      setControl(n, floatPorts[k], ossia::value{v});
    ++k;
  }
}

// A node built outside the app starts a float control whose DEFAULT is 0 at
// the middle of its range; the app sends the declared default. Send it here
// too, so each preset runs with the values it declares.
void applyZeroDefaults(score::gfx::ISFNode& n)
{
  std::vector<int> floatPorts;
  for(int i = 0; i < int(n.input.size()); ++i)
    if(n.input[i]->type == score::gfx::Types::Float)
      floatPorts.push_back(i);
  std::size_t k = 0;
  for(const auto& in : n.descriptor().inputs)
  {
    if(auto* f = ossia::get_if<::isf::float_input>(&in.data))
    {
      if(k < floatPorts.size() && f->def == 0.)
        setControl(n, floatPorts[k], ossia::value{0.f});
      ++k;
    }
  }
}

struct Probe
{
  bool skipped = false;
  std::string err;
  std::array<uint8_t, 4> center{};
  int lit = 0; // pixels brighter than 8 in any colour channel
};

Probe renderScene(
    score::gfx::GraphicsApi api, const char* vs, const char* fs, SceneOpts opts,
    bool (*wireInputs)(GfxPipeline&, int, std::string&) = nullptr)
{
  Probe out;
  score::test::run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    library::RootGuard root{ctx};
    GfxPipeline p;
    auto node = std::make_unique<SceneNode>();
    node->opts = opts;
    const int hn = p.addNode(std::move(node));
    const int flat = p.addNode(std::make_unique<score::gfx::ScenePreprocessorNode>());
    const int raster = p.addRaster(preset(vs), preset(fs));
    if(hn < 0 || flat < 0 || raster < 0)
    {
      out.err = "chain build failed: " + p.error();
      return;
    }
    p.wire(p.nodeSceneOut(hn, 0), p.nodeSceneIn(flat, 0));
    p.wire(p.nodeGeometryOut(flat, 0), p.geometryIn(raster, 0));
    const int sink = p.addSink({kSize, kSize});
    p.wire(p.imageOut(raster, 0), p.sinkInput(sink));
    if(wireInputs && !wireInputs(p, raster, out.err))
      return;
    if(!p.create(api))
    {
      out.skipped = p.skipped();
      out.err = out.skipped ? std::string{} : p.error();
      return;
    }
    applyZeroDefaults(*p.isf(raster));
    if(opts.pointSize)
    {
      constexpr int modePoints = 1;
      setControl(
          *p.isf(raster), nth_control_input(*p.isf(raster), 0),
          ossia::value{modePoints});
      setFloat(*p.isf(raster), "point_size", *opts.pointSize);
    }
    p.render(5);
    const auto img = p.readback(sink);
    if(!img.valid())
    {
      out.err = "readback failed";
      return;
    }
    out.center = img.at(kSize / 2, kSize / 2);
    for(int y = 0; y < img.height; ++y)
      for(int x = 0; x < img.width; ++x)
      {
        const auto c = img.at(x, y);
        if(std::max({c[0], c[1], c[2]}) > 8)
          ++out.lit;
      }
  });
  return out;
}

bool haveRasterPresets()
{
  return !preset("classic_pbr.frag").isEmpty();
}

std::string noRasterPresets()
{
  return library::skip_reason(kRasterizers + QStringLiteral("classic_pbr.frag"));
}

Probe renderTier(
    score::gfx::GraphicsApi api, const std::string& tier, SceneOpts opts)
{
  return renderScene(
      api, (tier + ".vert").c_str(), (tier + ".frag").c_str(), opts);
}
}
