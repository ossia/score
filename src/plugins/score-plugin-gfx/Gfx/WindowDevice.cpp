#include "WindowDevice.hpp"
#include <Gfx/Graph/ScreenNode.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QPointer>
#include <QScopeGuard>
#include <QThread>

#include <Gfx/Window/BackgroundDevice.hpp>
#include <Gfx/Window/MultiWindowDevice.hpp>
#include <Gfx/Window/OffscreenDevice.hpp>
#include <Gfx/Window/WindowDevice.hpp>
#include <Gfx/Window/WindowSettingsWidget.hpp>

#include <score/serialization/JSONParse.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentView.hpp>

#include <ossia/network/base/node_functions.hpp>

#include <ossia-qt/invoke.hpp>

#include <QMenu>
#include <QScreen>
#include <QWindow>

#include <wobjectimpl.h>

W_OBJECT_IMPL(Gfx::WindowDevice)

namespace Gfx
{

// SCORE_FORCE_OFFSCREEN_WINDOW=Name1,Name2 forces any matching WindowDevice
// (whatever its Single/Background/MultiWindow mode) into a headless offscreen
// render path. Used by tests that need grabTo output but must not pop a
// platform window.
static bool shouldForceOffscreen(const QString& name)
{
  static const QByteArray env = qgetenv("SCORE_FORCE_OFFSCREEN_WINDOW");
  if(env.isEmpty())
    return false;
  for(const auto& part : env.split(','))
  {
    const auto trimmed = QString::fromUtf8(part).trimmed();
    if(!trimmed.isEmpty() && trimmed == name)
      return true;
  }
  return false;
}

// SCORE_FORCE_BACKGROUND_WINDOW, set to anything, creates every window device set to a single
// window in the background of score's main view instead, so that working on a
// document does not open windows over the editor. The document keeps its mode.
static bool shouldForceBackground()
{
  return qEnvironmentVariableIsSet("SCORE_FORCE_BACKGROUND_WINDOW");
}

score::gfx::ScreenNode* WindowDevice::screenNode() const noexcept
{
  if(m_dev)
  {
    auto p = m_dev.get()->get_root_node().get_parameter();
    if(auto param = safe_cast<gfx_parameter_base*>(p))
      return dynamic_cast<score::gfx::ScreenNode*>(param->node);
  }
  return nullptr;
}

score::gfx::Window* WindowDevice::window() const noexcept
{
  if(m_dev)
  {
    auto p = m_dev.get()->get_root_node().get_parameter();
    if(auto param = safe_cast<gfx_parameter_base*>(p))
    {
      if(auto s = dynamic_cast<score::gfx::ScreenNode*>(param->node))
      {
        if(const auto& w = s->window())
        {
          return w.get();
        }
      }
    }
  }
  return nullptr;
}

WindowDevice::WindowDevice(
    const Device::DeviceSettings& settings, const score::DocumentContext& ctx)
    : GfxOutputDevice{settings, ctx}
{
  // What it shows, and what its pointers make: touch/history
  m_capas.nodeKinds |= Device::NodeKind::TextureIn;
}

WindowDevice::~WindowDevice() { }

//! The maps of an output: the settings hold them as <PROJECT>: paths, the saved
//! tree as the absolute paths they had when it was saved.
static bool ownedBySettings(const QStringList& path)
{
  return path.size() >= 2 && path[1] == QStringLiteral("maps");
}

void WindowDevice::addAddress(const Device::FullAddressSettings& settings)
{
  if(!m_dev)
    return;

  // The saved tree carries the size of the view or window the output had when
  // it was saved. An offscreen output renders at its settings' size and a
  // background one at the size of the view it draws in, both set when the
  // device is created: a saved size would replace them until the next resize.
  if(settings.address.path.size() == 1
     && settings.address.path.front() == QStringLiteral("size")
     && (dynamic_cast<offscreen_device*>(m_dev.get())
         || dynamic_cast<background_device*>(m_dev.get())))
    return;

  if(dynamic_cast<multiwindow_device*>(m_dev.get())
     && ownedBySettings(settings.address.path))
  {
    const auto node = ossia::net::find_node(
        m_dev->get_root_node(),
        QString{'/' + settings.address.path.join('/')}.toStdString());
    const auto param = node ? node->get_parameter() : nullptr;
    if(param && param->value() != settings.value)
      showCurrentValues();
    return;
  }

  updateAddress(settings.address, settings);
}

void WindowDevice::showCurrentValues()
{
  if(std::exchange(m_showQueued, true))
    return;
  QMetaObject::invokeMethod(
      this,
      [this] {
    m_showQueued = false;
    namespaceUpdated();
      },
      Qt::QueuedConnection);
}

void WindowDevice::setupContextMenu(QMenu& menu) const
{
  auto w = this->window();
  if(!w || !m_dev)
    return;

  // Through the device's /show, so that its value follows. Looked for when
  // chosen: the device may have been rebuilt while the menu was open.
  const bool visible = w->isVisible();
  auto showhide = menu.addAction(visible ? tr("Hide") : tr("Show"));
  connect(showhide, &QAction::triggered, this, [this] {
    if(!m_dev)
      return;
    const auto node = ossia::net::find_node(m_dev->get_root_node(), "/show");
    const auto param = node ? node->get_parameter() : nullptr;
    auto w = this->window();
    if(param && w)
      param->push_value(!w->isVisible());
  });
}

void WindowDevice::disconnect()
{
  DeviceInterface::disconnect();
  auto prev = std::move(m_dev);
  m_dev = {};
  deviceChanged(prev.get(), nullptr);
}

void WindowDevice::grabTo(const QString& path) const
{
  // Pumping re-enters: a queued OSC /script message calling grabTo again is
  // dispatched from inside processEvents, and a harness that retries the grab
  // sends several. Without this guard that recurses until the stack dies --
  // observed at 200+ nested grabTo frames. Re-entrant calls return quietly;
  // the outermost one is still driving frames for all of them.
  static bool s_grabbing = false;
  if(s_grabbing)
    return;
  s_grabbing = true;
  const auto _grab_guard = qScopeGuard([] { s_grabbing = false; });

  const QPointer<const WindowDevice> self{this};
  const QString name = m_settings.name;
  const auto closed = [&] {
    qWarning().nospace().noquote()
        << "score.gfx: grabTo stopped: " << name
        << " was closed during the grab, so nothing was written to " << path
        << ". The device was disconnected or deleted while grabTo pumped the event "
           "loop (a /script message, a device edit or the document closing). Keep the "
           "device and its document open until grabTo returns, then call grabTo again.";
  };
  const auto hasPlugin = [this] { return m_ctx.findPlugin<Gfx::DocumentPlugin>(); };

  if(auto plug = hasPlugin(); plug && plug->context.renderInProgress())
  {
    qWarning().nospace().noquote()
        << "score.gfx: grabTo refused: a frame is already being rendered, so nothing "
           "was written to "
        << path << " (device " << name
        << "). It was reached from inside that frame: a node's tick() or a readback "
           "callback called grabTo or pumped the event loop. Call grabTo outside a "
           "node's tick() or a readback callback.";
    return;
  }

  if(auto dev = dynamic_cast<offscreen_device*>(m_dev.get()))
  {
    auto node = dev->node();
    if(!node || !node->shared_readback)
    {
      qWarning() << "grabTo: offscreen device has not rendered yet";
      return;
    }
    const auto alive
        = [&] { return self && m_dev.get() == dev && dev->node() == node && hasPlugin(); };

    // Score.play() only starts the execution graph; the gfx nodes it registers
    // reach the render list once the first execution tick has run, which is
    // wall-clock time, not a frame count. Drive frames and pump the event
    // loop until they do, as the screen path below already does -- a one-shot
    // read reports a live graph as "nothing rendered" whenever the grab lands
    // inside that startup window.
    // The wall-clock wait is for a slow first tick: once the execution has
    // completed two ticks since the grab began, what is cabled is what the
    // score has at this time, and waiting longer would reach later edits.
    auto plug = m_ctx.findPlugin<Gfx::DocumentPlugin>();
    const bool stepped = plug && plug->context.executionStepped();
    const auto ticks = [plug] {
      return plug ? plug->exec.ticks.load(std::memory_order_acquire) : uint64_t{};
    };
    const uint64_t ticksAtStart = ticks();
    int spun = 0;
    QElapsedTimer waited;
    waited.start();
    for(; (spun < 60
           || (!stepped && waited.elapsed() < 2000 && ticks() - ticksAtStart < 2))
          && node->shared_readback->pixelSize.width() <= 0 && !node->deviceLost();
        ++spun)
    {
      if(spun >= 60)
        QThread::msleep(2);
      QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 16);
      if(!alive())
        return closed();
      renderFrames(1);
      if(!alive())
        return closed();
    }
    // A graph that only just appeared has drawn one frame, and a multi-pass
    // chain needs several before its feedback targets hold anything. Grabbing
    // here returns a near-black image that is not what the caller's own
    // renderFrames() asked to settle, so give it that many more.
    if(!stepped && spun > 0 && node->shared_readback->pixelSize.width() > 0)
    {
      renderFrames(30);
      if(!alive())
        return closed();
    }

    if(node->deviceLost())
    {
      qWarning() << "grabTo: the graphics device of" << m_settings.name
                 << "was lost; nothing written to" << path;
      return;
    }

    if(spun > 0 && qEnvironmentVariableIsSet("SCORE_GFX_TRACE"))
      fprintf(
          stderr, "GFX-GRAB offscreen waited %d frame(s) for the graph (%s)\n", spun,
          node->shared_readback->pixelSize.width() > 0 ? "recovered" : "gave up");

    const auto& rb = *node->shared_readback;
    const int w = rb.pixelSize.width();
    const int h = rb.pixelSize.height();
    const int expected = w * h * 4;

    // BackgroundNode::render() clears the readback when its render list holds
    // nothing but the output itself, which leaves the default-constructed
    // QSize(-1, -1) here.
    if(w <= 0 || h <= 0)
    {
      qWarning() << "grabTo: nothing rendered into" << m_settings.name
                 << "- no process is connected to this device's input";
      return;
    }
    if(rb.data.size() < expected)
    {
      qWarning() << "grabTo: readback is" << rb.data.size() << "bytes for" << w << "x"
                 << h << "- expected" << expected;
      return;
    }

    QImage img{
        reinterpret_cast<const unsigned char*>(rb.data.constData()), w, h, w * 4,
        QImage::Format_RGBA8888};
    if(!img.save(path))
      qWarning() << "grabTo: could not write" << path;
  }
  else if(auto* screen = this->screenNode())
  {
    // Read the swapchain's own backbuffer rather than QScreen::grabWindow,
    // which reads the desktop at the window's geometry and therefore captures
    // anything drawn on top of it. Arm the readback, then drive frames until
    // the result lands: QRhi fills it when the frame it was queued in
    // completes, which is not the call that queued it.
    const auto alive
        = [&] { return self && this->screenNode() == screen && hasPlugin(); };
    screen->requestReadback();
    const auto& rbp = screen->readback();

    rbp->data.clear();
    rbp->pixelSize = {};

    // The window may not be exposed yet, and until it is, canRender() is false
    // and renderFrames() draws nothing. Pump the event loop between attempts so
    // exposure can happen, and give QRhi a few frames to hand the result back --
    // it fills the result when the frame it was queued in completes, which with
    // a buffered swapchain is not the frame that queued it.
    //
    QElapsedTimer waited;
    waited.start();
    for(int i = 0; rbp->data.isEmpty() && !screen->deviceLost(); ++i)
    {
      if(i >= 60)
      {
        if(waited.elapsed() >= 2000)
          break;
        QThread::msleep(2);
      }
      QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 16);
      if(!alive())
        return closed();
      renderFrames(1);
      if(!alive())
        return closed();
    }

