#include <Process/Dataflow/Port.hpp>

#include <LV2/ApplicationPlugin.hpp>
#include <LV2/Window.hpp>
#include <Media/Effect/Settings/Model.hpp>

#include <score/tools/ElfInspector.hpp>
#include <score/widgets/MarginLess.hpp>

#include <ossia/network/value/value_conversion.hpp>

#include <QDebug>
#include <QFile>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QResizeEvent>
#include <QTimer>
#include <QTimerEvent>

#include <wobjectimpl.h>

#include <suil-0/suil/suil.h>

#include <array>
#include <cstdlib>
#include <cstring>
#include <optional>

#if defined(SCORE_LV2_HAS_XCB) && QT_CONFIG(xcb)
#define SCORE_LV2_X11_EMBED 1
#include <xcb/xcb.h>
#endif

W_OBJECT_IMPL(LV2::Window)
namespace LV2
{
#if defined(SCORE_LV2_X11_EMBED)
static xcb_connection_t* x11_connection()
{
  auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance());
  if(!app)
    return nullptr;
  if(auto* x11 = app->nativeInterface<QNativeInterface::QX11Application>())
    return x11->connection();
  return nullptr;
}

//! The window of an X11 UI, as a widget: the UI makes its window in this
//! one's, which follows its size and runs its idle interface.
class X11UiWidget final : public QWidget
{
public:
  explicit X11UiWidget(QWidget* parent)
      : QWidget{parent}
      , m_resize{this, &X11UiWidget::ui_resize}
  {
    setAttribute(Qt::WA_NativeWindow);
  }

  const LV2UI_Resize& resizeFeature() const noexcept { return m_resize; }

  void embed(xcb_window_t window, const libsuil& suil, SuilInstance* instance)
  {
    m_window = window;

    if(const auto hints = normalHints())
    {
      if(hints->flags & base_size_flag)
        setBaseSize(fromNative(hints->base_width, hints->base_height));
      if(hints->flags & min_size_flag)
        setMinimumSize(fromNative(hints->min_width, hints->min_height));
      if((hints->flags & max_size_flag) && hints->max_width > 0
         && hints->max_height > 0)
        setMaximumSize(fromNative(hints->max_width, hints->max_height)
                           .boundedTo(QSize{QWIDGETSIZE_MAX, QWIDGETSIZE_MAX}));
    }

    m_idle = static_cast<const LV2UI_Idle_Interface*>(
        suil.instance_extension_data(instance, LV2_UI__idleInterface));
    m_handle = suil.instance_get_handle(instance);
    if(m_idle && m_idle->idle && m_timer == 0)
      m_timer = startTimer(30, Qt::CoarseTimer);

    const QSize size = sizeHint();
    if(!size.isEmpty())
      resize(size);
  }

  void release()
  {
    if(m_timer)
    {
      killTimer(m_timer);
      m_timer = 0;
    }
    m_idle = nullptr;
    m_handle = nullptr;
    m_window = 0;
  }

  QSize sizeHint() const override
  {
    auto* c = x11_connection();
    if(!m_window || !c)
      return {0, 0};
    auto* geom = xcb_get_geometry_reply(c, xcb_get_geometry(c, m_window), nullptr);
    if(!geom)
      return {0, 0};
    const QSize res = fromNative(geom->width, geom->height);
    std::free(geom);
    return res;
  }

  QSize minimumSizeHint() const override
  {
    if(const auto hints = normalHints(); hints && (hints->flags & min_size_flag))
      return fromNative(hints->min_width, hints->min_height);
    return {0, 0};
  }

private:
  static constexpr uint32_t min_size_flag = 1 << 4;
  static constexpr uint32_t max_size_flag = 1 << 5;
  static constexpr uint32_t base_size_flag = 1 << 8;
  struct size_hints
  {
    uint32_t flags;
    int32_t x, y, width, height;
    int32_t min_width, min_height;
    int32_t max_width, max_height;
    int32_t width_inc, height_inc;
    int32_t min_aspect_num, min_aspect_den;
    int32_t max_aspect_num, max_aspect_den;
    int32_t base_width, base_height;
    uint32_t win_gravity;
  };

