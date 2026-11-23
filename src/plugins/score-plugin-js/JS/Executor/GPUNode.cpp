#include "GPUNode.hpp"
#include <JS/Executor/ExecutionHelpers.hpp>
#include <JS/JSProcessMetadata.hpp>

#if defined(SCORE_HAS_GPU_JS)
#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/NodeRenderer.hpp>
#include <Gfx/Graph/RenderList.hpp>
#include <Gfx/Graph/RenderState.hpp>
#include <Gfx/Graph/Window.hpp>
#include <JS/Qml/DeviceContext.hpp>
#include <JS/Qml/ExecutionEditor.hpp>
#include <JS/Qml/QmlObjects.hpp>
#include <JS/Qml/ScriptableNames.hpp>
#include <LocalTree/LocalTreeDocumentPlugin.hpp>
#include <JS/Qml/QmlRhiObjects.hpp>
#include <JS/Qml/Utils.hpp>
#include <JS/ThreadLocalQmlEngine.hpp>

#include <score/gfx/Vulkan.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/small_vector.hpp>

#include <ossia-qt/js_utilities.hpp>
#include <ossia-qt/qml_engine_functions.hpp>

#include <boost/unordered/concurrent_flat_map.hpp>

#include <QKeyEvent>
#include <QMouseEvent>
#include <QQmlComponent>
#include <JS/Executor/ExecTree.hpp>

#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickGraphicsDevice>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickWindow>

#include <private/qquickrendercontrol_p.h>
#include <private/qquickwindow_p.h>
#include <private/qsgcontext_p.h>
#include <private/qsgdefaultrendercontext_p.h>

#include <algorithm>
#include <set>
#include <mutex>
#include <utility>
#include <JS/Qml/VariantToJs.hpp>
namespace JS
{
namespace
{
// The output window stands in for the offscreen QQuickWindow where Qt Quick
// needs a real one: keyboard focus, cursor shape, shortcuts, input method.
//
// While the scene itself is worked on it must not: Qt Quick takes the device
// pixel ratio from the render window when there is one
// (QQuickWindow::effectiveDevicePixelRatio; neither QQuickWindow nor
// QQuickRenderControl can override it), while the scene is laid out in
// render-size units that map 1:1 to the pixels of a render-size texture,
// whatever screen the output window is on. Without a render window the ratio
// is the render target's, set to 1. The scene is worked on when the script is
// loaded, when its messages and its tick run, and when it is polished,
// synchronized and rendered: everything but the delivery of input, which
// needs the window for focus and the cursor.
//
// The scope is the calling thread's: with SCORE_THREADED_GFX the scene is
// worked on in the render thread while the GUI thread asks for the window
// to match a shortcut or to set a cursor.
class WindowRenderControl final : public QQuickRenderControl
{
public:
  explicit WindowRenderControl(QWindow* window)
      : m_window{window}
  {
  }

  QWindow* renderWindow(QPoint* offset) override
  {
    if(offset)
      *offset = {};
    if(t_sceneWork == this)
      return nullptr;
    return m_window.data();
  }

  struct SceneScope
  {
    explicit SceneScope(QQuickRenderControl* rc)
        : previous{std::exchange(t_sceneWork, rc)}
    {
    }
    ~SceneScope() { t_sceneWork = previous; }
    SceneScope(const SceneScope&) = delete;
    SceneScope& operator=(const SceneScope&) = delete;
    const QQuickRenderControl* previous;
  };

private:
  QPointer<QWindow> m_window;
  static inline thread_local const QQuickRenderControl* t_sceneWork{};
};
}

class GpuRenderer;
struct GpuNode : score::gfx::NodeModel
{
public:
  explicit GpuNode(
      QObject* uiContext, JS::JSState&& st, const QString& root, const QString& source,
      const ossia::inlets& ins, const ossia::outlets& outs);
  virtual ~GpuNode();

  score::gfx::NodeRenderer*
  createRenderer(score::gfx::RenderList& r) const noexcept override;

  using score::gfx::NodeModel::process;
  void process(score::gfx::Message&& msg) override;

  QPointer<QObject> m_uiContext;
  JS::JSState m_modelState;
  QString m_root;
  QString source;
  std::atomic_int64_t sourceIndex{};

  score::gfx::Message m_lastState;
  std::function<void(QVariant)> m_messageToUi;
  std::shared_ptr<GpuValueQueue> m_valueMessages;

  //! What Editor.locateFilePath resolves against. Set on the UI thread before
  //! the node is registered, read on the render thread afterwards.
  score::PathRoots m_pathRoots;
  ExecutionEditor::Forward m_forwardEdit;

  //! Names published under score:/controls, triggers and conditions, read by
  //! the render threads. m_namesKeepAlive, which only the UI thread touches,
  //! owns the current snapshot and those that a runtime still reads: each says
  //! which one in Engine::m_namesInUse.
  std::atomic<const LocalTree::ScriptableSnapshot*> m_names{};
  std::vector<std::shared_ptr<const LocalTree::ScriptableSnapshot>> m_namesKeepAlive;
  void setNames(std::shared_ptr<const LocalTree::ScriptableSnapshot> names);

  struct StateMessage
  {
    QString key;
    ossia::value value;
    int origin{};
  };
  using js_message_type = ossia::variant<QVariant, StateMessage>;
  void uiMessage(const QVariant& v);
  void stateElementChanged(const QString& k, const ossia::value& v, int origin);

  struct Engine
  {
    std::shared_ptr<QQmlEngine> m_engine{};
    QQmlContext* m_context{};
    DeviceContext* m_execFuncs{};
    //! Score.Controls, Triggers and Conditions of this process
    QJSValue m_namespaces;
    //! GpuNode::m_names, refreshed every tick; owns nothing
    std::shared_ptr<const LocalTree::ScriptableSnapshot> m_names;
    std::atomic<const LocalTree::ScriptableSnapshot*> m_namesInUse{};
    QQmlComponent* m_component{};
    JS::Script* m_object{};
    QPointer<QQuickItem> m_item{};

    // Qt Quick runtime. Created in GpuRenderer::initState(), destroyed
    // when the Engine itself is destroyed (GpuRenderer::release() drops
    // the map entry and the renderer's own shared_ptr, bringing refcount
    // to zero). Destruction runs while the owning QRhi is still alive —
    // see the note in GpuRenderer::release() for why this matters.
    QQuickRenderControl* m_quickRenderControl{};
    QQuickWindow* m_quickWindow{};

