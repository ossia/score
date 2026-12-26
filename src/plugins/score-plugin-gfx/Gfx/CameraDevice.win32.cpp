#include "CameraDevice.hpp"

#include <Gfx/CameraControls.hpp>
#include <Gfx/CameraDeviceEnumerator.hpp>
#include <Gfx/CameraFormatName.hpp>

#include <QDebug>

#include <cmath>

extern "C" {
#include <libavcodec/codec_id.h>
#include <libavutil/pixdesc.h>
#include <libavutil/pixfmt.h>
}

// clang-format off
// Order-sensitive — do NOT let clang-format sort these:
//  - <initguid.h> must precede <windows.h>/<dshow.h> so the DirectShow GUIDs get
//    a real definition (not just an extern declaration);
//  - the Windows system headers must come before <dshow.h>/<dvdmedia.h>.
#include <initguid.h>
#include <windows.h>

#include <dshow.h>
#include <dvdmedia.h>
#include <oleauto.h>
#include <wmcodecdsp.h>
// clang-format on

#include <Gfx/Graph/interop/DirectShowPixelFormat.hpp>
#include <Gfx/Graph/interop/DirectShowSubtype.hpp>
#include <Gfx/Graph/interop/VideoPixelFormatAV.hpp>

namespace Gfx
{
static constexpr const GUID MEDIASUBTYPE_Y800             = { 0x30303859, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr const GUID MEDIASUBTYPE_MICROSOFT_IR8    = { 0x00000032, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr const GUID MEDIASUBTYPE_Y8               = { 0x20203859, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr const GUID MEDIASUBTYPE_Z16              = { 0x2036315A, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr const GUID MEDIASUBTYPE_Y160             = { 0x30363159, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr const GUID MEDIASUBTYPE_YV16             = { 0x32315659, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr const GUID MEDIASUBTYPE_Y422             = { 0x32323459, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr const GUID MEDIASUBTYPE_GREY             = { 0x59455247, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr const GUID MEDIASUBTYPE_NV24             = { 0x3432564E, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr const GUID MEDIASUBTYPE_V216             = { 0x36313256, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static constexpr const GUID MEDIASUBTYPE_P208             = { '802P', 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 }};
static constexpr const GUID MEDIASUBTYPE_P210             = { '012P', 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 }};
static constexpr const GUID MEDIASUBTYPE_P216             = { '612P', 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 }};
static constexpr const GUID MEDIASUBTYPE_P010             = { '010P', 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 }};
static constexpr const GUID MEDIASUBTYPE_P016             = { '610P', 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 }};
static constexpr const GUID MEDIASUBTYPE_Y210             = { '012Y', 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 }};
static constexpr const GUID MEDIASUBTYPE_Y216             = { '612Y', 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 }};
static constexpr const GUID MEDIASUBTYPE_P408             = { '804P', 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 }};

// GUID and score::gfx::interop::DirectShowGuid have the same layout; the
// decisions themselves live in DirectShowSubtype.hpp so they can be tested on
// hosts where this file cannot be compiled.
static const score::gfx::interop::DirectShowGuid& asPortableGuid(
    const GUID& subtype) noexcept
{
  static_assert(sizeof(GUID) == sizeof(score::gfx::interop::DirectShowGuid));
  return reinterpret_cast<const score::gfx::interop::DirectShowGuid&>(subtype);
}

// True when the subtype names a compressed stream. Answered from the subtype
// itself, not inferred from guidToPixelFormat returning AV_PIX_FMT_YUVJ420P,
// which a camera genuinely offering that layout also produces.
static bool isCompressedSubtype(const GUID& subtype) noexcept
{
  return score::gfx::interop::directShowSubtypeIsCompressed(
      asPortableGuid(subtype));
}

static int guidToPixelFormat(const GUID& subtype)
{
  // The YUV layouts come from the shared, host-testable fourcc table, so they
  // cannot drift from the DMA capture path's.
  if(const auto av = score::gfx::interop::directShowSubtypePixelFormat(
         asPortableGuid(subtype));
     av != AV_PIX_FMT_NONE)
    return av;

  if(subtype == MEDIASUBTYPE_RGB24)
    return AV_PIX_FMT_BGR24;
  else if(subtype == MEDIASUBTYPE_RGB32)
    return AV_PIX_FMT_BGR0;
  else if(subtype == MEDIASUBTYPE_ARGB32)
    return AV_PIX_FMT_BGRA;
  else if(subtype == MEDIASUBTYPE_RGB565)
    return AV_PIX_FMT_BGR565LE;
  else if(subtype == MEDIASUBTYPE_RGB555)
    return AV_PIX_FMT_BGR555LE;
  else if(subtype == MEDIASUBTYPE_ARGB1555)
    // FFmpeg has no 5:5:5 format carrying alpha, so the single alpha bit is
    // dropped. The layout is otherwise identical to RGB555.
    return AV_PIX_FMT_BGR555LE;
  else if(subtype == MEDIASUBTYPE_RGB8)
    return AV_PIX_FMT_PAL8;
  else if(subtype == MEDIASUBTYPE_RGB4)
    return AV_PIX_FMT_RGB4_BYTE;

  else if (subtype == MEDIASUBTYPE_A2R10G10B10)
    return AV_PIX_FMT_X2RGB10LE;
  else if (subtype == MEDIASUBTYPE_A2B10G10R10)
    return AV_PIX_FMT_X2BGR10LE;

  else if(subtype == MEDIASUBTYPE_AYUV)
    return AV_PIX_FMT_AYUV;
  else if(subtype == MEDIASUBTYPE_NV24)
    return AV_PIX_FMT_NV24;
//   else if(subtype == MEDIASUBTYPE_NV42)
//     return AV_PIX_FMT_NV42;
//   else if(subtype == MEDIASUBTYPE_Y410)
//     return AV_PIX_FMT_XV30LE;
//   else if(subtype == MEDIASUBTYPE_Y416)
//     return AV_PIX_FMT_AYUV64LE;

  else if(subtype == MEDIASUBTYPE_YUY2)
    return AV_PIX_FMT_YUYV422;
  else if(subtype == MEDIASUBTYPE_YUYV)
    return AV_PIX_FMT_YUYV422;
  else if(subtype == MEDIASUBTYPE_UYVY)
    return AV_PIX_FMT_UYVY422;
  else if(subtype == MEDIASUBTYPE_YVYU)
    return AV_PIX_FMT_YVYU422;

  else if(subtype == MEDIASUBTYPE_IYUV)
    return AV_PIX_FMT_YUV420P;
  else if(subtype == MEDIASUBTYPE_I420)
    return AV_PIX_FMT_YUV420P;
  else if(subtype == MEDIASUBTYPE_NV12)
    return AV_PIX_FMT_NV12;
//  else if(subtype == MEDIASUBTYPE_NV21)
//    return AV_PIX_FMT_NV21;
//  else if(subtype == MEDIASUBTYPE_YV12)
//    return AV_PIX_FMT_YUV420P;
  else if (subtype == MEDIASUBTYPE_IMC1 || subtype == MEDIASUBTYPE_IMC2 ||
          subtype == MEDIASUBTYPE_IMC3 || subtype == MEDIASUBTYPE_IMC4)
    return AV_PIX_FMT_YUV420P;

  else if(subtype == MEDIASUBTYPE_P010)
    return AV_PIX_FMT_P010LE;
  else if(subtype == MEDIASUBTYPE_P016)
    return AV_PIX_FMT_P016LE;

//  else if(subtype == MEDIASUBTYPE_NV16)
//    return AV_PIX_FMT_NV16;
  else if(subtype == MEDIASUBTYPE_P210)
    return AV_PIX_FMT_P210LE;
  else if(subtype == MEDIASUBTYPE_P216)
    return AV_PIX_FMT_P216LE;

  else if(subtype == MEDIASUBTYPE_Y210)
    return AV_PIX_FMT_Y210LE;
  else if(subtype == MEDIASUBTYPE_Y216)
    return AV_PIX_FMT_Y216LE;

/////   Not supported in dshow as of ffmpeg 8, causes hangs in avformat_find_stream_info
  else if(subtype == MEDIASUBTYPE_Y8) {
     return AV_PIX_FMT_GRAY8;
  }
  else if(subtype == MEDIASUBTYPE_Z16) {
     return AV_PIX_FMT_GRAY16;
  }
  else if(subtype == MEDIASUBTYPE_Y800) {
    return AV_PIX_FMT_GRAY8;
  }
  else if(subtype == MEDIASUBTYPE_MICROSOFT_IR8) {
    return AV_PIX_FMT_GRAY8;
  }
  else if(subtype == MEDIASUBTYPE_IF09)
    return AV_PIX_FMT_YUV410P;

  else if (subtype == MEDIASUBTYPE_Y411 || subtype == MEDIASUBTYPE_Y41P)
    return AV_PIX_FMT_UYYVYY411;

  else if(subtype == MEDIASUBTYPE_MJPG)
    return AV_PIX_FMT_YUVJ420P;
  else if(subtype == MEDIASUBTYPE_TVMJ)
    return AV_PIX_FMT_YUVJ420P;
  else if(subtype == MEDIASUBTYPE_WAKE)
    return AV_PIX_FMT_YUVJ420P;
  else if(subtype == MEDIASUBTYPE_Plum)
    return AV_PIX_FMT_YUVJ420P;
  else
    return AV_PIX_FMT_NONE;
}

static void enumerateCameraFormat(
    const GUID& subtype,
    int width,
    int height,
    REFERENCE_TIME avgTimePerFrame,
    const VIDEO_STREAM_CONFIG_CAPS& caps,
    CameraSettings& source,
    std::function<void()> f)
{
  source.codec = AV_CODEC_ID_RAWVIDEO;
  source.pixelformat = guidToPixelFormat(subtype);

  // Basic validation
  if(width <= 0 || height <= 0
     || (source.pixelformat == AV_PIX_FMT_NONE && !isCompressedSubtype(subtype)))
  {
    // OLECHAR* guidString;
    // StringFromCLSID(subtype, &guidString);
    // qDebug() << "Unsupported PixelFormat GUID: " << guidString;
    // CoTaskMemFree(guidString);
    return;
  }

  if(isCompressedSubtype(subtype))
  {
    source.codec
        = score::gfx::interop::directShowSubtypeCodec(asPortableGuid(subtype));
    source.pixelformat = AV_PIX_FMT_NONE;
  }

  source.size = {width, height};

  // FPS Enumeration Logic
  if(caps.MinFrameInterval > 0 && caps.MaxFrameInterval > 0)
  {
    const auto maxFps = 10000000.0 / caps.MinFrameInterval;
    const auto minFps = 10000000.0 / caps.MaxFrameInterval;

    static constexpr auto common_fps
        = std::array{240.0, 200.0, 120.0, 100.0, 90.0, 75.0, 60.0,
                     50.0,  30.0,  25.0,  24.0,  15.0, 10.0, 5.0};

    bool added = false;
    for(auto fps : common_fps)
    {
      if(fps >= minFps && fps <= maxFps)
      {
        source.fps = fps;
        f();
        added = true;
      }
    }

    if(!added)
    {
      if(maxFps - minFps < 1.)
      {
        source.fps = maxFps;
        f();
      }
      else
      {
        source.fps = minFps;
        f();
        source.fps = maxFps;
        f();
      }
    }
  }
  else if(avgTimePerFrame > 0)
  {
    source.fps = 10000000.0 / avgTimePerFrame;
    f();
  }
  else
  {
    // Fallback if no timing info is available
    if(caps.MaxFrameInterval > 0)
    {
      source.fps = 10000000.0 / caps.MaxFrameInterval;
      f();
    }
    else
    {
      source.fps = 30.0;
      f();
    }
  }
}

static void enumerateCameraFormats(
    IMoniker* moniker, CameraSettings& source, std::function<void()> f)
{
  IBaseFilter* pFilter = nullptr;
  HRESULT hr
      = moniker->BindToObject(nullptr, nullptr, IID_IBaseFilter, (void**)&pFilter);
  if(FAILED(hr))
    return;

  IEnumPins* pEnumPins = nullptr;
  hr = pFilter->EnumPins(&pEnumPins);
  if(FAILED(hr))
  {
    pFilter->Release();
    return;
  }

  IPin* pPin = nullptr;
  while(pEnumPins->Next(1, &pPin, nullptr) == S_OK)
  {
    PIN_DIRECTION pinDir;
    hr = pPin->QueryDirection(&pinDir);
    if(SUCCEEDED(hr) && pinDir == PINDIR_OUTPUT)
    {
      IAMStreamConfig* pStreamConfig = nullptr;
      hr = pPin->QueryInterface(IID_IAMStreamConfig, (void**)&pStreamConfig);
      if(SUCCEEDED(hr))
      {
        int count = 0, size = 0;
        hr = pStreamConfig->GetNumberOfCapabilities(&count, &size);
        if(SUCCEEDED(hr))
        {
          for(int i = 0; i < count; i++)
          {
            AM_MEDIA_TYPE* pmt = nullptr;
            VIDEO_STREAM_CONFIG_CAPS caps;

            hr = pStreamConfig->GetStreamCaps(i, &pmt, (BYTE*)&caps);
            if(SUCCEEDED(hr) && pmt)
            {
              if(pmt->majortype == MEDIATYPE_Video)
              {
                if(pmt->formattype == FORMAT_VideoInfo)
                {
                  if(VIDEOINFOHEADER* pVih = (VIDEOINFOHEADER*)pmt->pbFormat)
                  {
                    enumerateCameraFormat(
                        pmt->subtype,
                        pVih->bmiHeader.biWidth,
                        pVih->bmiHeader.biHeight,
                        pVih->AvgTimePerFrame,
                        caps, source, f);
                  }
                }
                else if(pmt->formattype == FORMAT_VideoInfo2)
                {
                  if(VIDEOINFOHEADER2* pVih = (VIDEOINFOHEADER2*)pmt->pbFormat)
                  {
                    enumerateCameraFormat(
                        pmt->subtype,
                        pVih->bmiHeader.biWidth,
                        pVih->bmiHeader.biHeight,
                        pVih->AvgTimePerFrame,
                        caps, source, f);
                  }
                }
              }
              if(pmt->cbFormat != 0)
                CoTaskMemFree((PVOID)pmt->pbFormat);
              if(pmt->pUnk != nullptr)
                pmt->pUnk->Release();
              CoTaskMemFree(pmt);
            }
          }
        }
        pStreamConfig->Release();
      }
    }
    pPin->Release();
  }

  pEnumPins->Release();
  pFilter->Release();
}

static QString stringProperty(IPropertyBag& bag, const wchar_t* property)
{
  VARIANT var;
  VariantInit(&var);
  QString str;
  if(SUCCEEDED(bag.Read(property, &var, 0)) && var.vt == VT_BSTR && var.bstrVal)
    str = QString::fromWCharArray(var.bstrVal, int(wcsnlen(var.bstrVal, 1024)));
  VariantClear(&var);
  return str;
}

static QString propertyBagName(IPropertyBag& bag)
{
  auto name = stringProperty(bag, L"Description");
  if(name.isEmpty())
    name = stringProperty(bag, L"FriendlyName");
  return name;
}

struct DShowCameraEnumerator : public Device::DeviceEnumerator
{
  std::shared_ptr<CameraDeviceEnumerator> parent;
  IMoniker* moniker{};
  IPropertyBag* prop_bag{};
  QString device;
  explicit DShowCameraEnumerator(
      std::shared_ptr<CameraDeviceEnumerator> parent, IMoniker* mk, IPropertyBag* dev,
      QString deviceName)
      : parent{parent}
      , moniker{mk}
      , prop_bag{dev}
      , device{deviceName}
  {
  }

  ~DShowCameraEnumerator()
  {
    prop_bag->Release();
    moniker->Release();
  }

  void enumerate(std::function<void(const QString&, const Device::DeviceSettings&)> func)
      const override
  {
    CameraSettings settings;
    settings.input = "dshow";
    settings.device = "video=" + device;

    Device::DeviceSettings s;
    s.protocol = CameraProtocolFactory::static_concreteKey();
    s.name = device;

    std::vector<std::pair<CameraSettings, QString>> modes;
    enumerateCameraFormats(moniker, settings, [&]() {
      const std::string str
          = cameraFormatName(settings.codec, settings.pixelformat);

      QString desc = QString("%1: %2x%3@%4")
                         .arg(str.c_str())
                         .arg(settings.size.width())
                         .arg(settings.size.height())
                         .arg(std::round(settings.fps));

      modes.emplace_back(settings, std::move(desc));
    });

    keepHighestFramerates(modes);

    for(auto& [mode, desc] : modes)
    {
      s.deviceSpecificSettings = QVariant::fromValue(mode);
      func(desc, s);
    }
  }
};

struct DShowCameraDeviceEnumerator : public CameraDeviceEnumerator
{
  ICreateDevEnum* pDevEnum{};
  IEnumMoniker* pEnum{};
  DShowCameraDeviceEnumerator()
  {
    // Create the System Device Enumerator.
    static constexpr REFGUID category = CLSID_VideoInputDeviceCategory;

    HRESULT hr = CoCreateInstance(
        CLSID_SystemDeviceEnum, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pDevEnum));
    if(!SUCCEEDED(hr))
      return;

    // Create an enumerator for the category.
    hr = pDevEnum->CreateClassEnumerator(category, &pEnum, 0);
    if(!SUCCEEDED(hr))
      pEnum = nullptr;

    pDevEnum->Release();
  }

  ~DShowCameraDeviceEnumerator() { }

  void registerAllEnumerators(Device::DeviceEnumerators& enums) override
  {
    if(!pEnum)
      return;

    auto self = shared_from_this();
    SCORE_ASSERT(self);

    IMoniker* pMoniker = nullptr;
    while(pEnum->Next(1, &pMoniker, NULL) == S_OK)
    {
      IPropertyBag* pPropBag{};
      HRESULT hr = pMoniker->BindToStorage(0, 0, IID_PPV_ARGS(&pPropBag));
      if(FAILED(hr))
      {
        pMoniker->Release();
        continue;
      }

      auto prettyName = propertyBagName(*pPropBag);
      if(prettyName.isEmpty())
      {
        pPropBag->Release();
        pMoniker->Release();
        continue;
      }
      enums.push_back(
          {prettyName, new DShowCameraEnumerator{self, pMoniker, pPropBag, prettyName}});
    }
  }
};

void enumerateCameraDevices(std::function<void(CameraSettings, QString)> func)
{
  Device::DeviceEnumerators enums;
  auto root = std::make_shared<DShowCameraDeviceEnumerator>();
  root->registerAllEnumerators(enums);
  for(auto& [name, dev] : enums)
  {
    dev->enumerate([func](const QString& name, const Device::DeviceSettings& s) {
      func(s.deviceSpecificSettings.value<CameraSettings>(), name);
    });
    delete dev;
  }
}

std::shared_ptr<CameraDeviceEnumerator> make_camera_enumerator()
{
  return std::make_shared<DShowCameraDeviceEnumerator>();
}

namespace
{
struct DShowControlSpec
{
  const char* name;
  const char* auto_name;
  bool procamp;
  long property;
  bool exposure;
};

static constexpr DShowControlSpec dshow_controls[] = {
    {CameraControlNames::exposure, CameraControlNames::auto_exposure, false,
     CameraControl_Exposure, true},
    {CameraControlNames::focus, CameraControlNames::auto_focus, false, CameraControl_Focus,
     false},
    {CameraControlNames::gain, nullptr, true, VideoProcAmp_Gain, false},
    {CameraControlNames::white_balance, CameraControlNames::auto_white_balance, true,
     VideoProcAmp_WhiteBalance, false},
    {CameraControlNames::backlight_compensation, nullptr, true,
     VideoProcAmp_BacklightCompensation, false},
};

// CameraControl_Flags_* and VideoProcAmp_Flags_* have the same values
static constexpr long dshow_flag_auto = 0x1;
static constexpr long dshow_flag_manual = 0x2;

class DShowControlBackend final : public CameraControlBackend
{
public:
  explicit DShowControlBackend(QString name)
      : m_name{std::move(name)}
  {
  }

  std::vector<Control> open() override
  {
    m_ranges.clear();
    m_com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));

    std::vector<Control> controls;
    IBaseFilter* filter = bind();
    if(!filter)
      return controls;
    filter->QueryInterface(IID_IAMCameraControl, (void**)&m_camera);
    filter->QueryInterface(IID_IAMVideoProcAmp, (void**)&m_procamp);
    filter->Release();

    for(auto& spec : dshow_controls)
    {
      Range r{&spec};
      long def{}, caps{};
      HRESULT ok = E_FAIL;
      if(spec.procamp && m_procamp)
        ok = m_procamp->GetRange(spec.property, &r.min, &r.max, &r.step, &def, &caps);
      else if(!spec.procamp && m_camera)
        ok = m_camera->GetRange(spec.property, &r.min, &r.max, &r.step, &def, &caps);
      if(FAILED(ok) || r.min > r.max)
        continue;

      Control c;
      c.name = spec.name;
      if(spec.auto_name && (caps & dshow_flag_auto))
        c.auto_name = spec.auto_name;
      c.is_float = spec.exposure;
      c.min = toUnits(r, r.min);
      c.max = toUnits(r, r.max);
      m_ranges.push_back(r);
      controls.push_back(std::move(c));
    }
    return controls;
  }

  std::optional<State> get(std::size_t i) override
  {
    const Range& r = m_ranges[i];
    long value{}, flags{};
    const HRESULT hr = r.spec->procamp ? m_procamp->Get(r.spec->property, &value, &flags)
                                       : m_camera->Get(r.spec->property, &value, &flags);
    if(FAILED(hr))
      return std::nullopt;
    return State{toUnits(r, value), bool(flags & dshow_flag_auto)};
  }

  bool set(std::size_t i, double value, bool automatic) override
  {
    const Range& r = m_ranges[i];
    const auto stop = toRaw(r, value);
    if(!stop)
      return false;
    const long raw = *stop;
    if(!automatic && (value < toUnits(r, r.min) || value > toUnits(r, r.max)))
      qDebug() << "Camera" << m_name << r.spec->name << ":" << value << "clamped to"
               << toUnits(r, raw);

    const long flags = automatic ? dshow_flag_auto : dshow_flag_manual;
    const HRESULT hr = r.spec->procamp ? m_procamp->Set(r.spec->property, raw, flags)
                                       : m_camera->Set(r.spec->property, raw, flags);
    return SUCCEEDED(hr);
  }

  double rounded(std::size_t i, double value) const override
  {
    const Range& r = m_ranges[i];
    const auto raw = toRaw(r, value);
    return raw ? toUnits(r, *raw) : value;
  }

  void close() override
  {
    if(m_camera)
      m_camera->Release();
    if(m_procamp)
      m_procamp->Release();
    m_camera = nullptr;
    m_procamp = nullptr;
    if(m_com)
      CoUninitialize();
    m_com = false;
  }

private:
  struct Range
  {
    const DShowControlSpec* spec{};
    long min{}, max{}, step{};
  };

  static double toUnits(const Range& r, long raw)
  {
    return r.spec->exposure ? dshow::exposureMicroseconds(raw) : double(raw);
  }

  static std::optional<long> toRaw(const Range& r, double value)
  {
    return r.spec->exposure ? dshow::exposureStop(value, r.min, r.max, r.step)
                            : dshow::steppedValue(value, r.min, r.max, r.step);
  }

  //! Whether ffmpeg's dshow input would open this device for m_name: by its
  //! friendly name, or by its unique name with the ':' replaced.
  bool matches(IMoniker& moniker, IBindCtx& ctx) const
  {
    IPropertyBag* bag{};
    if(SUCCEEDED(moniker.BindToStorage(0, 0, IID_PPV_ARGS(&bag))))
    {
      const bool same = stringProperty(*bag, L"FriendlyName") == m_name;
      bag->Release();
      if(same)
        return true;
    }

    LPOLESTR str{};
    if(FAILED(moniker.GetDisplayName(&ctx, nullptr, &str)) || !str)
      return false;
    auto unique = QString::fromWCharArray(str);
    CoTaskMemFree(str);
    return unique.replace(':', '_') == m_name;
  }

  //! The first camera of that name which can be bound, as ffmpeg opens it.
  IBaseFilter* bind()
  {
    IBindCtx* ctx{};
    if(FAILED(CreateBindCtx(0, &ctx)))
      return nullptr;

    IBaseFilter* filter{};
    if(IEnumMoniker* monikers = cameras())
    {
      IMoniker* moniker{};
      while(!filter && monikers->Next(1, &moniker, nullptr) == S_OK)
      {
        if(matches(*moniker, *ctx)
           && FAILED(moniker->BindToObject(ctx, nullptr, IID_IBaseFilter, (void**)&filter)))
          filter = nullptr;
        moniker->Release();
      }
      monikers->Release();
    }
    ctx->Release();
    return filter;
  }

  static IEnumMoniker* cameras()
  {
    ICreateDevEnum* devices{};
    if(FAILED(CoCreateInstance(
           CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
           IID_PPV_ARGS(&devices))))
      return nullptr;

    IEnumMoniker* monikers{};
    const HRESULT hr
        = devices->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &monikers, 0);
    devices->Release();
    return hr == S_OK ? monikers : nullptr;
  }

  QString m_name;
  IAMCameraControl* m_camera{};
  IAMVideoProcAmp* m_procamp{};
  std::vector<Range> m_ranges;
  bool m_com{};
};
}

std::shared_ptr<CameraControls>
make_camera_controls(const CameraSettings& set, std::function<void()> onOpened)
{
  if(!dshow::isInput(set.input.toStdString()))
    return {};
  const auto name = dshow::videoDeviceName(set.device.toStdString());
  if(name.empty())
    return {};

  return std::make_shared<CameraControls>(
      std::make_unique<DShowControlBackend>(QString::fromStdString(name)), true,
      std::move(onOpened));
}
}
