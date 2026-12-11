#pragma once
#include <Gfx/Graph/Node.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <memory>
#include <mutex>

namespace Gfx::SceneEditor
{
/**
 * How the scene gets from the editor to the renderer. The scene is built on
 * the GUI thread whenever the document changes, and is immutable from then
 * on; the render thread picks up the latest one at each frame.
 */
struct SceneMailbox
{
  void set(std::shared_ptr<const ossia::scene_state> s)
  {
    std::lock_guard l{m_mutex};
    m_state = std::move(s);
  }
  std::shared_ptr<const ossia::scene_state> get() const
  {
    std::lock_guard l{m_mutex};
    return m_state;
  }

private:
  mutable std::mutex m_mutex;
  std::shared_ptr<const ossia::scene_state> m_state;
};

//! The node of the render graph: no input, one scene output.
class Node final : public score::gfx::ProcessNode
{
public:
  explicit Node(std::shared_ptr<SceneMailbox> mailbox);
  ~Node() override;

  score::gfx::NodeRenderer* createRenderer(score::gfx::RenderList&) const noexcept override;

  std::shared_ptr<SceneMailbox> mailbox;
};
}
