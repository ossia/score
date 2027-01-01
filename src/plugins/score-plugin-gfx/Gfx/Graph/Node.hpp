#pragma once
#include <memory>
#include <Gfx/Graph/CommonUBOs.hpp>
#include <Gfx/Graph/Mesh.hpp>
#include <Gfx/Graph/RenderState.hpp>
#include <Gfx/Graph/SceneTlasRequest.hpp>
#include <Gfx/Graph/Uniforms.hpp>
#include <Gfx/Graph/Utils.hpp>

#include <ossia/dataflow/geometry_port.hpp>
#include <ossia/dataflow/nodes/media.hpp>
#include <ossia/dataflow/texture_port.hpp>
#include <ossia/dataflow/token_request.hpp>
#include <ossia/detail/flat_map.hpp>
#include <ossia/detail/variant.hpp>
#include <ossia/network/value/value.hpp>

#include <score_plugin_gfx_export.h>

#include <boost/version.hpp>

#include <algorithm>
#include <vector>

namespace score::gfx
{
struct PreviewTap;
}

namespace score::gfx
{
class RenderList;
struct Graph;
class GenericNodeRenderer;
class NodeRenderer;
using FunctionMessage = std::function<void(score::gfx::Node&)>;
#if BOOST_VERSION < 107900
#define a <::BOOST_VERSION>
#include a
#error Boost version not supported anymore
#endif
using gfx_input = ossia::variant<
    ossia::monostate, ossia::value, ossia::audio_vector, ossia::render_target_spec,
    ossia::transform3d, FunctionMessage, ossia::buffer_spec>;

/**
 * @brief Messages sent from the execution thread to the rendering thread
 *
 * The input is the array of controls of the execution node.
 */
struct Timings
{
  ossia::time_value date{};
  ossia::time_value parent_duration{};
  //! The engine's audio rate (SAMPLERATE); 0 when the sender does not know it,
  //! which keeps the last one.
  double sample_rate{};
};

struct Message
{
  int32_t node_id{};
  Timings token{};
  std::vector<gfx_input> input;
  //! The execution tick that sent it. A parallel execution sends a node's
  //! messages from whichever thread ran it, and the queue keeps the order of
  //! each thread only: the receiver applies them by tick.
  uint64_t tick{};
};

struct RenderTargetSpecs
{
  QSize size;

  QRhiTexture::Format format = QRhiTexture::Format ::RGBA8;

  QRhiSampler::Filter mag_filter = QRhiSampler::Linear;
  QRhiSampler::Filter min_filter = QRhiSampler::Linear;
  QRhiSampler::Filter mipmap_mode = QRhiSampler::None;

  QRhiSampler::AddressMode address_u = QRhiSampler::Repeat;
  QRhiSampler::AddressMode address_v = QRhiSampler::Repeat;
  QRhiSampler::AddressMode address_w = QRhiSampler::Repeat;

  // Whether the inlet set the filters, the address modes, the mipmap mode.
  // A field it did not set is the shader's, when its JSON declares one
  // (resolveSamplerFields, shader board U34).
  bool filter_set{};
  bool address_set{};
  bool mipmap_set{};
};

//! A sampler field of a render_target_spec that its inlet leaves unset: the
//! value one past the last of the 2-bit texture_filter / texture_address_mode
//! fields, which no setting uses.
inline constexpr int unsetSamplerField = 3;
inline bool isUnsetSamplerField(auto v) noexcept
{
  return (unsigned(v) & 3u) == unsigned(unsetSamplerField);
}

//! The render-target specs of an inlet, sampler fields it leaves unset
//! marked so.
SCORE_PLUGIN_GFX_EXPORT
RenderTargetSpecs toRenderTargetSpecs(const ossia::render_target_spec& in) noexcept;

//! Fills the sampler fields `spec` leaves unset from the shader's JSON, when
//! it declares a sampler: as makeSampler() reads it, its defaults included.
SCORE_PLUGIN_GFX_EXPORT
void resolveSamplerFields(RenderTargetSpecs& spec, const isf::sampler_config& cfg) noexcept;

/**
 * @brief Root data model for visual nodes.
 */
class SCORE_PLUGIN_GFX_EXPORT Node : public QObject
{
public:
  explicit Node();
  virtual ~Node();