    if(screen->deviceLost())
    {
      qWarning() << "grabTo: the graphics device of" << m_settings.name
                 << "was lost; nothing written to" << path;
      return;
    }

    const auto& rb = *rbp;
    const int w = rb.pixelSize.width();
    const int h = rb.pixelSize.height();
    if(w <= 0 || h <= 0 || rb.data.size() < w * h * 4)
    {
      qWarning() << "grabTo: the window produced no readback for" << m_settings.name;
      return;
    }

    // A swapchain backbuffer is commonly BGRA8; the offscreen path is always
    // RGBA8. Ask the result rather than assuming.
    const auto fmt = rb.format == QRhiTexture::BGRA8 ? QImage::Format_ARGB32
                                                     : QImage::Format_RGBA8888;
    QImage img{
        reinterpret_cast<const unsigned char*>(rb.data.constData()), w, h, w * 4, fmt};

    // OpenGL hands back a bottom-up framebuffer; the other backends do not.
    if(auto st = screen->renderState(); st && st->rhi && st->rhi->isYUpInFramebuffer())
      img = img.mirrored(false, true);

    if(!img.copy().save(path))
      qWarning() << "grabTo: could not write" << path;
  }
  else
  {
    qWarning() << "grabTo: device has no window and is not offscreen";
  }
}

