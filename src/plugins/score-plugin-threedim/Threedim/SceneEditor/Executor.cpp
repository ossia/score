#include "Executor.hpp"

#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ExecutionTransaction.hpp>

#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/GfxContext.hpp>
#include <Gfx/GfxExecNode.hpp>

#include <ossia/dataflow/graph_edge_helpers.hpp>
#include <ossia/dataflow/port.hpp>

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

  void init(std::shared_ptr<SceneMailbox> mailbox, std::vector<int32_t> keys)
  {
    m_mailbox = std::move(mailbox);
    id = exec_context->ui->register_node(std::make_unique<Node>(m_mailbox, std::move(keys)));
  }

  //! Another set of inputs: another node of the render graph, which reads
  //! the same mailbox. The cables find it again at the next tick.
  void set_inputs(std::vector<int32_t> keys)
  {
    exec_context->ui->unregister_node(id);
    id = exec_context->ui->register_node(std::make_unique<Node>(m_mailbox, std::move(keys)));
  }

  std::shared_ptr<SceneMailbox> m_mailbox;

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
  // One inlet per Input node, in the order of the inlets of the process.
  m_keys = element.scene().inputs();
  for(std::size_t i = 0; i < m_keys.size(); i++)
    n->add_geometry();
  n->add_geometry_out();
  n->init(m_mailbox, m_keys);

  this->node = n;
  m_ossia_process = std::make_shared<ossia::node_process>(n);

  m_oldInlets = element.inlets();
  m_oldOutlets = element.outlets();
  connect(
      &element, &Process::ProcessModel::inletsChanged, this,
      &ProcessExecutorComponent::on_inletsChanged, Qt::DirectConnection);
}

void ProcessExecutorComponent::on_inletsChanged()
{
  auto& element = this->process();
  auto n = std::dynamic_pointer_cast<scene_editor_exec_node>(this->node);
  if(!n)
    return;
  auto keys = element.scene().inputs();
  // The model's inlets are those of the Input nodes; anything else is a
  // model in the middle of being changed.
  if(keys.size() != element.inlets().size())
    return;

  auto& setup = system().setup;
  Execution::Transaction commands{system()};

  // 0. The previous ports leave the tables of the execution.
  setup.unregister_node_soft(m_oldInlets, m_oldOutlets, node, commands);

  // 1. The new inlets, made here; the execution thread only swaps them in.
  // An inlet that stays (same Input node) takes the cables of the one it
  // replaces, wherever it is in the list now; the others lose theirs.
  ossia::inlets inls;
  for(std::size_t i = 0; i < keys.size(); i++)
    inls.push_back(new ossia::geometry_inlet);

  struct Swap
  {
    std::shared_ptr<scene_editor_exec_node> node;
    ossia::recabler recabler;
    ossia::inlets inls;
    std::vector<int32_t> oldKeys, newKeys;
    void operator()()
    {
      auto& old = node->root_inputs();
      for(std::size_t k = 0; k < old.size(); k++)
      {
        auto it = k < oldKeys.size()
                      ? std::find(newKeys.begin(), newKeys.end(), oldKeys[k])
                      : newKeys.end();
        if(it != newKeys.end())
          recabler.copy_port(old[k], inls[std::size_t(it - newKeys.begin())]);
        else
          recabler.clear_cables(*old[k]);
        delete old[k];
      }
      old.clear();
      using namespace std;
      swap(node->root_inputs(), inls);
      node->set_inputs(newKeys);
    }
  };
  commands.push_back(
      [s = std::make_shared<Swap>(Swap{
           n, ossia::recabler{n, system().execGraph, {}, {}}, inls, m_keys, keys})] {
    (*s)();
  });

  // 2. The ports as they are now join the tables.
  for(std::size_t i = 0; i < inls.size(); i++)
    setup.register_inlet(*element.inlets()[i], inls[i], node, commands);
  const auto& outs = n->root_outputs();
  for(std::size_t i = 0; i < outs.size() && i < element.outlets().size(); i++)
    setup.register_outlet(*element.outlets()[i], outs[i], node, commands);

  commands.run_all();

  m_oldInlets = element.inlets();
  m_oldOutlets = element.outlets();
  m_keys = std::move(keys);
}

ProcessExecutorComponent::~ProcessExecutorComponent() = default;

void ProcessExecutorComponent::publish(const Model& element)
{
  m_mailbox->set(m_builder.buildWithInputs(element.scene()));
}
}