    std::vector<Inlet*> m_jsInlets;
    std::vector<std::pair<ControlInlet*, int>> m_ctrlInlets;
    std::vector<std::pair<Impulse*, int>> m_impulseInlets;
    std::vector<std::pair<ValueInlet*, int>> m_valInlets;
    std::vector<std::pair<TextureInlet*, int>> m_texInlets;
    std::vector<std::pair<ValueOutlet*, std::size_t>> m_valueOutlets;
    std::shared_ptr<GpuValueQueue> m_valueMessages;

    // The node this runtime belongs to, and the renderer it was acquired for.
    // Set before the QML component is instantiated: setupComponent's
    // script-to-UI connection needs them.
    GpuNode* m_node{};
    const GpuRenderer* m_owner{};

    // Whether this runtime is the one publishing the process's outputs.
    // Decided once per tick() by GpuNode::claimPublisher; read by the
    // Script::uiSend handler, which fires from inside the script's tick.
    bool m_publishing{};

    ossia::spsc_queue<js_message_type> ui_messages;

    std::vector<QVariant> m_inheritedUiMessages;

    void init(
        GpuRenderer& renderer, GpuNode& node, QQuickWindow* window,
        score::gfx::RenderList& rl);

    void createItem(
        GpuRenderer& renderer, GpuNode& node, score::gfx::RenderList& rl);

    void updateItemTextureOut(QQuickWindow* window);

    void setupComponent(
        GpuRenderer& renderer, GpuNode& node, score::gfx::RenderList& rl);

    void releaseItem();

    ~Engine();

    void processMessage(const score::gfx::Message& msg);
    void restoreControls(const score::gfx::Message& msg);

    void tick();

    void uiMessage(const QVariant& v)
    {
      if(!m_object)
        return;

      const auto& on_ui = this->m_object->uiEvent();
      if(!on_ui.isCallable())
        return;

      on_ui.call({JS::variantToJs(*m_engine, v)});
    }

    void stateElementChanged(const QString& k, const ossia::value& v, int origin)
    {
      if(!m_object)
        return;

      const auto& on_stateUpdated = this->m_object->stateUpdated();
      if(!on_stateUpdated.isCallable())
        return;

      QJSValue value;
      if(v.valid())
        if(auto res = v.apply(ossia::qt::ossia_to_qvariant{}); res.isValid())
          value = JS::variantToJs(*m_engine, res);
      on_stateUpdated.call(
          {k, value,
           ProcessModel::stateOriginName(origin, ProcessModel::ExecutionOrigin)});
    }

    //! Makes this runtime's namespaces the ones `import Score` singletons see:
    //! the engine is shared by every script of the thread.
    void makeCurrent(GpuNode& node);

    //! Where the edits of this runtime go: nowhere unless it is the one
    //! publishing, or each output showing the script would make them again.
    const ExecutionEditor::Forward& editForwarder(const GpuNode& node) const noexcept;
  };

  // One Qt Quick runtime per renderer — that is, per RenderList this node
  // takes part in: several sinks on a single node (two QML TextureSources
  // previewing the same process, a preview panel in two views) are several
  // render lists, possibly on the same thread and QRhi, and each of them
  // needs its own QQuickWindow bound to its own render target.
  //
  // Keying on the renderer also means a renderer only ever inserts and erases
  // its own entry, by its own identity: under SCORE_THREADED_GFX release can
  // run on another thread than the acquire.
  std::shared_ptr<Engine> acquireEngine(const GpuRenderer* renderer)
  {
    std::lock_guard lock{m_uiMessagesMutex};
    std::shared_ptr<Engine> res;
    const bool created = m_engines.try_emplace_and_visit(
        renderer,
        std::make_shared<Engine>(),
        [&](auto& slot) { res = slot.second; },   // newly-inserted visitor
        [&](auto& slot) { res = slot.second; });  // existing-key visitor
    if(created && res)
      res->m_inheritedUiMessages = std::exchange(m_pendingUiMessages, {});
    return res;
  }

  void releaseEngine(const GpuRenderer* renderer)
  {
    std::shared_ptr<Engine> released;
    {
      std::lock_guard lock{m_uiMessagesMutex};
      m_engines.erase_if(renderer, [&](auto& slot) {
        released = slot.second;
        // Once out of the map, nothing keeps the names it reads alive.
        released->m_names.reset();
        return true;
      });
      if(released && m_engines.empty())
      {
        for(auto& v : released->m_inheritedUiMessages)
          keepUiMessage(std::move(v));
        js_message_type m;
        while(released->ui_messages.try_dequeue(m))
          if(auto v = ossia::get_if<QVariant>(&m))
            keepUiMessage(std::move(*v));
      }
    }
    // Hand the role back if this runtime held it: the next one to run claims
    // it, so closing the panel that owned the process's outputs does not
    // silence the ones still open.
    auto expected = renderer;
    m_publisher.compare_exchange_strong(expected, nullptr);
  }

  // Several runtimes means several instances of the script, each running once
  // per frame of its own render list — but still ONE process. Its value
  // outlets and its script-to-UI messages are published by exactly one of
  // them, or opening a second preview of a mapping would double every value
  // it sends and every answer it gives.
  //
  // The first runtime to run claims the role and keeps it until its render
  // list goes away (releaseEngine); a runtime that is alive but idle still
  // holds it.
  bool claimPublisher(const GpuRenderer* renderer) noexcept
  {
    auto cur = m_publisher.load(std::memory_order_acquire);
    if(cur == renderer)
      return true;
    if(cur)
      return false;
    return m_publisher.compare_exchange_strong(
               cur, renderer, std::memory_order_acq_rel, std::memory_order_acquire)
           || m_publisher.load(std::memory_order_acquire) == renderer;
  }

  void keepUiMessage(QVariant v)
  {
    static constexpr std::size_t max_pending = 256;
    if(m_pendingUiMessages.size() >= max_pending)
      m_pendingUiMessages.erase(m_pendingUiMessages.begin());
    m_pendingUiMessages.push_back(std::move(v));
  }

  boost::concurrent_flat_map<const GpuRenderer*, std::shared_ptr<Engine>> m_engines;
  std::atomic<const GpuRenderer*> m_publisher{};