void WindowDevice::renderFrames(int frames) const
{
  if(auto plug = m_ctx.findPlugin<Gfx::DocumentPlugin>())
    plug->context.renderFrames(frames);
  else
    qWarning() << "renderFrames: no gfx document plugin";
}

void WindowDevice::setStepRate(double fps) const
{
  if(auto plug = m_ctx.findPlugin<Gfx::DocumentPlugin>())
    plug->context.setStepRate(fps);
  else
    qWarning() << "setStepRate: no gfx document plugin";
}

void WindowDevice::grabFrame(int frames, const QString& path) const
{
  renderFrames(frames);
  grabTo(path);
}

void WindowDevice::setPointer(int slot, double x, double y, double pressure) const
{
  // Through the addresses, as any other writer: touch/points, and for slot 0,
  // the mouse, cursor/clip and cursor/gl.
  if(!m_dev || slot < 0 || slot >= score::gfx::PointerState::slots)
  {
    qWarning() << "setPointer: no device, or no slot" << slot;
    return;
  }
  auto& root = m_dev->get_root_node();
  auto* points_node = ossia::net::find_node(root, "/touch/points");
  auto* points = points_node ? points_node->get_parameter() : nullptr;
  if(!points)
  {
    qWarning() << "setPointer: this output has no touch/points";
    return;
  }
  ossia::value cur = points->value();
  std::vector<ossia::value> list;
  if(auto* l = cur.target<std::vector<ossia::value>>())
    list = *l;
  list.resize(score::gfx::PointerState::slots, ossia::vec3f{0.f, 0.f, 0.f});
  list[slot] = ossia::vec3f{float(x), float(y), float(pressure)};
  points->push_value(std::move(list));

  if(slot == 0)
  {
    if(auto* n = ossia::net::find_node(root, "/cursor/clip"))
      if(auto* p = n->get_parameter())
        p->push_value(ossia::vec2f{float(x), float(y)});
    if(auto* n = ossia::net::find_node(root, "/cursor/gl"))
      if(auto* p = n->get_parameter())
        p->push_value(ossia::vec2f{float(x * 0.5 + 0.5), float(y * 0.5 + 0.5)});
  }
}

