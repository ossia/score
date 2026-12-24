#pragma once
#include <ossia/gfx/port_index.hpp>

#include <QImage>
#include <QPointer>
#include <QRectF>
#include <QSize>

#include <score_plugin_gfx_export.h>

#include <atomic>
#include <cstdint>
#include <memory>

struct QRhiReadbackResult;

namespace Gfx
{
class GfxContext;
using port_index = ossia::gfx::port_index;

/**
 * The image a preview readback shows: colour as it is, one float channel
 * (what the taps read back of a depth or float texture) as a grey spanning
 * the values it holds. A colour image refers to the readback's memory; empty
 * if the readback is of no format it knows.
 */
SCORE_PLUGIN_GFX_EXPORT
QImage previewImage(const QRhiReadbackResult& rb);

/**
 * @brief What a texture outlet produces, as an image any view can paint: an
 *        inspector widget, an item of the scene.
 *
 * When an output of the patch renders the producer, its render list reads the
 * outlet back as it renders it (score::gfx::PreviewTap): the preview costs one
 * small pass and readback, and shows what the output shows. Otherwise the
 * preview has an offscreen output of its own, which pulls the producer: it
 * then renders even when nothing else consumes it. The GfxContext switches
 * between the two as outputs come and go; image() is the latest frame.
 */
class SCORE_PLUGIN_GFX_EXPORT TexturePreview
{
public:
  TexturePreview();
  ~TexturePreview();
  TexturePreview(const TexturePreview&) = delete;
  TexturePreview& operator=(const TexturePreview&) = delete;

  //! Starts previewing `producer`, at most `size` pixels. Replaces any
  //! previous one.
  void attach(GfxContext* ctx, port_index producer, QSize size);
  //! Starts capturing `producer`: at its own size, in RGBA32F, read back only
  //! when request() asks (GfxContext::add_capture).
  void attachNative(GfxContext* ctx, port_index producer);
  //! Rewires the preview to another producer, or to none.
  void setProducer(port_index producer);
  void setSize(QSize size);
  void detach();

  bool attached() const noexcept;
  bool native() const noexcept { return m_native; }
  port_index producer() const noexcept { return m_producer; }
  GfxContext* context() const noexcept;
  int32_t id() const noexcept { return m_id; }
  //! Whether a render list of the patch reads it, rather than an output of
  //! its own.
  bool tapped() const noexcept;
  //! Whether the shared output of the previews renders it.
  bool onHub() const noexcept;

  //! The latest frame, empty until one was read back. It keeps the aspect of
  //! the texture. It may refer to the readback's memory: copy it to keep it
  //! past the next frame. Taking it asks for the next frame to be read back.
  //! See previewImage.
  QImage image() const;
  //! The next frame of the list that reads the preview back reads it again.
  void request() const;
  //! The readbacks completed since attach.
  int64_t frames() const noexcept;
  //! What the last completed readback wrote, null when not attached.
  const QRhiReadbackResult* readback() const noexcept { return m_readback.get(); }

  //! Where an image of `size` goes in `box`: as large as fits, centred.
  static QRectF fit(const QRectF& box, QSize size) noexcept
  {
    if(size.isEmpty())
      return box;
    const QSizeF s = QSizeF(size).scaled(box.size(), Qt::KeepAspectRatio);
    return {box.center().x() - s.width() / 2., box.center().y() - s.height() / 2., s.width(), s.height()};
  }

private:
  void makeReadback();

  QPointer<GfxContext> m_ctx;
  port_index m_producer{-1, -1};
  int32_t m_id{-1};
  bool m_native{};
  std::shared_ptr<QRhiReadbackResult> m_readback;
  std::shared_ptr<std::atomic<int64_t>> m_frames;
};
}
