#pragma once
#include <Gfx/Graph/Node.hpp>

#include <Threedim/SceneEditor/SceneGraft.hpp>

#include <ossia/dataflow/geometry_port.hpp>
#include <ossia/detail/triple_buffer.hpp>

#include <memory>
#include <vector>

namespace Gfx::SceneEditor
{
/**
 * How the scene gets from the editor to the renderer. The scene is built on
 * the GUI thread whenever the document changes, and is immutable from then
 * on; the render thread picks up the latest one at each frame.
 */
struct SceneMailbox
{
  //! A scene without Input nodes.
  void set(std::shared_ptr<const ossia::scene_state> s)
  {
    set(BuiltScene{.state = std::move(s), .inputs = {}});
  }
  void set(BuiltScene s)
  {
    m_built.produce(std::make_shared<const BuiltScene>(std::move(s)));
    // What the renderer is done with, or never took, is freed here.
    m_built.write_buffer().reset();
  }
  //! Render thread: the latest one, whichever renderer asks and however often.
  //! Null until a scene was set.
  std::shared_ptr<const BuiltScene> get()
  {
    m_built.consume();
    return m_built.read_buffer();
  }

private:
  ossia::triple_buffer<std::shared_ptr<const BuiltScene>> m_built;
};

/**
 * The node of the render graph: one scene input per Input node of the
 * document, one scene output. What an input receives (scenes, or geometries,
 * which arrive as scenes of one mesh) goes out under its Input node.
 */
class Node final : public score::gfx::ProcessNode
{
public:
  //! inputKeys: the ids of the Input nodes, in the order of the inlets.
  explicit Node(std::shared_ptr<SceneMailbox> mailbox, std::vector<int32_t> inputKeys = {});
  ~Node() override;

  score::gfx::NodeRenderer* createRenderer(score::gfx::RenderList&) const noexcept override;

  std::shared_ptr<SceneMailbox> mailbox;
  const std::vector<int32_t> inputKeys;
};
}