bool WindowDevice::settingsHoldValues() const
{
  return settings().deviceSpecificSettings.value<WindowSettings>().mode
         == WindowMode::MultiWindow;
}

void WindowDevice::updateSettings(const Device::DeviceSettings& s)
{
  auto* mw = dynamic_cast<multiwindow_device*>(m_dev.get());
  const auto& cur = settings();
  if(mw && s.name == cur.name && s.protocol == cur.protocol
     && cur.deviceSpecificSettings.canConvert<WindowSettings>()
     && s.deviceSpecificSettings.canConvert<WindowSettings>())
  {
    const auto a = cur.deviceSpecificSettings.value<WindowSettings>();
    const auto b = s.deviceSpecificSettings.value<WindowSettings>();
    bool same = a.mode == WindowMode::MultiWindow && b.mode == a.mode && a.flag == b.flag
                && a.format == b.format && a.inputWidth == b.inputWidth
                && a.inputHeight == b.inputHeight && a.outputs.size() == b.outputs.size();
    for(std::size_t i = 0; same && i < a.outputs.size(); i++)
    {
      const auto& x = a.outputs[i];
      const auto& y = b.outputs[i];
      same = x.screenIndex == y.screenIndex && x.windowPosition == y.windowPosition
             && x.windowSize == y.windowSize && x.fullscreen == y.fullscreen
             && x.lockMode == y.lockMode;
    }
    if(same)
    {
      m_settings = s;
      mw->applyProcessing(b.outputs, b.canvas);
      settingsUpdatedInPlace();
      return;
    }
  }
  GfxOutputDevice::updateSettings(s);
}