  std::optional<size_hints> normalHints() const
  {
    auto* c = x11_connection();
    if(!m_window || !c)
      return std::nullopt;
    auto* reply = xcb_get_property_reply(
        c,
        xcb_get_property(
            c, 0, m_window, XCB_ATOM_WM_NORMAL_HINTS, XCB_ATOM_WM_SIZE_HINTS, 0,
            sizeof(size_hints) / 4),
        nullptr);
    if(!reply)
      return std::nullopt;
    std::optional<size_hints> res;
    if(reply->format == 32
       && xcb_get_property_value_length(reply) >= int(sizeof(size_hints)))
    {
      res.emplace();
      std::memcpy(&*res, xcb_get_property_value(reply), sizeof(size_hints));
    }
    std::free(reply);
    return res;
  }

  QSize fromNative(int w, int h) const
  {
    const double ratio = score::PluginWindow::editorPixelRatio(*this);
    return QSize{qRound(w / ratio), qRound(h / ratio)};
  }

  static int ui_resize(LV2UI_Feature_Handle handle, int width, int height)
  {
    auto* self = static_cast<X11UiWidget*>(handle);
    self->resize(self->fromNative(width, height));
    return 0;
  }

  void resizeEvent(QResizeEvent* event) override
  {
    QWidget::resizeEvent(event);
    auto* c = x11_connection();
    if(!m_window || !c)
      return;
    const double ratio = score::PluginWindow::editorPixelRatio(*this);
    const uint32_t values[2]{
        uint32_t(qMax(1, qRound(event->size().width() * ratio))),
        uint32_t(qMax(1, qRound(event->size().height() * ratio)))};
    xcb_configure_window(
        c, m_window, XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, values);
    xcb_flush(c);
  }

  void timerEvent(QTimerEvent* event) override
  {
    if(event->timerId() == m_timer && m_idle && m_handle)
      m_idle->idle(m_handle);
    QWidget::timerEvent(event);
  }

  LV2UI_Resize m_resize;
  const LV2UI_Idle_Interface* m_idle{};
  LV2UI_Handle m_handle{};
  xcb_window_t m_window{};
  int m_timer{};
};
#endif

unsigned uiSupported(const char* host_type_uri, const char* ui_type_uri)
{
  if(!std::strcmp(ui_type_uri, LV2_UI__X11UI))
  {
#if defined(SCORE_LV2_X11_EMBED)
    if(x11_connection())
      return 2;
#endif
    return 0;
  }
#if !defined(QT_STATIC)
  if(!std::strcmp(host_type_uri, ui_type_uri))
    return 1;
#endif
  return 0;
}

//! An X11UI binary linked against another Qt major version cannot run in
//! this process: Qt keeps the same mangled names across majors for the
//! exported QString/QByteArray operators, so the other Qt's internal calls
//! get resolved to *our* Qt's code operating on their objects - memory
//! corruption before the UI even finishes creating its QApplication
//! (observed with qmidiarp's Qt5 UI: Qt5's QFactoryLoader ends up in Qt6's
//! operator<(QString, QString) and dies). GTK-based hosts load these UIs
//! fine since no other Qt lives in their process; we must refuse.
//!
//! On Linux this reads the actual DT_NEEDED entries; elsewhere (and for
//! binaries the ELF reader cannot parse) it falls back to scanning for the
//! dependency name patterns of every platform's Qt linkage.
bool uiLinksIncompatibleQt(const QString& binary_path)
{
#if defined(__linux__)
  if(const auto deps
     = score::ElfInspector{}.try_get_dt_needed(binary_path.toStdString()))
  {
    for(const std::string& dep : *deps)
    {
      // libQt5Core.so.5, libQt5Gui.so.5, libQt5Widgets.so.5, ...
      constexpr std::string_view prefix = "libQt";
      if(dep.size() > prefix.size() && dep.starts_with(prefix))
      {
        const char c = dep[prefix.size()];
        if(c >= '0' && c <= '9' && (c - '0') != QT_VERSION_MAJOR)
          return true;
      }
    }
    return false; // definitive answer
  }
#endif

  QFile f{binary_path};
  if(!f.open(QIODevice::ReadOnly))
    return false;
  // Dependency names appear verbatim in the binary (ELF .dynstr, Mach-O
  // load commands, PE import table); a substring scan is enough
  const QByteArray data = f.readAll();
  static constexpr std::array others{4, 5, 6, 7};
  for(int major : others)
  {
    if(major == QT_VERSION_MAJOR)
      continue;
    const QByteArray n = QByteArray::number(major);
    const QByteArray patterns[]{
        "libQt" + n + "Core",                 // Linux .so / macOS .dylib
        "libQt" + n + "Gui",
        "Qt" + n + "Core.dll",                // Windows
        "Qt" + n + "Gui.dll",
        "QtCore.framework/Versions/" + n,     // macOS frameworks (Qt4/Qt5
        "QtGui.framework/Versions/" + n};     // used the major as version)
    for(const auto& pattern : patterns)
      if(data.contains(pattern))
        return true;
  }
  return false;
}