  std::mutex m_uiMessagesMutex;
  std::vector<QVariant> m_pendingUiMessages;
};

void GpuNode::uiMessage(const QVariant& v)
{
  std::lock_guard lock{m_uiMessagesMutex};
  const auto delivered = m_engines.visit_all([&] (auto& elt) {
    elt.second->ui_messages.enqueue(v);
  });
  if(delivered == 0)
    keepUiMessage(v);
}

void GpuNode::stateElementChanged(const QString& k, const ossia::value& v, int origin)
{
  // Keep m_modelState in sync so that engine recreation loads current state
  if(v.valid())
    m_modelState[k] = v;
  else
    m_modelState.erase(k);

  m_engines.visit_all([&, p = StateMessage{k, v, origin}] (auto& elt) {
    elt.second->ui_messages.enqueue(p);
  });
}

void GpuNode::setNames(std::shared_ptr<const LocalTree::ScriptableSnapshot> names)
{
  // Sequentially consistent with makeCurrent: a runtime that this does not see
  // reading the previous snapshot sees the new one.
  const auto current = names.get();
  m_names.store(current);
  m_namesKeepAlive.push_back(std::move(names));

  ossia::small_vector<const LocalTree::ScriptableSnapshot*, 8> used{current};
  m_engines.visit_all(
      [&](const auto& elt) { used.push_back(elt.second->m_namesInUse.load()); });
  std::erase_if(
      m_namesKeepAlive, [&](const auto& n) { return !ossia::contains(used, n.get()); });
}

const ExecutionEditor::Forward&
GpuNode::Engine::editForwarder(const GpuNode& node) const noexcept
{
  static const ExecutionEditor::Forward nowhere
      = [](const QString&, const QVariantList&) { };
  return m_publishing ? node.m_forwardEdit : nowhere;
}

void GpuNode::Engine::makeCurrent(GpuNode& node)
{
  // Tried again only if the UI thread published other names in between.
  auto names = node.m_names.load();
  for(;;)
  {
    m_namesInUse.store(names);
    const auto latest = node.m_names.load();
    if(latest == names)
      break;
    names = latest;
  }
  m_names = std::shared_ptr<const LocalTree::ScriptableSnapshot>(
      std::shared_ptr<void>{}, names);
  if(m_engine && !m_namespaces.isUndefined())
    m_engine->globalObject().setProperty(
        QString::fromLatin1(ScriptableNames::current), m_namespaces);
}


class GpuRenderer : public score::gfx::GenericNodeRenderer
{
public:
  GpuNode& node;
  std::atomic_int64_t sourceIndex{};
  explicit GpuRenderer(const GpuNode& node) noexcept
      : score::gfx::GenericNodeRenderer{node}
      , node{(GpuNode&)node}
  {
  }

private:
  ~GpuRenderer() { }

  static const constexpr auto vertex_shader = R"_(#version 450
layout(location = 0) in vec2 position;
layout(location = 1) in vec2 texcoord;

layout(binding = 3) uniform sampler2D y_tex;
layout(location = 0) out vec2 v_texcoord;

layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

out gl_PerVertex { vec4 gl_Position; };

void main()
{
  v_texcoord = texcoord;
  gl_Position = renderer.clipSpaceCorrMatrix * vec4(position, 0.0, 1.);
#if defined(QSHADER_GLSL) || defined(QSHADER_HLSL) || defined(QSHADER_MSL)
  gl_Position.y = - gl_Position.y;
#endif
}
)_";