  Node(const Node&) = delete;
  Node(Node&&) = delete;
  Node& operator=(const Node&) = delete;
  Node& operator=(Node&&) = delete;

  /**
   * @brief Create a renderer in a given context for this node.
   */
  virtual NodeRenderer* createRenderer(RenderList& r) const noexcept = 0;

  /**
   * @brief Whenever render nodes are added / removed
   */
  virtual void renderedNodesChanged();

  /**
   * @brief Process a message from the execution engine
   */
  virtual void process(Message&& msg);
  virtual void update();

  /**
   * @brief Input ports of that node.
   */
  std::vector<Port*> input;
  /**
   * @brief Output ports of that node.
   *
   * Most of the time there will be a single image output.
   */
  ossia::small_pod_vector<Port*, 1> output;

  /**
   * @brief Map associating each RenderList to a Renderer for this model.
   */
  ossia::flat_map<RenderList*, score::gfx::NodeRenderer*> renderedNodes;

  /**
   * @brief Previews of the outputs of this node, read back by a render list
   *        of the patch that renders it. See PreviewTap.
   */
  std::vector<std::shared_ptr<PreviewTap>> previewTaps;

  /**
   * @brief Render target info
   * 
   * Each texture inlet will have a matching spec
   */
  ossia::flat_map<int32_t, ossia::render_target_spec> renderTargetSpecs;

  /**
   * @brief Used to notify a material change from the model to the renderers.
   */
  void materialChange() noexcept
  {
    materialChanged.fetch_add(1, std::memory_order_release);
  }
  bool hasMaterialChanged(int64_t& renderer) const noexcept
  {
    int64_t res = materialChanged.load(std::memory_order_acquire);
    if(renderer != res)
    {
      renderer = res;
      return true;
    }
    return false;
  }
  std::atomic_int64_t materialChanged{0};

  /**
   * @brief Used to notify a render target (texture inlet) change from the model to the renderers.
   */
  void renderTargetChange() noexcept
  {
    renderTargetSpecChanged.fetch_add(1, std::memory_order_release);
  }
  bool hasRenderTargetChanged(int64_t& renderer) const noexcept
  {
    int64_t res = renderTargetSpecChanged.load(std::memory_order_acquire);
    if(renderer != res)
    {
      renderer = res;
      return true;
    }
    return false;
  }
  std::atomic_int64_t renderTargetSpecChanged{-1};

  int32_t nodeId = score::gfx::invalid_node_index;

  //! Where this node comes among those that feed the same input: the order
  //! layers are drawn in, and scenes merged in. The nodes are in the order
  //! they were made, but for those GfxContext::place_node() moves.
  double order{};
  bool requiresDepth{};

  /**
   * @brief What this node needs of a Scene Preprocessor upstream of its
   * geometry input in order to trace rays; none for most nodes.
   *
   * A preprocessor builds acceleration structures only when a node
   * downstream of it has one (SceneTlasRequest.hpp). Set when the node is
   * created, or when its shader changes, on the thread that edits the graph.
   */
  const std::optional<SceneTlasRequest>& sceneTlasRequest() const noexcept
  {
    return m_sceneTlasRequest;
  }
  void setSceneTlasRequest(std::optional<SceneTlasRequest> request);

  /**
   * @brief Whether a given port has a user-specified render target size.
   *
   * Returns true only if the user explicitly set a size via render_target_spec.
   * Used by backward size propagation to decide whether to inherit
   * the downstream render target size.
   */
  bool hasExplicitRenderTargetSize(int32_t port) const noexcept
  {
    auto it = renderTargetSpecs.find(port);
    return it != renderTargetSpecs.end() && it->second.size.has_value();
  }

  /**
   * @brief Whether the user set a size or a format on a texture inlet.
   *
   * A format other than RGBA8 counts as set even without format_set.
   */
  bool hasExplicitRenderTargetSpecs(int32_t port) const noexcept
  {
    auto it = renderTargetSpecs.find(port);
    return it != renderTargetSpecs.end()
           && (it->second.size.has_value() || it->second.format_set
               || it->second.format != ossia::texture_format::RGBA8);
  }

