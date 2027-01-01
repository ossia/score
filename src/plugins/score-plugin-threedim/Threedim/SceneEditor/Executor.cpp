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

#include <atomic>
#include <utility>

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
    id = exec_context->ui->register_node(
        std::make_unique<Node>(std::move(mailbox), std::move(keys)));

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
    ticks.fetch_add(1, std::memory_order_relaxed);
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

  //! Whether the process plays is only known here, by its ticks: counted for
  //! the editor. Its interval stopping makes the tick that comes with it the
  //! last one.
  std::atomic<int64_t> ticks{0}, last_tick{0};

  int32_t view_id{score::gfx::invalid_node_index};
  //! Applied to the viewer node at the next tick, where the graph renders.
  score::gfx::FunctionMessage view_setup;

  //! Another set of inputs: another node of the render graph, which reads
  //! the same mailbox. The cables find it again at the next tick.
  void set_node(std::unique_ptr<Node> node)
  {
    const auto previous = id;
    id = exec_context->ui->register_node(std::move(node));
    exec_context->ui->place_node(id, previous);
    exec_context->ui->unregister_node(previous);
  }

  ~scene_editor_exec_node() override
  {
    exec_context->ui->unregister_node(id);
    if(view_id != score::gfx::invalid_node_index)
      exec_context->ui->unregister_node(view_id);
  }

  std::string label() const noexcept override { return "Gfx::SceneEditor_node"; }
};

class scene_editor_process final : public ossia::node_process
{
public:
  using ossia::node_process::node_process;
  void stop() override
  {
    ossia::node_process::stop();
    auto& n = static_cast<scene_editor_exec_node&>(*node);
    n.last_tick.store(
        n.ticks.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
  }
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
  //! Counts what it is told, and what of it reached the node. The graph is
  //! asked for pictures once the first one since the process plays did:
  //! until then the node looks from where it was, or from nowhere.
  int told{}, firstTold{};
  std::shared_ptr<std::atomic<int>> applied = std::make_shared<std::atomic<int>>(0);
  //! The last tick that was seen, and when.
  int64_t tick{};
  QElapsedTimer lastTick;
  //! Turns of the timer since the editor last asked for its picture.
  int unasked{};
  QTimer idle;
};

ProcessExecutorComponent::ProcessExecutorComponent(
    Model& element, const Execution::Context& ctx, QObject* parent)
    : ProcessComponent_T{element, ctx, "sceneEditorComponent", parent}
    , m_mailbox{std::make_shared<SceneMailbox>()}
    , m_view{std::make_unique<View>()}
{
  m_builder.locate = AssetPaths{ctx.doc};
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
  m_ossia_process = std::make_shared<scene_editor_process>(n);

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
    // Turns rather than time: pictures that are long to render are not an
    // editor that stopped asking.
    if(++m_view->unasked > 2)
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

bool ProcessExecutorComponent::running()
{
  // Long enough for the largest audio buffers, short enough for a pause.
  static constexpr int longest_tick_ms = 250;
  auto& v = *m_view;
  auto n = std::dynamic_pointer_cast<scene_editor_exec_node>(this->node);
  if(!n)
    return false;
  const auto tick = n->ticks.load(std::memory_order_relaxed);
  if(tick != std::exchange(v.tick, tick))
    v.lastTick.restart();
  return tick > n->last_tick.load(std::memory_order_relaxed) && v.lastTick.isValid()
         && v.lastTick.elapsed() < longest_tick_ms;
}

QImage ProcessExecutorComponent::render(const ViewRequest& r)
{
  auto& v = *m_view;
  if(!running())
  {
    // Nothing moves the view then, nor what it shows. The next picture is one
    // made once the process plays again.
    v.preview.detach();
    v.idle.stop();
    v.anySent = false;
    return {};
  }
  auto n = std::dynamic_pointer_cast<scene_editor_exec_node>(this->node);
  if(!n || v.node == score::gfx::invalid_node_index || r.pixels.width() < 2
     || r.pixels.height() < 2)
    return {};

  // The camera and the shading, when they changed: applied to the viewer
  // node where the graph renders, at the next tick.
  const bool same = v.anySent && v.sent.camera.eye() == r.camera.eye()
                    && v.sent.camera.target == r.camera.target
                    && v.sent.camera.up() == r.camera.up()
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
    const QVector3D eye = cam.eye(), up = cam.up();
    GeometryViewer::GeometryViewerNode::HostView hv;
    hv.eye = {eye.x(), eye.y(), eye.z()};
    hv.target = {cam.target.x(), cam.target.y(), cam.target.z()};
    hv.up = {up.x(), up.y(), up.z()};
    hv.fov = cam.fov;
    hv.near_plane = cam.nearPlane();
    hv.far_plane = cam.farPlane();
    hv.ortho_height = cam.orthographic ? cam.heightAtTarget() : 0.f;
    hv.cell = r.cell;
    hv.plane_origin = {cam.target.x(), 0.f, cam.target.z()};
    hv.point_size = r.pointSize;
    const bool grid = r.grid;
    v.told++;
    if(!v.anySent)
      v.firstTold = v.told;
    score::gfx::FunctionMessage setup
        = [hv, mode, grid, told = v.told, applied = v.applied](score::gfx::Node& node) {
      auto& viewer = static_cast<GeometryViewer::GeometryViewerNode&>(node);
      viewer.processControl(2, mode);
      viewer.processControl(11, grid);
      viewer.processControl(12, grid);
      viewer.setHostView(hv);
      applied->store(told, std::memory_order_relaxed);
    };
    in_exec([n, setup = std::move(setup), gcq = weak_gc]() mutable {
      std::swap(n->view_setup, setup);
      // One that no tick took: released here.
      if(setup)
        if(auto q = gcq.lock())
          q->enqueue(Execution::gc(std::move(setup)));
    });
  }
  const bool resized = r.pixels != std::exchange(v.sent, r).pixels;
  v.anySent = true;

  if(v.applied->load(std::memory_order_relaxed) < v.firstTold)
    return {};
  v.unasked = 0;
  if(!v.preview.attached())
  {
    auto& gfx = system().doc.plugin<DocumentPlugin>().context;
    v.preview.attach(&gfx, port_index{v.node, 0}, r.pixels);
    v.idle.start();
  }
  else if(resized)
  {
    v.preview.setSize(r.pixels);
  }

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
    //! The new inlets, then the ones they replaced.
    ossia::inlets inls;
    bool swapped{};
    std::vector<int32_t> oldKeys, newKeys;
    std::unique_ptr<Node> gfxNode;

    ~Swap()
    {
      if(swapped)
        for(auto* p : inls)
          delete p;
    }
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
      }
      using namespace std;
      swap(old, inls);
      swapped = true;
      node->set_node(std::move(gfxNode));
    }
  };
  auto swap = std::make_shared<Swap>();
  swap->node = n;
  swap->recabler.node = n;
  swap->recabler.graph = system().execGraph;
  swap->inls = inls;
  swap->oldKeys = m_keys;
  swap->newKeys = keys;
  swap->gfxNode = std::make_unique<Node>(m_mailbox, keys);
  commands.push_back([swap = std::move(swap), gcq = weak_gc]() mutable {
    (*swap)();
    // What it replaced is released here, not there.
    if(auto q = gcq.lock())
      q->enqueue(Execution::gc(std::move(swap)));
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
