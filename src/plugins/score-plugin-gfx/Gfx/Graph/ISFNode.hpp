#pragma once
#include <Gfx/Graph/Mesh.hpp>
#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/RenderList.hpp>

#include <isf.hpp>

#include <score_plugin_gfx_export.h>

#include <atomic>
#include <functional>
#include <limits>
#include <list>
#include <span>
#include <string>
#include <vector>
#include <mutex>
#include <memory>
namespace score::gfx
{
//! A width or height expression can give NaN (sqrt(-1), an interrupted loop)
//! or a value below one pixel or past int: the default size is kept then.
inline bool is_texture_dimension(double v) noexcept
{
  return v >= 1. && v <= double(std::numeric_limits<int>::max());
}

struct SinglePassISFNode;
struct RenderedISFNode;
struct isf_input_port_vis;
/**
 * @brief Data model for Interactive Shader Format filters.
 *
 * See https://isf.video
 */
//! Size expressions (pass and OUTPUTS WIDTH / HEIGHT) ISFNode has compiled,
//! process-wide. For tests: each is compiled once per node, then evaluated.
SCORE_PLUGIN_GFX_TEST_EXPORT std::atomic<uint64_t>& sizeExpressionCompilations() noexcept;

class SCORE_PLUGIN_GFX_EXPORT ISFNode : public score::gfx::ProcessNode
{
public:
  ISFNode(const isf::descriptor& desc, const QString& vert, const QString& frag);
  ISFNode(const isf::descriptor& desc, const QString& comp);

  virtual ~ISFNode();
  QSize computeTextureSize(
      const isf::pass& pass, QSize origSize,
      std::span<const Sampler> inputSamplers = {});

  score::gfx::NodeRenderer* createRenderer(RenderList& r) const noexcept override;

  const isf::descriptor& descriptor() const noexcept { return m_descriptor; }

  //! An image input whose JSON declares a MIPMAP_MODE samples a mip chain:
  //! the render target the upstream draws into gets one (shader board U37).
  void adjustRenderTargetSpecs(int32_t port, RenderTargetSpecs& spec) const noexcept override;

  // A raw raster whose shader reads the `camera` block gets one extra Scene
  // input, after every INPUTS port: a Camera wired there fills that block.
  static bool hasCameraInput(const isf::descriptor& desc) noexcept;
  int cameraInput() const noexcept { return m_cameraInput; }
  void process(Message&& msg) override;
  //! An event input fires for one frame on true -- and on an impulse, which
  //! the generic port writer ignores: a cable or a message could not fire it.
  void process(int32_t port, const ossia::value& v) override;
  using ProcessNode::process;
  friend SinglePassISFNode;
  friend RenderedISFNode;
  friend isf_input_port_vis;

  isf::descriptor m_descriptor;

  // Texture format: 1 row = 1 channel of N samples
  std::list<AudioTexture> m_audio_textures;
  std::unique_ptr<char[]> m_material_data;

  QString m_vertexS;
  QString m_fragmentS;
  QString m_computeS;

  // The file the shader was read from, when whoever made the node knows it.
  // A ray tracing pipeline looks there for its stages compiled ahead of time
  // (Gfx/Graph/rt/RtShaderCompiler.hpp); nothing else reads it.
  QString m_shaderFile;

  //! Told why this node renders nothing, and "" when it renders again. Called
  //! where the node is rendered, only when the text changes; set before the
  //! node joins a graph.
  std::function<void(const std::string&)> onRefusal;
  void reportRefusal(const std::string& why);
  std::string m_reportedRefusal;

  int m_cameraInput{-1};

  // The size expressions computeTextureSize has compiled, by their WIDTH and
  // HEIGHT text: compiled once, then given the current values and evaluated.
  struct SizeExpressions;
  std::mutex m_sizeExpressionsMutex;
  std::vector<std::unique_ptr<SizeExpressions>> m_sizeExpressions;

  int m_materialSize{};
  // Bytes of m_material_data the shader's material UBO actually covers. USER
  // dispatch ports are appended past this: their values are read on the CPU to
  // size the dispatch, and no generated shader declares them.
  int m_materialUBOSize{};
};
}
