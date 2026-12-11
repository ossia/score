#include "Node.hpp"

#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>

#include <algorithm>

namespace Gfx::SceneEditor
{
namespace
{
struct Renderer final : score::gfx::NodeRenderer
{
  const Node& m_node;
  ossia::scene_spec m_scene;

  explicit Renderer(const Node& n)
      : score::gfx::NodeRenderer{n}
      , m_node{n}
  {
  }

  void init(score::gfx::RenderList&, QRhiResourceUpdateBatch&) override
  {
    m_initialized = true;
  }
  void release(score::gfx::RenderList&) override
  {
    m_scene = {};
    m_initialized = false;
  }
  void update(score::gfx::RenderList&, QRhiResourceUpdateBatch&, score::gfx::Edge*) override
  {
  }

  void runInitialPasses(
      score::gfx::RenderList& renderer, QRhiCommandBuffer&, QRhiResourceUpdateBatch*&,
      score::gfx::Edge& edge) override
  {
    // The latest scene the editor made. Consumers compare the state pointer
    // and its version, so handing over the same one again costs nothing.
    m_scene.state = m_node.mailbox->get();
    if(!m_scene.state)
      return;
    auto* sink = edge.sink;
    if(!sink || !sink->node)
      return;
    auto rn = sink->node->renderedNodes.find(&renderer);
    if(rn == sink->node->renderedNodes.end())
      return;
    auto it = std::find(sink->node->input.begin(), sink->node->input.end(), sink);
    if(it == sink->node->input.end())
      return;
    rn->second->process(int(it - sink->node->input.begin()), m_scene, edge.source);
  }

  void runRenderPass(score::gfx::RenderList&, QRhiCommandBuffer&, score::gfx::Edge&) override
  {
  }
  void removeOutputPass(score::gfx::RenderList&, score::gfx::Edge&) override { }
};
}

Node::Node(std::shared_ptr<SceneMailbox> mb)
    : mailbox{std::move(mb)}
{
  output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Scene, {}});
}

Node::~Node() = default;

score::gfx::NodeRenderer* Node::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new Renderer{*this};
}
}