  static const constexpr auto fragment_shader = R"_(#version 450
layout(std140, binding = 0) uniform renderer_t {
  mat4 clipSpaceCorrMatrix;
  vec2 renderSize;
} renderer;

layout(binding=3) uniform sampler2D y_tex;

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

void main ()
{
  fragColor = texture(y_tex, vec2(v_texcoord.x, v_texcoord.y));
}
)_";

  std::vector<score::gfx::Sampler> m_inputSamplers;

  // All setup lives in initState() rather than init(): the incremental
  // graph-edit path calls initState() directly on newly spawned renderers.
  // Mirrors RenderedISFNode's split, with the inherited
  // GenericNodeRenderer::init() calling initState() then addOutputPass() per
  // output edge.
  //
  // updateInputTexture is deliberately a no-op. GpuRenderer's m_samplers is a
  // private single-entry vector holding the internal "y_tex" sampler pointing at
  // m_internalTex, the texture Qt Quick renders into. The eight visible texture
  // inlets are routed through m_engine->m_texInlets and the per-frame
  // res.copyTexture in update(), and must not drive m_samplers: the base
  // implementation indexes m_samplers by image-input position, so a sink-sampler
  // update for input[0] would rebind y_tex away from m_internalTex.
  void updateInputTexture(
      const score::gfx::Port& input, QRhiTexture* tex,
      QRhiTexture* depthTex = nullptr) override
  {
  }

  bool followsRenderSize() const noexcept override { return true; }

  void initState(score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res) override
  {
    auto& rhi = *renderer.state.rhi;
    // Init the texture on which we are going to render
    // FIXME RGBA32F
    m_internalTex = score::gfx::createRenderTarget(
        renderer.state, QRhiTexture::RGBA8, renderer.state.renderSize,
        renderer.state.samples, true);

    // Use the quad mesh (GenericNodeRenderer::initState would default to
    // triangle). The inherited addOutputPass uses m_mesh to build pipelines.
    m_mesh = &renderer.defaultQuad();
    defaultMeshInit(renderer, *m_mesh, res);
    processUBOInit(renderer);
    std::tie(m_vertexS, m_fragmentS)
        = score::gfx::makeShaders(renderer.state, vertex_shader, fragment_shader);

    m_inputSamplers
        = score::gfx::initInputSamplers(this->node, renderer, this->node.input);

    // Create the sampler in which we are going to put the texture
    {
      auto sampler = rhi.newSampler(
          QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
          QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge);

      sampler->setName("JS::GPUNode::sampler");
      sampler->create();

      m_samplers.push_back({sampler, m_internalTex.texture});
    }

    // Acquire the Engine. release() drops the map entry and our own
    // ref, so we always get a fresh Engine here — tying the Qt Quick
    // runtime lifetime strictly to (initState, release) lets us free
    // all QRhi-owned buffers before the RHI itself is destroyed in
    // Graph::~Graph.
    m_engine = node.acquireEngine(this);
    if(!m_engine)
    {
      m_initialized = true;
      return;
    }

    SCORE_ASSERT(!m_engine->m_quickWindow);
    // renderWindow() answers with the real window so that input reaches the
    // scene; see WindowRenderControl for why it does not while drawing.
    const auto win = renderer.state.window.lock();
    m_engine->m_quickRenderControl = new WindowRenderControl{win.get()};
    m_engine->m_quickWindow = new QQuickWindow{m_engine->m_quickRenderControl};

#if QT_HAS_VULKAN
    if(renderer.state.api == score::gfx::GraphicsApi::Vulkan)
      m_engine->m_quickWindow->setVulkanInstance(
          score::gfx::staticVulkanInstance());
#endif

    if(win)
    {
      QObject::connect(
          win.get(), &score::gfx::Window::interactiveEvent,
          m_engine->m_quickWindow,
          [qqw = QPointer{m_engine->m_quickWindow}, source = QPointer{win.get()}](
              QEvent* e) {
        auto* q = qqw.data();
        if(!q || !source)
          return;
        switch(e->type())
        {
          case QEvent::MouseButtonPress:
          case QEvent::MouseButtonRelease:
          case QEvent::MouseButtonDblClick:
          case QEvent::MouseMove: {
            const auto& mouse = *static_cast<QMouseEvent*>(e);
            const QPointF position{
                mouse.position().x() * q->width() / std::max(1, source->width()),
                mouse.position().y() * q->height() / std::max(1, source->height())};
            // Each offscreen scene needs its own event in render coordinates.
            QMouseEvent mapped{
                e->type(),
                position,
                position,
                mouse.globalPosition(),
                mouse.button(),
                mouse.buttons(),
                mouse.modifiers(),
                mouse.source(),
                mouse.pointingDevice()};
            mapped.setTimestamp(mouse.timestamp());
            mapped.setAccepted(false);
            QCoreApplication::sendEvent(q, &mapped);
            if(mapped.isAccepted())
              e->accept();
            break;
          }
          case QEvent::KeyPress:
          case QEvent::KeyRelease: {
            const auto& key = *static_cast<QKeyEvent*>(e);
            QKeyEvent mapped{
                e->type(),
                key.key(),
                key.modifiers(),
                key.nativeScanCode(),
                key.nativeVirtualKey(),
                key.nativeModifiers(),
                key.text(),
                key.isAutoRepeat(),
                quint16(key.count()),
                key.device()};
            mapped.setTimestamp(key.timestamp());
            mapped.setAccepted(false);
            QCoreApplication::sendEvent(q, &mapped);
            if(mapped.isAccepted())
              e->accept();
            break;
          }
          default:
            QCoreApplication::sendEvent(q, e);
            break;
        }
      }, Qt::DirectConnection);
    }
    m_engine->m_quickWindow->setGraphicsDevice(
        QQuickGraphicsDevice::fromRhi(&rhi));
    m_engine->m_quickWindow->setColor(Qt::transparent);
    m_sceneGraphReady = m_engine->m_quickRenderControl->initialize();
    if(!m_sceneGraphReady)
      qWarning() << "JS::GPUNode: Qt Quick cannot render on this graphics backend";
    // Mark the window as "visible" so QQuickItem::grabToImage() works.
    // The window is driven by QQuickRenderControl (no native OS
    // window) — this only sets the internal flag.
    QQuickWindowPrivate::get(m_engine->m_quickWindow)->visible = true;

    m_window = m_engine->m_quickWindow;
    m_renderControl = m_engine->m_quickRenderControl;

    // Size and render target are per-RenderList and must be refreshed
    // on every initState() (resize changes the RT dimensions).
    const auto sz = renderer.state.renderSize;
    m_window->setWidth(sz.width());
    m_window->setHeight(sz.height());
    m_window->contentItem()->setWidth(sz.width());
    m_window->contentItem()->setHeight(sz.height());
    auto quickTarget = QQuickRenderTarget::fromRhiRenderTarget(m_internalTex.renderTarget);
    quickTarget.setDevicePixelRatio(1.);
    m_window->setRenderTarget(quickTarget);

    {
      const WindowRenderControl::SceneScope scene{m_renderControl};
      m_engine->init(*this, node, m_window, renderer);
    }
    // Tolerant of script/port mismatches (live-edited QML may not line up
    // with the node's declared ports): skip bad inlets instead of aborting.
    // Mirrors Engine::setupComponent's guards.
    for(auto& [texture_in, i] : this->m_engine->m_texInlets)
    {
      if(i >= (int)this->node.input.size())
        continue;
      score::gfx::Port* port = this->node.input[i];
      if(!port || port->type != score::gfx::Types::Image)
        continue;
      auto rt = renderer.renderTargetForInputPort(*port);
      auto item = qobject_cast<JS::TextureInletItem*>(texture_in->item());
      if(item && rt.texture)
        item->setSize(rt.texture->pixelSize());
    }
    sourceIndex.store(node.sourceIndex.load());
    m_initialized = true;
  }

  void reloadEngine(score::gfx::RenderList& renderer)
  {
    // Guard: initState() bails out early if Engine acquisition failed,
    // leaving m_window/m_renderControl/m_engine null. update() can still
    // be invoked in that degraded state — short-circuit here.
    if(!m_window || !m_renderControl || !m_engine)
      return;

    // GpuNode::sourceIndex is fixed at 1 and never incremented, so the
    // GpuRenderer::sourceIndex seeded in initState() always equals it. A live
    // script change goes through a full releaseState()/initState() cycle.
  }

  void update(
      score::gfx::RenderList& renderer, QRhiResourceUpdateBatch& res,
      score::gfx::Edge* edge) override
  {
    reloadEngine(renderer);
    defaultUBOUpdate(renderer, res);

    if(!m_engine)
      return;

    // Schedule a copy of the input textures into the actual textures.
    // Tolerant of script/port mismatches (live-edited QML): skip bad inlets
    // instead of asserting. Mirrors Engine::setupComponent's guards.
    {
      for(auto& [texture_in, i] : this->m_engine->m_texInlets)
      {
        if(i >= (int)this->node.input.size())
          continue;
        score::gfx::Port* port = this->node.input[i];
        if(!port || port->type != score::gfx::Types::Image)
          continue;
        auto rt = renderer.renderTargetForInputPort(*port);
        auto item = qobject_cast<JS::TextureInletItem*>(texture_in->item());
        if(!item)
          continue;
        auto itemRenderer = item->renderer;
        auto texture = item->texture;
        if(itemRenderer && texture && rt.texture)
        {
          const bool sameSize = rt.texture->pixelSize() == texture->pixelSize();
          const bool sameSamples
              = rt.texture->sampleCount() == texture->sampleCount();
          if(sameSize && sameSamples)
          {
            QRhiTextureCopyDescription desc;
            res.copyTexture(texture, rt.texture, desc);
          }
          else if(!sameSize)
          {
            // The upstream RT changed dimensions since the last initState().
            // Resize the inlet item so Qt Quick rebuilds its QSGRhiLayer at
            // the new size; this frame's copy is intentionally skipped
            // (src/dst pair is mismatched) and the next update() will copy
            // correctly once the layer texture is recreated.
            item->setSize(rt.texture->pixelSize());
          }
          else
          {
            // Size matches but sample count differs, e.g. the inlet item's QSGRhiLayer is
            // single-sampled while the upstream RT is MSAA. QRhi::copyTexture requires
            // matching sample counts and setSize() is a no-op here, and the layer cannot be
            // recreated at a different sample count from outside Qt Quick, so skip the copy
            // -- the inlet keeps its last content -- and warn once per item.
            if(m_warnedSampleMismatch.insert(item).second)
            {
              qWarning() << "JS::GPUNode: texture inlet" << i
                         << "sample-count mismatch (upstream"
                         << rt.texture->sampleCount() << "vs inlet"
                         << texture->sampleCount()
                         << ") - copy skipped, inlet may appear stale/black";
            }
          }
        }
      }
    }
  }

  void processMessages()
  {
    score::gfx::Message msg;
    while(m_messages.try_dequeue(msg))
    {
      if(m_engine)
        m_engine->processMessage(msg);
    }
  }

  void render() { }

  void runInitialPasses(
      score::gfx::RenderList& renderer, QRhiCommandBuffer& cb,
      QRhiResourceUpdateBatch*& res, score::gfx::Edge& e) override
  {
    if(!m_window || !m_renderControl || !m_engine)
      return;

    // Qt Quick's layers have their own sample count and stay empty until the
    // scene has content.
    renderer.isolateFollowingPasses();

    // Here we run the Qt Quick render loop which handles its own pass
    if(auto sz = m_window->size(); sz != m_window->contentItem()->size())
    {
      m_window->contentItem()->setSize(sz); // why does this happen???
    }

    // 0. Copy the values in the inputs
    {
      const WindowRenderControl::SceneScope scene{m_renderControl};
      processMessages();
    }

    // 1. Run our object
    if(m_engine)
    {
      const WindowRenderControl::SceneScope scene{m_renderControl};
      m_engine->tick();
      if(m_engine->m_item)
        m_engine->m_item->update();

      // Mark texture inlet items dirty so the scene graph re-captures them
      for(auto& [texture_in, i] : m_engine->m_texInlets)
      {
        if(auto item = texture_in->item())
          item->update();
      }
    }
    if(!m_sceneGraphReady)
      return;

    // 2. Render
    m_window->beforeRendering();

    auto cd = QQuickWindowPrivate::get(m_window);
    auto rc = QQuickRenderControlPrivate::get(m_renderControl);
    rc->cb = &cb;

    cd->deliveryAgentPrivate()->flushFrameSynchronousEvents(m_window);

    const WindowRenderControl::SceneScope scene{m_renderControl};
    cd->polishItems();
    m_window->afterRendering();
    m_window->afterAnimating();

    // beginFrame:
    m_window->beforeFrameBegin();

    // sync:
    cd->setCustomCommandBuffer(&cb);

    auto rt = renderer.renderTargetForOutput(e).renderTarget;
    SCORE_ASSERT(rt);

    cd->syncSceneGraph();
    rc->rc->endSync();
    // render:
    cd->renderSceneGraph();
    // endFrame:
    m_window->afterFrameEnd();

    // Disassociate our transient cb — Qt's own qsgrhisupport pairs
    // setCustomCommandBuffer(cb) with setCustomCommandBuffer(nullptr)
    // to avoid leaving a dangling pointer past the frame.
    cd->setCustomCommandBuffer(nullptr);
    // Symmetric reset of QQuickRenderControlPrivate::cb, which was bound above to
    // a stack reference parameter that goes out of scope when the frame returns.
    rc->cb = nullptr;

    // Force-drain Qt Quick's glyph-cache resource-update batch. The batch is
    // lazily allocated in preprocess() and normally released when a glyph node
    // renders and commits it; a QML scene with no glyph node populates the cache
    // but never commits, pinning one slot of the 64-slot QRhi pool per render
    // context. Each window resize spawns a fresh QQuickRenderControl and context.
    // Merge any pending uploads into the outer batch so they still land, then reset
    // the context's pointer to return the slot.
    if(auto* rcp = QQuickRenderControlPrivate::get(m_renderControl))
    {
      if(auto* defRc = qobject_cast<QSGDefaultRenderContext*>(rcp->rc))
      {
        if(auto* pending = defRc->maybeGlyphCacheResourceUpdates())
        {
          if(res)
            res->merge(pending);
          defRc->resetGlyphCacheResources();
        }
      }
    }
    if(m_engine && m_engine->m_engine)
    {
      m_engine->m_engine->collectGarbage();
    }
    // No UpdateRequest post needed: runInitialPasses drives sync/render
    // directly via polishItems/syncSceneGraph/renderSceneGraph each frame.
  }

  void runRenderPass(
      score::gfx::RenderList& renderer, QRhiCommandBuffer& cb,
      score::gfx::Edge& edge) override
  {
    const auto& mesh = renderer.defaultQuad();
    defaultRenderPass(renderer, mesh, cb, edge);
    if(m_window)
      m_window->frameSwapped();
  }

  void releaseState(score::gfx::RenderList& r) override
  {
    for(auto sampler : m_inputSamplers)
    {
      delete sampler.sampler;
      // texture is deleted elsewhere
    }
    m_inputSamplers.clear();

    // Tear the Engine down here: this is the last hook while the QRhi is still
    // alive. Graph::~Graph calls RenderList::release() before out->destroyOutput()
    // kills the RHI, and the GpuRenderer destructor runs after that, so any
    // QRhi-owned buffers still held by the QQuickRenderControl / QQuickWindow would
    // leak.
    //
    // In releaseState() rather than release(), because
    // Graph::reconcileAllRenderLists calls releaseState() on renderers orphaned by
    // a live graph edit and never release(); otherwise the next reconnection's
    // acquireEngine would return a stale entry with m_quickWindow already set.
    m_window = nullptr;
    m_renderControl = nullptr;
    m_sceneGraphReady = false;
    if(m_engine)
    {
      m_engine.reset();
      node.releaseEngine(this);
    }

    m_internalTex.release();

    defaultRelease(r);
  }

  void release(score::gfx::RenderList& r) override { releaseState(r); }

  score::gfx::TextureRenderTarget m_internalTex;

  QQuickRenderControl* m_renderControl{};
  QQuickWindow* m_window{};
  bool m_sceneGraphReady{};

  ossia::spsc_queue<score::gfx::Message> m_messages;
  std::shared_ptr<GpuNode::Engine> m_engine;

  // Texture inlet items for which a sample-count mismatch has already been
  // reported, to rate-limit the warning to once per item (see update()).
  std::set<const void*> m_warnedSampleMismatch;

  friend struct GpuNode;
};