bool WindowDevice::reconnect()
{
  disconnect();

  try
  {
    auto plug = m_ctx.findPlugin<Gfx::DocumentPlugin>();

    if(plug)
    {
      m_protocol = new gfx_protocol_base{plug->exec};
      auto set = m_settings.deviceSpecificSettings.value<WindowSettings>();
      auto view = m_ctx.document.view();
      auto main_view = view ? qobject_cast<Scenario::ScenarioDocumentView*>(
          &view->viewDelegate()) : nullptr;

      if(shouldForceOffscreen(m_settings.name))
      {
        auto dev = std::make_unique<offscreen_device>(
            std::unique_ptr<gfx_protocol_base>(m_protocol),
            m_settings.name.toStdString());

        const QSize sz{std::max(1, set.inputWidth), std::max(1, set.inputHeight)};
        dev->node()->setSize(sz);
        if(auto n = ossia::net::find_node(dev->get_root_node(), "/size"))
          if(auto p = n->get_parameter())
            p->set_value_quiet(ossia::vec2f{float(sz.width()), float(sz.height())});
        m_dev = std::move(dev);

        enableCallbacks();
        deviceChanged(nullptr, m_dev.get());
        return connected();
      }

      const auto mode = set.mode == WindowMode::Single && shouldForceBackground()
                            ? WindowMode::Background
                            : set.mode;
      switch(mode)
      {
        case WindowMode::Background: {
          if(main_view)
          {
            m_dev = std::make_unique<background_device>(
                *main_view, std::unique_ptr<gfx_protocol_base>(m_protocol),
                m_settings.name.toStdString());
          }
          else
          {
            m_dev = std::make_unique<window_device>(
                std::unique_ptr<gfx_protocol_base>(m_protocol),
                m_settings.name.toStdString(), set.flag, set.format);
          }
          break;
        }
        case WindowMode::MultiWindow: {
          m_dev = std::make_unique<multiwindow_device>(
              set.outputs, std::unique_ptr<gfx_protocol_base>(m_protocol),
              m_settings.name.toStdString(), set.flag, set.format,
              [this] { return score::pathRoots(m_ctx); },
              QSize{std::max(1, set.inputWidth), std::max(1, set.inputHeight)},
              set.canvas);
          break;
        }
        case WindowMode::Single:
        default: {
          m_dev = std::make_unique<window_device>(
              std::unique_ptr<gfx_protocol_base>(m_protocol),
              m_settings.name.toStdString(), set.flag, set.format);
          break;
        }
      }

      enableCallbacks();
      deviceChanged(nullptr, m_dev.get());
    }
    // TODOengine->reload(&proto);

    // setLogging_impl(Device::get_cur_logging(isLogging()));
  }
  catch(std::exception& e)
  {
    qDebug() << "Could not connect: " << e.what();
  }
  catch(...)
  {
    // TODO save the reason of the non-connection.
  }

  return connected();
}

QString WindowProtocolFactory::prettyName() const noexcept
{
  return QObject::tr("Window");
}

QString WindowProtocolFactory::category() const noexcept
{
  return StandardCategories::video_out;
}

QUrl WindowProtocolFactory::manual() const noexcept
{
  return QUrl("https://ossia.io/score-docs/devices/window-device.html");
}

Device::DeviceInterface* WindowProtocolFactory::makeDevice(
    const Device::DeviceSettings& settings, const Explorer::DeviceDocumentPlugin& plugin,
    const score::DocumentContext& ctx)
{
  return new WindowDevice{settings, ctx};
}

const Device::DeviceSettings& WindowProtocolFactory::defaultSettings() const noexcept
{
  static const Device::DeviceSettings settings = [&]() {
    Device::DeviceSettings s;
    s.protocol = concreteKey();
    s.name = "Window";
    return s;
  }();
  return settings;
}

