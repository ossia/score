#pragma once

#include <halp/controls.hpp>
#include <halp/meta.hpp>
#include <halp/texture.hpp>

#include <Gfx/Graph/RenderList.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <QtGui/private/qrhi_p.h>

#include <cstdint>
#include <memory>

namespace Threedim
{

enum class CubemapFaceFit
{
  Stretch,
  Crop,
  Fit,
};

enum class CubemapPrecision
{
  RGBA8,
  RGBA16F,
};

//! Six 2D textures into one cube map, entirely on the GPU: each face is drawn
//! into its layer of the cube by a full-screen pass, then the mips are built.
//! Image and video producers hand over their own texture, at its own size
//! (single cable + source texture); other producers draw into the input's
//! render target.
class CubemapComposer
{
public:
  halp_meta(name, "Cubemap Composer")
  halp_meta(category, "Visuals/3D")
  halp_meta(c_name, "cubemap_composer")
  halp_meta(description, "Combine six face textures into a cubemap and scene skybox contribution.")
  halp_meta(
      manual_url,
      "https://ossia.io/score-docs/processes/cubemap-composer.html")
  halp_meta(uuid, "a7c3e8f1-5b2d-4a9e-8f3c-1d6e9b4a2c5f")

  template <halp::static_string lit>
  struct face_input : halp::gpu_texture_input<lit>
  {
    halp_flag(single_cable);
    halp_flag(source_texture);
  };

  struct ins
  {
    face_input<"+X"> pos_x;
    face_input<"-X"> neg_x;
    face_input<"+Y"> pos_y;
    face_input<"-Y"> neg_y;
    face_input<"+Z"> pos_z;
    face_input<"-Z"> neg_z;

    // 0: the largest dimension among the connected faces.
    halp::spinbox_i32<"Face size", halp::irange{0, 8192, 0}> face_size;
    halp::enum_t<CubemapFaceFit, "Fit"> fit;
    halp::enum_t<CubemapPrecision, "Precision"> precision;
    // Off: the faces are drawn again only when a face texture, the size or a
    // setting changes. For still images; content drawn into an unchanged
    // texture (a video frame, a shader) is then not picked up.
    halp::toggle<"Live", halp::toggle_setup{.init = true}> live;
  } inputs;

  struct
  {
    halp::gpu_cubemap_output<"Cubemap"> cubemap;
    // Scene-graph route: emits a scene_spec whose environment.skybox_texture
    // points at our cube handle. See CubemapLoader for the same pattern.
    struct
    {
      halp_meta(name, "Scene");
      ossia::scene_spec scene;
      uint8_t dirty{0};
    } scene_out;
  } outputs;

  ~CubemapComposer();

  void operator()() { }

  void init(score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res) { }
  void update(
      score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res,
      score::gfx::Edge* e)
  {
  }
  void release(score::gfx::RenderList& r);
  void runInitialPasses(
      score::gfx::RenderList& renderer, QRhiCommandBuffer& commands,
      QRhiResourceUpdateBatch*& res, score::gfx::Edge& edge);

private:
  const halp::gpu_texture& face(int i) const noexcept;
  bool createCube(score::gfx::RenderList& renderer, int size, QRhiTexture::Format fmt);
  void releaseCube();
  void releasePipeline(score::gfx::RenderList* renderer);
  bool createPipeline(score::gfx::RenderList& renderer);
  void publishScene();
  void clearScene();

  QRhiTexture* m_cube{};
  QRhiTextureRenderTarget* m_faceRT[6]{};
  QRhiRenderPassDescriptor* m_renderPass{};
  QRhiGraphicsPipeline* m_pipeline{};
  QRhiShaderResourceBindings* m_srb[6]{};
  QRhiTexture* m_srbSource[6]{};
  // Mip filtering only for sources that have mips: OpenGL reads a texture
  // without them as incomplete (black) through a mip-filtering sampler.
  QRhiSampler* m_sampler{};
  QRhiSampler* m_samplerMips{};
  QRhiBuffer* m_ubo{};
  quint32 m_uboStride{};

  int m_faceSize{};
  QRhiTexture::Format m_format{QRhiTexture::RGBA8};
  // The size and format the cube or its pipeline could not be made with: not
  // tried, nor reported, again at every frame.
  int m_failedSize{};
  QRhiTexture::Format m_failedFormat{QRhiTexture::RGBA8};

  // What the cube was last drawn from, to skip redraws when not Live.
  struct Drawn
  {
    QRhiTexture* faces[6]{};
    QSize sizes[6]{};
    int fit{-1};
  } m_drawn;

  std::shared_ptr<ossia::scene_state> m_sceneState;
  int64_t m_sceneVersion{0};
  void* m_lastPublishedHandle{};
};

}