GpuNode::GpuNode(
    QObject* uiContext, JS::JSState&& st, const QString& root, const QString& source,
    const ossia::inlets& ins, const ossia::outlets& outs)
    : m_uiContext{uiContext}
    , m_modelState{std::move(st)}
    , m_root{root}
    , source{source}
    , sourceIndex{1}
{
  for(auto& p : ins)
  {
    switch(p->which())
    {
      case ossia::audio_port::which:
        input.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Audio, {}});
        break;
      case ossia::value_port::which:
        input.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Float, {}});
        break;
      case ossia::texture_port::which:
        input.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Image, {}});
        break;
      case ossia::midi_port::which: // FIXME
        input.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Empty, {}});
        break;
      case ossia::geometry_port::which: // FIXME
        input.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Geometry, {}});
        break;
    }
  }

  for(auto& p : outs)
  {
    switch(p->which())
    {
      case ossia::audio_port::which:
        output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Audio, {}});
        break;
      case ossia::value_port::which:
        output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Float, {}});
        break;
      case ossia::texture_port::which:
        output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Image, {}});
        break;
      case ossia::midi_port::which: // FIXME
        output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Empty, {}});
        break;
      case ossia::geometry_port::which: // FIXME
        output.push_back(
            new score::gfx::Port{this, {}, score::gfx::Types::Geometry, {}});
        break;
    }
  }
}
GpuNode::~GpuNode()
{
}

