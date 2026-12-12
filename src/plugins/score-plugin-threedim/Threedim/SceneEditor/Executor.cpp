#include "Executor.hpp"

#include <Process/ExecutionContext.hpp>

#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/GfxContext.hpp>
#include <Gfx/GfxExecNode.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/tools/FilePath.hpp>

#include <Threedim/SceneEditor/AssetCache.hpp>
#include <Threedim/SceneEditor/Node.hpp>
#include <Threedim/SceneEditor/Process.hpp>

namespace Gfx::SceneEditor
{
namespace
{
class scene_editor_exec_node final : public gfx_exec_node
{
public:
  explicit scene_editor_exec_node(GfxExecutionAction& ctx)
      : gfx_exec_node{ctx}
  {
  }

  void init(std::shared_ptr<SceneMailbox> mailbox)
  {
    id = exec_context->ui->register_node(std::make_unique<Node>(std::move(mailbox)));
  }

  ~scene_editor_exec_node() override { exec_context->ui->unregister_node(id); }

  std::string label() const noexcept override { return "Gfx::SceneEditor_node"; }
};
}

ProcessExecutorComponent::ProcessExecutorComponent(
    Model& element, const Execution::Context& ctx, QObject* parent)
    : ProcessComponent_T{element, ctx, "sceneEditorComponent", parent}
    , m_mailbox{std::make_shared<SceneMailbox>()}
{
  m_builder.locate = [&doc = ctx.doc](const QString& stored) {
    return score::locateFilePath(stored, doc);
  };
  // The scene as it is now, then every edit while the score plays.
  publish(element);
  connect(&element, &Model::sceneChanged, this, [this, &element] { publish(element); });
  // An asset that finishes loading while the score plays joins the scene.
  connect(&AssetCache::instance(), &AssetCache::changed, this, [this, &element] {
    publish(element);
  });

  auto n = ossia::make_node<scene_editor_exec_node>(
      *ctx.execState, ctx.doc.plugin<DocumentPlugin>().exec);
  n->add_geometry_out();
  n->init(m_mailbox);

  this->node = n;
  m_ossia_process = std::make_shared<ossia::node_process>(n);
}

ProcessExecutorComponent::~ProcessExecutorComponent() = default;

void ProcessExecutorComponent::publish(const Model& element)
{
  m_mailbox->set(m_builder.build(element.scene()));
}
}
