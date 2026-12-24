#include "CameraDevice.hpp"

#include <Gfx/Graph/VideoNode.hpp>
#include <Video/CameraInput.hpp>
#include <Video/WebCameraInput.hpp>

#include <State/MessageListSerialization.hpp>
#include <State/Widgets/AddressFragmentLineEdit.hpp>

#include <Gfx/CameraControls.hpp>
#include <Gfx/CameraDeviceEnumerator.hpp>
#include <Gfx/GfxApplicationPlugin.hpp>
#include <Media/LibavIntrospection.hpp>

#include <score/serialization/JSONParse.hpp>
#include <score/serialization/MimeVisitor.hpp>

#include <ossia/detail/algorithms.hpp>

#include <ossia-qt/name_utils.hpp>

#include <QComboBox>
#include <QDebug>
#include <QFormLayout>
#include <QMenu>
#include <QMimeData>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <utility>

#include <wobjectimpl.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/pixdesc.h>
}

namespace Gfx
{
class camera_input_protocol final : public video_texture_input_protocol
{
public:
  using video_texture_input_protocol::video_texture_input_protocol;

  bool push(const ossia::net::parameter_base& p, const ossia::value& v) override
  {
    return controls && controls->push(p, v);
  }

  void streamStarted() override
  {
    if(controls)
      controls->streamStarted();
  }

  bool setStreamRate(double fps) override
  {
#if !defined(__EMSCRIPTEN__)
    if(auto* cam = dynamic_cast<::Video::CameraInput*>(camera.get()))
    {
      cam->setRate(fps);
      return true;
    }
#endif
    return false;
  }

  double streamRate() const override
  {
#if !defined(__EMSCRIPTEN__)
    if(auto* cam = dynamic_cast<const ::Video::CameraInput*>(camera.get()))
      return cam->rate();
#endif
    return 0.;
  }

  int64_t streamFrames() const override
  {
#if !defined(__EMSCRIPTEN__)
    if(auto* cam = dynamic_cast<const ::Video::CameraInput*>(camera.get()))
      return cam->delivered();
#endif
    return -1;
  }

  std::shared_ptr<CameraControls> controls;
};

class CameraDevice final : public GfxInputDevice
{
  W_OBJECT(CameraDevice)
public:
  using GfxInputDevice::GfxInputDevice;
  ~CameraDevice();

private:
  void disconnect() override
  {
    stopControls();
    Gfx::GfxInputDevice::disconnect();
    auto prev = std::move(m_dev);
    m_dev = {};
    deviceChanged(prev.get(), nullptr);
  }
  bool reconnect() override;
  ossia::net::device_base* getDevice() const override { return m_dev.get(); }

  bool createControls()
  {
    return m_controls && m_dev && m_controls->setup(m_dev->get_root_node());
  }

  void stopControls()
  {
    if(m_controls)
      m_controls->stop();
    m_controls.reset();
  }

  //! A camera slower than this gets its controls later, through namespaceUpdated.
  static constexpr auto controls_timeout = std::chrono::milliseconds(1500);

  Gfx::video_texture_input_protocol* m_protocol{};
  mutable std::unique_ptr<Gfx::video_texture_input_device> m_dev;
  std::shared_ptr<CameraControls> m_controls;
};
}

W_OBJECT_IMPL(Gfx::CameraDevice)