void GpuNode::Engine::tick()
{
  if(!m_object)
    return;

  // Decided here, once per tick, and read back by the uiSend handler which
  // fires from inside the script's own tick call below.
  m_publishing = m_node && m_node->claimPublisher(m_owner);

  if(m_node)
    makeCurrent(*m_node);
  ExecutionEditor::Scope roots{
      m_node ? &m_node->m_pathRoots : nullptr,
      m_node ? &editForwarder(*m_node) : nullptr};

  // Process messages that may come from UI
  {
    for(const auto& v : std::exchange(m_inheritedUiMessages, {}))
      uiMessage(v);

    js_message_type m;
    while(ui_messages.try_dequeue(m)) {
      struct {
        Engine& self;
        void operator()(const QVariant& v) {
          self.uiMessage(v);
        }
        void operator()(const StateMessage& v) {
          self.stateElementChanged(v.key, v.value, v.origin);
        }
      } vis{*this};
      ossia::visit(vis, m);
    }
  }

  if(auto& tick = m_object->tick(); tick.isCallable())
  {
    tick.call();
  }
  // UI events arrive on the rendering thread; publish their values on the
  // next execution tick, without sharing QJSValue across engine threads.
  //
  // Only the publishing runtime writes them out, but every runtime clears its
  // own outlets, or a non-publishing script's `values` would grow unbounded.
  for(auto [outlet, index] : m_valueOutlets)
  {
    if(m_publishing)
    {
      if(!outlet->value().isUndefined())
        m_valueMessages->enqueue(
            GpuValueMessage{index, ossia::qt::value_from_js(outlet->value())});
      for(const auto& message : outlet->values)
        m_valueMessages->enqueue(
            GpuValueMessage{index, ossia::qt::value_from_js(message.value)});
    }
    outlet->clear();
  }
}

void GpuNode::Engine::restoreControls(const score::gfx::Message& msg)
{
  // The values only. An impulse is something that happened once, and handing a
  // remembered one to a new item would be saying it happened again.
  for(std::size_t i = 0; i < msg.input.size(); i++)
  {
    auto it = ossia::get_if<ossia::value>(&msg.input[i]);
    if(!it)
      continue;
    if(m_jsInlets.size() <= i)
      return;

    auto inl = m_jsInlets[i];
    if(qobject_cast<Impulse*>(inl))
      continue;

    auto var = it->apply(ossia::qt::ossia_to_qvariant{});
    if(auto v = qobject_cast<ValueInlet*>(inl))
    {
      v->clear();
      v->setValue(std::move(var));
    }
    else if(auto v = qobject_cast<ControlInlet*>(inl))
    {
      v->clear();
      v->setValue(std::move(var));
    }
  }
}

void GpuNode::Engine::processMessage(const score::gfx::Message& msg)
{
  for(std::size_t i = 0; i < msg.input.size(); i++)
  {
    if(auto it = ossia::get_if<ossia::value>(&msg.input[i]))
    {
      auto var = it->apply(ossia::qt::ossia_to_qvariant{});

      if(m_jsInlets.size() <= i)
        return;
      auto inl = m_jsInlets[i];
      if(auto v = qobject_cast<ValueInlet*>(inl))
      {
        v->clear();
        v->setValue(std::move(var));
      }
      else if(auto v = qobject_cast<Impulse*>(inl))
      {
        v->impulse();
      }
      else if(auto v = qobject_cast<ControlInlet*>(inl))
      {
        v->clear();
        v->setValue(std::move(var));
      }
    }
  }
}

GpuNode::Engine::~Engine()
{
  m_ctrlInlets.clear();
  m_impulseInlets.clear();
  m_valInlets.clear();
  m_jsInlets.clear();

  delete m_object;
  m_object = nullptr;

  delete m_component;
  m_component = nullptr;

  delete m_context;
  m_context = nullptr;

  m_engine = nullptr; // Not owned here!

  // Destroy the persistent Qt Quick runtime synchronously. Order matches
  // Qt's own QQuickWidget: QQuickRenderControl first (its destructor
  // calls invalidate() and deletes the QSGRenderContext), then the
  // QQuickWindow.
  delete m_quickRenderControl;
  m_quickRenderControl = nullptr;
  delete m_quickWindow;
  m_quickWindow = nullptr;
}

void GpuNode::Engine::releaseItem()
{
  if(m_item)
  {
    // LOAD-BEARING: both detach calls must precede deleteLater(). The caller
    // follows this with init(), whose QML bindings and child-walkers must not
    // observe the dying item. setParentItem(nullptr) removes it from
    // contentItem->childItems() synchronously and setParent(nullptr) severs the
    // QObject ownership chain; deleteLater() alone would briefly expose two items
    // under contentItem to the new createItem().
    m_item->setParent(nullptr);
    m_item->setParentItem(nullptr);
    m_item->deleteLater();
    m_item = nullptr;
  }
  // A script reload destroys the whole QML tree. Clear the script-
  // associated state here so Engine::init()'s `if(!m_item)` rebuild
  // path can recreate everything cleanly without leaking the old
  // component/object or appending to the inlet vectors.
  delete m_object;
  m_object = nullptr;
  delete m_component;
  m_component = nullptr;
  m_jsInlets.clear();
  m_ctrlInlets.clear();
  m_impulseInlets.clear();
  m_valInlets.clear();
  m_texInlets.clear();
}