Window::Window(const Model& fx, const score::DocumentContext& ctx, QWidget* parent)
    : PluginWindow{ctx.app.settings<Media::Settings::Model>().getVstAlwaysOnTop(), parent}
    , m_model{fx}
{
  if(!fx.plugin || !fx.effectContext.instance)
    throw std::runtime_error("Cannot create UI");

  auto& p = score::GUIAppContext().applicationPlugin<LV2::ApplicationPlugin>();
  // Not created when LV2 support is disabled (SCORE_DISABLE_AUDIOPLUGINS /
  // SCORE_DISABLE_LV2); suil dereferences it without checking
  if(!p.lv2_context->ui_host)
    throw std::runtime_error("LV2 UI host not available");
  auto lay = new score::MarginLess<QHBoxLayout>;
  setLayout(lay);

  // Find a relevant ui: among the ones suil can host, keep the
  // best-supported (lowest wrapping quality, lilv semantics) whose binary
  // actually exists on disk. A bundle may declare UIs that are not shipped -
  // qmidiarp's ttl lists an OpenGL UI first whose .so is absent from the
  // distribution package; picking it blindly made the whole UI fail with a
  // missing-file error even though the X11 UI right after it works.
  const auto native_ui_type_uri = "http://lv2plug.in/ns/extensions/ui#Qt6UI";
  {
    auto the_uis = lilv_plugin_get_uis(fx.plugin);
    auto native_ui_type = lilv_new_uri(p.lilv.me, native_ui_type_uri);
    unsigned best_quality = 0; // lilv: 0 = unsupported, 1 = native, 2+ = wrapped
    LILV_FOREACH(uis, u, the_uis)
    {
      const LilvUI* this_ui = lilv_uis_get(the_uis, u);
      const LilvNode* ui_type{};
      const unsigned quality
          = lilv_ui_is_supported(this_ui, LV2::uiSupported, native_ui_type, &ui_type);
      if(quality == 0 || (best_quality != 0 && quality >= best_quality))
        continue;

      if(const char* binary_uri
         = lilv_node_as_uri(lilv_ui_get_binary_uri(this_ui)))
      {
        char* binary_path = lilv_file_uri_parse(binary_uri, nullptr);
        const QString path = QString::fromUtf8(binary_path ? binary_path : "");
        lilv_free(binary_path);
        if(path.isEmpty() || !QFile::exists(path))
        {
          qDebug() << "LV2: skipping UI with missing binary:" << binary_uri;
          continue;
        }
        if(uiLinksIncompatibleQt(path))
        {
          qDebug() << "LV2: skipping UI linked against an incompatible Qt "
                      "version (cannot be embedded in this process):"
                   << binary_uri;
          continue;
        }
      }

      best_quality = quality;
      fx.effectContext.ui = this_ui;
      fx.effectContext.ui_type = ui_type;
    }
  }
  if(!fx.effectContext.ui)
    throw std::runtime_error("UI not supported");

  auto& plug = score::GUIAppContext().applicationPlugin<LV2::ApplicationPlugin>();
  const char* ui_type_uri = lilv_node_as_uri(fx.effectContext.ui_type);
  void* ui_parent = this;
  LV2_Feature resize_feature = {LV2_UI__resize, nullptr};
#if defined(SCORE_LV2_X11_EMBED)
  if(!std::strcmp(ui_type_uri, LV2_UI__X11UI))
  {
    m_embed = new X11UiWidget{this};
    ui_parent = reinterpret_cast<void*>(static_cast<uintptr_t>(m_embed->winId()));
    resize_feature.data = const_cast<LV2UI_Resize*>(&m_embed->resizeFeature());
  }
#endif
  // Set-up features and instantiate the plug-in ui
  const LV2_Feature parent_feature = {LV2_UI__parent, ui_parent};
  const LV2_Feature instance_feature
      = {"http://lv2plug.in/ns/ext/instance-access",
         lilv_instance_get_handle(fx.effectContext.instance)};
  const LV2_Feature data_feature = {LV2_DATA_ACCESS_URI, &fx.effectContext.data};
  const LV2_Feature idle_feature = {LV2_UI__idleInterface, nullptr};
  const LV2_Feature* ui_features[] = {

      &plug.lv2_context->uri_map_feature,
      &plug.lv2_context->map_feature,
      &plug.lv2_context->unmap_feature,
      &instance_feature,
      &data_feature,
      &plug.lv2_context->logger_feature,
      &parent_feature,
      &plug.lv2_context->options_feature,
      &idle_feature,
      resize_feature.data ? &resize_feature : nullptr,
      nullptr};

  const char* bundle_uri = lilv_node_as_uri(lilv_ui_get_bundle_uri(fx.effectContext.ui));
  const char* binary_uri = lilv_node_as_uri(lilv_ui_get_binary_uri(fx.effectContext.ui));
  char* bundle_path = lilv_file_uri_parse(bundle_uri, nullptr);
  char* binary_path = lilv_file_uri_parse(binary_uri, nullptr);

  // What the plug-in said without its window is not an edit
  const_cast<Model&>(fx).readPatchFeedback();

  auto& suil = plug.suil;
  fx.effectContext.ui_instance = suil.instance_new(
      plug.lv2_context->ui_host, (Model*)&fx, ui_type_uri,
      lilv_node_as_uri(lilv_plugin_get_uri(fx.effectContext.plugin)),
      lilv_node_as_uri(lilv_ui_get_uri(fx.effectContext.ui)), ui_type_uri, bundle_path,
      binary_path, ui_features);

  lilv_free(binary_path);
  lilv_free(bundle_path);

  if(!fx.effectContext.ui_instance)
    throw std::runtime_error("UI creation error");
  SCORE_ASSERT(fx.uiChannel);
  fx.uiChannel->listening.store(true, std::memory_order_release);

  // Setup the widget stuff
  QWidget* widget{};
#if defined(SCORE_LV2_X11_EMBED)
  if(m_embed)
  {
    m_embed->embed(
        static_cast<xcb_window_t>(reinterpret_cast<uintptr_t>(
            suil.instance_get_widget(fx.effectContext.ui_instance))),
        suil, fx.effectContext.ui_instance);
    widget = m_embed;
  }
#endif
  if(!widget)
    widget = (QWidget*)suil.instance_get_widget(fx.effectContext.ui_instance);

  // The size the UI made itself: what the widget says of the window it
  // embeds. Its own size is Qt's default for a window never shown, 640x480.
  QSize ui_size = widget->sizeHint();
  if(ui_size.isEmpty())
    ui_size = widget->size();
  const int default_w = ui_size.width();
  const int default_h = ui_size.height();

  // An embedded window resizes itself (DPF's resize handle, a UI growing a
  // panel) without telling the host: its size is read on each update, as
  // Carla follows its ConfigureNotify.
  m_followUiSize = m_embed != nullptr;
  m_uiSize = ui_size;

  lay->addWidget(widget);
  m_widget = widget;
  {
    auto name = lilv_plugin_get_name(fx.plugin);
    setWindowTitle(lilv_node_as_string(name));
    lilv_node_free(name);
  }

  // Set up regular updates
  QPointer<const Model> fx_ptr{&fx};
  connect(&ctx.coarseUpdateTimer, &QTimer::timeout, this, [&, fx_ptr] {
    // score -> UI
    if(!fx_ptr || !fx.effectContext.ui_instance)
      return;

    fx.uiChannel->read_for_ui(
        [&](uint32_t index, uint32_t protocol, uint32_t size, const void* body) {
      suil.instance_port_event(fx.effectContext.ui_instance, index, size, protocol, body);
    });
    if(auto n = fx.uiChannel->dropped_for_ui.exchange(0, std::memory_order_relaxed))
      qDebug() << "LV2:" << n << "messages of the plug-in found no room for its UI";

    // UI -> score
    drainUiEvents();

    followUiSize();
  });

  // Set initial control port values
  // TODO not good, because not all available controls are created as score ports
  for(auto& e : fx.control_map)
  {
    float f = fx.toPlugin(e.first, ossia::convert<float>(e.second.first->value()));
    suil.instance_port_event(
        fx.effectContext.ui_instance, e.first, sizeof(float), 0, &f);
  }

  // Show ui and resize
  QTimer::singleShot(0, [this, widget, default_w, default_h, &p] {
    if(!is_resizable(p.lilv.me, *m_model.effectContext.ui))
    {
      widget->setMinimumSize(default_w, default_h);
      widget->setMaximumSize(default_w, default_h);
      adjustSize();
      setFixedSize(width(), height());
    }
    else
    {
      using namespace std;

      resize(min(1920, default_w), min(1080, default_h));
    }
  });

  fx.externalUIVisible(true);
}