Device::AddressDialog* WindowProtocolFactory::makeAddAddressDialog(
    const Device::DeviceInterface& dev, const score::DocumentContext& ctx,
    QWidget* parent)
{
  return nullptr;
}

Device::AddressDialog* WindowProtocolFactory::makeEditAddressDialog(
    const Device::AddressSettings& set, const Device::DeviceInterface& dev,
    const score::DocumentContext& ctx, QWidget* parent)
{
  return nullptr;
}

Device::ProtocolSettingsWidget* WindowProtocolFactory::makeSettingsWidget()
{
  return new WindowSettingsWidget;
}

QVariant
WindowProtocolFactory::makeProtocolSpecificSettings(const VisitorVariant& visitor) const
{
  return makeProtocolSpecificSettings_T<WindowSettings>(visitor);
}

void WindowProtocolFactory::serializeProtocolSpecificSettings(
    const QVariant& data, const VisitorVariant& visitor) const
{
  serializeProtocolSpecificSettings_T<WindowSettings>(data, visitor);
}

QVariant WindowProtocolFactory::relocateExternalFiles(
    const QVariant& settings, const FileMapper& map) const
{
  auto set = settings.value<WindowSettings>();
  auto relocate = [&](const QString& path) {
    const QString next = map(path, score::FileKind::Data, false);
    return next.isEmpty() ? path : next;
  };

  // The outputs of a set (room, room_p1, ...) move together: old and new base.
  std::vector<std::pair<QString, QString>> sets;
  bool changed = false;
  for(auto& output : set.outputs)
  {
    auto& m = output.maps;
    const QString base = calibrationBase(m.calibration);
    const QString from = calibrationSetBase(m.calibration);
    QString to;
    if(!base.isEmpty())
    {
      auto it = ossia::find_if(sets, [&](const auto& s) { return s.first == from; });
      if(it == sets.end())
        it = sets.insert(it, {from, calibrationSetBase(relocate(m.calibration))});
      to = it->second;
    }

    auto assign = [&](QString& file, QString next) {
      changed |= next != file;
      file = std::move(next);
    };
    for(const auto& slot : calibrationFileSlots())
    {
      QString& file = m.*slot.member;
      if(file.isEmpty())
        continue;
      if(isCalibrationFileOf(file, base, slot))
      {
        assign(file, to + file.mid(from.size()));
        continue;
      }
      const QString archive = score::gfx::mapArchivePath(file);
      assign(file, relocate(archive) + file.mid(archive.size()));
    }
    if(!base.isEmpty())
      assign(m.calibration, to + m.calibration.mid(from.size()));
  }
  return changed ? QVariant::fromValue(set) : QVariant{};
}

std::vector<QString> WindowProtocolFactory::companionFiles(const QString& file) const
{
  std::vector<QString> out;
  const QDir dir = QFileInfo{file}.absoluteDir();
  if(calibrationBase(file) + QStringLiteral(".json") == QDir::fromNativeSeparators(file))
  {
    const QString set = calibrationSetBase(file);
    const QString self = QFileInfo{file}.fileName();
    for(const auto& f : dir.entryList(QDir::Files))
      if(f != self && calibrationSetBase(QFileInfo{file}.path() + '/' + f) == set)
        out.push_back(f);
  }
  else
  {
    for(const auto& f : score::gfx::mapCompanionFiles(file))
      if(QFileInfo{f}.isFile())
        out.push_back(dir.relativeFilePath(f));
  }
  return out;
}

bool WindowProtocolFactory::checkCompatibility(
    const Device::DeviceSettings& a, const Device::DeviceSettings& b) const noexcept
{
  return true;
}

}

template <>
SCORE_PLUGIN_GFX_TEST_EXPORT void DataStreamReader::read(const Gfx::WindowSettings& n)
{
  m_stream << (int32_t)n.mode;
  m_stream << (int32_t)n.outputs.size();
  for(const auto& o : n.outputs)
    read(o);
  m_stream << (int32_t)n.inputWidth << (int32_t)n.inputHeight;
  m_stream << (int32_t)n.flag << (int32_t)n.format;
  m_stream << (int32_t)n.canvas.projection << n.canvas.orientation[0]
           << n.canvas.orientation[1] << n.canvas.orientation[2];
  m_stream << n.canvas.viewer[0] << n.canvas.viewer[1] << n.canvas.viewer[2];
  insertDelimiter();
}