void GpuNode::Engine::setupComponent(
    GpuRenderer& renderer, GpuNode& node, score::gfx::RenderList& rl)
{
  connectStateCommit(m_object, qobject_cast<ProcessModel*>(node.m_uiContext.data()));
  // FIXME refactor with CPUNode
  // FIXME only works because same thread right now.
  // Re-read QQuickRenderControl and use it to separate
  // execution in GPUNode and rendering in GPURenderer

  QObject::connect(
      m_object, &JS::Script::uiSend, node.m_uiContext,
      [&node, self = this](const QJSValue& v) {
    if(!node.m_uiContext)
      return;
    // One process, one message: a second preview of it must not double the
    // script's messages to the UI (see GpuNode::claimPublisher).
    if(!self->m_publishing)
      return;
    QMetaObject::invokeMethod(qApp, [ctx=node.m_uiContext, &func = node.m_messageToUi, vv = v.toVariant()] {
      if(!ctx)
        return;
      func(std::move(vv));
    }, Qt::QueuedConnection);
  }, Qt::DirectConnection);

  // (1) Enumerate QML children into the typed inlet vectors FIRST. loadState()
  //     below fires reactive bindings like `ShaderEffectSource.sourceItem =
  //     root.inletItems[src]`; those need each inlet item to already be at its
  //     final pixel size so QQuickShaderEffectSource::updatePaintNode
  //     (qquickshadereffectsource.cpp:657-664) does not take the "source item
  //     is 0x0, delete paint node, return nullptr" branch on the first sync.
  int input_i = 0;
  std::size_t output_i = 0;
  m_valueMessages = node.m_valueMessages;

  for(auto n : m_object->children())
  {
    if(auto imp_in = qobject_cast<Impulse*>(n))
    {
      m_jsInlets.push_back(imp_in);
      m_impulseInlets.push_back({imp_in, input_i++});
    }
    else if(auto ctrl_in = qobject_cast<ControlInlet*>(n))
    {
      m_jsInlets.push_back(ctrl_in);
      m_ctrlInlets.push_back({ctrl_in, input_i++});
    }
    else if(auto val_in = qobject_cast<ValueInlet*>(n))
    {
      m_jsInlets.push_back(val_in);
      m_valInlets.push_back({val_in, input_i++});
    }
    else if(auto tex_in = qobject_cast<TextureInlet*>(n))
    {
      m_jsInlets.push_back(tex_in);
      m_texInlets.push_back({tex_in, input_i++});
    }
    else if(auto unknown = qobject_cast<Inlet*>(n))
    {
      m_jsInlets.push_back(unknown);
      input_i++;
    }
    else if(auto value = qobject_cast<ValueOutlet*>(n))
    {
      m_valueOutlets.emplace_back(value, output_i++);
    }
    else if(qobject_cast<Outlet*>(n))
    {
      ++output_i;
    }
  }

  // (2) Size each texture-inlet item to its upstream RT's pixel size before
  //     loadState runs. QML's Component.onCompleted has already bound each
  //     inlet item's width/height to inletContainer's, which is 0x0 at this
  //     point because outputRoot has not been reparented to contentItem yet.
  //     Setting the size explicitly breaks that binding and pins the item to
  //     the RT pixel size, which is what the copyTexture in GpuRenderer::update
  //     requires: it skips on any pixelSize mismatch.
  for(auto& [texture_in, i] : m_texInlets)
  {
    if(i >= (int)node.input.size())
      continue;
    score::gfx::Port* port = node.input[i];
    if(!port || port->type != score::gfx::Types::Image)
      continue;
    auto rt = rl.renderTargetForInputPort(*port);
    auto* item = qobject_cast<JS::TextureInletItem*>(texture_in->item());
    if(item && rt.texture)
      item->setSize(rt.texture->pixelSize());
  }

  // (3) Now run loadState. Every ShaderEffectSource that resolves its
  //     sourceItem to an inletItem during the stateVersion++ re-binding pass
  //     will see a non-zero-sized source item and the first scene-graph sync
  //     will create its QSGRhiLayer (qsgrhilayer.cpp:248-254 "!m_item ||
  //     m_pixelSize.isEmpty()" branch is avoided).
  if(const auto& on_load = m_object->loadState(); on_load.isCallable())
  {
    QVariantMap vm;
    for(auto& [k, v]: node.m_modelState) {
      if(auto res = v.apply(ossia::qt::ossia_to_qvariant{}); res.isValid())
        vm[k] = std::move(res);
    }
    on_load.call({JS::variantToJs(*m_engine, vm)});
  }
}

void GpuNode::Engine::updateItemTextureOut(QQuickWindow* window)
{
  if(!m_object)
    return;
  if(auto texout = m_object->findChild<TextureOutlet*>(); texout != nullptr)
  {
    this->m_item = texout->item();
    auto contentItem = window->contentItem();

    if(this->m_item && contentItem)
    {
      this->m_item->setParent(contentItem);
      this->m_item->setParentItem(contentItem);
    }
  }
}

void GpuNode::Engine::createItem(
    GpuRenderer& renderer, GpuNode& node, score::gfx::RenderList& rl)
{
  m_component = new QQmlComponent{this->m_engine.get()};

  // Same route as the cpu node: a script that is still its file goes through
  // the type loader, so the render thread gets an already compiled one rather
  // than parsing it again for every renderer that wants it.
  loadJSObjectFromString(node.m_root, node.source.toUtf8(), *m_component, false);
  if(m_component->isError())
  {
    qWarning() << m_component->errorString();
    return;
  }

  auto obj = m_component->beginCreate(m_context);
  m_object = qobject_cast<JS::Script*>(obj);
  if(m_object)
    m_object->setScriptDirectory(scriptDirectoryOf(node.m_root));
  m_component->completeCreate();
  if(!m_object)
  {
    delete obj;
    return;
  }

  setupComponent(renderer, node, rl);
}