Window::~Window() { }

void Window::followUiSize()
{
  if(!m_followUiSize || !m_widget)
    return;

  const QSize ui = m_widget->sizeHint();
  if(ui.isEmpty() || ui == m_uiSize)
    return;
  m_uiSize = ui;

  const auto m = contentsMargins();
  const QSize target = ui.grownBy(m);
  if(target == size())
    return;

  if(minimumSize() == maximumSize())
  {
    m_widget->setFixedSize(ui);
    setFixedSize(target);
  }
  else
  {
    resize(target);
  }
}

void Window::resizeEvent(QResizeEvent* event)
{
  QDialog::resizeEvent(event);
  /*
  auto& p =
  score::GUIAppContext().applicationPlugin<LV2::ApplicationPlugin>(); if
  (is_resizable(p.lilv.me, *effect.effectContext.ui))
  {
    resize(m_widget->width(), m_widget->height());
  }
  */
}

//! What the UI sent, to the controls and to the plug-in's queue.
void Window::drainUiEvents()
{
  auto& plug = score::GUIAppContext().applicationPlugin<LV2::ApplicationPlugin>();
  m_model.uiChannel->flush();
  Message ev;
  while(m_model.ui_events.try_dequeue(ev))
  {
    if(ev.protocol == 0)
    {
      SCORE_ASSERT(ev.body.size() == sizeof(float));

      auto it = m_model.control_map.find(ev.index);
      if(it != m_model.control_map.end())
      {
        auto port = m_model.control_map.at(ev.index).first;
        SCORE_ASSERT(port);

        float f = m_model.fromPlugin(ev.index, *(float*)ev.body.data());
        port->setValue(f);
      }
    }
    else if(ev.protocol == plug.lv2_host_context.atom_eventTransfer)
    {
      m_model.uiChannel->send_to_plugin(std::move(ev));
    }
    else
    {
      qDebug() << "LV2: Unknown protocol" << ev.protocol;
    }
  }
}

