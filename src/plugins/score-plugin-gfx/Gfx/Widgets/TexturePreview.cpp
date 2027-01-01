#include <Gfx/Widgets/TexturePreview.hpp>

#include <Gfx/GfxContext.hpp>

#include <ossia/math/safe_math.hpp>

#include <QFloat16>
#include <QSysInfo>
#include <QtGui/private/qrhi_p.h>

#include <algorithm>
#include <limits>

namespace Gfx
{
namespace
{
//! One float channel, as a grey spanning the finite values it holds: a depth
//! map in metres, or a depth buffer all close to 1, would else be flat.
//! Constant, it is shown as it is, within [0, 1].
template <typename T>
QImage rangedGrey(const QByteArray& data, int w, int h, QImage& img)
{
  const qsizetype n = qsizetype(w) * h;
  if(data.size() < n * qsizetype(sizeof(T)))
    return {};
  const auto* src = reinterpret_cast<const T*>(data.constData());
  float lo = std::numeric_limits<float>::infinity();
  float hi = -lo;
  for(qsizetype i = 0; i < n; i++)
  {
    const float v = float(src[i]);
    if(!(ossia::safe_isnan(v) || ossia::safe_isinf(v)))
    {
      lo = std::min(lo, v);
      hi = std::max(hi, v);
    }
  }
  const bool spread = hi > lo;
  const float offset = spread ? lo : 0.f;
  const float scale = spread ? 255.f / (hi - lo) : 255.f;

  // An image that the caller still holds is not written over
  if(img.size() != QSize{w, h} || img.format() != QImage::Format_Grayscale8
     || !img.isDetached())
    img = QImage{w, h, QImage::Format_Grayscale8};
  for(int y = 0; y < h; y++)
  {
    auto* line = img.scanLine(y);
    const T* row = src + qsizetype(y) * w;
    for(int x = 0; x < w; x++)
    {
      const float v = float(row[x]);
      line[x] = !(ossia::safe_isnan(v) || ossia::safe_isinf(v))
                    ? uchar(std::clamp((v - offset) * scale, 0.f, 255.f) + 0.5f)
                    : 0;
    }
  }
  return img;
}
}

QImage previewImage(const QRhiReadbackResult& rb)
{
  QImage grey;
  return previewImage(rb, grey);
}

QImage previewImage(const QRhiReadbackResult& rb, QImage& grey)
{
  const int w = rb.pixelSize.width(), h = rb.pixelSize.height();
  if(w <= 0 || h <= 0)
    return {};
  // The taps read back RGBA8, or one float channel for a depth or float
  // texture; an output of its own reads its render format
  QImage::Format fmt{};
  int bpp{};
  switch(rb.format)
  {
    case QRhiTexture::R32F:
      return rangedGrey<float>(rb.data, w, h, grey);
    case QRhiTexture::R16F:
      return rangedGrey<qfloat16>(rb.data, w, h, grey);
    case QRhiTexture::UnknownFormat:
    case QRhiTexture::RGBA8:
      fmt = QImage::Format_RGBA8888;
      bpp = 4;
      break;
    case QRhiTexture::BGRA8:
      // B, G, R, A in memory: ARGB32 on a little-endian host
      if constexpr(QSysInfo::ByteOrder != QSysInfo::LittleEndian)
        return {};
      fmt = QImage::Format_ARGB32;
      bpp = 4;
      break;
    case QRhiTexture::RGBA16F:
      fmt = QImage::Format_RGBA16FPx4;
      bpp = 8;
      break;
    case QRhiTexture::RGBA32F:
      fmt = QImage::Format_RGBA32FPx4;
      bpp = 16;
      break;
    default:
      return {};
  }
  if(rb.data.size() < qsizetype(w) * h * bpp)
    return {};
  return QImage{
      reinterpret_cast<const unsigned char*>(rb.data.constData()), w, h, w * bpp, fmt};
}

TexturePreview::TexturePreview() = default;

TexturePreview::~TexturePreview()
{
  detach();
}

bool TexturePreview::attached() const noexcept
{
  return m_ctx && m_id >= 0;
}

bool TexturePreview::tapped() const noexcept
{
  return attached() && m_ctx->preview_is_tapped(m_id);
}

bool TexturePreview::onHub() const noexcept
{
  return attached() && m_ctx->preview_is_on_hub(m_id);
}

void TexturePreview::attach(GfxContext* ctx, port_index producer, QSize size)
{
  detach();
  if(!ctx)
    return;
  m_ctx = ctx;
  m_producer = producer;
  m_readback = std::make_shared<QRhiReadbackResult>();
  m_id = ctx->add_preview(producer, size, m_readback);
  if(m_onDemand)
    ctx->set_preview_on_demand(m_id, true);
}

void TexturePreview::setOnDemand(bool onDemand)
{
  m_onDemand = onDemand;
  if(attached())
    m_ctx->set_preview_on_demand(m_id, onDemand);
}

void TexturePreview::setProducer(port_index producer)
{
  if(producer == m_producer)
    return;
  m_producer = producer;
  if(attached())
    m_ctx->set_preview_producer(m_id, producer);
}

void TexturePreview::setSize(QSize size)
{
  if(attached())
    m_ctx->set_preview_size(m_id, size);
}

void TexturePreview::detach()
{
  if(attached())
    m_ctx->remove_preview(m_id);
  m_id = -1;
  m_ctx = nullptr;
  m_producer = {-1, -1};
  m_readback.reset();
  m_grey = {};
}

QImage TexturePreview::image() const
{
  if(!m_readback)
    return {};
  // Taken: the next frame is read back
  if(attached())
    m_ctx->want_preview_frame(m_id);

  return previewImage(*m_readback, m_grey);
}
}