void GpuNode::Engine::init(
    GpuRenderer& renderer, GpuNode& node, QQuickWindow* window,
    score::gfx::RenderList& rl)
{
  m_node = &node;
  m_owner = &renderer;
  // Claim before the component is instantiated: a script that sends to the UI
  // from loadState() does it during createItem(), before the first tick().
  m_publishing = node.claimPublisher(&renderer);
  if(!m_item)
  {
    if(!m_engine)
    {
      m_engine = JS::acquireThreadLocalEngine([](QQmlEngine& newEngine) {
        ExecutionEditor::markExecutionEngine(newEngine);
        const auto& paths = score::AppContext().settings<Library::Settings::Model>().getIncludePaths();
        for(auto& path : paths) {
          newEngine.addImportPath(path);
        }

        // setContextProperty does not take ownership: parent it to the engine,
        // which is recreated whenever the last node on this thread lets it go.
        auto utils = new JsUtils;
        utils->setParent(&newEngine);
        newEngine.rootContext()->setContextProperty("Util", utils);
      });
    }
    if(!m_context)
    {
      m_context = new QQmlContext{m_engine.get()};
      m_execFuncs = new DeviceContext{*m_engine, m_context};
      m_execFuncs->init();

      m_context->setContextProperty("Device", m_execFuncs);
      setupExecFuncs(this, &node, m_execFuncs->m_impl);

      makeCurrent(node);
      auto device = m_engine->newQObject(m_execFuncs);
      auto names = m_engine->newQObject(new ScriptableNames{&m_names, m_context});
      m_namespaces = ScriptableNames::makeNamespaces(*m_engine, device, names);
      m_context->setContextProperty("Score", QVariant::fromValue(m_namespaces));
      m_context->setContextProperty(
          "Self", QVariant::fromValue(unavailableSelf(*m_engine)));
    }
    makeCurrent(node);
    ExecutionEditor::Scope roots{&node.m_pathRoots, &editForwarder(node)};
    createItem(renderer, node, rl);

    // A render target that changes size is built again from scratch, and this
    // item with it: its controls come up at whatever qml gave them, while the
    // values the process holds were handed to the item that just went away.
    // Give them to this one too -- a shape whose subdivision count arrives that
    // way is otherwise built with none of them, and disappears.
    restoreControls(node.m_lastState);
  }

  updateItemTextureOut(window);
}

score::gfx::NodeRenderer*
GpuNode::createRenderer(score::gfx::RenderList& r) const noexcept
{
  auto res = new GpuRenderer{*this};
  res->m_messages.enqueue(m_lastState);
  return res;
}

void GpuNode::process(score::gfx::Message&& msg)
{
  if(msg.input.size() == 1 && get_if<score::gfx::FunctionMessage>(&msg.input[0]))
  {
    // This changes the script
    auto& fun = *get_if<score::gfx::FunctionMessage>(&msg.input[0]);
    fun(*this);
  }
  else
  {
    m_lastState.node_id = msg.node_id;
    m_lastState.token = msg.token;

    m_lastState.input.resize(msg.input.size());
    for(int i = 0, N = msg.input.size(); i < N; i++)
    {
      if(!get_if<ossia::monostate>(&msg.input[i]))
        m_lastState.input[i] = msg.input[i];
    }
  }

  for(auto renderer : renderedNodes)
  {
    auto r = safe_cast<GpuRenderer*>(renderer.second);
    r->m_messages.enqueue(msg);
  }
}

gpu_exec_node::gpu_exec_node(Gfx::GfxExecutionAction& ctx)
    : gfx_exec_node{ctx}
{
}

gpu_exec_node::~gpu_exec_node()
{
  exec_context->ui->unregister_node(id);
}

std::string gpu_exec_node::label() const noexcept
{
  return "JS::gpu_exec_node";
}

void gpu_exec_node::run(
    const ossia::token_request& tk, ossia::exec_state_facade state) noexcept
{
  // No script
  if(!m_valueMessages)
    return;
  gfx_exec_node::run(tk, state);
  const auto [start, duration] = state.timings(tk);
  GpuValueMessage message;
  while(m_valueMessages->try_dequeue(message))
  {
    if(message.outlet < root_outputs().size())
      if(auto port = root_outputs()[message.outlet]->target<ossia::value_port>())
        port->write_value(std::move(message.value), start);
  }
}

void gpu_exec_node::removeScript()
{
  exec_context->ui->unregister_node(id);
  id = score::gfx::invalid_node_index;
  controls.clear();
  m_valueMessages.reset();
}

std::unique_ptr<score::gfx::Node> gpu_exec_node::prepareScript(
    const QString& root, const QString& str, JS::JSState&& new_state)
{
  // Runs from a queued execution command, i.e. on the execution thread while
  // the UI thread may be deleting the JS process: nothing here may touch the
  // process. Building the GpuNode (a QObject) here is fine as long as it only
  // reads the exec node's own ports; it is wired to the process on the UI
  // thread, in attachAndRegister.
  exec_context->ui->unregister_node(id);
  id = score::gfx::invalid_node_index;
  m_valueMessages = std::make_shared<GpuValueQueue>();

  auto n = std::make_unique<JS::GpuNode>(
      nullptr, std::move(new_state), root, str, this->root_inputs(),
      this->root_outputs());
  n->m_valueMessages = m_valueMessages;

  // A render target may be created after the controls' first execution tick.
  // Seed its retained input snapshot instead of waiting for another change.
  n->m_lastState.input.resize(root_inputs().size());
  std::size_t controlIndex = 0;
  for(std::size_t i = 0; i < root_inputs().size(); ++i)
  {
    auto& port = *root_inputs()[i];
    if(port.target<ossia::value_port>())
    {
      const auto& value = controls[controlIndex++]->value;
      if(value.valid())
        n->m_lastState.input[i] = value;
    }
    else if(port.which() == ossia::texture_port::which)
    {
      // Setup render_target_spec. FIXME this should be done at a more general
      // level, right now it's only done here and in avendish nodes
      n->process(int32_t(i), static_cast<ossia::texture_inlet&>(port).data);
    }
  }

  n->moveToThread(qApp->thread());
  return n;
}

void gpu_exec_node::adoptId(int32_t new_id, int expected_script_index)
{
  if(script_index == expected_script_index)
    id = new_id;
  else
    exec_context->ui->unregister_node(new_id);
}

int32_t gpu_exec_node::attachAndRegister(
    std::unique_ptr<score::gfx::Node> node, JS::ProcessModel& element)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto* n = safe_cast<JS::GpuNode*>(node.get());
  n->m_uiContext = &element;
  auto& doc = score::IDocument::documentContext(element);
  n->m_pathRoots = score::pathRoots(doc);
  n->m_forwardEdit = ExecutionEditor::forwarderFor(element);
  if(auto tree = doc.findPlugin<LocalTree::DocumentPlugin>())
  {
    n->setNames(tree->snapshot());
    QObject::connect(
        tree, &LocalTree::ScriptableTreeBase::snapshotChanged, n,
        [n, tree] { n->setNames(tree->snapshot()); });
  }
  n->m_messageToUi = [ctx = QPointer{&element}](const QVariant& v) {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    if(!ctx)
      return;
    ctx->executionToUi(v);
  };

  QObject::connect(
      &element, &JS::ProcessModel::uiToExecution, n, &JS::GpuNode::uiMessage);
  QObject::connect(
      &element, &JS::ProcessModel::stateElementChanged, n,
      &JS::GpuNode::stateElementChanged);
  return exec_context->ui->register_node(std::move(node));
}
}
#endif