void Window::closeEvent(QCloseEvent* event)
{
  // While the UI is there, what the plug-in said is an edit
  const_cast<Model&>(m_model).readPatchFeedback();

#if defined(SCORE_LV2_X11_EMBED)
  if(m_embed)
    m_embed->release();
#endif
  if(m_widget && !m_embed)
    m_widget->setParent(nullptr);

  auto& p = score::GUIAppContext().applicationPlugin<LV2::ApplicationPlugin>();

  m_model.uiChannel->listening.store(false, std::memory_order_release);
  p.suil.instance_free(m_model.effectContext.ui_instance);
  m_model.effectContext.ui_instance = nullptr;

  // What the UI said while closing (B.Sequencer's "UI off"...) goes to the
  // plug-in now: the timer that would carry it is gone with this window.
  // What the plug-in had for this UI is dropped: the next one asks afresh.
  drainUiEvents();
  m_model.flushUiMessages();
  m_model.uiChannel->clear_for_ui();
  m_model.externalUIVisible(false);
  const_cast<QWidget*&>(m_model.externalUI) = nullptr;
  QDialog::closeEvent(event);
}

bool Window::is_resizable(LilvWorld* world, const LilvUI& ui)
{
  auto& plug = score::GUIAppContext().applicationPlugin<LV2::ApplicationPlugin>();
  auto& h = plug.lv2_host_context;
  auto s = lilv_ui_get_uri(&ui);

  // lilv_world_find_nodes hands back a collection the caller owns (or null
  // when nothing matches); Lilv::Nodes never frees it.
  LilvNodes* fs_matches
      = lilv_world_find_nodes(plug.lilv.me, s, h.optional_feature, h.fixed_size);
  LilvNodes* nrs_matches
      = lilv_world_find_nodes(plug.lilv.me, s, h.optional_feature, h.no_user_resize);

  const bool resizable = fs_matches == nullptr && nrs_matches == nullptr;
  if(fs_matches)
    lilv_nodes_free(fs_matches);
  if(nrs_matches)
    lilv_nodes_free(nrs_matches);
  return resizable;
}
}