template <>
SCORE_PLUGIN_GFX_TEST_EXPORT void DataStreamWriter::write(Gfx::WindowSettings& n)
{
  int32_t mode{};
  m_stream >> mode;
  n.mode = (Gfx::WindowMode)mode;
  int32_t count{};
  m_stream >> count;
  n.outputs.resize(count);
  for(auto& o : n.outputs)
    write(o);
  int32_t inW{}, inH{};
  m_stream >> inW >> inH;
  n.inputWidth = inW;
  n.inputHeight = inH;
  int32_t flag{}, format{};
  m_stream >> flag >> format;
  n.flag = (Gfx::SwapchainFlag)flag;
  n.format = (Gfx::SwapchainFormat)format;
  int32_t projection{};
  m_stream >> projection >> n.canvas.orientation[0] >> n.canvas.orientation[1]
      >> n.canvas.orientation[2];
  n.canvas.projection = (Gfx::CanvasProjection)projection;
  m_stream >> n.canvas.viewer[0] >> n.canvas.viewer[1] >> n.canvas.viewer[2];
  checkDelimiter();
}

template <>
SCORE_PLUGIN_GFX_TEST_EXPORT void JSONReader::read(const Gfx::WindowSettings& n)
{
  obj["Mode"] = (int)n.mode;
  obj["Outputs"] = n.outputs;
  obj["InputWidth"] = n.inputWidth;
  obj["InputHeight"] = n.inputHeight;
  obj["SwapchainFlag"] = (int)n.flag;
  obj["SwapchainFormat"] = (int)n.format;
  if(n.canvas != Gfx::CanvasLayout{})
  {
    obj["CanvasProjection"] = (int)n.canvas.projection;
    auto writeVec3 = [&](const char* key, const std::array<float, 3>& a) {
      stream.Key(key);
      stream.StartArray();
      for(float v : a)
        stream.Double(v);
      stream.EndArray();
    };
    writeVec3("CanvasOrientation", n.canvas.orientation);
    writeVec3("CanvasViewer", n.canvas.viewer);
  }
}

template <>
SCORE_PLUGIN_GFX_TEST_EXPORT void JSONWriter::write(Gfx::WindowSettings& n)
{
  // Backward compatibility with old format
  if(auto v = obj.tryGet("Background"); v && v->obj.IsBool())
  {
    n.mode = v->obj.GetBool() ? Gfx::WindowMode::Background : Gfx::WindowMode::Single;
    return;
  }

  score::parseJsonField(obj, "Mode", n.mode);
  if(auto v = obj.tryGet("Outputs"); v && v->obj.IsArray())
  {
    const auto arr = v->obj.GetArray();
    n.outputs.resize(arr.Size());
    for(rapidjson::SizeType i = 0; i < arr.Size(); i++)
    {
      if(!arr[i].IsObject())
        continue;
      JSONWriter w{arr[i]};
      w.write(n.outputs[i]);
    }
  }
  score::parseJsonField(obj, "InputWidth", n.inputWidth);
  score::parseJsonField(obj, "InputHeight", n.inputHeight);
  score::parseJsonField(obj, "SwapchainFlag", n.flag);
  score::parseJsonField(obj, "SwapchainFormat", n.format);
  int projection{};
  score::parseJsonField(obj, "CanvasProjection", projection);
  n.canvas.projection = projection == 1 ? Gfx::CanvasProjection::Equirectangular
                                        : Gfx::CanvasProjection::None;
  auto readVec3 = [&](const char* key, std::array<float, 3>& out) {
    if(auto v = obj.tryGet(std::string{key}); v && v->obj.IsArray())
    {
      const auto arr = v->obj.GetArray();
      for(rapidjson::SizeType i = 0; i < arr.Size() && i < 3; i++)
        if(arr[i].IsNumber())
          out[i] = arr[i].GetFloat();
    }
  };
  readVec3("CanvasOrientation", n.canvas.orientation);
  readVec3("CanvasViewer", n.canvas.viewer);
}

SCORE_SERALIZE_DATASTREAM_DEFINE(Gfx::WindowSettings);
