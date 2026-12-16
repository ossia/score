#include "Node.hpp"

#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>

#include <algorithm>
#include <utility>
#include <vector>

namespace Gfx::SceneEditor
{
namespace
{
struct Renderer final : score::gfx::NodeRenderer
{
  const Node& m_node;
  ossia::scene_spec m_scene;

  // What m_scene was made from: the built scene, and each scene of each
  // input with its version (producers may change a scene in place).
  using Source = std::pair<const void*, int64_t>;
  std::shared_ptr<const BuiltScene> m_built;
  std::vector<Source> m_sources;

  // What the inputs hold now: filled at each frame, in the memory of the
  // last one.
  std::vector<InputContent> m_contents;
  std::vector<Source> m_current;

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
    m_built = {};
    m_sources.clear();
    m_contents.clear();
    m_initialized = false;
  }
  void update(score::gfx::RenderList&, QRhiResourceUpdateBatch&, score::gfx::Edge*) override
  {
    compose();
  }

  // The latest scene the editor made, with what the inputs hold now under
  // their nodes. Made again only when one of them is another scene, so that
  // consumers, which compare the state pointer and its version, are handed
  // the same one for as long as nothing changed.
  void compose()
  {
    auto built = m_node.mailbox->get();
    if(!built || !built->state)
    {
      m_scene = {};
      m_built = {};
      m_sources.clear();
      m_contents.clear();
      return;
    }

    m_contents.resize(m_node.inputKeys.size());
    m_current.clear();
    for(std::size_t port = 0; port < m_node.inputKeys.size(); port++)
    {
      auto& content = m_contents[port];
      content.node = m_node.inputKeys[port];
      content.scenes.clear();
      this->forEachSceneOnPort(int32_t(port), [&](const ossia::scene_spec& s) {
        content.scenes.push_back(s.state);
        m_current.emplace_back(s.state.get(), s.state->version);
      });
      // Between two inputs, so that a scene moving from one inlet to the
      // next is not taken for no change.
      m_current.emplace_back(nullptr, int64_t(port));
    }

    if(built == m_built && m_current == m_sources && m_scene.state)
      return;
    m_scene.state = graft(*built, m_contents);
    m_built = std::move(built);
    std::swap(m_sources, m_current);
  }

  void runInitialPasses(
      score::gfx::RenderList& renderer, QRhiCommandBuffer&, QRhiResourceUpdateBatch*&,
      score::gfx::Edge& edge) override
  {
    // Consumers compare the state pointer and its version, so handing over
    // the same one again costs nothing.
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

Node::Node(std::shared_ptr<SceneMailbox> mb, std::vector<int32_t> keys)
    : mailbox{std::move(mb)}
    , inputKeys{std::move(keys)}
{
  for(std::size_t i = 0; i < inputKeys.size(); i++)
    input.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Scene, {}});
  output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Scene, {}});
}

Node::~Node() = default;

score::gfx::NodeRenderer* Node::createRenderer(score::gfx::RenderList&) const noexcept
{
  return new Renderer{*this};
}
}