  QSize resolveRenderTargetSize(int32_t port, RenderList& renderer) const noexcept;
  RenderTargetSpecs
  resolveRenderTargetSpecs(int32_t port, RenderList& renderer) const noexcept;

  //! What the node's own declarations add to the render target of input @p
  //! port, applied last by resolveRenderTargetSpecs: an ISF input whose JSON
  //! declares a MIPMAP_MODE gets a mip chain (shader board U37).
  virtual void adjustRenderTargetSpecs(int32_t port, RenderTargetSpecs& spec) const noexcept;

  /**
   * @brief What the first texture input asks to be rendered into.
   *
   * For an output node with no surface of its own -- no window, no encoder,
   * nothing that fixes a resolution -- this is the only thing in the graph
   * that says what size and format to render at. Available before any
   * RenderList exists, which is when such a node has to build its device.
   *
   * Empty when no texture input carries a spec; `size` is invalid when the
   * input names a format but no size.
   */
  std::optional<RenderTargetSpecs> firstInputRenderTargetSpecs() const noexcept;

  void process(int32_t port, const ossia::render_target_spec& v);

private:
  std::optional<SceneTlasRequest> m_sceneTlasRequest;
};

/**
 * @brief Common base class for nodes that map to score processes.
 */
class SCORE_PLUGIN_GFX_EXPORT ProcessNode : public Node
{
public:
  using Node::Node;

  /**
   * @brief Every node matching with a score process will have such an UBO.
   *
   * It has useful information, such as timing, sample rate, mouse position etc.
   */
  ProcessUBO standardUBO{};

  void process(Message&& msg) override;
  virtual void process(Timings tk);
  virtual void process(int32_t port, const ossia::value& v);
  virtual void process(int32_t port, const ossia::audio_vector& v);
  // virtual void process(int32_t port, const ossia::geometry_spec& v);
  virtual void process(int32_t port, const ossia::transform3d& v);
  void process(int32_t port, ossia::monostate) const noexcept { }
  virtual void process(int32_t port, const FunctionMessage&);
  virtual void process(int32_t port, const ossia::buffer_spec&);
  using Node::process;

  //! Values of the EVENT inputs: 1 for the frame they fire in, else 0.
  std::vector<int*> m_event_ports;

  //! Resets the event inputs, once the frame's material has been staged.
  //! Whether any had fired: the material must then be uploaded again, else
  //! the GPU keeps the 1.
  [[nodiscard]] bool resetEventPortsAfterFrame() noexcept
  {
    bool fired = false;
    for(int* p : m_event_ports)
    {
      if(p && *p != 0)
      {
        *p = 0;
        fired = true;
      }
    }
    return fired;
  }

protected:
  //! Fires the event input `port` on an impulse, which the generic port
  //! writer ignores. False when `v` is no impulse or `port` no event input.
  bool fireEventPort(int32_t port, const ossia::value& v) noexcept
  {
    if(!v.target<ossia::impulse>() || port < 0 || port >= int(this->input.size()))
      return false;
    auto* data = static_cast<int*>(this->input[port]->value);
    if(std::find(m_event_ports.begin(), m_event_ports.end(), data)
       == m_event_ports.end())
      return false;
    *data = 1;
    this->materialChange();
    return true;
  }
};

/**
 * @brief Common base class for most single-pass, simple nodes.
 */
class SCORE_PLUGIN_GFX_EXPORT NodeModel : public score::gfx::ProcessNode
{
public:
  explicit NodeModel();
  virtual ~NodeModel();

  virtual score::gfx::NodeRenderer*
  createRenderer(RenderList& r) const noexcept override;

protected:
  std::unique_ptr<char[]> m_materialData;

  friend class GenericNodeRenderer;
};
}

// QDebug operator<<(QDebug, const score::gfx::gfx_input&);
QDebug operator<<(QDebug, const std::vector<score::gfx::gfx_input>&);