SCORE_SERALIZE_DATASTREAM_DEFINE(Gfx::CameraSettings);
namespace Gfx
{
void enumerateCameraDevices(std::function<void(CameraSettings, QString)> func);

static thread_local bool listAllFramerates = false;

bool cameraShowAllFramerates() noexcept
{
  static const bool b = qEnvironmentVariableIsSet("SCORE_GFX_CAMERA_ALL_FRAMERATES");
  return b || listAllFramerates;
}

void keepHighestFramerates(std::vector<std::pair<CameraSettings, QString>>& modes)
{
  if(cameraShowAllFramerates())
    return;

  // The codec is part of the key: all the compressed formats share
  // AV_PIX_FMT_NONE as pixel format.
  auto same_mode = [](const CameraSettings& a, const CameraSettings& b) noexcept {
    return a.codec == b.codec && a.pixelformat == b.pixelformat
           && a.colorRange == b.colorRange && a.size == b.size && a.input == b.input
           && a.device == b.device;
  };

  std::vector<std::pair<CameraSettings, QString>> filtered;
  filtered.reserve(modes.size());

  for(auto& mode : modes)
  {
    auto it = ossia::find_if(
        filtered, [&](const auto& kept) { return same_mode(kept.first, mode.first); });

    if(it == filtered.end())
      filtered.push_back(std::move(mode));
    else if(mode.first.fps > it->first.fps + 1e-4)
      *it = std::move(mode);
  }

  modes = std::move(filtered);
}

CameraSettings findBestCameraMode(const std::vector<CameraSettings>& candidates)
{
  if(candidates.empty())
    return {};

  // 2. Define the scoring logic
  auto compute_score = [](const CameraSettings& s) {
    bool viable = true;

    // Not a very good default webcam
    if(s.device.contains("NDI Webcam", Qt::CaseInsensitive))
      viable = false;

    if(s.device.contains("leapmotion", Qt::CaseInsensitive))
      viable = false;

#if defined(_WIN32)
    // Win32 does not support depth well
    if(s.device.contains("depth", Qt::CaseInsensitive))
      viable = false;
#endif

    bool has_color = true;

    // If it's a raw format, check pixel format descriptors
    if(s.codec == AV_CODEC_ID_NONE || s.codec == AV_CODEC_ID_RAWVIDEO)
    {
      if(const AVPixFmtDescriptor* desc
         = av_pix_fmt_desc_get((AVPixelFormat)s.pixelformat))
      {
        // Reject if it explicitly looks like a bayer format,
        // has < 3 components, or is bitstream/paletted.
        if(desc->nb_components < 3 || (desc->flags & AV_PIX_FMT_FLAG_PAL))
          has_color = false;

        // Specific check for 1-bit/Monoblack
        if(desc->comp[0].depth <= 1)
          has_color = false;
      }
    }
    else
    {
      // compressed codec: likely to support color.
      has_color = true;
    }

    bool good_enough_fps = s.fps >= 30.0;
    int area = s.size.width() * s.size.height();
    double rawFps = s.fps;

    return std::make_tuple(
        viable,
        has_color,       // Priority 1: Must be color
        good_enough_fps, // Priority 2: Must be >= 30Hz
        area,            // Priority 3: Maximize Resolution
        rawFps           // Priority 4: Maximize Framerate
    );
  };

  // 3. Find the element with the highest score
  auto bestIt = std::max_element(
      candidates.begin(), candidates.end(),
      [&](const CameraSettings& a, const CameraSettings& b) {
    return compute_score(a) < compute_score(b);
  });

  return *bestIt;
}

CameraSettings findBestCameraMode()
{
  std::vector<CameraSettings> candidates;
  candidates.reserve(200);

  // 1. Collect all modes
  enumerateCameraDevices(
      [&](CameraSettings s, const auto&) { candidates.push_back(std::move(s)); });

  return findBestCameraMode(candidates);
}

CameraDevice::~CameraDevice()
{
  stopControls();
}

bool CameraDevice::reconnect()
{
  disconnect();

  try
  {
    auto set = this->settings().deviceSpecificSettings.value<CameraSettings>();
    auto plug = m_ctx.findPlugin<DocumentPlugin>();
    if(plug)
    {
#if defined(__EMSCRIPTEN__)
      // "default" means: let the browser pick, which is also the only thing that
      // works before the user has granted camera permission (until then
      // enumerateDevices() hands out neither ids nor labels).
      auto cam = std::make_shared<::Video::WebCameraInput>();
      const auto device
          = (set.device == "default") ? std::string{} : set.device.toStdString();
      cam->load(device, set.size.width(), set.size.height(), set.fps);
#else
      auto cam = std::make_shared<::Video::CameraInput>();

      if(set.input == "default" && set.device == "default")
      {
        set = findBestCameraMode();
      }

      if(set.input.isEmpty() && set.device.isEmpty())
        return false;

      cam->load(
          set.input.toStdString(), set.device.toStdString(), set.size.width(),
          set.size.height(), set.fps, set.codec, set.pixelformat);
#endif

      auto protocol = new camera_input_protocol{std::move(cam), plug->exec};
      m_protocol = protocol;
      m_dev = std::make_unique<video_texture_input_device>(
          std::unique_ptr<ossia::net::protocol_base>(m_protocol),
          this->settings().name.toStdString());
      m_controls = make_camera_controls(set, [this] {
        QMetaObject::invokeMethod(this, [this] {
          if(createControls())
            namespaceUpdated();
        }, Qt::QueuedConnection);
      });
      if(m_controls)
      {
        protocol->controls = m_controls;
        m_controls->waitOpened(controls_timeout);
        createControls();
      }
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

class DefaultCameraEnumerator : public Device::DeviceEnumerator
{
public:
  void enumerate(std::function<void(const QString&, const Device::DeviceSettings&)> f)
      const override
  {
    Device::DeviceSettings s;
    s.name = "Camera";
    s.protocol = CameraProtocolFactory::static_concreteKey();
    CameraSettings set;
    set.input = "default";
    set.device = "default";

    s.deviceSpecificSettings = QVariant::fromValue(set);
    f("Default Camera", s);
  }
};

class CameraEnumerator : public Device::DeviceEnumerator
{
public:
  void enumerate(std::function<void(const QString&, const Device::DeviceSettings&)> f)
      const override
  {
    enumerateCameraDevices([&](const CameraSettings& set, QString name) {
      Device::DeviceSettings s;
      s.name = name;
      s.protocol = CameraProtocolFactory::static_concreteKey();
      s.deviceSpecificSettings = QVariant::fromValue(set);
      f(name, s);
    });
  }
};

class CustomCameraEnumerator : public Device::DeviceEnumerator
{
public:
  void enumerate(std::function<void(const QString&, const Device::DeviceSettings&)> f)
      const override
  {
    CameraSettings set;
    set.input = "";
    set.device = "";
    set.size = {};
    set.fps = {};

    set.codec = 0;
    set.pixelformat = -1;
    set.colorRange = 0;
    set.custom = true;

    Device::DeviceSettings s;
    s.name = "Custom";
    s.protocol = CameraProtocolFactory::static_concreteKey();
    s.deviceSpecificSettings = QVariant::fromValue(set);
    f(s.name, s);
  }
};

QString CameraProtocolFactory::prettyName() const noexcept
{
  return QObject::tr("Camera input");
}

QUrl CameraProtocolFactory::manual() const noexcept
{
  return QUrl("https://ossia.io/score-docs/devices/camera-device.html");
}

QString CameraProtocolFactory::category() const noexcept
{
  return StandardCategories::video_in;
}

Device::DeviceEnumerators
CameraProtocolFactory::getEnumerators(const score::DocumentContext& ctx) const
{
  Device::DeviceEnumerators enums;
  enums.push_back({"Default", new DefaultCameraEnumerator});
#if defined(__EMSCRIPTEN__) || defined(__linux__) || defined(__APPLE__) \
    || defined(_WIN32)
  auto devices = Gfx::make_camera_enumerator();
  devices->registerAllEnumerators(enums);
#else
  enums.push_back({"Cameras", new CameraEnumerator});
#endif
#if !defined(__EMSCRIPTEN__)
  enums.push_back({"Custom", new CustomCameraEnumerator});
#endif
  return enums;
}

Device::DeviceInterface* CameraProtocolFactory::makeDevice(
    const Device::DeviceSettings& settings, const Explorer::DeviceDocumentPlugin& plugin,
    const score::DocumentContext& ctx)
{
  return new CameraDevice(settings, ctx);
}

const Device::DeviceSettings& CameraProtocolFactory::defaultSettings() const noexcept
{
  static const Device::DeviceSettings settings = [&]() {
    Device::DeviceSettings s;
    s.protocol = concreteKey();
    s.name = "Camera";
    CameraSettings specif;
    s.deviceSpecificSettings = QVariant::fromValue(specif);
    return s;
  }();
  return settings;
}

Device::AddressDialog* CameraProtocolFactory::makeAddAddressDialog(
    const Device::DeviceInterface& dev, const score::DocumentContext& ctx,
    QWidget* parent)
{
  return nullptr;
}

Device::AddressDialog* CameraProtocolFactory::makeEditAddressDialog(
    const Device::AddressSettings& set, const Device::DeviceInterface& dev,
    const score::DocumentContext& ctx, QWidget* parent)
{
  return nullptr;
}

QVariant
CameraProtocolFactory::makeProtocolSpecificSettings(const VisitorVariant& visitor) const
{
  return makeProtocolSpecificSettings_T<CameraSettings>(visitor);
}

void CameraProtocolFactory::serializeProtocolSpecificSettings(
    const QVariant& data, const VisitorVariant& visitor) const
{
  serializeProtocolSpecificSettings_T<CameraSettings>(data, visitor);
}

bool CameraProtocolFactory::checkCompatibility(
    const Device::DeviceSettings& a, const Device::DeviceSettings& b) const noexcept
{
  return true;
}

class CameraSettingsWidget final : public Device::ProtocolSettingsWidget
{
public:
  explicit CameraSettingsWidget(QWidget* parent = nullptr);

  Device::DeviceSettings getSettings() const override;
  void setSettings(const Device::DeviceSettings& settings) override;

private:
  void setDefaults();
  QLineEdit* m_deviceNameEdit{};
  QLineEdit* m_device{};
  QComboBox* m_input{};

  QFormLayout* m_layout{};

  Device::DeviceSettings m_settings;
};

Device::ProtocolSettingsWidget* CameraProtocolFactory::makeSettingsWidget()
{
  return new CameraSettingsWidget;
}

CameraSettingsWidget::CameraSettingsWidget(QWidget* parent)
    : ProtocolSettingsWidget(parent)
{
  m_deviceNameEdit = new State::AddressFragmentLineEdit{this};
  checkForChanges(m_deviceNameEdit);

  m_device = new QLineEdit{this};
  m_input = new QComboBox{this};

  m_layout = new QFormLayout;
  m_layout->addRow(tr("Device Name"), m_deviceNameEdit);
  m_layout->addRow(tr("Device"), m_device);
  m_layout->addRow(tr("Input"), m_input);

#if QT_VERSION > QT_VERSION_CHECK(6, 4, 0)
  m_layout->setRowVisible(1, false);
  m_layout->setRowVisible(2, false);
#endif

  const auto& info = LibavIntrospection::instance();
  for(auto& demux : info.demuxers)
  {
    QString name = demux.format->name;
    if(demux.format->long_name && strlen(demux.format->long_name) > 0)
    {
      name += " (";
      name += demux.format->long_name;
      name += ")";
    }
    m_input->addItem(name, QVariant::fromValue((void*)demux.format));
  }

  setLayout(m_layout);

  setDefaults();
}

void CameraSettingsWidget::setDefaults()
{
  m_deviceNameEdit->setText("camera");
}

Device::DeviceSettings CameraSettingsWidget::getSettings() const
{
  Device::DeviceSettings s = m_settings;
  s.name = m_deviceNameEdit->text();
  s.protocol = CameraProtocolFactory::static_concreteKey();
  CameraSettings specif = s.deviceSpecificSettings.value<CameraSettings>();
  if(specif.custom)
  {
    specif.device = m_device->text();
    specif.input = m_input->currentText();
  }
  s.deviceSpecificSettings = QVariant::fromValue(std::move(specif));
  return s;
}

void CameraSettingsWidget::setSettings(const Device::DeviceSettings& settings)
{
  m_settings = settings;

  // Clean up the name a bit
  auto prettyName = settings.name;
  if(!prettyName.isEmpty())
  {
    prettyName = prettyName.split(':').front();
    prettyName = prettyName.split('(').front();
    prettyName.remove("/dev/");
    prettyName = prettyName.trimmed();
    ossia::net::sanitize_device_name(prettyName);
  }
  m_deviceNameEdit->setText(prettyName);

  const CameraSettings& set = settings.deviceSpecificSettings.value<CameraSettings>();
  m_device->setText(set.device);
  m_input->setCurrentText(set.input);

#if QT_VERSION > QT_VERSION_CHECK(6, 4, 0)
  m_layout->setRowVisible(1, set.custom);
  m_layout->setRowVisible(2, set.custom);
#endif
}

}

template <>
void DataStreamReader::read(const Gfx::CameraSettings& n)
{
  m_stream << n.input << n.device << n.size.width() << n.size.height() << n.fps
           << n.codec << n.pixelformat << n.colorRange << n.custom;
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Gfx::CameraSettings& n)
{
  m_stream >> n.input >> n.device >> n.size.rwidth() >> n.size.rheight() >> n.fps
      >> n.codec >> n.pixelformat >> n.colorRange >> n.custom;
  checkDelimiter();
}

template <>
void JSONReader::read(const Gfx::CameraSettings& n)
{
  obj["Input"] = n.input;
  obj["Device"] = n.device;
  obj["Size"] = n.size;
  obj["FPS"] = n.fps;
  obj["Codec"] = n.codec;
  obj["PixelFormat"] = n.pixelformat;
  obj["ColorRange"] = n.colorRange;
  obj["Custom"] = n.custom;
}

template <>
void JSONWriter::write(Gfx::CameraSettings& n)
{
  score::parseJsonField(obj, "Input", n.input);
  score::parseJsonField(obj, "Device", n.device);
  score::parseJsonField(obj, "Size", n.size);
  score::parseJsonField(obj, "FPS", n.fps);
  score::parseJsonField(obj, "Codec", n.codec);
  score::parseJsonField(obj, "PixelFormat", n.pixelformat);
  score::parseJsonField(obj, "ColorRange", n.colorRange);
  score::parseJsonField(obj, "Custom", n.custom);
}

namespace Gfx
{
QSize cameraDeviceSize(const QVariant& v)
{
  if(v.canConvert<CameraSettings>())
    return v.value<CameraSettings>().size;
  return {};
}

double cameraDeviceRate(const QVariant& v)
{
  return v.canConvert<CameraSettings>() ? v.value<CameraSettings>().fps : 0.;
}

std::vector<double>
cameraRates(const CameraSettings& cam, const std::vector<CameraSettings>& modes)
{
  std::vector<double> rates;
  if(cam.custom)
    return rates;
  for(const auto& m : modes)
    if(m.input == cam.input && m.device == cam.device && m.size == cam.size
       && m.codec == cam.codec && m.pixelformat == cam.pixelformat && m.fps > 0.)
      rates.push_back(m.fps);
  std::sort(rates.begin(), rates.end());
  rates.erase(
      std::unique(
          rates.begin(), rates.end(),
          [](double a, double b) { return std::abs(a - b) < 0.01; }),
      rates.end());
  return rates;
}

std::vector<double> cameraDeviceRates(const QVariant& v)
{
  if(!v.canConvert<CameraSettings>())
    return {};
  auto cam = v.value<CameraSettings>();
  if(cam.custom || cam.device.isEmpty())
    return {};
  std::vector<CameraSettings> modes;
  const bool before = std::exchange(listAllFramerates, true);
  enumerateCameraDevices(
      [&](CameraSettings s, const auto&) { modes.push_back(std::move(s)); });
  listAllFramerates = before;
  if(cam.input == "default" && cam.device == "default")
    cam = findBestCameraMode(modes);
  return cameraRates(cam, modes);
}
}
