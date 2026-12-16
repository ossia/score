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

#include <Gfx/Widgets/TexturePreview.hpp>

#include <Threedim/GeometryViewer/Node.hpp>
#include <Threedim/GeometryViewer/Process.hpp>
#include <Threedim/SceneEditor/AssetCache.hpp>
#include <Threedim/SceneEditor/Viewport.hpp>

#include <QElapsedTimer>
#include <QImage>
#include <QTimer>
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

    // The editor's view of what goes out. Nothing renders it until a preview
    // asks for its picture: it costs nothing while the editor is closed.
    auto viewer = std::make_unique<GeometryViewer::GeometryViewerNode>();
    // The lights and cameras are drawn by the editor, as icons one can click.
    viewer->processControl(13, false);
    viewer->setHostView({});
    view_id = exec_context->ui->register_node(std::move(viewer));
  }

  void run(const ossia::token_request& tk, ossia::exec_state_facade st) noexcept override
  {
    gfx_exec_node::run(tk, st);
    if(view_id == score::gfx::invalid_node_index)
      return;
    // The scene goes to the view as it goes to the cables: geometry inlet of
    // the viewer (texture, geometry, camera).
    exec_context->setEdge(
        port_index{id, 0}, port_index{view_id, 1}, Process::CableType::ImmediateGlutton);
    // The camera the editor asked for, if it asked since the last tick.
    if(view_setup)
    {
      score::gfx::Message msg = exec_context->allocateMessage(1);
      msg.node_id = view_id;
      msg.token.date = tk.date;
      msg.token.parent_duration = tk.parent_duration;
      msg.token.sample_rate = st.sampleRate();
      msg.input.push_back(std::move(view_setup));
      view_setup = {};
      exec_context->ui->send_message(std::move(msg));
    }
  }

  int32_t view_id{score::gfx::invalid_node_index};
  //! Applied to the viewer node at the next tick, where the graph renders.
  score::gfx::FunctionMessage view_setup;

  //! Another set of inputs: another node of the render graph, which reads
  //! the same mailbox. The cables find it again at the next tick.
  void set_inputs(std::vector<int32_t> keys)
  {
    exec_context->ui->unregister_node(id);
    id = exec_context->ui->register_node(std::make_unique<Node>(m_mailbox, std::move(keys)));
  }

  std::shared_ptr<SceneMailbox> m_mailbox;

  ~scene_editor_exec_node() override
  {
    exec_context->ui->unregister_node(id);
    if(view_id != score::gfx::invalid_node_index)
      exec_context->ui->unregister_node(view_id);
  }

  std::string label() const noexcept override { return "Gfx::SceneEditor_node"; }
};
}

struct ProcessExecutorComponent::View
{
  //! The view is asked at most this often: the editor repaints at that rate
  //! while the score plays, and each picture it takes is what makes the
  //! running graph render the next one.
  static constexpr int max_fps = 30;

  int32_t node{score::gfx::invalid_node_index};
  Gfx::TexturePreview preview;
  //! What the viewer node was last told, so that it is told only changes.
  ViewRequest sent;
  bool anySent{};
  QElapsedTimer lastAsked;
  QTimer idle;
};

ProcessExecutorComponent::ProcessExecutorComponent(
    Model& element, const Execution::Context& ctx, QObject* parent)
    : ProcessComponent_T{element, ctx, "sceneEditorComponent", parent}
    , m_mailbox{std::make_shared<SceneMailbox>()}
    , m_view{std::make_unique<View>()}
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

  // The editor takes its picture here from now on. An editor that stops
  // asking (closed, hidden) lets go of the preview: the view is then not
  // rendered at all.
  m_view->node = n->view_id;
  m_view->preview.setOnDemand(true);
  m_view->idle.setInterval(1000);
  connect(&m_view->idle, &QTimer::timeout, this, [this] {
    if(m_view->preview.attached() && m_view->lastAsked.elapsed() > 2000)
    {
      m_view->preview.detach();
      m_view->idle.stop();
    }
  });
  element.setLiveView(this);
}

void ProcessExecutorComponent::cleanup()
{
  if(process().liveView() == this)
    process().setLiveView(nullptr);
  m_view->idle.stop();
  m_view->preview.detach();
  ProcessComponent_T::cleanup();
}

QImage ProcessExecutorComponent::render(const ViewRequest& r)
{
  auto& v = *m_view;
  auto n = std::dynamic_pointer_cast<scene_editor_exec_node>(this->node);
  if(!n || v.node == score::gfx::invalid_node_index || r.pixels.width() < 2
     || r.pixels.height() < 2)
    return {};

  v.lastAsked.restart();
  if(!v.preview.attached())
  {
    auto& gfx = system().doc.plugin<DocumentPlugin>().context;
    v.preview.attach(&gfx, port_index{v.node, 0}, r.pixels);
    v.idle.start();
  }
  else if(r.pixels != v.sent.pixels)
  {
    v.preview.setSize(r.pixels);
  }

  // The camera and the shading, when they changed: applied to the viewer
  // node where the graph renders, at the next tick.
  const bool same = v.anySent && v.sent.camera.eye() == r.camera.eye()
                    && v.sent.camera.target == r.camera.target
                    && v.sent.camera.fov == r.camera.fov
                    && v.sent.camera.orthographic == r.camera.orthographic
                    && v.sent.camera.heightAtTarget() == r.camera.heightAtTarget()
                    && v.sent.mode == r.mode && v.sent.grid == r.grid
                    && v.sent.cell == r.cell && v.sent.pointSize == r.pointSize;
  if(!same)
  {
    using GeometryViewer::Mode;
    const int mode = r.mode == ShadingMode::Wireframe ? int(Mode::Wireframe)
                     : r.mode == ShadingMode::Solid   ? int(Mode::Solid)
                                                      : int(Mode::Shaded);
    const ViewCamera& cam = r.camera;
    const QVector3D eye = cam.eye();
    GeometryViewer::GeometryViewerNode::HostView hv;
    hv.eye = {eye.x(), eye.y(), eye.z()};
    hv.target = {cam.target.x(), cam.target.y(), cam.target.z()};
    hv.up = {0.f, 1.f, 0.f};
    hv.fov = cam.fov;
    hv.near_plane = cam.nearPlane();
    hv.far_plane = cam.farPlane();
    hv.ortho_height = cam.orthographic ? cam.heightAtTarget() : 0.f;
    hv.cell = r.cell;
    hv.plane_origin = {cam.target.x(), 0.f, cam.target.z()};
    hv.point_size = r.pointSize;
    const bool grid = r.grid;
    in_exec([n, hv, mode, grid] {
      n->view_setup = [hv, mode, grid](score::gfx::Node& node) {
        auto& viewer = static_cast<GeometryViewer::GeometryViewerNode&>(node);
        viewer.processControl(2, mode);
        viewer.processControl(11, grid);
        viewer.processControl(12, grid);
        viewer.setHostView(hv);
      };
    });
  }
  v.sent = r;
  v.anySent = true;

  // Taking the image asks for the next one. It refers to memory the next
  // readback writes: a copy.
  return v.preview.image().copy();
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
